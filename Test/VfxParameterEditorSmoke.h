#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"

#include "VfxMeshEditorSmoke.h"
#include <cmath>
#include "Scene/Scene.h"
#include "Scene/Components/VfxComponents.h"

namespace Ailu::Tests::VfxParameterEditorSmoke
{
    using namespace VfxMeshEditorSmoke;

    inline VfxEffectDesc Initial()
    {
        VfxEffectDesc description;
        auto &emitter = description._emitters.front();
        emitter._name = "Typed gameplay effect";
        emitter._space = EVfxSimulationSpace::kWorld;
        emitter._capacity = 256u;
        emitter._duration = 2.0f;
        emitter._emission._rate = 30.0f;
        emitter._emission._bursts = {{0.0f, 1u}};
        emitter._initialize._speed = {0.0f, 0.0f};
        emitter._initialize._size_x = emitter._initialize._size_y = {0.2f, 0.2f};
        emitter._initialize._lifetime = {2.0f, 2.0f};
        VfxParameterDesc size;
        size._name = "Size";
        size._default_value._value.x = 1.0f;
        size._maximum = 8.0f;
        size._unit = "multiplier";
        size._bindings = {{emitter._id, EVfxParameterTarget::kSizeMultiplier}};
        VfxParameterDesc tint;
        tint._name = "Tint";
        tint._type = tint._default_value._type = EVfxParameterType::kColor;
        tint._default_value._value = Vector4f(1.0f);
        tint._maximum = 8.0f;
        tint._unit = "linear RGBA";
        tint._bindings = {{emitter._id, EVfxParameterTarget::kColorMultiplier}};
        VfxParameterDesc velocity;
        velocity._name = "Velocity";
        velocity._type = velocity._default_value._type = EVfxParameterType::kVector;
        velocity._default_value._value = Vector4f(0.0f);
        velocity._minimum = -8.0f;
        velocity._maximum = 8.0f;
        velocity._unit = "units/s, birth only";
        velocity._bindings = {{emitter._id, EVfxParameterTarget::kBirthVelocity}};
        VfxParameterDesc enabled;
        enabled._name = "Enabled";
        enabled._type = enabled._default_value._type = EVfxParameterType::kBool;
        enabled._default_value._bool_value = true;
        enabled._minimum = 0.0f;
        enabled._maximum = 1.0f;
        enabled._bindings = {{emitter._id, EVfxParameterTarget::kEmissionEnabled}};
        description._parameters = {size, tint, velocity, enabled};
        return description;
    }

    inline Value Parameter(const VfxEffectDesc &description, size_t index)
    {
        return Json(EncodeVfxEffect(description)).AsObject().at("parameters").AsArray()[index];
    }

    inline Value Replace(const VfxEffectDesc &description, size_t index)
    {
        return Value(Body{{"op", Value("replace_parameter")}, {"parameter", Parameter(description, index)}});
    }

    inline void RunRuntimeControl(Editor::EditorAutomationService &service, const Guid &guid, const VfxEffectDesc &description)
    {
        auto scene = MakeRef<SceneManagement::Scene>("ParameterRegistryFixture", false);
        scene->SetAssetGuid(Guid::Generate());
        auto &manager = SceneManagement::SceneMgr::Get();
        manager.OpenTemporaryScene(scene);
        struct SceneCleanup
        {
            Ref<SceneManagement::Scene> _scene;
            ~SceneCleanup()
            {
                SceneManagement::SceneMgr::Get().CloseTemporaryScene();
                SceneManagement::SceneShutdownContext context;
                _scene->Shutdown(context);
            }
        } cleanup{scene};
        auto &registry = scene->GetRegister();
        const auto first = scene->AddObject("RegistryParameterFirst"), second = scene->AddObject("RegistryParameterSecond");
        for (const auto entity: {first, second})
        {
            auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
            component._asset_guid = guid;
            component._play_on_awake = false;
        }
        const auto control = [&](ECS::Entity entity, const char *action, const char *parameter, Value value = Value{})
        {
            Body arguments{{"scene_guid", Value(scene->AssetGuid().ToString())}, {"entity_guid", Value(scene->GetEntityGuid(entity).ToString())},
                           {"action", Value(action)}};
            if (parameter)
            {
                arguments.emplace("parameter_id", Value(parameter));
                if (!value.IsNull())
                    arguments.emplace("value", std::move(value));
            }
            return Invoke(service, "vfx.control", std::move(arguments));
        };
        Require(control(first, "play", nullptr)._success && control(second, "play", nullptr)._success, "public Agent starts two same-asset instances");
        manager.LateUpdate(1.0f / 60.0f, 0.0f);
        const String id = description._parameters.front()._id.ToString();
        const auto queued = control(first, "set_parameter", id.c_str(), Value(3.0));
        Require(queued._success && queued._data.AsObject().at("runtime").AsObject().at("parameters").AsArray().front().AsObject().at("has_pending").AsBool(),
                "public instance control reports a pending typed value");
        Require(!control(first, "set_parameter", id.c_str(), Value(true))._success &&
                        !control(first, "set_parameter", id.c_str(), Value(std::nextafter(8.0, 9.0)))._success,
                "public runtime control rejects wrong types and raw f64 values over the declared range");
        Require(control(first, "pause", nullptr)._success, "public instance pause");
        manager.LateUpdate(1.0f / 60.0f, 0.0f);
        const auto paused = Invoke(service, "vfx.inspect_runtime", {{"scene_guid", Value(scene->AssetGuid().ToString())},
                                                                   {"entity_guid", Value(scene->GetEntityGuid(first).ToString())}});
        Require(paused._success && paused._data.AsObject().at("parameters").AsArray().front().AsObject().at("has_pending").AsBool(),
                "paused public instance keeps the override pending");
        Require(control(first, "resume", nullptr)._success, "public instance resume");
        manager.LateUpdate(1.0f / 60.0f, 0.0f);
        auto *system = registry.GetSystem<ECS::VfxSystem>();
        Vector<VfxParticleSample> first_samples, second_samples;
        String error;
        Require(system->Sample(registry, first, Guid::EmptyGuid(), 16u, first_samples, error) &&
                        system->Sample(registry, second, Guid::EmptyGuid(), 16u, second_samples, error) &&
                        !first_samples.empty() && !second_samples.empty() && std::abs(first_samples.front()._size.x - 0.6f) < 1e-6f &&
                        std::abs(second_samples.front()._size.x - 0.2f) < 1e-6f, "public Agent override commits to only the selected instance");
        Require(control(first, "clear_parameter", id.c_str())._success, "public instance clear queues its asset default");
        manager.LateUpdate(1.0f / 60.0f, 0.0f);
        Require(system->Sample(registry, first, Guid::EmptyGuid(), 16u, first_samples, error) &&
                        std::abs(first_samples.front()._size.x - 0.2f) < 1e-6f && Canonical(guid) == EncodeVfxEffect(description),
                "public clear restores the default without authoring the shared asset");
    }

