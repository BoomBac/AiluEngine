#include "Terrain/TerrainQuery.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <type_traits>

using namespace Ailu;
static_assert(!std::is_move_constructible_v<TerrainAsset> && !std::is_move_assignable_v<TerrainAsset>, "Published Terrain payloads cannot be moved away");

namespace
{
    u32 s_checks = 0u;
    u32 s_failures = 0u;

    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL " << name << '\n';
        }
    }

    bool Near(f32 actual, f32 expected, f32 tolerance = 1e-4f) { return std::abs(actual - expected) <= tolerance; }

    // Independent plane intersection plus 2D barycentric containment, deliberately no DDA or production helpers.
    double TriangleDistance(const Ray &ray, const Math::Vector3f &a, const Math::Vector3f &b, const Math::Vector3f &c)
    {
        const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
        const double vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
        const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        const double length = std::sqrt(double(ray._dir.x) * ray._dir.x + double(ray._dir.y) * ray._dir.y + double(ray._dir.z) * ray._dir.z);
        const double denom = (nx * ray._dir.x + ny * ray._dir.y + nz * ray._dir.z) / length;
        if (std::abs(denom) < 1e-12)
        {
            return std::numeric_limits<double>::infinity();
        }
        const double distance = (nx * (a.x - ray._start.x) + ny * (a.y - ray._start.y) + nz * (a.z - ray._start.z)) / denom;
        const double px = ray._start.x + ray._dir.x / length * distance - a.x;
        const double pz = ray._start.z + ray._dir.z / length * distance - a.z;
        const double determinant = ux * vz - uz * vx;
        const double u = (px * vz - pz * vx) / determinant;
        const double v = (ux * pz - uz * px) / determinant;
        if (distance < -1e-7 || u < -1e-7 || v < -1e-7 || u + v > 1.0 + 1e-7)
        {
            return std::numeric_limits<double>::infinity();
        }
        return std::max(0.0, distance);
    }

    double BruteDistance(const TerrainData &data, const Ray &ray)
    {
        double nearest = std::numeric_limits<double>::infinity();
        const f32 dx = data._size.x / (data._height_resolution.x - 1u);
        const f32 dz = data._size.y / (data._height_resolution.y - 1u);
        const auto point = [&](u32 x, u32 z) { return Math::Vector3f{x * dx, data._heights[z * data._height_resolution.x + x], z * dz}; };
        for (u32 z = 0u; z + 1u < data._height_resolution.y; ++z)
        {
            for (u32 x = 0u; x + 1u < data._height_resolution.x; ++x)
            {
                const auto a = point(x, z), b = point(x, z + 1u), c = point(x + 1u, z + 1u), d = point(x + 1u, z);
                nearest = std::min({nearest, TriangleDistance(ray, a, b, c), TriangleDistance(ray, a, c, d)});
            }
        }
        return nearest;
    }
}

