#pragma once
#include "Assets/AssetDocumentHeader.h"

#include "VfxMeshEditorSmoke.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Vfx/VfxDependencies.h"
#include "Framework/Common/Input.h"
#include <map>
#include <chrono>

namespace Ailu::Tests::VfxChildEditorSmoke
{
    using namespace VfxMeshEditorSmoke;

    inline VfxEventDesc Event(const Guid &child, Guid source = Guid::EmptyGuid(), EVfxEventTrigger trigger = EVfxEventTrigger::kGameplay)
    {
        VfxEventDesc event;
        event._trigger = trigger;
        event._source_emitter_id = source;
        event._child_asset_guid = child;
        return event;
    }

    inline Value EventValue(const VfxEffectDesc &description, size_t index)
    {
        return Json(EncodeVfxEffect(description)).AsObject().at("events").AsArray()[index];
    }

    inline Value AddEvent(const VfxEffectDesc &description, size_t index = 0u)
    {
        return Value(Body{{"op", Value("add_event")}, {"event", EventValue(description, index)}});
    }

    inline bool Publish(const Guid &guid, const VfxEffectDesc &description)
    {
        auto &resources = AssetSystem::Get();
        const auto handle = resources.GetHandle<VfxAsset>(guid);
        String error;
        return Editor::VfxAuthoring::PublishDescription(guid, description, resources.Authoring().EditState(guid)._revision, handle.GetRevision(), error);
    }

