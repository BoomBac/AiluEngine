#include "pch.h"
#include "Scene/Components/FoliageComponents.h"
#include "Render/Mesh.h"
#include "Framework/Math/ALMath.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace Ailu::ECS
{
    namespace
    {
        constexpr f32 kTwoPi = 6.28318530717958647692f;
    }

    u32 PackFoliageRotationSeed(f32 yaw_rad, f32 tilt_rad, f32 seed_01)
    {
        const f32 wrapped_yaw = std::fmod(std::fmod(yaw_rad, kTwoPi) + kTwoPi, kTwoPi);
        const u32 yaw_bits = static_cast<u32>(std::clamp(wrapped_yaw / kTwoPi, 0.0f, 1.0f) * 65535.0f + 0.5f) & 0xffffu;
        // Encode tilt within [-0.5, 0.5] radians into 8-bit UNorm.
        const f32 tilt_norm = std::clamp(tilt_rad + 0.5f, 0.0f, 1.0f);
        const u32 tilt_bits = static_cast<u32>(tilt_norm * 255.0f + 0.5f) & 0xffu;
        const u32 seed_bits = static_cast<u32>(std::clamp(seed_01, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xffu;
        return yaw_bits | (tilt_bits << 16u) | (seed_bits << 24u);
    }

    u32 PackFoliageTint(const Math::Vector4f &tint)
    {
        const auto quantize = [](f32 value) -> u32
        {
            return static_cast<u32>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xffu;
        };
        return quantize(tint.x) | (quantize(tint.y) << 8u) | (quantize(tint.z) << 16u) | (quantize(tint.w) << 24u);
    }

    u32 GetFoliageLayerLodCount(const FoliageLayerDesc &layer)
    {
        if (layer._lods.empty())
            return 1u;
        return std::clamp<u32>(static_cast<u32>(layer._lods.size()), 1u, kMaxFoliageLodsPerLayer);
    }

    FoliageLodDesc ResolveFoliageLayerLod(const FoliageLayerDesc &layer, u32 lod_index)
    {
        if (lod_index < layer._lods.size() && lod_index < kMaxFoliageLodsPerLayer)
            return layer._lods[lod_index];
        if (lod_index == 0u && layer._lods.empty())
        {
            FoliageLodDesc lod{};
            lod._mesh = layer._mesh;
            lod._material = layer._material;
            lod._submesh_index = layer._submesh_index;
            lod._screen_relative_transition = 0.0f;
            lod._max_distance = 0.0f;
            lod._cast_shadow = layer._cast_shadow;
            return lod;
        }
        return {};
    }

    void NormalizeFoliageLayerLods(FoliageLayerDesc &layer)
    {
        if (layer._lods.empty())
        {
            FoliageLodDesc lod{};
            lod._mesh = layer._mesh;
            lod._material = layer._material;
            lod._submesh_index = layer._submesh_index;
            lod._screen_relative_transition = 0.0f;
            lod._max_distance = 0.0f;
            lod._cast_shadow = layer._cast_shadow;
            layer._lods.push_back(std::move(lod));
        }
        if (layer._lods.size() > kMaxFoliageLodsPerLayer)
            layer._lods.resize(kMaxFoliageLodsPerLayer);
        const auto &lod0 = layer._lods.front();
        layer._mesh = lod0._mesh;
        layer._material = lod0._material;
        layer._submesh_index = lod0._submesh_index;
    }

    void ComputeFoliageInstanceWorldBounds(const AABB &local_box, const Render::FoliageInstanceData &instance,
                                           Math::Vector3f &bounds_min, Math::Vector3f &bounds_max)
    {
        const Math::Vector3f local_extent = local_box.Size() * 0.5f;
        const Math::Vector3f local_center = local_box.Center();
        const f32 horiz_radius = std::sqrt(local_extent.x * local_extent.x + local_extent.z * local_extent.z);
        const f32 vert_half = local_extent.y;
        const f32 max_xz_scale = std::max(std::abs(instance._scale.x), std::abs(instance._scale.z));
        const f32 abs_y_scale = std::abs(instance._scale.y);
        const Math::Vector3f center_ws = Math::Vector3f(instance._position) + Math::Vector3f(0.0f, local_center.y * instance._scale.y, 0.0f);
        // Conservative horizontal radius accounts for arbitrary yaw, tilt and wind sway margin.
        const f32 sway_margin = std::max(0.25f, vert_half * abs_y_scale * 0.35f);
        const Math::Vector3f half_ext(horiz_radius * max_xz_scale + sway_margin,
                                      vert_half * abs_y_scale + 0.1f,
                                      horiz_radius * max_xz_scale + sway_margin);
        bounds_min = Math::Min(bounds_min, center_ws - half_ext);
        bounds_max = Math::Max(bounds_max, center_ws + half_ext);
    }

    bool BuildFoliageChunks(FoliageComponent &component, const Vector<FoliagePlacementInput> &placements, f32 chunk_size, String *error)
    {
        if (!std::isfinite(chunk_size) || chunk_size <= 0.0f)
        {
            if (error)
                *error = "Foliage chunk size must be finite and positive";
            return false;
        }
        component._chunk_size = chunk_size;
        const u32 layer_count = static_cast<u32>(component._layers.size());
        if (placements.empty())
        {
            component._chunks.clear();
            component._instances.clear();
            component.MarkDirty();
            return true;
        }
        if (layer_count == 0u)
        {
            if (error)
                *error = "FoliageComponent has no layers for placements";
            return false;
        }

        Vector<AABB> layer_bounds(layer_count, AABB(Math::Vector3f(-0.5f, 0.0f, -0.5f), Math::Vector3f(0.5f, 1.0f, 0.5f)));
        for (u32 layer_index = 0u; layer_index < layer_count; ++layer_index)
        {
            const auto lod0 = ResolveFoliageLayerLod(component._layers[layer_index], 0u);
            const auto mesh = lod0._mesh.ResolveMutableSnapshot();
            if (mesh != nullptr && !mesh->BoundBox().empty())
            {
                const u16 bound_index = lod0._submesh_index + 1u < mesh->BoundBox().size()
                    ? static_cast<u16>(lod0._submesh_index + 1u)
                    : 0u;
                layer_bounds[layer_index] = mesh->GetBoundBox(bound_index);
            }
        }

        using ChunkKey = std::tuple<u32, i32, i32>;
        std::map<ChunkKey, Vector<u32>> grouped_indices;
        for (u32 index = 0u; index < static_cast<u32>(placements.size()); ++index)
        {
            const auto &p = placements[index];
            if (p._layer_index >= layer_count)
            {
                if (error)
                    *error = "Foliage placement layer index out of range";
                return false;
            }
            if (!std::isfinite(p._position.x) || !std::isfinite(p._position.y) || !std::isfinite(p._position.z) ||
                !std::isfinite(p._scale.x) || !std::isfinite(p._scale.y) || !std::isfinite(p._scale.z))
            {
                if (error)
                    *error = "Foliage placement has non-finite position or scale";
                return false;
            }
            const i32 cx = static_cast<i32>(std::floor(p._position.x / chunk_size));
            const i32 cz = static_cast<i32>(std::floor(p._position.z / chunk_size));
            grouped_indices[{p._layer_index, cx, cz}].push_back(index);
        }

        Vector<FoliageChunkDesc> new_chunks;
        Vector<Render::FoliageInstanceData> new_instances;
        new_chunks.reserve(grouped_indices.size());
        new_instances.reserve(placements.size());

        for (const auto &[key, indices] : grouped_indices)
        {
            const u32 layer_index = std::get<0>(key);
            const AABB &local_box = layer_bounds[layer_index];

            FoliageChunkDesc chunk{};
            chunk._layer_index = layer_index;
            chunk._instance_offset = static_cast<u32>(new_instances.size());
            chunk._instance_count = static_cast<u32>(indices.size());
            chunk._cell_x = std::get<1>(key);
            chunk._cell_z = std::get<2>(key);
            Math::Vector3f chunk_min(std::numeric_limits<f32>::max());
            Math::Vector3f chunk_max(std::numeric_limits<f32>::lowest());

            for (const u32 src_index : indices)
            {
                const auto &p = placements[src_index];
                Render::FoliageInstanceData inst{};
                inst._position = {p._position.x, p._position.y, p._position.z};
                inst._packed_rot_seed = PackFoliageRotationSeed(p._yaw_rad, p._tilt_rad, p._seed);
                inst._scale = {p._scale.x, p._scale.y, p._scale.z};
                inst._packed_tint = PackFoliageTint(p._tint);
                new_instances.push_back(inst);
                ComputeFoliageInstanceWorldBounds(local_box, inst, chunk_min, chunk_max);
            }
            chunk._bounds_min = chunk_min;
            chunk._bounds_max = chunk_max;
            new_chunks.push_back(chunk);
        }

        component._chunks = std::move(new_chunks);
        component._instances = std::move(new_instances);
        component.MarkDirty();
        return true;
    }
}
