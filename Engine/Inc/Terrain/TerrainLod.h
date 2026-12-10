#pragma once

#include "Terrain/TerrainAsset.h"
#include "Framework/Math/Geometry.h"
#include <array>

namespace Ailu
{
    inline constexpr u32 kTerrainPatchCells = 16u;
    inline constexpr u32 kTerrainEdgeLeft = 1u;   // -X
    inline constexpr u32 kTerrainEdgeRight = 2u;  // +X
    inline constexpr u32 kTerrainEdgeTop = 4u;    // -Z
    inline constexpr u32 kTerrainEdgeBottom = 8u; // +Z

    struct TerrainPatch
    {
        Math::Vector2UInt _cell_origin = {0u, 0u};
        u32 _lod = 0u;
        u32 _edge_mask = 0u;
        u32 _terrain_index = 0u;
    };

    struct TerrainLodNode
    {
        Math::Vector2UInt _cell_origin = {0u, 0u};
        u32 _lod = 0u;
        f32 _min_height = 0.0f;
        f32 _max_height = 0.0f;
        f32 _geometric_error = 0.0f;
        u32 _error_cache_index = ~0u;
        // Order is (-X,-Z), (+X,-Z), (-X,+Z), (+X,+Z). Finest nodes have no children.
        std::array<u32, 4> _children = {~0u, ~0u, ~0u, ~0u};
    };

    struct TerrainLodData
    {
        Math::Vector2UInt _height_resolution = {0u, 0u};
        Math::Vector2f _size = {0.0f, 0.0f};
        Vector<TerrainLodNode> _nodes;
        Vector<u32> _roots;
        Vector<std::array<f32, kTerrainPatchCells * kTerrainPatchCells>> _cell_error_cache;
        u32 _max_lod = 0u;
        u32 _finest_patch_count = 0u;
    };

    struct TerrainLodView
    {
        Math::Vector3f _camera_position = {0.0f, 0.0f, 0.0f};
        Math::Vector3f _translation = {0.0f, 0.0f, 0.0f};
        bool _perspective = true;
        f32 _fov_y_radians = 1.04719755f;
        f32 _orthographic_height = 10.0f;
        f32 _viewport_height = 720.0f;
        f32 _near_distance = 0.1f;
        f32 _lod_error = 2.0f;
        bool _cull = false;
        // Existing engine convention: normal dot world_position + distance <= 0 is inside.
        ViewFrustum _frustum;
        i32 _fixed_lod = -1;
        u32 _terrain_index = 0u;
        u32 _capacity = 16384u;
    };

    struct TerrainPatchSelection
    {
        Vector<TerrainPatch> _patches;
        u32 _roots = 0u;
        u32 _selected_patches = 0u;
        u32 _culled_patches = 0u;
        u32 _triangles = 0u;
        std::array<u32, 8> _lod_histogram = {};
    };

    // Renderer owns/caches this immutable derived data by exact asset snapshot/revision. Build only at a source change.
    // Full source samples (including boundaries and interior peaks) contribute bounds and coarse-grid geometric error.
    AILU_API bool BuildTerrainLod(const TerrainData &data, TerrainLodData &lod, String *error = nullptr);
    // Updates cached bounds and geometric errors for changed source-height regions without rebuilding topology.
    AILU_API bool UpdateTerrainLodHeights(const TerrainData &data, const Vector<TerrainEditRect> &dirty_height_regions,
                                          TerrainLodData &lod, String *error = nullptr);
    // First selects a complete cover, balances adjacent LOD to <=1, freezes edge bits, then applies this view's culling.
    // Invalid input or insufficient capacity fails without replacing selection; patches are never silently dropped.
    AILU_API bool SelectTerrainPatches(const TerrainLodData &lod, const TerrainLodView &view, TerrainPatchSelection &selection, String *error = nullptr);
    // grid_vertex is in [0,16]^2. XZ is canonical source position. Only fine-edge odd heights interpolate the coarse edge.
    AILU_API bool GetTerrainPatchVertex(const TerrainData &data, const TerrainPatch &patch, Math::Vector2UInt grid_vertex,
                                      Math::Vector3f &local_position, String *error = nullptr);
}
