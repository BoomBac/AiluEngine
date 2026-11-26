#include "Render/Features/Surfel/SurfelPlacement.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <random>
#include <unordered_map>

namespace Ailu::Render
{
    namespace
    {
        struct WorkTriangle
        {
            Vector3f _a;
            Vector3f _b;
            Vector3f _c;
        };

        bool IsFinite(const Vector3f &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        double EdgeLengthSq(const Vector3f &lhs, const Vector3f &rhs)
        {
            const double x = static_cast<double>(lhs.x) - rhs.x;
            const double y = static_cast<double>(lhs.y) - rhs.y;
            const double z = static_cast<double>(lhs.z) - rhs.z;
            return x * x + y * y + z * z;
        }

        Vector3f Midpoint(const Vector3f &lhs, const Vector3f &rhs)
        {
            return Vector3f(lhs.x * 0.5f + rhs.x * 0.5f, lhs.y * 0.5f + rhs.y * 0.5f,
                            lhs.z * 0.5f + rhs.z * 0.5f);
        }

        struct Double3
        {
            double _x;
            double _y;
            double _z;
        };

        Double3 Difference(const Vector3f &lhs, const Vector3f &rhs)
        {
            return {static_cast<double>(lhs.x) - rhs.x, static_cast<double>(lhs.y) - rhs.y,
                    static_cast<double>(lhs.z) - rhs.z};
        }

        double LengthSq(const Double3 &value)
        {
            return value._x * value._x + value._y * value._y + value._z * value._z;
        }

        Double3 Cross(const Double3 &lhs, const Double3 &rhs)
        {
            return {lhs._y * rhs._z - lhs._z * rhs._y, lhs._z * rhs._x - lhs._x * rhs._z,
                    lhs._x * rhs._y - lhs._y * rhs._x};
        }

        Double3 GeometricNormal(const WorkTriangle &triangle)
        {
            const Double3 cross = Cross(Difference(triangle._b, triangle._a), Difference(triangle._c, triangle._a));
            const double length_sq = LengthSq(cross);
            if (!std::isfinite(length_sq) || length_sq <= 0.0)
                return {0.0, 0.0, 0.0};
            const double inv_length = 1.0 / std::sqrt(length_sq);
            return {cross._x * inv_length, cross._y * inv_length, cross._z * inv_length};
        }

        bool IsDegenerate(const WorkTriangle &triangle)
        {
            const Double3 ab = Difference(triangle._b, triangle._a);
            const Double3 ac = Difference(triangle._c, triangle._a);
            const double ab_sq = LengthSq(ab);
            const double ac_sq = LengthSq(ac);
            const double area_sq = LengthSq(Cross(ab, ac));
            return !std::isfinite(area_sq) || !std::isfinite(ab_sq) || !std::isfinite(ac_sq) || ab_sq <= 0.0 ||
                   ac_sq <= 0.0 || area_sq <= 1e-24 * ab_sq * ac_sq;
        }

        double MaxEdgeLengthSq(const WorkTriangle &triangle)
        {
            return std::max({EdgeLengthSq(triangle._a, triangle._b), EdgeLengthSq(triangle._b, triangle._c),
                             EdgeLengthSq(triangle._c, triangle._a)});
        }

        bool SamePoint(const Vector3f &lhs, const Vector3f &rhs)
        {
            return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
        }

        struct CellKey
        {
            std::int64_t _x;
            std::int64_t _y;
            std::int64_t _z;

            bool operator==(const CellKey &) const = default;
        };

        struct CellKeyHash
        {
            size_t operator()(const CellKey &key) const
            {
                size_t hash = std::hash<std::int64_t>{}(key._x);
                hash ^= std::hash<std::int64_t>{}(key._y) + static_cast<size_t>(0x9e3779b97f4a7c15ull) +
                        (hash << 6u) + (hash >> 2u);
                hash ^= std::hash<std::int64_t>{}(key._z) + static_cast<size_t>(0x9e3779b97f4a7c15ull) +
                        (hash << 6u) + (hash >> 2u);
                return hash;
            }
        };

        bool ToCellCoordinate(f32 coordinate, f32 spacing, std::int64_t &cell_coordinate)
        {
            constexpr double kCellCoordinateLimit = 1125899906842624.0; // 2^50 leaves room for neighbor offsets.
            const double floored = std::floor(static_cast<double>(coordinate) / spacing);
            if (!std::isfinite(floored) || floored <= -kCellCoordinateLimit || floored >= kCellCoordinateLimit)
                return false;
            cell_coordinate = static_cast<std::int64_t>(floored);
            return true;
        }

        bool ToCellKey(const Vector3f &position, f32 spacing, CellKey &key)
        {
            return ToCellCoordinate(position.x, spacing, key._x) && ToCellCoordinate(position.y, spacing, key._y) &&
                   ToCellCoordinate(position.z, spacing, key._z);
        }

        double Dot(const Vector3f &lhs, const Vector3f &rhs)
        {
            return static_cast<double>(lhs.x) * rhs.x + static_cast<double>(lhs.y) * rhs.y +
                   static_cast<double>(lhs.z) * rhs.z;
        }

        bool IsRedundant(const SurfelCandidate &candidate, const SurfelCandidate &accepted, double spacing)
        {
            if (candidate._surface_id != accepted._surface_id)
                return false;

            const double dx = static_cast<double>(candidate._position.x) - accepted._position.x;
            const double dy = static_cast<double>(candidate._position.y) - accepted._position.y;
            const double dz = static_cast<double>(candidate._position.z) - accepted._position.z;
            if (dx * dx + dy * dy + dz * dz > spacing * spacing)
                return false;
            if (Dot(candidate._normal, accepted._normal) < 0.95)
                return false;
            const double plane_limit = spacing * 0.1;
            const double candidate_plane_distance = dx * candidate._normal.x + dy * candidate._normal.y +
                                                    dz * candidate._normal.z;
            const double accepted_plane_distance = dx * accepted._normal.x + dy * accepted._normal.y +
                                                  dz * accepted._normal.z;
            return std::abs(candidate_plane_distance) <= plane_limit && std::abs(accepted_plane_distance) <= plane_limit;
        }
    }

