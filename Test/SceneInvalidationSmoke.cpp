#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/BVHNode.h"
#include "Framework/Math/Guid.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/ShaderInterop.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <span>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::Render;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;
    u32 s_prepares = 0u;
    u64 s_dispatches = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(f32 actual, f32 expected)
    {
        return std::abs(actual - expected) < 1.0e-4f;
    }

    u64 Count(const CpuDiagnosticCollector &collector, const char *name)
    {
        const auto found = collector.Counters().find(name);
        return found == collector.Counters().end() ? 0u : found->second;
    }

    struct Diagnostics
    {
        CpuDiagnosticCollector _collector;
        CpuDiagnosticCollector *_previous = CpuDiagnosticCollector::Activate(&_collector);
        ~Diagnostics() { CpuDiagnosticCollector::Activate(_previous); }
    };

    void Prepare(Scene &scene, Diagnostics &diagnostics)
    {
        const u64 old_count = scene.SoftwareGeometryRebuildCount();
        const u64 old_dispatches = Count(diagnostics._collector, "scene.gpu_scene_rebuilds");
        scene.PrepareForRender();
        ++s_prepares;
        const u64 dispatches = Count(diagnostics._collector, "scene.gpu_scene_rebuilds") - old_dispatches;
        Require(scene.SoftwareGeometryRebuildCount() - old_count == dispatches, "Scene count matches actual software maintenance dispatch");
        s_dispatches += dispatches;
        Require(!scene.GeometryDirty(), "CPU zero-derived-triangle maintenance consumes geometry dirty state");
        Require(scene.GetTLASBuffer() == nullptr && scene.GetBLASBuffer() == nullptr && scene.GetSceneMeshDataBuffer() == nullptr,
                "CPU fixture never creates GPU render resources");
        Require(scene.TriangleCount() == 0u && scene.TlasRebuildCount() == 0u,
                "CPU fixture reports no completed TLAS or derived triangle packing");
    }

    void SetBounds(Mesh &mesh, f32 width)
    {
        const std::array<AABB, 2> bounds{AABB{{0, 0, 0}, {width, 1, 0}}, AABB{{0, 0, 0}, {width, 1, 0}}};
        mesh.SetBounds(std::span<const AABB>(bounds));
    }

    Ref<Mesh> MakeMesh()
    {
        auto mesh = MakeRef<Mesh>("CPU invalidation mesh");
        const std::array<Vector3f, 3> vertices{Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}};
        const std::array<Vector3f, 3> normals{Vector3f::kForward, Vector3f::kForward, Vector3f::kForward};
        const std::array<Vector2f, 3> uv{Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{0, 1}};
        const std::array<u32, 3> indices{0u, 1u, 2u};
        mesh->SetVertices(std::span<const Vector3f>(vertices));
        mesh->SetNormals(std::span<const Vector3f>(normals));
        mesh->SetUVs(std::span<const Vector2f>(uv));
        mesh->AddSubmesh(std::span<const u32>(indices));
        SetBounds(*mesh, 1.0f);
        return mesh;
    }

    void CheckCpuMeshRevisions()
    {
        // These derived-data meshes are never attached to a Scene or uploaded.
        auto mesh = MakeMesh();
        mesh->BuildDerivedData();
        Require(mesh->HasDerivedData() && mesh->GetTriangleData().size() == 1u && Near(mesh->GetTriangleData()[0].v1.x, 1.0f),
                "CPU derived triangle starts with source positions");
        const auto first_revision = mesh->GeometryRevision();
        const std::array<Vector3f, 3> vertices{Vector3f{0, 0, 0}, Vector3f{2, 0, 0}, Vector3f{0, 1, 0}};
        mesh->SetVertices(std::span<const Vector3f>(vertices));
        SetBounds(*mesh, 2.0f);
        Require(!mesh->HasDerivedData() && mesh->GeometryRevision() > first_revision, "same-pointer position edits invalidate derived readiness");
        mesh->BuildDerivedData();
        Require(Near(mesh->GetTriangleData()[0].v1.x, 2.0f), "same-pointer CPU rebuild replaces triangle positions");
        const std::array<Vector3f, 3> normals{Vector3f::kUp, Vector3f::kUp, Vector3f::kUp};
        mesh->SetNormals(std::span<const Vector3f>(normals));
        Require(!mesh->HasDerivedData(), "normal-only source edits invalidate old derived normals");
        mesh->BuildDerivedData();
        Require(Near(mesh->GetTriangleData()[0].n0.y, 1.0f), "CPU rebuild publishes changed triangle normals");
        const std::array<Vector2f, 3> uv{Vector2f{0.25f, 0.5f}, Vector2f{1, 0}, Vector2f{0, 1}};
        mesh->SetUVs(std::span<const Vector2f>(uv));
        Require(!mesh->HasDerivedData(), "UV0-only edit invalidates old derived UVs");
        mesh->BuildDerivedData();
        Require(Near(mesh->GetTriangleData()[0].uv0.x, 0.25f), "CPU rebuild publishes changed triangle UV0");
        HeapVector<AABB, EMemoryTag::kResource> bounds(mesh->GetTriangleBounds().begin(), mesh->GetTriangleBounds().end());
        HeapVector<TriangleData, EMemoryTag::kResource> triangles(mesh->GetTriangleData().begin(), mesh->GetTriangleData().end());
        HeapVector<BVHNode, EMemoryTag::kResource> nodes(mesh->GetBVHNodes().begin(), mesh->GetBVHNodes().end());
        HeapVector<Vector2UInt, EMemoryTag::kResource> ranges;
        ranges.push_back({mesh->GetBVHNodeStart(0u), mesh->GetBVHNodeCount(0u)});
        const auto before_publish = mesh->GeometryRevision();
        mesh->SetDerivedData(std::move(bounds), std::move(triangles), std::move(nodes), std::move(ranges), 1u);
        Require(mesh->HasDerivedData() && mesh->GeometryRevision() > before_publish && Near(mesh->GetTriangleData()[0].v1.x, 2.0f),
                "SetDerivedData publishes one complete CPU snapshot with a new revision");
        mesh->Clear();
        Require(!mesh->HasDerivedData() && mesh->GetTriangleData().empty() && mesh->GetBVHNodes().empty(),
                "Clear cannot retain old CPU triangles or BVH nodes");
        mesh->BuildDerivedData();
        Require(mesh->HasDerivedData() && mesh->GetTriangleCount() == 0u && mesh->GetTriangleData().empty(),
                "empty CPU rebuild is a valid empty result");
        mesh->SetVertices(std::span<const Vector3f>(vertices));
        const std::array<u32, 3> indices{0u, 1u, 2u};
        mesh->AddSubmesh(std::span<const u32>(indices));
        SetBounds(*mesh, 2.0f);
        mesh->BuildDerivedData();
        Require(mesh->HasDerivedData() && mesh->GetTriangleData().size() == 1u && Near(mesh->GetTriangleData()[0].v1.x, 2.0f),
                "same Mesh object refills after Clear without stale triangle data");
    }

    void CheckLazySoftwareRayTracingBuild()
    {
        auto lazy_mesh = MakeMesh();
        Require(!lazy_mesh->HasDerivedData() && lazy_mesh->GetBVHNodes().empty() && lazy_mesh->GetTriangleCount() == 1u,
                "newly constructed static mesh tracks triangle count without eager BVH");

        SkeletonMesh sk_mesh("CPU skeleton mesh");
        const std::array<Vector3f, 3> vertices{Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}};
        const std::array<u32, 3> indices{0u, 1u, 2u};
        sk_mesh.SetVertices(std::span<const Vector3f>(vertices));
        sk_mesh.AddSubmesh(std::span<const u32>(indices));
        SetBounds(sk_mesh, 1.0f);
        sk_mesh.BuildDerivedData();
        Require(!sk_mesh.HasDerivedData() && sk_mesh.GetBVHNodes().empty() && sk_mesh.GetTriangleCount() == 1u,
                "SkeletonMesh skips CPU BVH construction while retaining triangle count");

        Diagnostics diagnostics;
        Scene scene("Lazy BVH CPU scene", false);
        auto material = MakeRef<Material>();
        const auto actor = scene.AddObject(lazy_mesh, material);
        Prepare(scene, diagnostics);
        Require(!lazy_mesh->HasDerivedData() && lazy_mesh->GetBVHNodes().empty() && scene.TriangleCount() == 0u,
                "normal scene prepare does not eagerly build mesh BVH");

        const auto disabled_actor = scene.AddObject(MakeMesh(), material);
        scene.SetEntityEnabled(disabled_actor, false);
        auto &disabled_mesh = scene.GetRegister().GetComponent<StaticMeshComponent>(disabled_actor)->_p_mesh;
        scene.EnsureSoftwareRayTracingData();
        Require(lazy_mesh->HasDerivedData() && !lazy_mesh->GetBVHNodes().empty() && scene.TriangleCount() == 1u,
                "EnsureSoftwareRayTracingData lazily builds BVH for enabled static meshes");
        Require(!disabled_mesh->HasDerivedData() && disabled_mesh->GetBVHNodes().empty(),
                "EnsureSoftwareRayTracingData skips disabled entities");

        {
            struct JobScope
            {
                JobScope() { JobSystem::Init(2u); }
                ~JobScope() { JobSystem::Shutdown(); }
            } jobs;
            Require(JobSystem::TryGet() && JobSystem::Get().GetWorkerCount() == 2u, "two-worker job service is active");
            auto first = MakeMesh();
            auto second = MakeMesh();
            auto disabled = MakeMesh();
            Scene parallel_scene("Parallel lazy BVH CPU scene", false);
            parallel_scene.AddObject(first, material);
            parallel_scene.AddObject(first, material);
            parallel_scene.AddObject(second, material);
            const auto disabled_entity = parallel_scene.AddObject(disabled, material);
            parallel_scene.SetEntityEnabled(disabled_entity, false);
            const auto first_revision = first->GeometryRevision();
            const auto second_revision = second->GeometryRevision();
            const auto disabled_revision = disabled->GeometryRevision();
            parallel_scene.EnsureSoftwareRayTracingData();
            Require(first->HasDerivedData() && second->HasDerivedData() && first->GeometryRevision() == first_revision + 1u
                    && second->GeometryRevision() == second_revision + 1u, "job-dispatched unique meshes build once each");
            Require(!disabled->HasDerivedData() && disabled->GeometryRevision() == disabled_revision, "disabled mesh is not dispatched");
            parallel_scene.EnsureSoftwareRayTracingData();
            Require(first->GeometryRevision() == first_revision + 1u && second->GeometryRevision() == second_revision + 1u,
                    "repeated lazy ensure does not rebuild ready meshes");
        }
    }

    void CheckGeometryDispatch()
    {
        Diagnostics diagnostics;
        Scene scene("CPU Scene maintenance", false);
        auto mesh = MakeMesh();
        // Retain old derived arrays while readiness is false, exercising Scene's actual skip guard without a GPU upload.
        mesh->BuildDerivedData();
        const std::array<Vector3f, 3> normals{Vector3f::kForward, Vector3f::kForward, Vector3f::kForward};
        mesh->SetNormals(std::span<const Vector3f>(normals));
        auto material = MakeRef<Material>();
        const auto actor = scene.AddObject(mesh, material);
        auto &registry = scene.GetRegister();
        registry.AddComponent<LightComponent>(actor);
        registry.AddComponent<ECS::CCamera>(actor);
        registry.AddComponent<EnvironmentComponent>(actor);
        Prepare(scene, diagnostics);
        Prepare(scene, diagnostics);
        const auto baseline = scene.SoftwareGeometryRebuildCount();
        registry.GetComponent<StaticMeshComponent>(actor)->_p_mats[0] = MakeRef<Material>();
        scene.MarkDocumentEdited();
        registry.GetComponent<LightComponent>(actor)->_light._intensity = 3.0f;
        scene.MarkDocumentEdited();
        registry.GetComponent<ECS::CCamera>(actor)->_camera.VerticalFov(65.0f);
        scene.MarkDocumentEdited();
        registry.GetComponent<EnvironmentComponent>(actor)->_intensity = 2.0f;
        scene.MarkDocumentEdited();
        Require(scene.RenameEntity(actor, "Document renamed"), "rename actual renderable");
        Require(!scene.GeometryDirty(), "material/light/camera/world/name edits do not dirty software geometry");
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == baseline, "nongeometric properties do not dispatch software maintenance");
        registry.GetComponent<TransformComponent>(actor)->SetLocalPosition({3, 0, 0});
        scene.MarkDocumentEdited();
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == baseline &&
                    Near(registry.GetComponent<StaticMeshComponent>(actor)->_transformed_aabbs[1]._min.x, 3.0f),
                "transform updates real world bounds without software repacking");
        const auto parent = scene.AddObject("Parent");
        registry.GetComponent<TransformComponent>(parent)->SetLocalPosition({4, 0, 0});
        const auto hierarchy_revision = scene.StructureRevision();
        Require(scene.Reparent(actor, parent, false), "reparent through the production hierarchy API");
        Prepare(scene, diagnostics);
        SceneStructureDelta delta;
        Require(scene.QueryStructureDelta(hierarchy_revision, delta) &&
                    std::find(delta._reparented_entities.begin(), delta._reparented_entities.end(), actor) != delta._reparented_entities.end(),
                "reparent preserves the actual structure delta");
        Require(Near(registry.GetComponent<StaticMeshComponent>(actor)->_transformed_aabbs[1]._min.x, 7.0f),
                "reparent recomputes inherited world bounds");
        auto count = scene.SoftwareGeometryRebuildCount();
        const std::array<Vector3f, 3> vertices{Vector3f{0, 0, 0}, Vector3f{2, 0, 0}, Vector3f{0, 1, 0}};
        mesh->SetVertices(std::span<const Vector3f>(vertices));
        SetBounds(*mesh, 2.0f);
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == ++count &&
                    Near(registry.GetComponent<StaticMeshComponent>(actor)->_transformed_aabbs[1]._max.x, 9.0f),
                "same pointer/submesh position revision refreshes world bounds and software maintenance");
        mesh->SetNormals(std::span<const Vector3f>(normals));
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == ++count, "normal-only geometry revision is observed with unchanged bounds");
        const std::array<Vector2f, 3> uv{Vector2f{0.5f, 0.5f}, Vector2f{1, 0}, Vector2f{0, 1}};
        mesh->SetUVs(std::span<const Vector2f>(uv));
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == ++count, "UV0-only geometry revision is observed with unchanged bounds");
        Require(scene.SetEntityEnabled(actor, false), "disable the actual renderable");
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == ++count, "entity visibility changes active renderable membership");
        Require(!scene.SetEntityEnabled(actor, false), "same enabled state is a no-op");
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == count, "same visibility does not redispatch maintenance");
        Require(scene.SetEntityEnabled(actor, true), "restore actual renderable visibility");
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == ++count, "restoring active membership redispatches maintenance");
        registry.SetComponentEnabled<StaticMeshComponent>(actor, false);
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == ++count, "component disable changes active renderable membership");
        registry.SetComponentEnabled<StaticMeshComponent>(actor, true);
        Prepare(scene, diagnostics);
        Require(scene.SoftwareGeometryRebuildCount() == ++count, "component enable restores active membership");
        const auto revision = scene.EditRevision();
        scene.MarkEdited();
        Require(scene.GeometryDirty() && scene.EditRevision() == revision + 1u, "legacy MarkEdited remains conservative");
        Prepare(scene, diagnostics);
        scene.MarkDirty();
        Require(scene.GeometryDirty() && scene.EditRevision() == revision + 1u, "legacy MarkDirty keeps edit revision semantics");
        Prepare(scene, diagnostics);
    }

    void Write(const Path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream << text;
        Require(stream.good(), "write isolated CPU fixture");
    }

    void CheckEditingAndMutations(AssetSystem &assets)
    {
        SceneAssetDocument document;
        const auto source_guid = Guid::Generate();
        const auto actor_guid = Guid::Generate();
        document._header._guid = source_guid.ToString();
        document._header._asset_type = "Ailu::SceneManagement::Scene";
        document._header._asset_name = "Invalidation owner fixture";
        document._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        SceneEntityDocument actor_row;
        actor_row._entity_guid = actor_guid;
        actor_row._tag_component._name = "Original";
        actor_row._has_transform_component = actor_row._has_hierarchy_component = true;
        document._entities.push_back(actor_row);
        JsonArchive archive;
        document.Serialize(archive);
        const String uri = "project://Scenes/Invalidation.almap";
        Write(AssetSystem::GetResSysPath(uri), archive.SaveToString());
        SceneMgr manager;
        const auto scene = manager.OpenScene(uri);
        Require(scene && !assets.Authoring().EditState(source_guid).IsDirty(), "open a clean manager-owned editing instance");
        const auto actor = scene->FindEntity(actor_guid);
        Diagnostics diagnostics;
        Prepare(*scene, diagnostics);
        const auto clean_revision = scene->EditRevision();
        scene->GetRegister().GetComponent<TagComponent>(actor)->_name = "Saved document edit";
        scene->MarkDocumentEdited();
        Require(scene->EditRevision() == clean_revision + 1u && scene->HasUnsavedEdits() &&
                    assets.Authoring().EditState(source_guid).IsDirty() && !scene->GeometryDirty(),
                "owned document edit advances edit/asset state without geometry invalidation");
        const auto software_count = scene->SoftwareGeometryRebuildCount();
        Prepare(*scene, diagnostics);
        Require(scene->SoftwareGeometryRebuildCount() == software_count, "owned document-only change does not repack");
        Require(manager.SaveScene(*scene), "save the actual editing instance through AssetSystem publication");
        String error;
        const auto saved = assets.GetHandle<SceneAssetDocument>(source_guid).Resolve();
        const auto reopened = saved ? SceneMgr::InstantiateDocument(*saved, false, &error) : nullptr;
        Require(reopened && reopened->GetRegister().GetComponent<TagComponent>(reopened->FindEntity(actor_guid))->_name == "Saved document edit",
                "saved document reopens with the authored value");
        Require(!assets.Authoring().EditState(source_guid).IsDirty(), "explicit save clears source asset dirty state");
        const auto saved_revision = scene->EditRevision();
        scene->InvalidateGeometry();
        Require(scene->GeometryDirty() && scene->TlasDirty() && scene->EditRevision() == saved_revision &&
                    !assets.Authoring().EditState(source_guid).IsDirty(), "geometry invalidation does not edit the owned document");
        Prepare(*scene, diagnostics);
        manager.EnterPlayMode();
        Require(manager.IsPlaying() && manager.ActiveScene() != scene.get(), "create a real Play clone");
        auto *play = manager.ActiveScene();
        Require(play->RenameEntity(play->FindEntity(actor_guid), "Play only"), "edit the Play entity");
        Require(!assets.Authoring().EditState(source_guid).IsDirty() && scene->EditRevision() == saved_revision && !manager.SaveScene(*play),
                "Play clone cannot dirty or save the source document");
        manager.ExitPlayMode();
        Require(manager.ActiveScene() == scene.get(), "Play exit restores the owned editor scene");
        auto preview = MakeRef<Scene>("Temporary preview", false);
        preview->SetAssetGuid(source_guid);
        const auto preview_actor = preview->AddObject("Preview", Guid::Generate(), true);
        manager.OpenTemporaryScene(preview);
        preview->RenameEntity(preview_actor, "Preview only");
        Require(manager.HasTemporarySceneEdits() && !assets.Authoring().EditState(source_guid).IsDirty(),
                "preview tracks local edits without dirtying the same-GUID source asset");
        manager.CloseTemporaryScene();
        Prepare(*scene, diagnostics);
        auto &registry = scene->GetRegister();
        const auto old_structure = scene->StructureRevision();
        const auto old_edits = scene->EditRevision();
        const auto old_name = registry.GetComponent<TagComponent>(actor)->_name;
        Require(scene->BeginEntityMutation(), "begin caller-restored rollback");
        Require(!scene->BeginEntityMutation(), "nested mutation begin is rejected without consuming the existing batch");
        registry.GetComponent<TagComponent>(actor)->_name = "Rolled back";
        scene->MarkDocumentEdited();
        scene->InvalidateGeometry();
        const auto temporary = scene->AddObject("Unpublished leaf");
        const auto temporary_guid = scene->GetEntityGuid(temporary);
        registry.GetComponent<TagComponent>(actor)->_name = old_name;
        Require(scene->DiscardUnpublishedEntity(temporary), "caller actually restores the newly created leaf before rollback");
        scene->EndEntityMutation(false);
        SceneStructureDelta delta;
        Require(!scene->IsEntityMutationActive() && registry.GetComponent<TagComponent>(actor)->_name == old_name &&
                    !scene->HasEntityGuid(temporary_guid) && scene->EditRevision() == old_edits && scene->StructureRevision() == old_structure &&
                    !scene->GeometryDirty() && !assets.Authoring().EditState(source_guid).IsDirty() &&
                    scene->QueryStructureDelta(old_structure, delta) && delta._added_entities.empty() && delta._removed_entities.empty(),
                "rollback discards pending flags/deltas only after caller restored real ECS state");
        Require(scene->BeginEntityMutation(), "begin document-only commit");
        registry.GetComponent<TagComponent>(actor)->_name = "Committed batch";
        scene->MarkDocumentEdited();
        scene->MarkDocumentEdited();
        Require(scene->EditRevision() == old_edits && !assets.Authoring().EditState(source_guid).IsDirty() && !scene->GeometryDirty(),
                "pending document edits do not publish revisions or asset dirty before commit");
        scene->EndEntityMutation(true);
        Require(scene->EditRevision() == old_edits + 1u && scene->StructureRevision() == old_structure &&
                    assets.Authoring().EditState(source_guid).IsDirty() && !scene->GeometryDirty(),
                "document-only batch commits exactly one edit without structure or geometry work");
        Require(manager.SaveScene(*scene), "save committed document batch");
        const auto before_structure_commit = scene->StructureRevision();
        const auto before_structure_edits = scene->EditRevision();
        Require(scene->BeginEntityMutation(), "begin ordinary structural commit");
        const auto first_added = scene->AddObject("Committed leaf A");
        const auto second_added = scene->AddObject("Committed leaf B");
        scene->EndEntityMutation(true);
        Require(scene->StructureRevision() == before_structure_commit + 1u && scene->EditRevision() == before_structure_edits + 1u &&
                    assets.Authoring().EditState(source_guid).IsDirty() && !scene->GeometryDirty() &&
                    scene->QueryStructureDelta(before_structure_commit, delta) && delta._added_entities.size() == 2u &&
                    std::find(delta._added_entities.begin(), delta._added_entities.end(), first_added) != delta._added_entities.end() &&
                    std::find(delta._added_entities.begin(), delta._added_entities.end(), second_added) != delta._added_entities.end(),
                "ordinary structural batch merges two real additions into one edit/revision without nonrenderable geometry work");
        Require(manager.SaveScene(*scene), "save ordinary structural commit before testing streaming isolation");
        const auto before_stream_structure = scene->StructureRevision();
        const auto before_stream_edits = scene->EditRevision();
        const auto before_streaming = scene->StreamingStructureRevision();
        const auto before_nonstreaming = scene->NonStreamingStructureRevision();
        Require(scene->BeginEntityMutation(true), "begin actual streaming-integration boundary");
        const auto streamed = scene->AddObject("Integrated mesh");
        auto &component = registry.AddComponent<StaticMeshComponent>(streamed);
        component._p_mesh = MakeMesh();
        scene->MarkStructureChanged();
        scene->MarkDocumentEdited();
        scene->EndEntityMutation(true);
        Require(scene->StructureRevision() == before_stream_structure + 1u && scene->StreamingStructureRevision() == before_streaming + 1u &&
                    scene->NonStreamingStructureRevision() == before_nonstreaming && scene->EditRevision() == before_stream_edits &&
                    !assets.Authoring().EditState(source_guid).IsDirty() && scene->GeometryDirty() &&
                    scene->QueryStructureDelta(before_stream_structure, delta) && delta._added_entities.size() == 1u && delta._added_entities[0] == streamed,
                "streaming batch retains actual structural/geometry effects without editing the source document");
        Prepare(*scene, diagnostics);
        SceneShutdownContext shutdown;
        manager.ShutdownScenes(shutdown);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(2u, "SceneInvalidationCpu");
    int result = 0;
    String failure;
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
        Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        AssetSystem assets;
        Require(assets.Initialize(config) == 0, "initialize actual CPU-only AssetSystem");
        CheckCpuMeshRevisions();
        CheckLazySoftwareRayTracingBuild();
        CheckGeometryDispatch();
        CheckEditingAndMutations(assets);
        assets.BeginShutdown();
        assets.Drain();
        assets.ReleaseRuntimeResources();
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        result = 1;
    }
    std::ofstream report(root / "result.json", std::ios::binary);
    report << "{\"status\":\"" << (result ? "FAIL" : "PASS") << "\",\"checks\":" << s_checks << ",\"cpu_prepares\":" << s_prepares
           << ",\"software_maintenance_dispatches\":" << s_dispatches << ",\"gpu_initialized\":false,\"tlas_acceptance\":\"NOT_TESTED\","
              "\"scope\":\"CPU document/edit/structure/mutation ownership, source mesh revision/data and zero-derived-triangle dispatch; "
              "no GPU/TLAS packing acceptance\","
              "\"failure\":" << std::quoted(failure) << "}";
    if (!report.good())
        result = 1;
    std::cout << "SceneInvalidationSmoke " << (result ? "FAIL " : "PASS ") << s_checks << " checks " << failure << '\n';
    Core::ThreadPool::Shutdown();
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
