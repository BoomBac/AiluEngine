#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainQuery.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>

using namespace Ailu;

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
    bool Near(f32 a, f32 b, f32 tolerance = 1e-5f) { return std::abs(a - b) <= tolerance; }
    TerrainOperation Operation(ETerrainOperation kind)
    {
        TerrainOperation op;
        op._id = Guid::Generate();
        op._kind = kind;
        return op;
    }
    TerrainOperation Mask(const Guid &guid, const String &name, bool protect = false)
    {
        auto op = Operation(ETerrainOperation::kGenerateMask);
        op._mask = guid;
        op._mask_name = name;
        op._mask_protected = protect;
        op._region._kind = ETerrainRegion::kRectangle;
        op._region._center = {64.0f, 64.0f};
        op._region._size = {4.0f, 4.0f};
        return op;
    }
    bool Apply(const TerrainData &source, const TerrainOperation &op, TerrainData &out, TerrainEditResult &result,
               String *error = nullptr, const TerrainEditBudget &budget = {})
    {
        return ApplyTerrainOperations(source, std::span(&op, 1u), out, result, error, budget);
    }
    void SplineChecks(const TerrainData &base)
    {
        auto carve = Operation(ETerrainOperation::kCarveSpline);
        carve._region._kind = ETerrainRegion::kPolyline;
        carve._region._vertices = {{16.0f, 64.0f}, {112.0f, 64.0f}};
        carve._region._width = 8.0f;
        carve._region._falloff = 4.0f;
        carve._depth = 6.0f;
        TerrainData out;
        TerrainEditResult result;
        Check(Apply(base, carve, out, result), "straight spline apply");
        for (u32 z = 0u; z < 129u; ++z)
        {
            for (u32 x = 0u; x < 129u; ++x)
            {
                const f64 along = std::clamp(f64(x), 16.0, 112.0);
                const f64 distance = std::hypot(x - along, f64(z) - 64.0);
                const f64 t = std::clamp((distance - 4.0) / 4.0, 0.0, 1.0);
                const f32 expected = static_cast<f32>(10.0 - 6.0 * (1.0 - t * t * (3.0 - 2.0 * t)));
                Check(Near(out._heights[size_t(z) * 129u + x], expected), "straight width depth falloff independent oracle");
            }
        }
        Check(Near(out._heights[64u * 129u + 10u], 7.0f), "round endpoint cap falloff");
        carve._region._vertices = {{16.0f, 32.0f}, {64.0f, 32.0f}, {64.0f, 112.0f}};
        Check(Apply(base, carve, out, result) && Near(out._heights[32u * 129u + 64u], 4.0f), "bend nearest writes source sample once");
        carve._use_bed_height = true;
        carve._height = 12.0f;
        Check(Apply(base, carve, out, result) && out._heights == base._heights, "carve bed cannot raise terrain");
        carve._height = 3.0f;
        Check(Apply(base, carve, out, result) && Near(out._heights[32u * 129u + 64u], 3.0f), "carve constant bed cuts");
        carve._kind = ETerrainOperation::kFlattenSpline;
        carve._profile = {2.0f, 6.0f, 14.0f};
        Check(Apply(base, carve, out, result), "profile flatten apply");
        Check(Near(out._heights[32u * 129u + 40u], 4.0f), "first segment profile linear in arc length");
        Check(Near(out._heights[72u * 129u + 64u], 10.0f), "second segment profile linear in arc length");
        TerrainPathProfileResult profile;
        Check(AnalyzeTerrainPath(out, carve._region, 1.0f, profile) && profile._samples.size() == 129u,
              "path query includes ordered control points and endpoints");
        Check(Near(profile._max_grade, 0.1f, 1e-4f) && Near(profile._max_grade_deg, std::atan(0.1f) * 180.0f / 3.14159265f, 1e-3f),
              "path query reports maximum measured grade not mean");
        Check(!AnalyzeTerrainPath(out, carve._region, 0.001f, profile), "path profile sampling budget rejects");
        Check(!AnalyzeTerrainPath(out, carve._region, 0.0f, profile), "path query zero step rejects");
        const u64 old_hash = TerrainContentHash(out);
        carve._region._vertices = {{16.0f, 16.0f}, {112.0f, 112.0f}, {16.0f, 112.0f}, {112.0f, 16.0f}};
        carve._profile.clear();
        Check(!Apply(base, carve, out, result) && TerrainContentHash(out) == old_hash, "crossing rejected without caller output mutation");
        carve._region._vertices = {{16.0f, 16.0f}, {16.0f, 16.0f}};
        Check(!ValidateTerrainRegion(carve._region), "zero-length segment rejected");
        carve._region._vertices = {{16.0f, 16.0f}, {112.0f, 16.0f}, {32.0f, 16.0f}};
        Check(!ValidateTerrainRegion(carve._region), "overlapping adjacent segment rejected");
        carve._region._vertices = {{16.0f, 16.0f}, {112.0f, 16.0f}};
        carve._region._width = std::numeric_limits<f32>::infinity();
        Check(!ValidateTerrainRegion(carve._region), "infinite width rejected");
        carve._region._width = 1.0f;
        carve._region._vertices.resize(257u, {1.0f, 1.0f});
        Check(!ValidateTerrainRegion(carve._region), "path control point cap");
        carve._region._vertices = {{16.0f, 16.0f}, {112.0f, 16.0f}};
        TerrainEditBudget budget;
        budget._max_footprint = 10u;
        Check(!Apply(base, carve, out, result, nullptr, budget), "path segment lattice work budget rejects");
        TerrainData wide;
        Check(CreateFlatTerrain({257u, 129u}, {256.0f, 128.0f}, 10.0f, wide), "tile seam fixture");
        carve._kind = ETerrainOperation::kCarveSpline;
        carve._use_bed_height = false;
        carve._region._vertices = {{128.0f, 16.0f}, {128.0f, 112.0f}};
        carve._region._width = 1.0f;
        carve._region._falloff = 0.0f;
        Check(Apply(wide, carve, out, result) && result._affected_tiles.size() == 2u, "shared source border dirties both tiles");
    }
    void MaskChecks(const TerrainData &base)
    {
        const Guid road = Guid::Generate();
        auto op = Mask(road, "road");
        TerrainData out;
        TerrainEditResult result;
        Check(Apply(base, op, out, result), "create semantic mask");
        Check(out._masks.size() == 1u && out._masks[0]._guid == road && out._masks[0]._name == "road", "stable semantic mask identity");
        Check(result._changed_samples == 0u && result._changed_weight_texels == 0u && result._changed_mask_texels != 0u && result.Changed(),
              "mask metadata and bytes are a real authoring change");
        Check(std::count(out._masks[0]._values.begin(), out._masks[0]._values.end(), u8(255u)) == 16, "mask exact cell-centered rectangle");
        u8 value = 0u;
        Check(SampleTerrainMask(out, road, {64.5f, 64.5f}, value) && value == 255u, "mask nearest source cell query");
        Check(SampleTerrainMask(out, road, {0.0f, 0.0f}, value) && value == 0u, "mask outside authored region zero");
        Check(!SampleTerrainMask(out, road, {-0.1f, 0.0f}, value), "mask out of bounds explicit");
        op._mask_value = 128u;
        Check(Apply(out, op, out, result) && out._masks[0]._values[64u * 128u + 64u] == 128u, "mask set replaces core");
        op._mask_blend = ETerrainMaskBlend::kMax;
        op._mask_value = 200u;
        Check(Apply(out, op, out, result) && out._masks[0]._values[64u * 128u + 64u] == 200u, "mask max union");
        op._mask_blend = ETerrainMaskBlend::kSubtract;
        op._mask_value = 50u;
        Check(Apply(out, op, out, result) && out._masks[0]._values[64u * 128u + 64u] == 150u, "mask saturating subtract");
        auto empty = Mask(Guid::Generate(), "empty");
        empty._mask_value = 0u;
        TerrainData empty_out;
        Check(Apply(base, empty, empty_out, result) && result._changed_mask_texels == 0u && result._mask_metadata_changed && result.Changed(),
              "empty mask creation changes metadata without fabricated byte changes");
        const auto hash = TerrainContentHash(out);
        Vector<u8> payload;
        Check(SerializeTerrainPayload(out, payload) && payload[8] == 2u, "mask durable payload version two");
        TerrainData reopened = base;
        Check(DeserializeTerrainPayload(payload, reopened) && TerrainContentHash(reopened) == hash && reopened._masks[0]._values == out._masks[0]._values,
              "mask save re-open byte exact");
        Check(reopened._masks[0]._guid == road && reopened._masks[0]._name == "road" && !reopened._masks[0]._protected, "mask metadata re-open exact");
        payload.push_back(0u);
        Check(!DeserializeTerrainPayload(payload, reopened) && TerrainContentHash(reopened) == hash, "payload trailing bytes reject preserving output");
        payload.pop_back();
        payload.back() ^= 1u;
        Check(!DeserializeTerrainPayload(payload, reopened), "mask payload checksum catches corruption");
        Vector<u8> legacy;
        Check(SerializeTerrainPayload(base, legacy) && legacy[8] == 1u, "maskless payload stays exact version one");
        Check(DeserializeTerrainPayload(legacy, reopened) && reopened._masks.empty(), "legacy v1 defaults to no masks");
        auto malformed = op;
        malformed._mask = Guid("not-a-guid");
        Check(!Apply(base, malformed, reopened, result), "nonempty malformed mask GUID rejected");
        malformed._mask = Guid("00000000-0000-0000-0000-000000000000");
        Check(!Apply(base, malformed, reopened, result), "zero mask GUID rejected");
        malformed._mask = Guid("ABCDEF12-1234-1234-1234-123456789abc");
        Check(!Apply(base, malformed, reopened, result), "mask identity requires one canonical lowercase spelling");
        TerrainData changed = out;
        changed._masks[0]._protected = true;
        Check(TerrainContentHash(changed) != hash, "protection metadata contributes content hash");
        changed = out;
        changed._masks[0]._values[0] = 1u;
        Check(TerrainContentHash(changed) != hash, "mask bytes contribute content hash");
        TerrainEditBudget tiny;
        tiny._max_working_bytes = 128u;
        Check(!Apply(base, op, changed, result, nullptr, tiny), "mask allocation working budget checked before allocation");
        changed = out;
        for (u32 index = 1u; index < 9u; ++index)
        {
            TerrainMask extra = changed._masks[0];
            extra._guid = Guid::Generate();
            extra._name = "extra_" + std::to_string(index);
            changed._masks.push_back(std::move(extra));
        }
        Check(!ValidateTerrainData(changed), "ninth mask refused");
        changed = out;
        changed._masks.push_back(changed._masks[0]);
        Check(!ValidateTerrainData(changed), "duplicate stable mask GUID refused");
    }
    void ProtectionChecks(const TerrainData &base)
    {
        auto protect = Mask(Guid::Generate(), "explicit_guard", true);
        protect._region._kind = ETerrainRegion::kCircle;
        protect._region._center = {64.5f, 64.5f};
        protect._region._radius = 0.1f;
        TerrainData guarded;
        TerrainEditResult result;
        Check(Apply(base, protect, guarded, result), "explicit protected mask creation safe");
        auto height = Operation(ETerrainOperation::kAddHeight);
        height._height = 1.0f;
        height._region._kind = ETerrainRegion::kCircle;
        height._region._center = {64.0f, 64.0f};
        height._region._radius = 0.1f;
        TerrainData out = base;
        String error;
        const u64 previous = TerrainContentHash(out);
        Check(!Apply(guarded, height, out, result, &error) && error.find("conflict_cells:1") != String::npos && TerrainContentHash(out) == previous,
              "adjacent protected cell guards a changed corner sample missed by center lookup");
        const std::array<TerrainOperation, 2> batch = {protect, height};
        Check(!ApplyTerrainOperations(base, batch, out, result, &error) && TerrainContentHash(out) == previous,
              "protection created earlier in same batch rejects whole batch");
        auto tiny_op = height;
        tiny_op._region._center = {2.0f, 2.0f};
        Vector<TerrainOperation> tiny_ops(64u, tiny_op);
        for (auto &entry : tiny_ops)
            entry._id = Guid::Generate();
        TerrainEditBudget scan_budget;
        scan_budget._max_footprint = 1000u;
        Check(!ApplyTerrainOperations(guarded, tiny_ops, out, result, &error, scan_budget) && error.find("footprint") != String::npos,
              "many small protected operations still honor a tight local footprint limit");
        TerrainEditBudget expansion_budget;
        expansion_budget._max_footprint = 100000u;
        auto grow = protect;
        grow._id = Guid::Generate();
        grow._region = {};
        grow._mask_blend = ETerrainMaskBlend::kMax;
        auto unchanged = tiny_op;
        unchanged._height = 0.0f;
        const auto reject_expansion = [&](const TerrainData &source, Vector<TerrainOperation> operations, const char *name)
        {
            for (u32 index = 0u; index < 3u; ++index)
            {
                unchanged._id = Guid::Generate();
                operations.push_back(unchanged);
            }
            TerrainData preserved = base;
            TerrainEditResult preserved_result;
            preserved_result._changed_mask_texels = 777u;
            String budget_error;
            Check(!ApplyTerrainOperations(source, operations, preserved, preserved_result, &budget_error, expansion_budget) &&
                  budget_error.find("footprint") != String::npos && TerrainContentHash(preserved) == TerrainContentHash(base) &&
                  preserved_result._changed_mask_texels == 777u, name);
        };
        reject_expansion(guarded, {grow}, "existing sparse protected mask full-map growth charges subsequent comparison work and preserves outputs");
        reject_expansion(base, {protect, grow}, "same-batch repeated protected mask growth charges subsequent work and preserves outputs");
        TerrainData unprotected = guarded;
        unprotected._masks[0]._protected = false;
        std::fill(unprotected._masks[0]._values.begin(), unprotected._masks[0]._values.end(), 255u);
        auto enable = protect;
        enable._id = Guid::Generate();
        enable._mask_blend = ETerrainMaskBlend::kMax;
        Vector<TerrainOperation> dense_enable = {enable, unchanged, unchanged, unchanged};
        for (auto &entry : dense_enable)
            entry._id = Guid::Generate();
        Check(ApplyTerrainOperations(unprotected, dense_enable, out, result, &error, expansion_budget) && result.Changed(),
              "tiny region enabling protection scans only its affected cells on a dense unprotected mask");
        unprotected = guarded;
        unprotected._masks[0]._protected = false;
        auto grow_unprotected = grow;
        grow_unprotected._mask_protected = false;
        Vector<TerrainOperation> unprotected_growth = {grow_unprotected, enable, unchanged, unchanged};
        for (auto &entry : unprotected_growth)
            entry._id = Guid::Generate();
        Check(ApplyTerrainOperations(unprotected, unprotected_growth, out, result, &error, expansion_budget),
              "full unprotected growth followed by local protection remains within the actual bounded footprint");
        auto sparse_growth = grow;
        sparse_growth._region._kind = ETerrainRegion::kRectangle;
        sparse_growth._region._center = {2.0f, 2.0f};
        sparse_growth._region._size = {4.0f, 4.0f};
        Vector<TerrainOperation> sparse_operations = {sparse_growth};
        for (u32 index = 0u; index < 3u; ++index)
        {
            unchanged._id = Guid::Generate();
            sparse_operations.push_back(unchanged);
        }
        Check(ApplyTerrainOperations(guarded, sparse_operations, out, result, &error, expansion_budget),
              "small protected expansion budgets its bounded cells without pessimistically charging a dense full map");
        TerrainEditBudget grant;
        grant._allow_protected = true;
        Check(Apply(guarded, height, out, result, &error, grant) && Near(out._heights[64u * 129u + 64u], 11.0f),
              "explicit trusted destructive grant can override");
        Check(!ValidateTerrainProtectedChanges(guarded, out, false, &error), "cross recipe final guard checks current snapshot");
        Check(ValidateTerrainProtectedChanges(guarded, out, true), "trusted final guard permits authorized override");
        auto release = protect;
        release._mask_protected = false;
        Check(!Apply(guarded, release, out, result), "ordinary mask operation cannot release protected flag");
        Check(Apply(guarded, release, out, result, nullptr, grant) && !out._masks[0]._protected, "explicit destructive release persists flag");
        TerrainData stripped = guarded;
        stripped._masks.clear();
        Check(!ValidateTerrainProtectedChanges(guarded, stripped, false), "rebase cannot remove protection metadata");
        TerrainFootprintResult footprint;
        Check(AnalyzeTerrainFootprint(guarded, {64.0f, 64.0f}, {64.0f, 64.0f}, footprint) && footprint._cell_count == 4u && footprint._mask_max[0] == 255u,
              "closed footprint sees all four cells at shared vertex");
        Check(!AnalyzeTerrainFootprint(guarded, {-0.1f, 0.0f}, {1.0f, 1.0f}, footprint), "footprint outside explicitly refuses clipping");
        TerrainData slope = base;
        slope._heights[64u * 129u + 64u] = 14.0f;
        Check(AnalyzeTerrainFootprint(slope, {64.2f, 64.2f}, {64.3f, 64.3f}, footprint) && footprint._triangle_count == 2u &&
              footprint._max_slope_deg > 70.0f && footprint._min_height == 10.0f && footprint._max_height == 14.0f,
              "tiny footprint uses entire source triangles and vertices conservatively");
    }
    void RecipeAndRuleChecks(const TerrainData &base)
    {
        auto mask = Mask(Guid::Generate(), "road");
        auto paint = Operation(ETerrainOperation::kPaintByRule);
        TerrainData source = base;
        TerrainLayer rock;
        rock._guid = Guid::Generate();
        rock._name = "rock";
        source._layers.push_back(rock);
        TerrainPaintRule rule;
        rule._layer = rock._guid;
        rule._mask_include = mask._mask;
        paint._rules.push_back(rule);
        TerrainRecipeV1 recipe;
        recipe._base = source;
        recipe._base_hash = TerrainContentHash(source);
        recipe._operations = {mask, paint};
        TerrainData out;
        TerrainEditResult result;
        Check(ReplayTerrainRecipe(recipe, out, result), "same batch rule can consume earlier semantic mask");
        Check(out._weights[(64u * 128u + 64u) * 4u + 1u] == 255u && out._weights[1u] == 0u, "include threshold filters material painting");
        recipe._baked_content_hash = TerrainContentHash(out);
        String json;
        Check(SerializeTerrainRecipe(recipe, json), "M5 recipe serializes operations");
        TerrainRecipeV1 restored;
        Check(DeserializeTerrainRecipe(json, restored), "M5 recipe deserializes operations");
        TerrainData repeated;
        Check(ReplayTerrainRecipe(restored, repeated, result) && TerrainContentHash(repeated) == recipe._baked_content_hash &&
              repeated._masks[0]._values == out._masks[0]._values, "fixed base replay reproduces masks and layer bytes");
        recipe._base = out;
        recipe._base_hash = TerrainContentHash(out);
        recipe._operations.clear();
        Check(SerializeTerrainRecipe(recipe, json) && DeserializeTerrainRecipe(json, restored) &&
              TerrainContentHash(restored._base) == recipe._base_hash, "embedded immutable mask base payload round-trip");
        paint._rules[0]._mask_include = Guid::EmptyGuid();
        paint._rules[0]._mask_exclude = mask._mask;
        Check(Apply(out, paint, repeated, result) && repeated._weights[(64u * 128u + 64u) * 4u + 1u] == 255u && repeated._weights[1u] == 255u,
              "exclude preserves inside while outside rule paints");
    }
}

int main()
{
    TerrainData base;
    Check(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 10.0f, base), "M5 authoring fixture");
    SplineChecks(base);
    MaskChecks(base);
    ProtectionChecks(base);
    RecipeAndRuleChecks(base);
    std::cout << "TerrainM5AuthoringSmoke " << s_checks << " checks, " << s_failures << " failures\n";
    return s_failures == 0u ? 0 : 1;
}