int main()
{
    for (const u32 resolution : {129u, 1025u})
    {
        TerrainData data;
        Check(CreateFlatTerrain({resolution, resolution}, {1024.0f, 512.0f}, -3.0f, data), "flat creation");
        for (const auto position : {Math::Vector2f{0, 0}, Math::Vector2f{1024, 512}, Math::Vector2f{512, 256}, Math::Vector2f{17.3f, 49.2f}})
        {
            TerrainSample sample;
            Check(SampleSurface(data, position, sample) && Near(sample._position.y, -3.0f) && Near(sample._normal.y, 1), "flat sample");
        }
        for (u32 z = 0; z < resolution; ++z)
        {
            for (u32 x = 0; x < resolution; ++x)
            {
                data._heights[z * resolution + x] = 2.0f + 0.1f * (x * 1024.0f / (resolution - 1)) - 0.2f * (z * 512.0f / (resolution - 1));
            }
        }
        for (const auto position : {Math::Vector2f{0, 0}, Math::Vector2f{1024, 512}, Math::Vector2f{512, 256}, Math::Vector2f{17.3f, 49.2f}})
        {
            TerrainSample sample;
            const f32 expected_normal_y = 1.0f / std::sqrt(1.05f);
            Check(SampleSurface(data, position, sample) && Near(sample._position.y, 2 + .1f * position.x - .2f * position.y), "plane height");
            Check(Near(sample._normal.y, expected_normal_y) && Near(sample._normal.x, -.1f * expected_normal_y) &&
                      Near(sample._normal.z, .2f * expected_normal_y), "plane geometric normal");
        }
    }

    TerrainData data;
    Check(CreateFlatTerrain({129u, 257u}, {128.0f, 512.0f}, 0, data), "non-square creation");
    data._heights[129u + 1u] = 4.0f;
    TerrainSample sample;
    Check(SampleSurface(data, {.5f, 1.0f}, sample) && Near(sample._position.y, 2), "saddle diagonal differs from bilinear");
    Check(SampleSurface(data, {.25f, 1.5f}, sample) && Near(sample._position.y, 1) && sample._normal.y > 0, "saddle first triangle");
    Check(SampleSurface(data, {.75f, .5f}, sample) && Near(sample._position.y, 1) && sample._normal.y > 0, "saddle second triangle");
    Check(!SampleSurface(data, {-1e-5f, 0}, sample) && !SampleSurface(data, {128.01f, 0}, sample), "bounds rejected");
    Check(!SampleSurface(data, {std::numeric_limits<f32>::quiet_NaN(), 0}, sample), "nan position rejected");
    const auto stats = AnalyzeRegion(data, {128.1f, 0}, {129, 10});
    Check(!stats._has_samples && stats._sample_count == 0, "empty region not zero-height terrain");

    TerrainData tiles;
    Check(CreateFlatTerrain({257u, 257u}, {256, 256}, 0, tiles), "tile fixture");
    Check(TerrainDirtyTiles(tiles, {2, 2}, {2, 2}).size() == 1, "internal dirty tile");
    Check(TerrainDirtyTiles(tiles, {128, 128}, {128, 128}).size() == 4, "shared corner dirty four tiles");
    Check(TerrainDirtyTiles(tiles, {128, 2}, {128, 2}).size() == 2, "shared edge dirty two tiles");
    Check(TerrainDirtyTiles(tiles, {0, 0}, {0, 0}).size() == 1, "outer corner dirty one tile");
    Check(TerrainDirtyTiles(tiles, {128, 128}, {128, 128}, false).size() == 1, "weight texel does not expand");
    Check(TerrainDirtyTiles(tiles, {300, 300}, {301, 301}).empty(), "outside dirty empty");
    Check(TerrainDirtyTiles(tiles, {256, 256}, {256, 256}).size() == 1, "maximum shared source sample dirty last tile");
    Check(TerrainDirtyTiles(tiles, {256, 256}, {256, 256}, false).empty(), "weight outside last texel rejected");

    TerrainData weighted;
    Check(CreateFlatTerrain({129u, 129u}, {128, 128}, -3, weighted), "weight fixture");
    TerrainLayer second;
    second._guid = Guid::Generate();
    second._name = "Second";
    weighted._layers.push_back(second);
    weighted._weights[4] = 0;
    weighted._weights[5] = 255;
    Check(SampleSurface(weighted, {1.0f, .5f}, sample) && Near(sample._weights[0], .5f) && Near(sample._weights[1], .5f) &&
              sample._dominant_layer == weighted._layers[0]._guid, "cell-centered weight interpolation and stable tie");
    Check(SampleSurface(weighted, {0, 0}, sample) && Near(sample._weights[0], 1), "cell-centered minimum edge clamp");
    const auto flat_stats = AnalyzeRegion(weighted, {0, 0}, {128, 128}, 2u);
    Check(flat_stats._has_samples && flat_stats._sample_count == 65u * 65u && Near(flat_stats._min_height, -3) &&
              Near(flat_stats._max_height, -3) && flat_stats._projected_area == 16384.0 && flat_stats._mean_slope_deg == 0.0, "analytic region stats");
    Check(AnalyzeRegion(weighted, {0, 0}, {128, 128}, 0u)._sample_count == 0, "zero region step rejected");

    Vector<u8> raw(weighted._heights.size() * 2u, 0u);
    raw[raw.size() - 2u] = raw[raw.size() - 1u] = 255u;
    weighted._import_source = "Fixture/height.r16";
    Check(ImportTerrainHeights(raw, ETerrainHeightEncoding::kR16Unorm, -10, 20, weighted) && Near(weighted._heights.front(), -10) &&
              Near(weighted._heights.back(), 20) && weighted._import_encoding == "r16_unorm_le" && weighted._import_min_height == -10 &&
              weighted._import_max_height == 20 && weighted._import_source == "Fixture/height.r16", "R16 endpoints orientation provenance");
    raw.resize(weighted._heights.size() * 4u);
    const u32 float_bits = std::bit_cast<u32>(3.25f);
    for (size_t index = 0; index < raw.size(); ++index)
    {
        raw[index] = static_cast<u8>(float_bits >> ((index % 4u) * 8u));
    }
    Check(ImportTerrainHeights(raw, ETerrainHeightEncoding::kFloat32, -10, 20, weighted) && Near(weighted._heights.front(), 3.25f) &&
              Near(weighted._heights.back(), 3.25f) && weighted._import_encoding == "float32_le", "raw float32 little endian meters");
    const u32 nan_bits = std::bit_cast<u32>(std::numeric_limits<f32>::quiet_NaN());
    for (u32 index = 0; index < 4u; ++index)
    {
        raw[index] = static_cast<u8>(nan_bits >> (index * 8u));
    }
    Check(!ImportTerrainHeights(raw, ETerrainHeightEncoding::kFloat32, 0, 1, weighted) && Near(weighted._heights[0], 3.25f), "nan import preserves source");
    raw.resize(11);
    Check(!ImportTerrainHeights(raw, ETerrainHeightEncoding::kR16Unorm, 0, 1, weighted), "raw exact length");

    Vector<u8> bytes;
    Check(SerializeTerrainPayload(data, bytes), "serialize");
    auto roundtrip = data;
    roundtrip._heights.clear();
    roundtrip._weights.clear();
    Check(DeserializeTerrainPayload(bytes, roundtrip) && roundtrip._heights == data._heights && roundtrip._weights == data._weights, "binary roundtrip");
    bytes.back() ^= 1u;
    Check(!DeserializeTerrainPayload(bytes, roundtrip) && roundtrip._heights == data._heights, "corrupt checksum preserves output");
    bytes.resize(17u);
    Check(!DeserializeTerrainPayload(bytes, roundtrip), "truncated header rejected");
    Check(SerializeTerrainPayload(data, bytes), "malicious fixture serialize");
    std::fill(bytes.begin() + 40u, bytes.begin() + 48u, 255u);
    Check(!DeserializeTerrainPayload(bytes, roundtrip), "malicious section length rejected before allocate");
    auto invalid = data;
    invalid._height_resolution.x = std::numeric_limits<u32>::max();
    Check(!ValidateTerrainData(invalid), "overflow layout rejected");
    invalid = data;
    invalid._heights[0] = std::numeric_limits<f32>::infinity();
    Check(!ValidateTerrainData(invalid), "nonfinite height rejected");
    invalid = data;
    invalid._weights[0] = 254;
    Check(!ValidateTerrainData(invalid), "weight sum rejected");

    Check(CreateFlatTerrain({129u, 129u}, {128, 128}, 0, data), "ray fixture");
    for (u32 z = 0; z < 129; ++z)
    {
        for (u32 x = 0; x < 129; ++x)
        {
            data._heights[z * 129 + x] = .5f * std::sin(x * .13f) + .3f * std::cos(z * .17f);
        }
    }
    std::mt19937 random(1977u);
    std::uniform_real_distribution<f32> position(-10.0f, 138.0f);
    std::uniform_real_distribution<f32> direction(-1.0f, 1.0f);
    for (u32 index = 0; index < 80; ++index)
    {
        const Ray ray({position(random), 4, position(random)}, {direction(random), -1.0f, direction(random)});
        const double expected = BruteDistance(data, ray);
        TerrainHit hit;
        const bool found = RaycastTerrain(data, ray, 100, hit);
        Check(found == std::isfinite(expected), "DDA/brute hit agreement");
        Check(!found || (std::abs(hit._distance - expected) <= 1e-4 && hit._visited_cells <= 260u), "DDA nearest distance/step bound");
    }
    for (const Ray ray : {Ray({0, 4, 0}, {0, -2, 0}), Ray({128, 4, 128}, {0, -1, 0}), Ray({64, 4, 64}, {-1, -.1f, -1}),
                          Ray({64, 0, 64}, {1, 0, 0}), Ray({128, 4, 64}, {-1, -1, 0}), Ray({128, 4, 128}, {-1, -1, -1})})
    {
        TerrainHit hit;
        const double expected = BruteDistance(data, ray);
        const bool found = RaycastTerrain(data, ray, 1000, hit);
        Check(found == (std::isfinite(expected) && expected <= 1000) && (!found || std::abs(hit._distance - expected) <= 1e-4), "edge/axis ray oracle");
    }
    TerrainHit hit;
    Check(!RaycastTerrain(data, Ray({64, 4, 64}, {0, 0, 0}), 10, hit), "zero ray rejected");
    Check(!RaycastTerrain(data, Ray({64, 4, 64}, {0, -1, 0}), 1, hit), "max distance respected");
    Check(CreateFlatTerrain({129u, 129u}, {128, 128}, 0, data), "coplanar fixture");
    Check(RaycastTerrain(data, Ray({-1, 0, 1}, {1, 0, 0}), 2, hit) && Near(hit._distance, 1) && Near(hit._sample._position.x, 0),
          "coplanar ray from outside reaches boundary");
    Check(RaycastTerrain(data, Ray({129, 0, 129}, {-1, 0, -1}), 2, hit) && Near(hit._distance, std::sqrt(2.0f)), "coplanar corner negative tie");
    Check(!RaycastTerrain(data, Ray({-1, 0, 1}, {1, 0, 0}), .5f, hit), "coplanar max distance respected");
    Check(!RaycastTerrain(data, Ray({-1, .01f, 1}, {1, 0, 0}), 200, hit), "parallel offset plane miss");
    Check(CreateFlatTerrain({2049u, 2049u}, {1, 1}, 0, data), "small-cell maximum-resolution fixture");
    Check(RaycastTerrain(data, Ray({.5f, 1e-10f, .5f}, {1, -1e-9f, 0}), .2f, hit) && Near(hit._distance, .1f),
          "near-parallel ray is a real intersection rather than an immediate coplanar hit");
    Check(!RaycastTerrain(data, Ray({.5f, 1e-10f, .5f}, {1, 0, 0}), .2f, hit), "parallel offset remains a miss at small world scales");
    std::cout << "TerrainQuerySmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
