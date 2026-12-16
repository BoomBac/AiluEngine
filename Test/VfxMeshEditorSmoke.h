#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/VfxAuthoring.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "Editors/VfxAssetEditor.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/Widget.h"
#include "Widgets/AssetEditorRegistry.h"
#include "Vfx/VfxAsset.h"
#include <iterator>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace Ailu::Tests::VfxMeshEditorSmoke
{
    using Value = Editor::AutomationValue;
    using Body = Editor::AutomationObject;
    using Array = Editor::AutomationArray;

    inline void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(String("VfxMeshSmoke: ") + message);
    }

    inline Value Json(const String &text)
    {
        Value value;
        Require(Editor::AutomationJson::Read(text, value), "parse JSON");
        return value;
    }

    inline Editor::AutomationResult Invoke(Editor::EditorAutomationService &service, StringView method, Body arguments)
    {
        Editor::AutomationRequest request;
        request._method = method;
        request._arguments = std::move(arguments);
        const auto permissions = Editor::AutomationPermissionSet::All();
        Editor::EditorAutomationContext context;
        context._request = &request._context;
        context._policy = &permissions;
        context._registry = &service.Registry();
        return service.Registry().Invoke(method, context, request._arguments);
    }

    inline String Canonical(const Guid &guid)
    {
        VfxEffectDesc description;
        String error;
        Require(Editor::VfxAuthoring::ReadDescription(guid, description, error), "read canonical description");
        return EncodeVfxEffect(description);
    }

    inline Body Inspect(Editor::EditorAutomationService &service, const Guid &guid)
    {
        const auto result = Invoke(service, "asset.inspect", {{"asset_guid", Value(guid.ToString())}});
        Require(result._success, "asset.inspect");
        return result._data.AsObject();
    }

    inline Editor::AutomationResult Patch(Editor::EditorAutomationService &service, const Guid &guid, Array operations)
    {
        const auto state = Inspect(service, guid);
        return Invoke(service, "vfx.patch", {{"asset_guid", Value(guid.ToString())}, {"expected_revision", state.at("revision")},
                                            {"expected_snapshot_revision", state.at("snapshot_revision")}, {"operations", Value(std::move(operations))}});
    }

    inline Value Set(const VfxEffectDesc &description, const String &path, Value value)
    {
        const auto &emitter = description._emitters.front();
        return Value(Body{{"op", Value("set")}, {"emitter_id", Value(emitter._id.ToString())},
                          {"renderer_id", Value(emitter._renderers.front()._id.ToString())}, {"path", Value(path)}, {"value", std::move(value)}});
    }

    inline Guid Create(Editor::EditorAutomationService &service, const String &uri, const VfxEffectDesc &description)
    {
        const auto result = Invoke(service, "asset.create", {{"kind", Value("vfx")}, {"asset_path", Value(uri)},
                                                            {"vfx", Json(EncodeVfxEffect(description))}});
        Require(result._success, "asset.create Mesh fixture");
        return Guid(result._data.AsObject().at("asset_guid").AsString());
    }

    inline Vector<String> RunRegistry(Editor::EditorAutomationService &service, const std::filesystem::path &output)
    {
        auto &resources = AssetSystem::Get();
        // An empty Mesh cannot supply the durable .almesh source required even by Create's describe-only path.
        // Build real CPU geometry through setters/BuildDerivedData; Apply/CreateFromData would also upload GPU resources.
        const auto mesh_fixture = MakeRef<Render::Mesh>("MeshFixture");
        const std::array<Vector3f, 3u> vertices = {{{-0.5f, -0.5f, 0.0f}, {0.5f, -0.5f, 0.0f}, {0.0f, 0.5f, 0.0f}}};
        const std::array<Vector3f, 3u> normals = {{{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}}};
        const std::array<Vector2f, 3u> uvs = {{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f}}};
        const std::array<u32, 3u> indices = {0u, 1u, 2u};
        const AABB triangle_bounds(Vector3f(-0.5f, -0.5f, 0.0f), Vector3f(0.5f, 0.5f, 0.0f));
        const std::array<AABB, 3u> bounds = {triangle_bounds, triangle_bounds, triangle_bounds};
        mesh_fixture->SetVertices(std::span<const Vector3f>(vertices));
        mesh_fixture->SetNormals(std::span<const Vector3f>(normals));
        mesh_fixture->SetUVs(std::span<const Vector2f>(uvs));
        mesh_fixture->AddSubmesh(std::span<const u32>(indices));
        mesh_fixture->AddSubmesh(std::span<const u32>(indices));
        mesh_fixture->SetBounds(std::span<const AABB>(bounds));
        mesh_fixture->BuildDerivedData();
        Require(mesh_fixture->GetVertexBuffer() == nullptr && mesh_fixture->SubmeshCount() == 2u, "CPU-only durable Mesh has no GPU buffer");
        const auto mesh_created = resources.Authoring().CreateAndSave("project://Vfx/MeshFixture.alasset", mesh_fixture, false);
        const auto wrong_created = resources.Authoring().Create("project://Vfx/MeshWrongType.alasset", MakeRef<Render::Material>(nullptr, "WrongMesh"), false);
        std::ofstream(output / "mesh-resource-fixture.json", std::ios::binary)
                << Editor::AutomationJson::Write(Value(Body{
                        {"mesh", Value(Body{{"success", Value(mesh_created._success)}, {"code", Value(mesh_created._code)},
                                            {"message", Value(mesh_created._message)}})},
                        {"wrong_type", Value(Body{{"success", Value(wrong_created._success)}, {"code", Value(wrong_created._code)},
                                                  {"message", Value(wrong_created._message)}})},
                        {"geometry", Value("two CPU triangle submeshes, durable .almesh source; no GPU upload")}}));
        if (!mesh_created._success || !wrong_created._success)
        {
            throw std::runtime_error("VfxMeshSmoke resource registration: mesh=" + mesh_created._code + ": " + mesh_created._message +
                                     "; wrong_type=" + wrong_created._code + ": " + wrong_created._message);
        }
        Require(std::filesystem::is_regular_file(AssetSystem::GetResSysPath("project://Vfx/MeshFixture.alasset.almesh")),
                "CPU Mesh persists its real durable geometry sidecar");
        const auto described = Invoke(service, "vfx.describe", {});
        Require(described._success && Editor::AutomationJson::Write(described._data).find("mesh_contract") != String::npos,
                "discover executable Mesh schema and contract");
        VfxEffectDesc description;
        auto &renderer = description._emitters.front()._renderers.front();
        renderer._type = EVfxRendererType::kMesh;
        renderer._mesh_guid = mesh_created._guid;
        renderer._mesh_scale = {0.5f, 2.0f, 1.0f};
        renderer._mesh_rotation_degrees = {15.0f, 30.0f, 45.0f};
        renderer._mesh_alignment = EVfxMeshAlignment::kVelocity;
        const Guid guid = Create(service, "project://Vfx/MeshRegistry.alasset", description);
        const String initial = Canonical(guid);
        Require(initial == EncodeVfxEffect(description), "create/inspect retains complete Mesh semantics");
        const auto before = Inspect(service, guid);
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        Require(!Patch(service, guid, {Set(description, "mesh_scale", Value(Array{Value(2), Value(3), Value(4)})),
                                       Set(description, "mesh_guid", Value(wrong_created._guid.ToString()))})._success,
                "atomic Mesh patch rejects a registered wrong-type resource");
        Require(!Patch(service, guid, {Set(description, "mesh_guid", Value(Guid::Generate().ToString()))})._success,
                "unregistered Mesh resource rejected");
        const auto after_reject = Inspect(service, guid);
        Require(Canonical(guid) == initial && before.at("revision") == after_reject.at("revision") &&
                    before.at("snapshot_revision") == after_reject.at("snapshot_revision") &&
                    Editor::EditorCommandManager::Get().UndoCount() == history, "rejected patch preserves content/revisions/history");
        const auto changed = Patch(service, guid, {Set(description, "mesh_scale", Value(Array{Value(2), Value(3), Value(4)})),
                                                  Set(description, "mesh_rotation_degrees", Value(Array{Value(0), Value(90), Value(0)})),
                                                  Set(description, "mesh_submesh", Value(1)), Set(description, "mesh_alignment", Value("world"))});
        Require(changed._success && Editor::EditorCommandManager::Get().UndoCount() == history + 1u, "one Mesh patch produces one command");
        renderer._mesh_scale = {2.0f, 3.0f, 4.0f};
        renderer._mesh_rotation_degrees = {0.0f, 90.0f, 0.0f};
        renderer._mesh_submesh = 1u;
        renderer._mesh_alignment = EVfxMeshAlignment::kWorld;
        const String final = EncodeVfxEffect(description);
        Require(Canonical(guid) == final, "normalized structured Mesh patch matches typed semantics");
        Require(Invoke(service, "editor.undo", {})._success && Canonical(guid) == initial, "Mesh Undo restores complete previous output");
        Require(Invoke(service, "editor.redo", {})._success && Canonical(guid) == final, "Mesh Redo restores complete new output");
        const auto latest = Inspect(service, guid);
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(guid.ToString())}, {"expected_revision", latest.at("revision")}})._success,
                "save Mesh VFX");
        AssetDocumentHeader header;
        const auto document_path = AssetSystem::GetResSysPath("project://Vfx/MeshRegistry.alasset");
        Require(LoadAssetDocumentHeader(document_path, header), "read actual saved Header");
        Require(std::any_of(header._dependencies.begin(), header._dependencies.end(), [&](const auto &item) { return item._guid == mesh_created._guid; }),
                "saved Header retains Mesh runtime dependency");
        const auto dependencies = resources.Database().GetDependencies(guid);
        Require(std::any_of(dependencies._dependencies.begin(), dependencies._dependencies.end(),
                            [&](const auto &item) { return item._guid == mesh_created._guid; }), "publication installs Mesh runtime dependency");
        Require(resources.ReloadAsset(guid) && Canonical(guid) == final, "disk reload retains Mesh fields and stable IDs");
        std::ifstream input(std::filesystem::path(document_path), std::ios::binary);
        const String document((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        auto stripped = Json(document);
        stripped.Object().at("_header").Object()["_dependencies"] = Value(Array{});
        const auto collector_path = output / "mesh-body-dependency.alasset";
        std::ofstream(collector_path, std::ios::binary) << Editor::AutomationJson::Write(stripped);
        Build::BuildAssetNode node;
        node._guid = guid;
        node._type = VfxAsset::StaticType()->FullName();
        node._logical_path = collector_path.wstring();
        Vector<Build::BuildDiagnostic> diagnostics;
        Require(Build::BuildAssetGraphCollector::CollectDocumentReferences(collector_path.wstring(), node, diagnostics), "body dependency collector");
        Require(std::any_of(node._references.begin(), node._references.end(), [&](const auto &item) { return item._guid == mesh_created._guid; }),
                "build closure independently collects Mesh even with empty Header dependencies");
        std::ofstream(output / "mesh-registry-trace.json", std::ios::binary)
                << Editor::AutomationJson::Write(Value(Body{{"describe", described._data}, {"final", Value(Inspect(service, guid))},
                                                          {"atomic_reject", Value(true)}, {"header_dependency", Value(true)},
                                                          {"publication_dependency", Value(true)}, {"body_dependency", Value(true)}}));
        return {"Mesh discover/create/inspect/patch/atomic rejection and Undo/Redo", "Mesh save/reload and Header/publication/body dependencies"};
    }

    inline Vector<String> RunGui(Editor::EditorAutomationService &service, const std::filesystem::path &output,
                                 Ref<Editor::VfxAssetEditor> *held_editor = nullptr)
    {
        const auto mesh = Render::Mesh::s_cube.lock();
        Require(mesh != nullptr, "built-in cube exists");
        const Guid mesh_guid = AssetSystem::Get().GetAssetGuid(mesh.get());
        Require(!mesh_guid.IsEmpty(), "built-in cube has registered GUID");
        VfxEffectDesc initial;
        const Guid guid = Create(service, "project://Vfx/MeshGui.alasset", initial);
        auto editor = std::dynamic_pointer_cast<Editor::VfxAssetEditor>(Editor::AssetEditorRegistry::Get().CreateEditor(guid));
        Require(editor != nullptr, "registered native VFX editor");
        editor->Update(0.0f);
        auto find = [&](const String &name)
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
            Require(found != nullptr, "named production control exists");
            return found;
        };
        const String prefix = "Vfx.Field.emitters/0/renderers/0/";
        auto input = [&](const String &path, const String &text)
        {
            auto *field = dynamic_cast<UI::InputBlock *>(find(prefix + path));
            Require(field != nullptr, "production numeric InputBlock");
            field->SetContent(text, true);
        };
        auto action = [&](const char *name)
        {
            auto *control = find(name);
            UI::UIEvent event{};
            event._type = UI::UIEvent::EType::kMouseClick;
            event._target = control;
            event._current_target = control;
            control->OnEvent(event);
            Require(event._is_handled, "production toolbar callback");
            editor->Update(0.0f);
        };
        const String before = Canonical(guid);
        const auto history = Editor::EditorCommandManager::Get().UndoCount();
        auto *type = dynamic_cast<UI::Dropdown *>(find(prefix + "type"));
        auto *picker = dynamic_cast<UI::ObjectAssetDropdown *>(find(prefix + "mesh_guid"));
        auto *alignment = dynamic_cast<UI::Dropdown *>(find(prefix + "mesh_alignment"));
        Require(type && picker && alignment && picker->GetObjectType() == Render::Mesh::StaticType(), "typed Mesh picker and enum controls");
        type->SetSelectedIndex(3, true);
        Require(type->GetSelectedText() == "mesh", "Mesh is an available production output choice");
        picker->SetSelectedGuid(mesh_guid, true);
        alignment->SetSelectedIndex(1, true);
        Require(alignment->GetSelectedText() == "velocity", "velocity alignment choice");
        input("mesh_scale/0", "2");
        input("mesh_scale/1", "3");
        input("mesh_scale/2", "4");
        input("mesh_rotation_degrees/0", "15");
        input("mesh_rotation_degrees/1", "30");
        input("mesh_rotation_degrees/2", "45");
        input("mesh_submesh", "0");
        Require(editor->HasDraft() && Canonical(guid) == before && Editor::EditorCommandManager::Get().UndoCount() == history,
                "all Mesh production controls edit local draft only");
        VfxEffectDesc expected = initial;
        auto &renderer = expected._emitters.front()._renderers.front();
        renderer._type = EVfxRendererType::kMesh;
        renderer._mesh_guid = mesh_guid;
        renderer._mesh_alignment = EVfxMeshAlignment::kVelocity;
        renderer._mesh_scale = {2.0f, 3.0f, 4.0f};
        renderer._mesh_rotation_degrees = {15.0f, 30.0f, 45.0f};
        action("Vfx.Apply");
        Require(!editor->HasDraft() && Canonical(guid) == EncodeVfxEffect(expected) && Editor::EditorCommandManager::Get().UndoCount() == history + 1u,
                "Mesh Apply uses one shared command and exact typed semantics");
        action("Vfx.Undo");
        Require(Canonical(guid) == before, "GUI Undo restores complete output");
        action("Vfx.Redo");
        Require(Canonical(guid) == EncodeVfxEffect(expected), "GUI Redo restores complete Mesh output");
        const Guid agent_guid = Create(service, "project://Vfx/MeshAgentParity.alasset", initial);
        Require(Patch(service, agent_guid, {Set(initial, "type", Value("mesh")), Set(initial, "mesh_guid", Value(mesh_guid.ToString())),
                                            Set(initial, "mesh_alignment", Value("velocity")),
                                            Set(initial, "mesh_scale", Value(Array{Value(2), Value(3), Value(4)})),
                                            Set(initial, "mesh_rotation_degrees", Value(Array{Value(15), Value(30), Value(45)}))})._success,
                "Agent performs same Mesh creation through public registry");
        Require(Canonical(guid) == Canonical(agent_guid), "GUI/Agent canonical Mesh descriptions match including stable IDs");
        input("mesh_scale/0", "-1");
        action("Vfx.Apply");
        Require(editor->HasDraft() && Canonical(guid) == EncodeVfxEffect(expected), "GUI invalid Mesh scale rejected atomically");
        editor->CancelDraft();
        Require(editor->Save(), "save GUI Mesh asset");
        editor->Close();
        Require(AssetSystem::Get().ReloadAsset(guid) && Canonical(guid) == EncodeVfxEffect(expected), "GUI Mesh save/reload retains parity");
        editor = std::dynamic_pointer_cast<Editor::VfxAssetEditor>(Editor::AssetEditorRegistry::Get().CreateEditor(guid));
        Require(editor && editor->GetDraft() == Json(EncodeVfxEffect(expected)), "GUI reopens saved Mesh asset");
        if (held_editor != nullptr)
            *held_editor = editor;
        else
            editor->Close();
        std::ofstream(output / "mesh-gui-agent-parity.json", std::ios::binary)
                << Editor::AutomationJson::Write(Value(Body{{"gui", Value(Inspect(service, guid))}, {"agent", Value(Inspect(service, agent_guid))},
                                                          {"synthetic_callbacks", Value(true)}, {"native_input", Value(false)},
                                                          {"visual_acceptance", Value(false)}}));
        return {"real Mesh picker/output/alignment/numeric controls use one shared command", "GUI and Agent Mesh canonical/save/reload parity"};
    }
}// namespace Ailu::Tests::VfxMeshEditorSmoke
