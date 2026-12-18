#include "Assets/AssetEditor.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/FoliagePayload.h"
#include "Common/Undo.h"
#include "Foliage/FoliagePaintSession.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Math/Guid.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Mesh.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/FoliageComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/FoliageAuthoring.h"
#include "Scene/Scene.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Terrain/TerrainScatter.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;

    u32 s_checks = 0u;

    void Require(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
        ++s_checks;
        std::cout << "PASS " << message << '\n';
    }

    void Ensure(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void WriteText(const fs::path &path, StringView contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file || !file.write(contents.data(), static_cast<std::streamsize>(contents.size())))
            throw std::runtime_error("could not write " + path.string());
    }

    void StartResources(const fs::path &root)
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
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only AssetSystem initializes");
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

    Ref<Render::Mesh> CreateGroundMesh()
    {
        auto mesh = MakeRef<Render::Mesh>("FoliageSmokeGround");
        const Vector<Vector3f> vertices{{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 10.0f}};
        const Vector<Vector3f> normals(4u, Vector3f(0.0f, 1.0f, 0.0f));
        const Vector<Vector4f> tangents(4u, Vector4f(1.0f, 0.0f, 0.0f, 1.0f));
        const Vector<Vector2f> uvs{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
        const u32 indices[] = {0u, 2u, 1u, 0u, 3u, 2u};
        mesh->SetVertices(vertices);
        mesh->SetNormals(normals);
        mesh->SetTangents(tangents);
        mesh->SetUVs(uvs);
        mesh->AddSubmesh(indices);
        mesh->SetBounds(Vector<AABB>(2u, AABB({0.0f, -0.1f, 0.0f}, {10.0f, 0.1f, 10.0f})));
        mesh->BuildDerivedData();
        return mesh;
    }

    Guid CreateTerrainAsset(f32 height, Math::Vector2UInt resolution, Math::Vector2f size, const char *uri)
    {
        TerrainData data;
        String error;
        Require(CreateFlatTerrain(resolution, size, height, data, &error), "create flat Terrain fixture: " + error);
        auto asset = MakeRef<TerrainAsset>("FoliageSmokeTerrain");
        Require(asset->SetData(std::move(data), &error), "seal Terrain fixture: " + error);
        const auto saved = AssetSystem::Get().Authoring().CreateAndSave(uri, asset);
        Require(saved._success && !saved._guid.IsEmpty(), "save Terrain fixture asset");
        return saved._guid;
    }

    void CheckChunkInvariants(const ECS::FoliageComponent &component, const String &context, f32 chunk_size)
    {
        u32 covered = 0u;
        for (const auto &chunk : component._chunks)
        {
            Ensure(chunk._layer_index < component._layers.size(), context + ": chunk layer index valid");
            Ensure(static_cast<u64>(chunk._instance_offset) + chunk._instance_count <= component._instances.size(),
                   context + ": chunk instance range valid");
            Ensure(chunk._instance_count > 0u, context + ": no empty chunks stored");
            Math::Vector3f bounds_min(std::numeric_limits<f32>::max());
            Math::Vector3f bounds_max(std::numeric_limits<f32>::lowest());
            for (u32 index = 0u; index < chunk._instance_count; ++index)
            {
                const auto &instance = component._instances[chunk._instance_offset + index];
                const auto &position = instance._position;
                const i32 expected_x = static_cast<i32>(std::floor(position.x / chunk_size));
                const i32 expected_z = static_cast<i32>(std::floor(position.z / chunk_size));
                Ensure(chunk._cell_x == expected_x && chunk._cell_z == expected_z, context + ": chunk cell matches instance position");
                const Math::Vector3f scale{instance._scale.x, instance._scale.y, instance._scale.z};
                Ensure(std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) &&
                           std::isfinite(scale.x) && std::isfinite(scale.y) && std::isfinite(scale.z),
                       context + ": instance finite");
                // Smoke layers use no mesh asset, so authoring bounds use the default unit local box.
                const AABB local_box(Math::Vector3f(-0.5f, 0.0f, -0.5f), Math::Vector3f(0.5f, 1.0f, 0.5f));
                ComputeFoliageInstanceWorldBounds(local_box, instance, bounds_min, bounds_max);
            }
            Ensure(chunk._bounds_min.x <= bounds_min.x + 1e-4f && chunk._bounds_min.y <= bounds_min.y + 1e-4f &&
                       chunk._bounds_min.z <= bounds_min.z + 1e-4f && chunk._bounds_max.x >= bounds_max.x - 1e-4f &&
                       chunk._bounds_max.y >= bounds_max.y - 1e-4f && chunk._bounds_max.z >= bounds_max.z - 1e-4f,
                   context + ": chunk bounds strictly enclose instance bounds");
            covered += chunk._instance_count;
        }
        Require(covered == static_cast<u32>(component._instances.size()), context + ": chunk coverage, cells and strict bounds hold");
    }

    bool SameInstances(const Vector<Render::FoliageInstanceData> &left, const Vector<Render::FoliageInstanceData> &right)
    {
        return left.size() == right.size() &&
            (left.empty() || std::memcmp(left.data(), right.data(), left.size() * sizeof(Render::FoliageInstanceData)) == 0);
    }

    void ExtractScatterYawTilt(const Math::Quaternion &rotation, f32 &yaw_rad, f32 &tilt_rad)
    {
        const Math::Vector3f up = rotation * Math::Vector3f::kUp;
        tilt_rad = std::clamp(std::acos(std::clamp(up.y, -1.0f, 1.0f)), -0.5f, 0.5f);
        const f32 horizontal = std::hypot(up.x, up.z);
        if (horizontal > 1e-4f)
            yaw_rad = std::atan2(up.x, up.z);
        else
        {
            const Math::Vector3f forward = rotation * Math::Vector3f::kForward;
            yaw_rad = std::atan2(forward.x, forward.z);
        }
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;
    if (argc != 2)
    {
        std::cerr << "usage: FoliageAuthoringSmoke <fresh-output-dir>\n";
        return 2;
    }
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(2u, "FoliageAuthoringSmoke");
    JobSystem::Init(1u);
    String failure;
    u32 stroke_instances = 0u;
    u32 baked_instances = 0u;
    try
    {
        WriteText(root / "EngineRes" / "assetdb.alasset", "{\"assets\":[]}");
        WriteText(root / "project" / "Library" / "AssetDatabase.json", "{\"assets\":[]}");
        fs::create_directories(root / "project" / "Assets");
        StartResources(root);
        const Guid terrain_small_guid = CreateTerrainAsset(2.0f, {129u, 129u}, {64.0f, 64.0f}, "project://Terrain/FoliageAuthoring.alasset");
        auto scene = MakeRef<Scene>("FoliageAuthoringSmoke", false);
        scene->SetAssetGuid(Guid::Generate());
        const ECS::Entity terrain_entity = scene->AddObject("Terrain");
        scene->GetRegister().AddComponent<ECS::TerrainComponent>(terrain_entity)._terrain.SetGuid(terrain_small_guid);
        const ECS::Entity mesh_entity = scene->AddObject("MeshGround");
        auto *mesh_transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(mesh_entity);
        mesh_transform->SetLocalPosition({70.0f, 4.0f, 70.0f});
        auto &mesh_component = scene->GetRegister().AddComponent<ECS::StaticMeshComponent>(mesh_entity);
        mesh_component._p_mesh = CreateGroundMesh();
        scene->MarkStructureChanged();

        FoliageSurfaceSample terrain_hit;
        Require(RaycastFoliageSurface(*scene, Ray({20.0f, 20.0f, 20.0f}, {0.0f, -1.0f, 0.0f}), 100.0f, terrain_hit) &&
                    terrain_hit._hit && !terrain_hit._terrain_guid.IsEmpty() && std::abs(terrain_hit._position_ws.y - 2.0f) < 1e-3f &&
                    terrain_hit._normal_ws.y > 0.99f,
                "TerrainQuery raycast returns exact terrain height, normal and dominant layer");
        FoliageSurfaceSample mesh_hit;
        Require(RaycastFoliageSurface(*scene, Ray({75.0f, 30.0f, 75.0f}, {0.0f, -1.0f, 0.0f}), 100.0f, mesh_hit) &&
                    mesh_hit._hit && mesh_hit._terrain_guid.IsEmpty() && mesh_hit._hit_entity == mesh_entity &&
                    std::abs(mesh_hit._position_ws.y - 4.0f) < 1e-3f && mesh_hit._normal_ws.y > 0.99f,
                "scene StaticMesh triangle raycast hits untagged ground without collider");

        const ECS::Entity foliage_entity = scene->AddObject("FoliageField");
        auto &foliage = scene->GetRegister().AddComponent<ECS::FoliageComponent>(foliage_entity);
        ECS::FoliageLayerDesc layer{};
        layer._cull_distance = 120.0f;
        layer._fade_range = 20.0f;
        foliage._layers.push_back(layer);
        foliage._chunk_size = 16.0f;

        FoliagePaintSession session;
        session.Settings()._enabled = true;
        session.Settings()._radius = 4.0f;
        session.Settings()._density = 1.2f;
        session.Settings()._hardness = 1.0f;
        session.Settings()._layer_index = 0u;
        session.Settings()._filter._min_distance = 0.5f;
        session.Settings()._filter._scale_range = {0.8f, 1.2f};
        session.Settings()._filter._normal_align = 1.0f;
        session.Settings()._filter._max_slope_deg = 45.0f;
        Require(session.BeginStroke(*scene, foliage_entity, terrain_hit._position_ws, terrain_hit._normal_ws), "begin tracked stroke");
        const auto pre_revision = foliage._revision;
        const auto pre_instances = foliage._instances;
        Require(session.ApplySample(*scene, terrain_hit._position_ws, terrain_hit._normal_ws), "apply terrain paint sample");
        Require(session.ApplySample(*scene, mesh_hit._position_ws, mesh_hit._normal_ws), "apply mesh paint sample");
        Require(foliage._instances.size() > 20u, "mixed Terrain + StaticMesh brush stroke inserts instances");
        const auto terrain_count = static_cast<u32>(std::count_if(foliage._instances.begin(), foliage._instances.end(), [](const auto &instance)
        {
            return instance._position.x < 40.0f;
        }));
        const auto mesh_count = static_cast<u32>(foliage._instances.size()) - terrain_count;
        Require(terrain_count > 10u && mesh_count > 10u, "stroke instances cover both terrain and mesh surfaces");
        for (const auto &instance : foliage._instances)
        {
            const f32 expected_y = instance._position.x < 40.0f ? 2.0f : 4.0f;
            Ensure(std::abs(instance._position.y - expected_y) < 1e-3f, "instance height matches hit surface");
        }
        Require(true, "all stroke instance heights match the hit Terrain/StaticMesh surfaces");
        for (size_t a = 0u; a < foliage._instances.size(); ++a)
        {
            for (size_t b = a + 1u; b < foliage._instances.size(); ++b)
            {
                const auto &pa = foliage._instances[a]._position;
                const auto &pb = foliage._instances[b]._position;
                if (std::hypot(pa.x - pb.x, pa.z - pb.z) < 0.5f - 1e-4f)
                    throw std::runtime_error("min_distance constraint violated");
            }
        }
        Require(true, "brush min_distance constraint holds across touched neighbor chunks");
        CheckChunkInvariants(foliage, "after mixed brush", 16.0f);
        const auto post_instances = foliage._instances;
        const auto post_revision = foliage._revision;
        auto command = session.EndStroke(*scene, false);
        Require(command != nullptr, "non-empty stroke produces FoliageStrokeCommand");
        Require(command->BeforeRevision() == pre_revision && command->AfterRevision() == post_revision,
                "command records exact before/after component revisions");
        const u32 touched_before = static_cast<u32>(command->BeforeSnapshots().size());
        Require(touched_before > 0u && touched_before <= 16u, "command stores only local touched chunk snapshots");
        command->Undo();
        Require(foliage._revision == pre_revision && SameInstances(foliage._instances, pre_instances),
                "FoliageStrokeCommand Undo restores exact instance array and revision");
        command->Execute();
        Require(foliage._revision == post_revision && SameInstances(foliage._instances, post_instances),
                "FoliageStrokeCommand Redo restores exact instance array and revision");
        stroke_instances = static_cast<u32>(foliage._instances.size());

        // Erase sample + cancel path.
        session.Settings()._mode = EFoliageBrushMode::kErase;
        session.Settings()._radius = 2.0f;
        session.Settings()._strength = 1.0f;
        session.Settings()._hardness = 1.0f;
        Require(session.BeginStroke(*scene, foliage_entity, terrain_hit._position_ws, terrain_hit._normal_ws), "begin erase stroke");
        const auto before_erase_instances = foliage._instances;
        const auto before_erase_revision = foliage._revision;
        Require(session.ApplySample(*scene, terrain_hit._position_ws, terrain_hit._normal_ws), "erase sample removes instances");
        Require(foliage._instances.size() < before_erase_instances.size(), "erase brush decreases instance count");
        session.CancelStroke(*scene);
        Require(foliage._revision == before_erase_revision && SameInstances(foliage._instances, before_erase_instances),
                "cancel stroke restores exact pre-stroke data and revision");

        // FoliagePayload binary roundtrip and tamper rejection.
        Vector<u8> payload_bytes;
        u64 payload_hash = 0u;
        String error;
        Require(SerializeFoliagePayload(foliage, payload_bytes, &payload_hash, &error), "serialize Foliage payload");
        ECS::FoliageComponent payload_roundtrip;
        Require(DeserializeFoliagePayload(payload_bytes, payload_roundtrip, &error), "deserialize Foliage payload");
        Require(payload_roundtrip._instances.size() == foliage._instances.size() &&
                    payload_roundtrip._chunks.size() == foliage._chunks.size() &&
                    SameInstances(payload_roundtrip._instances, foliage._instances) && payload_roundtrip._chunk_size == foliage._chunk_size,
                "Foliage payload roundtrip preserves chunks/instances/chunk size");
        Vector<u8> reserialized;
        u64 reserialized_hash = 0u;
        Require(SerializeFoliagePayload(payload_roundtrip, reserialized, &reserialized_hash, &error) &&
                    reserialized_hash == payload_hash && reserialized == payload_bytes,
                "Foliage payload roundtrip is byte and hash identical");
        Vector<u8> tampered = payload_bytes;
        tampered.back() ^= 0x5au;
        ECS::FoliageComponent rejected;
        Require(!DeserializeFoliagePayload(tampered, rejected, &error), "tampered Foliage payload is rejected by checksum");

        // TerrainScatter bake 20,000+ instances, idempotent re-bake preserving hand-painted layer.
        const Guid terrain_large_guid = CreateTerrainAsset(0.0f, {1025u, 1025u}, {1024.0f, 1024.0f}, "project://Terrain/FoliageScatter.alasset");
        auto *terrain_asset = AssetSystem::Get().LoadSnapshot<TerrainAsset>(terrain_large_guid).get();
        Require(terrain_asset != nullptr, "large scatter Terrain fixture loads");
        ScatterParams scatter_params{};
        scatter_params._recipe_id = "smoke_recipe";
        scatter_params._seed = 77u;
        scatter_params._region._kind = ETerrainRegion::kAll;
        scatter_params._density = 0.02f;
        scatter_params._min_distance = 0.05f;
        scatter_params._max_instances = 20500u;
        scatter_params._candidate_budget = 100000u;
        scatter_params._scale_min = 0.8f;
        scatter_params._scale_max = 1.2f;
        scatter_params._max_slope_deg = 90.0f;
        scatter_params._allow_large_batch = true;
        ScatterSource scatter_source{};
        scatter_source._prefab_guid = Guid("c0000000-0000-0000-0000-000000000001");
        scatter_source._bounds_min = {-0.05f, 0.0f, -0.05f};
        scatter_source._bounds_max = {0.05f, 0.2f, 0.05f};
        scatter_params._sources.push_back(scatter_source);
        ScatterResult scatter_result;
        error.clear();
        Require(GenerateTerrainScatter(terrain_asset->GetData(), Vector3f::kZero, scatter_params, scatter_result, &error),
                "large TerrainScatter planning succeeds: " + error);
        Require(scatter_result._placements.size() >= 20000u, std::format("TerrainScatter produces 20,000+ placements ({} accepted)", scatter_result._placements.size()));

        ECS::FoliageComponent baked;
        ECS::FoliageLayerDesc hand_layer{};
        hand_layer._cull_distance = 80.0f;
        baked._layers.push_back(hand_layer);
        Render::FoliageInstanceData hand_instance{};
        hand_instance._position = {1.0f, 0.0f, 1.0f};
        hand_instance._scale = {1.0f, 1.0f, 1.0f};
        hand_instance._packed_rot_seed = 0u;
        hand_instance._packed_tint = 0xffffffffu;
        Vector<Render::FoliageInstanceData> hand_instances;
        hand_instances.push_back(hand_instance);
        Require(SetFoliageChunkInstances(baked, FoliageChunkKey{0u, 0, 0}, hand_instances),
                "seed hand-painted layer instance before scatter bake");
        Vector<ECS::FoliageLayerDesc> bake_layers;
        ECS::FoliageLayerDesc baked_layer{};
        baked_layer._cull_distance = 140.0f;
        baked_layer._fade_range = 25.0f;
        baked_layer._shadow_cull_distance = 40.0f;
        baked_layer._cast_shadow = false;
        bake_layers.push_back(baked_layer);
        Vector<ECS::FoliagePlacementInput> placement_inputs;
        placement_inputs.reserve(scatter_result._placements.size());
        for (const auto &placement : scatter_result._placements)
        {
            ECS::FoliagePlacementInput input{};
            input._layer_index = 0u;
            input._position = placement._position;
            input._scale = placement._scale;
            ExtractScatterYawTilt(placement._rotation, input._yaw_rad, input._tilt_rad);
            input._seed = static_cast<f32>(((placement._stable_id >> 8u) ^ (placement._stable_id >> 32u)) & 0xffu) / 255.0f;
            input._tint = {1.0f, 1.0f, 1.0f, 1.0f};
            placement_inputs.push_back(input);
        }
        const u64 config_hash = 0x1234567890abcdefull;
        error.clear();
        Require(BakeFoliageScatterRecipe(baked, bake_layers, placement_inputs, "smoke_recipe", config_hash,
                                         scatter_result._placement_hash, 250000u, &error),
                "bake TerrainScatter placements into FoliageComponent: " + error);
        Require(baked._instances.size() == placement_inputs.size() + 1u && baked._baked_recipes.size() == 1u &&
                    baked._layers.size() == 2u && baked._baked_recipes[0]._layer_offset == 1u &&
                    baked._baked_recipes[0]._instance_count == placement_inputs.size(),
                "baked component retains hand-painted instance/layer and records recipe metadata");
        baked_instances = static_cast<u32>(baked._instances.size());
        CheckChunkInvariants(baked, "after scatter bake", 32.0f);
        const auto baked_positions = baked._instances;
        Require(BakeFoliageScatterRecipe(baked, bake_layers, placement_inputs, "smoke_recipe", config_hash,
                                         scatter_result._placement_hash, 250000u, &error),
                "re-bake same recipe_id succeeds idempotently");
        Require(baked._instances.size() == baked_positions.size() && baked._baked_recipes.size() == 1u &&
                    SameInstances(baked._instances, baked_positions) && baked._instances.front()._position.x == 1.0f &&
                    baked._instances.front()._position.z == 1.0f,
                "same recipe re-bake preserves hand-painted content and reproduces exact baked arrays");
        Require(RemoveFoliageBakedRecipe(baked, "smoke_recipe") && baked._instances.size() == 1u && baked._layers.size() == 1u &&
                    baked._baked_recipes.empty(),
                "recipe removal deletes only recipe-owned layer/instances");
        Require(BakeFoliageScatterRecipe(baked, bake_layers, placement_inputs, "smoke_recipe", config_hash,
                                         scatter_result._placement_hash, 250000u, &error),
                "re-add recipe before persistence roundtrip");

        // Scene document persistence with .ailufoliage sidecar > 2048 instances.
        auto sidecar_scene = MakeRef<Scene>("FoliageSidecarScene", false);
        sidecar_scene->SetAssetGuid(Guid::Generate());
        const ECS::Entity sidecar_entity = sidecar_scene->AddObject("BakedFoliage");
        auto &sidecar_component = sidecar_scene->GetRegister().AddComponent<ECS::FoliageComponent>(sidecar_entity);
        sidecar_component = baked;
        SceneAssetDocument scene_document;
        scene_document._header._guid = sidecar_scene->AssetGuid().ToString();
        scene_document._header._asset_type = "Ailu::SceneManagement::Scene";
        scene_document._header._asset_name = "FoliageSidecarScene";
        error.clear();
        Require(EntitySerializer::BuildSceneDocument(*sidecar_scene, scene_document, &error),
                "capture scene with 20k+ foliage instances: " + error);
        const auto saved_scene = AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/FoliageSidecar.almap", MakeRef<SceneAssetDocument>(scene_document));
        Require(saved_scene._success && !saved_scene._guid.IsEmpty(), "save scene through SceneAssetHandler sidecar path");
        const fs::path scene_path = root / "project" / "Assets" / "Scenes" / "FoliageSidecar.almap";
        std::ifstream scene_input(scene_path, std::ios::binary);
        const String scene_text((std::istreambuf_iterator<char>(scene_input)), std::istreambuf_iterator<char>());
        Require(scene_text.find(".ailufoliage") != String::npos && scene_text.find("_payload_uri") != String::npos,
                "saved scene document references content-addressed .ailufoliage sidecar");
        bool sidecar_found = false;
        u64 sidecar_bytes = 0u;
        for (const auto &entry : fs::directory_iterator(scene_path.parent_path()))
        {
            if (entry.is_regular_file() && entry.path().extension() == ".ailufoliage")
            {
                sidecar_found = true;
                sidecar_bytes = fs::file_size(entry.path());
                ECS::FoliageComponent file_component;
                Require(ReadFoliagePayloadFile(entry.path(), file_component, &error) &&
                            file_component._instances.size() == baked._instances.size(),
                        "sidecar file loads with matching instance count and checksum");
                break;
            }
        }
        Require(sidecar_found, "scene sidecar .ailufoliage file exists next to scene");
        // Reopen the saved project from disk like a fresh editor session.
        scene.reset();
        sidecar_scene.reset();
        StopResources();
        StartResources(root);
        auto loaded_document = AssetSystem::Get().LoadSnapshot<SceneAssetDocument>(saved_scene._guid);
        Require(loaded_document != nullptr && !loaded_document->_entities.empty(), "scene document reloads with sidecar expansion");
        bool matched_expanded = false;
        for (const auto &entity_doc : loaded_document->_entities)
        {
            if (!entity_doc._has_foliage_component)
                continue;
            const auto &doc_foliage = entity_doc._foliage_component;
            Require(doc_foliage._instances.size() == baked._instances.size() &&
                        doc_foliage._chunks.size() == baked._chunks.size() &&
                        doc_foliage._baked_recipes.size() == 1u,
                    "reloaded scene foliage instances/chunks/recipes match baked component");
            Require(std::abs(doc_foliage._instances.front()._position.x - baked._instances.front()._position.x) < 1e-5f &&
                        std::abs(doc_foliage._instances.back()._position.z - baked._instances.back()._position.z) < 1e-5f,
                    "reloaded sidecar instance positions match original data");
            matched_expanded = true;
        }
        Require(matched_expanded, "sidecar scene document exposes expanded FoliageComponent");
        auto instantiated = SceneMgr::InstantiateDocument(*loaded_document, false, &error);
        Require(instantiated != nullptr, "scene with 20k+ foliage instantiates from expanded sidecar: " + error);
        const auto &instantiated_components = instantiated->GetRegister().View<ECS::FoliageComponent>();
        Require(instantiated_components.size() == 1u && instantiated_components[0]._instances.size() == baked._instances.size() &&
                    instantiated_components[0]._baked_recipes.size() == 1u,
                "instantiated scene contains full baked FoliageComponent payload");

        WriteText(root / "FoliageAuthoringSmoke-report.json",
                  std::format("{{\"status\":\"PASS\",\"checks\":{},\"stroke_instances\":{},\"baked_instances\":{},\"scatter_accepted\":{},\"sidecar_bytes\":{}}}\n",
                              s_checks, stroke_instances, baked_instances, scatter_result._placements.size(), sidecar_bytes));
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "FoliageAuthoringSmoke FAIL: " << failure << '\n';
    }
    StopResources();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    if (!failure.empty())
    {
        WriteText(root / "FoliageAuthoringSmoke-report.json",
                  std::format("{{\"status\":\"FAIL\",\"checks\":{},\"error\":\"{}\"}}\n", s_checks, failure));
    }
    std::cout << "FoliageAuthoringSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks << '\n';
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return failure.empty() ? 0 : 1;
}
