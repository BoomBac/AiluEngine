#pragma once
#include "Framework/Math/Guid.h"

#include "VfxMeshEditorSmoke.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/VfxFileReload.h"
#include "Assets/ScriptAsset.h"
#include "Scene/Scene.h"
#include "Scene/Components/VfxComponents.h"
#include "Vfx/VfxSystem.h"
#include <chrono>
#include <thread>

namespace Ailu::Tests::VfxFileReloadSmoke
{
    using namespace VfxMeshEditorSmoke;

    inline String Read(const std::filesystem::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        Require(input.good(), "file-reload fixture document exists");
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    inline void Write(const std::filesystem::path &path, StringView text)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        Require(output.good(), "external file-reload fixture input written");
    }

    inline void ExternalSeed(AssetSystem &resources, const Guid &guid, u64 seed)
    {
        const auto record = resources.Database().Find(guid);
        Require(record.has_value(), "external input targets an own registered asset");
        const auto path = resources.Storage().ResolvePath(record->_uri);
        Value document = Json(Read(path));
        Value body = Json(document.AsObject().at("_body").AsString());
        body.Object().at("seed") = Value(seed);
        document.Object().at("_body") = Value(Editor::AutomationJson::Write(body));
        Write(path, Editor::AutomationJson::Write(document));
    }