    SurfelCandidateBuildResult GenerateSurfelCandidates(std::span<const SurfaceTriangle> triangles,
                                                         const SurfelCandidateConfig &config)
    {
        SurfelCandidateBuildResult result;
        result._stats._input_triangle_count = triangles.size();
        if (!std::isfinite(config._sample_spacing) || config._sample_spacing < 1e-6f ||
            config._max_candidate_count == 0u || config._max_processed_nodes == 0u)
        {
            result._error = ESurfelCandidateBuildError::kInvalidConfig;
            return result;
        }

        if (triangles.size() > std::numeric_limits<u32>::max())
        {
            result._error = ESurfelCandidateBuildError::kInvalidConfig;
            return result;
        }

        const double max_edge = static_cast<double>(config._sample_spacing) * 0.5;
        const double max_edge_sq = max_edge * max_edge;
        std::vector<WorkTriangle> stack;
        stack.reserve(64u);
        result._candidates.reserve(std::min(triangles.size(), config._max_candidate_count));

        for (size_t source_index = 0u; source_index < triangles.size(); ++source_index)
        {
            const SurfaceTriangle &source = triangles[source_index];
            if (!IsFinite(source._a) || !IsFinite(source._b) || !IsFinite(source._c) || !IsFinite(source._normal) ||
                EdgeLengthSq(source._normal, Vector3f::kZero) <= 0.0)
            {
                result._error = ESurfelCandidateBuildError::kInvalidTriangle;
                result._candidates.clear();
                return result;
            }

            const WorkTriangle root{source._a, source._b, source._c};
            if (IsDegenerate(root))
            {
                ++result._stats._degenerate_triangle_count;
                continue;
            }
            const Double3 normal_double = GeometricNormal(root);
            const Vector3f normal(static_cast<f32>(normal_double._x), static_cast<f32>(normal_double._y),
                                  static_cast<f32>(normal_double._z));
            if (!IsFinite(normal) || EdgeLengthSq(normal, Vector3f::kZero) == 0.0)
            {
                result._error = ESurfelCandidateBuildError::kInvalidTriangle;
                result._candidates.clear();
                return result;
            }

            stack.clear();
            stack.push_back(root);
            while (!stack.empty())
            {
                if (result._stats._processed_node_count >= config._max_processed_nodes)
                {
                    result._error = ESurfelCandidateBuildError::kWorkBudgetExceeded;
                    result._candidates.clear();
                    return result;
                }
                ++result._stats._processed_node_count;
                const WorkTriangle triangle = stack.back();
                stack.pop_back();
                const double edge_sq = MaxEdgeLengthSq(triangle);
                if (!std::isfinite(edge_sq))
                {
                    result._error = ESurfelCandidateBuildError::kInvalidTriangle;
                    result._candidates.clear();
                    return result;
                }
                if (edge_sq <= max_edge_sq)
                {
                    if (result._candidates.size() >= config._max_candidate_count)
                    {
                        result._error = ESurfelCandidateBuildError::kCandidateBudgetExceeded;
                        result._candidates.clear();
                        return result;
                    }
                    const Vector3f position(
                        static_cast<f32>((static_cast<double>(triangle._a.x) + triangle._b.x + triangle._c.x) / 3.0),
                        static_cast<f32>((static_cast<double>(triangle._a.y) + triangle._b.y + triangle._c.y) / 3.0),
                        static_cast<f32>((static_cast<double>(triangle._a.z) + triangle._b.z + triangle._c.z) / 3.0));
                    if (!IsFinite(position))
                    {
                        result._error = ESurfelCandidateBuildError::kInvalidTriangle;
                        result._candidates.clear();
                        return result;
                    }
                    result._candidates.push_back({position, normal, source._surface_id,
                                                  static_cast<u32>(source_index)});
                    result._stats._max_leaf_edge = std::max(result._stats._max_leaf_edge,
                        static_cast<f32>(std::sqrt(edge_sq)));
                    continue;
                }

                const double ab_sq = EdgeLengthSq(triangle._a, triangle._b);
                const double bc_sq = EdgeLengthSq(triangle._b, triangle._c);
                const double ca_sq = EdgeLengthSq(triangle._c, triangle._a);
                if (ab_sq >= bc_sq && ab_sq >= ca_sq)
                {
                    const Vector3f mid = Midpoint(triangle._a, triangle._b);
                    if (SamePoint(mid, triangle._a) || SamePoint(mid, triangle._b))
                    {
                        result._error = ESurfelCandidateBuildError::kSubdivisionStalled;
                        result._candidates.clear();
                        return result;
                    }
                    stack.push_back({mid, triangle._b, triangle._c});
                    stack.push_back({triangle._a, mid, triangle._c});
                }
                else if (bc_sq >= ca_sq)
                {
                    const Vector3f mid = Midpoint(triangle._b, triangle._c);
                    if (SamePoint(mid, triangle._b) || SamePoint(mid, triangle._c))
                    {
                        result._error = ESurfelCandidateBuildError::kSubdivisionStalled;
                        result._candidates.clear();
                        return result;
                    }
                    stack.push_back({triangle._a, mid, triangle._c});
                    stack.push_back({triangle._a, triangle._b, mid});
                }
                else
                {
                    const Vector3f mid = Midpoint(triangle._c, triangle._a);
                    if (SamePoint(mid, triangle._c) || SamePoint(mid, triangle._a))
                    {
                        result._error = ESurfelCandidateBuildError::kSubdivisionStalled;
                        result._candidates.clear();
                        return result;
                    }
                    stack.push_back({mid, triangle._b, triangle._c});
                    stack.push_back({triangle._a, triangle._b, mid});
                }
            }
        }

        result._stats._candidate_count = result._candidates.size();
        return result;
    }

