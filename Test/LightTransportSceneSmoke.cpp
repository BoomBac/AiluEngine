#include "Render/LightTransport/CpuTraceScene.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <span>
#include <vector>

namespace
{
    using namespace Ailu::Render::LightTransport;
    using Ailu::String;

    struct OracleHit
    {
        double _t = std::numeric_limits<double>::infinity();
        double _bary_u = 0.0;
        double _bary_v = 0.0;
        uint32_t _source_index = 0u;
    };

    uint32_t s_checks = 0u;
    uint32_t s_failures = 0u;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::fprintf(stderr, "FAIL: %s\n", message);
        }
    }

    float Dot(const float3 &left, const float3 &right)
    {
        return left.x * right.x + left.y * right.y + left.z * right.z;
    }

    float3 Normalize(const float3 &value)
    {
        const float inverse_length = 1.0f / std::sqrt(Dot(value, value));
        return float3(value.x * inverse_length, value.y * inverse_length, value.z * inverse_length);
    }

    CpuTraceTriangle MakeTriangle(float z, float extent, uint32_t primitive_index, uint32_t local_triangle_index,
                                  uint32_t material_index, uint32_t mask = 0xffffffffu)
    {
        CpuTraceTriangle triangle;
        triangle._positions[0] = float3(-extent, -extent, z);
        triangle._positions[1] = float3(extent, -extent, z);
        triangle._positions[2] = float3(-extent, extent, z);
        for (auto &normal : triangle._normals)
            normal = float3(0.0f, 0.0f, -1.0f); // Verify incident-facing recovery flips authored normals for front hits.
        triangle._uvs[0] = float2(0.1f, 0.2f);
        triangle._uvs[1] = float2(0.9f, 0.2f);
        triangle._uvs[2] = float2(0.1f, 0.8f);
        triangle._primitive_index = primitive_index;
        triangle._submesh_index = primitive_index + 100u;
        triangle._triangle_index = local_triangle_index;
        triangle._material_index = material_index;
        triangle._mask = mask;
        return triangle;
    }

    std::vector<CpuTraceMaterial> MakeMaterials()
    {
        CpuTraceMaterial first;
        first._albedo = float3(0.8f, 0.2f, 0.1f);
        CpuTraceMaterial second;
        second._albedo = float3(0.1f, 0.6f, 0.9f);
        return {first, second};
    }

    bool OracleIntersect(const CpuTraceTriangle &triangle, uint32_t source_index, const CpuTraceRay &ray, OracleHit &hit)
    {
        if ((triangle._mask & ray._mask) == 0u)
            return false;

        const double direction_x = ray._direction.x;
        const double direction_y = ray._direction.y;
        const double direction_z = ray._direction.z;
        const double edge1_x = double(triangle._positions[1].x) - triangle._positions[0].x;
        const double edge1_y = double(triangle._positions[1].y) - triangle._positions[0].y;
        const double edge1_z = double(triangle._positions[1].z) - triangle._positions[0].z;
        const double edge2_x = double(triangle._positions[2].x) - triangle._positions[0].x;
        const double edge2_y = double(triangle._positions[2].y) - triangle._positions[0].y;
        const double edge2_z = double(triangle._positions[2].z) - triangle._positions[0].z;
        const double p_x = direction_y * edge2_z - direction_z * edge2_y;
        const double p_y = direction_z * edge2_x - direction_x * edge2_z;
        const double p_z = direction_x * edge2_y - direction_y * edge2_x;
        const double determinant = edge1_x * p_x + edge1_y * p_y + edge1_z * p_z;
        if (std::abs(determinant) <= 1e-14)
            return false;

        const double inverse_determinant = 1.0 / determinant;
        const double origin_x = double(ray._origin.x) - triangle._positions[0].x;
        const double origin_y = double(ray._origin.y) - triangle._positions[0].y;
        const double origin_z = double(ray._origin.z) - triangle._positions[0].z;
        const double u = (origin_x * p_x + origin_y * p_y + origin_z * p_z) * inverse_determinant;
        const double q_x = origin_y * edge1_z - origin_z * edge1_y;
        const double q_y = origin_z * edge1_x - origin_x * edge1_z;
        const double q_z = origin_x * edge1_y - origin_y * edge1_x;
        const double v = (direction_x * q_x + direction_y * q_y + direction_z * q_z) * inverse_determinant;
        if (u < 0.0 || v < 0.0 || u + v > 1.0)
            return false;

        const double t = (edge2_x * q_x + edge2_y * q_y + edge2_z * q_z) * inverse_determinant;
        if (t < ray._t_min || t >= ray._t_max)
            return false;
        hit = {t, u, v, source_index};
        return true;
    }

    bool OracleClosest(std::span<const CpuTraceTriangle> triangles, const CpuTraceRay &ray, OracleHit &closest)
    {
        bool found = false;
        for (uint32_t source_index = 0u; source_index < triangles.size(); ++source_index)
        {
            const auto &triangle = triangles[source_index];
            OracleHit candidate;
            if (!OracleIntersect(triangle, source_index, ray, candidate))
                continue;
            if (!found || candidate._t < closest._t)
            {
                closest = candidate;
                found = true;
            }
        }
        return found;
    }

    bool BuildScene(CpuTraceScene &scene, const std::vector<CpuTraceTriangle> &triangles,
                    const std::vector<CpuTraceMaterial> &materials, uint64_t revision, String &error,
                    const std::vector<CpuTraceLight> &lights = {})
    {
        return scene.Build({triangles, materials, lights, revision}, error);
    }

    void TestEmptyAndTransactionalBuild()
    {
        CpuTraceScene scene;
        String error;
        const std::vector<CpuTraceTriangle> no_triangles;
        const std::vector<CpuTraceMaterial> no_materials;
        Check(BuildScene(scene, no_triangles, no_materials, 1u, error), "empty trace scene builds");
        Check(scene.IsBuilt() && scene.Triangles().empty() && scene.BvhNodes().empty(), "empty snapshot owns an empty BVH");
        CpuTraceRay ray;
        CpuTraceHit hit;
        Check(!scene.TraceClosest(ray, hit) && !scene.TraceAny(ray), "empty scene has no closest or any hit");

        auto materials = MakeMaterials();
        std::vector<CpuTraceTriangle> triangles{MakeTriangle(0.0f, 2.0f, 7u, 3u, 0u)};
        CpuTraceLight light;
        light._id = 23u;
        light._position = float3(1.0f, 2.0f, 3.0f);
        light._radiance = float3(4.0f, 5.0f, 6.0f);
        std::vector<CpuTraceLight> lights{light};
        Check(BuildScene(scene, triangles, materials, 2u, error, lights), "single triangle builds");
        const auto old_revision = scene.SnapshotRevision();
        const auto old_triangle = scene.Triangles()[0]._positions[0];
        const auto old_albedo = scene.Materials()[0]._albedo;
        const auto old_light_position = scene.Lights()[0]._position;
        triangles[0]._positions[0] = float3(500.0f, 600.0f, 700.0f);
        materials[0]._albedo = float3(0.0f, 0.0f, 0.0f);
        lights[0]._position = float3(90.0f, 80.0f, 70.0f);
        Check(scene.Triangles()[0]._positions[0] == old_triangle && scene.Materials()[0]._albedo == old_albedo &&
                  scene.Lights()[0]._position == old_light_position,
              "snapshot owns geometry, material, and light values independently of caller storage");

        auto invalid = MakeTriangle(0.0f, 1.0f, 9u, 2u, 99u);
        const std::vector<CpuTraceTriangle> invalid_triangles{invalid};
        error.clear();
        Check(!BuildScene(scene, invalid_triangles, materials, 3u, error) && !error.empty(),
              "invalid material reference rejects the new snapshot with a diagnostic");
        Check(scene.SnapshotRevision() == old_revision && scene.Triangles().size() == 1u &&
                  scene.Triangles()[0]._positions[0] == old_triangle,
              "failed Build leaves the previously committed snapshot intact");
    }

    void TestRayContractAndSurfaceRecovery()
    {
        const auto materials = MakeMaterials();
        std::vector<CpuTraceTriangle> triangles{
            MakeTriangle(0.0f, 2.0f, 17u, 2u, 0u, 1u),
            MakeTriangle(-1.0f, 2.0f, 31u, 5u, 1u, 1u),
            MakeTriangle(0.5f, 0.5f, 43u, 1u, 0u, 2u)};
        CpuTraceScene scene;
        String error;
        Check(BuildScene(scene, triangles, materials, 47u, error), "multiple triangles build into an owned snapshot");
        Check(scene.BvhNodes().size() > 0u && scene.ReorderedIndices().size() == triangles.size(),
              "BVH stores every source triangle with a reordered index map");

        CpuTraceRay ray;
        ray._origin = float3(0.0f, 0.0f, 2.0f);
        ray._direction = float3(0.0f, 0.0f, -1.0f);
        ray._mask = 3u;
        CpuTraceHit hit;
        Check(scene.TraceClosest(ray, hit) && scene.TraceAny(ray), "front-facing finite ray intersects the nearest masked triangle");
        Check(std::abs(hit._t - 1.5f) < 1e-6f && hit._primitive_index == 43u && hit._triangle_index == 1u &&
                  hit._material_index == 0u && hit._front_face,
              "closest hit preserves stable source IDs, nearest distance and winding front-face");

        CpuTraceSurface surface;
        Check(scene.LoadSurface(ray, hit, surface), "valid closest hit restores a surface without a second query");
        Check(std::abs(surface._world_position.z - 0.5f) < 1e-6f && surface._geometric_normal.z > 0.999f &&
                  surface._shading_normal.z > 0.999f && surface._front_face &&
                  surface._primitive_index == 43u && surface._triangle_index == 1u,
              "surface recovery keeps winding normal and faces interpolated shading normal against the ray");
        Check(std::abs(surface._uv.x - 0.5f) < 1e-6f && std::abs(surface._uv.y - 0.5f) < 1e-6f,
              "surface recovery interpolates UV with barycentric weights for v1 and v2");

        ray._mask = 1u;
        ray._origin = float3(0.0f, 0.0f, 1.0f);
        Check(scene.TraceClosest(ray, hit) && hit._primitive_index == 17u,
              "shared diagonal edge intersection follows the oracle barycentric convention");

        ray._origin = float3(0.0f, 0.0f, 1.0f);
        ray._t_min = 1.0f;
        ray._t_max = 1.0f + 1e-4f;
        Check(scene.TraceClosest(ray, hit) && std::abs(hit._t - 1.0f) < 1e-6f,
              "ray t_min is inclusive");
        ray._t_min = 0.0f;
        ray._t_max = 1.0f;
        Check(!scene.TraceClosest(ray, hit), "ray t_max is exclusive");

        ray._t_max = 10.0f;
        ray._mask = 4u;
        Check(!scene.TraceClosest(ray, hit) && !scene.TraceAny(ray), "non-overlapping ray mask rejects all geometry");

        ray._mask = 0xffffffffu;
        ray._direction = float3(0.0f, 0.0f, -2.0f);
        Check(!scene.TraceClosest(ray, hit), "non-unit ray directions are rejected");
        ray._direction = float3(0.0f, 0.0f, 0.0f);
        Check(!scene.TraceAny(ray), "zero ray direction is rejected");
        ray._direction = float3(0.0f, 0.0f, -1.0f);
        ray._t_min = -1.0f;
        Check(!scene.TraceClosest(ray, hit), "negative ray t_min is rejected");

        ray._t_min = 0.0f;
        ray._t_max = 10.0f;
        ray._origin = float3(0.0f, 0.0f, -2.0f);
        ray._direction = float3(0.0f, 0.0f, 1.0f);
        Check(scene.TraceClosest(ray, hit) && !hit._front_face, "back-side geometry remains two-sided and reports winding consistently");
        Check(scene.LoadSurface(ray, hit, surface) && surface._shading_normal.z < -0.999f && surface._geometric_normal.z > 0.999f,
              "back hit preserves geometric winding but flips shading normal toward the incident side");
    }

    uint32_t NextRandom(uint32_t &state)
    {
        state ^= state << 13u;
        state ^= state >> 17u;
        state ^= state << 5u;
        return state;
    }

    float RandomRange(uint32_t &state, float low, float high)
    {
        const float unit = static_cast<float>(NextRandom(state) & 0x00ffffffu) / 16777216.0f;
        return low + (high - low) * unit;
    }

    void TestFixedSeedOracle(uint32_t ray_count)
    {
        const auto materials = MakeMaterials();
        std::vector<CpuTraceTriangle> triangles{
            MakeTriangle(0.0f, 2.0f, 17u, 2u, 0u, 1u),
            MakeTriangle(-1.0f, 2.0f, 31u, 5u, 1u, 1u),
            MakeTriangle(0.5f, 0.5f, 43u, 1u, 0u, 2u),
            MakeTriangle(-2.0f, 100000.0f, 59u, 9u, 1u, 1u)};
        // Separate geometry makes the large/near-plane fixture skinny but non-degenerate.
        triangles[3]._positions[0] = float3(100000.0f, 100000.0f, -2.0f);
        triangles[3]._positions[1] = float3(100100.0f, 100000.0f, -2.0f);
        triangles[3]._positions[2] = float3(100000.0f, 100000.01f, -2.0f);
        for (uint32_t index = 0u; index < 128u; ++index)
        {
            const uint32_t cell = (index * 17u) % 128u;
            auto triangle = MakeTriangle(float(cell % 5u) * 0.2f, 0.5f, 1000u + index, index, index % 2u, 1u << (index % 2u));
            const float3 offset(float(cell % 16u) * 3.0f + 10.0f, float(cell / 16u) * 3.0f + 10.0f, 0.0f);
            for (auto &position : triangle._positions)
                position += offset;
            triangles.push_back(triangle);
        }

        CpuTraceScene scene;
        String error;
        const auto build_start = std::chrono::steady_clock::now();
        const bool built = BuildScene(scene, triangles, materials, 0x1020304050607080ull, error);
        const auto build_end = std::chrono::steady_clock::now();
        Check(built, "random-ray oracle fixture builds");
        if (!built)
            return;
        bool reordered = false;
        for (size_t index = 0u; index < scene.ReorderedIndices().size(); ++index)
            reordered = reordered || scene.ReorderedIndices()[index] != index;
        Check(scene.BvhNodeCount() > 1u && scene.MaximumBvhDepth() > 1u && reordered,
              "oracle fixture must exercise internal BVH nodes and actual source-index reordering");

        uint32_t random_state = 0x91e10da5u;
        uint32_t matched_hits = 0u;
        uint32_t matched_misses = 0u;
        bool barycentric_restoration_valid = true;
        for (uint32_t ray_index = 0u; ray_index < ray_count; ++ray_index)
        {
            const bool aim_at_geometry = ray_index % 11u != 0u;
            const uint32_t target_choice = NextRandom(random_state) % static_cast<uint32_t>(triangles.size() - 1u);
            const uint32_t target_index = target_choice >= 3u ? target_choice + 1u : target_choice;
            const auto &target_triangle = triangles[target_index];
            float bary_u = RandomRange(random_state, 0.0f, 1.0f);
            float bary_v = RandomRange(random_state, 0.0f, 1.0f);
            if (bary_u + bary_v > 1.0f)
            {
                bary_u = 1.0f - bary_u;
                bary_v = 1.0f - bary_v;
            }
            const float bary_w = 1.0f - bary_u - bary_v;
            float3 target(target_triangle._positions[0].x * bary_w + target_triangle._positions[1].x * bary_u +
                            target_triangle._positions[2].x * bary_v,
                        target_triangle._positions[0].y * bary_w + target_triangle._positions[1].y * bary_u +
                            target_triangle._positions[2].y * bary_v,
                        target_triangle._positions[0].z * bary_w + target_triangle._positions[1].z * bary_u +
                            target_triangle._positions[2].z * bary_v);
            if (!aim_at_geometry)
                target = float3(target.x + 5.0f, target.y + 5.0f, target.z);
            float3 direction(RandomRange(random_state, -0.25f, 0.25f), RandomRange(random_state, -0.25f, 0.25f),
                           (ray_index & 1u) == 0u ? -1.0f : 1.0f);
            const bool target_below = target.z < -0.5f;
            const bool direction_points_toward = target_below ? direction.z > 0.0f : direction.z < 0.0f;
            if (!direction_points_toward)
                direction.z = -direction.z;
            direction = Normalize(direction);
            const float distance = RandomRange(random_state, 0.25f, 5.0f);
            CpuTraceRay ray;
            ray._origin = target - direction * distance;
            ray._direction = direction;
            ray._t_min = RandomRange(random_state, 0.0f, 0.1f);
            ray._t_max = RandomRange(random_state, 2.0f, 8.0f);
            ray._mask = target_triangle._mask;

            OracleHit expected;
            const bool expected_closest = OracleClosest(triangles, ray, expected);
            CpuTraceHit actual;
            const bool actual_closest = scene.TraceClosest(ray, actual);
            const bool actual_any = scene.TraceAny(ray);
            if (expected_closest != actual_closest || actual_closest != actual_any)
            {
                Check(false, "fixed-seed 10k closest/any result differs from double-precision brute-force oracle");
                continue;
            }
            if (!expected_closest)
            {
                ++matched_misses;
                continue;
            }

            ++matched_hits;
            const auto &expected_triangle = triangles[expected._source_index];
            const double scale = std::max(1.0, std::abs(expected._t));
            if (std::abs(double(actual._t) - expected._t) > 2e-5 * scale ||
                actual._primitive_index != expected_triangle._primitive_index ||
                actual._submesh_index != expected_triangle._submesh_index ||
                actual._triangle_index != expected_triangle._triangle_index ||
                actual._material_index != expected_triangle._material_index ||
                std::abs(double(actual._barycentrics.x) - expected._bary_u) > 3e-5 ||
                std::abs(double(actual._barycentrics.y) - expected._bary_v) > 3e-5)
            {
                Check(false, "closest hit t, stable IDs, or v1/v2 barycentrics differ from brute-force oracle");
                continue;
            }

            CpuTraceSurface surface;
            if (!scene.LoadSurface(ray, actual, surface))
            {
                Check(false, "oracle-matched hit failed surface recovery");
                continue;
            }
            const double weight0 = 1.0 - expected._bary_u - expected._bary_v;
            const double expected_x = weight0 * expected_triangle._positions[0].x + expected._bary_u * expected_triangle._positions[1].x +
                                     expected._bary_v * expected_triangle._positions[2].x;
            const double expected_y = weight0 * expected_triangle._positions[0].y + expected._bary_u * expected_triangle._positions[1].y +
                                     expected._bary_v * expected_triangle._positions[2].y;
            const double expected_z = weight0 * expected_triangle._positions[0].z + expected._bary_u * expected_triangle._positions[1].z +
                                     expected._bary_v * expected_triangle._positions[2].z;
            const double ray_x = double(ray._origin.x) + expected._t * ray._direction.x;
            const double ray_y = double(ray._origin.y) + expected._t * ray._direction.y;
            const double ray_z = double(ray._origin.z) + expected._t * ray._direction.z;
            if (std::abs(double(surface._world_position.x) - expected_x) > 1e-3 ||
                std::abs(double(surface._world_position.y) - expected_y) > 1e-3 ||
                std::abs(double(surface._world_position.z) - expected_z) > 1e-3 ||
                std::abs(expected_x - ray_x) > 4e-5 * scale || std::abs(expected_y - ray_y) > 4e-5 * scale ||
                std::abs(expected_z - ray_z) > 4e-5 * scale)
                barycentric_restoration_valid = false;
            Check(surface._front_face == (Dot(ray._direction, surface._geometric_normal) < 0.0f),
                  "front-face flag matches world winding and ray direction");
        }

        Check(barycentric_restoration_valid, "barycentric surface position matches triangle interpolation and ray origin+t*direction");
        Check(matched_hits > ray_count / 2u && matched_misses > 0u,
              "oracle run includes a large deterministic hit sample and misses");
        const size_t estimated_owned_bytes = scene.Triangles().size_bytes() + scene.Materials().size_bytes() + scene.Lights().size_bytes() +
                                             scene.BvhNodes().size_bytes() + scene.ReorderedIndices().size_bytes();
        const double build_ms = std::chrono::duration<double, std::milli>(build_end - build_start).count();
        std::printf("oracle_rays=%u hits=%u misses=%u triangles=%zu bvh_nodes=%zu owned_bytes=%zu build_ms=%.3f\n",
                    ray_count, matched_hits, matched_misses, scene.Triangles().size(), scene.BvhNodes().size(),
                    estimated_owned_bytes, build_ms);
    }

    void TestStableTieAndLargeSkinnyTriangle()
    {
        const auto materials = MakeMaterials();
        auto first = MakeTriangle(0.0f, 2.0f, 101u, 9u, 0u);
        auto tied = first;
        tied._primitive_index = 202u;
        tied._triangle_index = 3u;
        auto large_skinny = MakeTriangle(-3.0f, 1.0f, 303u, 7u, 1u);
        large_skinny._positions[0] = float3(100000.0f, 100000.0f, -3.0f);
        large_skinny._positions[1] = float3(100100.0f, 100000.0f, -3.0f);
        large_skinny._positions[2] = float3(100000.0f, 100000.01f, -3.0f);
        const std::vector<CpuTraceTriangle> triangles{first, tied, large_skinny};
        CpuTraceScene scene;
        String error;
        Check(BuildScene(scene, triangles, materials, 88u, error), "tie and large skinny triangle fixture builds");

        CpuTraceRay ray;
        ray._origin = float3(0.0f, 0.0f, 1.0f);
        ray._direction = float3(0.0f, 0.0f, -1.0f);
        CpuTraceHit hit;
        Check(scene.TraceClosest(ray, hit) && hit._primitive_index == first._primitive_index &&
                  hit._source_triangle_index == 0u,
              "equidistant hits resolve to the lowest stable source-triangle index");

        ray._origin = float3(100010.0f, 100000.002f, -2.0f);
        ray._direction = float3(0.0f, 0.0f, -1.0f);
        ray._t_max = 2.0f;
        Check(scene.TraceClosest(ray, hit) && hit._primitive_index == large_skinny._primitive_index &&
                  std::abs(hit._t - 1.0f) < 1e-5f,
              "large-coordinate skinny triangle retains a finite near-plane intersection");

        CpuTraceTriangle sliver;
        sliver._positions[0] = float3(0.0f, 0.0f, 0.0f);
        sliver._positions[1] = float3(1.0f, 0.0f, 0.0f);
        sliver._positions[2] = float3(1.0f, 1e-9f, 0.0f);
        for (auto &normal : sliver._normals)
            normal = float3(0.0f, 0.0f, 1.0f);
        sliver._primitive_index = 404u;
        sliver._material_index = kNoCpuTraceMaterial;
        const std::vector<CpuTraceTriangle> sliver_triangles{sliver};
        const std::vector<CpuTraceMaterial> no_materials;
        Check(BuildScene(scene, sliver_triangles, no_materials, 89u, error),
              "finite, non-degenerate sliver triangle builds");
        ray._origin = float3(0.5f, 2e-10f, 1.0f);
        ray._direction = float3(0.0f, 0.0f, -1.0f);
        ray._t_min = 0.0f;
        ray._t_max = 2.0f;
        Check(scene.TraceClosest(ray, hit) && hit._primitive_index == sliver._primitive_index &&
                  std::abs(hit._t - 1.0f) < 1e-6f,
              "valid extremely skinny sliver triangle matches the bounded ray oracle");
        CpuTraceSurface surface;
        Check(scene.LoadSurface(ray, hit, surface) && std::abs(surface._world_position.y - 2e-10f) <= 1e-10f,
              "sliver hit barycentrics restore the original world-space point");
    }
}

int main()
{
    TestEmptyAndTransactionalBuild();
    TestRayContractAndSurfaceRecovery();
    TestStableTieAndLargeSkinnyTriangle();
    TestFixedSeedOracle(12000u);
    std::printf("LightTransportSceneSmoke checks=%u failures=%u\n", s_checks, s_failures);
    return s_failures == 0u ? 0 : 1;
}
