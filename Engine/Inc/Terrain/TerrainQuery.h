#pragma once

#include "Terrain/TerrainAsset.h"
#include "Framework/Math/Geometry.h"
#include <array>

namespace Ailu
{
    struct TerrainSample
    {
        Math::Vector3f _position = {0.0f, 0.0f, 0.0f};
        Math::Vector3f _normal = {0.0f, 1.0f, 0.0f};
        f32 _slope_deg = 0.0f;
        std::array<f32, 4> _weights = {};
        Guid _dominant_layer = Guid::EmptyGuid();
    };

    struct TerrainHit
    {
        TerrainSample _sample;
        f32 _distance = 0.0f;
        u32 _visited_cells = 0u;
    };

    struct TerrainRegionStats
    {
        bool _has_samples = false;
        u64 _sample_count = 0u;
        u32 _sample_step = 1u;
        f32 _min_height = 0.0f;
        f32 _max_height = 0.0f;
        f32 _min_slope_deg = 0.0f;
        f32 _max_slope_deg = 0.0f;
        f64 _mean_slope_deg = 0.0;
        f64 _projected_area = 0.0;
    };

    struct TerrainFootprintResult
    {
        u64 _cell_count = 0u;
        u64 _triangle_count = 0u;
        f32 _min_height = 0.0f;
        f32 _max_height = 0.0f;
        f32 _max_slope_deg = 0.0f;
        Vector<u8> _mask_max; // In TerrainData::_masks order, all intersected source cells.
    };

    struct TerrainPathProfileResult
    {
        Vector<Math::Vector3f> _samples; // Ordered canonical surface samples, all endpoints included.
        f32 _sample_step_m = 1.0f;
        f32 _max_grade = 0.0f; // Maximum |dy| / horizontal distance between adjacent samples.
        f32 _max_grade_deg = 0.0f;
    };
    struct TerrainRegion;
    AILU_API const TerrainMask *FindTerrainMask(const TerrainData &data, const Guid &guid);
    AILU_API bool SampleTerrainMask(const TerrainData &data, const Guid &guid, Math::Vector2f position, u8 &value, String *error = nullptr);
    // Conservative closed AABB footprint: both full-resolution triangles of every touched cell, including boundary neighbors.
    // Entire footprint must be inside terrain; no implicit clipping. At most 4 Mi cells.
    AILU_API bool AnalyzeTerrainFootprint(const TerrainData &data, Math::Vector2f minimum, Math::Vector2f maximum,
                                          TerrainFootprintResult &result, String *error = nullptr);
    AILU_API bool AnalyzeTerrainPath(const TerrainData &data, const TerrainRegion &path, f32 sample_step_m,
                                     TerrainPathProfileResult &result, String *error = nullptr);

    // Queries consume previously validated canonical data (normally TerrainAsset::GetData). They check layout and touched cells,
    // not every sample on each call; arbitrary mutable input must first pass ValidateTerrainData.
    AILU_API bool SampleHeight(const TerrainData &data, Math::Vector2f position, f32 &height, String *error = nullptr);
    AILU_API bool SampleSurface(const TerrainData &data, Math::Vector2f position, TerrainSample &sample, String *error = nullptr);
    // Input direction is normalized internally; distance/max_distance are meters. Failure preserves hit.
    AILU_API bool RaycastTerrain(const TerrainData &data, const Ray &local_ray, f32 max_distance, TerrainHit &hit, String *error = nullptr);
    // Samples clipped lattice points at the explicit sample_step; no overlap has _has_samples=false.
    AILU_API TerrainRegionStats AnalyzeRegion(const TerrainData &data, Math::Vector2f minimum, Math::Vector2f maximum, u32 sample_step = 1u);
}
