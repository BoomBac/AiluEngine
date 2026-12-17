#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Interface/ImportSettings.h"
#include "Assets/AssetDatabase.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationSceneService.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Selection.h"
#include "Common/Undo.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Script/ScriptSystem.h"
#include "Render/Camera.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderPipeline.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Editor;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    u32 s_checks = 0u;

    class PlacementPipeline final : public Render::RenderPipeline
    {
    };

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        std::ofstream("checks.txt", std::ios::app) << (condition ? "PASS " : "FAIL ") << message << '\n';
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }

    AutomationValue Numbers(std::initializer_list<f64> values)
    {
        AutomationArray result;
        for (f64 value: values)
        {
            result.emplace_back(value);
        }
        return AutomationValue(std::move(result));
    }

    AutomationResult Invoke(EditorAutomationService &service, StringView method, const AutomationObject &arguments, bool writable = true)
    {
        const auto policy = writable ? AutomationPermissionSet::All() : AutomationPermissionSet::ReadOnly();
        EditorAutomationContext context;
        context._registry = &service.Registry();
        context._policy = &policy;
        return service.Registry().Invoke(method, context, arguments);
    }

    AutomationObject Arguments(const Scene &scene, const AssetRecord &mesh)
    {
        return {{"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
                {"expected_scene_revision", AutomationValue(scene.EditRevision())},
                {"mesh_guid", AutomationValue(mesh._guid.ToString())}};
    }

    void Reject(EditorAutomationService &service, Scene &scene, AutomationObject arguments, const char *message, bool writable = true)
    {
        const auto revision = scene.EditRevision();
        const auto structure = scene.StructureRevision();
        const auto entities = scene.EntityView();
        const auto selection = Selection::SelectedEntities();
        const auto undo = EditorCommandManager::Get().UndoCount();
        const auto redo = EditorCommandManager::Get().RedoCount();
        const auto result = Invoke(service, "scene.place_mesh", arguments, writable);
        Require(!result._success && !result._error._code.empty() && scene.EditRevision() == revision && scene.StructureRevision() == structure &&
                        scene.EntityView() == entities && Selection::SelectedEntities() == selection && EditorCommandManager::Get().UndoCount() == undo &&
                        EditorCommandManager::Get().RedoCount() == redo,
                message);
    }

    Ref<Render::Mesh> MakeMesh(const String &name)
    {
        auto mesh = MakeRef<Render::Mesh>(name);
        const std::array<Vector3f, 3> vertices{Vector3f(-2.0f, -1.0f, 0.0f), Vector3f(3.0f, -1.0f, 0.0f), Vector3f(0.0f, 4.0f, 0.0f)};
        const std::array<u32, 3> indices{0u, 1u, 2u};
        const AABB bounds(Vector3f(-2.0f, -1.0f, 0.0f), Vector3f(3.0f, 4.0f, 0.0f));
        const std::array<AABB, 2> all_bounds{bounds, bounds};
        mesh->SetVertices(vertices);
        mesh->SetVerticesCount(3u);
        mesh->AddSubmesh(indices);
        mesh->SetBounds(all_bounds);
        return mesh;
    }

    void CheckHierarchyRestore(Scene &scene)
    {
        auto &registry = scene.GetRegister();
        const auto old_parent = scene.AddObject("RestoreOldParent");
        const auto previous = scene.AddObject("RestorePrevious");
        const auto child = scene.AddObject("RestoreChild");
        const auto next = scene.AddObject("RestoreNext");
        const auto new_parent = scene.AddObject("RestoreNewParent");
        Require(scene.Reparent(previous, old_parent, false) && scene.Reparent(child, old_parent, false) &&
                        scene.Reparent(next, old_parent, false), "construct original sibling order");
        auto *transform = registry.GetComponent<ECS::TransformComponent>(child);
        Transform local = transform->_local_transform;
        local._position = Vector3f(3, 4, 5);
        transform->SetLocalTransform(local);
        const auto before = *registry.GetComponent<ECS::CHierarchy>(child);
        Require(before._prev_sibling == previous && before._next_sibling == next, "capture middle sibling insertion point");
        Require(scene.Reparent(child, new_parent, false) && scene.Reparent(next, new_parent, false), "move child and next temporarily");
        const auto pending = scene.AddObject("RestorePending");
        Require(scene.Reparent(pending, old_parent, false) && scene.Reparent(next, old_parent, false), "insert pending sibling between live anchors");
        scene.RemoveObject(pending);
        Require(scene.IsEntityPendingDelete(pending) && registry.IsAlive(pending), "pending sibling remains linked until the safe point");
        Transform changed = local;
        changed._position = Vector3f(9, 8, 7);
        registry.GetComponent<ECS::TransformComponent>(child)->SetLocalTransform(changed);
        Require(scene.RestoreHierarchy(child, before, &local), "restore ignores pending sibling when checking live anchors");
        const auto *links = registry.GetComponent<ECS::CHierarchy>(child);
        const auto *pending_links = registry.GetComponent<ECS::CHierarchy>(pending);
        Require(links->_parent == old_parent && links->_prev_sibling == previous && links->_next_sibling == pending &&
                        pending_links->_next_sibling == next && registry.IsAlive(pending) && scene.IsEntityPendingDelete(pending) &&
                        registry.GetComponent<ECS::TransformComponent>(child)->_local_transform._position == local._position,
                "restore preserves pending links, live order and local transform");
        Require(scene.Reparent(child, new_parent, false) && scene.Reparent(next, new_parent, false), "move the original live anchor");
        const auto current = *registry.GetComponent<ECS::CHierarchy>(child);
        const auto revision = scene.EditRevision();
        const auto structure_revision = scene.StructureRevision();
        Require(!scene.RestoreHierarchy(child, before, &local) && scene.EditRevision() == revision &&
                        scene.StructureRevision() == structure_revision, "moved live anchor rejects restore without changing revisions");
        links = registry.GetComponent<ECS::CHierarchy>(child);
        Require(links->_parent == current._parent && links->_prev_sibling == current._prev_sibling && links->_next_sibling == current._next_sibling,
                "failed restore leaves child links unchanged");
        scene.RemoveObject(old_parent);
        scene.RemoveObject(new_parent);
        scene.FixedUpdate(0.0f);
    }

    void CheckGroundRaycast(EditorAutomationService &automation, Scene &scene, const Ref<Render::Mesh> &mesh)
    {
        auto &registry = scene.GetRegister();
        const auto ground = scene.AddObject("RaycastGround");
        registry.AddComponent<ECS::StaticMeshComponent>(ground)._p_mesh = mesh;
        auto *transform = registry.GetComponent<ECS::TransformComponent>(ground);
        Transform local = transform->_local_transform;
        local._position = Vector3f(1, 2, 4);
        local._scale = Vector3f(2, 1, 3);
        transform->SetLocalTransform(local);
        const auto revision = scene.EditRevision();
        AutomationObject args{{"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
            {"expected_scene_revision", AutomationValue(revision)}, {"ground_entity_guid", AutomationValue(scene.GetEntityGuid(ground).ToString())},
            {"origin", Numbers({1, 2, 7})}, {"direction", Numbers({0, 0, -1})}, {"max_distance", AutomationValue(10.0)}};
        const auto result = Invoke(automation, "scene.raycast", args, false);
        Require(result._success && result._data.IsObject() && result._data.AsObject().at("hit").AsBool() &&
                result._data.AsObject().at("precision").AsString() == "triangle" &&
                std::abs(result._data.AsObject().at("distance").AsFloat() - 3.0) < 0.001,
                "ground raycast intersects transformed CPU triangles");
        args.insert_or_assign("expected_scene_revision", AutomationValue(revision + 1u));
        const auto stale = Invoke(automation, "scene.raycast", args, false);
        Require(!stale._success && stale._error._code == AutomationErrors::kSceneRevisionConflict && scene.EditRevision() == revision,
                "ground raycast rejects stale Scene revision without mutation");
        scene.RemoveObject(ground);
        scene.FixedUpdate(0.0f);
    }

    void WriteImportFixture(const fs::path &path, const String &bytes)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        Require(output.good(), "write glTF import fixture");
    }

    bool HasMeshMaterialDependency(const Guid &owner, const Guid &target)
    {
        auto &resources = AssetSystem::Get();
        const auto dependencies = resources.GetAssetRegistry().GetDependencies(resources.GetHandle<Object>(owner));
        return std::any_of(dependencies.begin(), dependencies.end(), [&](const AssetDependency &dependency)
        {
            return dependency._guid == target && dependency._type == EAssetDependencyType::kRuntime;
        });
    }

    void CheckGltfMaterialImport()
    {
        auto &resources = AssetSystem::Get();
        const fs::path source_root = fs::current_path() / "ImportSources";
        fs::create_directories(source_root);
        // Import a real glTF whose Mesh refers to a Material created by this same import.
        const fs::path mesh_import_root = fs::current_path() / "project/Assets/ImportedMesh";
        fs::create_directories(mesh_import_root);
        const fs::path mesh_source = source_root / "Triangle.gltf";
        const f32 positions[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        const u16 indices[] = {0, 1, 2};
        String geometry(reinterpret_cast<const char *>(positions), sizeof(positions));
        geometry.append(reinterpret_cast<const char *>(indices), sizeof(indices));
        WriteImportFixture(source_root / "Triangle.bin", geometry);
        WriteImportFixture(mesh_source, R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
            "meshes":[{"name":"Triangle","primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
            "materials":[{"name":"Wood","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.3,0.1,1]}}],
            "buffers":[{"uri":"Triangle.bin","byteLength":42}],
            "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],
            "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
                         {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})");
        MeshImportSetting mesh_setting;
        mesh_setting._is_copy = true;
        mesh_setting._is_combine_mesh = true;
        mesh_setting._import_flag = MeshImportSetting::kImportFlagMesh | MeshImportSetting::kImportFlagMaterial;
        const auto imported_mesh = resources.Authoring().Import(mesh_source, mesh_import_root, mesh_setting);
        Require(imported_mesh != nullptr, "glTF import publishes its new Material before the dependent Mesh");
        const auto imported_outputs = resources.Database().QueryDirectoryAssets(EAssetDomain::kProject, "project://ImportedMesh", true);
        std::optional<AssetRecord> mesh_record, material_record;
        for (const auto &record : imported_outputs)
        {
            if (record._type == Render::Mesh::StaticType())
                mesh_record = record;
            if (record._type == Render::Material::StaticType())
                material_record = record;
        }
        Require(mesh_record && material_record && HasMeshMaterialDependency(mesh_record->_guid, material_record->_guid),
                "Imported Mesh persists the actual newly registered Material GUID dependency");
        const auto mesh_snapshot = resources.GetHandle<Render::Mesh>(mesh_record->_guid).ResolveMutableSnapshot();
        Require(mesh_snapshot && !mesh_snapshot->GetCacheMaterials().empty() &&
                    mesh_snapshot->GetCacheMaterials().front()._asset_guid == material_record->_guid,
                "Published Mesh retains the imported Material slot identity");

    }

    void Run()
    {
        auto &resources = AssetSystem::Get();
        auto &scenes = SceneMgr::Get();
        auto &commands = EditorCommandManager::Get();
        Require(!resources.IsCpuOnly(), "real Application owns graphics-capable authored Scene loading; no CPU guard bypass");
        CheckGltfMaterialImport();
        EditorAutomationService automation;
        automation.Initialize();
        AutomationWriteService::Register(automation.Registry());
        AutomationSceneService::RegisterGeometry(automation.Registry());
        const auto *method = automation.Registry().Find("scene.place_mesh");
        Require(method != nullptr && method->_permission == EAutomationPermission::kSafeWrite && method->_run_mode == EAutomationRunMode::kEdit,
                "public registry describes safe-write Edit-only mesh placement");

        const String first_path = "project://Scenes/PlacementA.almap", second_path = "project://Scenes/PlacementB.almap";
        auto first_document = MakeRef<SceneAssetDocument>();
        auto second_document = MakeRef<SceneAssetDocument>();
        first_document->_scene_format_version = second_document->_scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        const auto first_created = resources.Authoring().CreateAndSave(first_path, first_document);
        const auto second_created = resources.Authoring().CreateAndSave(second_path, second_document);
        Require(first_created._success && second_created._success, "register actual project Scene document owners");
        auto second = scenes.OpenScene(second_path);
        auto first = scenes.OpenScene(first_path);
        Require(first && second && first->AssetGuid() == first_created._guid && second->AssetGuid() == second_created._guid,
                "Scene fixtures use real normal document save and instance open handlers");
        Require(scenes.OpenScene(first_path).get() == first.get(), "normal SceneMgr OpenScene activates its owned authored instance");
        CheckHierarchyRestore(*first);

        auto material = MakeRef<Render::Material>(nullptr, "PlacementFallback");
        const auto material_created = resources.Authoring().Create("project://Materials/PlacementFallback.alasset", material);
        auto mesh = MakeMesh("PlacementMesh");
        const auto mesh_created = resources.Authoring().Create("project://Mesh/PlacementMesh.alasset", mesh);
        // Negative fixture: metadata is valid, but the source cannot provide renderable geometry. Authoring intentionally rejects
        // publishing an empty Mesh, so register the existing document and exercise the ordinary failed-load placement path instead.
        const String empty_uri = "project://Mesh/PlacementUnready.alasset";
        MeshAssetDocument empty_document;
        empty_document._header._guid = Guid::Generate().ToString();
        empty_document._header._asset_type = Render::Mesh::StaticType()->FullName();
        empty_document._header._asset_name = "PlacementUnready";
        empty_document._file = "PlacementUnreadyMissing.almesh";
        empty_document._material_identity_version = 1u;
        const Path empty_path = resources.Storage().ResolvePath(empty_uri);
        fs::create_directories(empty_path.parent_path());
        JsonArchive empty_archive;
        for (const auto &property : empty_document.GetType()->GetProperties())
            property.Serialize(&empty_document, empty_archive);
        Require(empty_archive.Save(empty_path.wstring()), "unready Mesh metadata fixture is written without a geometry source");
        const auto empty_created = resources.Authoring().RegisterDocument(empty_uri, Render::Mesh::StaticType());
        const auto material_asset = resources.Database().Find(material_created._guid);
        const auto mesh_asset = resources.Database().Find(mesh_created._guid);
        const auto empty_asset = resources.Database().Find(empty_created._guid);
        Require(material_created._success && mesh_created._success && empty_created._success && material_asset && mesh_asset && empty_asset,
                "normal registration supplies real Mesh/Material metadata");
        CheckGroundRaycast(automation, *first, mesh);
        const auto old_checker = Render::Material::s_checker;
        struct CheckerGuard
        {
            std::weak_ptr<Render::Material> _before;
            ~CheckerGuard() { Render::Material::s_checker = _before; }
        } checker_guard{old_checker};
        Render::Material::s_checker = material;
        const auto anchor = first->AddObject("SelectionAnchor");
        Selection::RemoveSlection();
        Selection::SetSelection(anchor);
        commands.Clear();

        Reject(automation, *first, Arguments(*first, *mesh_asset), "read-only policy denies placement with no Scene/history/selection change", false);
        const auto reject_field = [&](const char *field, AutomationValue value, const char *message)
        {
            auto arguments = Arguments(*first, *mesh_asset);
            arguments[field] = std::move(value);
            Reject(automation, *first, std::move(arguments), message);
        };
        reject_field("unknown", AutomationValue(true), "unknown placement field rejects atomically");
        reject_field("name", AutomationValue(3), "numeric name rejects atomically");
        reject_field("name", AutomationValue{}, "null name rejects atomically");
        reject_field("select_created", AutomationValue{}, "null select_created rejects atomically");
        reject_field("select_created", AutomationValue("yes"), "string select_created rejects atomically");
        reject_field("mesh_guid", AutomationValue{}, "null Mesh GUID rejects atomically");
        reject_field("mesh_guid", AutomationValue("malformed"), "malformed Mesh GUID rejects atomically");
        reject_field("mesh_guid", AutomationValue(Guid::Generate().ToString()), "unregistered Mesh GUID rejects atomically");
        reject_field("mesh_guid", AutomationValue(material_asset->_guid.ToString()), "registered non-Mesh type rejects atomically");
        reject_field("mesh_guid", AutomationValue(empty_asset->_guid.ToString()), "unready Mesh geometry rejects atomically");
        reject_field("scene_guid", AutomationValue(second->AssetGuid().ToString()), "wrong authored Scene identity rejects atomically");
        reject_field("expected_scene_revision", AutomationValue(first->EditRevision() + 1u), "stale revision rejects atomically");
        reject_field("expected_scene_revision", AutomationValue(-1), "negative revision rejects atomically");
        reject_field("position", Numbers({1.0, 2.0}), "short position rejects atomically");
        reject_field("position", Numbers({0.0, std::numeric_limits<f64>::infinity(), 0.0}), "infinite position rejects atomically");
        reject_field("position", Numbers({0.0, std::numeric_limits<f64>::quiet_NaN(), 0.0}), "NaN position rejects atomically");
        reject_field("position", Numbers({std::numeric_limits<f64>::max(), 0.0, 0.0}), "float overflow position rejects atomically");
        reject_field("rotation", Numbers({0.0, 0.0, 0.0, 0.0}), "zero quaternion rejects atomically");
        reject_field("scale", Numbers({1.0, 0.0, 1.0}), "zero scale rejects atomically");
        reject_field("scale", Numbers({1.0, -1.0, 1.0}), "negative scale rejects atomically");
        auto ambiguous = Arguments(*first, *mesh_asset);
        ambiguous.emplace("mesh_path", AutomationValue(mesh_asset->_uri));
        Reject(automation, *first, ambiguous, "simultaneous GUID and URI reject atomically");
        auto missing = Arguments(*first, *mesh_asset);
        missing.erase("mesh_guid");
        Reject(automation, *first, missing, "missing Mesh reference rejects atomically");
        missing.emplace("mesh_path", AutomationValue{});
        Reject(automation, *first, missing, "null Mesh path rejects atomically");
        missing["mesh_path"] = AutomationValue("F:/unregistered.alasset");
        Reject(automation, *first, missing, "native absolute path rejects atomically");
        Render::Material::s_checker.reset();
        Reject(automation, *first, Arguments(*first, *mesh_asset), "missing embedded and fallback material rejects before entity mutation");
        Render::Material::s_checker = material;

        auto arguments = Arguments(*first, *mesh_asset);
        arguments.emplace("name", AutomationValue("PlacedByGuid"));
        arguments.emplace("position", Numbers({7.0, 8.0, 9.0}));
        arguments.emplace("rotation", Numbers({0.0, 0.0, 1.0, 0.0}));
        arguments.emplace("scale", Numbers({2.0, 3.0, 4.0}));
        arguments.emplace("select_created", AutomationValue(false));
        const auto before_revision = first->EditRevision();
        const auto placed = Invoke(automation, "scene.place_mesh", arguments);
        Require(placed._success && placed._data.IsObject(), "GUID placement succeeds through real public registry and command manager");
        const auto &data = placed._data.AsObject();
        const Guid placed_guid(data.at("entity_guid").AsString());
        const auto entity = first->FindEntity(placed_guid);
        Require(placed_guid.IsValid() && entity != ECS::kInvalidEntity && data.at("mesh_guid").AsString() == mesh_asset->_guid.ToString() &&
                        data.at("source").AsString() == "authored" && data.at("scene_guid").AsString() == first->AssetGuid().ToString() &&
                        data.at("scene_revision").AsUInt() == first->EditRevision(),
                "placement response identifies actual authored entity, Mesh and revision");
        const auto *component = first->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity);
        const auto *transform = first->GetRegister().GetComponent<ECS::TransformComponent>(entity);
        Require(component != nullptr && component->_p_mesh == mesh && component->_p_mats.size() == 1u && component->_p_mats[0] == material &&
                        component->_transformed_aabbs.size() == 2u,
                "real StaticMesh component owns selected Mesh, fallback and correctly sized bounds");
        Require(transform != nullptr && transform->_local_transform._position == Vector3f(7, 8, 9) && transform->_local_transform._scale == Vector3f(2, 3, 4) &&
                        transform->_local_transform._rotation.z == 1.0f && transform->_local_transform._rotation.w == 0.0f,
                "actual local transform matches requested position, rotation and scale");
        Require(first->GetRegister().GetComponent<ECS::TagComponent>(entity)->_name == "PlacedByGuid" && first->EditRevision() > before_revision &&
                        commands.UndoCount() == 1u && commands.RedoCount() == 0u,
                "placement sets native name/revision and exactly one history entry");
        Require(Selection::SelectedEntities().size() == 1u && Selection::FirstEntity() == anchor && !data.at("selected").AsBool(),
                "select_created=false preserves actual prior native selection");

        auto by_path = Arguments(*first, *mesh_asset);
        by_path.erase("mesh_guid");
        by_path.emplace("mesh_path", AutomationValue(mesh_asset->_uri));
        const auto placed_path = Invoke(automation, "scene.place_mesh", by_path);
        Require(placed_path._success, "URI placement uses the same registered Mesh");
        const Guid path_guid(placed_path._data.AsObject().at("entity_guid").AsString());
        auto path_entity = first->FindEntity(path_guid);
        Require(path_guid != placed_guid && Selection::SelectedEntities().size() == 1u && Selection::FirstEntity() == path_entity &&
                        placed_path._data.AsObject().at("selected").AsBool() && commands.UndoCount() == 2u,
                "default selection chooses the new actual entity and placement appends one history entry");
        const auto unrelated = first->AddObject("AlreadyPendingDeletion");
        first->RemoveObject(unrelated);
        Require(Invoke(automation, "editor.undo", {})._success && first->IsEntityPendingDelete(path_entity) && first->GetRegister().IsAlive(unrelated) &&
                        Selection::SelectedEntities().empty(),
                "public Undo schedules own deletion, removes selection and does not flush unrelated pending work");
        const auto undo_revision = first->EditRevision();
        const auto early_redo = Invoke(automation, "editor.redo", {});
        Require(!early_redo._success && early_redo._error._code == AutomationErrors::kEditorNotReady && first->EditRevision() == undo_revision &&
                        commands.UndoCount() == 1u && commands.RedoCount() == 1u,
                "early Redo remains retryable until the normal deletion boundary");
        first->FixedUpdate(0.0f);
        Require(first->FindEntity(path_guid) == ECS::kInvalidEntity && !first->GetRegister().IsAlive(unrelated),
                "actual Scene FixedUpdate processes both queued deletions");
        Require(Invoke(automation, "editor.redo", {})._success, "public Redo succeeds after the normal deletion boundary");
        const auto redone = first->FindEntity(path_guid);
        Require(redone != ECS::kInvalidEntity && redone != path_entity && first->GetEntityGuid(redone) == path_guid &&
                        first->GetRegister().GetComponent<ECS::StaticMeshComponent>(redone)->_p_mesh == mesh && commands.UndoCount() == 2u &&
                        commands.RedoCount() == 0u,
                "Redo recreates real Mesh ownership with the exact persistent identity and a fresh runtime handle");

        scenes.OpenScene(second_path);
        const auto first_revision = first->EditRevision(), second_revision = second->EditRevision();
        Require(!Invoke(automation, "editor.undo", {})._success && first->EditRevision() == first_revision && second->EditRevision() == second_revision,
                "scene switch cannot redirect placement Undo into a different owner");
        scenes.OpenScene(first_path);
        scenes.EnterSimulateMode();
        Require(scenes.IsSimulating(), "real SceneMgr enters Simulate");
        Reject(automation, *first, Arguments(*first, *mesh_asset), "Simulate rejects authored placement without mutation");
        Require(!Invoke(automation, "editor.undo", {})._success, "Simulate rejects placement Undo");
        scenes.ExitSimulateMode();
        scenes.EnterPlayMode();
        Require(scenes.IsPlaying(), "real SceneMgr enters Play");
        Reject(automation, *first, Arguments(*first, *mesh_asset), "Play rejects authored placement without mutation");
        Require(!Invoke(automation, "editor.undo", {})._success, "Play rejects placement Undo");
        scenes.ExitPlayMode();
        auto temporary = MakeRef<Scene>("Temporary", false);
        scenes.OpenTemporaryScene(temporary);
        Reject(automation, *first, Arguments(*first, *mesh_asset), "temporary scene cannot mutate the original authored scene");
        scenes.CloseTemporaryScene();

        Require(scenes.SaveScene(*first), "save the original explicit editing instance before a replacement reopen");
        auto replacement_document = MakeRef<SceneAssetDocument>();
        replacement_document->_scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        replacement_document->_header._guid = first->AssetGuid().ToString();
        SceneEntityDocument replacement_row;
        replacement_row._entity_guid = path_guid;
        replacement_row._tag_component._name = "SameGuidDifferentOwner";
        replacement_row._has_transform_component = true;
        replacement_row._has_hierarchy_component = true;
        replacement_document->_entities.push_back(std::move(replacement_row));
        const auto replacement_asset = resources.Authoring().CreateAndSave(first_path, replacement_document, true);
        Require(replacement_asset._success && replacement_asset._guid == first->AssetGuid(), "normal asset replacement preserves persistent Scene GUID");
        auto replacement = scenes.OpenScene(first_path);
        Require(replacement && replacement != first, "explicit reopen creates a new instance while the old Ref remains retained");
        const auto replacement_entity = replacement->FindEntity(path_guid);
        Require(replacement_entity != ECS::kInvalidEntity, "replacement instance restores the reused persistent entity identity");
        const auto replacement_revision = replacement->EditRevision();
        Require(!Invoke(automation, "editor.undo", {})._success && first->FindEntity(path_guid) == redone &&
                        replacement->FindEntity(path_guid) == replacement_entity && replacement->EditRevision() == replacement_revision,
                "same-GUID Scene replacement cannot redirect old command into its replacement entity");
        const auto lifetime = first->LifetimeReference();
        SceneShutdownContext shutdown;
        shutdown._scripts = &ScriptSystem::Get();
        scenes.ShutdownScenes(shutdown);
        first.reset();
        Require(lifetime.expired() || lifetime.lock()->_scene == nullptr, "original placement owner has truly ended its lifetime");
        second = scenes.OpenScene(second_path);
        Require(second != nullptr, "reopen the distinct target after explicit Scene shutdown");
        const auto reopened_second_revision = second->EditRevision();
        Require(!Invoke(automation, "editor.undo", {})._success && second->EditRevision() == reopened_second_revision,
                "expired placement owner rejects retry without changing a different active scene");
        commands.Clear();
        Selection::RemoveSlection();
    }

    fs::path OutputRoot(int argc, char **argv)
    {
        fs::path requested, expected;
        for (int index = 1; index < argc; ++index)
        {
            const StringView argument(argv[index]);
            if (argument == "--output-root" && requested.empty() && index + 1 < argc)
            {
                requested = argv[++index];
            }
            else if (argument == "--expected-tests" && expected.empty() && index + 1 < argc)
            {
                expected = argv[++index];
            }
            else if (requested.empty() && !argument.starts_with("--"))
            {
                requested = argv[index];
            }
            else
            {
                throw std::invalid_argument("usage: MeshPlacementAutomationSmoke <fresh-run> or --output-root <fresh-run>, with --expected-tests <manifest.tests>");
            }
        }
        if (!requested.is_absolute() || !expected.is_absolute())
        {
            throw std::invalid_argument("explicit run and absolute task manifest.tests are required");
        }
        const fs::path allowed = fs::weakly_canonical(expected);
        const fs::path legacy_suite = fs::weakly_canonical("F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01");
        const fs::path creation_suite = fs::weakly_canonical("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m1");
        const fs::path semantic_suite = fs::weakly_canonical("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3");
        const fs::path suite = allowed.parent_path();
        const String task = allowed.filename().generic_string();
        if ((suite != legacy_suite && suite != creation_suite && suite != semantic_suite) || task.empty() || task.front() < 'a' || task.front() > 'z' ||
            task.size() > 40u || !fs::is_directory(allowed) ||
            !std::all_of(task.begin(), task.end(), [](char value) { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-'; }))
        {
            throw std::invalid_argument("expected-tests must be the canonical suite/<single-task> root");
        }
        const auto root = fs::weakly_canonical(fs::absolute(requested));
        const auto relative = root.lexically_relative(allowed);
        const auto project_relative = root.lexically_relative(allowed / "project");
        const bool in_project = !project_relative.empty() && !project_relative.is_absolute() && *project_relative.begin() != "..";
        if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || root == allowed || in_project || fs::exists(root))
        {
            throw std::invalid_argument("run must be fresh, strictly below own task tests, and outside its project");
        }
        std::cout << "MeshPlacementAutomationSmoke expected_tests=" << allowed.generic_string() << " run_root=" << root.generic_string() << '\n';
        return root;
    }
}// namespace

int main(int argc, char **argv)
{
    fs::path root;
    try
    {
        root = OutputRoot(argc, argv);
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 2;
    }
    fs::create_directories(root / "project/Assets/Scenes");
    fs::current_path(root);
    const fs::path project_file = root / "project/MeshPlacement.ailuproject", config_file = root / "EngineConfig.json";
    std::ofstream(project_file) << R"({"_file_version":1,"_project_name":"MeshPlacement","_project_guid":"06414ef6-7f68-4c2c-8723-d39ae12e802f"})";
    std::ofstream(config_file) << R"({"None":0,"Default":1,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false})";
    LogMgr::Init();
    Application::SetEngineConfigPath(config_file.wstring());
    Application app;
    ApplicationInitContext init;
    init._project_file_path = project_file.wstring();
    init._enable_audio = false;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320u;
    desc._window_height = desc._gameview_height = 180u;
    if (app.Initialize(desc, init) != 0)
    {
        LogMgr::Shutdown();
        return 3;
    }
    app.SetMultiThreadRendering(false);
    auto pipeline = MakeScope<PlacementPipeline>();
    Render::RenderPipeline::Register(pipeline.get());
    String failure;
    try
    {
        Run();
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << "FAIL: " << failure << '\n';
    }
    EditorCommandManager::Get().Clear();
    Selection::RemoveSlection();
    Render::Camera::sCurrent = Render::Camera::sMain = nullptr;
    Render::RenderPipeline::Register(nullptr);
    pipeline.reset();
    app.Finalize();
    LogMgr::Shutdown();
    std::ofstream(root / "report.json") << AutomationJson::Write(
            AutomationValue(AutomationObject{{"passed", AutomationValue(failure.empty())},
                                             {"checks", AutomationValue(s_checks)},
                                             {"failure", AutomationValue(failure)},
                                             {"host", AutomationValue("real Application / hidden graphics")},
                                             {"visual_acceptance", AutomationValue(false)}}));
    std::cout << "MeshPlacementAutomationSmoke " << (failure.empty() ? "PASS" : "FAIL") << " (" << s_checks << " checks)\n";
    return failure.empty() ? 0 : 1;
}
