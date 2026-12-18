#include "Terrain/TerrainScatter.h"
#include "Terrain/TerrainQuery.h"
#include "Framework/Math/Transform.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <set>

namespace Ailu
{
    namespace
    {
        constexpr f64 kPi = 3.14159265358979323846;
        constexpr u64 kFootprintBudget = 8ull * 1024ull * 1024ull;
        bool Fail(String *error, const char *message)
        {
            if (error)
                *error = message;
            return false;
        }
        bool Finite(f32 value) { return std::isfinite(value); }
        bool Finite(Math::Vector3f value) { return Finite(value.x) && Finite(value.y) && Finite(value.z); }
        u64 Mix(u64 value)
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30u)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27u)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31u);
        }
        f64 Random(u32 seed, u64 index, u32 stream)
        {
            return (Mix((u64(seed) << 32u) ^ Mix(index) ^ (u64(stream) * 0x9e3779b97f4a7c15ull)) >> 11u) * 0x1.0p-53;
        }
        void HashBytes(u64 &hash, const void *memory, size_t size)
        {
            const auto *bytes = static_cast<const u8 *>(memory);
            for (size_t index = 0u; index < size; ++index)
            {
                hash ^= bytes[index];
                hash *= 1099511628211ull;
            }
        }
        template<typename T> void HashValue(u64 &hash, const T &value) { HashBytes(hash, &value, sizeof(value)); }
        void RegionBounds(const TerrainData &data, const TerrainRegion &region, Math::Vector2f &minimum, Math::Vector2f &maximum)
        {
            minimum = {0.0f, 0.0f};
            maximum = data._size;
            if (region._kind == ETerrainRegion::kAll)
                return;
            if (region._kind == ETerrainRegion::kPolygon || region._kind == ETerrainRegion::kPolyline)
            {
                minimum = maximum = region._vertices.front();
                for (const auto point : region._vertices)
                {
                    minimum.x = std::min(minimum.x, point.x);
                    minimum.y = std::min(minimum.y, point.y);
                    maximum.x = std::max(maximum.x, point.x);
                    maximum.y = std::max(maximum.y, point.y);
                }
                const f32 border = region._falloff + (region._kind == ETerrainRegion::kPolyline ? region._width * 0.5f : 0.0f);
                minimum -= Math::Vector2f(border);
                maximum += Math::Vector2f(border);
            }
            else
            {
                f32 rx = region._radius, rz = rx;
                if (region._kind == ETerrainRegion::kRectangle)
                {
                    const f64 angle = region._rotation_degrees * kPi / 180.0;
                    const f64 c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
                    rx = static_cast<f32>((c * region._size.x + s * region._size.y) * 0.5);
                    rz = static_cast<f32>((s * region._size.x + c * region._size.y) * 0.5);
                }
                minimum = region._center - Math::Vector2f(rx + region._falloff, rz + region._falloff);
                maximum = region._center + Math::Vector2f(rx + region._falloff, rz + region._falloff);
            }
            minimum.x = std::clamp(minimum.x, 0.0f, data._size.x);
            minimum.y = std::clamp(minimum.y, 0.0f, data._size.y);
            maximum.x = std::clamp(maximum.x, 0.0f, data._size.x);
            maximum.y = std::clamp(maximum.y, 0.0f, data._size.y);
        }
        bool ValidParams(const TerrainData &data, const ScatterParams &params, String *error)
        {
            if (!ValidateTerrainData(data, error) || !ValidateTerrainRegion(params._region, error))
                return false;
            const u32 max_instance_limit = params._allow_large_batch ? 250000u : 256u;
            const u32 candidate_budget_limit = params._allow_large_batch ? 1000000u : 65536u;
            if (params._algorithm_version != kTerrainScatterVersion || params._recipe_id.empty() || params._recipe_id.size() > 96u ||
                params._sources.empty() || params._sources.size() > 16u || params._max_instances < 1u ||
                params._max_instances > max_instance_limit ||
                params._candidate_budget < 1u || params._candidate_budget > candidate_budget_limit || params._exclude_mask_guids.size() > 8u)
                return Fail(error, "Scatter version, recipe identity, source count or allocation budget is invalid");
            for (const auto character : params._recipe_id)
            {
                if (!((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                      (character >= '0' && character <= '9') || character == '_' || character == '-'))
                    return Fail(error, "Scatter recipe_id accepts ASCII letters, numbers, underscore and hyphen only");
            }
            for (const auto value : {params._density, params._min_distance, params._min_height, params._max_height, params._max_slope_deg,
                                    params._max_height_span, params._min_layer_weight, params._scale_min, params._scale_max, params._yaw_min_deg,
                                    params._yaw_max_deg, params._normal_align_strength})
            {
                if (!Finite(value))
                    return Fail(error, "Scatter parameters must be finite");
            }
            if (params._density < 0.0f || params._density > 1000.0f || params._min_distance < 0.0f || params._min_distance > 32768.0f ||
                params._min_height > params._max_height || params._min_height < -10000.0f || params._max_height > 10000.0f ||
                params._max_slope_deg < 0.0f || params._max_slope_deg > 90.0f || params._max_height_span < 0.0f ||
                params._min_layer_weight < 0.0f || params._min_layer_weight > 1.0f || params._scale_min < 0.001f ||
                params._scale_min > params._scale_max || params._scale_max > 1000.0f || params._yaw_min_deg > params._yaw_max_deg ||
                std::abs(params._yaw_min_deg) > 36000.0f || std::abs(params._yaw_max_deg) > 36000.0f ||
                params._normal_align_strength < 0.0f || params._normal_align_strength > 1.0f)
                return Fail(error, "Scatter finite parameters are outside supported bounds");
            f64 total_weight = 0.0;
            std::set<Guid> sources;
            for (const auto &source : params._sources)
            {
                if (source._prefab_guid.IsEmpty() || !source._prefab_guid.IsValid() || !sources.insert(source._prefab_guid).second ||
                    !Finite(source._weight) || source._weight <= 0.0f || source._weight > 1e6f || !Finite(source._bounds_min) ||
                    !Finite(source._bounds_max) || !Finite(source._placement_offset) || source._bounds_min.x >= source._bounds_max.x ||
                    source._bounds_min.y >= source._bounds_max.y || source._bounds_min.z >= source._bounds_max.z)
                    return Fail(error, "Scatter sources require unique Prefab GUIDs, positive weights and finite nonempty bounds");
                for (const auto value : {source._bounds_min.x, source._bounds_min.y, source._bounds_min.z, source._bounds_max.x,
                                        source._bounds_max.y, source._bounds_max.z, source._placement_offset.x,
                                        source._placement_offset.y, source._placement_offset.z})
                {
                    if (std::abs(value) > 32768.0f)
                        return Fail(error, "Scatter source bounds or placement offset exceed 32768m");
                }
                total_weight += source._weight;
            }
            if (!std::isfinite(total_weight) || total_weight <= 0.0)
                return Fail(error, "Scatter source weights are invalid");
            if (!params._include_mask_guid.IsEmpty() && !FindTerrainMask(data, params._include_mask_guid))
                return Fail(error, "Scatter include mask GUID is missing");
            for (const auto &guid : params._exclude_mask_guids)
            {
                if (!FindTerrainMask(data, guid))
                    return Fail(error, "Scatter exclude mask GUID is missing");
            }
            if (!params._layer_guid.IsEmpty() && std::none_of(data._layers.begin(), data._layers.end(),
                [&](const auto &layer) { return layer._guid == params._layer_guid; }))
                return Fail(error, "Scatter layer GUID is missing");
            return true;
        }
    }

    u64 ScatterPlacementsHash(const Vector<ScatterPlacement> &placements)
    {
        u64 hash = 1469598103934665603ull;
        HashValue(hash, kTerrainScatterVersion);
        HashValue(hash, static_cast<u64>(placements.size()));
        for (const auto &placement : placements)
        {
            HashValue(hash, placement._stable_id);
            const auto guid = placement._prefab_guid.ToString();
            HashBytes(hash, guid.data(), guid.size());
            for (const auto value : {placement._position.x, placement._position.y, placement._position.z, placement._rotation.x,
                                    placement._rotation.y, placement._rotation.z, placement._rotation.w, placement._scale.x,
                                    placement._scale.y, placement._scale.z})
                HashValue(hash, std::bit_cast<u32>(value));
        }
        return hash;
    }

    bool GenerateTerrainScatter(const TerrainData &data, Math::Vector3f translation, const ScatterParams &params, ScatterResult &output, String *error)
    {
        if (!Finite(translation) || !ValidParams(data, params, error))
            return false;
        Math::Vector2f minimum, maximum;
        RegionBounds(data, params._region, minimum, maximum);
        const f64 area = std::max(0.0, f64(maximum.x) - minimum.x) * std::max(0.0, f64(maximum.y) - minimum.y);
        const f64 estimate = std::ceil(area * params._density);
        if (!std::isfinite(estimate) || estimate > params._candidate_budget)
            return Fail(error, "Scatter candidate count ceil(clipped region AABB area * density) exceeds candidate_budget");
        ScatterResult result;
        result._candidate_count = static_cast<u64>(estimate);
        result._placements.reserve(params._max_instances);
        f64 total_weight = 0.0;
        for (const auto &source : params._sources)
            total_weight += source._weight;
        i32 layer_index = -1;
        for (u32 index = 0u; index < data._layers.size(); ++index)
        {
            if (data._layers[index]._guid == params._layer_guid)
                layer_index = static_cast<i32>(index);
        }
        u64 recipe_hash = 1469598103934665603ull;
        HashBytes(recipe_hash, params._recipe_id.data(), params._recipe_id.size());
        std::map<std::pair<i32, i32>, Vector<u32>> grid;
        for (u64 index = 0u; index < result._candidate_count; ++index)
        {
            ++result._visited_candidates;
            const Math::Vector2f point{static_cast<f32>(std::lerp(f64(minimum.x), f64(maximum.x), Random(params._seed, index, 0u))),
                                      static_cast<f32>(std::lerp(f64(minimum.y), f64(maximum.y), Random(params._seed, index, 1u)))};
            const f32 coverage = TerrainRegionCoverage(params._region, point);
            if (coverage <= 0.0f || Random(params._seed, index, 2u) >= coverage)
            {
                ++result._rejected["region"];
                continue;
            }
            TerrainSample sample;
            if (!SampleSurface(data, point, sample))
            {
                ++result._rejected["surface"];
                continue;
            }
            if (sample._position.y < params._min_height || sample._position.y > params._max_height || sample._slope_deg > params._max_slope_deg)
            {
                ++result._rejected["height_or_slope"];
                continue;
            }
            if (layer_index >= 0 && sample._weights[layer_index] < params._min_layer_weight)
            {
                ++result._rejected["layer"];
                continue;
            }
            if (!params._include_mask_guid.IsEmpty())
            {
                u8 value = 0u;
                if (!SampleTerrainMask(data, params._include_mask_guid, point, value) || value < params._min_mask_value)
                {
                    ++result._rejected["include_mask"];
                    continue;
                }
            }
            f64 choice = Random(params._seed, index, 3u) * total_weight;
            u32 source_index = static_cast<u32>(params._sources.size() - 1u);
            for (u32 source = 0u; source < params._sources.size(); ++source)
            {
                choice -= params._sources[source]._weight;
                if (choice < 0.0)
                {
                    source_index = source;
                    break;
                }
            }
            const auto &source = params._sources[source_index];
            const f32 scale = static_cast<f32>(std::lerp(f64(params._scale_min), f64(params._scale_max), Random(params._seed, index, 4u)));
            const f32 yaw = static_cast<f32>(std::lerp(f64(params._yaw_min_deg), f64(params._yaw_max_deg), Random(params._seed, index, 5u)));
            Math::Vector3f normal = Math::Vector3f::kUp;
            if (params._align_to_normal)
                normal = Math::Normalize(Math::Vector3f::kUp * (1.0f - params._normal_align_strength) + sample._normal * params._normal_align_strength);
            const auto align = Math::Quaternion::FromTo(Math::Vector3f::kUp, normal);
            auto rotation = align * Math::Quaternion::AngleAxis(yaw, normal); // Quaternion operator* applies the right operand after left.
            rotation.NormalizeQ();
            Math::Vector3f bounds_min(std::numeric_limits<f32>::max()), bounds_max(-std::numeric_limits<f32>::max());
            for (u32 corner = 0u; corner < 8u; ++corner)
            {
                const Math::Vector3f local{corner & 1u ? source._bounds_max.x : source._bounds_min.x,
                                          corner & 2u ? source._bounds_max.y : source._bounds_min.y,
                                          corner & 4u ? source._bounds_max.z : source._bounds_min.z};
                const auto transformed = rotation * (local * scale);
                for (u32 axis = 0u; axis < 3u; ++axis)
                {
                    bounds_min[axis] = std::min(bounds_min[axis], transformed[axis]);
                    bounds_max[axis] = std::max(bounds_max[axis], transformed[axis]);
                }
            }
            const Math::Vector3f local_position{point.x + source._placement_offset.x,
                sample._position.y - bounds_min.y + source._placement_offset.y, point.y + source._placement_offset.z};
            const Math::Vector2f footprint_min{local_position.x + bounds_min.x, local_position.z + bounds_min.z};
            const Math::Vector2f footprint_max{local_position.x + bounds_max.x, local_position.z + bounds_max.z};
            TerrainFootprintResult footprint;
            if (!AnalyzeTerrainFootprint(data, footprint_min, footprint_max, footprint))
            {
                ++result._rejected["footprint_outside"];
                continue;
            }
            if (footprint._cell_count > kFootprintBudget - result._footprint_cells)
                return Fail(error, "Scatter aggregate conservative footprint work exceeds 8Mi cells");
            result._footprint_cells += footprint._cell_count;
            if (footprint._max_slope_deg > params._max_slope_deg || footprint._min_height < params._min_height ||
                footprint._max_height > params._max_height || footprint._max_height - footprint._min_height > params._max_height_span)
            {
                ++result._rejected["footprint_height_or_slope"];
                continue;
            }
            const f64 cell_dx = f64(data._size.x) / data._weight_resolution.x, cell_dz = f64(data._size.y) / data._weight_resolution.y;
            const auto first_cell = [](f64 coordinate, f64 spacing, u32 count)
            {
                return static_cast<u32>(std::clamp(std::ceil(coordinate / spacing) - 1.0, 0.0, f64(count - 1u)));
            };
            const auto last_cell = [](f64 coordinate, f64 spacing, u32 count)
            {
                return static_cast<u32>(std::clamp(std::floor(coordinate / spacing), 0.0, f64(count - 1u)));
            };
            const u32 min_x = first_cell(footprint_min.x, cell_dx, data._weight_resolution.x);
            const u32 min_z = first_cell(footprint_min.y, cell_dz, data._weight_resolution.y);
            const u32 max_x = last_cell(footprint_max.x, cell_dx, data._weight_resolution.x);
            const u32 max_z = last_cell(footprint_max.y, cell_dz, data._weight_resolution.y);
            const auto *include_mask = params._include_mask_guid.IsEmpty() ? nullptr : FindTerrainMask(data, params._include_mask_guid);
            bool material_rejected = false;
            for (u32 z = min_z; z <= max_z; ++z)
            {
                for (u32 x = min_x; x <= max_x; ++x)
                {
                    const size_t cell_index = size_t(z) * data._weight_resolution.x + x;
                    if ((layer_index >= 0 && data._weights[cell_index * 4u + layer_index] / 255.0f < params._min_layer_weight) ||
                        (include_mask && include_mask->_values[cell_index] < params._min_mask_value))
                        material_rejected = true;
                }
            }
            if (material_rejected)
            {
                ++result._rejected["footprint_layer_or_include_mask"];
                continue;
            }
            bool forbidden = false;
            for (u32 mask_index = 0u; mask_index < data._masks.size(); ++mask_index)
            {
                const auto &mask = data._masks[mask_index];
                const bool excluded = mask._protected || std::find(params._exclude_mask_guids.begin(), params._exclude_mask_guids.end(),
                    mask._guid) != params._exclude_mask_guids.end();
                if (excluded && footprint._mask_max[mask_index] != 0u)
                    forbidden = true;
            }
            if (forbidden)
            {
                ++result._rejected["footprint_mask"];
                continue;
            }
            bool spacing_conflict = false;
            const auto cell = [&](f32 value) { return static_cast<i32>(std::floor(value / std::max(0.001f, params._min_distance))); };
            const std::pair<i32, i32> bucket{cell(local_position.x), cell(local_position.z)};
            if (params._min_distance > 0.0f)
            {
                for (i32 z = -1; z <= 1; ++z)
                {
                    for (i32 x = -1; x <= 1; ++x)
                    {
                        const auto it = grid.find({bucket.first + x, bucket.second + z});
                        if (it == grid.end())
                            continue;
                        for (const auto previous : it->second)
                        {
                            const auto &position = result._placements[previous]._position;
                            if (std::hypot(f64(position.x - translation.x) - local_position.x,
                                           f64(position.z - translation.z) - local_position.z) < params._min_distance)
                                spacing_conflict = true;
                        }
                    }
                }
            }
            for (const auto &previous : result._placements)
            {
                if (footprint_min.x < previous._footprint_max.x && footprint_max.x > previous._footprint_min.x &&
                    footprint_min.y < previous._footprint_max.y && footprint_max.y > previous._footprint_min.y)
                    spacing_conflict = true;
            }
            if (spacing_conflict)
            {
                ++result._rejected["spacing_or_bounds_overlap"];
                continue;
            }
            ScatterPlacement placement;
            placement._position = local_position + translation;
            placement._rotation = rotation;
            placement._scale = Math::Vector3f(scale);
            placement._prefab_guid = source._prefab_guid;
            placement._stable_id = Mix(recipe_hash ^ Mix(index));
            placement._source_index = source_index;
            placement._footprint_min = footprint_min;
            placement._footprint_max = footprint_max;
            grid[bucket].emplace_back(static_cast<u32>(result._placements.size()));
            result._placements.emplace_back(placement);
            result._occupied_area_m2 += f64(footprint_max.x - footprint_min.x) * (footprint_max.y - footprint_min.y);
            if (result._placements.size() == params._max_instances)
            {
                result._cap_reached = true;
                break;
            }
        }
        result._placement_hash = ScatterPlacementsHash(result._placements);
        output = std::move(result);
        return true;
    }
}
