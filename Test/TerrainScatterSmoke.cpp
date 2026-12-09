#include "Terrain/TerrainScatter.h"
#include "Terrain/TerrainQuery.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>

using namespace Ailu;
namespace
{
    u32 s_checks = 0u;
    u32 s_failures = 0u;
    void Check(bool value, const char *name)
    {
        ++s_checks;
        if (!value)
        {
            ++s_failures;
            std::cerr << "FAIL " << name << '\n';
        }
    }
    bool Near(f32 actual, f32 expected, f32 tolerance = 1e-4f) { return std::abs(actual - expected) <= tolerance; }
    ScatterParams Params()
    {
        ScatterParams params;
        params._recipe_id = "scatter_oracle";
        params._seed = 129u;
        params._density = 0.02f;
        params._min_distance = 3.0f;
        params._max_instances = 80u;
        ScatterSource source;
        source._prefab_guid = Guid("12000000-0000-0000-0000-000000000001");
        source._bounds_min = {-0.5f, -2.0f, -0.5f};
        source._bounds_max = {0.5f, 2.0f, 0.5f};
        params._sources.emplace_back(source);
        return params;
    }
}
int main()
{
    TerrainData data;
    String error;
    Check(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 10.0f, data, &error), "create immutable CPU fixture");
    auto params = Params();
    ScatterResult first, second;
    const Math::Vector3f translation{100.0f, 20.0f, -50.0f};
    Check(GenerateTerrainScatter(data, translation, params, first, &error), "bounded scatter planning");
    Check(GenerateTerrainScatter(data, translation, params, second, &error), "repeat planning");
    Check(first._placement_hash == second._placement_hash && first._placement_hash == ScatterPlacementsHash(first._placements),
          "same seed source recipe exact ordered hash");
    Check(first._candidate_count == 328u && first._placements.size() == 80u && first._cap_reached, "AABB ceil candidate count and cap");
    u64 rejected = 0u;
    for (const auto &[reason, count] : first._rejected)
    {
        (void)reason;
        rejected += count;
    }
    Check(first._visited_candidates == rejected + first._placements.size() && first._visited_candidates <= first._candidate_count,
          "rejection counters partition visited candidates");
    for (const auto &placement : first._placements)
    {
        Check(Near(placement._position.y, 32.0f), "bottom anchor respects negative source pivot and translated world ground");
        Check(placement._footprint_min.x >= 0 && placement._footprint_min.y >= 0 && placement._footprint_max.x <= 128 &&
              placement._footprint_max.y <= 128, "whole footprint on source");
        Check(Near((placement._rotation * Math::Vector3f::kUp).y, 1.0f), "world-up yaw convention");
    }
    for (size_t a = 0u; a < first._placements.size(); ++a)
    {
        for (size_t b = a + 1u; b < first._placements.size(); ++b)
        {
            const auto &pa = first._placements[a], &pb = first._placements[b];
            Check(std::hypot(pa._position.x - pb._position.x, pa._position.z - pb._position.z) >= 3.0f - 1e-4f,
                  "independent pairwise min-distance oracle");
            Check(pa._stable_id != pb._stable_id, "recipe-local stable identities unique");
        }
    }
    params._seed += 1u;
    Check(GenerateTerrainScatter(data, translation, params, second, &error) && second._placement_hash != first._placement_hash,
          "different seed changes placements");
    params = Params();
    params._candidate_budget = 327u;
    second._placement_hash = 123u;
    Check(!GenerateTerrainScatter(data, translation, params, second, &error) && second._placement_hash == 123u,
          "candidate overflow rejects before output mutation");
    params = Params();
    params._density = std::numeric_limits<f32>::infinity();
    Check(!GenerateTerrainScatter(data, translation, params, second, &error), "nonfinite density rejected");
    params = Params();
    params._recipe_id = "bad:owner";
    Check(!GenerateTerrainScatter(data, translation, params, second, &error), "tag delimiter injection rejected");
    params = Params();
    params._sources[0]._bounds_max.x = params._sources[0]._bounds_min.x;
    Check(!GenerateTerrainScatter(data, translation, params, second, &error), "zero footprint source rejected");
    params = Params();
    params._max_instances = 257u;
    Check(!GenerateTerrainScatter(data, translation, params, second, &error), "instance cap input bounded");
    params = Params();
    params._region._kind = ETerrainRegion::kPolygon;
    params._region._vertices = {{0, 0}, {128, 128}, {126, 128}, {0, 2}};
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && second._candidate_count == 328u,
          "thin polygon candidates use AABB area not polygon area");
    Check(second._rejected["region"] > 0u, "actual polygon rejection counted");
    params = Params();
    params._density = 0.0f;
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && second._placements.empty() && second._candidate_count == 0u &&
          !second._cap_reached, "zero density is honest empty plan");
    TerrainMask mask;
    mask._guid = Guid("12000000-0000-0000-0000-000000000002");
    mask._name = "do_not_guess_permission_from_name";
    mask._protected = true;
    mask._values.assign(128u * 128u, 0u);
    for (u32 z = 0u; z < 128u; ++z)
    {
        for (u32 x = 60u; x <= 68u; ++x)
            mask._values[z * 128u + x] = 1u;
    }
    data._masks.emplace_back(mask);
    params = Params();
    params._density = 0.03f;
    params._max_instances = 256u;
    Check(GenerateTerrainScatter(data, {}, params, second, &error), "protected footprint scatter");
    Check(second._rejected["footprint_mask"] > 0u, "protected any-nonzero mask exclusion");
    for (const auto &placement : second._placements)
    {
        TerrainFootprintResult footprint;
        Check(AnalyzeTerrainFootprint(data, placement._footprint_min, placement._footprint_max, footprint) && footprint._mask_max[0] == 0u,
              "independent conservative mask footprint oracle");
    }
    data._masks[0]._protected = false;
    params._exclude_mask_guids = {mask._guid};
    ScatterResult explicit_mask;
    Check(GenerateTerrainScatter(data, {}, params, explicit_mask, &error) && explicit_mask._placement_hash == second._placement_hash,
          "explicit exclude and protected mask produce identical accepted set");
    params._exclude_mask_guids.clear();
    params._include_mask_guid = mask._guid;
    params._min_mask_value = 2u;
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && second._placements.empty(), "include threshold uses UNorm8 bytes");
    params = Params();
    params._include_mask_guid = mask._guid;
    params._min_mask_value = 1u;
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && !second._placements.empty(), "include mask nonempty corridor accepts footprints");
    for (const auto &placement : second._placements)
    {
        const u32 min_x = static_cast<u32>(std::ceil(placement._footprint_min.x) - 1.0f);
        const u32 max_x = static_cast<u32>(std::floor(placement._footprint_max.x));
        Check(min_x >= 60u && max_x <= 68u, "include mask tests entire conservative footprint not center alone");
    }
    params = Params();
    params._layer_guid = data._layers[0]._guid;
    params._min_layer_weight = 1.0f;
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && !second._placements.empty(), "PBR layer threshold uses normalized weights");
    for (u32 z = 0u; z < 129u; ++z)
    {
        for (u32 x = 0u; x < 129u; ++x)
            data._heights[z * 129u + x] = 10.0f + x * 0.1f;
    }
    params = Params();
    params._max_slope_deg = 4.0f;
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && second._placements.empty(), "known 5.71degree plane rejects 4degree slope limit");
    params._max_slope_deg = 6.0f;
    params._align_to_normal = true;
    params._normal_align_strength = 1.0f;
    params._max_height_span = 0.0001f;
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && second._placements.empty(), "whole footprint height span rejects rough grounding");
    params._max_height_span = 1.0f;
    Check(GenerateTerrainScatter(data, {}, params, second, &error) && !second._placements.empty(), "aligned plane footprint accepts valid span");
    for (const auto &placement : second._placements)
    {
        const auto up = placement._rotation * Math::Vector3f::kUp;
        TerrainSample sample;
        SampleSurface(data, {placement._position.x, placement._position.z}, sample);
        Check(Math::DotProduct(up, sample._normal) > 0.99999f, "aligned rotation maps up to actual geometric normal");
    }
    std::cout << "TerrainScatterSmoke " << (s_checks - s_failures) << '/' << s_checks << " checks passed\n";
    if (!s_failures)
        return 0;
    return 1;
}