    inline void Save(Editor::EditorAutomationService &service, const Guid &guid)
    {
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(guid.ToString())}, {"expected_revision", Inspect(service, guid).at("revision")}})._success,
                "child asset saves through normal handler");
    }

    inline String ReadBytes(const std::filesystem::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        Require(input.good(), "child fixture document exists");
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    inline void WriteBytes(const std::filesystem::path &path, StringView bytes)
    {
        std::ofstream output(path, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        Require(output.good(), "child fixture document written");
    }

    inline Vector<String> RunRegistry(Editor::EditorAutomationService &service, const std::filesystem::path &output)
    {
        auto &resources = AssetSystem::Get();
        VfxEffectDesc leaf, initial;
        const Guid child = Create(service, "project://Vfx/ChildLeaf.alasset", leaf);
        const Guid root = Create(service, "project://Vfx/ChildRoot.alasset", initial);
        VfxEffectDesc linked = initial;
        const Guid emitter = initial._emitters.front()._id;
        for (u32 index = 0u; index <= static_cast<u32>(EVfxEventTrigger::kGameplay); ++index)
            linked._events.push_back(Event(child, index < 3u ? emitter : Guid::EmptyGuid(), static_cast<EVfxEventTrigger>(index)));
        Array additions;
        for (size_t index = 0u; index < linked._events.size(); ++index)
            additions.push_back(AddEvent(linked, index));
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        Require(Patch(service, root, additions)._success && Canonical(root) == EncodeVfxEffect(linked), "five trigger declarations share one command");
        Require(Editor::EditorCommandManager::Get().UndoCount() == history + 1u, "multi-event add is one command");
        const String before = Canonical(root);
        const auto state = Inspect(service, root);
        Value invalid = EventValue(linked, 0u);
        invalid.Object().at("source_emitter_id") = Value("");
        Require(!Patch(service, root, {Value(Body{{"op", Value("replace_event")}, {"event", invalid}})})._success && Canonical(root) == before &&
                        Inspect(service, root).at("revision") == state.at("revision"), "bad source rejects atomically without revision change");
        Require(!Patch(service, root, {additions.front()})._success, "duplicate event ID rejected");
        VfxEffectDesc self = initial;
        self._events = {Event(root)};
        Require(!Patch(service, root, {AddEvent(self)})._success && Canonical(root) == before, "self-referencing child rejected atomically");
        VfxEffectDesc reverse = leaf;
        reverse._events = {Event(root)};
        const auto cycle = Patch(service, child, {AddEvent(reverse)});
        Require(!cycle._success && cycle._error._code == "child_asset_cycle" && Canonical(child) == EncodeVfxEffect(leaf),
                "A to B then modifying B to A rejects a cross-asset cycle");
        VfxEffectDesc absent = initial;
        absent._events = {Event(Guid::Generate())};
        Require(!Patch(service, root, {AddEvent(absent)})._success && Canonical(root) == before, "unregistered child rejected");
        VfxEffectDesc renamed = linked;
        renamed._events.front()._name = "renamed child";
        Require(Patch(service, root, {Value(Body{{"op", Value("replace_event")}, {"event", EventValue(renamed, 0u)}})})._success &&
                        Canonical(root) == EncodeVfxEffect(renamed), "replace event by stable ID");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(root) == before, "Undo restores event name and IDs");
        Array removals;
        for (const auto &event: linked._events)
            removals.emplace_back(Body{{"op", Value("remove_event")}, {"event_id", Value(event._id.ToString())}});
        Require(Patch(service, root, removals)._success && Canonical(root) == EncodeVfxEffect(initial), "remove all events by stable ID");
        Require(Publish(child, reverse), "external publication creates a currently valid reverse edge");
        const auto undo_count = Editor::EditorCommandManager::Get().UndoCount();
        Require(!Invoke(service, "editor.undo", {})._success && Canonical(root) == EncodeVfxEffect(initial) &&
                        Editor::EditorCommandManager::Get().UndoCount() == undo_count, "Undo revalidates current child graph and retains failed command");
        Require(Publish(child, leaf), "remove external reverse edge");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(root) == before, "Undo succeeds once current graph is safe");
        Save(service, root);
        Save(service, child);
        Require(!resources.Authoring().EditState(root).IsDirty() && !resources.Authoring().EditState(child).IsDirty(),
                "disk Reload fixtures must be saved so rejection exercises the graph validator");
        const auto root_record = resources.Database().Find(root);
        const auto child_record = resources.Database().Find(child);
        Require(root_record && child_record, "child Catalog identities remain registered");
        const auto root_path = resources.Storage().ResolvePath(root_record->_uri);
        const auto child_path = resources.Storage().ResolvePath(child_record->_uri);
        AssetDocumentHeader header;
        Require(LoadAssetDocumentHeader(root_path.wstring(), header) && header._dependencies.size() == 1u &&
                        header._dependencies.front()._guid == child && header._dependencies.front()._type == EAssetDependencyType::kRuntime,
                "normal save deduplicates all child references into one runtime Header edge");
        const String child_bytes = ReadBytes(child_path);
        Value child_document = Json(child_bytes);
        child_document.Object().at("_body") = Value(EncodeVfxEffect(reverse));
        const String cyclic_bytes = Editor::AutomationJson::Write(child_document);
        WriteBytes(child_path, cyclic_bytes);
        const auto prior_snapshot = resources.GetHandle<VfxAsset>(child).GetRevision();
        const auto cyclic_reload = resources.RequestReload(child);
        const auto cyclic_status = resources.WaitLoad(cyclic_reload);
        resources.ReleaseLoad(cyclic_reload);
        Require(cyclic_status._state == EAssetRequestState::kFailed && cyclic_status._error.find("child_asset_cycle") != String::npos &&
                        resources.GetHandle<VfxAsset>(child).GetRevision() == prior_snapshot && Canonical(child) == EncodeVfxEffect(leaf),
                "cyclic on-disk Reload reaches the child graph validator and preserves the published snapshot");

        // This closure uses only copied document paths. No Catalog, source tree, AssetSystem loading or graphics access is available to it.
        const auto staged = output / "sourcefree-children";
        std::filesystem::create_directories(staged);
        const auto staged_root = staged / "root.alasset", staged_child = staged / "child.alasset";
        WriteBytes(staged_root, ReadBytes(root_path));
        WriteBytes(staged_child, cyclic_bytes);
        const std::map<Guid, std::filesystem::path> paths = {{root, staged_root}, {child, staged_child}};
        const VfxDescriptionResolver resolver = [&](const Guid &guid, VfxEffectDesc &description, String &error)
        {
            const auto found = paths.find(guid);
            if (found == paths.end())
            {
                error = "child absent from staged manifest";
                return false;
            }
            VfxCodecResult validation;
            if (!DecodeVfxAssetDocument(ReadBytes(found->second), guid, description, &validation))
            {
                error = validation._message;
                return false;
            }
            return true;
        };
        Build::BuildAssetNode node;
        node._guid = root;
        node._type = "Ailu::VfxAsset";
        Vector<Build::BuildDiagnostic> diagnostics;
        Require(Build::BuildAssetGraphCollector::CollectDocumentReferences(staged_root.wstring(), node, diagnostics),
                "three-argument document reader only collects typed references");
        diagnostics.clear();
        Require(!Build::BuildAssetGraphCollector::CollectDocumentReferences(staged_root.wstring(), node, diagnostics, resolver) &&
                        std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto &item) { return item._code == "child_asset_cycle"; }),
                "source-free typed closure reader rejects cycles with shared graph validator");
        WriteBytes(staged_child, child_bytes);
        diagnostics.clear();
        Require(Build::BuildAssetGraphCollector::CollectDocumentReferences(staged_root.wstring(), node, diagnostics, resolver),
                "source-free typed closure reader accepts a valid child graph");
        VfxEffectDesc missing = leaf;
        missing._events = {Event(Guid::Generate())};
        child_document.Object().at("_body") = Value(EncodeVfxEffect(missing));
        WriteBytes(staged_child, Editor::AutomationJson::Write(child_document));
        diagnostics.clear();
        Require(!Build::BuildAssetGraphCollector::CollectDocumentReferences(staged_root.wstring(), node, diagnostics, resolver) &&
                        std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto &item) { return item._code == "child_asset_unavailable"; }),
                "source-free typed closure reader rejects missing children");
        WriteBytes(child_path, child_bytes);
        Require(resources.ReloadAsset(child), "restored valid child definition reloads through its handler");
        Require(resources.ReloadAsset(root), "valid root definition reloads through its handler");
        Require(Canonical(root) == before, "valid root reload retains its canonical event definitions");
        u32 frontend_handler_calls = 0u;
        Editor::AutomationMethodDesc frontend_method;
        frontend_method._name = "test.vfx_children_frontend_guard";
        frontend_method._requires_frontend_upload = true;
        Require(service.Registry().Register(frontend_method._name, frontend_method,
                    [&](Editor::EditorAutomationContext &, const Body &)
                    {
                        ++frontend_handler_calls;
                        return Editor::AutomationResult::Ok(Value{});
                    }), "register source-only frontend guard fixture");
        Editor::AutomationRequest request;
        request._method = frontend_method._name;
        auto future = service.Submit(std::move(request), Editor::AutomationPermissionSet::All());
        service.Tick();
        Require(future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready,
                "CPU-only frontend request fails promptly instead of becoming an unpumpable queue");
        const auto rejected = future.get();
        Require(!rejected._success && rejected._error._code == "frontend_upload_phase_required" && frontend_handler_calls == 0u,
                "CPU-only frontend guard rejects before invoking its handler");
        Require(service.Registry().Unregister(frontend_method._name), "frontend guard fixture unregisters its borrowed handler");
        std::ofstream(output / "children-authoring.json", std::ios::binary)
                << Editor::AutomationJson::Write(Value(Body{{"root", Value(root.ToString())}, {"child", Value(child.ToString())},
                    {"synthetic_registry", Value(true)}, {"gpu", Value(false)}, {"full_package_verify", Value(false)},
                    {"cyclic_reload_error", Value(cyclic_status._error)}, {"reload_fixtures_saved", Value(true)}}));
        return {"five strict typed event declarations, add/replace/remove and shared command atomicity", "cross-asset cycles and current-graph Undo rejection",
                "Header child dependency deduplication and atomic Reload", "source-free single-document versus closure reader, cycles and missing assets"};
    }
    inline Vector<String> RunGui(Editor::EditorAutomationService &service, const std::filesystem::path &output,
                                 Ref<Editor::VfxAssetEditor> *held_editor = nullptr)
    {
        VfxEffectDesc leaf;
        leaf._seed = 263u;
        auto &leaf_emitter = leaf._emitters.front();
        leaf_emitter._id = Guid("11111111-1111-4111-8111-11111111b402");
        leaf_emitter._renderers.front()._id = Guid("22222222-2222-4222-8222-22222222b402");
        leaf_emitter._name = "Child pulse";
        leaf_emitter._space = EVfxSimulationSpace::kWorld;
        leaf_emitter._capacity = 8u;
        leaf_emitter._duration = 0.1f;
        leaf_emitter._emission._rate = 0.0f;
        leaf_emitter._emission._bursts = {{0.0f, 1u}};
        leaf_emitter._initialize._speed = {0.0f, 0.0f};
        leaf_emitter._initialize._size_x = leaf_emitter._initialize._size_y = {0.35f, 0.35f};
        leaf_emitter._initialize._lifetime = {1.0f, 1.0f};
        leaf_emitter._initialize._color = Vector4f(2.0f, 0.25f, 0.5f, 1.0f);
        const Guid child = Create(service, "project://Vfx/ChildrenGuiLeaf.alasset", leaf);
        auto alternate = leaf;
        alternate._emitters.front()._id = Guid("11111111-1111-4111-8111-11111111b403");
        alternate._emitters.front()._renderers.front()._id = Guid("22222222-2222-4222-8222-22222222b403");
        const Guid alternate_child = Create(service, "project://Vfx/ChildrenGuiAlternate.alasset", alternate);
        VfxEffectDesc initial;
        initial._seed = 617u;
        auto &emitter = initial._emitters.front();
        emitter._id = Guid("11111111-1111-4111-8111-11111111b401");
        emitter._renderers.front()._id = Guid("22222222-2222-4222-8222-22222222b401");
        emitter._name = "Event source";
        emitter._capacity = 8u;
        emitter._duration = 2.0f;
        emitter._emission._rate = 0.0f;
        emitter._emission._bursts.clear();
        emitter._initialize._speed = {0.0f, 0.0f};
        emitter._initialize._lifetime = {2.0f, 2.0f};
        initial._events = {Event(child), Event(child, emitter._id, EVfxEventTrigger::kParticleBirth),
                           Event(child, Guid::EmptyGuid(), EVfxEventTrigger::kEffectComplete)};
        for (u32 index = 0u; index < initial._events.size(); ++index)
            initial._events[index]._id = Guid(index == 0u ? "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaa0401" :
                                              index == 1u ? "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaa0402" : "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaa0403");
        initial._events[0]._name = "Skill pulse";
        initial._events[1]._name = "Birth pulse";
        initial._events[2]._name = "Complete pulse";
        const Guid guid = Create(service, "project://Vfx/ChildrenGui.alasset", initial);
        auto editor = std::dynamic_pointer_cast<Editor::VfxAssetEditor>(Editor::AssetEditorRegistry::Get().CreateEditor(guid));
        Require(editor != nullptr, "production child asset editor opens");
        editor->Update(0.0f);
        const auto find = [&](const String &name)
        {
            UI::UIElement *found = nullptr;
            const auto visit = [&](auto &&self, UI::UIElement *node) -> void
            {
                if (!node || found)
                    return;
                if (node->Name() == name)
                    found = node;
                for (const auto &element: node->GetChildren())
                    self(self, element.get());
            };
            visit(visit, editor->ContentWidget()->Root());
            Require(found != nullptr, "named production child control exists");
            return found;
        };
        const auto click = [&](const String &name)
        {
            auto *control = find(name);
            Require(dynamic_cast<UI::Button *>(control) != nullptr, "child action is a native button");
            UI::UIEvent event{};
            event._type = UI::UIEvent::EType::kMouseClick;
            event._key_code = static_cast<u32>(EKey::kLBUTTON);
            event._target = control;
            event._current_target = control;
            control->OnEvent(event);
            Require(event._is_handled, "production child button handled its synthetic callback");
        };
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        click("Vfx.Add.events");
        editor->Update(0.0f);
        click("Vfx.Remove.events/3");
        editor->Update(0.0f);
        Require(Canonical(guid) == EncodeVfxEffect(initial), "native event add/remove edits remain an unpublished draft");
        auto *target = dynamic_cast<UI::ObjectAssetDropdown *>(find("Vfx.Field.events/0/child_asset_guid"));
        Require(target && target->GetSelectedGuid() == child, "child resource uses a typed native VfxAsset picker");
        target->SetSelectedGuid(guid, true);
        Require(!editor->ApplyDraft() && Canonical(guid) == EncodeVfxEffect(initial) &&
                        Editor::EditorCommandManager::Get().UndoCount() == history, "GUI self-cycle rejects without publication or history mutation");
        target->SetSelectedGuid(alternate_child, true);
        auto *trigger = dynamic_cast<UI::Dropdown *>(find("Vfx.Field.events/0/trigger"));
        Require(trigger && trigger->GetSelectedText() == "gameplay", "all five triggers use the production enum dropdown");
        trigger->SetSelectedIndex(static_cast<i32>(EVfxEventTrigger::kEmitterComplete), true);
        editor->Update(0.0f);
        auto *source = dynamic_cast<UI::Dropdown *>(find("Vfx.Field.events/0/source_emitter_id"));
        Require(source && source->GetSelectedText() == emitter._name, "emitter completion selects a real source emitter by stable identity");
        trigger = dynamic_cast<UI::Dropdown *>(find("Vfx.Field.events/0/trigger"));
        trigger->SetSelectedIndex(static_cast<i32>(EVfxEventTrigger::kGameplay), true);
        editor->Update(0.0f);
        auto *name = dynamic_cast<UI::InputBlock *>(find("Vfx.Field.events/0/name"));
        Require(name != nullptr, "child event name uses native input");
        name->SetContent("Gameplay pulse", true);
        auto expected = initial;
        expected._events[0]._name = "Gameplay pulse";
        expected._events[0]._child_asset_guid = alternate_child;
        const String final = EncodeVfxEffect(expected);
        Require(editor->HasDraft() && Canonical(guid) == EncodeVfxEffect(initial) && editor->ApplyDraft() && Canonical(guid) == final &&
                        Editor::EditorCommandManager::Get().UndoCount() == history + 1u, "one native Apply publishes the full child draft as one command");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(guid) == EncodeVfxEffect(initial), "GUI child declarations support Undo");
        Require(Invoke(service, "editor.redo", {})._success && Canonical(guid) == final, "GUI child declarations support Redo");
        const Guid agent = Create(service, "project://Vfx/ChildrenAgentParity.alasset", initial);
        Array replacements;
        for (size_t index = 0u; index < expected._events.size(); ++index)
            replacements.emplace_back(Body{{"op", Value("replace_event")}, {"event", EventValue(expected, index)}});
        Require(Patch(service, agent, replacements)._success && Canonical(agent) == final, "same-ID GUI and Agent child declarations are canonical equals");
        Require(editor->Save() && !AssetSystem::Get().Authoring().EditState(guid).IsDirty(), "GUI child definitions save through shared asset handlers");
        // An open generic AssetEditor intentionally retains a kEditSession pin; close it before exercising external Reload.
        editor->Close();
        Require(AssetSystem::Get().ReloadAsset(guid) && Canonical(guid) == final, "closed GUI child definitions reload through the shared handler");
        editor = std::dynamic_pointer_cast<Editor::VfxAssetEditor>(Editor::AssetEditorRegistry::Get().CreateEditor(guid));
        Require(editor != nullptr && !editor->HasDraft(), "saved child editor reopens with a clean draft");
        VfxEffectDesc reopened;
        Require(DecodeVfxEffect(Editor::AutomationJson::Write(editor->GetDraft()), reopened) && EncodeVfxEffect(reopened) == final,
                "reopened GUI child draft retains canonical definitions and stable IDs");
        editor->Update(0.0f);
        const auto before = editor->PreviewStatus();
        click("Vfx.Trigger." + expected._events.front()._id.ToString());
        click("Vfx.Step");
        click("Vfx.Stop");
        click("Vfx.Clear");
        Require(editor->PreviewStatus()._tick == before._tick && editor->PreviewStatus()._runtime._children.empty() &&
                        Canonical(guid) == final && !editor->HasDraft(),
                "native Preview callbacks queue frontend work without authoring or immediate stepping");
        // Restart is queued last; first frontend consumption restores the clean initial boundary before HOLD runtime checks.
        click("Vfx.Restart");
        std::ofstream(output / "children-gui-agent-parity.json", std::ios::binary)
                << Editor::AutomationJson::Write(Value(Body{{"gui", Value(Inspect(service, guid))}, {"agent", Value(Inspect(service, agent))},
                    {"root_asset_guid", Value(guid.ToString())}, {"child_asset_guid", Value(alternate_child.ToString())},
                    {"other_child_asset_guid", Value(child.ToString())}, {"gameplay_event_id", Value(expected._events[0]._id.ToString())},
                    {"birth_event_id", Value(expected._events[1]._id.ToString())}, {"complete_event_id", Value(expected._events[2]._id.ToString())},
                    {"root_emitter_id", Value(emitter._id.ToString())}, {"root_renderer_id", Value(emitter._renderers.front()._id.ToString())},
                    {"child_emitter_id", Value(alternate._emitters.front()._id.ToString())},
                    {"child_renderer_id", Value(alternate._emitters.front()._renderers.front()._id.ToString())},
                    {"root_seed", Value(initial._seed)}, {"child_seed", Value(alternate._seed)},
                    {"child_color", Value(Array{Value(2.0f), Value(0.25f), Value(0.5f), Value(1.0f)})},
                    {"child_size", Value(0.35f)}, {"child_lifetime", Value(1.0f)}, {"child_duration", Value(0.1f)},
                    {"root_duration", Value(2.0f)}, {"root_emission_rate", Value(0.0f)}, {"root_particle_count", Value(0u)},
                    {"child_particle_count", Value(1u)}, {"fixed_step", Value(1.0f / 60.0f)},
                    {"startup_frontend_controls", Value(Array{Value("trigger"), Value("step"), Value("stop"), Value("stop_clear"), Value("restart")})},
                    {"synthetic_callbacks", Value(true)}, {"physical_input", Value(false)},
                    {"runtime_next_step_and_capture", Value("requires_frontend_HOLD_driver")}}));
        if (held_editor)
            *held_editor = editor;
        else
            editor->Close();
        return {"native event add/remove, trigger/source selectors and typed child picker use shared authoring",
                "self-cycle rejection, one Apply/Undo/Redo, same-ID GUI/Agent canonical and save/reload parity",
                "Preview Trigger/Step/Stop/Clear callbacks defer simulation; runtime evidence belongs to frontend HOLD checks"};
    }

}// namespace Ailu::Tests::VfxChildEditorSmoke