    inline Vector<String> RunRegistry(Editor::EditorAutomationService &service, const std::filesystem::path &output)
    {
        auto &resources = AssetSystem::Get();
        FileChangeDispatcher dispatcher;
        Editor::RegisterVfxAssetFileReload(dispatcher, resources);
        VfxEffectDesc description;
        description._seed = 1u;
        description._emitters.front()._capacity = 8u;
        description._emitters.front()._emission._rate = 0.0f;
        const Guid child = Create(service, "project://Vfx/WatchChild.alasset", description);
        VfxEffectDesc parent = description;
        VfxEventDesc event;
        event._trigger = EVfxEventTrigger::kGameplay;
        event._child_asset_guid = child;
        parent._events.push_back(event);
        const Guid root = Create(service, "project://Vfx/WatchRoot.alasset", parent);
        const Guid dirty = Create(service, "project://Vfx/WatchDirty.alasset", description);
        const Guid editing = Create(service, "project://Vfx/WatchEditing.alasset", description);
        const Guid added = Create(service, "project://Vfx/WatchAdded.alasset", description);
        const Guid renamed = Create(service, "project://Vfx/WatchRenamed.alasset", description);
        const Guid removed = Create(service, "project://Vfx/WatchRemoved.alasset", description);
        const auto script_source = resources.Storage().ResolvePath("project://Vfx/WatchWrong.lua");
        Write(script_source, "return {}\n");
        const auto wrong = resources.Authoring().CreateAndSave("project://Vfx/WatchWrong.alasset", MakeRef<ScriptAsset>("project://Vfx/WatchWrong.lua"));
        Require(wrong._success, "wrong-type file-reload fixture is a real saved ScriptAsset");
        Require(Patch(service, dirty, {Value(Body{{"op", Value("set_effect_seed")}, {"seed", Value(3u)}})})._success,
                "dirty fixture has unsaved shared authoring state");
        const auto edit_session = resources.Authoring().BeginEdit(editing);
        Require(edit_session != nullptr && edit_session->_working != nullptr, "active edit-session fixture owns its normal residency pin");
        const auto old_child = resources.GetHandle<VfxAsset>(child).Resolve();
        const auto child_revision = resources.GetHandle<VfxAsset>(child).GetRevision();
        const auto dirty_revision = resources.GetHandle<VfxAsset>(dirty).GetRevision();
        const auto editing_revision = resources.GetHandle<VfxAsset>(editing).GetRevision();
        const auto wrong_request = resources.GetHandle<ScriptAsset>(wrong._guid).ReadState()._requested_revision;
        const auto removed_revision = resources.GetHandle<VfxAsset>(removed).GetRevision();
        const auto catalog_size = resources.Database().Size();
        auto scene = MakeRef<SceneManagement::Scene>("FileReloadCpuPins", false);
        struct SceneCleanup
        {
            Ref<SceneManagement::Scene> _scene;
            ~SceneCleanup()
            {
                SceneManagement::SceneShutdownContext context;
                _scene->Shutdown(context);
            }
        } scene_cleanup{scene};
        auto &registry = scene->GetRegister();
        const auto entity = scene->AddObject("PinnedRoot");
        registry.AddComponent<ECS::VfxComponent>(entity)._asset_guid = root;
        registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
        auto *system = registry.GetSystem<ECS::VfxSystem>();
        const auto root_handle = resources.GetHandle<VfxAsset>(root);
        String error;
        VfxSimulationConfig config;
        Require(system->BindPreview(registry, entity, root_handle.Resolve(), resources.Authoring().EditState(root)._revision,
                    root_handle.GetRevision(), config, false, 0u, error), "CPU composition pins the same root/child closure used by Preview");
        Vector<ECS::VfxPinnedAssetSnapshot> pinned;
        Require(system->CopyPinnedAssets(entity, pinned, error) && pinned.size() == 2u, "CPU root and child exact versions are captured");
        const auto child_pin = std::find_if(pinned.begin(), pinned.end(), [&](const auto &pin) { return pin._asset_guid == child; });
        Require(child_pin != pinned.end() && child_pin->_snapshot_revision == child_revision, "child pin starts current");
        const Guid unknown = Guid::Generate();
        const auto unknown_path = resources.Storage().ResolvePath("project://Vfx/WatchUnknown.alasset");
        Write(unknown_path, "{}");
        const auto outside_path = output / "unmounted.alasset";
        Write(outside_path, "{}");
        ExternalSeed(resources, child, 2u);
        ExternalSeed(resources, dirty, 4u);
        ExternalSeed(resources, editing, 5u);
        ExternalSeed(resources, added, 6u);
        ExternalSeed(resources, renamed, 7u);
        ExternalSeed(resources, removed, 8u);
        const auto dispatch = [&](const std::filesystem::path &path, FileChangeType type)
        {
            FileChangeEvent change;
            change._type = type;
            change._path = path.wstring();
            dispatcher.Dispatch(change);
        };
        for (const Guid &guid : {child, dirty, editing})
        {
            dispatch(resources.Storage().ResolvePath(resources.Database().Find(guid)->_uri), FileChangeType::kModified);
        }
        dispatch(resources.Storage().ResolvePath("project://Vfx/WatchAdded.alasset"), FileChangeType::kAdded);
        dispatch(resources.Storage().ResolvePath("project://Vfx/WatchRenamed.alasset"), FileChangeType::kRenamed);
        dispatch(resources.Storage().ResolvePath("project://Vfx/WatchRemoved.alasset"), FileChangeType::kRemoved);
        dispatch(resources.Storage().ResolvePath("project://Vfx/WatchWrong.alasset"), FileChangeType::kModified);
        dispatch(unknown_path, FileChangeType::kModified);
        dispatch(outside_path, FileChangeType::kModified);
        Require(resources.GetHandle<VfxAsset>(child).GetRevision() == child_revision && old_child->GetDescription()._seed == 1u,
                "file dispatch only queues; it never publishes or performs Preview GPU work in the callback");
        // One real wait is required by the existing owner queue's 150ms debounce; Drain then waits on actual worker completion, not busy polling.
        std::this_thread::sleep_for(std::chrono::milliseconds(170));
        resources.Tick(0.0f);
        resources.Drain();
        Require(resources.GetHandle<VfxAsset>(child).GetRevision() > child_revision &&
                        resources.GetHandle<VfxAsset>(child).Resolve()->GetDescription()._seed == 2u && old_child->GetDescription()._seed == 1u,
                "modified VFX file publishes through the existing typed loader and preserves the old immutable Ref");
        Require(resources.GetHandle<VfxAsset>(added).Resolve()->GetDescription()._seed == 6u &&
                        resources.GetHandle<VfxAsset>(renamed).Resolve()->GetDescription()._seed == 7u,
                "registered Added/Renamed VFX documents use the same normal queue");
        Require(resources.GetHandle<VfxAsset>(dirty).GetRevision() == dirty_revision &&
                        resources.GetHandle<VfxAsset>(dirty).Resolve()->GetDescription()._seed == 3u && resources.Authoring().EditState(dirty).IsDirty(),
                "external reload cannot overwrite dirty authored contents");
        Require(resources.GetHandle<VfxAsset>(editing).GetRevision() == editing_revision &&
                        resources.GetHandle<VfxAsset>(editing).Resolve()->GetDescription()._seed == 1u,
                "external reload cannot overwrite an active edit session");
        Require(resources.GetHandle<VfxAsset>(removed).GetRevision() == removed_revision &&
                        resources.GetHandle<VfxAsset>(removed).Resolve()->GetDescription()._seed == 1u &&
                        resources.GetHandle<ScriptAsset>(wrong._guid).ReadState()._requested_revision == wrong_request &&
                        !resources.GetHandle<VfxAsset>(unknown).IsValid() && !resources.Database().Find("project://Vfx/WatchUnknown.alasset") &&
                        resources.Database().Size() == catalog_size,
                "removed/unmounted/unknown/wrong-type inputs do not load or register assets");
        Require(child_pin->_snapshot_revision != resources.GetHandle<VfxAsset>(child).GetRevision() &&
                        child_pin->_asset_snapshot->GetDescription()._seed == 1u,
                "child file publication makes the retained closure version stale without silently rebinding its CPU snapshot");
        const Vector<String> checks = {"dispatcher queues typed modified VFX", "existing debounce/auto-release loader", "Added/Renamed",
            "old Ref immutable", "dirty guard", "edit-session guard", "unknown/wrong-type/removed/unmounted ignore", "closure version mismatch"};
        std::ofstream(output / "file-reload-details.json", std::ios::binary)
            << Editor::AutomationJson::Write(Value(Body{{"result", Value("PASS")}, {"check_groups", Value(static_cast<u64>(checks.size()))},
                {"old_child_snapshot", Value(child_revision)}, {"current_child_snapshot", Value(resources.GetHandle<VfxAsset>(child).GetRevision())},
                {"scope", Value("CPU dispatcher/owner queue and pinned-version mismatch only; actual Preview stale/red PNG requires native driver")}}));
        return checks;
    }
}
