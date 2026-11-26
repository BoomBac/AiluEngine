#include "Render/Features/Surfel/SurfelPlacement.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <span>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    bool Check(bool condition, const char *message)
    {
        if (!condition)
            std::fprintf(stderr, "SurfelPlacementSmoke: %s\n", message);
        return condition;
    }

    bool IsInside(const Vector3f &point, const SurfaceTriangle &triangle, float tolerance = 2e-4f)
    {
        const Vector3f edge0 = triangle._b - triangle._a;
        const Vector3f edge1 = triangle._c - triangle._a;
        const Vector3f relative = point - triangle._a;
        const double d00 = static_cast<double>(edge0.x) * edge0.x + static_cast<double>(edge0.y) * edge0.y +
                           static_cast<double>(edge0.z) * edge0.z;
        const double d01 = static_cast<double>(edge0.x) * edge1.x + static_cast<double>(edge0.y) * edge1.y +
                           static_cast<double>(edge0.z) * edge1.z;
        const double d11 = static_cast<double>(edge1.x) * edge1.x + static_cast<double>(edge1.y) * edge1.y +
                           static_cast<double>(edge1.z) * edge1.z;
        const double d20 = static_cast<double>(relative.x) * edge0.x + static_cast<double>(relative.y) * edge0.y +
                           static_cast<double>(relative.z) * edge0.z;
        const double d21 = static_cast<double>(relative.x) * edge1.x + static_cast<double>(relative.y) * edge1.y +
                           static_cast<double>(relative.z) * edge1.z;
        const double denominator = d00 * d11 - d01 * d01;
        if (denominator <= 1e-24 * d00 * d11)
            return false;
        const double v = (d11 * d20 - d01 * d21) / denominator;
        const double w = (d00 * d21 - d01 * d20) / denominator;
        const double u = 1.0 - v - w;
        const double nx = static_cast<double>(edge0.y) * edge1.z - static_cast<double>(edge0.z) * edge1.y;
        const double ny = static_cast<double>(edge0.z) * edge1.x - static_cast<double>(edge0.x) * edge1.z;
        const double nz = static_cast<double>(edge0.x) * edge1.y - static_cast<double>(edge0.y) * edge1.x;
        const double plane_distance = static_cast<double>(relative.x) * nx + static_cast<double>(relative.y) * ny +
                                      static_cast<double>(relative.z) * nz;
        return u >= -tolerance && v >= -tolerance && w >= -tolerance && std::abs(plane_distance) < 1e-3;
    }

    bool SameCandidates(const SurfelCandidateBuildResult &lhs, const SurfelCandidateBuildResult &rhs)
    {
        if (lhs._candidates.size() != rhs._candidates.size())
            return false;
        for (size_t index = 0; index < lhs._candidates.size(); ++index)
        {
            const SurfelCandidate &a = lhs._candidates[index];
            const SurfelCandidate &b = rhs._candidates[index];
            if (a._position != b._position || a._normal != b._normal || a._surface_id != b._surface_id ||
                a._source_triangle != b._source_triangle)
                return false;
        }
        return true;
    }

    bool CheckTriangleCandidates(std::span<const SurfaceTriangle> triangles, const SurfelCandidateBuildResult &result)
    {
        if (!Check(result.Succeeded(), "valid triangles should generate candidates"))
            return false;
        for (const SurfelCandidate &candidate : result._candidates)
        {
            if (!Check(candidate._source_triangle < triangles.size(), "candidate source index is invalid"))
                return false;
            const SurfaceTriangle &source = triangles[candidate._source_triangle];
            if (!Check(IsInside(candidate._position, source), "candidate is outside its source triangle"))
                return false;
            const float normal_length_sq = DotProduct(candidate._normal, candidate._normal);
            if (!Check(std::abs(normal_length_sq - 1.0f) < 1e-5f, "candidate normal is not normalized"))
                return false;
        }
        return true;
    }

    SurfaceTriangle MakeTriangle(const Vector3f &a, const Vector3f &b, const Vector3f &c, u32 surface_id)
    {
        return {a, b, c, Normalize(CrossProduct(b - a, c - a)), surface_id};
    }
}

