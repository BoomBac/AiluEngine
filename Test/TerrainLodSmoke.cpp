#include "Terrain/TerrainLod.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>

using namespace Ailu;

namespace
{
    u32 s_checks = 0u, s_failures = 0u;

    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL " << name << '\n';
        }
    }

    bool Near(f32 a, f32 b) { return std::abs(a - b) <= 1e-4f; }

    bool CheckCover(const TerrainData &data, const TerrainPatchSelection &selection)
    {
        const u32 width = data._height_resolution.x - 1u, height = data._height_resolution.y - 1u;
        Vector<u8> counts(static_cast<size_t>(width) * height, 0u);
        for (const auto &patch : selection._patches)
        {
            const u32 cells = 16u << patch._lod;
            if (patch._cell_origin.x + cells > width || patch._cell_origin.y + cells > height)
            {
                return false;
            }
            for (u32 z = patch._cell_origin.y; z < patch._cell_origin.y + cells; ++z)
            {
                for (u32 x = patch._cell_origin.x; x < patch._cell_origin.x + cells; ++x)
                {
                    if (++counts[z * width + x] != 1u)
                    {
                        return false;
                    }
                }
            }
        }
        return std::all_of(counts.begin(), counts.end(), [](u8 count) { return count == 1u; });
    }

    bool CheckNeighbors(const TerrainPatchSelection &selection)
    {
        for (const auto &patch : selection._patches)
        {
            u32 expected = 0u;
            for (const auto &other : selection._patches)
            {
                const u32 cells = 16u << patch._lod, other_cells = 16u << other._lod;
                const bool overlap_z = std::max(patch._cell_origin.y, other._cell_origin.y) <
                                       std::min(patch._cell_origin.y + cells, other._cell_origin.y + other_cells);
                const bool overlap_x = std::max(patch._cell_origin.x, other._cell_origin.x) <
                                       std::min(patch._cell_origin.x + cells, other._cell_origin.x + other_cells);
                u32 edge = 0u;
                if (overlap_z && other._cell_origin.x + other_cells == patch._cell_origin.x)
                {
                    edge = 1u;
                }
                if (overlap_z && patch._cell_origin.x + cells == other._cell_origin.x)
                {
                    edge = 2u;
                }
                if (overlap_x && other._cell_origin.y + other_cells == patch._cell_origin.y)
                {
                    edge = 4u;
                }
                if (overlap_x && patch._cell_origin.y + cells == other._cell_origin.y)
                {
                    edge = 8u;
                }
                if (edge && std::abs(static_cast<i32>(patch._lod) - static_cast<i32>(other._lod)) > 1)
                {
                    return false;
                }
                if (edge && other._lod > patch._lod)
                {
                    expected |= edge;
                }
            }
            if (patch._edge_mask != expected)
            {
                return false;
            }
        }
        return true;
    }
}