    inline Vector<String> RunRegistry(Editor::EditorAutomationService &service, const std::filesystem::path &output)
    {
        const VfxEffectDesc initial = Initial();
        VfxEffectDesc empty = initial;
        empty._parameters.clear();
        const Guid guid = Create(service, "project://Vfx/ParametersRegistry.alasset", empty);
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        Array operations;
        for (size_t index = 0u; index < initial._parameters.size(); ++index)
            operations.emplace_back(Body{{"op", Value("add_parameter")}, {"parameter", Parameter(initial, index)}});
        Require(Patch(service, guid, operations)._success && Canonical(guid) == EncodeVfxEffect(initial), "add four typed parameters through public patch");
        const auto state = Inspect(service, guid);
        const String before = Canonical(guid);
        Value invalid = Parameter(initial, 0u);
        invalid.Object().at("default") = Value(9.0);
        Require(!Patch(service, guid, {Value(Body{{"op", Value("replace_parameter")}, {"parameter", invalid}})})._success && Canonical(guid) == before &&
                        Inspect(service, guid).at("revision") == state.at("revision"), "invalid parameter edit is atomic and preserves revisions");
        Value precision = Parameter(initial, 0u);
        precision.Object().at("default") = Value(std::nextafter(8.0, 9.0));
        Require(!Patch(service, guid, {Value(Body{{"op", Value("replace_parameter")}, {"parameter", precision}})})._success &&
                        Canonical(guid) == before, "raw f64 boundary survives public Authoring parsing before validation");
        Require(!Patch(service, guid, {operations.front()})._success && Canonical(guid) == before, "duplicate parameter ID rejected atomically");
        const auto stale = Invoke(service, "vfx.patch", {{"asset_guid", Value(guid.ToString())}, {"expected_revision", Value(0u)},
                {"expected_snapshot_revision", Value(0u)}, {"operations", Value(Array{Replace(initial, 0u)})}});
        Require(!stale._success && Canonical(guid) == before, "stale authoring revision rejected");
        Require(Patch(service, guid, {Value(Body{{"op", Value("remove_parameter")},
                    {"parameter_id", Value(initial._parameters[3]._id.ToString())}})})._success, "remove parameter by stable ID");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(guid) == before, "Undo restores all typed declarations and IDs");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(guid) == EncodeVfxEffect(empty), "one add patch is one undoable command");
        Require(Invoke(service, "editor.redo", {})._success && Canonical(guid) == before, "Redo restores typed definitions");
        Require(Editor::EditorCommandManager::Get().UndoCount() == history + 1u, "failed patches never create history");
        const auto saved = Inspect(service, guid);
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(guid.ToString())}, {"expected_revision", saved.at("revision")}})._success,
                "typed declarations persist through normal handler");
        Require(AssetSystem::Get().ReloadAsset(guid) && Canonical(guid) == before, "typed stable definitions reload");
        RunRuntimeControl(service, guid, initial);
        std::ofstream(output / "parameters-authoring.json", std::ios::binary) << Editor::AutomationJson::Write(Value(saved));
        return {"public typed parameter add/replace/remove and strict atomic rejection", "stable IDs, command history, Undo/Redo and save/reload"};
    }

    inline Vector<String> RunGui(Editor::EditorAutomationService &service, const std::filesystem::path &output,
                                 Ref<Editor::VfxAssetEditor> *held_editor = nullptr)
    {
        const VfxEffectDesc initial = Initial();
        const Guid guid = Create(service, "project://Vfx/ParametersGui.alasset", initial);
        auto editor = std::dynamic_pointer_cast<Editor::VfxAssetEditor>(Editor::AssetEditorRegistry::Get().CreateEditor(guid));
        Require(editor != nullptr, "typed parameter production editor opens");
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
                for (const auto &child: node->GetChildren())
                    self(self, child.get());
            };
            visit(visit, editor->ContentWidget()->Root());
            Require(found != nullptr, "named production parameter control exists");
            return found;
        };
        const auto input = [&](const String &path, const char *text)
        {
            auto *control = dynamic_cast<UI::InputBlock *>(find("Vfx.Field." + path));
            Require(control != nullptr, "typed default is a real native numeric input");
            control->SetContent(text, true);
        };
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        input("parameters/0/default", "1.5garbage");
        Require(!editor->ApplyDraft() && Canonical(guid) == EncodeVfxEffect(initial) &&
                        Editor::EditorCommandManager::Get().UndoCount() == history, "parameter default input rejects trailing garbage without publication");
        input("parameters/0/default", "1.5");
        input("parameters/1/default/0", "2");
        input("parameters/1/default/1", "0.25");
        input("parameters/1/default/2", "0.5");
        input("parameters/1/default/3", "0.75");
        input("parameters/2/default/0", "0.1");
        auto *binding = dynamic_cast<UI::Dropdown *>(find("Vfx.Field.parameters/2/bindings/0/emitter_id"));
        Require(binding && binding->GetSelectedText() == initial._emitters.front()._name, "binding selects real emitter by stable ID");
        auto *type = dynamic_cast<UI::Dropdown *>(find("Vfx.Field.parameters/3/type"));
        Require(type && type->GetSelectedText() == "bool" && dynamic_cast<UI::CheckBox *>(find("Vfx.Field.parameters/3/default")),
                "bool parameter has a real type selector and checkbox");
        Require(Canonical(guid) == EncodeVfxEffect(initial) && editor->HasDraft(), "default edits remain local until Apply");
        Require(editor->ApplyDraft(), "one production Apply commits typed defaults");
        VfxEffectDesc expected = initial;
        expected._parameters[0]._default_value._value.x = 1.5f;
        expected._parameters[1]._default_value._value = Vector4f(2.0f, 0.25f, 0.5f, 0.75f);
        expected._parameters[2]._default_value._value.x = 0.1f;
        const String final = EncodeVfxEffect(expected);
        Require(Canonical(guid) == final && Editor::EditorCommandManager::Get().UndoCount() == history + 1u, "GUI parameter publication is one command");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(guid) == EncodeVfxEffect(initial), "GUI typed edit Undo");
        Require(Invoke(service, "editor.redo", {})._success && Canonical(guid) == final, "GUI typed edit Redo");
        const Guid agent_guid = Create(service, "project://Vfx/ParametersAgentParity.alasset", initial);
        Array operations;
        for (size_t index = 0u; index < expected._parameters.size(); ++index)
            operations.push_back(Replace(expected, index));
        Require(Patch(service, agent_guid, operations)._success && Canonical(agent_guid) == final, "same-ID GUI and Agent canonical definitions match");
        editor->Update(0.0f);
        const auto before = editor->PreviewStatus();
        const auto override_name = "Vfx.Parameter." + expected._parameters[0]._id.ToString() + ".0";
        auto *override_input = dynamic_cast<UI::InputBlock *>(find(override_name));
        Require(override_input != nullptr, "ephemeral Preview override uses a native input");
        override_input->SetContent("2garbage", true);
        override_input->SetContent("8.000000000000002", true);
        Require(!editor->HasDraft() && Canonical(guid) == final, "invalid Preview input never authors an asset");
        override_input->SetContent("2", true);
        Require(!editor->HasDraft() && Canonical(guid) == final && editor->PreviewStatus()._tick == before._tick,
                "instance override callback only queues frontend work without asset or simulation mutation");
        Require(editor->Save(), "GUI saves typed declarations through shared handler");
        std::ofstream(output / "parameters-gui-agent-parity.json", std::ios::binary)
                << Editor::AutomationJson::Write(Value(Body{{"gui", Value(Inspect(service, guid))}, {"agent", Value(Inspect(service, agent_guid))},
                    {"size_parameter_id", Value(expected._parameters[0]._id.ToString())}, {"tint_parameter_id", Value(expected._parameters[1]._id.ToString())},
                    {"velocity_parameter_id", Value(expected._parameters[2]._id.ToString())},
                    {"enabled_parameter_id", Value(expected._parameters[3]._id.ToString())},
                    {"synthetic_callbacks", Value(true)}, {"physical_input", Value(false)}}));
        if (held_editor)
            *held_editor = editor;
        else
            editor->Close();
        return {"four typed asset defaults use production native controls and one shared command", "same-ID GUI/Agent canonical and Undo/Redo parity",
                "Preview instance override callback queues independently of asset authoring"};
    }
}
