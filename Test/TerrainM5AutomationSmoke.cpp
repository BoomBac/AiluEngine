#include "Automation/AutomationAssetService.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationTerrainService.h"
#include "Automation/AutomationTransaction.h"
#include "Automation/AutomationScatterService.h"
#include "Assets/MeshArtifact.h"
#include "Assets/PrefabAsset.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Mesh.h"
#include "Scene/EntitySerializer.h"
#include "Scene/PrefabSystem.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainEditSession.h"
#include "Terrain/TerrainQuery.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <format>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    namespace fs = std::filesystem;
    AutomationArray s_checks;
    AutomationArray s_transcript;
    AutomationArray s_fixture_identities;

    void Require(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
        s_checks.emplace_back(message);
        std::cout << "PASS " << message << '\n';
    }

    void Write(const Path &path, StringView text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!stream.good())
            throw std::runtime_error("evidence write failed");
    }

    void Write(const Path &path, const AutomationValue &value)
    {
        Write(path, AutomationJson::Write(value));
    }

    AutomationObject JsonObject(StringView text)
    {
        AutomationValue value;
        if (!AutomationJson::Read(text, value) || !value.IsObject())
            throw std::runtime_error("fixture JSON did not parse");
        return value.AsObject();
    }

    AutomationResult Invoke(EditorAutomationService &service, StringView method, AutomationObject arguments, bool write = true,
                            const AutomationPermissionSet *host_policy = nullptr)
    {
        const auto policy = host_policy ? *host_policy : write ? AutomationPermissionSet::All() : AutomationPermissionSet::ReadOnly();
        AutomationRequestContext request;
        request._caller = "TerrainM5AutomationSmoke";
        EditorAutomationContext context{&request, &policy, &service.Registry()};
        auto result = service.Registry().Invoke(method, context, arguments);
        AutomationObject entry{{"method", AutomationValue(String(method))}, {"arguments", AutomationValue(std::move(arguments))},
            {"success", AutomationValue(result._success)}, {"data", result._data}, {"error_code", AutomationValue(result._error._code)},
            {"error_message", AutomationValue(result._error._message)}, {"error_details", AutomationValue(result._error._details)}};
        s_transcript.emplace_back(std::move(entry));
        return result;
    }

    AutomationObject Ok(EditorAutomationService &service, StringView method, AutomationObject arguments, bool write = true)
    {
        auto result = Invoke(service, method, std::move(arguments), write);
        if (!result._success || !result._data.IsObject())
            throw std::runtime_error(String(method) + ": " + result._error._code + ": " + result._error._message +
                " data=" + AutomationJson::Write(result._data) + " details=" + AutomationJson::Write(AutomationValue(result._error._details)));
        return result._data.AsObject();
    }

    AutomationObject Target(const Guid &guid)
    {
        return {{"asset_guid", AutomationValue(guid.ToString())}};
    }

    AutomationObject Edit(const Guid &guid, const String &revision, const char *op, f32 height)
    {
        AutomationObject operation{{"id", AutomationValue(Guid::Generate().ToString())}, {"op", AutomationValue(op)}, {"height", AutomationValue(height)}};
        return {{"asset_guid", AutomationValue(guid.ToString())}, {"expected_revision", AutomationValue(revision)},
            {"operations", AutomationValue(AutomationArray{AutomationValue(std::move(operation))})}};
    }

    void StartResources(const Path &root)
    {
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only AssetSystem without window or graphics device");
    }

    void StopResources()
    {
        if (auto *resources = AssetSystem::TryGet())
        {
            resources->BeginShutdown();
            resources->Drain();
            resources->ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
    }

    AutomationObject Operation(const char *name)
    {
        return {{"id", AutomationValue(Guid::Generate().ToString())}, {"op", AutomationValue(name)}};
    }

    AutomationObject Request(const Guid &guid, const AutomationArray &operations)
    {
        return {{"asset_guid", AutomationValue(guid.ToString())},
            {"expected_revision", AutomationValue(std::to_string(AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision()))},
            {"operations", AutomationValue(operations)}};
    }

    AutomationValue PathRegion(bool profile = false)
    {
        return AutomationValue(JsonObject(profile ? R"({"type":"path","points":[[10,7,20],[64,11,20],[118,8,20]],"width":8,"falloff":2})" :
            R"({"type":"path","points":[[10,64],[64,64],[118,64]],"width":12,"falloff":2})"));
    }

    void PrepareScatterCpuMesh(const Path &root)
    {
        // CPU-only AssetLoader intentionally rejects graphics hydration. Decode this fixture's actual native
        // artifact, then publish its prepared CPU object through the normal authoring owner for business checks.
        const Path manifest = root / "project/Assets/Meshes/Scatter.alasset";
        JsonArchive archive;
        archive.Load(manifest.wstring());
        Require(archive.IsLoaded(), "read persisted native Mesh metadata for explicit CPU fixture preparation");
        MeshAssetDocument document;
        SerializerWrapper<MeshAssetDocument>::Deserialize(&document, archive);
        const Path payload = manifest.parent_path() / Path(document._file);
        std::ifstream stream(payload, std::ios::binary | std::ios::ate);
        const auto length = stream ? stream.tellg() : std::streampos(-1);
        Require(length > 0 && length <= 1024 * 1024, "explicit CPU fixture reads bounded real native Mesh payload");
        Vector<u8> bytes(static_cast<size_t>(length));
        stream.seekg(0);
        Require(static_cast<bool>(stream.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()))),
            "read exact persisted Mesh artifact bytes");
        // The owner may atomically replace this same sidecar on save; release our Windows file handle first.
        stream.close();
        Require(!stream.fail(), "close owned Mesh payload read handle before normal atomic save/publication");
        AssetArtifactKey key;
        key._artifact_version = kMeshArtifactVersion;
        MeshArtifact artifact;
        Require(DeserializeMeshArtifact(bytes, key, artifact) && artifact._positions.size() == 3u && artifact._bounds.size() == 2u &&
            artifact._bounds[0]._min == Vector3f(-.5f,0,-.5f) && artifact._bounds[0]._max == Vector3f(.5f,1,.5f),
            "real native Mesh CPU decoder validates geometry and authoritative fixture bounds");
        auto prepared = CreateMeshFromArtifact(artifact);
        const auto saved = AssetSystem::Get().Authoring().CreateAndSave("project://Meshes/Scatter.alasset", prepared, true);
        if (!saved._success)
            throw std::runtime_error("explicit prepared CPU Mesh publication: " + saved._code + ": " + saved._message);
        Require(saved._guid == Guid(document._header._guid) &&
            AssetSystem::Get().LoadSnapshot<Render::Mesh>(saved._guid) != nullptr,
            "normal AssetEditor publication exposes explicit prepared CPU Mesh fixture without graphics hydration");
    }

    Guid CreateScatterPrefab(const Path &root)
    {
        Render::Mesh mesh("Scatter CPU mesh");
        HeapVector<Vector3f, EMemoryTag::kResource> positions{{-.5f,0,-.5f},{.5f,0,-.5f},{0,1,.5f}};
        HeapVector<Vector3f, EMemoryTag::kResource> normals(3u, Vector3f(0,1,0));
        HeapVector<Vector4f, EMemoryTag::kResource> tangents(3u, Vector4f(1,0,0,1));
        HeapVector<Vector2f, EMemoryTag::kResource> uvs{{0,0},{1,0},{.5f,1}};
        HeapVector<u32, EMemoryTag::kResource> indices{0u,1u,2u};
        mesh.SetVertices(std::move(positions));
        mesh.SetNormals(std::move(normals));
        mesh.SetTangents(std::move(tangents));
        mesh.SetUVs(std::move(uvs));
        mesh.AddSubmesh(indices);
        mesh.SetVerticesCount(3u);
        mesh.SetBounds(Vector<AABB>(2u, AABB({-.5f,0,-.5f},{.5f,1,.5f})));
        MeshArtifact artifact;
        AssetArtifactKey key;
        key._artifact_version = kMeshArtifactVersion;
        Vector<u8> bytes;
        Require(BuildMeshArtifact(mesh, artifact) && SerializeMeshArtifact(artifact, key, bytes), "Scatter fixture encodes real native mesh payload");
        Write(root / "project/Assets/Meshes/Scatter.almesh", StringView(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
        MeshAssetDocument document;
        const Guid mesh_guid = Guid::Generate();
        document._header._guid = mesh_guid.ToString();
        document._header._asset_name = "Scatter";
        document._header._asset_type = "Ailu::Render::Mesh";
        document._file = "Scatter.almesh";
        JsonArchive archive;
        archive << document;
        fs::create_directories(root / "project/Assets/Meshes");
        Require(archive.Save((root / "project/Assets/Meshes/Scatter.alasset").wstring()), "Scatter fixture persists native mesh manifest");
        auto &resources = AssetSystem::Get();
        Require(resources.Authoring().RegisterDocument("project://Meshes/Scatter.alasset")._success,
            "register exact native Mesh manifest identity through production asset owner");
        PrepareScatterCpuMesh(root);
        SceneManagement::Scene source("Scatter Source", false);
        const auto prefab_root = source.AddObject("Scatter Root");
        const auto geometry = source.AddObject("Scatter Geometry");
        const auto anchor = source.AddObject("Scatter Anchor");
        Require(source.Reparent(geometry, prefab_root, false) && source.Reparent(anchor, prefab_root, false),
            "Scatter source has ordinary multi-child Prefab hierarchy");
        auto &registry = source.GetRegister();
        registry.GetComponent<ECS::TransformComponent>(geometry)->SetLocalScale({1.5f,2.0f,1.5f});
        registry.AddComponent<ECS::StaticMeshComponent>(geometry)._mesh_guid = mesh_guid;
        auto prefab = SceneManagement::PrefabSystem::CreatePrefabDocument(source, prefab_root);
        Require(prefab != nullptr && prefab->_entities.size() == 3u, "Scatter fixture captures three-member Prefab with a scaled geometry child");
        prefab->Name("Scatter CPU Prefab");
        const auto saved = resources.Authoring().CreateAndSave("project://Prefabs/Scatter.alasset", prefab);
        Require(saved._success, "Scatter fixture saves Prefab through production asset owner");
        return saved._guid;
    }

    Vector<Guid> LiveGuids(const SceneManagement::Scene &scene)
    {
        Vector<Guid> identities;
        for (const auto entity : scene.EntityView())
        {
            if (!scene.IsSceneRoot(entity) && !scene.IsEntityPendingDelete(entity))
                identities.push_back(scene.GetEntityGuid(entity));
        }
        std::sort(identities.begin(), identities.end());
        return identities;
    }

    AutomationValue SceneState(const SceneManagement::Scene &scene)
    {
        SceneAssetDocument document;
        String error;
        if (!SceneManagement::EntitySerializer::BuildSceneDocument(scene, document, &error))
            throw std::runtime_error("scene-state oracle: " + error);
        JsonArchive archive;
        document.Serialize(archive);
        AutomationArray identities;
        for (const auto &guid : LiveGuids(scene))
            identities.emplace_back(guid.ToString());
        return AutomationValue(AutomationObject{{"document", AutomationValue(archive.SaveToString())},
            {"live_guids", AutomationValue(std::move(identities))}, {"entity_count", AutomationValue(scene.EntityNum())},
            {"edit_revision", AutomationValue(scene.EditRevision())}, {"structure_revision", AutomationValue(scene.StructureRevision())},
            {"undo_count", AutomationValue(static_cast<u64>(EditorCommandManager::Get().UndoCount()))},
            {"redo_count", AutomationValue(static_cast<u64>(EditorCommandManager::Get().RedoCount()))}});
    }

    void CheckPrefabInstantiation(EditorAutomationService &service, SceneManagement::Scene &scene)
    {
        const auto *descriptor = service.Registry().Find("scene.instantiate_prefab");
        Require(descriptor && descriptor->_permission == EAutomationPermission::kSafeWrite && descriptor->_run_mode == EAutomationRunMode::kEdit &&
            descriptor->_input_schema.Find("scene_guid") && descriptor->_input_schema.Find("prefab_guid") &&
            descriptor->_input_schema.Find("expected_scene_revision") && descriptor->_output_schema.Find("entity_guid"),
            "public Prefab instantiation is discoverable with identity, revision, permission and typed root result");
        auto &resources = AssetSystem::Get();
        const auto mesh = resources.Database().Find("project://Meshes/Scatter.alasset");
        Require(mesh.has_value(), "ProbeBall fixture reuses previously persisted native mesh");
        Guid probe_guid;
        {
            SceneManagement::Scene source("ProbeBall Source", false);
            const auto ball = source.AddObject("Dynamic ProbeBall");
            auto &registry = source.GetRegister();
            registry.GetComponent<ECS::TransformComponent>(ball)->SetLocalPosition({2,3,4});
            registry.AddComponent<ECS::StaticMeshComponent>(ball)._mesh_guid = mesh->_guid;
            auto &collider = registry.AddComponent<ECS::CCollider>(ball);
            collider._type = ECS::EColliderType::kSphere;
            collider._param = {0.5f,0,0};
            registry.AddComponent<ECS::CRigidBody>(ball)._continuous = true;
            auto document = SceneManagement::PrefabSystem::CreatePrefabDocument(source, ball);
            Require(document != nullptr, "capture ordinary dynamic ProbeBall Prefab with collider and body");
            document->Name("Dynamic ProbeBall");
            const auto saved = resources.Authoring().CreateAndSave("project://Prefabs/ProbeBall.alasset", document);
            Require(saved._success, "persist dynamic ProbeBall Prefab through existing asset owner");
            probe_guid = saved._guid;
        }
        AutomationObject arguments{{"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
            {"prefab_guid", AutomationValue(probe_guid.ToString())}, {"expected_scene_revision", AutomationValue(scene.EditRevision())},
            {"position", AutomationValue(AutomationArray{AutomationValue(21.0),AutomationValue(6.0),AutomationValue(23.0)})},
            {"rotation", AutomationValue(AutomationArray{AutomationValue(0.0),AutomationValue(0.0),AutomationValue(0.0),AutomationValue(1.0)})},
            {"scale", AutomationValue(AutomationArray{AutomationValue(1.0),AutomationValue(1.0),AutomationValue(1.0)})}};
        const auto before_revision = scene.EditRevision();
        const auto before_undo = EditorCommandManager::Get().UndoCount();
        const auto before_guids = LiveGuids(scene);
        const auto before_prefabs = scene.PrefabInstances().size();
        const auto denied = Invoke(service, "scene.instantiate_prefab", arguments, false);
        Require(!denied._success && denied._error._code == "permission_denied" && scene.EditRevision() == before_revision &&
            LiveGuids(scene) == before_guids && EditorCommandManager::Get().UndoCount() == before_undo,
            "read-only host cannot instantiate a dynamic Prefab or change scene/Undo");
        auto stale = arguments;
        stale["expected_scene_revision"] = AutomationValue(before_revision + 1u);
        const auto stale_result = Invoke(service, "scene.instantiate_prefab", stale);
        Require(!stale_result._success && stale_result._error._code == "scene_revision_conflict" && scene.EditRevision() == before_revision &&
            LiveGuids(scene) == before_guids && EditorCommandManager::Get().UndoCount() == before_undo,
            "stale public Prefab request rejects before scene mutation");
        auto missing = arguments;
        missing["prefab_guid"] = AutomationValue(Guid::Generate().ToString());
        const auto missing_result = Invoke(service, "scene.instantiate_prefab", missing);
        Require(!missing_result._success && missing_result._error._code == "asset_reference_missing" && scene.EditRevision() == before_revision &&
            LiveGuids(scene) == before_guids &&
            EditorCommandManager::Get().UndoCount() == before_undo,
            "missing public Prefab request refuses without scene, identity or Undo changes");
        const auto source_before = resources.LoadSnapshot<PrefabAssetDocument>(probe_guid);
        Require(source_before != nullptr, "retain immutable published ProbeBall source before public instantiation");
        const String source_header_before = source_before->_header._guid;

        // A command that fails after Prefab creation must retain honest, recoverable state until ordinary Undo reaches the deletion safe point.
        AutomationTransaction failed_transaction;
        failed_transaction._has_expected_scene_revision = true;
        failed_transaction._expected_scene_revision = scene.EditRevision();
        AutomationArray failed_identities;
        Guid failed_root;
        for (const auto &row : source_before->_entities)
        {
            const auto identity = Guid::Generate();
            failed_identities.emplace_back(identity.ToString());
            if (row._guid == source_before->_root)
                failed_root = identity;
        }
        failed_transaction._operations.push_back({"scene.instantiate_prefab", {},
            {{"prefab_guid", AutomationValue(probe_guid.ToString())},
             {"expected_prefab_revision", AutomationValue(resources.GetHandle<PrefabAssetDocument>(probe_guid).GetRevision())},
             {"requested_guids", AutomationValue(std::move(failed_identities))}}});
        failed_transaction._operations.push_back({"scene.add_component", {},
            {{"entity_guid", AutomationValue(failed_root.ToString())}, {"component_type", AutomationValue("Ailu.MissingRollbackComponent")}}});
        const auto failed = EditorCommandManager::Get().ExecuteCommand(
            MakeScope<TransactionCommand>(std::move(failed_transaction), BuildDefaultTransactionBuilders()));
        const auto failed_entity = scene.FindEntity(failed_root);
        Require(!failed._success && !failed._details.at("state_restored").AsBool(true) &&
            !failed._details.at("rollback_failures").AsArray().empty() && scene.IsValidEntity(failed_entity) &&
            !scene.IsEntityPendingDelete(failed_entity) && scene.EditRevision() > before_revision &&
            EditorCommandManager::Get().UndoCount() == before_undo + 1u,
            "post-instantiation failure retains live Prefab and pending managed recovery without claiming state_restored");
        Require(EditorCommandManager::Get().Undo()._success && scene.IsEntityPendingDelete(failed_entity),
            "failed Prefab transaction retains pending Undo until owned subtree deletion is queued");
        scene.FixedUpdate(0.0f);
        Require(LiveGuids(scene) == before_guids && scene.PrefabInstances().size() == before_prefabs &&
            EditorCommandManager::Get().UndoCount() == before_undo && EditorCommandManager::Get().RedoCount() == 0u,
            "recovery safe point removes only failed Prefab and never creates a Redo entry for the failed transaction");
        arguments["expected_scene_revision"] = AutomationValue(scene.EditRevision());
        const auto instantiated = Ok(service, "scene.instantiate_prefab", arguments);
        const Guid entity_guid(instantiated.at("entity_guid").AsString());
        auto entity = scene.FindEntity(entity_guid);
        Require(scene.IsValidEntity(entity) && instantiated.at("scene_guid").AsString() == scene.AssetGuid().ToString() &&
            instantiated.at("prefab_guid").AsString() == probe_guid.ToString() &&
            instantiated.at("scene_revision").AsUInt() == scene.EditRevision() &&
            EditorCommandManager::Get().UndoCount() == before_undo + 1u && scene.PrefabInstances().size() == before_prefabs + 1u,
            "public tool returns actual persistent root GUID and one managed dynamic Prefab transaction");
        const auto source_after = resources.LoadSnapshot<PrefabAssetDocument>(probe_guid);
        const auto instance = std::find_if(scene.PrefabInstances().begin(), scene.PrefabInstances().end(),
            [&](const auto &item) { return item._root_entity == entity_guid; });
        Require(source_after == source_before && source_before->_header._guid == source_header_before &&
            instance != scene.PrefabInstances().end() && instance->_prefab_asset == probe_guid,
            "public Prefab instance uses Registry identity without modifying the immutable source header");
        s_fixture_identities.emplace_back(AutomationObject{{"prefab_guid", AutomationValue(probe_guid.ToString())},
            {"published_header_guid_before", AutomationValue(source_header_before)},
            {"published_header_guid_after", AutomationValue(source_after->_header._guid)},
            {"instance_prefab_guid", AutomationValue(instance->_prefab_asset.ToString())}});
        Require(scene.GetRegister().GetComponent<ECS::CRigidBody>(entity) && scene.GetRegister().GetComponent<ECS::CCollider>(entity) &&
            scene.GetRegister().GetComponent<ECS::TransformComponent>(entity)->GetLocalPosition() == Vector3f(21,6,23),
            "public Prefab instantiation preserves real physics components and applies requested root transform");
        Require(Invoke(service, "editor.undo", {})._success, "public Prefab creation Undo runs through existing command manager");
        scene.FixedUpdate(0.0f);
        Require(!scene.HasEntityGuid(entity_guid) && LiveGuids(scene) == before_guids && scene.PrefabInstances().size() == before_prefabs,
            "public Prefab Undo removes created dynamic object at owner safe point");
        Require(Invoke(service, "editor.redo", {})._success && scene.HasEntityGuid(entity_guid),
            "public Prefab Redo restores its original persistent root GUID");
        entity = scene.FindEntity(entity_guid);
        Require(scene.GetRegister().GetComponent<ECS::CRigidBody>(entity) && scene.GetRegister().GetComponent<ECS::CCollider>(entity) &&
            scene.GetRegister().GetComponent<ECS::TransformComponent>(entity)->GetLocalPosition() == Vector3f(21,6,23),
            "public Prefab Redo restores dynamic authored state and world placement exactly");
        Require(Invoke(service, "editor.undo", {})._success, "clean up only owned ProbeBall test transaction");
        scene.FixedUpdate(0.0f);
        auto changed_source = MakeRef<PrefabAssetDocument>(*source_before);
        changed_source->_entities[0]._name += " changed";
        changed_source->_entities[0]._entity._tag_component._name += " changed";
        const auto old_source_revision = resources.GetHandle<PrefabAssetDocument>(probe_guid).GetRevision();
        const auto republished = resources.Authoring().CreateAndSave("project://Prefabs/ProbeBall.alasset", changed_source, true);
        Require(republished._success && republished._guid == probe_guid &&
            resources.GetHandle<PrefabAssetDocument>(probe_guid).GetRevision() > old_source_revision &&
            changed_source->_entities.size() == source_before->_entities.size() &&
            changed_source->_entities[0]._guid == source_before->_entities[0]._guid && source_before->_header._guid == source_header_before,
            "normal asset owner republishes changed private ProbeBall source with identical member IDs/count");
        const auto conflict_scene_revision = scene.EditRevision();
        const auto conflict_structure_revision = scene.StructureRevision();
        const auto conflict_entity_count = scene.EntityNum();
        const auto conflict_guids = LiveGuids(scene);
        const auto conflict_undo = EditorCommandManager::Get().UndoCount();
        const auto conflict_redo = EditorCommandManager::Get().RedoCount();
        const auto changed_source_redo = Invoke(service, "editor.redo", {});
        Require(!changed_source_redo._success && changed_source_redo._error._code == "recipe_conflict" &&
            scene.EditRevision() == conflict_scene_revision && scene.StructureRevision() == conflict_structure_revision &&
            scene.EntityNum() == conflict_entity_count && LiveGuids(scene) == conflict_guids &&
            EditorCommandManager::Get().UndoCount() == conflict_undo && EditorCommandManager::Get().RedoCount() == conflict_redo,
            "Prefab Redo rejects changed source revision before any scene or Undo/Redo mutation");
        EditorCommandManager::Get().Clear();
        Require(resources.Authoring().CreateAndSave("project://Prefabs/ProbeBall.alasset", MakeRef<PrefabAssetDocument>(*source_before), true)._success,
            "restore only test-owned ProbeBall source after source-conflict regression");
        arguments["expected_scene_revision"] = AutomationValue(scene.EditRevision());
        const auto generation_created = Ok(service, "scene.instantiate_prefab", arguments);
        const Guid generation_guid(generation_created.at("entity_guid").AsString());
        const auto original_entity = scene.FindEntity(generation_guid);
        auto &registry = scene.GetRegister();
        const auto original_tag = *registry.GetComponent<ECS::TagComponent>(original_entity);
        const auto original_transform = *registry.GetComponent<ECS::TransformComponent>(original_entity);
        const auto original_mesh = *registry.GetComponent<ECS::StaticMeshComponent>(original_entity);
        const auto original_collider = *registry.GetComponent<ECS::CCollider>(original_entity);
        const auto original_body = *registry.GetComponent<ECS::CRigidBody>(original_entity);
        const auto original_parent = registry.GetComponent<ECS::CHierarchy>(original_entity)->_parent;
        const auto original_attach = registry.GetComponent<ECS::CHierarchy>(original_entity)->_inv_matrix_attach;
        const auto original_membership = scene.PrefabInstances();
        scene.RemoveObject(original_entity);
        scene.FixedUpdate(0.0f);
        const auto replacement = scene.AddObject(original_tag._name, generation_guid);
        Require(scene.IsValidEntity(replacement) && replacement != original_entity && scene.FindEntity(generation_guid) == replacement,
            "same persistent ProbeBall GUID replacement has a different actual full runtime Entity generation");
        *registry.GetComponent<ECS::TagComponent>(replacement) = original_tag;
        *registry.GetComponent<ECS::TransformComponent>(replacement) = original_transform;
        registry.AddComponent<ECS::StaticMeshComponent>(replacement) = original_mesh;
        registry.AddComponent<ECS::CCollider>(replacement) = original_collider;
        registry.AddComponent<ECS::CRigidBody>(replacement) = original_body;
        Require(scene.Reparent(replacement, original_parent, false), "recreate test-owned replacement with matching authored parent and component content");
        registry.GetComponent<ECS::CHierarchy>(replacement)->_inv_matrix_attach = original_attach;
        scene.MutablePrefabInstances() = original_membership;
        Require(registry.GetComponent<ECS::TagComponent>(replacement)->_prefab_entity == original_tag._prefab_entity,
            "generation replacement retains original prefab-local membership and persistent owner metadata");
        const auto replacement_state = SceneState(scene);
        const auto replacement_undo = Invoke(service, "editor.undo", {});
        Require(!replacement_undo._success && replacement_undo._error._code == "recipe_conflict" && SceneState(scene) == replacement_state &&
            scene.IsValidEntity(replacement) && !scene.IsEntityPendingDelete(replacement),
            "original creation Undo rejects same-GUID new-generation replacement without deleting it or changing scene/history");
        EditorCommandManager::Get().Clear();
        scene.RemoveObject(replacement);
        scene.FixedUpdate(0.0f);
        std::erase_if(scene.MutablePrefabInstances(), [&](const auto &item) {
            return item._root_entity == generation_guid && item._prefab_asset == probe_guid;
        });
        Require(LiveGuids(scene) == before_guids && scene.PrefabInstances().size() == before_prefabs,
            "ProbeBall tool test leaves no fixture instances before independent Scatter checks");
    }

    void CheckScatter(EditorAutomationService &service, const Path &root)
    {
        const auto *preview_descriptor = service.Registry().Find("scatter.preview");
        const auto *apply_descriptor = service.Registry().Find("scatter.apply");
        Require(preview_descriptor && apply_descriptor && preview_descriptor->_name == "scatter.preview" && apply_descriptor->_name == "scatter.apply",
            "Scatter public descriptors retain exact nonempty names for live MCP discovery");
        const Guid prefab_guid = CreateScatterPrefab(root);
        const auto terrain_created = Ok(service, "asset.create", JsonObject(R"({"kind":"terrain","asset_path":"project://Terrain/Scatter.alasset",
            "terrain":{"size_x":128,"size_z":128,"height_resolution_x":129,"height_resolution_z":129,"base_height":2}})"));
        const Guid terrain_guid(terrain_created.at("asset_guid").AsString());
        Guid scene_guid, terrain_entity_guid;
        Vector<Guid> persisted_guids;
        AutomationObject arguments;
        {
            auto scene = MakeRef<SceneManagement::Scene>("Scatter CPU World", false);
            auto empty_document = MakeRef<SceneAssetDocument>();
            String error;
            Require(SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *empty_document, &error), "capture initial persistent Scatter scene");
            const auto saved_empty = AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/Scatter.almap", empty_document);
            Require(saved_empty._success, "create actual persistent scene identity before recording Scatter ownership config");
            scene_guid = saved_empty._guid;
            scene->SetAssetGuid(scene_guid);
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
            struct CloseScene
            {
                ~CloseScene()
                {
                    EditorCommandManager::Get().Clear();
                    SceneManagement::SceneMgr::Get().CloseTemporaryScene();
                }
            } close_scene;
            CheckPrefabInstantiation(service, *scene);
            const auto terrain_entity = scene->AddObject("Scatter Terrain");
            terrain_entity_guid = scene->GetEntityGuid(terrain_entity);
            scene->GetRegister().AddComponent<ECS::TerrainComponent>(terrain_entity)._terrain.SetGuid(terrain_guid);
            scene->MarkStructureChanged();
            arguments = {{"asset_guid", AutomationValue(terrain_guid.ToString())}, {"scene_guid", AutomationValue(scene_guid.ToString())},
                {"entity_guid", AutomationValue(terrain_entity_guid.ToString())}, {"recipe_id", AutomationValue("cpu_scatter_m5")},
                {"seed", AutomationValue(43)}, {"density", AutomationValue(.05)}, {"min_distance", AutomationValue(3.0)},
                {"max_instances", AutomationValue(3)}, {"max_slope_deg", AutomationValue(1.0)},
                {"region", AutomationValue(JsonObject(R"({"type":"rectangle","center_x":64,"center_z":64,"size_x":40,"size_z":40})"))},
                {"sources", AutomationValue(AutomationArray{AutomationValue(AutomationObject{{"prefab_guid", AutomationValue(prefab_guid.ToString())}})})}};
            const auto refresh = [&]() {
                arguments["expected_revision"] = AutomationValue(std::to_string(AssetSystem::Get().GetHandle<TerrainAsset>(terrain_guid).GetRevision()));
                arguments["expected_scene_revision"] = AutomationValue(scene->EditRevision());
            };
            refresh();
            const auto before_guids = LiveGuids(*scene);
            const auto before_revision = scene->EditRevision();
            const auto before_undo = EditorCommandManager::Get().UndoCount();
            const auto preview = Ok(service, "scatter.preview", arguments, false);
            Require(preview.at("accepted_count").AsInt() == 3 && preview.at("can_apply").AsBool() &&
                scene->EditRevision() == before_revision && LiveGuids(*scene) == before_guids &&
                EditorCommandManager::Get().UndoCount() == before_undo && scene->PrefabInstances().empty(),
                "Scatter preview resolves real Prefab bounds without changing scene, Prefab ownership or Undo");
            arguments["expected_placement_hash"] = preview.at("placement_hash");
            const auto denied = Invoke(service, "scatter.apply", arguments, false);
            Require(!denied._success && denied._error._code == "permission_denied" && scene->EditRevision() == before_revision,
                "Scatter apply obeys trusted read-only host policy");
            for (const auto *field : {"delete_stale", "update_existing"})
            {
                auto unsupported = arguments;
                unsupported[field] = AutomationValue(true);
                const auto rejected = Invoke(service, "scatter.apply", unsupported);
                Require(!rejected._success && rejected._error._code == "invalid_argument" && scene->EditRevision() == before_revision,
                    String("unsupported Scatter ") + field + " strictly rejects before mutation");
            }
            auto wrong_hash = arguments;
            wrong_hash["expected_placement_hash"] = AutomationValue("0000000000000000");
            const auto hash_conflict = Invoke(service, "scatter.apply", wrong_hash);
            Require(!hash_conflict._success && hash_conflict._error._code == "recipe_conflict" && scene->EditRevision() == before_revision,
                "Scatter requires matching fresh preview placement hash");
            auto wrong_source = arguments;
            wrong_source["expected_revision"] = AutomationValue("0");
            const auto source_conflict = Invoke(service, "scatter.apply", wrong_source);
            Require(!source_conflict._success && source_conflict._error._code == "asset_revision_conflict" && scene->EditRevision() == before_revision,
                "Scatter refuses stale Terrain snapshot token without scene mutation");
            auto wrong_scene = arguments;
            wrong_scene["expected_scene_revision"] = AutomationValue(before_revision + 1u);
            const auto scene_conflict = Invoke(service, "scatter.apply", wrong_scene);
            Require(!scene_conflict._success && scene_conflict._error._code == "scene_revision_conflict" && scene->EditRevision() == before_revision,
                "Scatter refuses mismatched scene edit revision without mutation");
            const auto applied = Ok(service, "scatter.apply", arguments);
            Require(applied.at("status").AsString() == "applied" && scene->PrefabInstances().size() == 3u &&
                EditorCommandManager::Get().UndoCount() == before_undo + 1u && scene->EntityNum() == before_guids.size() + 10u,
                "Scatter creates real three-member Prefabs plus recipe marker as one existing Undo transaction");
            persisted_guids = LiveGuids(*scene);
            const auto scatter_undo = Invoke(service, "editor.undo", {});
            Require(scatter_undo._success, "Scatter complete batch Undo accepted by existing command owner: " + scatter_undo._error._code + ": " +
                scatter_undo._error._message + " details=" + AutomationJson::Write(AutomationValue(scatter_undo._error._details)));
            scene->FixedUpdate(0.0f);
            Require(LiveGuids(*scene) == before_guids && scene->PrefabInstances().empty(),
                "Scatter Undo removes only owned instances at actual owner deletion safe point");
            const auto state_a_after_undo = SceneState(*scene);
            auto scene_b = MakeRef<SceneManagement::Scene>("Unrelated CPU Scene B", false);
            scene_b->SetAssetGuid(Guid::Generate());
            scene_b->AddObject("Unrelated user entity");
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene_b);
            const auto state_b = SceneState(*scene_b);
            const auto wrong_owner_redo = Invoke(service, "editor.redo", {});
            Require(!wrong_owner_redo._success && wrong_owner_redo._error._code == "scene_not_found" &&
                SceneState(*scene_b) == state_b && SceneState(*scene) == state_a_after_undo,
                "Scatter Redo in another active Scene refuses before changing either scene or Undo/Redo counts");
            SceneAssetDocument clone_document;
            Require(SceneManagement::EntitySerializer::BuildSceneDocument(*scene, clone_document, &error),
                "capture original saved Scene GUID for independent-lifetime clone regression");
            auto scene_clone = SceneManagement::SceneMgr::InstantiateDocument(clone_document, false, &error);
            Require(scene_clone && scene_clone->AssetGuid() == scene->AssetGuid() &&
                scene_clone->LifetimeReference().lock() != scene->LifetimeReference().lock(),
                "same persistent Scene GUID clone has a distinct actual runtime lifetime");
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene_clone);
            const auto state_clone = SceneState(*scene_clone);
            const auto clone_redo = Invoke(service, "editor.redo", {});
            Require(!clone_redo._success && clone_redo._error._code == "scene_not_found" &&
                SceneState(*scene_clone) == state_clone && SceneState(*scene) == state_a_after_undo,
                "Scatter Redo rejects same-GUID different-lifetime clone without mutation or history loss");
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
            Require(Invoke(service, "editor.redo", {})._success && LiveGuids(*scene) == persisted_guids && scene->PrefabInstances().size() == 3u,
                "Scatter Redo preserves all requested persistent entity GUIDs after returning to original Scene lifetime");
            // The first created root is reached late in reverse Undo order. Its foreign child must reject the
            // complete group before any later-created root, tag, transform or parent is changed.
            const auto late_undo_root = scene->FindEntity(scene->PrefabInstances().front()._root_entity);
            const auto foreign_child = scene->AddObject("Foreign child owned only by regression fixture");
            scene->GetRegister().GetComponent<ECS::TransformComponent>(foreign_child)->SetLocalPosition({3,4,5});
            Require(scene->Reparent(foreign_child, late_undo_root, false), "attach test-owned foreign child to late Scatter Undo root");
            const auto foreign_state = SceneState(*scene);
            const auto foreign_undo = Invoke(service, "editor.undo", {});
            Require(!foreign_undo._success && foreign_undo._error._code == "recipe_conflict" && SceneState(*scene) == foreign_state,
                "foreign Prefab descendant rejects entire Undo before any tag, transform, parent, membership, GUID or revision changes");
            scene->RemoveObject(foreign_child);
            scene->FixedUpdate(0.0f);
            Require(LiveGuids(*scene) == persisted_guids && Invoke(service, "editor.undo", {})._success,
                "removing only test-owned foreign child permits the original complete Undo");
            scene->FixedUpdate(0.0f);
            Require(LiveGuids(*scene) == before_guids && scene->PrefabInstances().empty() &&
                Invoke(service, "editor.redo", {})._success && LiveGuids(*scene) == persisted_guids && scene->PrefabInstances().size() == 3u,
                "original Scatter Undo/Redo remains usable after refused foreign-child attempt and cleanup");
            refresh();
            const auto after_redo_revision = scene->EditRevision();
            const auto after_redo_undo = EditorCommandManager::Get().UndoCount();
            const auto repeated = Ok(service, "scatter.apply", arguments);
            Require(repeated.at("status").AsString() == "no_change" && repeated.at("diff").AsObject().at("unchanged").AsInt() == 3 &&
                scene->EditRevision() == after_redo_revision && EditorCommandManager::Get().UndoCount() == after_redo_undo &&
                LiveGuids(*scene) == persisted_guids, "Scatter same recipe/source replay is idempotent and creates no Undo or revision");
            const auto prefab_root = scene->FindEntity(scene->PrefabInstances()[0]._root_entity);
            ECS::Entity geometry = ECS::kInvalidEntity, anchor = ECS::kInvalidEntity;
            for (const auto entity : scene->EntityView())
            {
                if (!scene->IsDescendantOf(entity, prefab_root) || entity == prefab_root)
                    continue;
                if (scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity))
                    geometry = entity;
                else
                    anchor = entity;
            }
            Require(geometry != ECS::kInvalidEntity && anchor != ECS::kInvalidEntity,
                "locate actual Prefab geometry and sibling for manual-edit conflict tests");
            const String original_name = scene->GetRegister().GetComponent<ECS::TagComponent>(geometry)->_name;
            Require(scene->RenameEntity(geometry, "User renamed child"), "simulate ordinary user child property edit");
            refresh();
            const auto modified_revision = scene->EditRevision();
            auto preview_arguments = arguments;
            preview_arguments.erase("expected_placement_hash");
            const auto modified_preview = Ok(service, "scatter.preview", preview_arguments, false);
            Require(!modified_preview.at("can_apply").AsBool() && !Invoke(service, "scatter.apply", arguments)._success &&
                scene->EditRevision() == modified_revision &&
                scene->GetRegister().GetComponent<ECS::TagComponent>(geometry)->_name == "User renamed child",
                "Scatter reports modified Prefab child and refuses to overwrite user property");
            Require(scene->RenameEntity(geometry, original_name) && scene->Reparent(geometry, anchor, false),
                "simulate user reparent within the same Prefab membership subtree");
            refresh();
            const auto reparent_revision = scene->EditRevision();
            preview_arguments = arguments;
            preview_arguments.erase("expected_placement_hash");
            const auto reparent_preview = Ok(service, "scatter.preview", preview_arguments, false);
            Require(!reparent_preview.at("can_apply").AsBool() && !Invoke(service, "scatter.apply", arguments)._success &&
                scene->EditRevision() == reparent_revision && scene->GetRegister().GetComponent<ECS::CHierarchy>(geometry)->_parent == anchor,
                "Scatter checks actual child parent identity and preserves manual hierarchy edits");
            Require(scene->Reparent(geometry, prefab_root, false), "restore exact Prefab parent before saving accepted fixture");
            refresh();
            Require(Ok(service, "scatter.apply", arguments).at("status").AsString() == "no_change", "restored original child state permits exact replay");
            auto document = MakeRef<SceneAssetDocument>();
            Require(SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *document, &error),
                "capture Scatter entities and Prefab membership into ordinary Scene document");
            Require(AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/Scatter.almap", document, true)._success,
                "Scatter scene persists with existing production scene asset handler");
        }
        StopResources();
        StartResources(root);
        PrepareScatterCpuMesh(root);
        const auto disk_document = AssetSystem::Get().LoadSnapshot<SceneAssetDocument>(scene_guid);
        String error;
        const auto reopened = disk_document ? SceneManagement::SceneMgr::InstantiateDocument(*disk_document, false, &error) : nullptr;
        Require(reopened && reopened->AssetGuid() == scene_guid && LiveGuids(*reopened) == persisted_guids && reopened->PrefabInstances().size() == 3u,
            "saved Scene reload with explicit prepared CPU Mesh preserves all Scatter GUIDs and Prefab instances");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(reopened);
        arguments["expected_revision"] = AutomationValue(std::to_string(AssetSystem::Get().GetHandle<TerrainAsset>(terrain_guid).GetRevision()));
        arguments["expected_scene_revision"] = AutomationValue(reopened->EditRevision());
        const auto restarted = Invoke(service, "scatter.apply", arguments);
        SceneManagement::SceneMgr::Get().CloseTemporaryScene();
        Require(restarted._success && ReadStringMember(restarted._data.AsObject(), "status") == "no_change",
            "Scatter ownership recipe survives saved project reload and recognizes exact existing outputs");
    }

    void CheckM5(EditorAutomationService &service, const Path &root)
    {
        const auto listed = Ok(service, "automation.list_methods", {}, false);
        Write(root / "registry-discovery.json", AutomationValue(listed));
        const auto created = Ok(service, "asset.create", JsonObject(R"({"kind":"terrain","asset_path":"project://Terrain/M5.alasset",
            "terrain":{"size_x":128,"size_z":128,"height_resolution_x":129,"height_resolution_z":129,"base_height":10}})"));
        const Guid guid(created.at("asset_guid").AsString());
        auto &resources = AssetSystem::Get();
        auto handle = resources.GetHandle<TerrainAsset>(guid);
        const auto initial_hash = TerrainContentHash(handle.Resolve()->GetData());
        const auto initial_revision = handle.GetRevision();
        const auto initial_undo = EditorCommandManager::Get().UndoCount();
        const Guid road = Guid::Generate(), guard = Guid::Generate();
        auto road_op = Operation("generate_mask");
        road_op["region"] = PathRegion();
        road_op["mask_guid"] = AutomationValue(road.ToString());
        road_op["mask_name"] = AutomationValue("road");
        road_op["combine"] = AutomationValue("max");
        auto guard_op = Operation("generate_mask");
        guard_op["region"] = AutomationValue(JsonObject(R"({"type":"circle","center_x":64,"center_z":64,"radius":2})"));
        guard_op["mask_guid"] = AutomationValue(guard.ToString());
        guard_op["mask_name"] = AutomationValue("custom_guard");
        guard_op["protected"] = AutomationValue(true);
        const AutomationArray mask_ops{AutomationValue(road_op), AutomationValue(guard_op)};
        auto mask_request = Request(guid, mask_ops);
        const auto preview = Ok(service, "terrain.preview", mask_request, false);
        Require(handle.GetRevision() == initial_revision && TerrainContentHash(handle.Resolve()->GetData()) == initial_hash &&
            handle.Resolve()->GetData()._masks.empty() && EditorCommandManager::Get().UndoCount() == initial_undo,
            "mask preview preserves immutable published data, revision and existing Undo");
        Require(preview.at("changed_mask_texels").AsString() != "0", "mask-only preview reports actual mask changes");
        mask_request["expected_candidate_hash"] = preview.at("candidate_hash");
        const auto committed = Ok(service, "terrain.apply", mask_request);
        Require(committed.at("committed").AsBool() && EditorCommandManager::Get().UndoCount() == initial_undo + 1u,
            "mask-only batch commits exactly one existing managed Undo command");
        const auto baked_masks = handle.Resolve()->GetData()._masks;
        const auto mask_hash = TerrainContentHash(handle.Resolve()->GetData());
        Vector<u8> mask_recipe;
        Require(handle.Resolve()->GetRecipe() && SerializeTerrainRecipeSidecar(*handle.Resolve()->GetRecipe(), mask_recipe),
                "serialize mask Recipe sidecar for Undo/Redo verification");
        Require(baked_masks.size() == 2u && mask_hash != initial_hash, "semantic masks are baked authoritative data and affect content hash");
        Require(Invoke(service, "editor.undo", {})._success && handle.Resolve()->GetData()._masks.empty() &&
            TerrainContentHash(handle.Resolve()->GetData()) == initial_hash && handle.GetRevision() > initial_revision,
            "mask Undo restores absent metadata and bytes with a newer registry revision");
        Vector<u8> redone_recipe;
        Require(Invoke(service, "editor.redo", {})._success && TerrainContentHash(handle.Resolve()->GetData()) == mask_hash &&
            handle.Resolve()->GetData()._masks[0]._values == baked_masks[0]._values &&
            handle.Resolve()->GetData()._masks[1]._values == baked_masks[1]._values &&
            handle.Resolve()->GetRecipe() && SerializeTerrainRecipeSidecar(*handle.Resolve()->GetRecipe(), redone_recipe) && redone_recipe == mask_recipe,
            "mask Redo restores exact bytes, metadata and Recipe");
        const auto described = Ok(service, "terrain.describe", Target(guid), false);
        Require(described.at("masks").AsArray().size() == 2u && described.at("supported_operations").AsArray().size() == 11u,
            "discovery exposes all11 authoring operations and stable semantic mask metadata");
        auto stale = mask_request;
        Require(!Invoke(service, "terrain.apply", stale)._success, "repeated stale mask request cannot silently publish again");
        auto carve = Operation("carve_spline");
        carve["region"] = PathRegion();
        carve["depth"] = AutomationValue(3.0);
        auto carve_request = Request(guid, {AutomationValue(carve)});
        const auto guard_revision = handle.GetRevision();
        const auto guard_undo = EditorCommandManager::Get().UndoCount();
        for (const auto *method : {"terrain.preview", "terrain.apply"})
        {
            const auto refused = Invoke(service, method, carve_request);
            Require(!refused._success && refused._error._code == "protected_conflict" && handle.GetRevision() == guard_revision &&
                EditorCommandManager::Get().UndoCount() == guard_undo && TerrainContentHash(handle.Resolve()->GetData()) == mask_hash,
                String(method) + " refuses protected real sample footprint without mutation");
        }
        carve_request["override_protected"] = AutomationValue(true);
        const auto safe_write = AutomationPermissionSet::With(EAutomationPermission::kSafeWrite);
        const auto read_only = AutomationPermissionSet::ReadOnly();
        Require(!Invoke(service, "terrain.apply", carve_request, true, &safe_write)._success &&
            !Invoke(service, "terrain.preview", carve_request, false, &read_only)._success && handle.GetRevision() == guard_revision,
            "explicit override cannot elevate safe-write or read-only host policy");
        const auto carve_preview = Ok(service, "terrain.preview", carve_request);
        Require(handle.GetRevision() == guard_revision, "authorized override preview remains read-only");
        carve_request["expected_candidate_hash"] = carve_preview.at("candidate_hash");
        Ok(service, "terrain.apply", carve_request);
        f32 height = 0;
        Require(SampleHeight(handle.Resolve()->GetData(), {64,64}, height) && height == 7.0f,
            "authorized carving uses nearest segment once at shared control point");
        auto profile_op = Operation("flatten_spline");
        profile_op["region"] = PathRegion(true);
        auto profile_request = Request(guid, {AutomationValue(profile_op)});
        Ok(service, "terrain.apply", profile_request);
        Require(SampleHeight(handle.Resolve()->GetData(), {10,20}, height) && height == 7.0f &&
            SampleHeight(handle.Resolve()->GetData(), {64,20}, height) && height == 11.0f,
            "3D spline point elevations become the explicit profile instead of being ignored");
        auto profile_query = Target(guid);
        profile_query["kind"] = AutomationValue("path_profile");
        profile_query["path"] = PathRegion(true);
        profile_query["sample_step_m"] = AutomationValue(2.0);
        const auto profile = Ok(service, "terrain.query", profile_query, false);
        Require(profile.at("sample_count").AsInt() > 3 && profile.at("max_grade").AsFloat() >= 4.0/54.0 - 0.0001 &&
            profile.at("max_grade").AsFloat() < 0.08, "path query reports maximum adjacent canonical grade and declared step");
        auto footprint_query = Target(guid);
        footprint_query["kind"] = AutomationValue("footprint");
        footprint_query["region"] = AutomationValue(JsonObject(R"({"min_x":60,"min_z":60,"max_x":68,"max_z":68})"));
        const auto footprint = Ok(service, "terrain.query", footprint_query, false);
        Require(footprint.at("triangle_count").AsInt() == 2 * footprint.at("cell_count").AsInt() &&
            footprint.at("mask_overlap").AsArray()[0].AsObject().at("max_value").AsInt() == 255,
            "footprint checks every source triangle and full cell mask overlap, including boundary neighbors");
        auto mask_query = Target(guid);
        mask_query["kind"] = AutomationValue("mask");
        mask_query["mask_guid"] = AutomationValue(road.ToString());
        mask_query["points"] = AutomationValue(AutomationArray{AutomationValue(JsonObject(R"({"x":64,"z":64})")),
            AutomationValue(JsonObject(R"({"x":0,"z":0})"))});
        const auto sampled = Ok(service, "terrain.query", mask_query, false);
        Require(sampled.at("samples").AsArray()[0].AsObject().at("mask_value").AsInt() == 255 &&
            sampled.at("samples").AsArray()[1].AsObject().at("mask_value").AsInt() == 0,
            "mask numeric query returns baked nearest cell bytes with stable GUID");
        auto capture_args = Target(guid);
        capture_args["kind"] = AutomationValue("mask");
        capture_args["mask_guid"] = AutomationValue(road.ToString());
        capture_args["resolution_x"] = AutomationValue(3);
        capture_args["resolution_z"] = AutomationValue(3);
        const auto capture = Ok(service, "terrain.capture", capture_args, false);
        Require(capture.at("metadata").AsObject().at("units").AsString() == "normalized_mask" &&
            capture.at("metadata").AsObject().at("mask_guid").AsString() == road.ToString(),
            "real mask PNG transport records source identity, mapping and normalized-mask units");
        Write(root / "mask-capture.json", AutomationValue(capture));
        // A replay computes from a historical base; it must still respect protection in the current snapshot.
        const auto replay_describe = Ok(service, "terrain.describe", Target(guid), false);
        auto changed_carve = carve;
        changed_carve["depth"] = AutomationValue(6.0);
        auto changed_guard = guard_op;
        changed_guard["protected"] = AutomationValue(false);
        auto replay_request = Target(guid);
        replay_request["expected_revision"] = AutomationValue(std::to_string(handle.GetRevision()));
        replay_request["recipe"] = AutomationValue(AutomationObject{{"version", AutomationValue(1)}, {"algorithm_version", AutomationValue(1)},
            {"base_hash", replay_describe.at("base_hash")}, {"operations", AutomationValue(AutomationArray{AutomationValue(road_op),
                AutomationValue(changed_guard), AutomationValue(changed_carve), AutomationValue(profile_op)})}});
        const auto replay_revision = handle.GetRevision();
        Require(!Invoke(service, "terrain.preview", replay_request)._success && !Invoke(service, "terrain.apply", replay_request)._success &&
            handle.GetRevision() == replay_revision, "Recipe replay cannot bypass current snapshot protection through an older unprotected base");
        TerrainEditSession reset_session;
        String reset_error;
        Require(reset_session.Begin(guid, &reset_error), "open direct owner session for reset protection check");
        auto reset_data = reset_session.Working();
        reset_data._masks.clear();
        Require(!reset_session.ResetBase(std::move(reset_data), &reset_error) && handle.GetRevision() == replay_revision,
            "ResetBase cannot erase current protected masks without authorization");
        reset_session.Cancel();
        auto release = guard_op;
        release["id"] = AutomationValue(Guid::Generate().ToString());
        release["protected"] = AutomationValue(false);
        auto release_request = Request(guid, {AutomationValue(release)});
        Require(!Invoke(service, "terrain.preview", release_request)._success && !Invoke(service, "terrain.apply", release_request)._success,
            "even destructive-capable host needs explicit override to remove protection");
        release_request["override_protected"] = AutomationValue(true);
        Require(!Invoke(service, "terrain.apply", release_request, true, &safe_write)._success,
            "unprotect explicit request still requires destructive host grant");
        Ok(service, "terrain.apply", release_request);
        Require(!FindTerrainMask(handle.Resolve()->GetData(), guard)->_protected, "authorized unprotect preserves ordinary mask identity");
        auto valid_args = Target(guid);
        valid_args["checks"] = AutomationValue(AutomationArray{AutomationValue("masks_valid"), AutomationValue("data_valid"),
            AutomationValue("recipe_consistency")});
        Require(Ok(service, "terrain.validate", valid_args, false).at("passed").AsBool(), "M5 mask/payload/Recipe checks report actual CPU validity");
        auto tiny_history = std::make_shared<TerrainHistoryBudget>();
        Require(tiny_history->_limit_bytes == 64ull * 1024ull * 1024ull, "new shared owner history retains the64MiB default");
        tiny_history->_limit_bytes = 1024u;
        TerrainEditSession budget_session(tiny_history);
        String budget_error;
        Require(budget_session.Begin(guid, &budget_error), "open bounded owner session for mask history rejection");
        TerrainOperation budget_op;
        budget_op._id = Guid::Generate();
        budget_op._kind = ETerrainOperation::kGenerateMask;
        budget_op._mask = Guid::Generate();
        budget_op._mask_name = "history_budget_mask";
        Require(budget_session.Apply(std::span<const TerrainOperation>(&budget_op, 1u), &budget_error),
            "mask candidate stays private before history reservation");
        const auto before_budget_revision = handle.GetRevision();
        const auto before_budget_undo = EditorCommandManager::Get().UndoCount();
        const auto budget_commit = budget_session.Commit();
        Require(!budget_commit._success && budget_commit._error_code == "terrain_history_budget" &&
            handle.GetRevision() == before_budget_revision && EditorCommandManager::Get().UndoCount() == before_budget_undo &&
            tiny_history->_used_bytes == 0u, "mask exact-snapshot history overflow refuses publication and preserves existing Undo without eviction");
        budget_session.Cancel();
        const auto final_data = handle.Resolve()->GetData();
        const auto final_hash = TerrainContentHash(final_data);
        Require(Invoke(service, "asset.save", {{"asset_guid", AutomationValue(guid.ToString())},
            {"expected_revision", AutomationValue(resources.Authoring().EditState(guid)._revision)}})._success,
            "mask save uses existing integer editing_revision token and production payload handler");
        EditorCommandManager::Get().Clear();
        StopResources();
        StartResources(root);
        const auto reopened = AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid);
        Require(reopened && TerrainContentHash(reopened->GetData()) == final_hash && reopened->GetData()._masks.size() == 2u &&
            reopened->GetData()._masks[0]._values == final_data._masks[0]._values &&
            reopened->GetData()._masks[1]._values == final_data._masks[1]._values &&
            reopened->GetData()._masks[1]._protected == final_data._masks[1]._protected,
            "production save/reopen preserves mask bytes, explicit protection metadata and baked hash exactly");
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    if (argc != 2)
        return 2;
    const auto root = std::filesystem::absolute(argv[1]).lexically_normal();
    const auto relative = root.lexically_relative("F:/AiluEngine/TestArtifacts/Terrain/M5");
    const auto relative_merge = root.lexically_relative("F:/AiluEngine/TestArtifacts/Terrain/MainMerge");
    const auto within_stage = [](const auto &path) { return !path.empty() && !path.is_absolute() && *path.begin() != ".."; };
    if ((!within_stage(relative) && !within_stage(relative_merge)) || std::filesystem::exists(root))
        return 2;
    std::filesystem::create_directories(root / "project/Assets");
    std::filesystem::create_directories(root / "project/Library");
    std::filesystem::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "TerrainM5AutomationBackground");
    JobSystem::Init(2u);
    SceneManagement::SceneMgr::Init();
    String failure;
    try
    {
        Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
        StartResources(root);
        RegisterDefaultComponentDescriptors();
        AutomationAdapterRegistry::Get().Initialize();
        ComponentEditorRegistry::Get().Register<ECS::TerrainComponent>("Terrain", "Rendering", 238);
        EditorAutomationService service;
        service.Initialize();
        AutomationContentService::Register(service.Registry());
        AutomationAssetService::Register(service.Registry());
        AutomationWriteService::Register(service.Registry());
        AutomationTerrainService::Register(service.Registry());
        AutomationScatterService::Register(service.Registry());
        CheckM5(service, root);
        CheckScatter(service, root);
        service.Finalize();
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "FAIL " << failure << '\n';
    }
    EditorCommandManager::Get().Clear();
    StopResources();
    SceneManagement::SceneMgr::Shutdown();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    Write(root / "registry-transcript.json", AutomationValue(s_transcript));
    Write(root / "result.json", AutomationValue(AutomationObject{{"passed", AutomationValue(failure.empty())}, {"failure", AutomationValue(failure)},
        {"check_count", AutomationValue(static_cast<u64>(s_checks.size()))}, {"checks", AutomationValue(s_checks)},
        {"fixture_identities", AutomationValue(s_fixture_identities)},
        {"evidence_level", AutomationValue("CPU real registry and production handlers; native MCP transport is a separate runner")}}));
    std::cout << "TerrainM5AutomationSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks.size() << '\n';
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return failure.empty() ? 0 : 1;
}
