#include "Terrain/TerrainLod.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu
{
    namespace
    {
        bool Fail(String *error, const char *message)
        {
            if (error)
            {
                *error = message;
            }
            return false;
        }

        f32 CellError(const TerrainData &data, const TerrainLodNode &node, u32 cell_x, u32 cell_z)
        {
            const u32 stride = 1u << node._lod, width = data._height_resolution.x;
            const u32 x_start = cell_x * stride, z_start = cell_z * stride;
            const f32 *heights = data._heights.data();
            const size_t row = static_cast<size_t>(node._cell_origin.y + z_start) * width + node._cell_origin.x + x_start;
            const double h00 = heights[row], h10 = heights[row + stride];
            const double h01 = heights[row + static_cast<size_t>(stride) * width];
            const double h11 = heights[row + static_cast<size_t>(stride) * width + stride];
            const double inv_stride = 1.0 / stride;
            double maximum_error = 0.0;
            for (u32 z = z_start; z <= z_start + stride; ++z)
            {
                const size_t z_row = static_cast<size_t>(node._cell_origin.y + z) * width + node._cell_origin.x;
                const double v = double(z - z_start) * inv_stride;
                for (u32 x = x_start; x <= x_start + stride; ++x)
                {
                    const f32 height = heights[z_row + x];
                    const double u = double(x - x_start) * inv_stride;
                    const double approximation = v >= u ? h00 + v * (h01 - h00) + u * (h11 - h01) : h00 + u * (h10 - h00) + v * (h11 - h10);
                    maximum_error = std::max(maximum_error, std::abs(height - approximation));
                }
            }
            return maximum_error == 0.0 ? 0.0f : std::nextafter(static_cast<f32>(maximum_error), std::numeric_limits<f32>::infinity());
        }

        u32 BuildNode(const TerrainData &data, TerrainLodData &tree, Math::Vector2UInt origin, u32 lod)
        {
            const u32 index = static_cast<u32>(tree._nodes.size());
            tree._nodes.emplace_back();
            TerrainLodNode node;
            node._cell_origin = origin;
            node._lod = lod;
            const u32 stride = 1u << lod, cells = kTerrainPatchCells * stride, width = data._height_resolution.x;
            if (lod > 0u)
            {
                node._min_height = std::numeric_limits<f32>::infinity();
                node._max_height = -std::numeric_limits<f32>::infinity();
                const u32 half = cells / 2u;
                node._children[0] = BuildNode(data, tree, origin, lod - 1u);
                node._children[1] = BuildNode(data, tree, {origin.x + half, origin.y}, lod - 1u);
                node._children[2] = BuildNode(data, tree, {origin.x, origin.y + half}, lod - 1u);
                node._children[3] = BuildNode(data, tree, {origin.x + half, origin.y + half}, lod - 1u);
                node._error_cache_index = static_cast<u32>(tree._cell_error_cache.size());
                tree._cell_error_cache.emplace_back();
                auto &cache = tree._cell_error_cache.back();
                for (u32 cell_z = 0u; cell_z < kTerrainPatchCells; ++cell_z)
                {
                    for (u32 cell_x = 0u; cell_x < kTerrainPatchCells; ++cell_x)
                    {
                        cache[cell_z * kTerrainPatchCells + cell_x] = CellError(data, node, cell_x, cell_z);
                        node._geometric_error = std::max(node._geometric_error, cache[cell_z * kTerrainPatchCells + cell_x]);
                    }
                }
                for (const u32 child : node._children)
                {
                    node._min_height = std::min(node._min_height, tree._nodes[child]._min_height);
                    node._max_height = std::max(node._max_height, tree._nodes[child]._max_height);
                    node._geometric_error = std::max(node._geometric_error, tree._nodes[child]._geometric_error);
                }
            }
            else
            {
                node._min_height = std::numeric_limits<f32>::infinity();
                node._max_height = -std::numeric_limits<f32>::infinity();
                for (u32 z = 0u; z <= cells; ++z)
                {
                    for (u32 x = 0u; x <= cells; ++x)
                    {
                        const f32 height = data._heights[static_cast<size_t>(origin.y + z) * width + origin.x + x];
                        node._min_height = std::min(node._min_height, height);
                        node._max_height = std::max(node._max_height, height);
                    }
                }
            }
            tree._nodes[index] = node;
            return index;
        }

        bool RectIntersectsNode(const TerrainEditRect &rect, const TerrainLodNode &node)
        {
            const u32 size = kTerrainPatchCells << node._lod;
            return rect._minimum.x <= node._cell_origin.x + size && rect._maximum.x > node._cell_origin.x &&
                   rect._minimum.y <= node._cell_origin.y + size && rect._maximum.y > node._cell_origin.y;
        }

        bool RectIntersectsCell(const TerrainEditRect &rect, const TerrainLodNode &node, u32 cell_x, u32 cell_z)
        {
            const u32 stride = 1u << node._lod;
            const u32 min_x = node._cell_origin.x + cell_x * stride, min_z = node._cell_origin.y + cell_z * stride;
            return rect._minimum.x <= min_x + stride && rect._maximum.x > min_x &&
                   rect._minimum.y <= min_z + stride && rect._maximum.y > min_z;
        }

        bool Finite(Math::Vector3f value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }

        AABB NodeBounds(const TerrainLodData &tree, const TerrainLodNode &node, Math::Vector3f translation)
        {
            const double dx = double(tree._size.x) / (tree._height_resolution.x - 1u);
            const double dz = double(tree._size.y) / (tree._height_resolution.y - 1u);
            const u32 cells = kTerrainPatchCells << node._lod;
            return AABB({static_cast<f32>(node._cell_origin.x * dx) + translation.x, node._min_height + translation.y,
                         static_cast<f32>(node._cell_origin.y * dz) + translation.z},
                        {static_cast<f32>((node._cell_origin.x + cells) * dx) + translation.x, node._max_height + translation.y,
                         static_cast<f32>((node._cell_origin.y + cells) * dz) + translation.z});
        }

        double DistanceToBounds(Math::Vector3f point, const AABB &bounds)
        {
            const double dx = std::max({double(bounds._min.x) - point.x, 0.0, double(point.x) - bounds._max.x});
            const double dy = std::max({double(bounds._min.y) - point.y, 0.0, double(point.y) - bounds._max.y});
            const double dz = std::max({double(bounds._min.z) - point.z, 0.0, double(point.z) - bounds._max.z});
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }

        bool VisibleBounds(const AABB &bounds, const ViewFrustum &frustum)
        {
            for (const auto &plane : frustum._planes)
            {
                // Outward normals: reject only when the minimum support point is outside, not merely the center/corners.
                const double x = plane._normal.x >= 0.0f ? bounds._min.x : bounds._max.x;
                const double y = plane._normal.y >= 0.0f ? bounds._min.y : bounds._max.y;
                const double z = plane._normal.z >= 0.0f ? bounds._min.z : bounds._max.z;
                if (plane._normal.x * x + plane._normal.y * y + plane._normal.z * z + plane._distance > 0.0)
                {
                    return false;
                }
            }
            return true;
        }

        bool ValidTree(const TerrainLodData &tree, String *error)
        {
            TerrainData layout;
            layout._height_resolution = tree._height_resolution;
            layout._weight_resolution = {tree._height_resolution.x > 0u ? tree._height_resolution.x - 1u : 0u,
                                         tree._height_resolution.y > 0u ? tree._height_resolution.y - 1u : 0u};
            layout._size = tree._size;
            u64 height_count = 0u, weight_bytes = 0u;
            if (!ValidateTerrainLayout(layout, height_count, weight_bytes, error))
            {
                return false;
            }
            const u32 width = (tree._height_resolution.x - 1u) / kTerrainPatchCells;
            const u32 height = (tree._height_resolution.y - 1u) / kTerrainPatchCells;
            if (tree._roots.empty() || tree._nodes.empty() || tree._max_lod > 7u || tree._finest_patch_count != width * height ||
                tree._nodes.size() > tree._finest_patch_count * 2u)
            {
                return Fail(error, "lod_tree: invalid roots, count or maximum lod");
            }
            for (const u32 root : tree._roots)
            {
                if (root >= tree._nodes.size())
                {
                    return Fail(error, "lod_tree: root index out of range");
                }
            }
            return true;
        }

        bool ValidNode(const TerrainLodData &tree, u32 index)
        {
            if (index >= tree._nodes.size())
            {
                return false;
            }
            const auto &node = tree._nodes[index];
            if (node._lod > tree._max_lod || !std::isfinite(node._min_height) || !std::isfinite(node._max_height) ||
                node._min_height > node._max_height || !std::isfinite(node._geometric_error) || node._geometric_error < 0.0f)
            {
                return false;
            }
            const u32 cells = kTerrainPatchCells << node._lod;
            if (cells > tree._height_resolution.x - 1u || cells > tree._height_resolution.y - 1u ||
                node._cell_origin.x % cells != 0u || node._cell_origin.y % cells != 0u ||
                node._cell_origin.x > tree._height_resolution.x - 1u - cells || node._cell_origin.y > tree._height_resolution.y - 1u - cells)
            {
                return false;
            }
            if (node._lod > 0u)
            {
                for (const u32 child : node._children)
                {
                    if (child >= tree._nodes.size() || tree._nodes[child]._lod + 1u != node._lod)
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        bool FillOwners(const TerrainLodData &tree, const Vector<u32> &selected, Vector<u32> &owners)
        {
            const u32 width = (tree._height_resolution.x - 1u) / kTerrainPatchCells;
            std::fill(owners.begin(), owners.end(), ~0u);
            for (const u32 index : selected)
            {
                if (!ValidNode(tree, index))
                {
                    return false;
                }
                const auto &node = tree._nodes[index];
                const u32 start_x = node._cell_origin.x / kTerrainPatchCells, start_z = node._cell_origin.y / kTerrainPatchCells;
                const u32 width_in_patches = 1u << node._lod;
                for (u32 z = start_z; z < start_z + width_in_patches; ++z)
                {
                    for (u32 x = start_x; x < start_x + width_in_patches; ++x)
                    {
                        auto &owner = owners[z * width + x];
                        if (owner != ~0u)
                        {
                            return false;
                        }
                        owner = index;
                    }
                }
            }
            return std::find(owners.begin(), owners.end(), ~0u) == owners.end();
        }
    }

    bool BuildTerrainLod(const TerrainData &data, TerrainLodData &lod, String *error)
    {
        if (!ValidateTerrainData(data, error))
        {
            return false;
        }
        TerrainLodData result;
        result._height_resolution = data._height_resolution;
        result._size = data._size;
        const u32 cells_x = data._height_resolution.x - 1u, cells_z = data._height_resolution.y - 1u;
        const u32 root_cells = std::min(cells_x, cells_z);
        result._finest_patch_count = (cells_x / kTerrainPatchCells) * (cells_z / kTerrainPatchCells);
        result._nodes.reserve(result._finest_patch_count * 2u);
        for (u32 cells = kTerrainPatchCells; cells < root_cells; cells *= 2u)
        {
            ++result._max_lod;
        }
        for (u32 z = 0u; z < cells_z; z += root_cells)
        {
            for (u32 x = 0u; x < cells_x; x += root_cells)
            {
                result._roots.push_back(BuildNode(data, result, {x, z}, result._max_lod));
            }
        }
        lod = std::move(result);
        return true;
    }

    bool UpdateTerrainLodHeights(const TerrainData &data, const Vector<TerrainEditRect> &dirty_height_regions,
                                 TerrainLodData &lod, String *error)
    {
        if (data._height_resolution.x != lod._height_resolution.x || data._height_resolution.y != lod._height_resolution.y ||
            data._size.x != lod._size.x || data._size.y != lod._size.y || !ValidTree(lod, error) ||
            data._heights.size() != static_cast<size_t>(data._height_resolution.x) * data._height_resolution.y)
        {
            return Fail(error, "lod_update: source layout does not match cached topology");
        }
        bool has_dirty = false;
        for (const auto &rect : dirty_height_regions)
        {
            if (rect.Empty())
            {
                continue;
            }
            if (rect._maximum.x > data._height_resolution.x || rect._maximum.y > data._height_resolution.y)
            {
                return Fail(error, "lod_update: dirty height region is outside source bounds");
            }
            for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
            {
                for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                {
                    if (!std::isfinite(data._heights[static_cast<size_t>(z) * data._height_resolution.x + x]))
                    {
                        return Fail(error, "lod_update: dirty height sample is non-finite");
                    }
                }
            }
            has_dirty = true;
        }
        if (!has_dirty)
        {
            return true;
        }

        Vector<u32> touched;
        touched.reserve(lod._nodes.size());
        for (u32 index = 0u; index < lod._nodes.size(); ++index)
        {
            const auto &node = lod._nodes[index];
            if (std::any_of(dirty_height_regions.begin(), dirty_height_regions.end(), [&](const auto &rect)
                { return !rect.Empty() && RectIntersectsNode(rect, node); }))
            {
                touched.push_back(index);
            }
        }
        std::sort(touched.begin(), touched.end(), [&](u32 lhs, u32 rhs)
        {
            return lod._nodes[lhs]._lod < lod._nodes[rhs]._lod;
        });
        for (const u32 index : touched)
        {
            const auto &node = lod._nodes[index];
            if (node._lod > 0u && (node._error_cache_index >= lod._cell_error_cache.size() ||
                std::any_of(node._children.begin(), node._children.end(), [&](u32 child) { return child >= lod._nodes.size(); })))
            {
                return Fail(error, "lod_update: cached topology is incomplete");
            }
        }

        const u32 width = data._height_resolution.x;
        const f32 *heights = data._heights.data();
        for (const u32 index : touched)
        {
            auto &node = lod._nodes[index];
            if (node._lod == 0u)
            {
                node._min_height = std::numeric_limits<f32>::infinity();
                node._max_height = -std::numeric_limits<f32>::infinity();
                for (u32 z = 0u; z <= kTerrainPatchCells; ++z)
                {
                    const size_t row = static_cast<size_t>(node._cell_origin.y + z) * width + node._cell_origin.x;
                    for (u32 x = 0u; x <= kTerrainPatchCells; ++x)
                    {
                        const f32 height = heights[row + x];
                        node._min_height = std::min(node._min_height, height);
                        node._max_height = std::max(node._max_height, height);
                    }
                }
                node._geometric_error = 0.0f;
                continue;
            }
            auto &cache = lod._cell_error_cache[node._error_cache_index];
            node._geometric_error = 0.0f;
            node._min_height = std::numeric_limits<f32>::infinity();
            node._max_height = -std::numeric_limits<f32>::infinity();
            for (u32 cell_z = 0u; cell_z < kTerrainPatchCells; ++cell_z)
            {
                for (u32 cell_x = 0u; cell_x < kTerrainPatchCells; ++cell_x)
                {
                    if (std::any_of(dirty_height_regions.begin(), dirty_height_regions.end(), [&](const auto &rect)
                        { return !rect.Empty() && RectIntersectsCell(rect, node, cell_x, cell_z); }))
                    {
                        cache[cell_z * kTerrainPatchCells + cell_x] = CellError(data, node, cell_x, cell_z);
                    }
                    node._geometric_error = std::max(node._geometric_error, cache[cell_z * kTerrainPatchCells + cell_x]);
                }
            }
            for (const u32 child : node._children)
            {
                node._min_height = std::min(node._min_height, lod._nodes[child]._min_height);
                node._max_height = std::max(node._max_height, lod._nodes[child]._max_height);
                node._geometric_error = std::max(node._geometric_error, lod._nodes[child]._geometric_error);
            }
        }
        return true;
    }

    bool SelectTerrainPatches(const TerrainLodData &lod, const TerrainLodView &view, TerrainPatchSelection &selection, String *error)
    {
        if (!ValidTree(lod, error))
        {
            return false;
        }
        if (!Finite(view._camera_position) || !Finite(view._translation) || !std::isfinite(view._viewport_height) || view._viewport_height <= 0.0f ||
            !std::isfinite(view._lod_error) || view._lod_error <= 0.0f || !std::isfinite(view._near_distance) || view._near_distance <= 0.0f ||
            !std::isfinite(view._fov_y_radians) || view._fov_y_radians <= 0.0f || view._fov_y_radians >= 3.14159265f ||
            !std::isfinite(view._orthographic_height) || view._orthographic_height <= 0.0f || view._fixed_lod < -1 ||
            view._fixed_lod > static_cast<i32>(lod._max_lod) || view._capacity == 0u)
        {
            return Fail(error, "lod_view: invalid finite projection, error, fixed lod or capacity");
        }
        if (view._cull)
        {
            for (const auto &plane : view._frustum._planes)
            {
                if (!Finite(plane._normal) || !std::isfinite(plane._distance) ||
                    (plane._normal.x == 0.0f && plane._normal.y == 0.0f && plane._normal.z == 0.0f))
                {
                    return Fail(error, "lod_view: invalid culling plane");
                }
            }
        }
        Vector<u32> pending(lod._roots.rbegin(), lod._roots.rend()), selected;
        selected.reserve(lod._finest_patch_count);
        const double projection_scale = view._perspective ? double(view._viewport_height) / (2.0 * std::tan(double(view._fov_y_radians) * 0.5)) :
                                                           double(view._viewport_height) / view._orthographic_height;
        while (!pending.empty())
        {
            const u32 index = pending.back();
            pending.pop_back();
            if (!ValidNode(lod, index))
            {
                return Fail(error, "lod_tree: invalid traversed node");
            }
            const auto &node = lod._nodes[index];
            const AABB bounds = NodeBounds(lod, node, view._translation);
            if (!Finite(bounds._min) || !Finite(bounds._max))
            {
                return Fail(error, "lod_view: translated bounds are non_finite");
            }
            const double distance = DistanceToBounds(view._camera_position, bounds);
            const double projected_error = node._geometric_error * projection_scale /
                                           (view._perspective ? std::max(distance, double(view._near_distance)) : 1.0);
            const bool split = node._lod > 0u && (view._fixed_lod >= 0 ? node._lod > static_cast<u32>(view._fixed_lod) :
                (projected_error > view._lod_error || (view._perspective && distance <= view._near_distance)));
            if (split)
            {
                pending.insert(pending.end(), node._children.rbegin(), node._children.rend());
            }
            else
            {
                selected.push_back(index);
            }
            if (selected.size() + pending.size() > lod._nodes.size())
            {
                return Fail(error, "lod_tree: invalid recursive topology");
            }
        }
        const u32 width = (lod._height_resolution.x - 1u) / kTerrainPatchCells;
        const u32 height = (lod._height_resolution.y - 1u) / kTerrainPatchCells;
        Vector<u32> owners(lod._finest_patch_count, ~0u);
        Vector<u8> split_nodes(lod._nodes.size(), 0u);
        for (u32 iteration = 0u; iteration <= lod._max_lod; ++iteration)
        {
            if (!FillOwners(lod, selected, owners))
            {
                return Fail(error, "lod_tree: selected topology has overlap, holes or invalid bounds");
            }
            bool changed = false;
            std::fill(split_nodes.begin(), split_nodes.end(), 0u);
            const auto coordinate = [&](u32 first, u32 second)
            {
                const u32 first_lod = lod._nodes[first]._lod, second_lod = lod._nodes[second]._lod;
                if (first_lod > second_lod + 1u)
                {
                    split_nodes[first] = 1u;
                    changed = true;
                }
                if (second_lod > first_lod + 1u)
                {
                    split_nodes[second] = 1u;
                    changed = true;
                }
            };
            for (u32 z = 0u; z < height; ++z)
            {
                for (u32 x = 0u; x < width; ++x)
                {
                    if (x + 1u < width)
                    {
                        coordinate(owners[z * width + x], owners[z * width + x + 1u]);
                    }
                    if (z + 1u < height)
                    {
                        coordinate(owners[z * width + x], owners[(z + 1u) * width + x]);
                    }
                }
            }
            if (!changed)
            {
                break;
            }
            if (iteration == lod._max_lod)
            {
                return Fail(error, "lod_balance: exceeded deterministic refinement bound");
            }
            Vector<u32> balanced;
            balanced.reserve(std::min(static_cast<size_t>(lod._finest_patch_count), selected.size() * 4u));
            for (const u32 index : selected)
            {
                if (split_nodes[index])
                {
                    balanced.insert(balanced.end(), lod._nodes[index]._children.begin(), lod._nodes[index]._children.end());
                }
                else
                {
                    balanced.push_back(index);
                }
            }
            selected = std::move(balanced);
        }
        TerrainPatchSelection result;
        result._roots = static_cast<u32>(lod._roots.size());
        result._selected_patches = static_cast<u32>(selected.size());
        result._patches.reserve(std::min(static_cast<size_t>(view._capacity), selected.size()));
        for (const u32 index : selected)
        {
            const auto &node = lod._nodes[index];
            TerrainPatch patch{node._cell_origin, node._lod, 0u, view._terrain_index};
            const u32 x = node._cell_origin.x / kTerrainPatchCells, z = node._cell_origin.y / kTerrainPatchCells, span = 1u << node._lod;
            const auto coarser = [&](u32 nx, u32 nz) { return lod._nodes[owners[nz * width + nx]]._lod > node._lod; };
            for (u32 offset = 0u; offset < span; ++offset)
            {
                if (x > 0u && coarser(x - 1u, z + offset))
                {
                    patch._edge_mask |= kTerrainEdgeLeft;
                }
                if (x + span < width && coarser(x + span, z + offset))
                {
                    patch._edge_mask |= kTerrainEdgeRight;
                }
                if (z > 0u && coarser(x + offset, z - 1u))
                {
                    patch._edge_mask |= kTerrainEdgeTop;
                }
                if (z + span < height && coarser(x + offset, z + span))
                {
                    patch._edge_mask |= kTerrainEdgeBottom;
                }
            }
            if (view._cull && !VisibleBounds(NodeBounds(lod, node, view._translation), view._frustum))
            {
                ++result._culled_patches;
                continue;
            }
            if (result._patches.size() == view._capacity)
            {
                return Fail(error, "lod_capacity: visible complete selection exceeds capacity; no patches published");
            }
            ++result._lod_histogram[node._lod];
            result._patches.push_back(patch);
        }
        result._triangles = static_cast<u32>(result._patches.size()) * kTerrainPatchCells * kTerrainPatchCells * 2u;
        selection = std::move(result);
        return true;
    }

    bool GetTerrainPatchVertex(const TerrainData &data, const TerrainPatch &patch, Math::Vector2UInt grid_vertex, Math::Vector3f &local_position, String *error)
    {
        u64 height_count = 0u, weight_bytes = 0u;
        if (!ValidateTerrainLayout(data, height_count, weight_bytes, error))
        {
            return false;
        }
        if (data._heights.size() != height_count || patch._lod > 7u || patch._edge_mask > 15u || grid_vertex.x > kTerrainPatchCells ||
            grid_vertex.y > kTerrainPatchCells)
        {
            return Fail(error, "patch_vertex: invalid height count, lod, edge mask or grid vertex");
        }
        const u32 stride = 1u << patch._lod, cells = kTerrainPatchCells * stride;
        const u32 cells_x = data._height_resolution.x - 1u, cells_z = data._height_resolution.y - 1u;
        if (cells > cells_x || cells > cells_z || patch._cell_origin.x > cells_x - cells || patch._cell_origin.y > cells_z - cells ||
            patch._cell_origin.x % cells != 0u || patch._cell_origin.y % cells != 0u)
        {
            return Fail(error, "patch_vertex: patch is unaligned or out_of_bounds");
        }
        const u32 x = patch._cell_origin.x + grid_vertex.x * stride, z = patch._cell_origin.y + grid_vertex.y * stride;
        const u32 width = data._height_resolution.x;
        f32 sample_height = data._heights[static_cast<size_t>(z) * width + x];
        if (((grid_vertex.x == 0u && (patch._edge_mask & kTerrainEdgeLeft)) ||
             (grid_vertex.x == kTerrainPatchCells && (patch._edge_mask & kTerrainEdgeRight))) && (grid_vertex.y & 1u))
        {
            sample_height = (data._heights[static_cast<size_t>(z - stride) * width + x] +
                             data._heights[static_cast<size_t>(z + stride) * width + x]) * 0.5f;
        }
        if (((grid_vertex.y == 0u && (patch._edge_mask & kTerrainEdgeTop)) ||
             (grid_vertex.y == kTerrainPatchCells && (patch._edge_mask & kTerrainEdgeBottom))) && (grid_vertex.x & 1u))
        {
            sample_height = (data._heights[static_cast<size_t>(z) * width + x - stride] +
                             data._heights[static_cast<size_t>(z) * width + x + stride]) * 0.5f;
        }
        if (!std::isfinite(sample_height))
        {
            return Fail(error, "patch_vertex: non_finite height");
        }
        local_position = {static_cast<f32>(double(x) * data._size.x / cells_x), sample_height,
                          static_cast<f32>(double(z) * data._size.y / cells_z)};
        return true;
    }
}
