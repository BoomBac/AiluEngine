#pragma once

#include "VfxMeshEditorSmoke.h"

namespace Ailu::Tests::VfxTrailEditorSmoke
{
    using VfxMeshEditorSmoke::Array;
    using VfxMeshEditorSmoke::Body;
    using VfxMeshEditorSmoke::Canonical;
    using VfxMeshEditorSmoke::Create;
    using VfxMeshEditorSmoke::Inspect;
    using VfxMeshEditorSmoke::Invoke;
    using VfxMeshEditorSmoke::Json;
    using VfxMeshEditorSmoke::Patch;
    using VfxMeshEditorSmoke::Set;
    using VfxMeshEditorSmoke::Value;

    inline void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(String("VfxTrailSmoke: ") + message);
    }

    inline VfxEffectDesc Initial(bool trail_output)
    {
        VfxEffectDesc description;
        auto &emitter = description._emitters.front();
        emitter._name = "Finite trajectory only";
        emitter._space = EVfxSimulationSpace::kWorld;
        emitter._capacity = 8u;
        emitter._duration = 2.0f;
        emitter._loop = false;
        emitter._emission._rate = 0.0f;
        emitter._emission._bursts.clear();
        emitter._renderers.front()._type = trail_output ? EVfxRendererType::kTrail : EVfxRendererType::kBillboard;
        return description;
    }

    inline void SetExpected(VfxEffectDesc &description)
    {
        auto &renderer = description._emitters.front()._renderers.front();
        renderer._type = EVfxRendererType::kTrail;
        auto &trail = renderer._trail;
        trail._width = 0.2f;
        trail._sample_interval = 0.05f;
        trail._min_distance = 0.02f;
        trail._max_points = 64u;
        trail._point_lifetime = 0.75f;
        trail._uv_distance = 0.5f;
        trail._teleport_distance = 4.0f;
        trail._width_over_length._keys = {{0.1f, 0.25f}, {1.0f, 1.5f}};
        trail._color_over_age._keys = {{0.0f, Vector4f(3.0f, 1.0f, 0.25f, 1.0f)}, {1.0f, Vector4f(0.25f, 0.5f, 2.0f, 0.0f)}};
    }

    inline Array Operations(const VfxEffectDesc &initial, const VfxEffectDesc &expected)
    {
        const auto body = Json(EncodeVfxEffect(expected));
        const auto &trail = body.AsObject().at("emitters").AsArray().front().AsObject().at("renderers").AsArray().front().AsObject().at("trail");
        Array operations{Set(initial, "type", Value("trail"))};
        for (const String field: {"width", "sample_interval", "min_distance", "max_points", "point_lifetime", "uv_distance", "teleport_distance",
                                 "width_over_length", "color_over_age"})
            operations.push_back(Set(initial, "trail." + field, trail.AsObject().at(field)));
        return operations;
    }

    inline Vector<String> RunRegistry(Editor::EditorAutomationService &service, const std::filesystem::path &output)
    {
        const auto described = Invoke(service, "vfx.describe", {});
        Require(described._success && Editor::AutomationJson::Write(described._data).find("trail_contract") != String::npos,
                "public discovery reports the executable finite Trail contract");
        const VfxEffectDesc initial = Initial(true);
        const Guid guid = Create(service, "project://Vfx/TrailRegistry.alasset", initial);
        const String before = Canonical(guid);
        Require(before == EncodeVfxEffect(initial), "public create and inspect preserve a zero-particle Trail asset");
        const auto before_state = Inspect(service, guid);
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        Array rejected;
        const auto reject = [&](Array operations, const char *label, const char *expected_code = "")
        {
            const auto result = Patch(service, guid, std::move(operations));
            Require(!result._success, label);
            if (StringView(expected_code).size() != 0u)
                Require(result._error._code == expected_code, "unsupported Trail capability reports its specific rejection code");
            const auto after = Inspect(service, guid);
            Require(Canonical(guid) == before && after.at("revision") == before_state.at("revision") &&
                            after.at("snapshot_revision") == before_state.at("snapshot_revision") &&
                            Editor::EditorCommandManager::Get().UndoCount() == history,
                    "rejected Trail patch preserves the complete asset, revisions and history");
            rejected.emplace_back(Value(Body{{"case", Value(label)}, {"code", Value(result._error._code)}}));
        };
        reject({Set(initial, "trail.width", Value(0.2)), Set(initial, "trail.max_points", Value(1))}, "atomic invalid Trail capacity");
        reject({Set(initial, "trail.max_points", Value("64"))}, "typed Trail integer rejects a string");
        reject({Set(initial, "trail.space", Value("local"))}, "local Trail space is explicitly unsupported", "unsupported_trail_space");
        reject({Set(initial, "trail.mode", Value("per_particle"))}, "per-particle Trail mode is explicitly unsupported", "unsupported_trail_mode");
        reject({Set(initial, "trail.uv_mode", Value("normalized"))}, "non-distance Trail UV mode is explicitly unsupported", "unsupported_trail_uv");
        reject({Set(initial, "trail.unknown", Value(1))}, "unknown Trail field is not silently ignored");
        VfxEffectDesc expected = initial;
        SetExpected(expected);
        Require(Patch(service, guid, Operations(initial, expected))._success && Canonical(guid) == EncodeVfxEffect(expected) &&
                        Editor::EditorCommandManager::Get().UndoCount() == history + 1u, "one structured Trail patch creates exactly one command");
        const auto emitter_id = initial._emitters.front()._id.ToString();
        const auto renderer_id = initial._emitters.front()._renderers.front()._id.ToString();
        const auto stale = Invoke(service, "vfx.patch", {{"asset_guid", Value(guid.ToString())}, {"expected_revision", before_state.at("revision")},
                                                        {"expected_snapshot_revision", before_state.at("snapshot_revision")},
                                                        {"operations", Value(Array{Set(initial, "trail.width", Value(0.3))})}});
        Require(!stale._success && Canonical(guid) == EncodeVfxEffect(expected) &&
                        Editor::EditorCommandManager::Get().UndoCount() == history + 1u, "stale Trail revision cannot overwrite the published asset");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(guid) == before, "Trail Undo restores the whole prior description");
        Require(Invoke(service, "editor.redo", {})._success && Canonical(guid) == EncodeVfxEffect(expected), "Trail Redo restores all authored fields");
        const auto state = Inspect(service, guid);
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(guid.ToString())}, {"expected_revision", state.at("revision")}})._success &&
                        AssetSystem::Get().ReloadAsset(guid) && Canonical(guid) == EncodeVfxEffect(expected),
                "Trail asset persists and reloads through the normal handler without changing stable IDs");
        std::ofstream trace(output / "trail-registry-trace.json", std::ios::binary);
        trace << Editor::AutomationJson::Write(Value(Body{{"describe", described._data}, {"final", Value(Inspect(service, guid))},
                                                         {"rejections", Value(std::move(rejected))}, {"stale_rejected", Value(true)},
                                                         {"one_command_undo_redo", Value(true)}, {"save_reload", Value(true)},
                                                         {"emitter_id", Value(emitter_id)}, {"renderer_id", Value(renderer_id)}}));
        Require(trace.good(), "Trail registry trace is written");
        return {"Trail public discovery/create/strict atomic and revision rejection", "Trail one-command Undo/Redo and stable save/reload"};
    }

    inline Vector<String> RunGui(Editor::EditorAutomationService &service, const std::filesystem::path &output,
                                 Ref<Editor::VfxAssetEditor> *held_editor = nullptr)
    {
        const VfxEffectDesc initial = Initial(false);
        const Guid guid = Create(service, "project://Vfx/TrailGui.alasset", initial);
        auto editor = std::dynamic_pointer_cast<Editor::VfxAssetEditor>(Editor::AssetEditorRegistry::Get().CreateEditor(guid));
        Require(editor != nullptr, "registered production VFX asset editor opens");
        editor->Update(0.0f);
        const auto find = [&](const String &name)
        {
            UI::UIElement *found = nullptr;
            const auto visit = [&](auto &&self, UI::UIElement *node) -> void
            {
                if (!node || found)
                    return;
                if (node->Name() == name)
                {
                    found = node;
                    return;
                }
                for (const auto &child: node->GetChildren())
                    self(self, child.get());
            };
            visit(visit, editor->ContentWidget()->Root());
            Require(found != nullptr, "named production Trail control exists");
            return found;
        };
        const String prefix = "Vfx.Field.emitters/0/renderers/0/";
        const auto input = [&](const String &path, const String &text)
        {
            auto *field = dynamic_cast<UI::InputBlock *>(find(prefix + path));
            Require(field != nullptr, "Trail numeric field is a real InputBlock");
            field->SetContent(text, true);
        };
        const auto action = [&](const char *name)
        {
            auto *control = find(name);
            UI::UIEvent event{};
            event._type = UI::UIEvent::EType::kMouseClick;
            event._target = control;
            event._current_target = control;
            control->OnEvent(event);
            Require(event._is_handled, "production Trail toolbar callback handles the synthetic event");
            editor->Update(0.0f);
        };
        const String before = Canonical(guid);
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        auto *type = dynamic_cast<UI::Dropdown *>(find(prefix + "type"));
        Require(type != nullptr, "output type uses the production Dropdown");
        type->SetSelectedIndex(4, true);
        Require(type->GetSelectedText() == "trail", "Trail is the fifth executable GUI output choice");
        auto *space = dynamic_cast<UI::Dropdown *>(find(prefix + "trail/space"));
        Require(space != nullptr && space->GetSelectedText() == "world" && !space->IsInteractiveEnabled(),
                "finite Trail exposes only its supported world-space choice");
        input("trail/width", "0.2");
        input("trail/sample_interval", "0.05");
        input("trail/min_distance", "0.02");
        input("trail/max_points", "64");
        input("trail/point_lifetime", "0.75");
        input("trail/uv_distance", "0.5");
        input("trail/teleport_distance", "4");
        Require(find("Vfx.Curve.emitters/0/renderers/0/trail/width_over_length") &&
                        find("Vfx.Curve.emitters/0/renderers/0/trail/color_over_age"), "Trail width and color use real shared curve/gradient controls");
        input("trail/width_over_length/0/t", "0.1");
        input("trail/width_over_length/0/value", "0.25");
        input("trail/width_over_length/1/value", "1.5");
        input("trail/color_over_age/0/color/0", "3");
        input("trail/color_over_age/0/color/2", "0.25");
        input("trail/color_over_age/1/color/0", "0.25");
        input("trail/color_over_age/1/color/1", "0.5");
        input("trail/color_over_age/1/color/2", "2");
        input("trail/color_over_age/1/color/3", "0");
        Require(editor->HasDraft() && Canonical(guid) == before && Editor::EditorCommandManager::Get().UndoCount() == history,
                "Trail controls prepare only a local draft until Apply");
        VfxEffectDesc expected = initial;
        SetExpected(expected);
        const String final = EncodeVfxEffect(expected);
        action("Vfx.Apply");
        Require(!editor->HasDraft() && Canonical(guid) == final && Editor::EditorCommandManager::Get().UndoCount() == history + 1u,
                "one GUI Apply publishes all Trail fields through one shared command");
        action("Vfx.Undo");
        Require(Canonical(guid) == before, "GUI Trail Undo restores the complete prior output");
        action("Vfx.Redo");
        Require(Canonical(guid) == final, "GUI Trail Redo restores all curve, gradient and numeric fields");
        const Guid agent_guid = Create(service, "project://Vfx/TrailAgentParity.alasset", initial);
        Require(Patch(service, agent_guid, Operations(initial, expected))._success && Canonical(agent_guid) == final && Canonical(guid) == final,
                "same-ID GUI and Agent Trail creation produces identical canonical content");
        const auto valid_history = Editor::EditorCommandManager::Get().UndoCount();
        input("trail/width", "-1");
        action("Vfx.Apply");
        Require(editor->HasDraft() && Canonical(guid) == final && Editor::EditorCommandManager::Get().UndoCount() == valid_history,
                "invalid GUI Trail width is rejected without publication or history mutation");
        editor->CancelDraft();
        editor->Update(0.0f);
        Require(!Patch(service, agent_guid, {Set(initial, "trail.space", Value("local"))})._success && Canonical(agent_guid) == final,
                "Agent cannot silently select unsupported local Trail space");
        Require(editor->Save(), "GUI Trail saves through the normal shared asset path");
        const auto agent_state = Inspect(service, agent_guid);
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(agent_guid.ToString())}, {"expected_revision", agent_state.at("revision")}})._success,
                "Agent parity Trail saves through the public Registry");
        editor->Close();
        Require(AssetSystem::Get().ReloadAsset(guid) && AssetSystem::Get().ReloadAsset(agent_guid) && Canonical(guid) == final &&
                        Canonical(agent_guid) == final, "GUI and Agent Trail documents reload with the same IDs and complete semantics");
        editor = std::dynamic_pointer_cast<Editor::VfxAssetEditor>(Editor::AssetEditorRegistry::Get().CreateEditor(guid));
        Require(editor && editor->GetDraft() == Json(final), "saved Trail reopens in the production GUI");
        editor->Update(0.0f);
        auto *motion = dynamic_cast<UI::InputBlock *>(find("Vfx.MotionX"));
        Require(motion != nullptr, "Preview motion uses a production numeric control");
        const auto before_motion = editor->PreviewStatus();
        motion->SetContent("1", true);
        editor->Update(0.0f);
        const auto after_motion = editor->PreviewStatus();
        Require(!editor->HasDraft() && Canonical(guid) == final && after_motion._tick == before_motion._tick &&
                        after_motion._generation == before_motion._generation,
                "motion callback only queues frontend work and never authors or advances VFX here");
        std::ofstream trace(output / "trail-gui-agent-parity.json", std::ios::binary);
        trace << Editor::AutomationJson::Write(Value(Body{{"gui", Value(Inspect(service, guid))}, {"agent", Value(Inspect(service, agent_guid))},
                                                         {"motion_x", Value(1.0f)}, {"synthetic_callbacks", Value(true)}, {"native_input", Value(false)},
                                                         {"visual_acceptance", Value(false)}, {"zero_particle_trajectory_asset", Value(true)}}));
        Require(trace.good(), "Trail GUI parity trace is written");
        if (held_editor != nullptr)
            *held_editor = editor;
        else
            editor->Close();
        return {"real Trail output/numeric/curve/gradient controls publish one shared command", "same-ID GUI/Agent Trail Undo/Redo and save/reload parity",
                "preview motion callback queues work for frontend upload with zero particle emissions"};
    }
}// namespace Ailu::Tests::VfxTrailEditorSmoke