int main()
{
    using namespace Ailu;
    using namespace Ailu::Render;
    SurfelCandidateConfig config;
    config._sample_spacing = 0.5f;

    const std::vector<SurfaceTriangle> primary = {
        MakeTriangle(Vector3f(-1.0f, 0.0f, -1.0f), Vector3f(1.0f, 0.0f, -1.0f),
                     Vector3f(-1.0f, 0.0f, 1.0f), 4u),
        MakeTriangle(Vector3f(1.0f, 0.0f, -1.0f), Vector3f(1.0f, 0.0f, 1.0f),
                     Vector3f(-1.0f, 0.0f, 1.0f), 4u)};
    const auto plane = GenerateSurfelCandidates(primary, config);
    if (!CheckTriangleCandidates(primary, plane) || plane._candidates.empty() ||
        !Check(plane._stats._max_leaf_edge <= config._sample_spacing * 0.5f + 1e-6f,
               "leaf edge exceeds the half-spacing bound") ||
        !Check(SameCandidates(plane, GenerateSurfelCandidates(primary, config)), "generation order is not deterministic"))
        return 1;

    const SurfaceTriangle large = MakeTriangle(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(3.0f, 0.0f, 0.0f),
                                                Vector3f(0.0f, 0.0f, 3.0f), 8u);
    const std::vector<SurfaceTriangle> large_input{large};
    const auto large_result = GenerateSurfelCandidates(large_input, config);
    if (!CheckTriangleCandidates(large_input, large_result) || large_result._candidates.size() < 16u)
        return 1;

    const SurfaceTriangle sliver = MakeTriangle(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(8.0f, 0.0f, 0.0f),
                                                 Vector3f(0.0f, 0.0f, 0.01f), 9u);
    const std::vector<SurfaceTriangle> sliver_input{sliver};
    const auto sliver_result = GenerateSurfelCandidates(sliver_input, config);
    if (!CheckTriangleCandidates(sliver_input, sliver_result) || sliver_result._candidates.empty())
        return 1;

    const SurfaceTriangle tiny = MakeTriangle(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1e-5f, 0.0f, 0.0f),
                                               Vector3f(0.0f, 0.0f, 1e-5f), 10u);
    const std::vector<SurfaceTriangle> tiny_input{tiny};
    const auto tiny_result = GenerateSurfelCandidates(tiny_input, config);
    if (!CheckTriangleCandidates(tiny_input, tiny_result) || tiny_result._candidates.size() != 1u)
        return 1;

    const SurfaceTriangle degenerate{Vector3f::kZero, Vector3f(1.0f, 0.0f, 0.0f), Vector3f(2.0f, 0.0f, 0.0f),
                                     Vector3f::kUp, 11u};
    const std::vector<SurfaceTriangle> degenerate_input{degenerate};
    const auto degenerate_result = GenerateSurfelCandidates(degenerate_input, config);
    if (!Check(degenerate_result.Succeeded() && degenerate_result._candidates.empty() &&
               degenerate_result._stats._degenerate_triangle_count == 1u, "degenerate triangle handling failed"))
        return 1;

    SurfaceTriangle invalid = large;
    invalid._normal.x = std::numeric_limits<float>::quiet_NaN();
    const std::vector<SurfaceTriangle> invalid_input{invalid};
    const auto invalid_result = GenerateSurfelCandidates(invalid_input, config);
    if (!Check(invalid_result._error == ESurfelCandidateBuildError::kInvalidTriangle &&
               invalid_result._candidates.empty(), "invalid normal should fail atomically"))
        return 1;

    invalid = large;
    invalid._b.x = std::numeric_limits<float>::quiet_NaN();
    const std::vector<SurfaceTriangle> non_finite_vertex_input{invalid};
    const auto non_finite_vertex_result = GenerateSurfelCandidates(non_finite_vertex_input, config);
    if (!Check(non_finite_vertex_result._error == ESurfelCandidateBuildError::kInvalidTriangle &&
               non_finite_vertex_result._candidates.empty(), "non-finite vertices should fail atomically"))
        return 1;

    for (float spacing : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(), 0.5e-6f})
    {
        SurfelCandidateConfig invalid_config = config;
        invalid_config._sample_spacing = spacing;
        const auto invalid_config_result = GenerateSurfelCandidates(primary, invalid_config);
        if (!Check(invalid_config_result._error == ESurfelCandidateBuildError::kInvalidConfig &&
                   invalid_config_result._candidates.empty(), "invalid spacing should fail atomically"))
            return 1;
    }

    SurfelCandidateConfig no_candidates = config;
    no_candidates._max_candidate_count = 1u;
    const auto candidate_budget_result = GenerateSurfelCandidates(primary, no_candidates);
    if (!Check(candidate_budget_result._error == ESurfelCandidateBuildError::kCandidateBudgetExceeded &&
               candidate_budget_result._candidates.empty(), "candidate budget should fail atomically"))
        return 1;

    SurfelCandidateConfig no_work = config;
    no_work._max_processed_nodes = 1u;
    const auto work_budget_result = GenerateSurfelCandidates(primary, no_work);
    if (!Check(work_budget_result._error == ESurfelCandidateBuildError::kWorkBudgetExceeded &&
               work_budget_result._candidates.empty(), "work budget should fail atomically"))
        return 1;

    SurfelCandidateConfig tiny_spacing = config;
    tiny_spacing._sample_spacing = 0.01f;
    tiny_spacing._max_processed_nodes = 10000u;
    const SurfaceTriangle precision_limited = MakeTriangle(Vector3f(100000000.0f, 0.0f, 0.0f),
        Vector3f(100000008.0f, 0.0f, 0.0f), Vector3f(100000000.0f, 0.0f, 8.0f), 12u);
    const std::vector<SurfaceTriangle> precision_input{precision_limited};
    const auto stalled_result = GenerateSurfelCandidates(precision_input, tiny_spacing);
    if (!Check(stalled_result._error == ESurfelCandidateBuildError::kSubdivisionStalled &&
               stalled_result._candidates.empty(), "float subdivision stall should fail atomically"))
        return 1;

    std::printf("SurfelPlacementSmoke: PASS plane_candidates=%zu large_candidates=%zu sliver_candidates=%zu max_leaf_edge=%.9g\n",
                plane._candidates.size(), large_result._candidates.size(), sliver_result._candidates.size(), plane._stats._max_leaf_edge);
    return 0;
}
