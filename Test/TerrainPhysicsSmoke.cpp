#include "Assets/AssetEditor.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Objects/Type.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainQuery.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::SceneManagement;
    using namespace Ailu::ECS;
    u32 s_checks = 0u;
    f32 s_max_height_error = 0.0f;
    f32 s_max_seam_error = 0.0f;
    constexpr f32 kStep = 1.0f / 60.0f;

    void Check(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
        ++s_checks;
        std::cout << "PASS " << message << '\n';
    }

    void Require(const Physics3DResult &result, const char *message)
    {
        Check(bool(result), String(message) + ": " + result._message);
    }

    TerrainData Flat(Math::Vector2UInt resolution, Vector2f size, f32 height = 0.0f)
    {
        TerrainData data;
        String error;
        Check(CreateFlatTerrain(resolution, size, height, data, &error), "create canonical terrain fixture: " + error);
        return data;
    }

    Physics3DQueryHit Hit(Physics3DWorld &world, Vector3f origin, f32 distance = 200.0f)
    {
        Physics3DQueryHit hit;
        Require(world.Raycast(origin, {0, -1, 0}, distance, {}, hit), "actual SDK terrain raycast");
        Check(hit._hit && !hit._initial_overlap, "terrain ray intersects a real surface");
        return hit;
    }

    void Compare(Physics3DWorld &world, const TerrainData &data, Vector3f translation, Vector2f point, u64 owner, f32 tolerance)
    {
        TerrainSample expected;
        Check(SampleSurface(data, point, expected), "independent canonical triangle query");
        const auto hit = Hit(world, translation + Vector3f(point.x, expected._position.y + 100.0f, point.y));
        const f32 error = std::abs(hit._point.y - (translation.y + expected._position.y));
        s_max_height_error = std::max(s_max_height_error, error);
        Check(hit._entity == owner && error <= tolerance && DotProduct(hit._normal, expected._normal) > 0.999f,
              "SDK compound ray height/normal/full owner match canonical query");
    }

    void NativeTiles(Physics3DRuntime &runtime)
    {
        Physics3DWorld world;
        Require(world.Initialize(runtime), "native oracle world");
        auto data = Flat({129u, 257u}, {128, 256}, -3.0f);
        for (u32 z = 0u; z < data._height_resolution.y; ++z)
        {
            for (u32 x = 0u; x < data._height_resolution.x; ++x)
                data._heights[static_cast<size_t>(z) * data._height_resolution.x + x] += 0.1f * x - 0.2f * z;
        }
        Physics3DBodyHandle terrain;
        Physics3DTerrainBuildStats stats;
        constexpr u64 kOwner = 0x100000007ull;
        const Vector3f translation(20, 8, -15);
        Require(world.SynchronizeTerrain(data, translation, kOwner, terrain, stats), "actual 129-sample tile/compound creation");
        Check(stats._tile_count == 2u && stats._rebuilt_tiles == 2u && world.GetBodyCount() == 1u,
              "non-square terrain uses two heightfield children and one owner body");
        for (const f32 z : {0.0f, 0.37f, 127.999f, 128.0f, 128.001f, 255.63f, 256.0f})
        {
            for (const f32 x : {0.0f, 0.27f, 63.61f, 127.63f, 128.0f})
                Compare(world, data, translation, {x, z}, kOwner, 0.001f);
        }
        Physics3DQueryHit outside;
        Require(world.Raycast(translation + Vector3f(128.01f, 100, 128), {0, -1, 0}, 200, {}, outside), "outer padding raycast");
        Check(!outside._hit, "SDK padded samples add no collision outside canonical terrain");
        auto saddle = Flat({129u, 129u}, {128, 128});
        saddle._heights[130u] = 4.0f;
        Require(world.SynchronizeTerrain(saddle, {0, 0, 0}, kOwner, terrain, stats), "replace terrain with saddle");
        Compare(world, saddle, {0, 0, 0}, {0.5f, 0.5f}, kOwner, 0.001f);
        Compare(world, saddle, {0, 0, 0}, {0.25f, 0.75f}, kOwner, 0.001f);
        Compare(world, saddle, {0, 0, 0}, {0.75f, 0.25f}, kOwner, 0.001f);
        Check(std::abs(Hit(world, {0.5f, 10, 0.5f})._point.y - 2.0f) <= 0.001f, "SDK saddle uses h00-h11 rather than bilinear interpolation");
    }

    void MountainAndReuse(Physics3DRuntime &runtime)
    {
        Physics3DWorld world;
        Require(world.Initialize(runtime), "mountain oracle world");
        auto data = Flat({1025u, 1025u}, {1024, 1024});
        for (u32 z = 0u; z < 1025u; ++z)
        {
            for (u32 x = 0u; x < 1025u; ++x)
                data._heights[static_cast<size_t>(z) * 1025u + x] = -3.0f + 15.0f * std::sin(x * .01f) * std::cos(z * .007f) + .01f * x - .005f * z;
        }
        Physics3DBodyHandle terrain;
        Physics3DTerrainBuildStats stats;
        Require(world.SynchronizeTerrain(data, {0, 0, 0}, 71u, terrain, stats), "1024m 64-tile compound");
        Check(stats._tile_count == 64u && stats._max_height_error <= .0095f, "all source samples meet explicit quantization budget");
        for (u32 index = 0u; index < 80u; ++index)
        {
            const Vector2f point(.37f + (index * 137u) % 1023u, .23f + (index * 293u) % 1023u);
            Compare(world, data, {0, 0, 0}, point, 71u, .02f);
        }
        for (u32 seam = 128u; seam < 1024u; seam += 128u)
        {
            const auto left = Hit(world, {static_cast<f32>(seam) - .001f, 100, 63.5f});
            const auto right = Hit(world, {static_cast<f32>(seam) + .001f, 100, 63.5f});
            f32 left_expected = 0.0f, right_expected = 0.0f;
            Check(SampleHeight(data, {static_cast<f32>(seam) - .001f, 63.5f}, left_expected) &&
                  SampleHeight(data, {static_cast<f32>(seam) + .001f, 63.5f}, right_expected), "seam canonical oracle");
            const f32 error = std::abs((right._point.y - left._point.y) - (right_expected - left_expected));
            s_max_seam_error = std::max(s_max_seam_error, error);
            Check(error <= .02f, "adjacent independently quantized tile seam is within 2 cm");
        }
        const auto original_handle = terrain;
        data._heights[100u * 1025u + 100u] += .5f;
        Require(world.SynchronizeTerrain(data, {0, 0, 0}, 71u, terrain, stats), "private interior sample update");
        Check(stats._rebuilt_tiles == 1u && stats._reused_tiles == 63u && terrain._generation == original_handle._generation,
              "interior change reuses 63 actual tile shapes and preserves body handle");
        data._heights[128u * 1025u + 128u] += .5f;
        Require(world.SynchronizeTerrain(data, {0, 0, 0}, 71u, terrain, stats), "shared tile corner update");
        Check(stats._rebuilt_tiles == 4u && stats._reused_tiles == 60u, "shared source corner rebuilds all four affected tile shapes");
        const auto old_hit = Hit(world, {100, 100, 100});
        const auto old_stats = stats;
        data._heights[0u] = std::numeric_limits<f32>::quiet_NaN();
        Check(!world.SynchronizeTerrain(data, {0, 200, 0}, 71u, terrain, stats), "invalid replacement is rejected before SDK installation");
        Check(std::abs(Hit(world, {100, 100, 100})._point.y - old_hit._point.y) <= 1e-5f && stats._rebuilt_tiles == old_stats._rebuilt_tiles,
              "failed update preserves old shape, pose, statistics and queryability");
    }

    void SeamDynamics(Physics3DRuntime &runtime)
    {
        Physics3DWorld world;
        Require(world.Initialize(runtime), "seam dynamics world");
        auto data = Flat({257u, 257u}, {256, 256});
        Physics3DBodyHandle terrain, sphere, capsule;
        Physics3DTerrainBuildStats stats;
        Require(world.SynchronizeTerrain(data, {0, 0, 0}, 81u, terrain, stats), "flat four-tile support");
        Physics3DBodyDesc body;
        body._motion = EPhysics3DMotion::kDynamic;
        body._shape = EPhysics3DShape::kSphere;
        body._radius = .25f;
        body._friction = 0.0f;
        body._linear_damping = body._angular_damping = 0.0f;
        body._pose._position = {120, 1, 64};
        body._user_data = 82u;
        Require(world.CreateBody(body, sphere), "falling sphere");
        Require(world.SetVelocity(sphere, {5, 0, 0}, {0, 0, 0}), "sphere seam travel");
        body._shape = EPhysics3DShape::kCapsule;
        body._cylinder_half_height = .5f;
        body._pose._position = {64, 1.5f, 120};
        body._user_data = 83u;
        Require(world.CreateBody(body, capsule), "falling capsule");
        Require(world.SetVelocity(capsule, {0, 0, 5}, {0, 0, 0}), "capsule seam travel");
        u32 sphere_begins = 0u, capsule_begins = 0u;
        std::ofstream trajectory("seam-dynamics.csv");
        trajectory << "step,sphere_x,sphere_bottom,capsule_z,capsule_bottom\n";
        f32 min_sphere_bottom = 100.0f, min_capsule_bottom = 100.0f;
        for (u32 step = 0u; step < 240u; ++step)
        {
            Require(world.Step(kStep), "seam dynamics fixed step");
            Physics3DPose sphere_step, capsule_step;
            Require(world.ReadPose(sphere, sphere_step), "sphere seam pose");
            Require(world.ReadPose(capsule, capsule_step), "capsule seam pose");
            const f32 sphere_bottom = sphere_step._position.y - .25f;
            const f32 capsule_support = .25f + .5f * std::abs((capsule_step._rotation * Vector3f::kUp).y);
            const f32 capsule_bottom = capsule_step._position.y - capsule_support;
            min_sphere_bottom = std::min(min_sphere_bottom, sphere_bottom);
            min_capsule_bottom = std::min(min_capsule_bottom, capsule_bottom);
            trajectory << step << ',' << sphere_step._position.x << ',' << sphere_bottom << ',' << capsule_step._position.z << ','
                       << capsule_bottom << '\n';
            std::vector<Physics3DContactEvent> events;
            Require(world.DrainEvents(events), "merged owner contact events");
            for (const auto &event : events)
            {
                if (event._type == EPhysics3DContactType::kBegin)
                {
                    if (event._entity_a == 81u && event._entity_b == 82u)
                        ++sphere_begins;
                    if (event._entity_a == 81u && event._entity_b == 83u)
                        ++capsule_begins;
                }
            }
        }
        Physics3DPose sphere_pose, capsule_pose;
        Require(world.ReadPose(sphere, sphere_pose), "sphere final pose");
        Require(world.ReadPose(capsule, capsule_pose), "capsule final pose");
        Check(sphere_pose._position.x > 139.0f && std::abs(sphere_pose._position.y - .25f) < .03f,
              "sphere crossed tile seam without snagging or penetration");
        // This free dynamic capsule can tip while sliding: support uses its actual orientation, not a locked-upright assumption.
        const f32 capsule_support = .25f + .5f * std::abs((capsule_pose._rotation * Vector3f::kUp).y);
        std::cout << "METRIC sphere_xyz=" << sphere_pose._position.x << ',' << sphere_pose._position.y << ',' << sphere_pose._position.z
                  << " capsule_xyz=" << capsule_pose._position.x << ',' << capsule_pose._position.y << ',' << capsule_pose._position.z
                  << " capsule_support=" << capsule_support << " min_bottom=" << min_sphere_bottom << ',' << min_capsule_bottom << '\n';
        Check(capsule_pose._position.z > 139.0f && std::abs(capsule_pose._position.y - capsule_support) < .03f,
              "capsule crossed tile seam without snagging or penetration");
        Check(min_sphere_bottom >= -.03f && min_capsule_bottom >= -.03f, "sphere and freely rotating capsule remain above support throughout seam crossing");
        Check(sphere_begins <= 2u && capsule_begins <= 2u && sphere_begins > 0u && capsule_begins > 0u,
              "compound subshape contacts remain owner-pair gameplay events");
        std::cout << "METRIC sphere_y=" << sphere_pose._position.y << " capsule_y=" << capsule_pose._position.y
                  << " sphere_begins=" << sphere_begins << " capsule_begins=" << capsule_begins << '\n';
    }

    Ref<TerrainAsset> Snapshot(TerrainData data, std::shared_ptr<const TerrainPublishedChangeSet> change_set = {})
    {
        auto object = MakeRef<TerrainAsset>("Physics snapshot");
        String error;
        Check(object->SetData(std::move(data), &error, {}, std::move(change_set)), "sealed physics fixture: " + error);
        return object;
    }

    void CharacterTerrainOwnership(Physics3DRuntime &runtime)
    {
        const auto created = AssetSystem::Get().Authoring().Create("project://Terrain/CharacterOwnership.alasset", Snapshot(Flat({129u, 129u}, {128, 128})));
        Check(created._success, "register Terrain/Character ownership fixture");
        Scene scene("Terrain and Character ownership", false);
        auto &registry = scene.GetRegister();
        auto *physics = scene.EnablePhysics3D(runtime);
        const auto entity = scene.AddObject("Conflicting owners");
        registry.AddComponent<TerrainComponent>(entity)._terrain.SetGuid(created._guid);
        registry.AddComponent<CCharacterController3D>(entity);
        Physics3DCharacterDesc description;
        Physics3DConfigurationDiagnostic diagnostic;
        Check(!Physics3DAuthoring::DescribeCharacter(registry, entity, scene.SceneRoot(), description, diagnostic) &&
                  diagnostic._code == "pose_owner_conflict", "Character authoring rejects enabled Terrain collision as a second pose owner");
        physics->Synchronize(registry);
        TerrainPhysicsStatus status;
        Check(physics->ReadTerrainStatus(entity, status) && status._state == ETerrainDerivedState::kFailed &&
                  status._error.find("conflicts") != String::npos && !physics->HasBody(entity) && !physics->HasCharacter(entity) &&
                  physics->GetBodyCount() == 0u && physics->GetCharacterCount() == 0u,
              "conflicting fresh Terrain and Character create neither native owner");
        registry.SetComponentEnabled<CCharacterController3D>(entity, false);
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(entity, status) && status._state == ETerrainDerivedState::kReady && physics->HasBody(entity) &&
                  !physics->HasCharacter(entity), "disabling Character recovers the sole Terrain collision owner");
        registry.GetComponent<TerrainComponent>(entity)->_enable_collision = false;
        registry.SetComponentEnabled<CCharacterController3D>(entity, true);
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(entity, status) && status._state == ETerrainDerivedState::kNotRequired && !physics->HasBody(entity) &&
                  physics->HasCharacter(entity) && physics->GetCharacterCount() == 1u,
              "disabling Terrain collision removes its body and recovers the sole Character owner");
        registry.GetComponent<TerrainComponent>(entity)->_enable_collision = true;
        registry.SetComponentEnabled<TerrainComponent>(entity, false);
        physics->Synchronize(registry);
        Check(physics->HasCharacter(entity) && !physics->HasBody(entity), "disabled Terrain component permits Character ownership");
        registry.SetComponentEnabled<TerrainComponent>(entity, true);
        registry.SetComponentEnabled<CCharacterController3D>(entity, false);
        physics->Synchronize(registry);
        Check(physics->HasBody(entity) && !physics->HasCharacter(entity) && physics->GetCharacterCount() == 0u,
              "switching back to Terrain retires the previous native Character");
        physics->Clear(registry);
        Check(physics->GetBodyCount() == 0u && physics->GetCharacterCount() == 0u && runtime.GetWorldCount() == 0u,
              "Terrain/Character owner transitions leave no native bodies, characters or World");
    }

    void SceneLifecycle(Physics3DRuntime &runtime)
    {
        auto &resources = AssetSystem::Get();
        const String uri = "project://Terrain/Lifecycle.alasset";
        auto data = Flat({257u, 257u}, {256, 256});
        TerrainLayer second_layer;
        second_layer._guid = Guid::Generate();
        second_layer._name = "Second";
        data._layers.push_back(second_layer);
        for (size_t index = 0u; index < data._weights.size(); index += 4u)
        {
            data._weights[index] = 128u;
            data._weights[index + 1u] = 127u;
        }
        const auto created = resources.Authoring().Create(uri, Snapshot(data));
        Check(created._success, "registered terrain scene fixture");
        Scene scene("Terrain physics lifecycle", false);
        auto &registry = scene.GetRegister();
        auto *physics = scene.EnablePhysics3D(runtime);
        const auto first = scene.AddObject("Terrain A");
        const auto second = scene.AddObject("Terrain B");
        registry.AddComponent<TerrainComponent>(first)._terrain.SetGuid(created._guid);
        registry.AddComponent<TerrainComponent>(second)._terrain.SetGuid(created._guid);
        registry.GetComponent<TransformComponent>(second)->SetLocalPosition({300, 5, 0});
        physics->Synchronize(registry);
        TerrainPhysicsStatus before, other;
        Check(physics->ReadTerrainStatus(first, before) && before._state == ETerrainDerivedState::kReady && before._applied_revision > 0u &&
                  physics->ReadTerrainStatus(second, other) && other._scene_id == before._scene_id && physics->GetBodyCount() == 2u,
              "shared asset creates independently translated full-Entity static bodies with ready revision/epoch");
        const auto asset_handle = resources.GetHandle<TerrainAsset>(created._guid);
        const u64 source_revision = asset_handle.GetRevision();
        const u64 source_hash = TerrainContentHash(asset_handle.Resolve()->GetData());
        data._heights[100u * 257u + 100u] = 1.0f;
        auto height_change = std::make_shared<TerrainPublishedChangeSet>();
        height_change->_from_snapshot_revision = source_revision;
        height_change->_to_snapshot_revision = source_revision + 1u;
        height_change->_source_content_hash = source_hash;
        height_change->_target_content_hash = TerrainContentHash(data);
        height_change->_dirty_height_blocks.push_back({{64u, 64u}, {128u, 128u}});
        Check(resources.Authoring().Create(uri, Snapshot(data, height_change), true)._success, "publish fresh canonical height snapshot");
        physics->Synchronize(registry);
        TerrainPhysicsStatus updated;
        Check(physics->ReadTerrainStatus(first, updated) && updated._applied_revision > before._applied_revision &&
                  updated._applied_epoch == updated._instance_epoch && updated._tiles._rebuilt_tiles == 1u && updated._tiles._reused_tiles == 3u &&
                  updated._tiles._source_bytes_copied == 129u * 129u * sizeof(float) && updated._tiles._compound_rebuilds == 1u,
              "publication refreshes collision with exact dirty-tile reuse and current applied revision");
        Check(physics->ReadTerrainStatus(second, other) && other._applied_revision == updated._applied_revision,
              "every shared asset instance refreshes collision independently");
        const u64 height_applied_revision = updated._applied_revision;
        const u64 weight_source_hash = TerrainContentHash(data);
        const size_t weight_offset = (100u * 256u + 100u) * 4u;
        data._weights[weight_offset] = 129u;
        data._weights[weight_offset + 1u] = 126u;
        auto weight_change = std::make_shared<TerrainPublishedChangeSet>();
        weight_change->_from_snapshot_revision = asset_handle.GetRevision();
        weight_change->_to_snapshot_revision = weight_change->_from_snapshot_revision + 1u;
        weight_change->_source_content_hash = weight_source_hash;
        weight_change->_target_content_hash = TerrainContentHash(data);
        weight_change->_dirty_weight_blocks.push_back({{64u, 64u}, {128u, 128u}});
        Check(resources.Authoring().Create(uri, Snapshot(data, weight_change), true)._success, "publish weight-only terrain snapshot");
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(first, updated) && updated._applied_revision > height_applied_revision &&
                  updated._applied_epoch == updated._instance_epoch && updated._state == ETerrainDerivedState::kReady &&
                  updated._tiles._rebuilt_tiles == 0u && updated._tiles._reused_tiles == updated._tiles._tile_count &&
                  updated._tiles._source_bytes_copied == 0u && updated._tiles._compound_rebuilds == 0u,
              "weight-only publication advances logical collision revision without copying tiles or rebuilding compound");
        data._heights[101u * 257u + 101u] = 0.25f;
        Check(resources.Authoring().Create(uri, Snapshot(data), true)._success, "publish revision without a change set");
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(first, updated) && updated._state == ETerrainDerivedState::kReady &&
                  updated._tiles._rebuilt_tiles == 1u && updated._tiles._reused_tiles == 3u &&
                  updated._tiles._source_bytes_copied == 4u * 129u * 129u * sizeof(float) && updated._tiles._compound_rebuilds == 1u,
              "missing change chain takes full source validation and copy fallback");
        const u64 undo_source_hash = TerrainContentHash(data);
        const u64 undo_source_revision = asset_handle.GetRevision();
        data._heights[100u * 257u + 100u] = 0.0f;
        auto undo_change = std::make_shared<TerrainPublishedChangeSet>();
        undo_change->_from_snapshot_revision = undo_source_revision;
        undo_change->_to_snapshot_revision = undo_source_revision + 1u;
        undo_change->_source_content_hash = undo_source_hash;
        undo_change->_target_content_hash = TerrainContentHash(data);
        undo_change->_dirty_height_blocks.push_back({{64u, 64u}, {128u, 128u}});
        Check(resources.Authoring().Create(uri, Snapshot(data, undo_change), true)._success, "publish reverse height revision");
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(first, updated) && updated._tiles._rebuilt_tiles == 1u &&
                  updated._tiles._reused_tiles == 3u && updated._applied_revision == undo_change->_to_snapshot_revision,
              "reverse height revision rebuilds only its changed tile");
        const u64 redo_source_hash = TerrainContentHash(data);
        const u64 redo_source_revision = asset_handle.GetRevision();
        data._heights[100u * 257u + 100u] = 1.0f;
        auto redo_change = std::make_shared<TerrainPublishedChangeSet>();
        redo_change->_from_snapshot_revision = redo_source_revision;
        redo_change->_to_snapshot_revision = redo_source_revision + 1u;
        redo_change->_source_content_hash = redo_source_hash;
        redo_change->_target_content_hash = TerrainContentHash(data);
        redo_change->_dirty_height_blocks.push_back({{64u, 64u}, {128u, 128u}});
        Check(resources.Authoring().Create(uri, Snapshot(data, redo_change), true)._success, "publish forward height revision");
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(first, updated) && updated._tiles._rebuilt_tiles == 1u &&
                  updated._tiles._reused_tiles == 3u && updated._applied_revision == redo_change->_to_snapshot_revision,
              "forward height revision rebuilds only its changed tile");
        registry.GetComponent<TransformComponent>(first)->SetLocalScale({2, 1, 1});
        physics->Synchronize(registry);
        TerrainPhysicsStatus failed;
        Check(physics->ReadTerrainStatus(first, failed) && failed._state == ETerrainDerivedState::kStale && !failed._error.empty() &&
                  failed._applied_epoch == updated._applied_epoch && failed._applied_revision == updated._applied_revision && physics->HasBody(first),
              "invalid instance transform preserves last valid collision and reports stale applied epoch");
        registry.GetComponent<TransformComponent>(first)->SetLocalScale({1, 1, 1});
        registry.AddComponent<CCollider>(first);
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(first, failed) && failed._state == ETerrainDerivedState::kStale &&
                  failed._error.find("conflicts") != String::npos, "ordinary Collider and Terrain conflict is explicit");
        registry.RemoveComponent<CCollider>(first);
        physics->Synchronize(registry);
        Check(physics->ReadTerrainStatus(first, updated) && updated._state == ETerrainDerivedState::kReady, "corrected instance recovers safely");
        scene.SetEntityEnabled(first, false);
        physics->Synchronize(registry);
        Check(!physics->HasBody(first) && physics->ReadTerrainStatus(first, updated) && updated._state == ETerrainDerivedState::kNotRequired,
              "disabled terrain removes collision without discarding persistent configuration");
        scene.SetEntityEnabled(first, true);
        physics->Synchronize(registry);
        Check(physics->HasBody(first), "re-enabled terrain creates collision again");
        auto clone = MakeRef<Scene>(scene);
        Check(clone != nullptr, "Scene deep clone retains Terrain configuration");
        auto *clone_physics = clone->EnablePhysics3D(runtime);
        clone_physics->Synchronize(clone->GetRegister());
        Check(clone_physics->GetBodyCount() == 2u && runtime.GetWorldCount() == 2u, "cloned scene owns an independent collision world");
        clone.reset();
        registry.RemoveComponent<TerrainComponent>(first);
        physics->Synchronize(registry);
        Check(!physics->HasBody(first) && !physics->ReadTerrainStatus(first, updated), "removed component retires body and instance status");
        physics->Clear(registry);
        Check(physics->GetBodyCount() == 0u && runtime.GetWorldCount() == 0u, "clear releases terrain shapes before SDK shutdown");
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    if (argc != 2)
        return 2;
    const Path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root / "engine");
    fs::create_directories(root / "project/Assets");
    fs::create_directories(root / "project/Library");
    fs::current_path(root);
    std::cout << std::unitbuf << std::setprecision(9);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(2u, "TerrainPhysicsBackground");
    JobSystem::Init(2u);
    String failure;
    try
    {
        std::ofstream(root / "engine/assetdb.alasset") << "{\"assets\":[]}";
        std::ofstream(root / "project/Library/AssetDatabase.json") << "{\"assets\":[]}";
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "engine";
        config._project_root = root / "project";
        config._project_asset_root = root / "project/Assets";
        config._project_library_root = root / "project/Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        config._validate_builtin_roots = false;
        Check(AssetSystem::Get().Initialize(config) == 0, "CPU-only resource owner initializes");
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "actual pinned Jolt runtime initializes");
        NativeTiles(runtime);
        MountainAndReuse(runtime);
        SeamDynamics(runtime);
        CharacterTerrainOwnership(runtime);
        SceneLifecycle(runtime);
        Check(runtime.GetWorldCount() == 0u, "all terrain worlds drained");
        Require(runtime.Shutdown(), "Jolt shutdown after terrain owners");
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0u && Physics3DRuntime::GetSdkErrorCount() == 0u,
              "terrain SDK shapes leak no allocations or errors");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << "FAIL " << failure << '\n';
    }
    if (AssetSystem::TryGet())
    {
        AssetSystem::Get().BeginShutdown();
        AssetSystem::Get().Drain();
        AssetSystem::Get().ReleaseRuntimeResources();
        AssetSystem::Shutdown();
    }
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    std::ofstream report(root / "result.json");
    report << "{\"passed\":" << (failure.empty() ? "true" : "false") << ",\"checks\":" << s_checks
           << ",\"max_height_error_m\":" << s_max_height_error << ",\"max_seam_error_m\":" << s_max_seam_error << "}\n";
    report.close();
    std::cout << "TerrainPhysicsSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks
              << " max_height_error_m=" << s_max_height_error << " max_seam_error_m=" << s_max_seam_error << '\n';
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return failure.empty() ? 0 : 1;
}