    const char *SurfelCandidateBuildErrorToString(ESurfelCandidateBuildError error)
    {
        switch (error)
        {
        case ESurfelCandidateBuildError::kNone: return "Success";
        case ESurfelCandidateBuildError::kInvalidConfig:
            return "Invalid spacing or budget configuration (spacing must be >= 1e-6)";
        case ESurfelCandidateBuildError::kInvalidTriangle: return "Triangle contains invalid geometry or normal";
        case ESurfelCandidateBuildError::kCandidateBudgetExceeded: return "Candidate count budget exceeded";
        case ESurfelCandidateBuildError::kWorkBudgetExceeded: return "Subdivision work budget exceeded";
        case ESurfelCandidateBuildError::kSubdivisionStalled: return "Subdivision stalled at floating-point precision";
        default: return "Unknown candidate build error";
        }
    }

    SurfelPlacementResult PlaceStaticSurfels(std::span<const SurfelCandidate> candidates,
                                              const SurfelPlacementConfig &config)
    {
        using Clock = std::chrono::steady_clock;
        const auto start_time = Clock::now();
        SurfelPlacementResult result;
        result._stats._candidate_count = candidates.size();
        auto fail = [&result, start_time](ESurfelPlacementError error)
        {
            result._error = error;
            result._surfels.clear();
            result._accepted_candidate_indices.clear();
            result._stats._placement_ms = std::chrono::duration<double, std::milli>(Clock::now() - start_time).count();
            return std::move(result);
        };

        constexpr size_t kMaxIndexedCount = std::numeric_limits<u32>::max();
        if (!std::isfinite(config._sample_spacing) || config._sample_spacing < 1e-6f ||
            config._max_candidate_count == 0u || config._max_candidate_count > kMaxIndexedCount ||
            config._max_surfel_count == 0u || config._max_surfel_count > kMaxIndexedCount)
            return fail(ESurfelPlacementError::kInvalidConfig);
        if (candidates.size() > config._max_candidate_count || candidates.size() > kMaxIndexedCount)
            return fail(ESurfelPlacementError::kCandidateBudgetExceeded);

        for (const SurfelCandidate &candidate : candidates)
        {
            if (!IsFinite(candidate._position) || !IsFinite(candidate._normal))
                return fail(ESurfelPlacementError::kInvalidCandidate);
            const double normal_length_sq = Dot(candidate._normal, candidate._normal);
            if (!std::isfinite(normal_length_sq) || std::abs(normal_length_sq - 1.0) > 1e-4)
                return fail(ESurfelPlacementError::kInvalidCandidate);
        }

        std::vector<u32> candidate_order(candidates.size());
        for (size_t index = 0u; index < candidate_order.size(); ++index)
            candidate_order[index] = static_cast<u32>(index);
        std::mt19937 random_engine(config._seed);
        std::shuffle(candidate_order.begin(), candidate_order.end(), random_engine);

        std::unordered_map<CellKey, std::vector<u32>, CellKeyHash> cells;
        cells.reserve(std::min(candidates.size(), config._max_surfel_count));
        result._surfels.reserve(std::min(candidates.size(), config._max_surfel_count));
        result._accepted_candidate_indices.reserve(std::min(candidates.size(), config._max_surfel_count));
        const double spacing = config._sample_spacing;

        for (u32 candidate_index : candidate_order)
        {
            const SurfelCandidate &candidate = candidates[candidate_index];
            CellKey cell_key{};
            if (!ToCellKey(candidate._position, config._sample_spacing, cell_key))
                return fail(ESurfelPlacementError::kCellCoordinateOutOfRange);

            bool redundant = false;
            for (std::int64_t z_offset = -1; z_offset <= 1 && !redundant; ++z_offset)
            {
                for (std::int64_t y_offset = -1; y_offset <= 1 && !redundant; ++y_offset)
                {
                    for (std::int64_t x_offset = -1; x_offset <= 1 && !redundant; ++x_offset)
                    {
                        const CellKey neighbor{cell_key._x + x_offset, cell_key._y + y_offset,
                                               cell_key._z + z_offset};
                        const auto cell = cells.find(neighbor);
                        if (cell == cells.end())
                            continue;
                        for (u32 accepted_index : cell->second)
                        {
                            if (IsRedundant(candidate, result._surfels[accepted_index], spacing))
                            {
                                redundant = true;
                                break;
                            }
                        }
                    }
                }
            }

            if (redundant)
            {
                ++result._stats._rejected_count;
                continue;
            }
            if (result._surfels.size() >= config._max_surfel_count ||
                result._surfels.size() >= kMaxIndexedCount)
                return fail(ESurfelPlacementError::kSurfelBudgetExceeded);

            const u32 accepted_index = static_cast<u32>(result._surfels.size());
            result._surfels.push_back(candidate);
            result._accepted_candidate_indices.push_back(candidate_index);
            auto &cell = cells[cell_key];
            cell.push_back(accepted_index);
            result._stats._max_cell_occupancy = std::max(result._stats._max_cell_occupancy, cell.size());
            ++result._stats._surface_counts[candidate._surface_id];
        }

        result._stats._accepted_count = result._surfels.size();
        result._stats._placement_ms = std::chrono::duration<double, std::milli>(Clock::now() - start_time).count();
        return result;
    }

    const char *SurfelPlacementErrorToString(ESurfelPlacementError error)
    {
        switch (error)
        {
        case ESurfelPlacementError::kNone: return "Success";
        case ESurfelPlacementError::kInvalidConfig: return "Invalid spacing or placement budgets";
        case ESurfelPlacementError::kCandidateBudgetExceeded: return "Candidate count budget exceeded";
        case ESurfelPlacementError::kSurfelBudgetExceeded: return "Final Surfel count budget exceeded";
        case ESurfelPlacementError::kInvalidCandidate: return "Candidate contains non-finite data or non-unit normal";
        case ESurfelPlacementError::kCellCoordinateOutOfRange: return "Candidate position exceeds spatial grid range";
        default: return "Unknown Surfel placement error";
        }
    }
}
