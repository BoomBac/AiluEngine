#include "Terrain/TerrainQuery.h"
#include "Terrain/TerrainAuthoring.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu
{
    namespace
    {
        constexpr double kPi = 3.14159265358979323846;

        bool Fail(String *error, const char *message)
        {
            if (error)
            {
                *error = message;
            }
            return false;
        }

        bool QueryLayout(const TerrainData &data, String *error)
        {
            u64 height_count = 0u, weight_bytes = 0u;
            if (!ValidateTerrainLayout(data, height_count, weight_bytes, error))
            {
                return false;
            }
            if (data._heights.size() != height_count || data._weights.size() != weight_bytes || data._layers.empty() || data._layers.size() > 4u)
            {
                return Fail(error, "terrain_data: invalid array or layer count");
            }
            return true;
        }

        bool CellAt(const TerrainData &data, Math::Vector2f position, u32 &x, u32 &z, double &u, double &v, String *error)
        {
            if (!QueryLayout(data, error))
            {
                return false;
            }
            if (!std::isfinite(position.x) || !std::isfinite(position.y))
            {
                return Fail(error, "position: non_finite");
            }
            if (position.x < 0.0f || position.y < 0.0f || position.x > data._size.x || position.y > data._size.y)
            {
                return Fail(error, "position: out_of_bounds");
            }
            const double sample_x = double(position.x) / data._size.x * (data._height_resolution.x - 1u);
            const double sample_z = double(position.y) / data._size.y * (data._height_resolution.y - 1u);
            x = std::min(static_cast<u32>(sample_x), data._height_resolution.x - 2u);
            z = std::min(static_cast<u32>(sample_z), data._height_resolution.y - 2u);
            u = sample_x - x;
            v = sample_z - z;
            return true;
        }

        bool GeometrySample(const TerrainData &data, Math::Vector2f position, TerrainSample &sample, String *error)
        {
            u32 x = 0u, z = 0u;
            double u = 0.0, v = 0.0;
            if (!CellAt(data, position, x, z, u, v, error))
            {
                return false;
            }
            const size_t row = static_cast<size_t>(z) * data._height_resolution.x + x;
            const double h00 = data._heights[row], h01 = data._heights[row + data._height_resolution.x];
            const double h10 = data._heights[row + 1u], h11 = data._heights[row + data._height_resolution.x + 1u];
            if (!std::isfinite(h00) || !std::isfinite(h01) || !std::isfinite(h10) || !std::isfinite(h11))
            {
                return Fail(error, "heights: non_finite cell sample");
            }
            const double dx = double(data._size.x) / (data._height_resolution.x - 1u);
            const double dz = double(data._size.y) / (data._height_resolution.y - 1u);
            double height = 0.0, derivative_x = 0.0, derivative_z = 0.0;
            if (v >= u)
            {
                height = h00 + v * (h01 - h00) + u * (h11 - h01);
                derivative_x = (h11 - h01) / dx;
                derivative_z = (h01 - h00) / dz;
            }
            else
            {
                height = h00 + u * (h10 - h00) + v * (h11 - h10);
                derivative_x = (h10 - h00) / dx;
                derivative_z = (h11 - h10) / dz;
            }
            const double inverse_length = 1.0 / std::sqrt(1.0 + derivative_x * derivative_x + derivative_z * derivative_z);
            sample._position = {position.x, static_cast<f32>(height), position.y};
            sample._normal = {static_cast<f32>(-derivative_x * inverse_length), static_cast<f32>(inverse_length),
                              static_cast<f32>(-derivative_z * inverse_length)};
            sample._slope_deg = static_cast<f32>(std::acos(std::clamp(inverse_length, -1.0, 1.0)) * 180.0 / kPi);
            return true;
        }

        struct Point
        {
            double _x, _y, _z;
        };

        Point Subtract(Point a, Point b) { return {a._x - b._x, a._y - b._y, a._z - b._z}; }
        Point Cross(Point a, Point b) { return {a._y * b._z - a._z * b._y, a._z * b._x - a._x * b._z, a._x * b._y - a._y * b._x}; }
        double Dot(Point a, Point b) { return a._x * b._x + a._y * b._y + a._z * b._z; }

        double IntersectTriangle(Point origin, Point direction, Point a, Point b, Point c)
        {
            const Point edge_a = Subtract(b, a), edge_b = Subtract(c, a);
            const Point p = Cross(direction, edge_b);
            const double determinant = Dot(edge_a, p);
            if (determinant == 0.0)
            {
                const Point normal = Cross(edge_a, edge_b);
                const Point plane_offset = Subtract(origin, a);
                const double roundoff = 32.0 * std::numeric_limits<double>::epsilon() *
                    (std::abs(normal._x * plane_offset._x) + std::abs(normal._y * plane_offset._y) + std::abs(normal._z * plane_offset._z));
                if (std::abs(Dot(normal, plane_offset)) > roundoff)
                {
                    return std::numeric_limits<double>::infinity();
                }
                // Coplanar rays still hit: clip their XZ barycentric coordinates against the triangle's three half-planes.
                const double xz_determinant = edge_a._x * edge_b._z - edge_a._z * edge_b._x;
                const Point offset = Subtract(origin, a);
                const double u = (offset._x * edge_b._z - offset._z * edge_b._x) / xz_determinant;
                const double v = (edge_a._x * offset._z - edge_a._z * offset._x) / xz_determinant;
                const double du = (direction._x * edge_b._z - direction._z * edge_b._x) / xz_determinant;
                const double dv = (edge_a._x * direction._z - edge_a._z * direction._x) / xz_determinant;
                double entry = 0.0, exit = std::numeric_limits<double>::infinity();
                const auto clip = [&](double value, double delta)
                {
                    if (delta == 0.0)
                    {
                        return value >= -1e-10;
                    }
                    const double crossing = -value / delta;
                    if (delta > 0.0)
                    {
                        entry = std::max(entry, crossing);
                    }
                    else
                    {
                        exit = std::min(exit, crossing);
                    }
                    return entry <= exit;
                };
                return clip(u, du) && clip(v, dv) && clip(1.0 - u - v, -du - dv) ? entry : std::numeric_limits<double>::infinity();
            }
            const Point offset = Subtract(origin, a);
            const double u = Dot(offset, p) / determinant;
            const Point q = Cross(offset, edge_a);
            const double v = Dot(direction, q) / determinant;
            const double distance = Dot(edge_b, q) / determinant;
            if (u < -1e-9 || v < -1e-9 || u + v > 1.0 + 1e-9 || distance < -1e-9)
            {
                return std::numeric_limits<double>::infinity();
            }
            return std::max(0.0, distance);
        }

        bool ClipAxis(double origin, double direction, double minimum, double maximum, double &entry, double &exit)
        {
            if (direction == 0.0)
            {
                return origin >= minimum && origin <= maximum;
            }
            double first = (minimum - origin) / direction, last = (maximum - origin) / direction;
            if (first > last)
            {
                std::swap(first, last);
            }
            entry = std::max(entry, first);
            exit = std::min(exit, last);
            return entry <= exit;
        }
    }

    bool SampleHeight(const TerrainData &data, Math::Vector2f position, f32 &height, String *error)
    {
        TerrainSample sample;
        if (!GeometrySample(data, position, sample, error))
        {
            return false;
        }
        height = sample._position.y;
        return true;
    }

    bool SampleSurface(const TerrainData &data, Math::Vector2f position, TerrainSample &sample, String *error)
    {
        TerrainSample result;
        if (!GeometrySample(data, position, result, error))
        {
            return false;
        }
        const double texel_x = std::clamp(double(position.x) / data._size.x * data._weight_resolution.x - 0.5, 0.0,
                                          double(data._weight_resolution.x - 1u));
        const double texel_z = std::clamp(double(position.y) / data._size.y * data._weight_resolution.y - 0.5, 0.0,
                                          double(data._weight_resolution.y - 1u));
        const u32 x0 = static_cast<u32>(texel_x), z0 = static_cast<u32>(texel_z);
        const u32 x1 = std::min(x0 + 1u, data._weight_resolution.x - 1u), z1 = std::min(z0 + 1u, data._weight_resolution.y - 1u);
        const double u = texel_x - x0, v = texel_z - z0;
        const auto weight = [&](u32 x, u32 z, u32 layer) { return data._weights[(static_cast<size_t>(z) * data._weight_resolution.x + x) * 4u + layer]; };
        double sum = 0.0;
        u32 dominant = 0u;
        for (u32 layer = 0u; layer < 4u; ++layer)
        {
            const double first = (1.0 - u) * weight(x0, z0, layer) + u * weight(x1, z0, layer);
            const double last = (1.0 - u) * weight(x0, z1, layer) + u * weight(x1, z1, layer);
            result._weights[layer] = static_cast<f32>((1.0 - v) * first + v * last);
            if (layer >= data._layers.size() && result._weights[layer] != 0.0f)
            {
                return Fail(error, "weights: inactive channel is nonzero");
            }
            sum += result._weights[layer];
            if (layer < data._layers.size() && result._weights[layer] > result._weights[dominant])
            {
                dominant = layer;
            }
        }
        if (std::abs(sum - 255.0) > 1e-3)
        {
            return Fail(error, "weights: invalid source normalization");
        }
        for (auto &value : result._weights)
        {
            value = static_cast<f32>(value / sum);
        }
        result._dominant_layer = data._layers[dominant]._guid;
        sample = std::move(result);
        return true;
    }

    bool RaycastTerrain(const TerrainData &data, const Ray &local_ray, f32 max_distance, TerrainHit &hit, String *error)
    {
        if (!QueryLayout(data, error))
        {
            return false;
        }
        const Point origin{local_ray._start.x, local_ray._start.y, local_ray._start.z};
        Point direction{local_ray._dir.x, local_ray._dir.y, local_ray._dir.z};
        if (!std::isfinite(origin._x) || !std::isfinite(origin._y) || !std::isfinite(origin._z) || !std::isfinite(direction._x) ||
            !std::isfinite(direction._y) || !std::isfinite(direction._z) || !std::isfinite(max_distance) || max_distance < 0.0f)
        {
            return Fail(error, "ray: non_finite or invalid distance");
        }
        const double length = std::sqrt(Dot(direction, direction));
        if (length == 0.0)
        {
            return Fail(error, "ray: zero direction");
        }
        direction = {direction._x / length, direction._y / length, direction._z / length};
        // A horizontal/coplanar ray starting on the surface has the nearest nonnegative hit at its origin.
        if (origin._x >= 0.0 && origin._x <= data._size.x && origin._z >= 0.0 && origin._z <= data._size.y)
        {
            TerrainSample origin_sample;
            if (SampleSurface(data, {local_ray._start.x, local_ray._start.z}, origin_sample, nullptr) && origin_sample._position.y == local_ray._start.y)
            {
                TerrainHit result;
                result._sample = std::move(origin_sample);
                result._visited_cells = 1u;
                hit = std::move(result);
                return true;
            }
        }
        double entry = 0.0, exit = max_distance;
        // The validated global height range supplies a conservative AABB without an O(N) scan per query.
        if (!ClipAxis(origin._x, direction._x, 0.0, data._size.x, entry, exit) ||
            !ClipAxis(origin._z, direction._z, 0.0, data._size.y, entry, exit) ||
            !ClipAxis(origin._y, direction._y, -10000.0, 10000.0, entry, exit))
        {
            return Fail(error, "ray: miss");
        }
        const double dx = double(data._size.x) / (data._height_resolution.x - 1u);
        const double dz = double(data._size.y) / (data._height_resolution.y - 1u);
        const i32 cells_x = static_cast<i32>(data._height_resolution.x - 1u), cells_z = static_cast<i32>(data._height_resolution.y - 1u);
        const double start_x = std::clamp((origin._x + direction._x * entry) / dx, 0.0, double(cells_x));
        const double start_z = std::clamp((origin._z + direction._z * entry) / dz, 0.0, double(cells_z));
        i32 x = std::clamp(static_cast<i32>(std::floor(start_x)), 0, cells_x - 1);
        i32 z = std::clamp(static_cast<i32>(std::floor(start_z)), 0, cells_z - 1);
        if (direction._x < 0.0 && x > 0 && std::abs(start_x - x) <= 1e-10)
        {
            --x;
        }
        if (direction._z < 0.0 && z > 0 && std::abs(start_z - z) <= 1e-10)
        {
            --z;
        }
        const i32 step_x = direction._x > 0.0 ? 1 : (direction._x < 0.0 ? -1 : 0);
        const i32 step_z = direction._z > 0.0 ? 1 : (direction._z < 0.0 ? -1 : 0);
        const double infinity = std::numeric_limits<double>::infinity();
        double next_x = step_x == 0 ? infinity : ((step_x > 0 ? x + 1 : x) * dx - origin._x) / direction._x;
        double next_z = step_z == 0 ? infinity : ((step_z > 0 ? z + 1 : z) * dz - origin._z) / direction._z;
        const double delta_x = step_x == 0 ? infinity : dx / std::abs(direction._x);
        const double delta_z = step_z == 0 ? infinity : dz / std::abs(direction._z);
        const u32 step_limit = static_cast<u32>(cells_x + cells_z + 2);
        u32 visited = 0u;
        while (x >= 0 && x < cells_x && z >= 0 && z < cells_z && entry <= exit + 1e-9 && visited < step_limit)
        {
            ++visited;
            const auto point = [&](i32 px, i32 pz)
            {
                return Point{px * dx, data._heights[static_cast<size_t>(pz) * data._height_resolution.x + px], pz * dz};
            };
            const Point a = point(x, z), b = point(x, z + 1), c = point(x + 1, z + 1), d = point(x + 1, z);
            if (!std::isfinite(a._y) || !std::isfinite(b._y) || !std::isfinite(c._y) || !std::isfinite(d._y))
            {
                return Fail(error, "heights: non_finite cell sample");
            }
            const double cell_exit = std::min({next_x, next_z, exit});
            const double distance = std::min(IntersectTriangle(origin, direction, a, b, c), IntersectTriangle(origin, direction, a, c, d));
            if (std::isfinite(distance) && distance >= entry - 1e-8 && distance <= cell_exit + 1e-8 && distance <= max_distance)
            {
                TerrainHit result;
                const Math::Vector2f position{static_cast<f32>(std::clamp(origin._x + direction._x * distance, 0.0, double(data._size.x))),
                                              static_cast<f32>(std::clamp(origin._z + direction._z * distance, 0.0, double(data._size.y)))};
                if (!SampleSurface(data, position, result._sample, error))
                {
                    return false;
                }
                result._distance = static_cast<f32>(distance);
                result._visited_cells = visited;
                hit = std::move(result);
                return true;
            }
            if (cell_exit >= exit || (step_x == 0 && step_z == 0))
            {
                break;
            }
            const bool cross_x = next_x <= next_z;
            const bool cross_z = next_z <= next_x;
            entry = std::min(next_x, next_z);
            if (cross_x)
            {
                x += step_x;
                next_x += delta_x;
            }
            if (cross_z)
            {
                z += step_z;
                next_z += delta_z;
            }
        }
        return Fail(error, "ray: miss");
    }

    TerrainRegionStats AnalyzeRegion(const TerrainData &data, Math::Vector2f minimum, Math::Vector2f maximum, u32 sample_step)
    {
        TerrainRegionStats result;
        result._sample_step = sample_step;
        if (!QueryLayout(data, nullptr) || sample_step == 0u || !std::isfinite(minimum.x) || !std::isfinite(minimum.y) ||
            !std::isfinite(maximum.x) || !std::isfinite(maximum.y) || minimum.x > maximum.x || minimum.y > maximum.y ||
            maximum.x < 0 || maximum.y < 0 || minimum.x > data._size.x || minimum.y > data._size.y)
        {
            return result;
        }
        minimum.x = std::max(minimum.x, 0.0f);
        minimum.y = std::max(minimum.y, 0.0f);
        maximum.x = std::min(maximum.x, data._size.x);
        maximum.y = std::min(maximum.y, data._size.y);
        result._projected_area = double(maximum.x - minimum.x) * (maximum.y - minimum.y);
        const double dx = double(data._size.x) / (data._height_resolution.x - 1u);
        const double dz = double(data._size.y) / (data._height_resolution.y - 1u);
        const u32 first_x = static_cast<u32>(std::ceil(minimum.x / dx)), first_z = static_cast<u32>(std::ceil(minimum.y / dz));
        const u32 last_x = static_cast<u32>(std::floor(maximum.x / dx)), last_z = static_cast<u32>(std::floor(maximum.y / dz));
        // u64 loop indices avoid wrapping even when the caller supplies UINT_MAX as the step.
        for (u64 z = first_z; z <= last_z; z += sample_step)
        {
            for (u64 x = first_x; x <= last_x; x += sample_step)
            {
                TerrainSample sample;
                if (!GeometrySample(data, {static_cast<f32>(x * dx), static_cast<f32>(z * dz)}, sample, nullptr))
                {
                    return TerrainRegionStats{};
                }
                if (!result._has_samples)
                {
                    result._min_height = result._max_height = sample._position.y;
                    result._min_slope_deg = result._max_slope_deg = sample._slope_deg;
                    result._has_samples = true;
                }
                result._min_height = std::min(result._min_height, sample._position.y);
                result._max_height = std::max(result._max_height, sample._position.y);
                result._min_slope_deg = std::min(result._min_slope_deg, sample._slope_deg);
                result._max_slope_deg = std::max(result._max_slope_deg, sample._slope_deg);
                result._mean_slope_deg += sample._slope_deg;
                ++result._sample_count;
            }
        }
        if (result._sample_count != 0u)
        {
            result._mean_slope_deg /= result._sample_count;
        }
        return result;
    }
    const TerrainMask *FindTerrainMask(const TerrainData &data, const Guid &guid)
    {
        for (const auto &mask : data._masks)
        {
            if (mask._guid == guid)
                return &mask;
        }
        return nullptr;
    }

    bool SampleTerrainMask(const TerrainData &data, const Guid &guid, Math::Vector2f position, u8 &value, String *error)
    {
        u32 x = 0u, z = 0u;
        double u = 0.0, v = 0.0;
        if (!CellAt(data, position, x, z, u, v, error))
            return false;
        const auto *mask = FindTerrainMask(data, guid);
        if (!mask || mask->_values.size() != size_t(data._weight_resolution.x) * data._weight_resolution.y)
            return Fail(error, "mask: missing stable identity or invalid scalar layout");
        value = mask->_values[size_t(z) * data._weight_resolution.x + x];
        return true;
    }

    bool AnalyzeTerrainFootprint(const TerrainData &data, Math::Vector2f minimum, Math::Vector2f maximum,
                                 TerrainFootprintResult &result, String *error)
    {
        if (!QueryLayout(data, error) || !std::isfinite(minimum.x) || !std::isfinite(minimum.y) || !std::isfinite(maximum.x) ||
            !std::isfinite(maximum.y) || minimum.x > maximum.x || minimum.y > maximum.y || minimum.x < 0.0f || minimum.y < 0.0f ||
            maximum.x > data._size.x || maximum.y > data._size.y)
            return Fail(error, "footprint: invalid or out_of_bounds; no clipping performed");
        const f64 dx = f64(data._size.x) / data._weight_resolution.x, dz = f64(data._size.y) / data._weight_resolution.y;
        const auto first = [](f64 coordinate, f64 spacing, u32 count)
        {
            return static_cast<u32>(std::clamp(std::ceil(coordinate / spacing) - 1.0, 0.0, f64(count - 1u)));
        };
        const auto last = [](f64 coordinate, f64 spacing, u32 count)
        {
            return static_cast<u32>(std::clamp(std::floor(coordinate / spacing), 0.0, f64(count - 1u)));
        };
        const u32 min_x = first(minimum.x, dx, data._weight_resolution.x), min_z = first(minimum.y, dz, data._weight_resolution.y);
        const u32 max_x = last(maximum.x, dx, data._weight_resolution.x), max_z = last(maximum.y, dz, data._weight_resolution.y);
        const u64 cells = u64(max_x - min_x + 1u) * (max_z - min_z + 1u);
        if (cells > 4ull * 1024ull * 1024ull || data._masks.size() > 8u)
            return Fail(error, "footprint: source cell budget exceeded");
        for (const auto &mask : data._masks)
        {
            if (mask._values.size() != size_t(data._weight_resolution.x) * data._weight_resolution.y)
                return Fail(error, "footprint: mask scalar layout invalid");
        }
        TerrainFootprintResult candidate;
        candidate._cell_count = cells;
        candidate._triangle_count = cells * 2u;
        candidate._min_height = std::numeric_limits<f32>::infinity();
        candidate._max_height = -std::numeric_limits<f32>::infinity();
        candidate._mask_max.assign(data._masks.size(), 0u);
        for (u32 z = min_z; z <= max_z; ++z)
        {
            for (u32 x = min_x; x <= max_x; ++x)
            {
                const size_t row = size_t(z) * data._height_resolution.x + x;
                const f64 h00 = data._heights[row], h10 = data._heights[row + 1u], h01 = data._heights[row + data._height_resolution.x],
                          h11 = data._heights[row + data._height_resolution.x + 1u];
                for (const auto height : {h00, h10, h01, h11})
                {
                    if (!std::isfinite(height))
                        return Fail(error, "footprint: non-finite source vertex");
                    candidate._min_height = std::min(candidate._min_height, static_cast<f32>(height));
                    candidate._max_height = std::max(candidate._max_height, static_cast<f32>(height));
                }
                const f64 slope_a = std::atan(std::hypot((h11 - h01) / dx, (h01 - h00) / dz)) * 180.0 / kPi;
                const f64 slope_b = std::atan(std::hypot((h10 - h00) / dx, (h11 - h10) / dz)) * 180.0 / kPi;
                candidate._max_slope_deg = std::max(candidate._max_slope_deg, static_cast<f32>(std::max(slope_a, slope_b)));
                for (size_t index = 0u; index < data._masks.size(); ++index)
                    candidate._mask_max[index] = std::max(candidate._mask_max[index], data._masks[index]._values[size_t(z) * data._weight_resolution.x + x]);
            }
        }
        result = std::move(candidate);
        return true;
    }

    bool AnalyzeTerrainPath(const TerrainData &data, const TerrainRegion &path, f32 sample_step_m,
                            TerrainPathProfileResult &result, String *error)
    {
        if (path._kind != ETerrainRegion::kPolyline || !ValidateTerrainRegion(path, error) || !std::isfinite(sample_step_m) || sample_step_m <= 0.0f)
            return Fail(error, "path: expected valid polyline and positive finite sampling step");
        u64 count = 1u;
        for (size_t index = 0u; index + 1u < path._vertices.size(); ++index)
        {
            const auto a = path._vertices[index], b = path._vertices[index + 1u];
            const f64 steps = std::ceil(std::hypot(f64(b.x) - a.x, f64(b.y) - a.y) / sample_step_m);
            if (steps > 4095.0 || count + static_cast<u64>(steps) > 4096u)
                return Fail(error, "path: canonical surface profile exceeds 4096 samples");
            count += static_cast<u64>(steps);
        }
        TerrainPathProfileResult candidate;
        candidate._sample_step_m = sample_step_m;
        candidate._samples.reserve(static_cast<size_t>(count));
        for (size_t index = 0u; index + 1u < path._vertices.size(); ++index)
        {
            const auto a = path._vertices[index], b = path._vertices[index + 1u];
            const u32 steps = static_cast<u32>(std::ceil(std::hypot(f64(b.x) - a.x, f64(b.y) - a.y) / sample_step_m));
            for (u32 step = index == 0u ? 0u : 1u; step <= steps; ++step)
            {
                const f64 t = f64(step) / steps;
                const Math::Vector2f point{static_cast<f32>(std::lerp(f64(a.x), f64(b.x), t)), static_cast<f32>(std::lerp(f64(a.y), f64(b.y), t))};
                f32 height = 0.0f;
                if (!SampleHeight(data, point, height, error))
                    return false;
                const Math::Vector3f position{point.x, height, point.y};
                if (!candidate._samples.empty())
                {
                    const auto previous = candidate._samples.back();
                    const f64 horizontal = std::hypot(f64(position.x) - previous.x, f64(position.z) - previous.z);
                    if (horizontal > 0.0)
                        candidate._max_grade = std::max(candidate._max_grade, static_cast<f32>(std::abs(f64(position.y) - previous.y) / horizontal));
                }
                candidate._samples.push_back(position);
            }
        }
        candidate._max_grade_deg = static_cast<f32>(std::atan(candidate._max_grade) * 180.0 / kPi);
        result = std::move(candidate);
        return true;
    }

}
