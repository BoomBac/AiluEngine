#pragma once
#ifndef __SURFEL_PLACEMENT_H__
#define __SURFEL_PLACEMENT_H__

#include "Framework/Math/ALMath.hpp"
#include "Framework/Platform/Api.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace Ailu::Render
{
    struct SurfaceTriangle
    {
        Vector3f _a = Vector3f::kZero;
        Vector3f _b = Vector3f::kZero;
        Vector3f _c = Vector3f::kZero;
        Vector3f _normal = Vector3f::kUp;
        u32 _surface_id = 0u;
    };

    struct SurfelCandidate
    {
        Vector3f _position = Vector3f::kZero;
        Vector3f _normal = Vector3f::kUp;
        u32 _surface_id = 0u;
        u32 _source_triangle = 0u;
    };

    struct SurfelCandidateConfig
    {
        f32 _sample_spacing = 0.2f;
        size_t _max_candidate_count = 1'000'000u;
        size_t _max_processed_nodes = 4'000'000u;
    };

    enum class ESurfelCandidateBuildError : u8
    {
        kNone,
        kInvalidConfig,
        kInvalidTriangle,
        kCandidateBudgetExceeded,
        kWorkBudgetExceeded,
        kSubdivisionStalled
    };

    struct SurfelCandidateBuildStats
    {
        size_t _input_triangle_count = 0u;
        size_t _degenerate_triangle_count = 0u;
        size_t _candidate_count = 0u;
        size_t _processed_node_count = 0u;
        f32 _max_leaf_edge = 0.0f;
    };

    struct SurfelCandidateBuildResult
    {
        ESurfelCandidateBuildError _error = ESurfelCandidateBuildError::kNone;
        SurfelCandidateBuildStats _stats;
        std::vector<SurfelCandidate> _candidates;

        bool Succeeded() const { return _error == ESurfelCandidateBuildError::kNone; }
    };

    struct SurfelPlacementConfig
    {
        f32 _sample_spacing = 0.2f;
        u32 _seed = 2026u;
        size_t _max_candidate_count = 1'000'000u;
        size_t _max_surfel_count = 4096u;
    };

    enum class ESurfelPlacementError : u8
    {
        kNone,
        kInvalidConfig,
        kCandidateBudgetExceeded,
        kSurfelBudgetExceeded,
        kInvalidCandidate,
        kCellCoordinateOutOfRange
    };

    struct SurfelPlacementStats
    {
        size_t _candidate_count = 0u;
        size_t _accepted_count = 0u;
        size_t _rejected_count = 0u;
        size_t _max_cell_occupancy = 0u;
        std::map<u32, size_t> _surface_counts;
        double _placement_ms = 0.0;
    };

    struct SurfelPlacementResult
    {
        ESurfelPlacementError _error = ESurfelPlacementError::kNone;
        SurfelPlacementStats _stats;
        std::vector<SurfelCandidate> _surfels;
        std::vector<u32> _accepted_candidate_indices;

        bool Succeeded() const { return _error == ESurfelPlacementError::kNone; }
    };

    // Generates deterministic, dense barycentric candidates from world-space triangles. Degenerate triangles are
    // skipped and counted. Spacing must be >= 1e-6; invalid input or budget/stagnation failure returns no candidates.
    AILU_API SurfelCandidateBuildResult GenerateSurfelCandidates(std::span<const SurfaceTriangle> triangles,
                                                                  const SurfelCandidateConfig &config = {});
    AILU_API const char *SurfelCandidateBuildErrorToString(ESurfelCandidateBuildError error);
    AILU_API SurfelPlacementResult PlaceStaticSurfels(std::span<const SurfelCandidate> candidates,
                                                       const SurfelPlacementConfig &config = {});
    AILU_API const char *SurfelPlacementErrorToString(ESurfelPlacementError error);
}

#endif // __SURFEL_PLACEMENT_H__
