#pragma once

#include "Scene/Components/FoliageComponents.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include <functional>
#include <span>

namespace Ailu
{
    using ECS::FoliageBakedRecipeDesc;
    using ECS::FoliageChunkDesc;
    using ECS::FoliageComponent;
    using ECS::FoliageLayerDesc;
    using ECS::FoliagePlacementInput;
    using ECS::ComputeFoliageInstanceWorldBounds;
    using ECS::PackFoliageRotationSeed;
    using ECS::PackFoliageTint;

    namespace SceneManagement
    {
        class Scene;
    }

    struct FoliageSurfaceSample
    {
        bool _hit = false;
        Math::Vector3f _position_ws = Math::Vector3f::kZero;
        Math::Vector3f _normal_ws = Math::Vector3f::kUp;
        Guid _terrain_guid = Guid::EmptyGuid();
        u32 _dominant_terrain_layer = 0u;
        f32 _dominant_layer_weight = 0.0f;
        ECS::Entity _hit_entity = ECS::kInvalidEntity;
    };

    struct FoliageBrushFilter
    {
        f32 _min_distance = 0.0f;
        f32 _min_height = -10000.0f;
        f32 _max_height = 10000.0f;
        f32 _min_slope_deg = 0.0f;
        f32 _max_slope_deg = 90.0f;
        f32 _normal_align = 0.0f; // 0 = world up, 1 = full surface normal.
        Math::Vector2f _scale_range = {1.0f, 1.0f};
        Math::Vector2f _yaw_range_deg = {0.0f, 360.0f};
        f32 _tilt_max_deg = 0.0f;
        Math::Vector4f _tint_a = {1.0f, 1.0f, 1.0f, 1.0f};
        Math::Vector4f _tint_b = {1.0f, 1.0f, 1.0f, 1.0f};
        u32 _source_recipe_hash = 0u;
        // Optional terrain material layer criteria (only applied when the sample came from a Terrain instance).
        u32 _terrain_layer_index = 0u;
        f32 _min_terrain_layer_weight = 0.0f;
        bool _filter_terrain_layer = false;
    };

    struct FoliageBrushResult
    {
        u32 _inserted = 0u;
        u32 _removed = 0u;
        u32 _adjusted = 0u;
        u32 _candidates = 0u;
        u32 _rejected_filter = 0u;
        u32 _rejected_distance = 0u;
        u32 _touched_chunks = 0u;
        u32 _before_instances = 0u;
        u32 _after_instances = 0u;
    };

    struct FoliageChunkKey
    {
        u32 _layer_index = 0u;
        i32 _cell_x = 0;
        i32 _cell_z = 0;

        bool operator==(const FoliageChunkKey &other) const = default;
        bool operator<(const FoliageChunkKey &other) const
        {
            if (_layer_index != other._layer_index)
                return _layer_index < other._layer_index;
            if (_cell_x != other._cell_x)
                return _cell_x < other._cell_x;
            return _cell_z < other._cell_z;
        }
    };

    struct FoliageChunkSnapshot
    {
        FoliageChunkKey _key{};
        Vector<Render::FoliageInstanceData> _instances;
    };

    using FoliageSurfaceSampler = std::function<bool(Math::Vector2f xz, f32 hint_y, FoliageSurfaceSample &out)>;

    // --- Chunk grid & localized editing helpers -------------------------------------------------
    AILU_API i32 FoliageChunkCoord(f32 coordinate, f32 chunk_size);
    AILU_API FoliageChunkKey FoliageChunkKeyForPosition(const FoliageComponent &component, u32 layer_index, Math::Vector3f position);
    AILU_API bool FindFoliageChunkIndex(const FoliageComponent &component, const FoliageChunkKey &key, u32 &out_index);
    AILU_API bool CaptureFoliageChunkSnapshot(const FoliageComponent &component, const FoliageChunkKey &key, FoliageChunkSnapshot &out);
    // Replaces one chunk slice in place; unrelated chunk bytes are not regrouped. Bumps _revision once on change.
    AILU_API bool SetFoliageChunkInstances(FoliageComponent &component, const FoliageChunkKey &key,
                                           const Vector<Render::FoliageInstanceData> &instances);
    AILU_API bool ApplyFoliageChunkSnapshots(FoliageComponent &component, std::span<const FoliageChunkSnapshot> snapshots, u64 revision);
    // Compacts all chunk slices and recomputes chunk bounds/cell keys from the current chunk data.
    AILU_API bool RebuildFoliageChunks(FoliageComponent &component, String *error = nullptr);

    // --- Surface raycast / sampling (TerrainQuery + scene StaticMesh geometry) -----------------
    AILU_API bool RaycastFoliageSurface(SceneManagement::Scene &scene, const Ray &ray, f32 max_distance, FoliageSurfaceSample &out);
    AILU_API bool SampleFoliageSurface(SceneManagement::Scene &scene, Math::Vector2f xz, f32 center_y, f32 vertical_search,
                                       FoliageSurfaceSample &out);
    AILU_API FoliageSurfaceSampler MakeFoliageSceneSampler(SceneManagement::Scene &scene, f32 vertical_search);

    // --- Incremental brush operations (pure CPU over FoliageComponent + sampler) ---------------
    AILU_API bool InsertFoliageInBrushDisc(FoliageComponent &component, u32 layer_index, Math::Vector3f center_ws, f32 radius,
                                           f32 hardness, f32 density, const FoliageBrushFilter &filter,
                                           const FoliageSurfaceSampler &sampler, u32 seed,
                                           FoliageBrushResult *result = nullptr, String *error = nullptr);
    AILU_API bool EraseFoliageInBrushDisc(FoliageComponent &component, i32 layer_index /* -1 = all layers */, Math::Vector3f center_ws,
                                          f32 radius, f32 hardness, f32 strength, u32 seed,
                                          FoliageBrushResult *result = nullptr, String *error = nullptr);
    AILU_API bool AdjustFoliageDensityInDisc(FoliageComponent &component, u32 layer_index, Math::Vector3f center_ws, f32 radius,
                                             f32 hardness, f32 target_density, const FoliageBrushFilter &filter,
                                             const FoliageSurfaceSampler &sampler, u32 seed,
                                             FoliageBrushResult *result = nullptr, String *error = nullptr);

    // --- TerrainScatter -> FoliageComponent baking --------------------------------------------
    // Removes only layers/instances owned by recipe_id; hand-painted layers and other recipes stay intact.
    AILU_API bool RemoveFoliageBakedRecipe(FoliageComponent &component, const String &recipe_id);
    // Appends recipe-owned layers and placements (placement._layer_index indexes into `layers`).
    // Replaces any existing recipe with the same recipe_id. Returns false without mutating on error.
    AILU_API bool BakeFoliageScatterRecipe(FoliageComponent &component, const Vector<FoliageLayerDesc> &layers,
                                           const Vector<FoliagePlacementInput> &placements, const String &recipe_id,
                                           u64 config_hash, u64 placement_hash, u32 max_instances = 250000u,
                                           String *error = nullptr);
    AILU_API bool FindFoliageBakedRecipe(const FoliageComponent &component, const String &recipe_id, FoliageBakedRecipeDesc &out);
}
