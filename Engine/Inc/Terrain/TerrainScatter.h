#pragma once

#include "Terrain/TerrainAuthoring.h"
#include "Framework/Math/Quaternion.h"
#include <map>

namespace Ailu
{
    inline constexpr u32 kTerrainScatterVersion = 1u;

    struct ScatterSource
    {
        Guid _prefab_guid = Guid::EmptyGuid();
        f32 _weight = 1.0f;
        Math::Vector3f _bounds_min = {-0.5f, 0.0f, -0.5f};
        Math::Vector3f _bounds_max = {0.5f, 1.0f, 0.5f};
        Math::Vector3f _placement_offset = {0.0f, 0.0f, 0.0f}; // World meters after bottom anchoring, explicitly persisted.
    };

    struct ScatterParams
    {
        u32 _algorithm_version = kTerrainScatterVersion;
        String _recipe_id;
        u32 _seed = 0u;
        TerrainRegion _region;
        Vector<ScatterSource> _sources;
        f32 _density = 0.01f; // Candidates per AABB square meter, before rejection.
        f32 _min_distance = 2.0f;
        u32 _max_instances = 256u;
        u32 _candidate_budget = 65536u;
        f32 _min_height = -10000.0f;
        f32 _max_height = 10000.0f;
        f32 _max_slope_deg = 45.0f;
        f32 _max_height_span = 10000.0f;
        Guid _layer_guid = Guid::EmptyGuid();
        f32 _min_layer_weight = 0.0f;
        Guid _include_mask_guid = Guid::EmptyGuid();
        u8 _min_mask_value = 1u;
        Vector<Guid> _exclude_mask_guids;
        f32 _scale_min = 1.0f;
        f32 _scale_max = 1.0f;
        f32 _yaw_min_deg = 0.0f;
        f32 _yaw_max_deg = 360.0f;
        bool _align_to_normal = false;
        f32 _normal_align_strength = 1.0f;
        // FoliageComponent baking may request large batches (up to 250k accepted placements / 1M candidates).
        // Prefab-entity scatter keeps the conservative 256/65536 defaults unless explicitly opted in.
        bool _allow_large_batch = false;
    };

    struct ScatterPlacement
    {
        Math::Vector3f _position;
        Math::Quaternion _rotation;
        Math::Vector3f _scale;
        Guid _prefab_guid = Guid::EmptyGuid();
        u64 _stable_id = 0u; // Recipe-local identity; independent of ECS runtime handles.
        u32 _source_index = 0u;
        Math::Vector2f _footprint_min;
        Math::Vector2f _footprint_max;
    };

    struct ScatterResult
    {
        u64 _candidate_count = 0u;
        u64 _visited_candidates = 0u;
        u64 _footprint_cells = 0u;
        bool _cap_reached = false;
        f64 _occupied_area_m2 = 0.0;
        u64 _placement_hash = 0u;
        std::map<String, u64> _rejected;
        Vector<ScatterPlacement> _placements;
    };

    // Pure deterministic CPU planning. Input is a sealed source snapshot and translation-only instance origin (including elevation offset).
    // Every accepted conservative rotated bounds footprint is wholly on terrain; all touching source cells/triangles and nonzero forbidden masks are tested.
    // Failure preserves output. Does not own assets, mutate a Scene, execute Undo or call RHI/physics/IO.
    AILU_API bool GenerateTerrainScatter(const TerrainData &data, Math::Vector3f translation, const ScatterParams &params,
                                         ScatterResult &output, String *error = nullptr);
    AILU_API u64 ScatterPlacementsHash(const Vector<ScatterPlacement> &placements);
}
