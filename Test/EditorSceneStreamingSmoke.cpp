#include "Scene/SceneStreamingTypes.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Scene/SceneStreamingSystem.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;

namespace
{
    u32 s_checks = 0u;

    void Require(bool condition, const String &message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    void Write(const Path &path, StringView text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        Require(stream.good(), "write isolated fixture input");
    }

    SceneEntityDocument Entity(const Guid &guid, String name, const Guid &parent, u32 sibling)
    {
        SceneEntityDocument row;
        row._entity_guid = guid;
        row._tag_component._name = std::move(name);
        row._has_transform_component = row._has_hierarchy_component = true;
        row._hierarchy_component._parent_guid = parent;
        row._hierarchy_component._sibling_index = sibling;
        return row;
    }

    void Run(AssetSystem &resources, SceneMgr &scenes, const Path &root)
    {
        const Guid always = Guid::Generate();
        const Guid always_child = Guid::Generate();
        const Guid first = Guid::Generate();
        const Guid first_child = Guid::Generate();
        const Guid second = Guid::Generate();
        const Guid distance = Guid::Generate();
        const String uri = "project://Scenes/EditorStreaming.almap";
        SceneAssetDocument document;
        document._header._guid = Guid::Generate().ToString();
        document._header._asset_type = AssetTypeName(SceneAssetDocument::StaticType());
        document._header._asset_name = "Editor streaming CPU fixture";
        document._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        document._streaming_enabled = true;
        document._streaming_budget._max_concurrent_groups = 1u;
        document._streaming_budget._max_entity_creations_per_frame = 2u;
        document._streaming_budget._integration_budget_ms = 100.0f;
        document._streaming_budget._scan_interval_seconds = 0.0f;
        document._entities = {Entity(always, "Always", {}, 0u), Entity(always_child, "Always child", always, 0u),
            Entity(first, "First", {}, 1u), Entity(first_child, "First child", first, 0u), Entity(second, "Second", {}, 2u),
            Entity(distance, "Unloaded distance metadata", {}, 3u)};
        document._entities[2]._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        document._entities[4]._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        auto &distance_settings = document._entities[5]._streaming_settings;
        distance_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kDistance);
        distance_settings._bounds_valid = true;
        distance_settings._world_bounds_min = Vector3f(1000.0f, 0.0f, 0.0f);
        distance_settings._world_bounds_max = Vector3f(1001.0f, 1.0f, 1.0f);
        JsonArchive archive;
        document.Serialize(archive);
        Write(root / "project/Assets/Scenes/EditorStreaming.almap", archive.SaveToString());
        Require(resources.Authoring().RegisterDocument(uri, SceneAssetDocument::StaticType())._success, "register Scene document through authoring");
        const Guid scene_guid(document._header._guid);
        const u64 original_edit_revision = resources.Authoring().EditState(scene_guid)._revision;

        scenes.SetEditorStreamingHostEnabled(true);
        auto editing = scenes.OpenScene(uri);
        Require(editing != nullptr && editing->IsEditorStreaming() && !editing->IsStreamingRuntime() && editing->EntityNum() < 6u,
                "Editor host opens a partial editing instance without eagerly materializing Manual groups");
        Require(scenes.Streaming()->Query(distance)._unload_distance >= 1000000.0f &&
                    editing->GetStreamingBudget()._default_unload_distance == 130.0f &&
                    document._streaming_budget._default_unload_distance == 130.0f,
                "Editor residency enlarges runtime unload radius without changing authored default distances");
        auto runtime_budget = scenes.Streaming()->GetBudget();
        runtime_budget._default_unload_distance = 260.0f;
        Require(scenes.Streaming()->SetBudget(runtime_budget) && scenes.Streaming()->Query(distance)._unload_distance >= 1000000.0f &&
                    editing->GetStreamingBudget()._default_unload_distance == 130.0f,
                "runtime budget updates preserve the Editor unload minimum and leave persistent settings unchanged");
        String error;
        bool succeeded = scenes.WaitForStreamingReady(5.0f, &error);
        Require(succeeded, "initial AlwaysLoaded demand settles: " + error);
        Require(editing->EntityNum() == 2u && editing->HasEntityGuid(always_child) && !editing->HasEntityGuid(first) &&
                    !editing->HasEntityGuid(second), "only the complete AlwaysLoaded subtree is initially instantiated");
        Require(!editing->HasUnsavedEdits() && resources.Authoring().EditState(scene_guid)._revision == original_edit_revision,
                "initial streaming integration does not dirty the authoring document");

        const auto request = scenes.Streaming()->RequestLoad(first_child);
        Require(request && !editing->HasEntityGuid(first), "Manual demand is asynchronous and a descendant selects its atomic root");
        succeeded = scenes.WaitForStreamingReady(5.0f, &error);
        Require(succeeded && editing->EntityNum() == 4u && editing->HasEntityGuid(first_child) && !editing->HasEntityGuid(second),
                "owner ticks load the requested complete subtree while the other root remains unloaded: " + error);
        const ECS::Entity first_handle = editing->FindEntity(first);
        scenes.Streaming()->ReleaseRequest(request);
        scenes.Streaming()->ClearSource();
        succeeded = scenes.WaitForStreamingReady(5.0f, &error);
        Require(succeeded && editing->FindEntity(first) == first_handle, "Editor keepalive preserves loaded handles after caller demand is released");
        Require(!editing->HasUnsavedEdits() && resources.Authoring().EditState(scene_guid)._revision == original_edit_revision,
                "loading and retaining another subtree does not create an authoring revision");
        Require(editing->RenameEntity(first_handle, "Edited while partial") && editing->HasUnsavedEdits(),
                "editing a loaded entity still marks the document dirty");

        SceneAssetDocument captured;
        succeeded = EntitySerializer::BuildSceneDocument(*editing, captured, &error);
        Require(succeeded && captured._entities.size() == 6u, "capture merges loaded edits with all unloaded document rows: " + error);
        const auto row = std::find_if(captured._entities.begin(), captured._entities.end(), [&](const auto &entity)
        { return entity._entity_guid == first; });
        Require(row != captured._entities.end() && row->_tag_component._name == "Edited while partial",
                "the complete capture contains the loaded edit");
        Require(editing->BeginEntityMutation(), "begin a transactional loaded-subtree replacement");
        editing->RemoveObject(editing->FindEntity(always_child));
        editing->FlushStreamingDeletions();
        editing->EndEntityMutation(true);
        succeeded = EntitySerializer::BuildSceneDocument(*editing, captured, &error);
        Require(succeeded && captured._entities.size() == 5u &&
                    std::none_of(captured._entities.begin(), captured._entities.end(), [&](const auto &entity)
                    { return entity._entity_guid == always_child; }),
                "a transactional child removal from an ungrouped loaded root cannot resurrect its old document row: " + error);
        ResolvedAssetSet prepared;
        EntityLoadContext restore_context;
        restore_context._assets = &prepared;
        restore_context._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        Vector<ECS::Entity> restored;
        const Vector<SceneEntityDocument> restore_rows{document._entities[1]};
        succeeded = EntitySerializer::InstantiateEntities(*editing, restore_rows, restore_context, restored, &error);
        Require(succeeded && editing->HasEntityGuid(always_child), "restore the isolated transactional child before lifecycle checks: " + error);
        succeeded = EntitySerializer::BuildSceneDocument(*editing, captured, &error);
        Require(succeeded && captured._entities.size() == 6u, "complete overlay includes the restored child and unloaded roots: " + error);
        const u64 previous_coordinator = scenes.StreamingCoordinatorGeneration();
        succeeded = scenes.ReconfigureEditorStreaming(*editing, captured, &error);
        Require(succeeded && scenes.StreamingCoordinatorGeneration() != previous_coordinator && editing->FindEntity(first) == first_handle &&
                    !editing->HasEntityGuid(second), "coordinator rebuild adopts loaded ECS without eagerly loading other roots: " + error);
        scenes.Streaming()->ReleaseRequest(request);
        succeeded = scenes.WaitForStreamingReady(5.0f, &error);
        Require(succeeded && editing->FindEntity(first) == first_handle && scenes.Streaming()->Query(first)._state == EEntityStreamingState::kLoaded,
                "an old coordinator request cannot release the new coordinator's keepalive");

        succeeded = scenes.SaveScene(*editing, &error);
        Require(succeeded, "save partial editing instance through its complete document owner: " + error);
        const auto saved = resources.GetHandle<SceneAssetDocument>(editing->AssetGuid()).Resolve();
        Require(saved != nullptr && saved->_entities.size() == 6u && !editing->HasEntityGuid(second),
                "saving preserves unloaded rows without materializing their ECS");
        auto temporary = MakeRef<Scene>("Temporary CPU editing Scene", false);
        scenes.OpenTemporaryScene(temporary);
        Require(scenes.ActiveScene() == temporary.get() && scenes.Streaming() == nullptr,
                "temporary Scene editing suspends the inactive document's streaming coordinator");
        scenes.CloseTemporaryScene();
        Require(scenes.ActiveScene() == editing.get() && scenes.Streaming() != nullptr && editing->FindEntity(first) == first_handle &&
                    !editing->HasEntityGuid(second), "closing the temporary Scene resumes partial Edit streaming without changing loaded handles");
        scenes.EnterSimulateMode();
        Require(!scenes.IsSimulating(), "partial Edit Scene cannot start an incomplete simulation");

        scenes.EnterPlayMode();
        Scene *runtime = scenes.ActiveScene();
        Require(scenes.IsPlaying() && runtime != editing.get() && runtime->IsStreamingRuntime(),
                "partial Edit Scene starts an independent streaming Play instance");
        const auto runtime_request = scenes.Streaming()->RequestLoad(second);
        succeeded = scenes.WaitForStreamingReady(5.0f, &error);
        Require(runtime_request && succeeded && runtime->HasEntityGuid(second),
                "Play can integrate a root that never existed in the partial editing ECS: " + error);
        scenes.ExitPlayMode();
        Require(scenes.ActiveScene() == editing.get() && editing->IsEditorStreaming() && scenes.Streaming() != nullptr &&
                    editing->FindEntity(first) == first_handle && !editing->HasEntityGuid(second),
                "Exit Play restores the original partial editing instance, loaded handles and scheduler");

        Require(editing->SetStreamingEnabled(false), "author disabling streaming on the Edit Scene");
        succeeded = EntitySerializer::BuildSceneDocument(*editing, captured, &error);
        Require(succeeded, "capture complete dormant configuration before loading remaining roots: " + error);
        succeeded = scenes.ReconfigureEditorStreaming(*editing, captured, &error);
        Require(succeeded, "disabling streaming starts loading remaining roots through the same owner: " + error);
        scenes.EnterPlayMode();
        Require(!scenes.IsPlaying() && scenes.ActiveScene() == editing.get(), "Play cannot clone an incomplete Scene during the disable drain");
        succeeded = scenes.WaitForStreamingReady(5.0f, &error);
        Require(succeeded && !editing->IsEditorStreaming() && scenes.Streaming() == nullptr && editing->EntityNum() == 6u &&
                    editing->HasUnsavedEdits(),
                "all roots finish integrating before the Edit streaming coordinator is retired: " + error);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const Path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "EditorSceneStreamingSmoke");
    int result = 0;
    {
        AssetSystem resources;
        SceneMgr scenes;
        try
        {
            AssetSystemInitConfig config;
            config._engine_root = root / "Engine";
            config._project_root = root / "project";
            config._project_asset_root = config._project_root / "Assets";
            config._project_library_root = config._project_root / "Library";
            config._project_database_path = config._project_library_root / "AssetDatabase.json";
            config._cache_root = config._project_library_root;
            config._mount_project = true;
            config._mount_editor = false;
            config._cpu_only = true;
            fs::create_directories(config._project_library_root);
            fs::create_directories(config._project_asset_root);
            Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
            Require(resources.Initialize(config) == 0, "initialize CPU-only AssetSystem");
            Run(resources, scenes, root);
            std::cout << "EditorSceneStreamingSmoke PASS checks=" << s_checks << '\n';
        }
        catch (const std::exception &error)
        {
            std::cerr << "EditorSceneStreamingSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
            result = 1;
        }
        SceneShutdownContext shutdown;
        scenes.ShutdownScenes(shutdown);
        resources.BeginShutdown();
        resources.Drain();
        resources.ReleaseRuntimeResources();
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
