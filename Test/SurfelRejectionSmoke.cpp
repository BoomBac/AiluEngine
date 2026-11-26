#include "Render/Features/Surfel/SurfelPlacement.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    constexpr double kTolerance = 1.0e-4;
    u32 s_passed_cases = 0u;

    void Check(bool condition, const std::string &message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    double DistanceSq(const Vector3f &first, const Vector3f &second)
    {
        const double x = static_cast<double>(first.x) - second.x;
        const double y = static_cast<double>(first.y) - second.y;
        const double z = static_cast<double>(first.z) - second.z;
        return x * x + y * y + z * z;
    }

    Vector3f Position(float x, float y, float z = 0.0f)
    {
        return Vector3f(x, y, z);
    }

    SurfelCandidate Candidate(float x, float y, float z, Vector3f normal, u32 surface_id)
    {
        return {Position(x, y, z), normal, surface_id, 0u};
    }

    bool IsRedundant(const SurfelCandidate &candidate, const SurfelCandidate &accepted, float spacing)
    {
        constexpr double kNormalDotThreshold = 0.95;
        constexpr double kPlaneDistanceScale = 0.1;
        if (candidate._surface_id != accepted._surface_id)
            return false;

        const double dx = static_cast<double>(candidate._position.x) - accepted._position.x;
        const double dy = static_cast<double>(candidate._position.y) - accepted._position.y;
        const double dz = static_cast<double>(candidate._position.z) - accepted._position.z;
        const double spacing_sq = static_cast<double>(spacing) * spacing;
        if (dx * dx + dy * dy + dz * dz > spacing_sq)
            return false;

        const double normal_dot = static_cast<double>(candidate._normal.x) * accepted._normal.x +
                                  static_cast<double>(candidate._normal.y) * accepted._normal.y +
                                  static_cast<double>(candidate._normal.z) * accepted._normal.z;
        if (normal_dot < kNormalDotThreshold)
            return false;

        const double candidate_plane = std::abs(dx * candidate._normal.x + dy * candidate._normal.y +
                                                dz * candidate._normal.z);
        const double accepted_plane = std::abs(dx * accepted._normal.x + dy * accepted._normal.y +
                                               dz * accepted._normal.z);
        const double plane_threshold = static_cast<double>(spacing) * kPlaneDistanceScale;
        return candidate_plane <= plane_threshold && accepted_plane <= plane_threshold;
    }

    std::vector<u32> BruteAcceptedIndices(const std::vector<SurfelCandidate> &candidates,
                                          const SurfelPlacementConfig &config)
    {
        std::vector<u32> order(candidates.size());
        std::iota(order.begin(), order.end(), 0u);
        std::mt19937 rng(config._seed);
        std::shuffle(order.begin(), order.end(), rng);
        std::vector<u32> accepted;
        for (u32 candidate_index : order)
        {
            const bool redundant = std::any_of(accepted.begin(), accepted.end(), [&](u32 accepted_index)
            {
                return IsRedundant(candidates[candidate_index], candidates[accepted_index], config._sample_spacing);
            });
            if (!redundant)
                accepted.push_back(candidate_index);
        }
        return accepted;
    }

    void CheckMatchesBruteForce(const std::vector<SurfelCandidate> &candidates, const SurfelPlacementConfig &config,
                                const SurfelPlacementResult &result, const std::string &label)
    {
        const auto expected = BruteAcceptedIndices(candidates, config);
        Check(expected == result._accepted_candidate_indices,
              label + ": spatial hash accepted indices differ from brute-force scan");
    }

    void CheckAcceptedPairs(const std::vector<SurfelCandidate> &candidates, const SurfelPlacementConfig &config,
                           const SurfelPlacementResult &result, const std::string &label)
    {
        for (size_t first = 0u; first < result._accepted_candidate_indices.size(); ++first)
            for (size_t second = first + 1u; second < result._accepted_candidate_indices.size(); ++second)
                Check(!IsRedundant(candidates[result._accepted_candidate_indices[first]],
                                   candidates[result._accepted_candidate_indices[second]], config._sample_spacing),
                      label + ": two accepted candidates violate compatible-surface exclusion");
    }

    void CheckMaximal(const std::vector<SurfelCandidate> &candidates, const SurfelPlacementConfig &config,
                      const SurfelPlacementResult &result, const std::string &label)
    {
        std::vector<bool> accepted(candidates.size(), false);
        for (u32 index : result._accepted_candidate_indices)
        {
            Check(index < accepted.size(), label + ": accepted original index is out of range");
            accepted[index] = true;
        }
        for (size_t candidate_index = 0u; candidate_index < candidates.size(); ++candidate_index)
        {
            if (accepted[candidate_index])
                continue;
            const bool has_compatible_neighbor = std::any_of(result._accepted_candidate_indices.begin(),
                result._accepted_candidate_indices.end(), [&](u32 accepted_index)
                {
                    return IsRedundant(candidates[candidate_index], candidates[accepted_index], config._sample_spacing);
                });
            Check(has_compatible_neighbor, label + ": a candidate was rejected without a compatible accepted neighbor");
        }
    }

    std::vector<SurfaceTriangle> MakePlane(float minimum, float maximum, u32 divisions, u32 surface_id)
    {
        std::vector<SurfaceTriangle> triangles;
        const float step = (maximum - minimum) / static_cast<float>(divisions);
        triangles.reserve(static_cast<size_t>(divisions) * divisions * 2u);
        for (u32 y = 0u; y < divisions; ++y)
        {
            for (u32 x = 0u; x < divisions; ++x)
            {
                const float x0 = minimum + static_cast<float>(x) * step;
                const float y0 = minimum + static_cast<float>(y) * step;
                const float x1 = x0 + step;
                const float y1 = y0 + step;
                triangles.push_back({Position(x0, y0), Position(x1, y0), Position(x1, y1), Vector3f::kForward,
                                     surface_id});
                triangles.push_back({Position(x0, y0), Position(x1, y1), Position(x0, y1), Vector3f::kForward,
                                     surface_id});
            }
        }
        return triangles;
    }

    std::vector<double> PlaneCoverageDistances(const std::vector<SurfelCandidate> &surfels, float minimum, float maximum,
                                               float sample_step, u32 surface_id)
    {
        std::vector<double> distances;
        const u32 sample_count = static_cast<u32>(std::ceil((maximum - minimum) / sample_step));
        for (u32 y = 0u; y <= sample_count; ++y)
        {
            const float py = y == sample_count ? maximum : minimum + static_cast<float>(y) * sample_step;
            for (u32 x = 0u; x <= sample_count; ++x)
            {
                const float px = x == sample_count ? maximum : minimum + static_cast<float>(x) * sample_step;
                const Vector3f point = Position(px, py);
                double nearest_sq = std::numeric_limits<double>::infinity();
                for (const auto &surfel : surfels)
                    if (surfel._surface_id == surface_id)
                        nearest_sq = std::min(nearest_sq, DistanceSq(point, surfel._position));
                Check(std::isfinite(nearest_sq), "coverage query has no surfels for target surface");
                distances.push_back(std::sqrt(nearest_sq));
            }
        }
        return distances;
    }

    std::pair<double, double> CoverageSummary(std::vector<double> distances)
    {
        std::sort(distances.begin(), distances.end());
        const size_t p95_index = static_cast<size_t>(std::ceil(0.95 * distances.size())) - 1u;
        return {distances.back(), distances[p95_index]};
    }

    SurfelCandidateBuildResult GeneratePlaneCandidates(u32 divisions, u32 surface_id, float spacing)
    {
        const auto triangles = MakePlane(-2.0f, 2.0f, divisions, surface_id);
        SurfelCandidateConfig candidate_config;
        candidate_config._sample_spacing = spacing;
        candidate_config._max_candidate_count = 1'000'000u;
        return GenerateSurfelCandidates(triangles, candidate_config);
    }

    void Run(const char *name, void (*test)())
    {
        test();
        ++s_passed_cases;
        std::cout << "PASS case=" << name << '\n';
    }

    void TestTwoTrianglePlaneCoverageAndStats()
    {
        const auto generated = GeneratePlaneCandidates(1u, 7u, 0.2f);
        Check(generated.Succeeded(), std::string("two-triangle candidate generation failed: ") +
                                         SurfelCandidateBuildErrorToString(generated._error));
        SurfelPlacementConfig config;
        config._sample_spacing = 0.2f;
        const auto result = PlaceStaticSurfels(generated._candidates, config);
        Check(result.Succeeded(), std::string("two-triangle placement failed: ") + SurfelPlacementErrorToString(result._error));
        CheckMatchesBruteForce(generated._candidates, config, result, "two-triangle plane");
        CheckAcceptedPairs(generated._candidates, config, result, "two-triangle plane");
        CheckMaximal(generated._candidates, config, result, "two-triangle plane");

        const auto [maximum, p95] = CoverageSummary(PlaneCoverageDistances(result._surfels, -2.0f, 2.0f, 0.02f, 7u));
        const double coverage_limit = 4.0 * config._sample_spacing / 3.0 + kTolerance;
        Check(maximum <= coverage_limit, "two-triangle plane coverage exceeds 4h/3");
        Check(result._stats._candidate_count == generated._candidates.size(), "candidate count stat mismatch");
        Check(result._stats._accepted_count == result._surfels.size(), "accepted count stat mismatch");
        Check(result._stats._rejected_count + result._stats._accepted_count == result._stats._candidate_count,
              "rejected and accepted stats do not sum to candidate count");
        Check(result._stats._surface_counts.size() == 1u && result._stats._surface_counts.at(7u) == result._surfels.size(),
              "per-surface accepted count mismatch");
        std::cout << "METRIC case=two_triangle_plane triangles=2 candidates=" << generated._candidates.size()
                  << " surfels=" << result._surfels.size() << " max_coverage=" << maximum << " p95_coverage=" << p95
                  << " max_cell_occupancy=" << result._stats._max_cell_occupancy
                  << " placement_ms=" << result._stats._placement_ms << '\n';
    }

    void TestRetessellatedPlaneAndSpacingResponse()
    {
        const auto generated = GeneratePlaneCandidates(20u, 3u, 0.2f);
        Check(generated.Succeeded(), "retessellated plane candidate generation failed");
        SurfelPlacementConfig config;
        config._sample_spacing = 0.2f;
        const auto result = PlaceStaticSurfels(generated._candidates, config);
        Check(result.Succeeded(), std::string("retessellated plane placement failed: ") +
                                     SurfelPlacementErrorToString(result._error));
        CheckMatchesBruteForce(generated._candidates, config, result, "retessellated plane");
        CheckAcceptedPairs(generated._candidates, config, result, "retessellated plane");
        CheckMaximal(generated._candidates, config, result, "retessellated plane");
        const auto [maximum, p95] = CoverageSummary(PlaneCoverageDistances(result._surfels, -2.0f, 2.0f, 0.02f, 3u));
        const double coverage_limit = 4.0 * config._sample_spacing / 3.0 + kTolerance;
        Check(maximum <= coverage_limit, "retessellated plane coverage exceeds 4h/3");

        const auto coarse = GeneratePlaneCandidates(1u, 1u, 0.4f);
        const auto fine = GeneratePlaneCandidates(1u, 1u, 0.1f);
        Check(coarse.Succeeded() && fine.Succeeded(), "spacing candidate generation failed");
        SurfelPlacementConfig coarse_config;
        coarse_config._sample_spacing = 0.4f;
        SurfelPlacementConfig fine_config;
        fine_config._sample_spacing = 0.1f;
        const auto coarse_result = PlaceStaticSurfels(coarse._candidates, coarse_config);
        const auto fine_result = PlaceStaticSurfels(fine._candidates, fine_config);
        Check(coarse_result.Succeeded() && fine_result.Succeeded(), "spacing placement failed");
        CheckMatchesBruteForce(coarse._candidates, coarse_config, coarse_result, "coarse spacing");
        CheckMatchesBruteForce(fine._candidates, fine_config, fine_result, "fine spacing");
        Check(fine_result._surfels.size() > coarse_result._surfels.size(), "smaller spacing should increase plane sample density");
        std::cout << "METRIC case=retessellated_plane grid=20x20 candidates=" << generated._candidates.size()
                  << " surfels=" << result._surfels.size() << " max_coverage=" << maximum << " p95_coverage=" << p95
                  << " coarse_h_0.4=" << coarse_result._surfels.size() << " fine_h_0.1=" << fine_result._surfels.size()
                  << " placement_ms=" << result._stats._placement_ms << '\n';
    }

    void TestNegativeCellsAndBruteForceEquivalence()
    {
        std::vector<SurfelCandidate> candidates;
        candidates.reserve(140u);
        for (u32 y = 0u; y < 7u; ++y)
            for (u32 x = 0u; x < 20u; ++x)
            {
                const float px = -1.05f + static_cast<float>(x) * 0.105f;
                const float py = -0.35f + static_cast<float>(y) * 0.11f;
                candidates.push_back(Candidate(px, py, 0.0f, Vector3f::kForward, x % 4u == 0u ? 1u : 0u));
            }
        candidates.push_back(Candidate(-0.2f, -0.2f, 0.0f, Vector3f::kForward, 2u));
        candidates.push_back(Candidate(0.0f, 0.0f, 0.0f, Vector3f::kForward, 2u));
        candidates.push_back(Candidate(0.2f, 0.2f, 0.0f, Vector3f::kForward, 2u));
        candidates.push_back(Candidate(0.20001f, 0.2f, 0.0f, Vector3f::kForward, 2u));

        SurfelPlacementConfig config;
        config._sample_spacing = 0.2f;
        config._seed = 11u;
        const auto result = PlaceStaticSurfels(candidates, config);
        Check(result.Succeeded(), std::string("negative-cell placement failed: ") + SurfelPlacementErrorToString(result._error));
        CheckMatchesBruteForce(candidates, config, result, "negative coordinates and cell boundaries");
        CheckAcceptedPairs(candidates, config, result, "negative coordinates and cell boundaries");
        CheckMaximal(candidates, config, result, "negative coordinates and cell boundaries");

        const auto repeated = PlaceStaticSurfels(candidates, config);
        Check(repeated.Succeeded() && repeated._accepted_candidate_indices == result._accepted_candidate_indices,
              "repeat placement changed accepted original indices");
        Check(repeated._surfels.size() == result._surfels.size(), "repeat placement changed surfel count");
        for (size_t index = 0u; index < result._surfels.size(); ++index)
        {
            const auto &first = result._surfels[index];
            const auto &second = repeated._surfels[index];
            Check(first._position == second._position && first._normal == second._normal &&
                      first._surface_id == second._surface_id && first._source_triangle == second._source_triangle,
                  "repeat placement changed surfel fields");
        }
        Check(result._stats._max_cell_occupancy >= 2u, "same-cell multiple-point occupancy was not represented");
        std::cout << "METRIC case=negative_cells candidates=" << candidates.size() << " surfels=" << result._surfels.size()
                  << " max_cell_occupancy=" << result._stats._max_cell_occupancy
                  << " placement_ms=" << result._stats._placement_ms << '\n';
    }

    void TestThinLayersDifferentSurfacesAndCorner()
    {
        SurfelPlacementConfig config;
        config._sample_spacing = 0.2f;
        std::vector<SurfelCandidate> opposite{
            Candidate(0, 0, 0, Vector3f::kForward, 4u),
            Candidate(0.01f, 0, 0.01f, -Vector3f::kForward, 4u)};
        const auto opposite_result = PlaceStaticSurfels(opposite, config);
        Check(opposite_result.Succeeded() && opposite_result._surfels.size() == 2u,
              "thin opposite-normal layers must both be retained");
        CheckMatchesBruteForce(opposite, config, opposite_result, "opposite-normal layers");
        CheckMaximal(opposite, config, opposite_result, "opposite-normal layers");

        std::vector<SurfelCandidate> offset_plane{
            Candidate(0, 0, 0, Vector3f::kForward, 6u),
            Candidate(0.01f, 0, 0.03f, Vector3f::kForward, 6u)};
        const auto plane_result = PlaceStaticSurfels(offset_plane, config);
        Check(plane_result.Succeeded() && plane_result._surfels.size() == 2u,
              "same-normal points outside bidirectional plane tolerance must both be retained");
        CheckMatchesBruteForce(offset_plane, config, plane_result, "parallel offset planes");
        CheckMaximal(offset_plane, config, plane_result, "parallel offset planes");

        std::vector<SurfelCandidate> separate_ids{
            Candidate(0, 0, 0, Vector3f::kForward, 4u),
            Candidate(0.01f, 0, 0, Vector3f::kForward, 5u)};
        const auto id_result = PlaceStaticSurfels(separate_ids, config);
        Check(id_result.Succeeded() && id_result._surfels.size() == 2u,
              "same-normal candidates with different surface IDs must both be retained");
        CheckMatchesBruteForce(separate_ids, config, id_result, "separate surface IDs");
        CheckMaximal(separate_ids, config, id_result, "separate surface IDs");

        std::vector<SurfelCandidate> corner{
            Candidate(0, 0, 0, Vector3f::kForward, 8u),
            Candidate(0.01f, 0.01f, 0, Vector3f::kUp, 8u),
            Candidate(0.02f, 0.02f, 0, Vector3f::kRight, 8u)};
        const auto corner_result = PlaceStaticSurfels(corner, config);
        Check(corner_result.Succeeded() && corner_result._surfels.size() == 3u,
              "normal-incompatible points around a corner must not exclude each other");
        CheckMatchesBruteForce(corner, config, corner_result, "corner surface");
        CheckMaximal(corner, config, corner_result, "corner surface");

        std::vector<SurfelCandidate> same_cell{
            Candidate(0.01f, 0.01f, 0, Vector3f::kForward, 1u),
            Candidate(0.02f, 0.01f, 0, Vector3f::kForward, 2u),
            Candidate(0.03f, 0.01f, 0, -Vector3f::kForward, 1u),
            Candidate(0.04f, 0.01f, 0, Vector3f::kUp, 1u)};
        const auto same_cell_result = PlaceStaticSurfels(same_cell, config);
        Check(same_cell_result.Succeeded() && same_cell_result._surfels.size() >= 3u,
              "multiple incompatible candidates sharing one cell were incorrectly collapsed");
        CheckMatchesBruteForce(same_cell, config, same_cell_result, "multiple points in one cell");
        CheckMaximal(same_cell, config, same_cell_result, "multiple points in one cell");
    }

    void TestBudgetsAndInvalidInputs()
    {
        const std::vector<SurfelCandidate> separated{
            Candidate(-1.0f, 0, 0, Vector3f::kForward, 0u),
            Candidate(0.0f, 0, 0, Vector3f::kForward, 0u),
            Candidate(1.0f, 0, 0, Vector3f::kForward, 0u)};
        SurfelPlacementConfig config;
        config._sample_spacing = 0.2f;
        config._max_candidate_count = 2u;
        auto result = PlaceStaticSurfels(separated, config);
        Check(!result.Succeeded() && result._surfels.empty() && result._accepted_candidate_indices.empty(),
              "candidate-budget failure must not return partial placement");
        Check(result._error == ESurfelPlacementError::kCandidateBudgetExceeded,
              "candidate-budget failure reports the wrong error");

        config._max_candidate_count = 8u;
        config._max_surfel_count = 1u;
        result = PlaceStaticSurfels(separated, config);
        Check(!result.Succeeded() && result._surfels.empty() && result._accepted_candidate_indices.empty(),
              "surfel-budget failure must not return partial placement");
        Check(result._error == ESurfelPlacementError::kSurfelBudgetExceeded,
              "surfel-budget failure reports the wrong error");

        config._max_surfel_count = 8u;
        auto bad_position = separated;
        bad_position[1]._position.x = std::numeric_limits<float>::quiet_NaN();
        result = PlaceStaticSurfels(bad_position, config);
        Check(!result.Succeeded() && result._surfels.empty() && result._error == ESurfelPlacementError::kInvalidCandidate,
              "non-finite candidate position must fail atomically");

        auto bad_normal = separated;
        bad_normal[1]._normal = Vector3f(0, 0, 2);
        result = PlaceStaticSurfels(bad_normal, config);
        Check(!result.Succeeded() && result._surfels.empty() && result._error == ESurfelPlacementError::kInvalidCandidate,
              "non-unit candidate normal must fail atomically");

        auto huge_coordinate = std::vector<SurfelCandidate>{Candidate(1.0e15f, 0, 0, Vector3f::kForward, 0u)};
        result = PlaceStaticSurfels(huge_coordinate, config);
        Check(!result.Succeeded() && result._surfels.empty() &&
                  result._error == ESurfelPlacementError::kCellCoordinateOutOfRange,
              "unrepresentable grid cell must fail atomically");

        config._sample_spacing = 0.0f;
        result = PlaceStaticSurfels(separated, config);
        Check(!result.Succeeded() && result._surfels.empty() && result._error == ESurfelPlacementError::kInvalidConfig,
              "invalid spacing must be rejected");
    }
}

int main()
{
    std::cout << std::unitbuf << std::setprecision(9);
    try
    {
        Run("two-triangle-plane", TestTwoTrianglePlaneCoverageAndStats);
        Run("retessellated-plane-spacing", TestRetessellatedPlaneAndSpacingResponse);
        Run("negative-cells-brute-force", TestNegativeCellsAndBruteForceEquivalence);
        Run("thin-layers-surfaces-corner", TestThinLayersDifferentSurfacesAndCorner);
        Run("budgets-invalid-inputs", TestBudgetsAndInvalidInputs);
        std::cout << "PASS SurfelRejectionSmoke groups=" << s_passed_cases << '\n';
        return 0;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "FAIL SurfelRejectionSmoke message=" << exception.what() << '\n';
        return 1;
    }
}