int main()
{
    {
        TerrainData incremental_data;
        TerrainLodData incremental_tree;
        Check(CreateFlatTerrain({257u, 257u}, {256, 256}, 0, incremental_data) && BuildTerrainLod(incremental_data, incremental_tree),
              "incremental LOD baseline builds");
        incremental_data._heights[16u * 257u + 16u] = 80.0f;
        Vector<TerrainEditRect> first_regions{{{15u, 15u}, {18u, 18u}}};
        Check(UpdateTerrainLodHeights(incremental_data, first_regions, incremental_tree), "incremental coarse-grid control point update");
        TerrainLodData rebuilt_tree;
        Check(BuildTerrainLod(incremental_data, rebuilt_tree), "full LOD rebuild after sparse update");
        const auto same_derived = [](const TerrainLodData &lhs, const TerrainLodData &rhs)
        {
            if (lhs._nodes.size() != rhs._nodes.size())
            {
                return false;
            }
            for (size_t index = 0u; index < lhs._nodes.size(); ++index)
            {
                const auto &a = lhs._nodes[index];
                const auto &b = rhs._nodes[index];
                if (a._cell_origin.x != b._cell_origin.x || a._cell_origin.y != b._cell_origin.y || a._lod != b._lod ||
                    a._min_height != b._min_height || a._max_height != b._max_height || a._geometric_error != b._geometric_error)
                {
                    return false;
                }
            }
            return true;
        };
        Check(same_derived(incremental_tree, rebuilt_tree), "incremental cached bounds and errors match full build");
        incremental_data._heights[16u * 257u + 16u] = -12.0f;
        incremental_data._heights[31u * 257u + 34u] = 41.0f;
        Vector<TerrainEditRect> second_regions{{{16u, 16u}, {17u, 17u}}, {{33u, 30u}, {35u, 32u}}};
        Check(UpdateTerrainLodHeights(incremental_data, second_regions, incremental_tree), "incremental extrema decrease and sparse second update");
        Check(BuildTerrainLod(incremental_data, rebuilt_tree) && same_derived(incremental_tree, rebuilt_tree),
              "repeated incremental shrink and growth exactly match full build");
        TerrainLodView incremental_view;
        incremental_view._camera_position = {80.0f, 90.0f, 110.0f};
        TerrainPatchSelection incremental_selection, rebuilt_selection;
        const bool incremental_selected = SelectTerrainPatches(incremental_tree, incremental_view, incremental_selection);
        const bool rebuilt_selected = SelectTerrainPatches(rebuilt_tree, incremental_view, rebuilt_selection);
        bool same_selection = incremental_selected && rebuilt_selected && incremental_selection._patches.size() == rebuilt_selection._patches.size();
        for (size_t index = 0u; same_selection && index < incremental_selection._patches.size(); ++index)
        {
            const auto &a = incremental_selection._patches[index];
            const auto &b = rebuilt_selection._patches[index];
            same_selection = a._cell_origin.x == b._cell_origin.x && a._cell_origin.y == b._cell_origin.y &&
                             a._lod == b._lod && a._edge_mask == b._edge_mask;
        }
        Check(same_selection, "incremental and rebuilt trees select identical camera patches");
    }

    TerrainData data;
    Check(CreateFlatTerrain({129u, 257u}, {128, 512}, -3, data), "rectangular fixture");
    TerrainLodData tree;
    Check(BuildTerrainLod(data, tree) && tree._roots.size() == 2u && tree._max_lod == 3u && tree._finest_patch_count == 128u,
          "rectangular square root forest");
    Check(std::all_of(tree._nodes.begin(), tree._nodes.end(), [](const auto &node)
          { return node._min_height == -3 && node._max_height == -3 && node._geometric_error == 0; }), "flat all-source bounds and error");
    TerrainLodView view;
    view._fixed_lod = 0;
    TerrainPatchSelection selection;
    Check(SelectTerrainPatches(tree, view, selection) && selection._patches.size() == 128u, "finest patch count");
    Check(CheckCover(data, selection) && CheckNeighbors(selection), "finest exact cell cover and edge contract");
    view._fixed_lod = 3;
    Check(SelectTerrainPatches(tree, view, selection) && selection._patches.size() == 2u && CheckCover(data, selection), "root cover");
    const auto previous_count = selection._patches.size();
    view._fixed_lod = 0;
    view._capacity = 127;
    Check(!SelectTerrainPatches(tree, view, selection) && selection._patches.size() == previous_count, "capacity failure preserves complete result");
    view._capacity = 16384;
    view._fixed_lod = -1;
    view._camera_position = {19, 100, 38};
    data._heights[19u * 129u + 19u] = 100.0f;
    Check(BuildTerrainLod(data, tree), "interior peak precompute");
    Check(tree._nodes[tree._roots[0]]._max_height == 100 && tree._nodes[tree._roots[0]]._geometric_error >= 103,
          "interior peak included instead of corner-only approximation");
    Check(SelectTerrainPatches(tree, view, selection) && selection._patches.size() > 2u && CheckCover(data, selection) && CheckNeighbors(selection),
          "near perspective selects and balances real error");
    const auto near_count = selection._patches.size();
    TerrainPatchSelection repeated;
    Check(SelectTerrainPatches(tree, view, repeated) && repeated._patches.size() == near_count &&
              repeated._lod_histogram == selection._lod_histogram && repeated._triangles == near_count * 512u, "deterministic patch and histogram statistics");
    view._translation = {100, -50, 20};
    view._camera_position = {119, 50, 58};
    Check(SelectTerrainPatches(tree, view, repeated) && repeated._patches.size() == near_count &&
              repeated._lod_histogram == selection._lod_histogram, "world translation preserves selection geometry");
    view._translation = {0, 0, 0};
    for (u32 step = 0u; step < 12u; ++step)
    {
        view._camera_position = {float(step * 11u), float(step * 17u), float(step * 31u)};
        Check(SelectTerrainPatches(tree, view, repeated) && CheckCover(data, repeated) && CheckNeighbors(repeated), "camera sweep complete balanced cover");
    }
    view._camera_position = {1000000, 1000000, 1000000};
    Check(SelectTerrainPatches(tree, view, selection) && selection._patches.size() < near_count && CheckCover(data, selection), "far perspective coarsens");
    view._perspective = false;
    view._orthographic_height = 2;
    Check(SelectTerrainPatches(tree, view, selection) && selection._patches.size() > 2u && CheckNeighbors(selection), "orthographic true projection scale");
    const auto ortho_count = selection._patches.size();
    view._orthographic_height = 1000000;
    Check(SelectTerrainPatches(tree, view, selection) && selection._patches.size() < ortho_count, "orthographic far scale coarsens");

    view._fixed_lod = 3;
    view._cull = true;
    view._frustum._planes[0] = Plane({-1, 0, 0}, 0);
    view._frustum._planes[1] = Plane({1, 0, 0}, -128);
    view._frustum._planes[2] = Plane({0, -1, 0}, 50);
    view._frustum._planes[3] = Plane({0, 1, 0}, -150);
    view._frustum._planes[4] = Plane({0, 0, -1}, 0);
    view._frustum._planes[5] = Plane({0, 0, 1}, -512);
    Check(SelectTerrainPatches(tree, view, selection) && selection._selected_patches == 2u && selection._patches.size() == 1u &&
              selection._culled_patches == 1u, "interior high peak survives height frustum");
    view._frustum._planes[2]._distance = 101;
    Check(SelectTerrainPatches(tree, view, selection) && selection._patches.empty() && selection._culled_patches == 2u, "empty frustum result legitimate");
    view._cull = false;
    view._fixed_lod = -1;
    view._perspective = true;
    view._fov_y_radians = std::numeric_limits<f32>::quiet_NaN();
    Check(!SelectTerrainPatches(tree, view, selection), "nonfinite view rejected");

    TerrainData plateau;
    TerrainLodData plateau_tree;
    Check(CreateFlatTerrain({129u, 129u}, {128, 128}, 100, plateau) && BuildTerrainLod(plateau, plateau_tree), "offscreen high plateau fixture");
    TerrainLodView shadow_view;
    shadow_view._perspective = false;
    shadow_view._fixed_lod = 3;
    shadow_view._cull = true;
    // Light looks down: ordinary near/far bounds accept -20 <= world Y <= 20, while receiver XZ is [0,128]^2.
    shadow_view._frustum._planes[0] = Plane({0, 1, 0}, -20);
    shadow_view._frustum._planes[1] = Plane({0, -1, 0}, -20);
    shadow_view._frustum._planes[2] = Plane({-1, 0, 0}, 0);
    shadow_view._frustum._planes[3] = Plane({1, 0, 0}, -128);
    shadow_view._frustum._planes[4] = Plane({0, 0, -1}, 0);
    shadow_view._frustum._planes[5] = Plane({0, 0, 1}, -128);
    TerrainPatchSelection shadow_selection;
    Check(SelectTerrainPatches(plateau_tree, shadow_view, shadow_selection) && shadow_selection._patches.empty() &&
              shadow_selection._culled_patches == 1u, "ordinary near plane rejects whole high plateau");
    shadow_view._frustum._planes[0] = shadow_view._frustum._planes[1];
    Check(SelectTerrainPatches(plateau_tree, shadow_view, shadow_selection) && shadow_selection._patches.size() == 1u &&
              shadow_selection._culled_patches == 0u, "directional pancaking keeps near-outside caster over receiver");
    shadow_view._translation = {129, 0, 0};
    Check(SelectTerrainPatches(plateau_tree, shadow_view, shadow_selection) && shadow_selection._patches.empty() &&
              shadow_selection._culled_patches == 1u, "pancake-compatible frustum still rejects outside receiver XY");
    shadow_view._translation = {0, -121, 0};
    Check(SelectTerrainPatches(plateau_tree, shadow_view, shadow_selection) && shadow_selection._patches.empty() &&
              shadow_selection._culled_patches == 1u, "pancake-compatible frustum still rejects beyond far plane");

    Check(CreateFlatTerrain({129u, 129u}, {256, 128}, 0, data), "seam fixture");
    for (u32 z = 0u; z < 129u; ++z)
    {
        for (u32 x = 0u; x < 129u; ++x)
        {
            data._heights[z * 129u + x] = .013f * x * x + .007f * z * z + .1f * std::sin(float(x + z));
        }
    }
    for (u32 mask = 0; mask < 16; ++mask)
    {
        const TerrainPatch patch{{32u, 32u}, 0u, mask, 0u};
        for (u32 z = 0; z <= 16; ++z)
        {
            for (u32 x = 0; x <= 16; ++x)
            {
                const u32 sx = 32u + x, sz = 32u + z;
                f32 expected = data._heights[sz * 129u + sx];
                if (((x == 0 && (mask & 1u)) || (x == 16 && (mask & 2u))) && (z & 1u))
                {
                    expected = (data._heights[(sz - 1u) * 129u + sx] + data._heights[(sz + 1u) * 129u + sx]) * .5f;
                }
                if (((z == 0 && (mask & 4u)) || (z == 16 && (mask & 8u))) && (x & 1u))
                {
                    expected = (data._heights[sz * 129u + sx - 1u] + data._heights[sz * 129u + sx + 1u]) * .5f;
                }
                Math::Vector3f vertex;
                Check(GetTerrainPatchVertex(data, patch, {x, z}, vertex) && Near(vertex.y, expected) && vertex.x == sx * 2.0f && vertex.z == sz,
                      "all sixteen edge variants preserve exact coarse polyline and source XZ");
            }
        }
    }
    Math::Vector3f vertex;
    Check(!GetTerrainPatchVertex(data, {{128, 0}, 0, 0, 0}, {0, 0}, vertex), "out of bounds patch rejected");
    Check(!GetTerrainPatchVertex(data, {{0, 0}, 32, 0, 0}, {0, 0}, vertex), "unsafe lod shift rejected");
    Check(!GetTerrainPatchVertex(data, {{0, 0}, 0, 16, 0}, {0, 0}, vertex), "invalid edge bits rejected");
    for (u32 lod = 1u; lod <= 2u; ++lod)
    {
        const u32 stride = 1u << lod;
        for (u32 edge = 0u; edge < 4u; ++edge)
        {
            const TerrainPatch patch{{0u, 0u}, lod, 1u << edge, 0u};
            for (u32 along = 1u; along < 16u; along += 2u)
            {
                const Math::Vector2UInt grid = edge < 2u ? Math::Vector2UInt{edge == 0u ? 0u : 16u, along} :
                                                                         Math::Vector2UInt{along, edge == 2u ? 0u : 16u};
                const u32 x = grid.x * stride, z = grid.y * stride;
                const f32 first = edge < 2u ? data._heights[(z - stride) * 129u + x] : data._heights[z * 129u + x - stride];
                const f32 last = edge < 2u ? data._heights[(z + stride) * 129u + x] : data._heights[z * 129u + x + stride];
                Check(GetTerrainPatchVertex(data, patch, grid, vertex) && Near(vertex.y, (first + last) * .5f), "multi-lod coarse edge midpoint geometry");
            }
        }
    }
    std::cout << "TerrainLodSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0u ? 0 : 1;
}
