#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainQuery.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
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
        constexpr u64 kMaxRecipeBaseMetadataBytes = 4ull * 1024ull * 1024ull;
        constexpr u32 kTerrainRecipeSidecarHeaderBytes = 56u;
        void WriteLe32(Vector<u8> &bytes, size_t offset, u32 value)
        {
            for (u32 index = 0u; index < 4u; ++index)
                bytes[offset + index] = static_cast<u8>(value >> (index * 8u));
        }
        void WriteLe64(Vector<u8> &bytes, size_t offset, u64 value)
        {
            for (u32 index = 0u; index < 8u; ++index)
                bytes[offset + index] = static_cast<u8>(value >> (index * 8u));
        }
        u32 ReadLe32(std::span<const u8> bytes, size_t offset)
        {
            u32 value = 0u;
            for (u32 index = 0u; index < 4u; ++index)
                value |= u32(bytes[offset + index]) << (index * 8u);
            return value;
        }
        u64 ReadLe64(std::span<const u8> bytes, size_t offset)
        {
            u64 value = 0u;
            for (u32 index = 0u; index < 8u; ++index)
                value |= u64(bytes[offset + index]) << (index * 8u);
            return value;
        }
        bool Fail(String *error, StringView message)
        {
            if (error)
                *error = String(message);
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
        void IncludeRect(TerrainEditRect &target, const TerrainEditRect &source)
        {
            if (source.Empty())
                return;
            if (target.Empty())
                target = source;
            else
            {
                target._minimum.x = std::min(target._minimum.x, source._minimum.x);
                target._minimum.y = std::min(target._minimum.y, source._minimum.y);
                target._maximum.x = std::max(target._maximum.x, source._maximum.x);
                target._maximum.y = std::max(target._maximum.y, source._maximum.y);
            }
        }
        void IncludeBlocks(const TerrainEditRect &rect, std::set<std::pair<u32, u32>> &blocks)
        {
            if (rect.Empty())
                return;
            const u32 first_x = rect._minimum.x / kTerrainEditBlockSize;
            const u32 first_z = rect._minimum.y / kTerrainEditBlockSize;
            const u32 last_x = (rect._maximum.x - 1u) / kTerrainEditBlockSize;
            const u32 last_z = (rect._maximum.y - 1u) / kTerrainEditBlockSize;
            for (u32 z = first_z; z <= last_z; ++z)
            {
                for (u32 x = first_x; x <= last_x; ++x)
                    blocks.emplace(x, z);
            }
        }
        TerrainEditRect BlockRect(u32 block_x, u32 block_z, Math::Vector2UInt resolution)
        {
            const Math::Vector2UInt minimum{block_x * kTerrainEditBlockSize, block_z * kTerrainEditBlockSize};
            return {minimum, {std::min(resolution.x, minimum.x + kTerrainEditBlockSize),
                              std::min(resolution.y, minimum.y + kTerrainEditBlockSize)}};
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
        TerrainEditRect BrushBounds(const TerrainBrushSettings &settings, Math::Vector2f center, const TerrainData &data, bool weights)
        {
            const auto resolution = weights ? data._weight_resolution : data._height_resolution;
            const f64 dx = data._size.x / f64(weights ? resolution.x : resolution.x - 1u);
            const f64 dz = data._size.y / f64(weights ? resolution.y : resolution.y - 1u);
            const f64 offset = weights ? 0.5 : 0.0;
            const f64 radius = settings._radius;
            const f64 min_x = center.x - radius;
            const f64 max_x = center.x + radius;
            const f64 min_z = center.y - radius;
            const f64 max_z = center.y + radius;
            if (max_x < 0.0 || max_z < 0.0 || min_x > data._size.x || min_z > data._size.y)
                return {};
            const auto first = [](f64 value, u32 count) { return static_cast<u32>(std::clamp(std::ceil(value), 0.0, f64(count))); };
            const auto last = [](f64 value, u32 count) { return static_cast<u32>(std::clamp(std::floor(value) + 1.0, 0.0, f64(count))); };
            return {{first(min_x / dx - offset, resolution.x), first(min_z / dz - offset, resolution.y)},
                    {last(max_x / dx - offset, resolution.x), last(max_z / dz - offset, resolution.y)}};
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
            const u32 x_begin = rect._minimum.x > rx ? rect._minimum.x - rx : 0u;
            const u32 x_end = std::min(width, rect._maximum.x + rx + 1u);
            const u32 frozen_width = x_end - x_begin;
            Vector<f32> frozen_patch(size_t(z_end - z_begin) * frozen_width);
            Vector<f64> horizontal(size_t(z_end - z_begin) * roi_width);
            for (u32 iteration = 0u; iteration < op._smooth_iterations; ++iteration)
            {
                for (u32 z = z_begin; z < z_end; ++z)
                {
                    const size_t source_index = size_t(z) * width + x_begin;
                    const size_t patch_index = size_t(z - z_begin) * frozen_width;
                    std::copy_n(data._heights.begin() + source_index, frozen_width, frozen_patch.begin() + patch_index);
                }
                const auto frozen = [&](i64 x, u32 z)
                {
                    const u32 sx = static_cast<u32>(std::clamp(x, i64(0), i64(width - 1u)));
                    return frozen_patch[size_t(z - z_begin) * frozen_width + sx - x_begin];
                };
                for (u32 z = z_begin; z < z_end; ++z)
                {
                    f64 sum = 0.0;
                    const i64 first_x = rect._minimum.x;
                    for (i64 x = first_x - rx; x <= first_x + rx; ++x)
                        sum += frozen(x, z);
                    for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                    {
                        horizontal[size_t(z - z_begin) * roi_width + x - rect._minimum.x] = sum / (2ull * rx + 1ull);
                        sum -= frozen(i64(x) - rx, z);
                        sum += frozen(i64(x) + rx + 1, z);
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
                        data._heights[size_t(z) * width + x] = static_cast<f32>(std::lerp(f64(frozen(x, z)),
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

        bool ValidateProtectedChangesInRect(const TerrainData &before, const TerrainData &after, TerrainEditRect dirty,
                                            bool edits_heights, String *error)
        {
            const u32 cell_width = before._weight_resolution.x;
            const u32 cell_height = before._weight_resolution.y;
            if (edits_heights)
            {
                dirty._minimum.x = dirty._minimum.x > 0u ? dirty._minimum.x - 1u : 0u;
                dirty._minimum.y = dirty._minimum.y > 0u ? dirty._minimum.y - 1u : 0u;
                dirty._maximum.x = std::min(dirty._maximum.x, cell_width);
                dirty._maximum.y = std::min(dirty._maximum.y, cell_height);
            }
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
                for (u32 z = dirty._minimum.y; z < dirty._maximum.y; ++z)
                {
                    for (u32 x = dirty._minimum.x; x < dirty._maximum.x; ++x)
                    {
                        const size_t cell = size_t(z) * cell_width + x;
                        if (mask._values[cell] == 0u)
                            continue;
                        const size_t sample = size_t(z) * before._height_resolution.x + x;
                        bool changed = false;
                        if (edits_heights)
                        {
                            for (const size_t index : {sample, sample + 1u, sample + before._height_resolution.x,
                                                       sample + before._height_resolution.x + 1u})
                                changed = changed || std::bit_cast<u32>(before._heights[index]) != std::bit_cast<u32>(after._heights[index]);
                        }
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
                            if (error)
                                *error = "protected_mask:" + mask._guid.ToString() + " conflict_cells:1 cell_bounds:[" +
                                    std::to_string(x) + "," + std::to_string(z) + "," + std::to_string(x + 1u) + "," +
                                    std::to_string(z + 1u) + "]";
                            return false;
                        }
                    }
                }
            }
            return true;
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

    bool ValidateTerrainBrushSettings(const TerrainBrushSettings &settings, const TerrainData &data, String *error)
    {
        if (static_cast<u32>(settings._tool) > static_cast<u32>(ETerrainBrushTool::kPaint) ||
            static_cast<u32>(settings._profile) > static_cast<u32>(ETerrainBrushProfile::kTip))
            return Fail(error, "Terrain brush tool or profile is unsupported");
        if (!Finite(settings._radius) || settings._radius < 0.1f || settings._radius > std::max(data._size.x, data._size.y) ||
            !Finite(settings._strength) || settings._strength < 0.0f || settings._strength > 1.0f ||
            !Finite(settings._hardness) || settings._hardness < 0.0f || settings._hardness > 0.99f ||
            !Finite(settings._height_rate) || settings._height_rate < 0.0f || settings._height_rate > 1000.0f ||
            !Finite(settings._response_rate) || settings._response_rate <= 0.0f || settings._response_rate > 100.0f ||
            !Finite(settings._smooth_radius) || settings._smooth_radius < 0.0f || settings._smooth_radius > 64.0f ||
            !Finite(settings._target_height) || std::abs(settings._target_height) > 10000.0f)
            return Fail(error, "Terrain brush settings are non-finite or outside bounded v1 ranges");
        if (settings._tool == ETerrainBrushTool::kPaint && LayerIndex(data, settings._layer) < 0)
            return Fail(error, "Terrain brush paint layer GUID does not exist");
        if (error)
            error->clear();
        return true;
    }

    bool ValidateTerrainBrushStroke(const TerrainBrushStroke &stroke, const TerrainData &data, String *error)
    {
        if (stroke._version != 1u || stroke._samples.empty() || stroke._samples.size() > 65536u ||
            !ValidateTerrainBrushSettings(stroke._settings, data, error))
            return Fail(error, "Terrain brush stroke version, sample count or settings are invalid");
        for (const auto &sample : stroke._samples)
        {
            if (!Finite(sample._position) || sample._position.x < 0.0f || sample._position.y < 0.0f ||
                sample._position.x > data._size.x || sample._position.y > data._size.y ||
                !Finite(sample._duration) || sample._duration <= 0.0f || sample._duration > 1.0f || (sample._flags & ~1u) != 0u)
                return Fail(error, "Terrain brush sample position, duration or flags are invalid");
        }
        if (error)
            error->clear();
        return true;
    }

    f32 EvaluateTerrainBrushWeight(f32 distance, const TerrainBrushSettings &settings)
    {
        if (!Finite(distance) || distance < 0.0f || !Finite(settings._radius) || settings._radius <= 0.0f || distance >= settings._radius)
            return 0.0f;
        if (settings._profile == ETerrainBrushProfile::kHard)
            return 1.0f;
        const f32 inner_radius = settings._radius * settings._hardness;
        if (distance <= inner_radius)
            return 1.0f;
        const f32 t = std::clamp((distance - inner_radius) / (settings._radius - inner_radius), 0.0f, 1.0f);
        switch (settings._profile)
        {
        case ETerrainBrushProfile::kSoft: return 1.0f - static_cast<f32>(Smooth(t));
        case ETerrainBrushProfile::kSphere: return std::sqrt(std::max(0.0f, 1.0f - t * t));
        case ETerrainBrushProfile::kTip: return (1.0f - t) * (1.0f - t);
        case ETerrainBrushProfile::kHard: return 1.0f;
        }
        return 0.0f;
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

    namespace
    {
        bool ValidateOperationsAndBudget(const TerrainData &source, std::span<const TerrainOperation> operations,
                                         const TerrainEditBudget &budget, String *error)
        {
            if (operations.size() > budget._max_operations)
                return Fail(error, "Invalid source or terrain operation count exceeds budget");
            u64 source_bytes = source._heights.size() * sizeof(f32) + source._weights.size() +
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
            u64 protected_masks = 0u;
            std::set<Guid> protection_ids;
            for (const auto &mask : source._masks)
            {
                if (mask._protected)
                {
                    ++protected_masks;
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
                {
                    const u32 rx = std::min(source._height_resolution.x - 1u,
                        static_cast<u32>(std::ceil(op._smooth_radius * (source._height_resolution.x - 1u) / source._size.x)));
                    const u32 rz = std::min(source._height_resolution.y - 1u,
                        static_cast<u32>(std::ceil(op._smooth_radius * (source._height_resolution.y - 1u) / source._size.y)));
                    const u64 roi_width = rect._maximum.x - rect._minimum.x;
                    const u64 roi_height = rect._maximum.y - rect._minimum.y;
                    const u64 read_width = std::min<u64>(source._height_resolution.x, roi_width + 2ull * rx + 1u);
                    const u64 read_height = std::min<u64>(source._height_resolution.y, roi_height + 2ull * rz);
                    const u64 horizontal_visits = read_height * (2ull * rx + 1u + 2ull * roi_width);
                    const u64 vertical_visits = roi_width * (2ull * rz + 1u + 2ull * roi_height + roi_height);
                    cost = (read_width * read_height + horizontal_visits + vertical_visits) * op._smooth_iterations;
                    const u64 scratch_bytes = read_width * read_height * sizeof(f32) + read_height * roi_width * sizeof(f64);
                    if (scratch_bytes > budget._max_working_bytes - std::min(budget._max_working_bytes, source_bytes))
                        return Fail(error, "Terrain Smooth operation scratch exceeds working memory budget");
                }
                if (op._region._kind == ETerrainRegion::kPolyline)
                    cost *= op._region._vertices.size() - 1u;
                if (op._kind == ETerrainOperation::kPaintByRule)
                    cost *= std::max<size_t>(1u, op._rules.size());
                if (!budget._allow_protected && protected_masks != 0u)
                {
                    u64 guard_width = rect._maximum.x - rect._minimum.x;
                    u64 guard_height = rect._maximum.y - rect._minimum.y;
                    if (!weights)
                    {
                        guard_width = std::min<u64>(source._weight_resolution.x,
                            guard_width + (rect._minimum.x > 0u ? 1u : 0u));
                        guard_height = std::min<u64>(source._weight_resolution.y,
                            guard_height + (rect._minimum.y > 0u ? 1u : 0u));
                    }
                    const u64 mask_count = std::max<size_t>(1u, planned_masks.size());
                    cost += guard_width * guard_height * protected_masks * (5u + 2u * mask_count);
                }
                if (!budget._allow_protected && op._kind == ETerrainOperation::kGenerateMask && op._strength > 0.0f)
                {
                    if (!protection_ids.contains(op._mask) && op._mask_protected)
                    {
                        protection_ids.insert(op._mask);
                        ++protected_masks;
                    }
                }
                if (cost > budget._max_footprint || visits > budget._max_footprint - cost)
                    return Fail(error, "Terrain operation footprint exceeds budget");
                visits += cost;
            }
            return true;
        }

        bool ApplySingleOperationToData(TerrainData &candidate, const TerrainOperation &op, const TerrainEditRect &rect, bool weights,
                                        bool &touched_mask_metadata, String *error)
        {
            if (op._kind == ETerrainOperation::kSmooth)
            {
                SmoothHeight(candidate, op, rect);
                return true;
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
                    touched_mask_metadata = true;
                }
                else
                {
                    if (candidate._masks[mask_index]._name != op._mask_name)
                        return Fail(error, "Mask stable identity cannot be renamed by GenerateMask");
                    touched_mask_metadata = touched_mask_metadata || candidate._masks[mask_index]._protected != op._mask_protected;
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
            const i32 paint_layer_index = op._kind == ETerrainOperation::kPaintLayer ? LayerIndex(candidate, op._layer) : -1;
            const u32 layer_count = static_cast<u32>(candidate._layers.size());
            f32 *heights_ptr = candidate._heights.data();
            u8 *weights_ptr = candidate._weights.data();
            u8 *mask_ptr = mask_index >= 0 ? candidate._masks[mask_index]._values.data() : nullptr;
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
                        auto &value = mask_ptr[index];
                        const f32 target = op._mask_value;
                        const f32 next = op._mask_blend == ETerrainMaskBlend::kSet ? std::lerp(f32(value), target, w) :
                                         op._mask_blend == ETerrainMaskBlend::kMax ? std::max(f32(value), target * w) :
                                         std::max(0.0f, value - target * w);
                        value = static_cast<u8>(std::clamp(std::lround(next), 0l, 255l));
                    }
                    else if (weights)
                    {
                        std::array<f32, 4> value = {};
                        for (u32 layer = 0u; layer < layer_count; ++layer)
                            value[layer] = weights_ptr[index * 4u + layer] / 255.0f;
                        const auto paint = [&](i32 target, f32 factor)
                        {
                            for (u32 layer = 0u; layer < layer_count; ++layer)
                                value[layer] = std::lerp(value[layer], layer == static_cast<u32>(target) ? 1.0f : 0.0f, factor);
                        };
                        if (op._kind == ETerrainOperation::kPaintLayer)
                            paint(paint_layer_index, w);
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
                        if (!QuantizeTerrainWeights(value, layer_count, quantized))
                            return Fail(error, "Terrain weight quantization failed");
                        std::memcpy(weights_ptr + index * 4u, quantized.data(), 4u);
                    }
                    else
                    {
                        f32 &height = heights_ptr[index];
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
            return true;
        }
    }

    bool ApplyTerrainOperations(const TerrainData &source, std::span<const TerrainOperation> operations, TerrainData &output,
                                TerrainEditResult &result, String *error, const TerrainEditBudget &budget)
    {
        if (!ValidateTerrainData(source, error) || !ValidateOperationsAndBudget(source, operations, budget, error))
            return false;
        TerrainData candidate = source;
        std::set<std::pair<u32, u32>> touched_height_blocks;
        std::set<std::pair<u32, u32>> touched_weight_blocks;
        std::map<Guid, std::set<std::pair<u32, u32>>> touched_mask_blocks;
        bool touched_mask_metadata = false;
        for (const auto &op : operations)
        {
            if (!op._enabled || op._strength == 0.0f)
                continue;
            const bool weights = op._kind == ETerrainOperation::kPaintLayer || op._kind == ETerrainOperation::kPaintByRule ||
                                 op._kind == ETerrainOperation::kGenerateMask;
            const auto rect = GridBounds(op._region, candidate, weights);
            if (rect.Empty())
                continue;
            if (op._kind == ETerrainOperation::kGenerateMask)
                IncludeBlocks(rect, touched_mask_blocks[op._mask]);
            else if (weights)
                IncludeBlocks(rect, touched_weight_blocks);
            else
                IncludeBlocks(rect, touched_height_blocks);
            TerrainData protected_before;
            const bool guarded = !budget._allow_protected && std::any_of(candidate._masks.begin(), candidate._masks.end(),
                                                                        [](const auto &mask) { return mask._protected; });
            if (guarded)
                protected_before = candidate;
            if (!ApplySingleOperationToData(candidate, op, rect, weights, touched_mask_metadata, error))
                return false;
            if (guarded && !ValidateTerrainProtectedChanges(protected_before, candidate, false, error))
                return false;
        }
        if (!ValidateTerrainData(candidate, error))
            return false;
        TerrainEditResult changes;
        changes._mask_metadata_changed = touched_mask_metadata || source._masks.size() != candidate._masks.size();
        const auto add_tiles = [&](const TerrainEditRect &rect, bool heights, std::set<std::pair<u32, u32>> &tiles)
        {
            if (rect.Empty())
                return;
            for (const auto tile : TerrainDirtyTiles(source, rect._minimum, {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights))
                tiles.emplace(tile.x, tile.y);
        };
        std::set<std::pair<u32, u32>> tiles;
        const f32 *source_heights = source._heights.data();
        const f32 *candidate_heights = candidate._heights.data();
        for (const auto &[block_x, block_z] : touched_height_blocks)
        {
            const auto rect = BlockRect(block_x, block_z, source._height_resolution);
            bool changed = false;
            for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
            {
                const size_t row_base = size_t(z) * source._height_resolution.x;
                for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                {
                    const size_t index = row_base + x;
                    if (std::bit_cast<u32>(source_heights[index]) == std::bit_cast<u32>(candidate_heights[index]))
                        continue;
                    ++changes._changed_samples;
                    Include(changes._dirty_height_samples, x, z);
                    changed = true;
                }
            }
            if (changed)
            {
                changes._dirty_height_blocks.push_back(rect);
                add_tiles(rect, true, tiles);
            }
        }
        const u8 *source_weights = source._weights.data();
        const u8 *candidate_weights = candidate._weights.data();
        for (const auto &[block_x, block_z] : touched_weight_blocks)
        {
            const auto rect = BlockRect(block_x, block_z, source._weight_resolution);
            bool changed = false;
            for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
            {
                const size_t row_base = size_t(z) * source._weight_resolution.x;
                for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                {
                    const size_t index = (row_base + x) * 4u;
                    if (std::memcmp(source_weights + index, candidate_weights + index, 4u) == 0)
                        continue;
                    ++changes._changed_weight_texels;
                    Include(changes._dirty_weight_texels, x, z);
                    changed = true;
                }
            }
            if (changed)
            {
                changes._dirty_weight_blocks.push_back(rect);
                add_tiles(rect, false, tiles);
            }
        }
        for (const auto &[mask_guid, blocks] : touched_mask_blocks)
        {
            const auto *mask = FindTerrainMask(candidate, mask_guid);
            const auto *old = FindTerrainMask(source, mask_guid);
            changes._mask_metadata_changed = changes._mask_metadata_changed || !mask || !old || mask->_name != old->_name || mask->_protected != old->_protected;
            if (!mask)
                continue;
            for (const auto &[block_x, block_z] : blocks)
            {
                const auto rect = BlockRect(block_x, block_z, source._weight_resolution);
                bool changed = false;
                for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
                {
                    for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                    {
                        const size_t index = size_t(z) * source._weight_resolution.x + x;
                        if ((old ? old->_values[index] : 0u) == mask->_values[index])
                            continue;
                        ++changes._changed_mask_texels;
                        Include(changes._dirty_mask_texels, x, z);
                        changed = true;
                    }
                }
                if (changed)
                {
                    changes._dirty_mask_blocks.push_back({mask_guid, rect});
                    add_tiles(rect, false, tiles);
                }
            }
        }
        for (const auto &[x, z] : tiles)
            changes._affected_tiles.push_back({x, z});
        output = std::move(candidate);
        result = std::move(changes);
        if (error)
            error->clear();
        return true;
    }

    bool ApplyTerrainOperationsIncremental(TerrainData &working, std::span<const TerrainOperation> operations,
                                           TerrainEditResult &result, String *error, const TerrainEditBudget &budget)
    {
        const bool has_protected_masks = !budget._allow_protected &&
            std::any_of(working._masks.begin(), working._masks.end(), [](const auto &mask) { return mask._protected; });
        const bool has_generate_mask = std::any_of(operations.begin(), operations.end(),
            [](const auto &op) { return op._kind == ETerrainOperation::kGenerateMask; });
        if (has_protected_masks || has_generate_mask)
        {
            TerrainData candidate;
            if (!ApplyTerrainOperations(working, operations, candidate, result, error, budget))
                return false;
            working = std::move(candidate);
            return true;
        }
        if (!ValidateTerrainMetadata(working, error) || !ValidateOperationsAndBudget(working, operations, budget, error))
            return false;

        std::set<std::pair<u32, u32>> touched_height_blocks;
        std::set<std::pair<u32, u32>> touched_weight_blocks;
        struct OpDispatch
        {
            const TerrainOperation *_op = nullptr;
            TerrainEditRect _rect;
            bool _weights = false;
        };
        Vector<OpDispatch> dispatches;
        dispatches.reserve(operations.size());
        for (const auto &op : operations)
        {
            if (!op._enabled || op._strength == 0.0f)
                continue;
            const bool weights = op._kind == ETerrainOperation::kPaintLayer || op._kind == ETerrainOperation::kPaintByRule;
            const auto rect = GridBounds(op._region, working, weights);
            if (rect.Empty())
                continue;
            if (weights)
                IncludeBlocks(rect, touched_weight_blocks);
            else
                IncludeBlocks(rect, touched_height_blocks);
            dispatches.push_back({&op, rect, weights});
        }

        struct SavedBlock
        {
            TerrainEditRect _rect;
            Vector<u8> _bytes;
        };
        Vector<SavedBlock> saved_height_blocks;
        saved_height_blocks.reserve(touched_height_blocks.size());
        for (const auto &[block_x, block_z] : touched_height_blocks)
        {
            SavedBlock block;
            block._rect = BlockRect(block_x, block_z, working._height_resolution);
            const u32 width = block._rect._maximum.x - block._rect._minimum.x;
            const u32 height = block._rect._maximum.y - block._rect._minimum.y;
            const size_t row_bytes = size_t(width) * sizeof(f32);
            block._bytes.resize(row_bytes * height);
            for (u32 row = 0u; row < height; ++row)
            {
                const size_t src_offset = size_t(block._rect._minimum.y + row) * working._height_resolution.x + block._rect._minimum.x;
                std::memcpy(block._bytes.data() + size_t(row) * row_bytes, working._heights.data() + src_offset, row_bytes);
            }
            saved_height_blocks.push_back(std::move(block));
        }

        Vector<SavedBlock> saved_weight_blocks;
        saved_weight_blocks.reserve(touched_weight_blocks.size());
        for (const auto &[block_x, block_z] : touched_weight_blocks)
        {
            SavedBlock block;
            block._rect = BlockRect(block_x, block_z, working._weight_resolution);
            const u32 width = block._rect._maximum.x - block._rect._minimum.x;
            const u32 height = block._rect._maximum.y - block._rect._minimum.y;
            const size_t row_bytes = size_t(width) * 4u;
            block._bytes.resize(row_bytes * height);
            for (u32 row = 0u; row < height; ++row)
            {
                const size_t src_offset = (size_t(block._rect._minimum.y + row) * working._weight_resolution.x + block._rect._minimum.x) * 4u;
                std::memcpy(block._bytes.data() + size_t(row) * row_bytes, working._weights.data() + src_offset, row_bytes);
            }
            saved_weight_blocks.push_back(std::move(block));
        }

        const auto rollback = [&]()
        {
            for (const auto &block : saved_height_blocks)
            {
                const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                const size_t row_bytes = size_t(width) * sizeof(f32);
                for (u32 row = 0u; row < height; ++row)
                {
                    const size_t dst_offset = size_t(block._rect._minimum.y + row) * working._height_resolution.x + block._rect._minimum.x;
                    std::memcpy(working._heights.data() + dst_offset, block._bytes.data() + size_t(row) * row_bytes, row_bytes);
                }
            }
            for (const auto &block : saved_weight_blocks)
            {
                const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                const size_t row_bytes = size_t(width) * 4u;
                for (u32 row = 0u; row < height; ++row)
                {
                    const size_t dst_offset = (size_t(block._rect._minimum.y + row) * working._weight_resolution.x + block._rect._minimum.x) * 4u;
                    std::memcpy(working._weights.data() + dst_offset, block._bytes.data() + size_t(row) * row_bytes, row_bytes);
                }
            }
        };

        bool touched_mask_metadata = false;
        for (const auto &dispatch : dispatches)
        {
            if (!ApplySingleOperationToData(working, *dispatch._op, dispatch._rect, dispatch._weights, touched_mask_metadata, error))
            {
                rollback();
                return false;
            }
        }

        TerrainEditResult changes;
        std::set<std::pair<u32, u32>> tiles;
        const auto add_tiles = [&](const TerrainEditRect &rect, bool heights)
        {
            if (rect.Empty())
                return;
            for (const auto tile : TerrainDirtyTiles(working, rect._minimum, {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights))
                tiles.emplace(tile.x, tile.y);
        };

        const f32 *working_heights = working._heights.data();
        for (const auto &block : saved_height_blocks)
        {
            const u32 width = block._rect._maximum.x - block._rect._minimum.x;
            const auto *before_heights = reinterpret_cast<const f32 *>(block._bytes.data());
            bool changed = false;
            for (u32 z = block._rect._minimum.y; z < block._rect._maximum.y; ++z)
            {
                const size_t row_base = size_t(z) * working._height_resolution.x;
                const size_t saved_row = size_t(z - block._rect._minimum.y) * width;
                for (u32 x = block._rect._minimum.x; x < block._rect._maximum.x; ++x)
                {
                    const f32 after_val = working_heights[row_base + x];
                    if (!std::isfinite(after_val) || std::abs(after_val) > 10000.0f)
                    {
                        rollback();
                        return Fail(error, "heights[" + std::to_string(x) + "," + std::to_string(z) +
                                               "]: must be finite and within [-10000,10000]");
                    }
                    const f32 before_val = before_heights[saved_row + (x - block._rect._minimum.x)];
                    if (std::bit_cast<u32>(before_val) == std::bit_cast<u32>(after_val))
                        continue;
                    ++changes._changed_samples;
                    Include(changes._dirty_height_samples, x, z);
                    changed = true;
                }
            }
            if (changed)
            {
                changes._dirty_height_blocks.push_back(block._rect);
                add_tiles(block._rect, true);
            }
        }

        const u8 *working_weights = working._weights.data();
        for (const auto &block : saved_weight_blocks)
        {
            const u32 width = block._rect._maximum.x - block._rect._minimum.x;
            const u8 *before_weights = block._bytes.data();
            bool changed = false;
            for (u32 z = block._rect._minimum.y; z < block._rect._maximum.y; ++z)
            {
                const size_t row_base = size_t(z) * working._weight_resolution.x;
                const size_t saved_row = size_t(z - block._rect._minimum.y) * width;
                for (u32 x = block._rect._minimum.x; x < block._rect._maximum.x; ++x)
                {
                    const size_t after_offset = (row_base + x) * 4u;
                    const size_t before_offset = (saved_row + (x - block._rect._minimum.x)) * 4u;
                    if (std::memcmp(before_weights + before_offset, working_weights + after_offset, 4u) == 0)
                        continue;
                    ++changes._changed_weight_texels;
                    Include(changes._dirty_weight_texels, x, z);
                    changed = true;
                }
            }
            if (changed)
            {
                changes._dirty_weight_blocks.push_back(block._rect);
                add_tiles(block._rect, false);
            }
        }

        for (const auto &[x, z] : tiles)
            changes._affected_tiles.push_back({x, z});
        result = std::move(changes);
        if (error)
            error->clear();
        return true;
    }

    namespace
    {
        struct TerrainBrushDispatch
        {
            const TerrainStrokeSample *_sample = nullptr;
            TerrainEditRect _rect;
        };

        bool ApplyTerrainBrushSamplesInPlace(TerrainData &working, const TerrainBrushSettings &settings,
                                             std::span<const TerrainStrokeSample> samples, TerrainBrushAccumulator &accumulator,
                                             TerrainEditResult &result, String *error, const TerrainEditBudget &budget)
        {
            if (!ValidateTerrainMetadata(working, error) || !ValidateTerrainBrushSettings(settings, working, error))
                return false;
            if (samples.size() > 65536u)
                return Fail(error, "Terrain brush batch exceeds the 65536 sample safety limit");
            const bool paint = settings._tool == ETerrainBrushTool::kPaint;
            const auto resolution = paint ? working._weight_resolution : working._height_resolution;
            const f64 dx = working._size.x / f64(paint ? resolution.x : resolution.x - 1u);
            const f64 dz = working._size.y / f64(paint ? resolution.y : resolution.y - 1u);
            const f64 offset = paint ? 0.5 : 0.0;
            Vector<TerrainBrushDispatch> dispatches;
            dispatches.reserve(samples.size());
            std::set<std::pair<u32, u32>> touched_height_blocks;
            std::set<std::pair<u32, u32>> touched_weight_blocks;
            u64 visits = 0u;
            for (const auto &sample : samples)
            {
                if (!Finite(sample._position) || sample._position.x < 0.0f || sample._position.y < 0.0f ||
                    sample._position.x > working._size.x || sample._position.y > working._size.y ||
                    !Finite(sample._duration) || sample._duration <= 0.0f || sample._duration > 1.0f || (sample._flags & ~1u) != 0u)
                    return Fail(error, "Terrain brush sample position, duration or flags are invalid");
                const auto rect = BrushBounds(settings, sample._position, working, paint);
                if (rect.Empty())
                {
                    dispatches.push_back({&sample, {}});
                    continue;
                }
                const u64 sample_visits = u64(rect._maximum.x - rect._minimum.x) * (rect._maximum.y - rect._minimum.y);
                if (sample_visits > budget._max_footprint || visits > budget._max_footprint - sample_visits)
                    return Fail(error, "Terrain brush visit footprint exceeds the edit budget");
                visits += sample_visits;
                IncludeBlocks(rect, paint ? touched_weight_blocks : touched_height_blocks);
                dispatches.push_back({&sample, rect});
            }
            u64 accumulator_bytes = 0u;
            for (const auto &[key, values] : accumulator._weight_blocks)
            {
                static_cast<void>(key);
                accumulator_bytes += values.size() * sizeof(f32);
            }
            if (paint)
            {
                const u64 block_bytes = u64(kTerrainEditBlockSize) * kTerrainEditBlockSize * 4u * sizeof(f32);
                u64 new_blocks = 0u;
                for (const auto &key : touched_weight_blocks)
                    new_blocks += accumulator._weight_blocks.contains(key) ? 0u : 1u;
                if (accumulator_bytes > budget._max_working_bytes ||
                    new_blocks > (budget._max_working_bytes - accumulator_bytes) / block_bytes)
                    return Fail(error, "Terrain brush paint accumulator exceeds the working-memory budget");
            }

            struct SavedBlock
            {
                TerrainEditRect _rect;
                Vector<u8> _bytes;
            };
            Vector<SavedBlock> saved_height_blocks;
            for (const auto &[block_x, block_z] : touched_height_blocks)
            {
                SavedBlock block;
                block._rect = BlockRect(block_x, block_z, working._height_resolution);
                const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                const size_t row_bytes = size_t(width) * sizeof(f32);
                block._bytes.resize(row_bytes * height);
                for (u32 row = 0u; row < height; ++row)
                {
                    const size_t source = size_t(block._rect._minimum.y + row) * working._height_resolution.x + block._rect._minimum.x;
                    std::memcpy(block._bytes.data() + size_t(row) * row_bytes, working._heights.data() + source, row_bytes);
                }
                saved_height_blocks.push_back(std::move(block));
            }
            Vector<SavedBlock> saved_weight_blocks;
            for (const auto &[block_x, block_z] : touched_weight_blocks)
            {
                SavedBlock block;
                block._rect = BlockRect(block_x, block_z, working._weight_resolution);
                const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                const size_t row_bytes = size_t(width) * 4u;
                block._bytes.resize(row_bytes * height);
                for (u32 row = 0u; row < height; ++row)
                {
                    const size_t source = (size_t(block._rect._minimum.y + row) * working._weight_resolution.x + block._rect._minimum.x) * 4u;
                    std::memcpy(block._bytes.data() + size_t(row) * row_bytes, working._weights.data() + source, row_bytes);
                }
                saved_weight_blocks.push_back(std::move(block));
            }
            const auto rollback = [&]()
            {
                for (const auto &block : saved_height_blocks)
                {
                    const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                    const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                    const size_t row_bytes = size_t(width) * sizeof(f32);
                    for (u32 row = 0u; row < height; ++row)
                    {
                        const size_t target = size_t(block._rect._minimum.y + row) * working._height_resolution.x + block._rect._minimum.x;
                        std::memcpy(working._heights.data() + target, block._bytes.data() + size_t(row) * row_bytes, row_bytes);
                    }
                }
                for (const auto &block : saved_weight_blocks)
                {
                    const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                    const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                    const size_t row_bytes = size_t(width) * 4u;
                    for (u32 row = 0u; row < height; ++row)
                    {
                        const size_t target = (size_t(block._rect._minimum.y + row) * working._weight_resolution.x + block._rect._minimum.x) * 4u;
                        std::memcpy(working._weights.data() + target, block._bytes.data() + size_t(row) * row_bytes, row_bytes);
                    }
                }
            };

            const u32 height_width = working._height_resolution.x;
            const u32 height_count = working._height_resolution.y;
            const u32 layer_count = static_cast<u32>(working._layers.size());
            const i32 configured_layer = paint ? LayerIndex(working, settings._layer) : 0;
            const u32 smooth_rx = static_cast<u32>(std::ceil(settings._smooth_radius / (working._size.x / (height_width - 1u))));
            const u32 smooth_rz = static_cast<u32>(std::ceil(settings._smooth_radius /
                (working._size.y / (working._height_resolution.y - 1u))));
            for (const auto &dispatch : dispatches)
            {
                const auto &sample = *dispatch._sample;
                const auto &rect = dispatch._rect;
                if (rect.Empty())
                    continue;
                const u32 width = rect._maximum.x - rect._minimum.x;
                const u32 height = rect._maximum.y - rect._minimum.y;
                const u32 rx = std::min(smooth_rx, height_width - 1u);
                const u32 rz = std::min(smooth_rz, height_count - 1u);
                const u32 read_z0 = rect._minimum.y > rz ? rect._minimum.y - rz : 0u;
                const u32 read_z1 = std::min(height_count, rect._maximum.y + rz);
                Vector<f64> horizontal_prefix;
                Vector<f32> horizontal;
                Vector<f64> vertical_prefix;
                Vector<f32> smooth_targets;
                if (!paint && settings._tool == ETerrainBrushTool::kSmooth)
                {
                    horizontal_prefix.resize(size_t(height_width) + 1u);
                    horizontal.resize(size_t(width) * (read_z1 - read_z0));
                    smooth_targets.resize(size_t(width) * height);
                    for (u32 z = read_z0; z < read_z1; ++z)
                    {
                        horizontal_prefix[0] = 0.0;
                        const size_t row = size_t(z) * height_width;
                        for (u32 x = 0u; x < height_width; ++x)
                            horizontal_prefix[x + 1u] = horizontal_prefix[x] + working._heights[row + x];
                        for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                        {
                            const u32 x0 = x > rx ? x - rx : 0u;
                            const u32 x1 = std::min(height_width, x + rx + 1u);
                            horizontal[size_t(z - read_z0) * width + (x - rect._minimum.x)] =
                                static_cast<f32>((horizontal_prefix[x1] - horizontal_prefix[x0]) / (x1 - x0));
                        }
                    }
                    vertical_prefix.resize(size_t(read_z1 - read_z0) + 1u);
                    for (u32 local_x = 0u; local_x < width; ++local_x)
                    {
                        vertical_prefix[0] = 0.0;
                        for (u32 read_z = read_z0; read_z < read_z1; ++read_z)
                        {
                            const size_t horizontal_index = size_t(read_z - read_z0) * width + local_x;
                            vertical_prefix[read_z - read_z0 + 1u] = vertical_prefix[read_z - read_z0] + horizontal[horizontal_index];
                        }
                        for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
                        {
                            const u32 z0 = z > rz ? z - rz : 0u;
                            const u32 z1 = std::min(height_count, z + rz + 1u);
                            smooth_targets[size_t(z - rect._minimum.y) * width + local_x] =
                                static_cast<f32>((vertical_prefix[z1 - read_z0] - vertical_prefix[z0 - read_z0]) / (z1 - z0));
                        }
                    }
                }
                const bool reverse = (sample._flags & static_cast<u8>(ETerrainStrokeSampleFlag::kReverse)) != 0u;
                const f32 direction = reverse ? -1.0f : 1.0f;
                const f32 paint_alpha_base = settings._response_rate * settings._strength * sample._duration;
                const f32 dx_sample = static_cast<f32>(dx), dz_sample = static_cast<f32>(dz);
                for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
                {
                    for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                    {
                        const f32 px = static_cast<f32>((x + offset) * dx_sample);
                        const f32 pz = static_cast<f32>((z + offset) * dz_sample);
                        const f32 influence = EvaluateTerrainBrushWeight(std::hypot(px - sample._position.x, pz - sample._position.y), settings);
                        if (influence <= 0.0f)
                            continue;
                        const f32 alpha = 1.0f - std::exp(-paint_alpha_base * influence);
                        if (paint)
                        {
                            const auto block_key = std::pair{x / kTerrainEditBlockSize, z / kTerrainEditBlockSize};
                            auto [block_it, inserted] = accumulator._weight_blocks.try_emplace(block_key);
                            if (inserted)
                            {
                                block_it->second.resize(size_t(kTerrainEditBlockSize) * kTerrainEditBlockSize * 4u, 0.0f);
                                const u32 block_x0 = block_key.first * kTerrainEditBlockSize;
                                const u32 block_z0 = block_key.second * kTerrainEditBlockSize;
                                for (u32 local_z = 0u; local_z < kTerrainEditBlockSize && block_z0 + local_z < working._weight_resolution.y; ++local_z)
                                {
                                    for (u32 local_x = 0u; local_x < kTerrainEditBlockSize && block_x0 + local_x < working._weight_resolution.x; ++local_x)
                                    {
                                        const size_t source = (size_t(block_z0 + local_z) * working._weight_resolution.x + block_x0 + local_x) * 4u;
                                        const size_t target = (size_t(local_z) * kTerrainEditBlockSize + local_x) * 4u;
                                        for (u32 layer = 0u; layer < layer_count; ++layer)
                                            block_it->second[target + layer] = working._weights[source + layer] / 255.0f;
                                    }
                                }
                            }
                            const size_t cell = (size_t(z % kTerrainEditBlockSize) * kTerrainEditBlockSize + x % kTerrainEditBlockSize) * 4u;
                            const u32 target_layer = reverse ? 0u : static_cast<u32>(configured_layer);
                            std::array<f32, 4> value{};
                            for (u32 layer = 0u; layer < layer_count; ++layer)
                            {
                                f32 &weight = block_it->second[cell + layer];
                                weight = std::lerp(weight, layer == target_layer ? 1.0f : 0.0f, alpha);
                                value[layer] = weight;
                            }
                            std::array<u8, 4> quantized{};
                            if (!QuantizeTerrainWeights(value, layer_count, quantized))
                            {
                                rollback();
                                return Fail(error, "Terrain brush Paint weight quantization failed");
                            }
                            std::memcpy(working._weights.data() + (size_t(z) * working._weight_resolution.x + x) * 4u,
                                        quantized.data(), quantized.size());
                        }
                        else
                        {
                            const size_t index = size_t(z) * height_width + x;
                            f32 &height_value = working._heights[index];
                            if (settings._tool == ETerrainBrushTool::kSculpt)
                                height_value += influence * settings._strength * settings._height_rate * sample._duration * direction;
                            else if (settings._tool == ETerrainBrushTool::kFlatten)
                                height_value = std::lerp(height_value, settings._target_height, alpha);
                            else
                            {
                                const f32 target = smooth_targets[size_t(z - rect._minimum.y) * width + (x - rect._minimum.x)];
                                height_value = std::lerp(height_value, target, alpha);
                            }
                        }
                    }
                }
            }

            TerrainEditResult changes;
            std::set<std::pair<u32, u32>> tiles;
            const auto add_tiles = [&](const TerrainEditRect &rect, bool heights)
            {
                if (rect.Empty())
                    return;
                for (const auto tile : TerrainDirtyTiles(working, rect._minimum,
                    {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights))
                    tiles.emplace(tile.x, tile.y);
            };
            for (const auto &block : saved_height_blocks)
            {
                const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                const auto *before = reinterpret_cast<const f32 *>(block._bytes.data());
                bool changed = false;
                for (u32 local_z = 0u; local_z < height; ++local_z)
                {
                    for (u32 local_x = 0u; local_x < width; ++local_x)
                    {
                        const u32 x = block._rect._minimum.x + local_x;
                        const u32 z = block._rect._minimum.y + local_z;
                        const f32 after = working._heights[size_t(z) * height_width + x];
                        if (!Finite(after) || std::abs(after) > 10000.0f)
                        {
                            rollback();
                            return Fail(error, "Terrain brush height is non-finite or outside [-10000,10000]");
                        }
                        if (std::bit_cast<u32>(before[size_t(local_z) * width + local_x]) == std::bit_cast<u32>(after))
                            continue;
                        ++changes._changed_samples;
                        Include(changes._dirty_height_samples, x, z);
                        changed = true;
                    }
                }
                if (changed)
                {
                    changes._dirty_height_blocks.push_back(block._rect);
                    add_tiles(block._rect, true);
                }
            }
            for (const auto &block : saved_weight_blocks)
            {
                const u32 width = block._rect._maximum.x - block._rect._minimum.x;
                const u32 height = block._rect._maximum.y - block._rect._minimum.y;
                bool changed = false;
                for (u32 local_z = 0u; local_z < height; ++local_z)
                {
                    for (u32 local_x = 0u; local_x < width; ++local_x)
                    {
                        const u32 x = block._rect._minimum.x + local_x;
                        const u32 z = block._rect._minimum.y + local_z;
                        const size_t source = (size_t(local_z) * width + local_x) * 4u;
                        const size_t target = (size_t(z) * working._weight_resolution.x + x) * 4u;
                        if (std::memcmp(block._bytes.data() + source, working._weights.data() + target, 4u) == 0)
                            continue;
                        ++changes._changed_weight_texels;
                        Include(changes._dirty_weight_texels, x, z);
                        changed = true;
                    }
                }
                if (changed)
                {
                    changes._dirty_weight_blocks.push_back(block._rect);
                    add_tiles(block._rect, false);
                }
            }
            for (const auto &[tile_x, tile_z] : tiles)
                changes._affected_tiles.push_back({tile_x, tile_z});
            result = std::move(changes);
            if (error)
                error->clear();
            return true;
        }
    }

    bool ApplyTerrainBrushSamplesIncremental(TerrainData &working, const TerrainBrushSettings &settings,
                                              std::span<const TerrainStrokeSample> samples,
                                              TerrainBrushAccumulator &accumulator, TerrainEditResult &result,
                                              String *error, const TerrainEditBudget &budget)
    {
        if (samples.empty())
        {
            result = {};
            if (error)
                error->clear();
            return true;
        }
        TerrainBrushAccumulator candidate_accumulator = accumulator;
        const bool has_protected_masks = !budget._allow_protected &&
            std::any_of(working._masks.begin(), working._masks.end(), [](const TerrainMask &mask) { return mask._protected; });
        if (has_protected_masks)
        {
            TerrainData candidate = working;
            TerrainEditResult candidate_result;
            if (!ApplyTerrainBrushSamplesInPlace(candidate, settings, samples, candidate_accumulator, candidate_result, error, budget) ||
                !ValidateTerrainProtectedChanges(working, candidate, false, error))
                return false;
            working = std::move(candidate);
            accumulator = std::move(candidate_accumulator);
            result = std::move(candidate_result);
            return true;
        }
        if (!ApplyTerrainBrushSamplesInPlace(working, settings, samples, candidate_accumulator, result, error, budget))
            return false;
        accumulator = std::move(candidate_accumulator);
        return true;
    }

    bool ApplyTerrainBrushStroke(const TerrainData &source, const TerrainBrushStroke &stroke, TerrainData &output,
                                 TerrainEditResult &result, String *error, const TerrainEditBudget &budget)
    {
        if (!ValidateTerrainBrushStroke(stroke, source, error))
            return false;
        TerrainData candidate = source;
        TerrainBrushAccumulator accumulator;
        TerrainEditResult changes;
        if (!ApplyTerrainBrushSamplesIncremental(candidate, stroke._settings, stroke._samples, accumulator, changes, error, budget))
            return false;
        output = std::move(candidate);
        result = std::move(changes);
        return true;
    }

    TerrainRecipe UpgradeTerrainRecipe(const TerrainRecipeV1 &legacy)
    {
        TerrainRecipe recipe;
        auto base = std::make_shared<TerrainRecipeBase>();
        base->_data = legacy._base;
        base->_content_hash = legacy._base_hash;
        recipe._base = std::move(base);
        recipe._baked_content_hash = legacy._baked_content_hash;
        for (const auto &operation : legacy._operations)
        {
            auto record = std::make_shared<TerrainRecipeRecord>();
            record->_id = operation._id;
            record->_enabled = operation._enabled;
            auto migrated_operation = operation;
            migrated_operation._enabled = true;
            record->_operations.push_back(std::move(migrated_operation));
            recipe._records.push_back(std::move(record));
        }
        return recipe;
    }

    bool ExportTerrainRecipeV1(const TerrainRecipe &recipe, TerrainRecipeV1 &legacy, String *error)
    {
        if (recipe._version != 3u || recipe._algorithm_version != kTerrainAuthoringVersion || !recipe._base ||
            recipe._base->_content_hash == 0u || recipe._base->_content_hash != TerrainContentHash(recipe._base->_data))
            return Fail(error, "Terrain recipe cannot be exported: invalid immutable base or version");
        TerrainRecipeV1 candidate;
        candidate._base = recipe._base->_data;
        candidate._base_hash = recipe._base->_content_hash;
        candidate._baked_content_hash = recipe._baked_content_hash;
        for (const auto &record : recipe._records)
        {
            if (!record)
                return Fail(error, "Terrain recipe contains a missing record");
            if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
                return Fail(error, "Terrain Recipe v1 export cannot represent BrushStroke records");
            if (record->_kind == TerrainRecipeRecord::EKind::kLayerConfig)
                return Fail(error, "Terrain Recipe v1 export cannot represent LayerConfig records");
            for (const auto &operation : record->_operations)
            {
                auto legacy_operation = operation;
                legacy_operation._enabled = legacy_operation._enabled && record->_enabled;
                candidate._operations.push_back(std::move(legacy_operation));
            }
        }
        legacy = std::move(candidate);
        if (error)
            error->clear();
        return true;
    }

    bool FlattenTerrainRecipe(const TerrainRecipe &recipe, Vector<TerrainOperation> &operations, String *error)
    {
        if (recipe._version != 3u || !recipe._base)
            return Fail(error, "Terrain recipe cannot be flattened: invalid version or base");
        Vector<TerrainOperation> candidate;
        for (const auto &record : recipe._records)
        {
            if (!record)
                return Fail(error, "Terrain recipe contains a missing record");
            if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
                return Fail(error, "Terrain recipe contains BrushStroke records that cannot be flattened into legacy operations");
            if (record->_kind == TerrainRecipeRecord::EKind::kLayerConfig)
                return Fail(error, "Terrain recipe contains LayerConfig records that cannot be flattened into legacy operations");
            for (const auto &operation : record->_operations)
            {
                auto flattened = operation;
                flattened._enabled = flattened._enabled && record->_enabled;
                candidate.push_back(std::move(flattened));
            }
        }
        operations = std::move(candidate);
        if (error)
            error->clear();
        return true;
    }

    bool ReplayTerrainRecipe(const TerrainRecipe &recipe, TerrainData &output, TerrainEditResult &result, String *error,
                             const TerrainEditBudget &budget)
    {
        if (recipe._version != 3u || recipe._algorithm_version != kTerrainAuthoringVersion || !recipe._base ||
            recipe._base->_content_hash == 0u || recipe._base->_content_hash != TerrainContentHash(recipe._base->_data) ||
            recipe._records.size() > 16384u)
            return Fail(error, "Terrain recipe version or immutable base hash mismatch");
        const TerrainData &base_data = recipe._base->_data;
        u64 operation_count = 0u, brush_sample_count = 0u, total_visits = 0u;
        std::set<Guid> record_ids, operation_ids;
        u64 potential_protected_masks = 0u;
        for (const auto &mask : base_data._masks)
            potential_protected_masks += mask._protected ? 1u : 0u;
        for (const auto &record : recipe._records)
        {
            if (!record)
                continue;
            for (const auto &operation : record->_operations)
            {
                if (operation._kind == ETerrainOperation::kGenerateMask && operation._mask_protected)
                    ++potential_protected_masks;
            }
        }
        potential_protected_masks = std::min<u64>(8u, potential_protected_masks);
        for (const auto &record : recipe._records)
        {
            if (!record || !record->_id.IsValid() || !record_ids.insert(record->_id).second)
                return Fail(error, "Terrain recipe record identity is invalid or duplicated");
            if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
            {
                if (!record->_operations.empty() || !ValidateTerrainBrushStroke(record->_brush_stroke, base_data, error))
                    return Fail(error, "Terrain recipe BrushStroke payload is invalid");
                const auto &stroke = record->_brush_stroke;
                if (brush_sample_count > 1'000'000u - stroke._samples.size())
                    return Fail(error, "Terrain recipe cumulative brush sample limit exceeded");
                brush_sample_count += stroke._samples.size();
                if (!record->_enabled)
                    continue;
                for (const auto &sample : stroke._samples)
                {
                    const bool weights = stroke._settings._tool == ETerrainBrushTool::kPaint;
                    const auto rect = BrushBounds(stroke._settings, sample._position, base_data, weights);
                    if (rect.Empty())
                        continue;
                    u64 visits = u64(rect._maximum.x - rect._minimum.x) * (rect._maximum.y - rect._minimum.y);
                    if (stroke._settings._tool == ETerrainBrushTool::kSmooth)
                    {
                        const u32 rx = std::min(base_data._height_resolution.x - 1u, static_cast<u32>(std::ceil(
                            stroke._settings._smooth_radius * (base_data._height_resolution.x - 1u) / base_data._size.x)));
                        const u32 rz = std::min(base_data._height_resolution.y - 1u, static_cast<u32>(std::ceil(
                            stroke._settings._smooth_radius * (base_data._height_resolution.y - 1u) / base_data._size.y)));
                        visits *= 1u + 2ull * rx + 2ull * rz;
                    }
                    if (!budget._allow_protected && potential_protected_masks != 0u)
                    {
                        u64 guard_width = rect._maximum.x - rect._minimum.x;
                        u64 guard_height = rect._maximum.y - rect._minimum.y;
                        if (!weights)
                        {
                            guard_width += rect._minimum.x > 0u ? 1u : 0u;
                            guard_height += rect._minimum.y > 0u ? 1u : 0u;
                        }
                        visits += guard_width * guard_height * potential_protected_masks *
                            (5u + 2u * std::max<size_t>(1u, base_data._masks.size() + 8u));
                    }
                    if (visits > budget._max_footprint || total_visits > budget._max_footprint - visits)
                        return Fail(error, "Terrain recipe total replay footprint exceeds budget");
                    total_visits += visits;
                }
                continue;
            }
            if (record->_kind == TerrainRecipeRecord::EKind::kLayerConfig)
            {
                if (!record->_operations.empty() || !record->_brush_stroke._samples.empty() || !record->_layer_guid.IsValid() ||
                    record->_layer_config._guid != record->_layer_guid)
                    return Fail(error, "Terrain recipe LayerConfig payload is invalid");
                TerrainData candidate = base_data;
                auto layer = std::find_if(candidate._layers.begin(), candidate._layers.end(),
                    [&](const TerrainLayer &item) { return item._guid == record->_layer_guid; });
                if (layer == candidate._layers.end())
                    return Fail(error, "Terrain recipe LayerConfig references a missing stable layer");
                *layer = record->_layer_config;
                if (!ValidateTerrainMetadata(candidate, error))
                    return Fail(error, "Terrain recipe LayerConfig metadata is invalid");
                continue;
            }
            if (record->_kind != TerrainRecipeRecord::EKind::kOperations || record->_brush_stroke._samples.size() != 0u ||
                record->_operations.empty() || record->_operations.size() > budget._max_operations ||
                operation_count > 1'000'000u - record->_operations.size())
                return Fail(error, "Terrain recipe record kind or replay operation limit is invalid");
            operation_count += record->_operations.size();
            if (brush_sample_count > 1'000'000u - operation_count)
                return Fail(error, "Terrain recipe total operation and brush sample limit exceeded");
            for (const auto &operation : record->_operations)
            {
                if (!ValidateOperation(operation, base_data, error) || !operation_ids.insert(operation._id).second)
                    return Fail(error, "Terrain recipe operation is invalid or duplicated across records");
                if (!record->_enabled || !operation._enabled || operation._strength == 0.0f)
                    continue;
                const bool weights = operation._kind == ETerrainOperation::kPaintLayer || operation._kind == ETerrainOperation::kPaintByRule ||
                    operation._kind == ETerrainOperation::kGenerateMask;
                const auto rect = GridBounds(operation._region, base_data, weights);
                if (rect.Empty())
                    continue;
                u64 visits = u64(rect._maximum.x - rect._minimum.x) * (rect._maximum.y - rect._minimum.y);
                if (operation._kind == ETerrainOperation::kSmooth)
                {
                    const u32 rx = std::min(base_data._height_resolution.x - 1u,
                        static_cast<u32>(std::ceil(operation._smooth_radius * (base_data._height_resolution.x - 1u) / base_data._size.x)));
                    const u32 rz = std::min(base_data._height_resolution.y - 1u,
                        static_cast<u32>(std::ceil(operation._smooth_radius * (base_data._height_resolution.y - 1u) / base_data._size.y)));
                    const u64 roi_width = rect._maximum.x - rect._minimum.x;
                    const u64 roi_height = rect._maximum.y - rect._minimum.y;
                    const u64 read_width = std::min<u64>(base_data._height_resolution.x, roi_width + 2ull * rx + 1u);
                    const u64 read_height = std::min<u64>(base_data._height_resolution.y, roi_height + 2ull * rz);
                    visits = (read_width * read_height + read_height * (2ull * rx + 1u + 2ull * roi_width) +
                              roi_width * (2ull * rz + 1u + 3ull * roi_height)) * operation._smooth_iterations;
                }
                if (operation._region._kind == ETerrainRegion::kPolyline)
                    visits *= operation._region._vertices.size() - 1u;
                if (operation._kind == ETerrainOperation::kPaintByRule)
                    visits *= std::max<size_t>(1u, operation._rules.size());
                if (!budget._allow_protected && potential_protected_masks != 0u)
                {
                    u64 guard_width = rect._maximum.x - rect._minimum.x;
                    u64 guard_height = rect._maximum.y - rect._minimum.y;
                    if (!weights)
                    {
                        guard_width += rect._minimum.x > 0u ? 1u : 0u;
                        guard_height += rect._minimum.y > 0u ? 1u : 0u;
                    }
                    visits += guard_width * guard_height * potential_protected_masks * (5u + 2u * std::max<size_t>(1u, base_data._masks.size() + 8u));
                }
                if (visits > budget._max_footprint || total_visits > budget._max_footprint - visits)
                    return Fail(error, "Terrain recipe total replay footprint exceeds budget");
                total_visits += visits;
            }
        }
        if (operation_count > 1'000'000u - brush_sample_count)
            return Fail(error, "Terrain recipe total operation and brush sample limit exceeded");
        TerrainData candidate = base_data;
        TerrainEditRect touched_heights, touched_weights, touched_masks;
        bool mask_metadata_changed = false;
        bool layer_metadata_changed = false;
        Vector<TerrainOperation> batch;
        batch.reserve(std::min<u32>(budget._max_operations, 4096u));
        const auto flush_batch = [&]()
        {
            if (batch.empty())
                return true;
            TerrainData next;
            TerrainEditResult batch_result;
            if (!ApplyTerrainOperations(candidate, batch, next, batch_result, error, budget))
                return false;
            candidate = std::move(next);
            IncludeRect(touched_heights, batch_result._dirty_height_samples);
            IncludeRect(touched_weights, batch_result._dirty_weight_texels);
            IncludeRect(touched_masks, batch_result._dirty_mask_texels);
            mask_metadata_changed = mask_metadata_changed || batch_result._mask_metadata_changed;
            batch.clear();
            return true;
        };
        for (const auto &record : recipe._records)
        {
            if (!record->_enabled)
                continue;
            if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
            {
                if (!flush_batch())
                    return false;
                TerrainData next;
                TerrainEditResult brush_result;
                if (!ApplyTerrainBrushStroke(candidate, record->_brush_stroke, next, brush_result, error, budget))
                    return false;
                candidate = std::move(next);
                IncludeRect(touched_heights, brush_result._dirty_height_samples);
                IncludeRect(touched_weights, brush_result._dirty_weight_texels);
                continue;
            }
            if (record->_kind == TerrainRecipeRecord::EKind::kLayerConfig)
            {
                if (!flush_batch())
                    return false;
                auto layer = std::find_if(candidate._layers.begin(), candidate._layers.end(),
                    [&](const TerrainLayer &item) { return item._guid == record->_layer_guid; });
                if (layer == candidate._layers.end())
                    return Fail(error, "Terrain recipe LayerConfig references a missing stable layer");
                const TerrainLayer previous = *layer;
                *layer = record->_layer_config;
                if (!ValidateTerrainMetadata(candidate, error))
                {
                    *layer = previous;
                    return false;
                }
                layer_metadata_changed = true;
                continue;
            }
            for (const auto &source_operation : record->_operations)
            {
                auto operation = source_operation;
                operation._enabled = operation._enabled && source_operation._enabled;
                batch.push_back(std::move(operation));
                if (batch.size() == budget._max_operations && !flush_batch())
                    return false;
            }
        }
        if (!flush_batch())
            return false;
        const u64 baked_hash = TerrainContentHash(candidate);
        if (recipe._baked_content_hash != 0u && recipe._baked_content_hash != baked_hash)
            return Fail(error, "Terrain recipe replay does not match its stored baked content hash");
        TerrainEditResult changes;
        changes._mask_metadata_changed = mask_metadata_changed;
        changes._layer_metadata_changed = layer_metadata_changed;
        const auto compare_heights = [&]
        {
            for (u32 z = touched_heights._minimum.y; z < touched_heights._maximum.y; ++z)
            {
                for (u32 x = touched_heights._minimum.x; x < touched_heights._maximum.x; ++x)
                {
                    const size_t index = size_t(z) * base_data._height_resolution.x + x;
                    if (std::bit_cast<u32>(base_data._heights[index]) != std::bit_cast<u32>(candidate._heights[index]))
                    {
                        ++changes._changed_samples;
                        Include(changes._dirty_height_samples, x, z);
                    }
                }
            }
        };
        compare_heights();
        for (u32 z = touched_weights._minimum.y; z < touched_weights._maximum.y; ++z)
        {
            for (u32 x = touched_weights._minimum.x; x < touched_weights._maximum.x; ++x)
            {
                const size_t index = (size_t(z) * base_data._weight_resolution.x + x) * 4u;
                if (!std::equal(base_data._weights.begin() + index, base_data._weights.begin() + index + 4u,
                                candidate._weights.begin() + index))
                {
                    ++changes._changed_weight_texels;
                    Include(changes._dirty_weight_texels, x, z);
                }
            }
        }
        for (const auto &mask : candidate._masks)
        {
            const auto *old = FindTerrainMask(base_data, mask._guid);
            changes._mask_metadata_changed = changes._mask_metadata_changed || !old || old->_name != mask._name || old->_protected != mask._protected;
            for (u32 z = touched_masks._minimum.y; z < touched_masks._maximum.y; ++z)
            {
                for (u32 x = touched_masks._minimum.x; x < touched_masks._maximum.x; ++x)
                {
                    const size_t index = size_t(z) * base_data._weight_resolution.x + x;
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
            for (const auto tile : TerrainDirtyTiles(candidate, rect._minimum,
                {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights))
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

    bool ReplayTerrainRecipe(const TerrainRecipeV1 &recipe, TerrainData &output, TerrainEditResult &result, String *error, const TerrainEditBudget &budget)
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
        u64 TerrainOperationRecipeEstimate(const TerrainOperation &operation)
        {
            return 4096u + u64(operation._stamp._heights.size()) * 32u + u64(operation._profile.size()) * 32u +
                u64(operation._region._vertices.size()) * 64u + u64(operation._rules.size()) * 512u +
                6u * (operation._stamp._source_reference.size() + operation._mask_name.size());
        }
        void WriteBrushStroke(JsonWriter &writer, const TerrainBrushStroke &stroke)
        {
            const auto &settings = stroke._settings;
            writer.StartObject();
            writer.Key("version"); writer.Uint(stroke._version);
            writer.Key("settings"); writer.StartObject();
            writer.Key("tool"); writer.Uint(static_cast<u32>(settings._tool));
            writer.Key("profile"); writer.Uint(static_cast<u32>(settings._profile));
            writer.Key("radius"); writer.Double(settings._radius);
            writer.Key("strength"); writer.Double(settings._strength);
            writer.Key("hardness"); writer.Double(settings._hardness);
            writer.Key("height_rate"); writer.Double(settings._height_rate);
            writer.Key("response_rate"); writer.Double(settings._response_rate);
            writer.Key("smooth_radius"); writer.Double(settings._smooth_radius);
            writer.Key("target_height"); writer.Double(settings._target_height);
            writer.Key("layer"); WriteString(writer, settings._layer.ToString());
            writer.EndObject();
            writer.Key("samples"); writer.StartArray();
            for (const auto &sample : stroke._samples)
            {
                writer.StartObject();
                writer.Key("position"); WriteVector(writer, sample._position);
                writer.Key("duration"); writer.Double(sample._duration);
                writer.Key("flags"); writer.Uint(sample._flags);
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
        }
        void WriteBase(JsonWriter &writer, const TerrainData &data, const Vector<u8> &payload, bool include_payload_hex = true)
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
            if (include_payload_hex)
            {
                writer.Key("payload_hex"); WriteString(writer, HexBytes(payload));
            }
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
        TerrainBrushSettings ReadBrushSettings(const rapidjson::Value &value)
        {
            TerrainBrushSettings settings;
            const u32 tool = ReadU32(Member(value, "tool"));
            const u32 profile = ReadU32(Member(value, "profile"));
            if (tool > static_cast<u32>(ETerrainBrushTool::kPaint) || profile > static_cast<u32>(ETerrainBrushProfile::kTip))
                throw std::runtime_error("Unknown terrain brush tool or profile");
            settings._tool = static_cast<ETerrainBrushTool>(tool);
            settings._profile = static_cast<ETerrainBrushProfile>(profile);
            settings._radius = ReadFloat(Member(value, "radius"));
            settings._strength = ReadFloat(Member(value, "strength"));
            settings._hardness = ReadFloat(Member(value, "hardness"));
            settings._height_rate = ReadFloat(Member(value, "height_rate"));
            settings._response_rate = ReadFloat(Member(value, "response_rate"));
            settings._smooth_radius = ReadFloat(Member(value, "smooth_radius"));
            settings._target_height = ReadFloat(Member(value, "target_height"));
            settings._layer = Guid(ReadString(Member(value, "layer")));
            return settings;
        }
        TerrainBrushStroke ReadBrushStroke(const rapidjson::Value &value)
        {
            TerrainBrushStroke stroke;
            stroke._version = ReadU32(Member(value, "version"));
            stroke._settings = ReadBrushSettings(Member(value, "settings"));
            const auto &samples = RequireJsonArray(Member(value, "samples"), 65536u);
            stroke._samples.reserve(samples.Size());
            for (const auto &row : samples.GetArray())
            {
                TerrainStrokeSample sample;
                sample._position = ReadVector(Member(row, "position"));
                sample._duration = ReadFloat(Member(row, "duration"));
                const u32 flags = ReadU32(Member(row, "flags"));
                if (flags > 255u)
                    throw std::runtime_error("Terrain brush sample flags exceed uint8");
                sample._flags = static_cast<u8>(flags);
                stroke._samples.push_back(sample);
            }
            return stroke;
        }
        TerrainData ReadBase(const rapidjson::Value &value, std::span<const u8> binary_payload = {})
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
            Vector<u8> bytes;
            if (!binary_payload.empty())
                bytes.assign(binary_payload.begin(), binary_payload.end());
            else
            {
                const auto &payload = Member(value, "payload_hex");
                if (!payload.IsString())
                    throw std::runtime_error("Terrain recipe base payload missing");
                const u64 expected_bytes = payload.GetStringLength() / 2u;
                if ((payload.GetStringLength() & 1u) != 0u || expected_bytes * 2u > kMaxRecipeBytes)
                    throw std::runtime_error("Terrain recipe base payload missing or length invalid");
                bytes.resize(static_cast<size_t>(expected_bytes));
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
            }
            if (bytes.size() < kTerrainPayloadHeaderBytes + height_count * sizeof(f32) + weight_bytes ||
                bytes.size() > kTerrainMaxPayloadBytes + kTerrainPayloadHeaderBytes)
                throw std::runtime_error("Terrain recipe base payload length invalid");
            if (!DeserializeTerrainPayload(bytes, data))
                throw std::runtime_error("Terrain recipe base payload corrupt");
            return data;
        }
    }

    bool SerializeTerrainRecipe(const TerrainRecipeV1 &recipe, String &json, String *error)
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

    bool DeserializeTerrainRecipe(StringView json, TerrainRecipeV1 &recipe, String *error)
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
            TerrainRecipeV1 candidate;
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

    bool SerializeTerrainRecipeSidecar(const TerrainRecipe &recipe, Vector<u8> &bytes, String *error)
    {
        if (recipe._version != 3u || recipe._algorithm_version != kTerrainAuthoringVersion || !recipe._base ||
            recipe._base->_content_hash == 0u || recipe._base->_content_hash != TerrainContentHash(recipe._base->_data) ||
            recipe._records.size() > 16384u)
            return Fail(error, "Terrain recipe sidecar version, base or record count is invalid");
        TerrainData base_data = recipe._base->_data;
        Vector<u8> base_payload;
        if (!SerializeTerrainPayload(base_data, base_payload, error))
            return false;
        rapidjson::StringBuffer base_buffer;
        JsonWriter base_writer(base_buffer);
        WriteBase(base_writer, base_data, {}, false);
        if (!base_writer.IsComplete() || base_buffer.GetSize() > kMaxRecipeBaseMetadataBytes)
            return Fail(error, "Terrain recipe base metadata exceeds 4 MiB");

        rapidjson::StringBuffer records_buffer;
        JsonWriter records_writer(records_buffer);
        records_writer.StartObject();
        records_writer.Key("version"); records_writer.Uint(3u);
        records_writer.Key("algorithm_version"); records_writer.Uint(recipe._algorithm_version);
        records_writer.Key("records"); records_writer.StartArray();
        std::set<Guid> record_ids, operation_ids;
        u64 operation_count = 0u, brush_sample_count = 0u;
        u64 estimated_records_bytes = 1024u;
        for (const auto &record : recipe._records)
        {
            if (!record || !record->_id.IsValid() || !record_ids.insert(record->_id).second)
                return Fail(error, "Terrain recipe record identity is invalid or duplicated");
            u64 record_estimate = 512u;
            if (record->_kind == TerrainRecipeRecord::EKind::kOperations)
            {
                if (!record->_brush_stroke._samples.empty() || record->_operations.empty() || record->_operations.size() > 4096u ||
                    operation_count > 1'000'000u - record->_operations.size())
                    return Fail(error, "Terrain operations record kind or count is invalid");
                operation_count += record->_operations.size();
            }
            else if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
            {
                if (!record->_operations.empty() || !ValidateTerrainBrushStroke(record->_brush_stroke, base_data, error) ||
                    brush_sample_count > 1'000'000u - record->_brush_stroke._samples.size())
                    return Fail(error, "Terrain BrushStroke record is invalid or exceeds its cumulative sample limit");
                brush_sample_count += record->_brush_stroke._samples.size();
                record_estimate += u64(record->_brush_stroke._samples.size()) * 80u;
            }
            else if (record->_kind == TerrainRecipeRecord::EKind::kLayerConfig)
            {
                TerrainData checked = base_data;
                auto layer = std::find_if(checked._layers.begin(), checked._layers.end(),
                    [&](const TerrainLayer &item) { return item._guid == record->_layer_guid; });
                if (!record->_operations.empty() || !record->_brush_stroke._samples.empty() || layer == checked._layers.end() ||
                    record->_layer_config._guid != record->_layer_guid)
                    return Fail(error, "Terrain LayerConfig record identity is invalid");
                *layer = record->_layer_config;
                if (!ValidateTerrainMetadata(checked, error))
                    return Fail(error, "Terrain LayerConfig record metadata is invalid");
                record_estimate += 1024u + 6u * (record->_layer_config._name.size() + record->_layer_guid.ToString().size());
            }
            else
                return Fail(error, "Terrain recipe record kind is unsupported");
            if (operation_count > 1'000'000u - brush_sample_count || record_estimate > kMaxRecipeBytes - estimated_records_bytes)
                return Fail(error, "Terrain recipe records exceed 32 MiB");
            estimated_records_bytes += record_estimate;
            if (record->_kind == TerrainRecipeRecord::EKind::kOperations)
            {
                for (const auto &operation : record->_operations)
                {
                    if (!ValidateOperation(operation, base_data, error) || !operation_ids.insert(operation._id).second)
                        return Fail(error, "Terrain recipe contains an invalid or duplicate operation ID");
                    const u64 estimate = TerrainOperationRecipeEstimate(operation);
                    if (estimate > kMaxRecipeBytes - estimated_records_bytes)
                        return Fail(error, "Terrain recipe records exceed 32 MiB");
                    estimated_records_bytes += estimate;
                }
            }
            records_writer.StartObject();
            records_writer.Key("id"); WriteString(records_writer, record->_id.ToString());
            records_writer.Key("enabled"); records_writer.Bool(record->_enabled);
            if (record->_kind == TerrainRecipeRecord::EKind::kOperations)
            {
                records_writer.Key("kind"); WriteString(records_writer, "operations");
                records_writer.Key("operations"); records_writer.StartArray();
                for (const auto &operation : record->_operations)
                    WriteOperation(records_writer, operation);
                records_writer.EndArray();
            }
            else if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
            {
                records_writer.Key("kind"); WriteString(records_writer, "brush_stroke");
                records_writer.Key("brush_stroke"); WriteBrushStroke(records_writer, record->_brush_stroke);
            }
            else
            {
                const auto &layer = record->_layer_config;
                records_writer.Key("kind"); WriteString(records_writer, "layer_config");
                records_writer.Key("layer_guid"); WriteString(records_writer, record->_layer_guid.ToString());
                records_writer.Key("layer_config"); records_writer.StartObject();
                records_writer.Key("name"); WriteString(records_writer, layer._name);
                records_writer.Key("albedo"); WriteString(records_writer, layer._albedo.ToString());
                records_writer.Key("normal"); WriteString(records_writer, layer._normal.ToString());
                records_writer.Key("mask"); WriteString(records_writer, layer._mask.ToString());
                records_writer.Key("tile_size"); records_writer.Double(layer._tile_size);
                records_writer.Key("roughness"); records_writer.Double(layer._roughness);
                records_writer.Key("normal_strength"); records_writer.Double(layer._normal_strength);
                records_writer.EndObject();
            }
            records_writer.EndObject();
        }
        records_writer.EndArray();
        records_writer.EndObject();
        if (!records_writer.IsComplete() || records_buffer.GetSize() > kMaxRecipeBytes)
            return Fail(error, "Terrain recipe records exceed 32 MiB");
        const u64 total_size = kTerrainRecipeSidecarHeaderBytes + base_buffer.GetSize() + base_payload.size() + records_buffer.GetSize();
        if (total_size > kMaxRecipeBytes + kMaxRecipeBaseMetadataBytes + kTerrainMaxPayloadBytes + kTerrainRecipeSidecarHeaderBytes)
            return Fail(error, "Terrain recipe sidecar exceeds its total byte limit");
        Vector<u8> candidate(static_cast<size_t>(total_size));
        constexpr std::array<u8, 8> kMagic = {'A', 'T', 'R', 'C', 'P', 'V', '3', 0u};
        std::copy(kMagic.begin(), kMagic.end(), candidate.begin());
        WriteLe32(candidate, 8u, 1u);
        WriteLe32(candidate, 12u, kTerrainRecipeSidecarHeaderBytes);
        WriteLe64(candidate, 16u, base_buffer.GetSize());
        WriteLe64(candidate, 24u, base_payload.size());
        WriteLe64(candidate, 32u, records_buffer.GetSize());
        WriteLe64(candidate, 40u, recipe._base->_content_hash);
        WriteLe64(candidate, 48u, recipe._baked_content_hash);
        size_t offset = kTerrainRecipeSidecarHeaderBytes;
        std::copy_n(reinterpret_cast<const u8 *>(base_buffer.GetString()), base_buffer.GetSize(), candidate.begin() + offset);
        offset += base_buffer.GetSize();
        std::copy(base_payload.begin(), base_payload.end(), candidate.begin() + offset);
        offset += base_payload.size();
        std::copy_n(reinterpret_cast<const u8 *>(records_buffer.GetString()), records_buffer.GetSize(), candidate.begin() + offset);
        bytes = std::move(candidate);
        if (error)
            error->clear();
        return true;
    }

    bool DeserializeTerrainRecipeSidecar(std::span<const u8> bytes, TerrainRecipe &recipe, String *error)
    {
        if (bytes.size() < kTerrainRecipeSidecarHeaderBytes)
            return Fail(error, "Terrain recipe sidecar header is truncated");
        constexpr std::array<u8, 8> kMagicV2 = {'A', 'T', 'R', 'C', 'P', 'V', '2', 0u};
        constexpr std::array<u8, 8> kMagicV3 = {'A', 'T', 'R', 'C', 'P', 'V', '3', 0u};
        const bool schema_v2 = std::equal(kMagicV2.begin(), kMagicV2.end(), bytes.begin());
        const bool schema_v3 = std::equal(kMagicV3.begin(), kMagicV3.end(), bytes.begin());
        if ((!schema_v2 && !schema_v3) || ReadLe32(bytes, 8u) != 1u ||
            ReadLe32(bytes, 12u) != kTerrainRecipeSidecarHeaderBytes)
            return Fail(error, "Terrain recipe sidecar magic or format version is unsupported");
        const u64 base_metadata_size = ReadLe64(bytes, 16u);
        const u64 base_payload_size = ReadLe64(bytes, 24u);
        const u64 records_size = ReadLe64(bytes, 32u);
        const u64 base_hash = ReadLe64(bytes, 40u);
        const u64 baked_hash = ReadLe64(bytes, 48u);
        const u64 expected_size = u64(kTerrainRecipeSidecarHeaderBytes) + base_metadata_size + base_payload_size + records_size;
        if (base_metadata_size == 0u || base_metadata_size > kMaxRecipeBaseMetadataBytes || base_payload_size < kTerrainPayloadHeaderBytes ||
            base_payload_size > kTerrainMaxPayloadBytes + kTerrainPayloadHeaderBytes || records_size == 0u || records_size > kMaxRecipeBytes ||
            expected_size != bytes.size() || base_hash == 0u)
            return Fail(error, "Terrain recipe sidecar section lengths exceed limits or do not match the file");
        const StringView base_json(reinterpret_cast<const char *>(bytes.data() + kTerrainRecipeSidecarHeaderBytes),
                                   static_cast<size_t>(base_metadata_size));
        const size_t payload_offset = kTerrainRecipeSidecarHeaderBytes + static_cast<size_t>(base_metadata_size);
        const auto payload = bytes.subspan(payload_offset, static_cast<size_t>(base_payload_size));
        const StringView records_json(reinterpret_cast<const char *>(bytes.data() + payload_offset + static_cast<size_t>(base_payload_size)),
                                      static_cast<size_t>(records_size));
        const auto valid_depth = [](StringView json)
        {
            u32 depth = 0u;
            bool in_string = false, escaped = false;
            for (const char c : json)
            {
                if (in_string)
                {
                    if (escaped) escaped = false;
                    else if (c == '\\') escaped = true;
                    else if (c == '"') in_string = false;
                }
                else if (c == '"') in_string = true;
                else if (c == '{' || c == '[')
                {
                    if (++depth > 16u) return false;
                }
                else if (c == '}' || c == ']')
                {
                    if (depth == 0u) return false;
                    --depth;
                }
            }
            return depth == 0u && !in_string;
        };
        if (!valid_depth(base_json) || !valid_depth(records_json))
            return Fail(error, "Terrain recipe sidecar JSON nesting is malformed or exceeds 16 levels");
        rapidjson::Document base_document;
        base_document.Parse<rapidjson::kParseFullPrecisionFlag | rapidjson::kParseValidateEncodingFlag>(base_json.data(), base_json.size());
        rapidjson::Document records_document;
        records_document.Parse<rapidjson::kParseFullPrecisionFlag | rapidjson::kParseValidateEncodingFlag>(records_json.data(), records_json.size());
        if (base_document.HasParseError() || records_document.HasParseError() || !base_document.IsObject() || !records_document.IsObject())
            return Fail(error, "Terrain recipe sidecar JSON is malformed");
        try
        {
            TerrainData base_data = ReadBase(base_document, payload);
            const u32 records_version = ReadU32(Member(records_document, "version"));
            if (TerrainContentHash(base_data) != base_hash || (schema_v2 && records_version != 2u) ||
                (schema_v3 && records_version != 3u) ||
                ReadU32(Member(records_document, "algorithm_version")) != kTerrainAuthoringVersion)
                return Fail(error, "Terrain recipe sidecar base hash, magic/schema pairing or algorithm version mismatch");
            TerrainRecipe candidate;
            auto base = std::make_shared<TerrainRecipeBase>();
            base->_content_hash = base_hash;
            base->_data = std::move(base_data);
            candidate._base = std::move(base);
            candidate._baked_content_hash = baked_hash;
            std::set<Guid> record_ids, operation_ids;
            u64 operation_count = 0u, brush_sample_count = 0u;
            for (const auto &row : RequireJsonArray(Member(records_document, "records"), 16384u).GetArray())
            {
                auto record = std::make_shared<TerrainRecipeRecord>();
                record->_id = Guid(ReadString(Member(row, "id")));
                record->_enabled = ReadBool(Member(row, "enabled"));
                const String kind = schema_v2 ? String("operations") : ReadString(Member(row, "kind"));
                if (kind == "operations")
                {
                    record->_kind = TerrainRecipeRecord::EKind::kOperations;
                    const auto &operations = RequireJsonArray(Member(row, "operations"), 4096u);
                    if (operations.Empty() || !record->_id.IsValid() || !record_ids.insert(record->_id).second ||
                        operation_count > 1'000'000u - operations.Size())
                        return Fail(error, "Terrain recipe operation record identity or total count is invalid");
                    operation_count += operations.Size();
                    for (const auto &operation_json : operations.GetArray())
                    {
                        auto operation = ReadOperation(operation_json);
                        if (!ValidateOperation(operation, candidate._base->_data, error) || !operation_ids.insert(operation._id).second)
                            return Fail(error, "Terrain recipe operation is invalid or has a duplicate ID");
                        record->_operations.push_back(std::move(operation));
                    }
                }
                else if (kind == "brush_stroke" && schema_v3)
                {
                    record->_kind = TerrainRecipeRecord::EKind::kBrushStroke;
                    record->_brush_stroke = ReadBrushStroke(Member(row, "brush_stroke"));
                    if (!record->_id.IsValid() || !record_ids.insert(record->_id).second ||
                        !ValidateTerrainBrushStroke(record->_brush_stroke, candidate._base->_data, error) ||
                        brush_sample_count > 1'000'000u - record->_brush_stroke._samples.size())
                        return Fail(error, "Terrain recipe BrushStroke identity, payload or cumulative sample count is invalid");
                    brush_sample_count += record->_brush_stroke._samples.size();
                }
                else if (kind == "layer_config" && schema_v3)
                {
                    record->_kind = TerrainRecipeRecord::EKind::kLayerConfig;
                    record->_layer_guid = Guid(ReadString(Member(row, "layer_guid")));
                    const auto &config = Member(row, "layer_config");
                    auto current_layer = std::find_if(candidate._base->_data._layers.begin(), candidate._base->_data._layers.end(),
                        [&](const TerrainLayer &layer) { return layer._guid == record->_layer_guid; });
                    if (current_layer == candidate._base->_data._layers.end())
                        return Fail(error, "Terrain recipe LayerConfig references an unknown stable layer");
                    record->_layer_config = *current_layer;
                    record->_layer_config._name = ReadString(Member(config, "name"));
                    record->_layer_config._albedo = Guid(ReadString(Member(config, "albedo")));
                    record->_layer_config._normal = Guid(ReadString(Member(config, "normal")));
                    record->_layer_config._mask = Guid(ReadString(Member(config, "mask")));
                    record->_layer_config._tile_size = ReadFloat(Member(config, "tile_size"));
                    record->_layer_config._roughness = ReadFloat(Member(config, "roughness"));
                    record->_layer_config._normal_strength = ReadFloat(Member(config, "normal_strength"));
                    TerrainData checked = candidate._base->_data;
                    auto layer = std::find_if(checked._layers.begin(), checked._layers.end(),
                        [&](const TerrainLayer &item) { return item._guid == record->_layer_guid; });
                    *layer = record->_layer_config;
                    if (!record->_id.IsValid() || !record_ids.insert(record->_id).second ||
                        !ValidateTerrainMetadata(checked, error))
                        return Fail(error, "Terrain recipe LayerConfig identity or metadata is invalid");
                }
                else
                    return Fail(error, "Terrain recipe record kind is unsupported by this sidecar schema");
                if (operation_count > 1'000'000u - brush_sample_count)
                    return Fail(error, "Terrain recipe operation and brush sample total exceeds its limit");
                candidate._records.push_back(std::move(record));
            }
            recipe = std::move(candidate);
            if (error)
                error->clear();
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
