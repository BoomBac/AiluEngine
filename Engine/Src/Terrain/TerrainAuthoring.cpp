#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainQuery.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        constexpr f64 kPi = 3.14159265358979323846;
        constexpr u64 kMaxRecipeBytes = 32ull * 1024ull * 1024ull;
        bool Fail(String *error, const char *message)
        {
            if (error)
                *error = message;
            return false;
        }
        bool Finite(f32 value) { return std::isfinite(value); }
        bool Finite(Math::Vector2f value) { return Finite(value.x) && Finite(value.y); }
        f64 Cross(Math::Vector2f a, Math::Vector2f b, Math::Vector2f c)
        {
            return (f64(b.x) - a.x) * (f64(c.y) - a.y) - (f64(b.y) - a.y) * (f64(c.x) - a.x);
        }
        f64 Distance(Math::Vector2f a, Math::Vector2f b)
        {
            return std::hypot(f64(a.x) - b.x, f64(a.y) - b.y);
        }
        f64 SegmentDistance(Math::Vector2f p, Math::Vector2f a, Math::Vector2f b)
        {
            const f64 dx = f64(b.x) - a.x, dz = f64(b.y) - a.y;
            const f64 length_squared = dx * dx + dz * dz;
            const f64 t = length_squared > 0.0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dz) / length_squared, 0.0, 1.0) : 0.0;
            return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dz);
        }
        bool SegmentsIntersect(Math::Vector2f a, Math::Vector2f b, Math::Vector2f c, Math::Vector2f d)
        {
            const f64 ac = Cross(a, b, c), ad = Cross(a, b, d), ca = Cross(c, d, a), cb = Cross(c, d, b);
            if (((ac > 0.0 && ad < 0.0) || (ac < 0.0 && ad > 0.0)) && ((ca > 0.0 && cb < 0.0) || (ca < 0.0 && cb > 0.0)))
                return true;
            return (ac == 0.0 && SegmentDistance(c, a, b) == 0.0) || (ad == 0.0 && SegmentDistance(d, a, b) == 0.0) ||
                   (ca == 0.0 && SegmentDistance(a, c, d) == 0.0) || (cb == 0.0 && SegmentDistance(b, c, d) == 0.0);
        }
        Math::Vector2f Local(Math::Vector2f point, Math::Vector2f center, f32 degrees)
        {
            const f64 angle = degrees * kPi / 180.0, c = std::cos(angle), s = std::sin(angle);
            const f64 x = f64(point.x) - center.x, z = f64(point.y) - center.y;
            return {static_cast<f32>(c * x + s * z), static_cast<f32>(-s * x + c * z)};
        }
        f64 Smooth(f64 value)
        {
            value = std::clamp(value, 0.0, 1.0);
            return value * value * (3.0 - 2.0 * value);
        }
        void HashBytes(u64 &hash, const void *memory, size_t bytes)
        {
            const auto *data = static_cast<const u8 *>(memory);
            for (size_t index = 0; index < bytes; ++index)
            {
                hash ^= data[index];
                hash *= 1099511628211ull;
            }
        }
        template<typename T> void HashValue(u64 &hash, const T &value) { HashBytes(hash, &value, sizeof(value)); }
        void HashString(u64 &hash, const String &value)
        {
            HashValue(hash, static_cast<u64>(value.size()));
            HashBytes(hash, value.data(), value.size());
        }
        void Include(TerrainEditRect &rect, u32 x, u32 z)
        {
            if (rect.Empty())
                rect = {{x, z}, {x + 1u, z + 1u}};
            else
            {
                rect._minimum.x = std::min(rect._minimum.x, x);
                rect._minimum.y = std::min(rect._minimum.y, z);
                rect._maximum.x = std::max(rect._maximum.x, x + 1u);
                rect._maximum.y = std::max(rect._maximum.y, z + 1u);
            }
        }
        struct PathNearest
        {
            f64 _distance = std::numeric_limits<f64>::infinity();
            u32 _segment = 0u;
            f64 _t = 0.0;
        };
        PathNearest NearestPath(const TerrainRegion &path, Math::Vector2f point)
        {
            PathNearest nearest;
            for (u32 segment = 0u; segment + 1u < path._vertices.size(); ++segment)
            {
                const auto a = path._vertices[segment], b = path._vertices[segment + 1u];
                const f64 outside_x = std::max(0.0, std::max(std::min(f64(a.x), f64(b.x)) - point.x, point.x - std::max(f64(a.x), f64(b.x))));
                const f64 outside_z = std::max(0.0, std::max(std::min(f64(a.y), f64(b.y)) - point.y, point.y - std::max(f64(a.y), f64(b.y))));
                if (std::hypot(outside_x, outside_z) >= nearest._distance)
                    continue;
                const f64 dx = f64(b.x) - a.x, dz = f64(b.y) - a.y, length_squared = dx * dx + dz * dz;
                const f64 t = std::clamp(((point.x - a.x) * dx + (point.y - a.y) * dz) / length_squared, 0.0, 1.0);
                const f64 distance = std::hypot(point.x - a.x - t * dx, point.y - a.y - t * dz);
                if (distance < nearest._distance)
                {
                    nearest = {distance, segment, t};
                }
            }
            return nearest;
        }
        struct Bounds
        {
            f64 _min_x = 0.0, _min_z = 0.0, _max_x = 0.0, _max_z = 0.0;
        };
        Bounds RegionBounds(const TerrainRegion &region, const TerrainData &data)
        {
            if (region._kind == ETerrainRegion::kAll)
                return {0.0, 0.0, data._size.x, data._size.y};
            Bounds bounds;
            if (region._kind == ETerrainRegion::kPolygon || region._kind == ETerrainRegion::kPolyline)
            {
                bounds = {region._vertices[0].x, region._vertices[0].y, region._vertices[0].x, region._vertices[0].y};
                for (const auto p : region._vertices)
                {
                    bounds._min_x = std::min(bounds._min_x, f64(p.x));
                    bounds._min_z = std::min(bounds._min_z, f64(p.y));
                    bounds._max_x = std::max(bounds._max_x, f64(p.x));
                    bounds._max_z = std::max(bounds._max_z, f64(p.y));
                }
            }
            else
            {
                f64 rx = region._radius, rz = rx;
                if (region._kind == ETerrainRegion::kRectangle)
                {
                    const f64 angle = region._rotation_degrees * kPi / 180.0, c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
                    rx = 0.5 * (c * region._size.x + s * region._size.y);
                    rz = 0.5 * (s * region._size.x + c * region._size.y);
                }
                bounds = {region._center.x - rx, region._center.y - rz, region._center.x + rx, region._center.y + rz};
            }
            const f64 extent = region._falloff + (region._kind == ETerrainRegion::kPolyline ? region._width * 0.5 : 0.0);
            bounds._min_x -= extent;
            bounds._min_z -= extent;
            bounds._max_x += extent;
            bounds._max_z += extent;
            return bounds;
        }
        TerrainEditRect GridBounds(const TerrainRegion &region, const TerrainData &data, bool weights)
        {
            if ((region._kind == ETerrainRegion::kRectangle && (region._size.x == 0.0f || region._size.y == 0.0f)) ||
                (region._kind == ETerrainRegion::kCircle && region._radius == 0.0f))
                return {};
            const auto bounds = RegionBounds(region, data);
            if (bounds._max_x < 0.0 || bounds._max_z < 0.0 || bounds._min_x > data._size.x || bounds._min_z > data._size.y)
                return {};
            const auto resolution = weights ? data._weight_resolution : data._height_resolution;
            const f64 dx = data._size.x / f64(weights ? resolution.x : resolution.x - 1u);
            const f64 dz = data._size.y / f64(weights ? resolution.y : resolution.y - 1u);
            const f64 offset = weights ? 0.5 : 0.0;
            const auto first = [](f64 v, u32 count) { return static_cast<u32>(std::clamp(std::ceil(v), 0.0, f64(count))); };
            const auto last = [](f64 v, u32 count) { return static_cast<u32>(std::clamp(std::floor(v) + 1.0, 0.0, f64(count))); };
            return {{first(bounds._min_x / dx - offset, resolution.x), first(bounds._min_z / dz - offset, resolution.y)},
                    {last(bounds._max_x / dx - offset, resolution.x), last(bounds._max_z / dz - offset, resolution.y)}};
        }
        i32 LayerIndex(const TerrainData &data, const Guid &guid)
        {
            for (u32 index = 0u; index < data._layers.size(); ++index)
            {
                if (data._layers[index]._guid == guid)
                    return static_cast<i32>(index);
            }
            return -1;
        }
        bool ValidateOperation(const TerrainOperation &op, const TerrainData &data, String *error)
        {
            if (!op._id.IsValid() || op._id.ToString().size() > 64u || op._layer.ToString().size() > 64u ||
                op._algorithm_version != kTerrainAuthoringVersion || static_cast<u32>(op._kind) > 10u ||
                !ValidateTerrainRegion(op._region, error) || !Finite(op._strength) || op._strength < 0.0f || op._strength > 1.0f)
                return Fail(error, "Invalid terrain operation ID, version, region or strength");
            for (const f32 value : {op._height, op._smooth_radius, op._amplitude, op._wavelength, op._lacunarity, op._persistence})
            {
                if (!Finite(value))
                    return Fail(error, "Terrain operation has a non-finite parameter");
            }
            if (!Finite(op._noise_offset) || std::abs(op._noise_offset.x) > 1e6f || std::abs(op._noise_offset.y) > 1e6f ||
                op._smooth_radius < 0.0f || op._smooth_radius > 256.0f || op._smooth_iterations < 1u || op._smooth_iterations > 8u ||
                op._octaves < 1u || op._octaves > 8u || op._wavelength < 0.01f || op._wavelength > 1e6f ||
                op._lacunarity < 1.0f || op._lacunarity > 4.0f || op._persistence < 0.0f || op._persistence > 1.0f ||
                std::abs(op._amplitude) > 10000.0f || std::abs(op._height) > 20000.0f)
                return Fail(error, "Terrain operation parameter is outside bounded v1 ranges");
            if (!Finite(op._depth) || op._depth < 0.0f || op._depth > 20000.0f || op._profile.size() > 256u ||
                (!op._profile.empty() && op._profile.size() != op._region._vertices.size()))
                return Fail(error, "Invalid spline depth or profile length");
            for (const auto height : op._profile)
            {
                if (!Finite(height) || std::abs(height) > 10000.0f)
                    return Fail(error, "Invalid spline profile elevation");
            }
            if ((op._kind == ETerrainOperation::kCarveSpline || op._kind == ETerrainOperation::kFlattenSpline) &&
                op._region._kind != ETerrainRegion::kPolyline)
                return Fail(error, "Spline operation requires a polyline region");
            if (op._kind == ETerrainOperation::kGenerateMask && (!IsCanonicalTerrainMaskGuid(op._mask) ||
                op._mask_name.empty() || op._mask_name.size() > 128u || op._mask_name.find('\0') != String::npos || static_cast<u32>(op._mask_blend) > 2u))
                return Fail(error, "Invalid mask identity, name or blend");
            if (op._kind == ETerrainOperation::kPaintLayer && LayerIndex(data, op._layer) < 0)
                return Fail(error, "Paint layer GUID does not exist");
            if (op._rules.size() > 64u)
                return Fail(error, "Terrain rule count exceeds 64");
            for (const auto &rule : op._rules)
            {
                if (LayerIndex(data, rule._layer) < 0 || !Finite(rule._min_height) || !Finite(rule._max_height) || !Finite(rule._height_feather) ||
                    !Finite(rule._min_slope) || !Finite(rule._max_slope) || !Finite(rule._slope_feather) || rule._min_height > rule._max_height ||
                    rule._min_slope < 0.0f || rule._max_slope > 90.0f || rule._min_slope > rule._max_slope ||
                    rule._height_feather < 0.0f || rule._slope_feather < 0.0f || rule._min_mask == 0u ||
                    (!rule._mask_include.IsEmpty() && !IsCanonicalTerrainMaskGuid(rule._mask_include)) ||
                    (!rule._mask_exclude.IsEmpty() && !IsCanonicalTerrainMaskGuid(rule._mask_exclude)))
                    return Fail(error, "Invalid terrain material rule");
            }
            if (!Finite(op._stamp._center) || !Finite(op._stamp._size) || !Finite(op._stamp._rotation_degrees) ||
                !Finite(op._stamp._height_scale) || !Finite(op._stamp._height_offset) || static_cast<u32>(op._stamp._blend) > 1u ||
                op._stamp._source_reference.size() > 32768u || op._stamp._heights.size() > 1025u * 1025u)
                return Fail(error, "Invalid finite or bounded stamp parameters");
            for (const f32 height : op._stamp._heights)
            {
                if (!Finite(height) || std::abs(height) > 10000.0f)
                    return Fail(error, "Invalid stamp height");
            }
            if (op._kind == ETerrainOperation::kStamp)
            {
                const auto &stamp = op._stamp;
                const u64 count = u64(stamp._resolution.x) * stamp._resolution.y;
                if (stamp._resolution.x < 2u || stamp._resolution.y < 2u || count > 1025ull * 1025ull || stamp._heights.size() != count ||
                    !Finite(stamp._center) || !Finite(stamp._size) || stamp._size.x <= 0.0f || stamp._size.y <= 0.0f ||
                    !Finite(stamp._rotation_degrees) || !Finite(stamp._height_scale) || !Finite(stamp._height_offset) ||
                    static_cast<u32>(stamp._blend) > 1u || stamp._content_hash == 0u || stamp._content_hash != TerrainStampHash(stamp))
                    return Fail(error, "Stamp input missing, changed, oversized or invalid");
                for (const auto value : stamp._heights)
                {
                    if (!Finite(value) || std::abs(value) > 10000.0f)
                        return Fail(error, "Stamp input is outside terrain height limits");
                }
            }
            return true;
        }
        u32 NoiseHash(i64 x, i64 z, u32 seed)
        {
            u64 h = static_cast<u64>(x) * 0x9e3779b185ebca87ull ^ static_cast<u64>(z) * 0xc2b2ae3d27d4eb4full ^ seed;
            h ^= h >> 30u;
            h *= 0xbf58476d1ce4e5b9ull;
            h ^= h >> 27u;
            h *= 0x94d049bb133111ebull;
            return static_cast<u32>(h ^ (h >> 31u));
        }
        f64 ValueNoise(f64 x, f64 z, u32 seed)
        {
            const i64 ix = static_cast<i64>(std::floor(x)), iz = static_cast<i64>(std::floor(z));
            const f64 tx = Smooth(x - ix), tz = Smooth(z - iz);
            const auto value = [&](i64 vx, i64 vz) { return NoiseHash(vx, vz, seed) / 4294967295.0 * 2.0 - 1.0; };
            return std::lerp(std::lerp(value(ix, iz), value(ix + 1, iz), tx), std::lerp(value(ix, iz + 1), value(ix + 1, iz + 1), tx), tz);
        }
        f32 Noise(const TerrainOperation &op, Math::Vector2f position)
        {
            f64 sum = 0.0, amplitudes = 0.0, amplitude = 1.0, frequency = 1.0 / op._wavelength;
            for (u32 octave = 0u; octave < op._octaves; ++octave)
            {
                sum += amplitude * ValueNoise((position.x + op._noise_offset.x) * frequency, (position.y + op._noise_offset.y) * frequency,
                                              op._seed + octave * 0x9e3779b9u);
                amplitudes += amplitude;
                amplitude *= op._persistence;
                frequency *= op._lacunarity;
            }
            return static_cast<f32>(sum / amplitudes);
        }
        f32 IntervalMask(f32 value, f32 minimum, f32 maximum, f32 feather)
        {
            if (value >= minimum && value <= maximum)
                return 1.0f;
            if (feather == 0.0f)
                return 0.0f;
            const f32 distance = value < minimum ? minimum - value : value - maximum;
            return static_cast<f32>(1.0 - Smooth(distance / feather));
        }
        bool StampHeight(const TerrainStamp &stamp, Math::Vector2f position, f32 &height)
        {
            const auto p = Local(position, stamp._center, stamp._rotation_degrees);
            const f64 u = p.x / stamp._size.x + 0.5, v = p.y / stamp._size.y + 0.5;
            if (u < 0.0 || v < 0.0 || u > 1.0 || v > 1.0)
                return false;
            const f64 x = u * (stamp._resolution.x - 1u), z = v * (stamp._resolution.y - 1u);
            const u32 ix = static_cast<u32>(x), iz = static_cast<u32>(z);
            const u32 jx = std::min(ix + 1u, stamp._resolution.x - 1u), jz = std::min(iz + 1u, stamp._resolution.y - 1u);
            const auto sample = [&](u32 sx, u32 sz) { return stamp._heights[sz * stamp._resolution.x + sx]; };
            height = static_cast<f32>(std::lerp(std::lerp(f64(sample(ix, iz)), f64(sample(jx, iz)), x - ix),
                                               std::lerp(f64(sample(ix, jz)), f64(sample(jx, jz)), x - ix), z - iz));
            height = height * stamp._height_scale + stamp._height_offset;
            return true;
        }
        // Each iteration freezes its whole input; horizontal intermediates include the vertical halo, writes stay inside ROI.
        void SmoothHeight(TerrainData &data, const TerrainOperation &op, const TerrainEditRect &rect)
        {
            const u32 width = data._height_resolution.x, height = data._height_resolution.y;
            const u32 rx = std::min(width - 1u, static_cast<u32>(std::ceil(op._smooth_radius * (width - 1u) / data._size.x)));
            const u32 rz = std::min(height - 1u, static_cast<u32>(std::ceil(op._smooth_radius * (height - 1u) / data._size.y)));
            const u32 z_begin = rect._minimum.y > rz ? rect._minimum.y - rz : 0u;
            const u32 z_end = std::min(height, rect._maximum.y + rz);
            const u32 roi_width = rect._maximum.x - rect._minimum.x;
            Vector<f64> horizontal(size_t(z_end - z_begin) * roi_width);
            for (u32 iteration = 0u; iteration < op._smooth_iterations; ++iteration)
            {
                const auto frozen = data._heights;
                for (u32 z = z_begin; z < z_end; ++z)
                {
                    f64 sum = 0.0;
                    const i64 first_x = rect._minimum.x;
                    for (i64 x = first_x - rx; x <= first_x + rx; ++x)
                        sum += frozen[size_t(z) * width + static_cast<size_t>(std::clamp(x, i64(0), i64(width - 1u)))];
                    for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                    {
                        horizontal[size_t(z - z_begin) * roi_width + x - rect._minimum.x] = sum / (2ull * rx + 1ull);
                        sum -= frozen[size_t(z) * width + static_cast<size_t>(std::clamp(i64(x) - rx, i64(0), i64(width - 1u)))];
                        sum += frozen[size_t(z) * width + static_cast<size_t>(std::clamp(i64(x) + rx + 1, i64(0), i64(width - 1u)))];
                    }
                }
                for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                {
                    f64 sum = 0.0;
                    const auto sample = [&](i64 z)
                    {
                        const u32 sz = static_cast<u32>(std::clamp(z, i64(0), i64(height - 1u)));
                        return horizontal[size_t(sz - z_begin) * roi_width + x - rect._minimum.x];
                    };
                    for (i64 z = i64(rect._minimum.y) - rz; z <= i64(rect._minimum.y) + rz; ++z)
                        sum += sample(z);
                    for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
                    {
                        const Math::Vector2f p{x * data._size.x / (width - 1u), z * data._size.y / (height - 1u)};
                        const f32 w = TerrainRegionCoverage(op._region, p) * op._strength;
                        data._heights[size_t(z) * width + x] = static_cast<f32>(std::lerp(f64(frozen[size_t(z) * width + x]),
                                                                                                     sum / (2ull * rz + 1ull), f64(w)));
                        if (z + 1u < rect._maximum.y)
                        {
                            sum -= sample(i64(z) - rz);
                            sum += sample(i64(z) + rz + 1);
                        }
                    }
                }
            }
        }
    }

    bool ValidateTerrainProtectedChanges(const TerrainData &before, const TerrainData &after, bool allow_protected, String *error)
    {
        if (allow_protected)
            return true;
        if (!ValidateTerrainData(before, error) || !ValidateTerrainData(after, error))
            return false;
        for (const auto &mask : before._masks)
        {
            if (!mask._protected)
                continue;
            const auto *next = FindTerrainMask(after, mask._guid);
            if (!next || !next->_protected || next->_name != mask._name)
            {
                if (error)
                    *error = "protected_mask:" + mask._guid.ToString() + " metadata removal/downgrade requires destructive authorization";
                return false;
            }
            if (before._height_resolution != after._height_resolution || before._weight_resolution != after._weight_resolution ||
                before._size != after._size || mask._values.size() != size_t(before._weight_resolution.x) * before._weight_resolution.y)
            {
                if (error)
                    *error = "protected_mask:" + mask._guid.ToString() + " layout replacement requires destructive authorization";
                return false;
            }
            u64 conflicts = 0u;
            u32 min_x = before._weight_resolution.x, min_z = before._weight_resolution.y, max_x = 0u, max_z = 0u;
            for (u32 z = 0u; z < before._weight_resolution.y; ++z)
            {
                for (u32 x = 0u; x < before._weight_resolution.x; ++x)
                {
                    const size_t cell = size_t(z) * before._weight_resolution.x + x;
                    if (mask._values[cell] == 0u)
                        continue;
                    const size_t sample = size_t(z) * before._height_resolution.x + x;
                    bool changed = false;
                    for (const size_t index : {sample, sample + 1u, sample + before._height_resolution.x, sample + before._height_resolution.x + 1u})
                        changed = changed || std::bit_cast<u32>(before._heights[index]) != std::bit_cast<u32>(after._heights[index]);
                    for (u32 layer = 0u; layer < 4u; ++layer)
                        changed = changed || before._weights[cell * 4u + layer] != after._weights[cell * 4u + layer];
                    for (const auto &old_mask : before._masks)
                    {
                        const auto *new_mask = FindTerrainMask(after, old_mask._guid);
                        changed = changed || !new_mask || old_mask._values[cell] != new_mask->_values[cell];
                    }
                    for (const auto &new_mask : after._masks)
                    {
                        if (!FindTerrainMask(before, new_mask._guid) && new_mask._values[cell] != 0u)
                            changed = true;
                    }
                    if (changed)
                    {
                        ++conflicts;
                        min_x = std::min(min_x, x); min_z = std::min(min_z, z);
                        max_x = std::max(max_x, x); max_z = std::max(max_z, z);
                    }
                }
            }
            if (conflicts != 0u)
            {
                if (error)
                    *error = "protected_mask:" + mask._guid.ToString() + " conflict_cells:" + std::to_string(conflicts) + " cell_bounds:[" +
                             std::to_string(min_x) + "," + std::to_string(min_z) + "," + std::to_string(max_x + 1u) + "," +
                             std::to_string(max_z + 1u) + "]";
                return false;
            }
        }
        return true;
    }

    bool ValidateTerrainRegion(const TerrainRegion &region, String *error)
    {
        if (static_cast<u32>(region._kind) > 4u || !Finite(region._center) || !Finite(region._size) || !Finite(region._radius) ||
            !Finite(region._rotation_degrees) || !Finite(region._falloff) || region._radius < 0.0f || region._size.x < 0.0f ||
            region._size.y < 0.0f || !Finite(region._width) || region._width <= 0.0f || region._width > 32768.0f || region._falloff < 0.0f ||
            region._falloff > 32768.0f || region._vertices.size() > 256u)
            return Fail(error, "Invalid terrain region parameter");
        for (const auto vertex : region._vertices)
        {
            if (!Finite(vertex))
                return Fail(error, "Terrain region contains a non-finite vertex");
        }
        if (region._kind == ETerrainRegion::kPolyline)
        {
            if (region._vertices.size() < 2u)
                return Fail(error, "Polyline needs at least two points");
            for (size_t i = 0u; i + 1u < region._vertices.size(); ++i)
            {
                const auto a = region._vertices[i], b = region._vertices[i + 1u];
                if (Distance(a, b) < 1e-5)
                    return Fail(error, "Polyline has a zero-length segment");
                if (i + 2u < region._vertices.size())
                {
                    const auto c = region._vertices[i + 2u];
                    if (Cross(a, b, c) == 0.0 &&
                        (f64(a.x) - b.x) * (f64(c.x) - b.x) + (f64(a.y) - b.y) * (f64(c.y) - b.y) > 0.0)
                        return Fail(error, "Polyline has overlapping adjacent segments");
                }
                for (size_t j = i + 2u; j + 1u < region._vertices.size(); ++j)
                {
                    if (SegmentsIntersect(a, b, region._vertices[j], region._vertices[j + 1u]))
                        return Fail(error, "Polyline self-intersection is unsupported");
                }
            }
            return true;
        }
        if (region._kind != ETerrainRegion::kPolygon)
            return true;
        if (region._vertices.size() < 3u)
            return Fail(error, "Terrain polygon needs at least three vertices");
        f64 area = 0.0;
        const size_t count = region._vertices.size();
        for (size_t i = 0u; i < count; ++i)
        {
            const auto a = region._vertices[i], b = region._vertices[(i + 1u) % count];
            if (!Finite(a) || Distance(a, b) == 0.0)
                return Fail(error, "Terrain polygon has invalid or repeated vertices");
            const auto c = region._vertices[(i + 2u) % count];
            if (Cross(a, b, c) == 0.0 &&
                (f64(a.x) - b.x) * (f64(c.x) - b.x) + (f64(a.y) - b.y) * (f64(c.y) - b.y) > 0.0)
                return Fail(error, "Terrain polygon has overlapping adjacent edges");
            area += f64(a.x) * b.y - f64(a.y) * b.x;
            for (size_t j = i + 1u; j < count; ++j)
            {
                if (j == i + 1u || (i == 0u && j + 1u == count))
                    continue;
                if (SegmentsIntersect(a, b, region._vertices[j], region._vertices[(j + 1u) % count]))
                    return Fail(error, "Terrain polygon self-intersects");
            }
        }
        return area != 0.0 || Fail(error, "Terrain polygon has zero area");
    }

    f32 TerrainRegionCoverage(const TerrainRegion &region, Math::Vector2f position)
    {
        if (!Finite(position))
            return 0.0f;
        if (region._kind == ETerrainRegion::kAll)
            return 1.0f;
        f64 distance = 0.0;
        if (region._kind == ETerrainRegion::kPolyline)
            distance = std::max(0.0, NearestPath(region, position)._distance - region._width * 0.5);
        else if (region._kind == ETerrainRegion::kCircle)
            distance = std::max(0.0, Distance(position, region._center) - region._radius);
        else if (region._kind == ETerrainRegion::kRectangle)
        {
            const auto p = Local(position, region._center, region._rotation_degrees);
            distance = std::hypot(std::max(0.0, std::abs(f64(p.x)) - region._size.x * 0.5),
                                  std::max(0.0, std::abs(f64(p.y)) - region._size.y * 0.5));
        }
        else if (region._kind == ETerrainRegion::kPolygon && region._vertices.size() >= 3u && region._vertices.size() <= 256u)
        {
            bool inside = false;
            distance = std::numeric_limits<f64>::infinity();
            for (size_t i = 0u, j = region._vertices.size() - 1u; i < region._vertices.size(); j = i++)
            {
                const auto a = region._vertices[i], b = region._vertices[j];
                distance = std::min(distance, SegmentDistance(position, a, b));
                if ((a.y > position.y) != (b.y > position.y) &&
                    position.x < (f64(b.x) - a.x) * (position.y - a.y) / (f64(b.y) - a.y) + a.x)
                    inside = !inside;
            }
            if (inside)
                distance = 0.0;
        }
        else
            return 0.0f;
        if (distance == 0.0)
            return 1.0f;
        return region._falloff > 0.0f ? static_cast<f32>(1.0 - Smooth(distance / region._falloff)) : 0.0f;
    }

    u64 TerrainStampHash(const TerrainStamp &stamp)
    {
        u64 hash = 14695981039346656037ull;
        HashValue(hash, stamp._resolution.x);
        HashValue(hash, stamp._resolution.y);
        for (const auto height : stamp._heights)
            HashValue(hash, height);
        return hash;
    }

    u64 TerrainContentHash(const TerrainData &data)
    {
        u64 hash = 14695981039346656037ull;
        HashValue(hash, data._size.x);
        HashValue(hash, data._size.y);
        HashValue(hash, data._height_resolution.x);
        HashValue(hash, data._height_resolution.y);
        HashValue(hash, data._weight_resolution.x);
        HashValue(hash, data._weight_resolution.y);
        HashValue(hash, static_cast<u32>(data._layers.size()));
        for (const auto &layer : data._layers)
        {
            HashString(hash, layer._guid.ToString());
            HashString(hash, layer._name);
            HashString(hash, layer._albedo.ToString());
            HashString(hash, layer._normal.ToString());
            HashString(hash, layer._mask.ToString());
            HashValue(hash, layer._tile_size);
            HashValue(hash, layer._roughness);
            HashValue(hash, layer._normal_strength);
        }
        HashBytes(hash, data._heights.data(), data._heights.size() * sizeof(f32));
        HashBytes(hash, data._weights.data(), data._weights.size());
        if (!data._masks.empty()) // Preserve every v1 maskless content identity.
        {
            HashValue(hash, static_cast<u32>(data._masks.size()));
            for (const auto &mask : data._masks)
            {
                HashString(hash, mask._guid.ToString());
                HashString(hash, mask._name);
                HashValue(hash, static_cast<u8>(mask._protected));
                HashBytes(hash, mask._values.data(), mask._values.size());
            }
        }
        return hash;
    }

    bool QuantizeTerrainWeights(const std::array<f32, 4> &weights, u32 layer_count, std::array<u8, 4> &output)
    {
        if (layer_count < 1u || layer_count > 4u)
            return false;
        f64 sum = 0.0;
        for (u32 index = 0u; index < 4u; ++index)
        {
            if (!Finite(weights[index]) || weights[index] < 0.0f || (index >= layer_count && weights[index] != 0.0f))
                return false;
            sum += weights[index];
        }
        if (sum <= 0.0)
            return false;
        std::array<u8, 4> candidate = {};
        std::array<f64, 4> fractions = {};
        std::array<u32, 4> order = {0u, 1u, 2u, 3u};
        u32 total = 0u;
        for (u32 index = 0u; index < layer_count; ++index)
        {
            const f64 scaled = 255.0 * weights[index] / sum;
            candidate[index] = static_cast<u8>(std::floor(scaled));
            fractions[index] = scaled - candidate[index];
            total += candidate[index];
        }
        std::stable_sort(order.begin(), order.begin() + layer_count, [&](u32 a, u32 b) { return fractions[a] > fractions[b]; });
        for (u32 index = 0u; total < 255u; ++index, ++total)
            ++candidate[order[index % layer_count]];
        output = candidate;
        return true;
    }

    bool ApplyTerrainOperations(const TerrainData &source, std::span<const TerrainOperation> operations, TerrainData &output,
                                TerrainEditResult &result, String *error, const TerrainEditBudget &budget)
    {
        if (!ValidateTerrainData(source, error) || operations.size() > budget._max_operations)
            return Fail(error, "Invalid source or terrain operation count exceeds budget");
        u64 source_bytes = source._heights.size() * sizeof(f32) + source._weights.size() + source._recipe_json.size() +
                           source._import_source.size() + source._import_encoding.size() + source._layers.size() * sizeof(TerrainLayer);
        for (const auto &layer : source._layers)
            source_bytes += layer._name.size() + layer._guid.ToString().size() + layer._albedo.ToString().size() +
                            layer._normal.ToString().size() + layer._mask.ToString().size();
        for (const auto &mask : source._masks)
            source_bytes += mask._values.size() + sizeof(TerrainMask) + mask._name.size() + mask._guid.ToString().size();
        std::set<Guid> planned_masks;
        for (const auto &mask : source._masks)
            planned_masks.insert(mask._guid);
        for (const auto &op : operations)
        {
            if (op._enabled && op._strength > 0.0f && op._kind == ETerrainOperation::kGenerateMask && planned_masks.insert(op._mask).second)
                source_bytes += u64(source._weight_resolution.x) * source._weight_resolution.y + sizeof(TerrainMask) + op._mask_name.size() + 64u;
        }
        if (source_bytes > budget._max_working_bytes / 4u || planned_masks.size() > 8u)
            return Fail(error, "Terrain working memory or mask count exceeds budget");
        std::set<Guid> ids;
        u64 visits = 0u;
        u64 protected_masks = 0u, protected_cells = 0u;
        std::set<Guid> protection_ids;
        std::map<Guid, u64> mask_cell_bounds;
        const u64 mask_cells = u64(source._weight_resolution.x) * source._weight_resolution.y;
        for (const auto &mask : source._masks)
        {
            const u64 nonzero_cells = std::count_if(mask._values.begin(), mask._values.end(), [](u8 value) { return value != 0u; });
            mask_cell_bounds.emplace(mask._guid, nonzero_cells);
            if (mask._protected)
            {
                ++protected_masks;
                protected_cells += nonzero_cells;
                protection_ids.insert(mask._guid);
            }
        }
        for (const auto &op : operations)
        {
            if (!ValidateOperation(op, source, error) || !ids.insert(op._id).second)
                return Fail(error, "Invalid terrain operation or duplicate operation ID");
            const bool weights = op._kind == ETerrainOperation::kPaintLayer || op._kind == ETerrainOperation::kPaintByRule ||
                                 op._kind == ETerrainOperation::kGenerateMask;
            const auto rect = GridBounds(op._region, source, weights);
            if (!op._enabled || rect.Empty())
                continue;
            u64 cost = u64(rect._maximum.x - rect._minimum.x) * (rect._maximum.y - rect._minimum.y);
            if (op._kind == ETerrainOperation::kSmooth)
                cost = std::max(cost, u64(source._heights.size())) * op._smooth_iterations * 2u;
            if (op._region._kind == ETerrainRegion::kPolyline)
                cost *= op._region._vertices.size() - 1u;
            if (op._kind == ETerrainOperation::kPaintByRule)
                cost *= std::max<size_t>(1u, op._rules.size());
            if (!budget._allow_protected && protected_masks != 0u)
            {
                // The guard validates both complete snapshots, then scans every cell of every protected mask.
                // Nonzero cells additionally compare four vertices, weights and mask identities/bytes.
                cost += 2u * (u64(source._heights.size()) + source._weights.size()) +
                        u64(source._weight_resolution.x) * source._weight_resolution.y * protected_masks +
                        protected_cells * (8u + 2u * planned_masks.size() * planned_masks.size());
            }
            if (!budget._allow_protected && op._kind == ETerrainOperation::kGenerateMask && op._strength > 0.0f)
            {
                auto &cell_bound = mask_cell_bounds[op._mask];
                const u64 previous_bound = cell_bound;
                const u64 region_cells = u64(rect._maximum.x - rect._minimum.x) * (rect._maximum.y - rect._minimum.y);
                // Set/max may grow an existing mask repeatedly, including before protection is first enabled.
                // Retain a conservative per-GUID upper bound without charging untouched zero cells as nonzero.
                cell_bound = std::min(mask_cells, cell_bound + region_cells);
                if (protection_ids.contains(op._mask))
                    protected_cells += cell_bound - previous_bound;
                else if (op._mask_protected)
                {
                    protection_ids.insert(op._mask);
                    ++protected_masks;
                    protected_cells += cell_bound;
                }
            }
            if (cost > budget._max_footprint || visits > budget._max_footprint - cost)
                return Fail(error, "Terrain operation footprint exceeds budget");
            visits += cost;
        }
        TerrainData candidate = source;
        for (const auto &op : operations)
        {
            if (!op._enabled || op._strength == 0.0f)
                continue;
            const bool weights = op._kind == ETerrainOperation::kPaintLayer || op._kind == ETerrainOperation::kPaintByRule ||
                                 op._kind == ETerrainOperation::kGenerateMask;
            const auto rect = GridBounds(op._region, candidate, weights);
            if (rect.Empty())
                continue;
            TerrainData protected_before;
            const bool guarded = !budget._allow_protected && std::any_of(candidate._masks.begin(), candidate._masks.end(),
                                                                        [](const auto &mask) { return mask._protected; });
            if (guarded)
                protected_before = candidate;
            if (op._kind == ETerrainOperation::kSmooth)
            {
                SmoothHeight(candidate, op, rect);
                if (guarded && !ValidateTerrainProtectedChanges(protected_before, candidate, false, error))
                    return false;
                continue;
            }
            i32 mask_index = -1;
            if (op._kind == ETerrainOperation::kGenerateMask)
            {
                for (u32 index = 0u; index < candidate._masks.size(); ++index)
                {
                    if (candidate._masks[index]._guid == op._mask)
                        mask_index = static_cast<i32>(index);
                    else if (candidate._masks[index]._name == op._mask_name)
                        return Fail(error, "Mask name already belongs to another stable identity");
                }
                if (mask_index < 0)
                {
                    if (candidate._masks.size() >= 8u)
                        return Fail(error, "Terrain mask count exceeds eight");
                    TerrainMask mask{op._mask, op._mask_name, op._mask_protected, {}};
                    mask._values.assign(size_t(candidate._weight_resolution.x) * candidate._weight_resolution.y, 0u);
                    candidate._masks.push_back(std::move(mask));
                    mask_index = static_cast<i32>(candidate._masks.size() - 1u);
                }
                else
                {
                    if (candidate._masks[mask_index]._name != op._mask_name)
                        return Fail(error, "Mask stable identity cannot be renamed by GenerateMask");
                    candidate._masks[mask_index]._protected = op._mask_protected;
                }
            }
            for (const auto &rule : op._rules)
            {
                if ((!rule._mask_include.IsEmpty() && !FindTerrainMask(candidate, rule._mask_include)) ||
                    (!rule._mask_exclude.IsEmpty() && !FindTerrainMask(candidate, rule._mask_exclude)) || rule._min_mask == 0u)
                    return Fail(error, "Material rule mask reference or threshold is invalid");
            }
            const auto resolution = weights ? candidate._weight_resolution : candidate._height_resolution;
            const f32 dx = candidate._size.x / (weights ? resolution.x : resolution.x - 1u);
            const f32 dz = candidate._size.y / (weights ? resolution.y : resolution.y - 1u);
            const f32 offset = weights ? 0.5f : 0.0f;
            for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
            {
                for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                {
                    const Math::Vector2f p{(x + offset) * dx, (z + offset) * dz};
                    const f32 w = TerrainRegionCoverage(op._region, p) * op._strength;
                    if (w <= 0.0f)
                        continue;
                    const size_t index = size_t(z) * resolution.x + x;
                    if (op._kind == ETerrainOperation::kGenerateMask)
                    {
                        auto &value = candidate._masks[mask_index]._values[index];
                        const f32 target = op._mask_value;
                        const f32 next = op._mask_blend == ETerrainMaskBlend::kSet ? std::lerp(f32(value), target, w) :
                                         op._mask_blend == ETerrainMaskBlend::kMax ? std::max(f32(value), target * w) :
                                         std::max(0.0f, value - target * w);
                        value = static_cast<u8>(std::clamp(std::lround(next), 0l, 255l));
                    }
                    else if (weights)
                    {
                        std::array<f32, 4> value = {};
                        for (u32 layer = 0u; layer < candidate._layers.size(); ++layer)
                            value[layer] = candidate._weights[index * 4u + layer] / 255.0f;
                        const auto paint = [&](i32 target, f32 factor)
                        {
                            for (u32 layer = 0u; layer < candidate._layers.size(); ++layer)
                                value[layer] = std::lerp(value[layer], layer == static_cast<u32>(target) ? 1.0f : 0.0f, factor);
                        };
                        if (op._kind == ETerrainOperation::kPaintLayer)
                            paint(LayerIndex(candidate, op._layer), w);
                        else
                        {
                            if (op._reset_to_base)
                                paint(0, w);
                            TerrainSample sample;
                            if (!SampleSurface(candidate, p, sample, error))
                                return false;
                            for (const auto &rule : op._rules)
                            {
                                const f32 mask = IntervalMask(sample._position.y, rule._min_height, rule._max_height, rule._height_feather) *
                                                 IntervalMask(sample._slope_deg, rule._min_slope, rule._max_slope, rule._slope_feather);
                                u8 included = 255u, excluded = 0u;
                                if (!rule._mask_include.IsEmpty())
                                    SampleTerrainMask(candidate, rule._mask_include, p, included);
                                if (!rule._mask_exclude.IsEmpty())
                                    SampleTerrainMask(candidate, rule._mask_exclude, p, excluded);
                                if (included >= rule._min_mask && excluded < rule._min_mask)
                                    paint(LayerIndex(candidate, rule._layer), w * mask);
                            }
                        }
                        std::array<u8, 4> quantized;
                        if (!QuantizeTerrainWeights(value, static_cast<u32>(candidate._layers.size()), quantized))
                            return Fail(error, "Terrain weight quantization failed");
                        std::copy(quantized.begin(), quantized.end(), candidate._weights.begin() + index * 4u);
                    }
                    else
                    {
                        f32 &height = candidate._heights[index];
                        switch (op._kind)
                        {
                        case ETerrainOperation::kSetHeight:
                        case ETerrainOperation::kFlatten: height = std::lerp(height, op._height, w); break;
                        case ETerrainOperation::kAddHeight: height += op._height * w; break;
                        case ETerrainOperation::kNoise: height += w * op._amplitude * Noise(op, p); break;
                        case ETerrainOperation::kCarveSpline:
                        case ETerrainOperation::kFlattenSpline:
                        {
                            const auto nearest = NearestPath(op._region, p);
                            const f32 target = op._profile.empty() ? op._height :
                                static_cast<f32>(std::lerp(f64(op._profile[nearest._segment]), f64(op._profile[nearest._segment + 1u]), nearest._t));
                            if (op._kind == ETerrainOperation::kFlattenSpline)
                                height = std::lerp(height, target, w);
                            else if (op._use_bed_height || !op._profile.empty())
                                height = std::min(height, std::lerp(height, target, w));
                            else
                                height -= op._depth * w;
                            break;
                        }
                        case ETerrainOperation::kStamp:
                        {
                            f32 stamp_height = 0.0f;
                            if (StampHeight(op._stamp, p, stamp_height))
                                height = op._stamp._blend == ETerrainStampBlend::kAdd ? height + stamp_height * w : std::lerp(height, stamp_height, w);
                            break;
                        }
                        default: break;
                        }
                    }
                }
            }
            if (!ValidateTerrainData(candidate, error) ||
                (guarded && !ValidateTerrainProtectedChanges(protected_before, candidate, false, error)))
                return false;
        }
        if (!ValidateTerrainData(candidate, error))
            return false;
        TerrainEditResult changes;
        for (u32 z = 0u; z < source._height_resolution.y; ++z)
        {
            for (u32 x = 0u; x < source._height_resolution.x; ++x)
            {
                const size_t index = size_t(z) * source._height_resolution.x + x;
                if (std::bit_cast<u32>(source._heights[index]) != std::bit_cast<u32>(candidate._heights[index]))
                {
                    ++changes._changed_samples;
                    Include(changes._dirty_height_samples, x, z);
                }
            }
        }
        for (u32 z = 0u; z < source._weight_resolution.y; ++z)
        {
            for (u32 x = 0u; x < source._weight_resolution.x; ++x)
            {
                const size_t index = (size_t(z) * source._weight_resolution.x + x) * 4u;
                if (!std::equal(source._weights.begin() + index, source._weights.begin() + index + 4u, candidate._weights.begin() + index))
                {
                    ++changes._changed_weight_texels;
                    Include(changes._dirty_weight_texels, x, z);
                }
            }
        }
        for (const auto &mask : candidate._masks)
        {
            const auto *old = FindTerrainMask(source, mask._guid);
            changes._mask_metadata_changed = changes._mask_metadata_changed || !old || old->_name != mask._name || old->_protected != mask._protected;
            for (u32 z = 0u; z < source._weight_resolution.y; ++z)
            {
                for (u32 x = 0u; x < source._weight_resolution.x; ++x)
                {
                    const size_t index = size_t(z) * source._weight_resolution.x + x;
                    if ((old ? old->_values[index] : 0u) != mask._values[index])
                    {
                        ++changes._changed_mask_texels;
                        Include(changes._dirty_mask_texels, x, z);
                    }
                }
            }
        }
        std::set<std::pair<u32, u32>> tiles;
        const auto add_tiles = [&](const TerrainEditRect &rect, bool heights)
        {
            if (rect.Empty())
                return;
            for (const auto tile : TerrainDirtyTiles(source, rect._minimum, {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights))
                tiles.emplace(tile.x, tile.y);
        };
        add_tiles(changes._dirty_height_samples, true);
        add_tiles(changes._dirty_weight_texels, false);
        add_tiles(changes._dirty_mask_texels, false);
        for (const auto &[x, z] : tiles)
            changes._affected_tiles.push_back({x, z});
        output = std::move(candidate);
        result = std::move(changes);
        if (error)
            error->clear();
        return true;
    }

    bool ReplayTerrainRecipe(const TerrainRecipe &recipe, TerrainData &output, TerrainEditResult &result, String *error, const TerrainEditBudget &budget)
    {
        if (recipe._version != 1u || recipe._algorithm_version != kTerrainAuthoringVersion || recipe._base_hash == 0u ||
            recipe._base_hash != TerrainContentHash(recipe._base))
            return Fail(error, "Terrain recipe version or immutable base hash mismatch");
        return ApplyTerrainOperations(recipe._base, recipe._operations, output, result, error, budget);
    }

    namespace
    {
        using JsonWriter = rapidjson::Writer<rapidjson::StringBuffer>;
        void WriteString(JsonWriter &writer, StringView value)
        {
            writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
        }
        void WriteVector(JsonWriter &writer, Math::Vector2f value)
        {
            writer.StartArray();
            writer.Double(value.x);
            writer.Double(value.y);
            writer.EndArray();
        }
        void WriteResolution(JsonWriter &writer, Math::Vector2UInt value)
        {
            writer.StartArray();
            writer.Uint(value.x);
            writer.Uint(value.y);
            writer.EndArray();
        }
        String HexBytes(std::span<const u8> bytes)
        {
            static constexpr char kDigits[] = "0123456789abcdef";
            String value(bytes.size() * 2u, '0');
            for (size_t index = 0u; index < bytes.size(); ++index)
            {
                value[index * 2u] = kDigits[bytes[index] >> 4u];
                value[index * 2u + 1u] = kDigits[bytes[index] & 15u];
            }
            return value;
        }
        void WriteRegion(JsonWriter &writer, const TerrainRegion &region)
        {
            writer.StartObject();
            writer.Key("kind"); writer.Uint(static_cast<u32>(region._kind));
            writer.Key("center"); WriteVector(writer, region._center);
            writer.Key("size"); WriteVector(writer, region._size);
            writer.Key("radius"); writer.Double(region._radius);
            writer.Key("rotation_degrees"); writer.Double(region._rotation_degrees);
            writer.Key("falloff"); writer.Double(region._falloff);
            writer.Key("width"); writer.Double(region._width);
            writer.Key("vertices"); writer.StartArray();
            for (const auto p : region._vertices)
                WriteVector(writer, p);
            writer.EndArray();
            writer.EndObject();
        }
        void WriteOperation(JsonWriter &writer, const TerrainOperation &op)
        {
            writer.StartObject();
            writer.Key("id"); WriteString(writer, op._id.ToString());
            writer.Key("algorithm_version"); writer.Uint(op._algorithm_version);
            writer.Key("enabled"); writer.Bool(op._enabled);
            writer.Key("kind"); writer.Uint(static_cast<u32>(op._kind));
            writer.Key("region"); WriteRegion(writer, op._region);
            writer.Key("strength"); writer.Double(op._strength);
            writer.Key("height"); writer.Double(op._height);
            writer.Key("depth"); writer.Double(op._depth);
            writer.Key("use_bed_height"); writer.Bool(op._use_bed_height);
            writer.Key("profile"); writer.StartArray();
            for (const auto height : op._profile)
                writer.Double(height);
            writer.EndArray();
            writer.Key("mask"); WriteString(writer, op._mask.ToString());
            writer.Key("mask_name"); WriteString(writer, op._mask_name);
            writer.Key("mask_protected"); writer.Bool(op._mask_protected);
            writer.Key("mask_value"); writer.Uint(op._mask_value);
            writer.Key("mask_blend"); writer.Uint(static_cast<u32>(op._mask_blend));
            writer.Key("smooth_radius"); writer.Double(op._smooth_radius);
            writer.Key("smooth_iterations"); writer.Uint(op._smooth_iterations);
            writer.Key("seed"); writer.Uint(op._seed);
            writer.Key("amplitude"); writer.Double(op._amplitude);
            writer.Key("wavelength"); writer.Double(op._wavelength);
            writer.Key("octaves"); writer.Uint(op._octaves);
            writer.Key("lacunarity"); writer.Double(op._lacunarity);
            writer.Key("persistence"); writer.Double(op._persistence);
            writer.Key("noise_offset"); WriteVector(writer, op._noise_offset);
            writer.Key("layer"); WriteString(writer, op._layer.ToString());
            writer.Key("reset_to_base"); writer.Bool(op._reset_to_base);
            writer.Key("rules"); writer.StartArray();
            for (const auto &rule : op._rules)
            {
                writer.StartObject();
                writer.Key("layer"); WriteString(writer, rule._layer.ToString());
                writer.Key("min_height"); writer.Double(rule._min_height);
                writer.Key("max_height"); writer.Double(rule._max_height);
                writer.Key("height_feather"); writer.Double(rule._height_feather);
                writer.Key("min_slope"); writer.Double(rule._min_slope);
                writer.Key("max_slope"); writer.Double(rule._max_slope);
                writer.Key("slope_feather"); writer.Double(rule._slope_feather);
                writer.Key("mask_include"); WriteString(writer, rule._mask_include.ToString());
                writer.Key("mask_exclude"); WriteString(writer, rule._mask_exclude.ToString());
                writer.Key("min_mask"); writer.Uint(rule._min_mask);
                writer.EndObject();
            }
            writer.EndArray();
            writer.Key("stamp"); writer.StartObject();
            const auto &stamp = op._stamp;
            writer.Key("resolution"); WriteResolution(writer, stamp._resolution);
            writer.Key("heights"); writer.StartArray();
            for (const auto height : stamp._heights)
                writer.Double(height);
            writer.EndArray();
            writer.Key("content_hash"); writer.Uint64(stamp._content_hash);
            writer.Key("source_reference"); WriteString(writer, stamp._source_reference);
            writer.Key("center"); WriteVector(writer, stamp._center);
            writer.Key("size"); WriteVector(writer, stamp._size);
            writer.Key("rotation_degrees"); writer.Double(stamp._rotation_degrees);
            writer.Key("height_scale"); writer.Double(stamp._height_scale);
            writer.Key("height_offset"); writer.Double(stamp._height_offset);
            writer.Key("blend"); writer.Uint(static_cast<u32>(stamp._blend));
            writer.EndObject();
            writer.EndObject();
        }
        void WriteBase(JsonWriter &writer, const TerrainData &data, const Vector<u8> &payload)
        {
            writer.StartObject();
            writer.Key("size"); WriteVector(writer, data._size);
            writer.Key("height_resolution"); WriteResolution(writer, data._height_resolution);
            writer.Key("weight_resolution"); WriteResolution(writer, data._weight_resolution);
            writer.Key("layers"); writer.StartArray();
            for (const auto &layer : data._layers)
            {
                writer.StartObject();
                writer.Key("guid"); WriteString(writer, layer._guid.ToString());
                writer.Key("name"); WriteString(writer, layer._name);
                writer.Key("albedo"); WriteString(writer, layer._albedo.ToString());
                writer.Key("normal"); WriteString(writer, layer._normal.ToString());
                writer.Key("mask"); WriteString(writer, layer._mask.ToString());
                writer.Key("tile_size"); writer.Double(layer._tile_size);
                writer.Key("roughness"); writer.Double(layer._roughness);
                writer.Key("normal_strength"); writer.Double(layer._normal_strength);
                writer.EndObject();
            }
            writer.EndArray();
            writer.Key("import_source"); WriteString(writer, data._import_source);
            writer.Key("import_encoding"); WriteString(writer, data._import_encoding);
            writer.Key("import_min_height"); writer.Double(data._import_min_height);
            writer.Key("import_max_height"); writer.Double(data._import_max_height);
            writer.Key("payload_hex"); WriteString(writer, HexBytes(payload));
            writer.EndObject();
        }
        const rapidjson::Value &Member(const rapidjson::Value &value, const char *key)
        {
            if (!value.IsObject() || !value.HasMember(key))
                throw std::runtime_error("Missing terrain recipe field");
            return value[key];
        }
        String ReadString(const rapidjson::Value &value)
        {
            if (!value.IsString() || value.GetStringLength() > kMaxRecipeBytes)
                throw std::runtime_error("Invalid terrain recipe string");
            return String(value.GetString(), value.GetStringLength());
        }
        f32 ReadFloat(const rapidjson::Value &value)
        {
            if (!value.IsNumber() || !std::isfinite(value.GetDouble()) || std::abs(value.GetDouble()) > std::numeric_limits<f32>::max())
                throw std::runtime_error("Invalid terrain recipe finite float");
            return static_cast<f32>(value.GetDouble());
        }
        u32 ReadU32(const rapidjson::Value &value)
        {
            if (!value.IsUint())
                throw std::runtime_error("Invalid terrain recipe uint32");
            return value.GetUint();
        }
        u64 ReadU64(const rapidjson::Value &value)
        {
            if (!value.IsUint64())
                throw std::runtime_error("Invalid terrain recipe uint64");
            return value.GetUint64();
        }
        bool ReadBool(const rapidjson::Value &value)
        {
            if (!value.IsBool())
                throw std::runtime_error("Invalid terrain recipe bool");
            return value.GetBool();
        }
        const rapidjson::Value &RequireJsonArray(const rapidjson::Value &value, size_t max_count)
        {
            if (!value.IsArray() || value.Size() > max_count)
                throw std::runtime_error("Invalid or oversized terrain recipe array");
            return value;
        }
        Math::Vector2f ReadVector(const rapidjson::Value &value)
        {
            if (RequireJsonArray(value, 2u).Size() != 2u)
                throw std::runtime_error("Invalid terrain recipe vector");
            return {ReadFloat(value[0]), ReadFloat(value[1])};
        }
        Math::Vector2UInt ReadResolution(const rapidjson::Value &value)
        {
            if (RequireJsonArray(value, 2u).Size() != 2u)
                throw std::runtime_error("Invalid terrain recipe resolution");
            return {ReadU32(value[0]), ReadU32(value[1])};
        }
        TerrainRegion ReadRegion(const rapidjson::Value &value)
        {
            TerrainRegion region;
            const u32 kind = ReadU32(Member(value, "kind"));
            if (kind > 4u)
                throw std::runtime_error("Unknown terrain region kind");
            region._kind = static_cast<ETerrainRegion>(kind);
            region._center = ReadVector(Member(value, "center"));
            region._size = ReadVector(Member(value, "size"));
            region._radius = ReadFloat(Member(value, "radius"));
            region._rotation_degrees = ReadFloat(Member(value, "rotation_degrees"));
            region._falloff = ReadFloat(Member(value, "falloff"));
            if (value.HasMember("width"))
                region._width = ReadFloat(value["width"]);
            for (const auto &vertex : RequireJsonArray(Member(value, "vertices"), 256u).GetArray())
                region._vertices.push_back(ReadVector(vertex));
            return region;
        }
        TerrainOperation ReadOperation(const rapidjson::Value &value)
        {
            TerrainOperation op;
            op._id = Guid(ReadString(Member(value, "id")));
            op._algorithm_version = ReadU32(Member(value, "algorithm_version"));
            op._enabled = ReadBool(Member(value, "enabled"));
            const u32 kind = ReadU32(Member(value, "kind"));
            if (kind > 10u)
                throw std::runtime_error("Unknown terrain operation kind");
            op._kind = static_cast<ETerrainOperation>(kind);
            op._region = ReadRegion(Member(value, "region"));
            op._strength = ReadFloat(Member(value, "strength"));
            op._height = ReadFloat(Member(value, "height"));
            if (value.HasMember("depth"))
                op._depth = ReadFloat(value["depth"]);
            if (value.HasMember("use_bed_height"))
                op._use_bed_height = ReadBool(value["use_bed_height"]);
            if (value.HasMember("profile"))
            {
                for (const auto &height : RequireJsonArray(value["profile"], 256u).GetArray())
                    op._profile.push_back(ReadFloat(height));
            }
            if (value.HasMember("mask"))
                op._mask = Guid(ReadString(value["mask"]));
            if (value.HasMember("mask_name"))
                op._mask_name = ReadString(value["mask_name"]);
            if (value.HasMember("mask_protected"))
                op._mask_protected = ReadBool(value["mask_protected"]);
            if (value.HasMember("mask_value"))
            {
                const u32 mask_value = ReadU32(value["mask_value"]);
                if (mask_value > 255u)
                    throw std::runtime_error("Mask value exceeds UNorm8");
                op._mask_value = static_cast<u8>(mask_value);
            }
            if (value.HasMember("mask_blend"))
            {
                const u32 blend = ReadU32(value["mask_blend"]);
                if (blend > 2u)
                    throw std::runtime_error("Unknown mask blend");
                op._mask_blend = static_cast<ETerrainMaskBlend>(blend);
            }
            op._smooth_radius = ReadFloat(Member(value, "smooth_radius"));
            op._smooth_iterations = ReadU32(Member(value, "smooth_iterations"));
            op._seed = ReadU32(Member(value, "seed"));
            op._amplitude = ReadFloat(Member(value, "amplitude"));
            op._wavelength = ReadFloat(Member(value, "wavelength"));
            op._octaves = ReadU32(Member(value, "octaves"));
            op._lacunarity = ReadFloat(Member(value, "lacunarity"));
            op._persistence = ReadFloat(Member(value, "persistence"));
            op._noise_offset = ReadVector(Member(value, "noise_offset"));
            op._layer = Guid(ReadString(Member(value, "layer")));
            op._reset_to_base = ReadBool(Member(value, "reset_to_base"));
            for (const auto &row : RequireJsonArray(Member(value, "rules"), 64u).GetArray())
            {
                TerrainPaintRule rule;
                rule._layer = Guid(ReadString(Member(row, "layer")));
                rule._min_height = ReadFloat(Member(row, "min_height"));
                rule._max_height = ReadFloat(Member(row, "max_height"));
                rule._height_feather = ReadFloat(Member(row, "height_feather"));
                rule._min_slope = ReadFloat(Member(row, "min_slope"));
                rule._max_slope = ReadFloat(Member(row, "max_slope"));
                rule._slope_feather = ReadFloat(Member(row, "slope_feather"));
                if (row.HasMember("mask_include"))
                    rule._mask_include = Guid(ReadString(row["mask_include"]));
                if (row.HasMember("mask_exclude"))
                    rule._mask_exclude = Guid(ReadString(row["mask_exclude"]));
                if (row.HasMember("min_mask"))
                {
                    const u32 threshold = ReadU32(row["min_mask"]);
                    if (threshold == 0u || threshold > 255u)
                        throw std::runtime_error("Invalid mask threshold");
                    rule._min_mask = static_cast<u8>(threshold);
                }
                op._rules.push_back(std::move(rule));
            }
            const auto &row = Member(value, "stamp");
            auto &stamp = op._stamp;
            stamp._resolution = ReadResolution(Member(row, "resolution"));
            for (const auto &height : RequireJsonArray(Member(row, "heights"), 1025u * 1025u).GetArray())
                stamp._heights.push_back(ReadFloat(height));
            stamp._content_hash = ReadU64(Member(row, "content_hash"));
            stamp._source_reference = ReadString(Member(row, "source_reference"));
            stamp._center = ReadVector(Member(row, "center"));
            stamp._size = ReadVector(Member(row, "size"));
            stamp._rotation_degrees = ReadFloat(Member(row, "rotation_degrees"));
            stamp._height_scale = ReadFloat(Member(row, "height_scale"));
            stamp._height_offset = ReadFloat(Member(row, "height_offset"));
            const u32 blend = ReadU32(Member(row, "blend"));
            if (blend > 1u)
                throw std::runtime_error("Unknown terrain stamp blend");
            stamp._blend = static_cast<ETerrainStampBlend>(blend);
            return op;
        }
        TerrainData ReadBase(const rapidjson::Value &value)
        {
            TerrainData data;
            data._size = ReadVector(Member(value, "size"));
            data._height_resolution = ReadResolution(Member(value, "height_resolution"));
            data._weight_resolution = ReadResolution(Member(value, "weight_resolution"));
            for (const auto &row : RequireJsonArray(Member(value, "layers"), 4u).GetArray())
            {
                TerrainLayer layer;
                layer._guid = Guid(ReadString(Member(row, "guid")));
                layer._name = ReadString(Member(row, "name"));
                layer._albedo = Guid(ReadString(Member(row, "albedo")));
                layer._normal = Guid(ReadString(Member(row, "normal")));
                layer._mask = Guid(ReadString(Member(row, "mask")));
                layer._tile_size = ReadFloat(Member(row, "tile_size"));
                layer._roughness = ReadFloat(Member(row, "roughness"));
                layer._normal_strength = ReadFloat(Member(row, "normal_strength"));
                data._layers.push_back(std::move(layer));
            }
            data._import_source = ReadString(Member(value, "import_source"));
            data._import_encoding = ReadString(Member(value, "import_encoding"));
            data._import_min_height = ReadFloat(Member(value, "import_min_height"));
            data._import_max_height = ReadFloat(Member(value, "import_max_height"));
            u64 height_count = 0u, weight_bytes = 0u;
            if (!ValidateTerrainLayout(data, height_count, weight_bytes))
                throw std::runtime_error("Terrain recipe base layout invalid");
            const auto &payload = Member(value, "payload_hex");
            if (!payload.IsString())
                throw std::runtime_error("Terrain recipe base payload missing");
            const u64 expected_bytes = payload.GetStringLength() / 2u;
            if ((payload.GetStringLength() & 1u) != 0u || expected_bytes < kTerrainPayloadHeaderBytes + height_count * sizeof(f32) + weight_bytes ||
                expected_bytes > kTerrainMaxPayloadBytes + kTerrainPayloadHeaderBytes || expected_bytes * 2u > kMaxRecipeBytes)
                throw std::runtime_error("Terrain recipe base payload missing or length invalid");
            Vector<u8> bytes(static_cast<size_t>(expected_bytes));
            const auto digit = [](char c) -> u8
            {
                if (c >= '0' && c <= '9')
                    return static_cast<u8>(c - '0');
                if (c >= 'a' && c <= 'f')
                    return static_cast<u8>(c - 'a' + 10);
                throw std::runtime_error("Invalid terrain recipe payload hex");
            };
            for (size_t index = 0u; index < bytes.size(); ++index)
                bytes[index] = static_cast<u8>((digit(payload.GetString()[index * 2u]) << 4u) | digit(payload.GetString()[index * 2u + 1u]));
            if (!DeserializeTerrainPayload(bytes, data))
                throw std::runtime_error("Terrain recipe base payload corrupt");
            return data;
        }
    }

    bool SerializeTerrainRecipe(const TerrainRecipe &recipe, String &json, String *error)
    {
        if (recipe._version != 1u || recipe._algorithm_version != kTerrainAuthoringVersion || recipe._operations.size() > 4096u ||
            !ValidateTerrainData(recipe._base, error) || recipe._base_hash == 0u || recipe._base_hash != TerrainContentHash(recipe._base))
            return Fail(error, "Terrain recipe version, base or operation count invalid");
        u64 estimate = 2048u + 6u * (recipe._base._import_source.size() + recipe._base._import_encoding.size());
        for (const auto &layer : recipe._base._layers)
            estimate += 1024u + 6u * (layer._name.size() + layer._guid.ToString().size() + layer._albedo.ToString().size() +
                                      layer._normal.ToString().size() + layer._mask.ToString().size());
        for (const auto &mask : recipe._base._masks)
            estimate += 2u * (mask._values.size() + mask._name.size() + mask._guid.ToString().size() + 20u);
        estimate += (recipe._base._heights.size() * sizeof(f32) + recipe._base._weights.size() + kTerrainPayloadHeaderBytes) * 2u;
        std::set<Guid> ids;
        for (const auto &op : recipe._operations)
        {
            if (!ValidateOperation(op, recipe._base, error) || !ids.insert(op._id).second)
                return Fail(error, "Terrain recipe operation invalid or duplicate ID");
            estimate += 2048u + 6u * op._stamp._source_reference.size() + op._stamp._heights.size() * 24u +
                        op._region._vertices.size() * 64u + op._rules.size() * 512u + op._profile.size() * 24u + op._mask_name.size() * 6u;
            if (estimate > kMaxRecipeBytes)
                return Fail(error, "Terrain recipe exceeds 32 MiB authoring metadata budget");
        }
        if (estimate > kMaxRecipeBytes)
            return Fail(error, "Terrain recipe base exceeds 32 MiB authoring metadata budget");
        Vector<u8> payload;
        if (!SerializeTerrainPayload(recipe._base, payload, error))
            return false;
        rapidjson::StringBuffer buffer;
        JsonWriter writer(buffer);
        writer.StartObject();
        writer.Key("version"); writer.Uint(recipe._version);
        writer.Key("algorithm_version"); writer.Uint(recipe._algorithm_version);
        writer.Key("base_hash"); writer.Uint64(recipe._base_hash);
        writer.Key("baked_content_hash"); writer.Uint64(recipe._baked_content_hash);
        writer.Key("base"); WriteBase(writer, recipe._base, payload);
        writer.Key("operations"); writer.StartArray();
        for (const auto &op : recipe._operations)
            WriteOperation(writer, op);
        writer.EndArray();
        writer.EndObject();
        if (!writer.IsComplete() || buffer.GetSize() > kMaxRecipeBytes)
            return Fail(error, "Terrain recipe exceeds 32 MiB authoring metadata budget");
        json.assign(buffer.GetString(), buffer.GetSize());
        return true;
    }

    bool DeserializeTerrainRecipe(StringView json, TerrainRecipe &recipe, String *error)
    {
        if (json.empty() || json.size() > kMaxRecipeBytes)
            return Fail(error, "Terrain recipe missing or exceeds 32 MiB authoring metadata budget");
        // Reject hostile nesting before DOM allocation or recursive parsing. Strings may contain bracket characters.
        u32 depth = 0u;
        bool in_string = false, escaped = false;
        for (const char c : json)
        {
            if (in_string)
            {
                if (escaped)
                    escaped = false;
                else if (c == '\\')
                    escaped = true;
                else if (c == '"')
                    in_string = false;
            }
            else if (c == '"')
                in_string = true;
            else if (c == '[' || c == '{')
            {
                if (++depth > 16u)
                    return Fail(error, "Terrain recipe nesting exceeds 16 levels");
            }
            else if (c == ']' || c == '}')
            {
                if (depth == 0u)
                    return Fail(error, "Terrain recipe nesting is malformed");
                --depth;
            }
        }
        if (depth != 0u || in_string)
            return Fail(error, "Terrain recipe nesting or string is incomplete");
        rapidjson::Document document;
        document.Parse<rapidjson::kParseFullPrecisionFlag | rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
        if (document.HasParseError() || !document.IsObject())
            return Fail(error, "Terrain recipe JSON is malformed");
        try
        {
            TerrainRecipe candidate;
            candidate._version = ReadU32(Member(document, "version"));
            candidate._algorithm_version = ReadU32(Member(document, "algorithm_version"));
            candidate._base_hash = ReadU64(Member(document, "base_hash"));
            candidate._baked_content_hash = ReadU64(Member(document, "baked_content_hash"));
            candidate._base = ReadBase(Member(document, "base"));
            if (candidate._version != 1u || candidate._algorithm_version != kTerrainAuthoringVersion ||
                candidate._base_hash == 0u || candidate._base_hash != TerrainContentHash(candidate._base))
                return Fail(error, "Terrain recipe base hash or version mismatch");
            std::set<Guid> ids;
            for (const auto &row : RequireJsonArray(Member(document, "operations"), 4096u).GetArray())
            {
                auto op = ReadOperation(row);
                if (!ValidateOperation(op, candidate._base, error) || !ids.insert(op._id).second)
                    return Fail(error, "Terrain recipe operation invalid or duplicate ID");
                candidate._operations.push_back(std::move(op));
            }
            recipe = std::move(candidate);
            return true;
        }
        catch (const std::exception &exception)
        {
            if (error)
                *error = exception.what();
            return false;
        }
    }
}
