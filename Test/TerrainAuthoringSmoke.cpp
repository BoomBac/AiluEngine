#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainQuery.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>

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
    bool Near(f32 actual, f32 expected, f32 tolerance = 1e-5f) { return std::abs(actual - expected) <= tolerance; }
    TerrainOperation Op(ETerrainOperation kind)
    {
        TerrainOperation op;
        op._id = Guid::Generate();
        op._kind = kind;
        return op;
    }
    bool Apply(const TerrainData &source, const TerrainOperation &op, TerrainData &output, TerrainEditResult &result)
    {
        String error;
        const bool success = ApplyTerrainOperations(source, std::span(&op, 1u), output, result, &error);
        if (!success)
            std::cerr << "Apply diagnostic: " << error << '\n';
        return success;
    }
    void RegionChecks()
    {
        TerrainRegion region;
        Check(ValidateTerrainRegion(region) && TerrainRegionCoverage(region, {123.0f, -123.0f}) == 1.0f, "all region");
        region._kind = ETerrainRegion::kCircle;
        region._center = {10.0f, 20.0f};
        region._radius = 5.0f;
        Check(TerrainRegionCoverage(region, {10.0f, 20.0f}) == 1.0f, "circle inside");
        Check(TerrainRegionCoverage(region, {15.0f, 20.0f}) == 1.0f, "circle boundary included");
        Check(TerrainRegionCoverage(region, {15.1f, 20.0f}) == 0.0f, "circle hard exterior");
        region._falloff = 2.0f;
        Check(Near(TerrainRegionCoverage(region, {16.0f, 20.0f}), 0.5f), "circle exterior smoothstep midpoint");
        Check(TerrainRegionCoverage(region, {17.0f, 20.0f}) == 0.0f, "circle falloff exterior");
        region._kind = ETerrainRegion::kRectangle;
        region._center = {0.0f, 0.0f};
        region._size = {4.0f, 2.0f};
        region._falloff = 0.0f;
        Check(TerrainRegionCoverage(region, {2.0f, 1.0f}) == 1.0f, "rect corner boundary");
        Check(TerrainRegionCoverage(region, {2.1f, 0.0f}) == 0.0f, "rect exterior");
        region._rotation_degrees = 90.0f;
        Check(TerrainRegionCoverage(region, {0.0f, 1.9f}) == 1.0f && TerrainRegionCoverage(region, {1.1f, 0.0f}) == 0.0f,
              "positive rotation maps X toward Z");
        region._rotation_degrees = 45.0f;
        Check(TerrainRegionCoverage(region, {1.0f, 1.0f}) == 1.0f && TerrainRegionCoverage(region, {2.0f, -2.0f}) == 0.0f,
              "rotated rectangle analytic interior exterior");
        region._rotation_degrees = 0.0f;
        region._falloff = 2.0f;
        Check(Near(TerrainRegionCoverage(region, {3.0f, 0.0f}), 0.5f), "rect falloff midpoint");
        region._kind = ETerrainRegion::kPolygon;
        region._vertices = {{0.0f, 0.0f}, {4.0f, 0.0f}, {4.0f, 4.0f}, {2.0f, 2.0f}, {0.0f, 4.0f}};
        region._falloff = 0.0f;
        Check(ValidateTerrainRegion(region), "concave simple polygon accepted");
        Check(TerrainRegionCoverage(region, {2.0f, 1.0f}) == 1.0f, "polygon interior");
        Check(TerrainRegionCoverage(region, {2.0f, 3.0f}) == 0.0f, "concave notch exterior");
        Check(TerrainRegionCoverage(region, {0.0f, 2.0f}) == 1.0f, "polygon edge included");
        std::reverse(region._vertices.begin(), region._vertices.end());
        Check(ValidateTerrainRegion(region) && TerrainRegionCoverage(region, {2.0f, 1.0f}) == 1.0f, "polygon opposite winding");
        region._falloff = 2.0f;
        Check(Near(TerrainRegionCoverage(region, {-1.0f, 1.0f}), 0.5f), "polygon exterior smoothstep midpoint");
        region._vertices = {{0.0f, 0.0f}, {4.0f, 4.0f}, {0.0f, 4.0f}, {4.0f, 0.0f}};
        Check(!ValidateTerrainRegion(region), "self-intersecting polygon rejected");
        region._vertices = {{0.0f, 0.0f}, {1.0f, 0.0f}, {2.0f, 0.0f}};
        Check(!ValidateTerrainRegion(region), "zero-area polygon rejected");
        region._vertices = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
        Check(!ValidateTerrainRegion(region), "duplicate polygon vertex rejected");
        region._vertices = {{0.0f, 0.0f}, {2.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 2.0f}};
        Check(!ValidateTerrainRegion(region), "adjacent overlapping polygon edges rejected");
        region._kind = ETerrainRegion::kCircle;
        region._radius = -1.0f;
        Check(!ValidateTerrainRegion(region), "negative radius rejected");
        region._radius = 1.0f;
        region._falloff = std::numeric_limits<f32>::quiet_NaN();
        Check(!ValidateTerrainRegion(region), "NaN falloff rejected");
    }
    void HeightChecks(TerrainData base)
    {
        TerrainData output;
        TerrainEditResult result;
        auto op = Op(ETerrainOperation::kSetHeight);
        op._height = -8.0f;
        op._strength = 0.25f;
        Check(Apply(base, op, output, result), "set height apply");
        Check(output._heights[0] == -2.0f && result._changed_samples == 129u * 129u, "set height analytic lerp");
        op._kind = ETerrainOperation::kFlatten;
        TerrainData flattened;
        Check(Apply(base, op, flattened, result) && flattened._heights == output._heights, "flatten shares set kernel");
        op._kind = ETerrainOperation::kAddHeight;
        op._height = 4.0f;
        Check(Apply(output, op, flattened, result) && flattened._heights[0] == -1.0f, "signed additive meters strength");
        Check(Apply(flattened, op, flattened, result) && flattened._heights[0] == 0.0f, "add is ordered and nonidempotent alias safe");
        op._region._kind = ETerrainRegion::kRectangle;
        op._region._center = {64.0f, 64.0f};
        op._region._size = {2.0f, 2.0f};
        op._strength = 1.0f;
        Check(Apply(base, op, output, result) && result._changed_samples == 9u, "footprint only 3x3 inclusive source points");
        Check(result._dirty_height_samples._minimum.x == 63u && result._dirty_height_samples._maximum.x == 66u,
              "dirty rectangle half-open");
        Check(result._dirty_height_blocks.size() == 4u, "64-square height blocks include both sides of the internal block seam");
        bool outside_unchanged = true;
        for (u32 z = 0u; z < 129u; ++z)
        {
            for (u32 x = 0u; x < 129u; ++x)
            {
                if ((x < 63u || x > 65u || z < 63u || z > 65u) && output._heights[z * 129u + x] != 0.0f)
                    outside_unchanged = false;
            }
        }
        Check(outside_unchanged, "unaffected source bytes preserved");
        auto sparse_left = Op(ETerrainOperation::kAddHeight);
        sparse_left._height = 1.0f;
        sparse_left._region._kind = ETerrainRegion::kCircle;
        sparse_left._region._center = {4.0f, 4.0f};
        sparse_left._region._radius = 1.0f;
        auto sparse_right = sparse_left;
        sparse_right._id = Guid::Generate();
        sparse_right._region._center = {124.0f, 124.0f};
        const std::array sparse_operations{sparse_left, sparse_right};
        Check(ApplyTerrainOperations(base, sparse_operations, output, result) && result._dirty_height_blocks.size() == 2u &&
              result._dirty_height_samples._minimum.x < 10u && result._dirty_height_samples._maximum.x > 120u,
              "sparse separated edits retain two blocks instead of expanding to their bounding rectangle");
        op._region._center = {-100.0f, -100.0f};
        Check(Apply(base, op, output, result) && !result.Changed(), "fully outside region no_change");
        op._region._center = {64.0f, 64.0f};
        op._region._size = {0.0f, 2.0f};
        Check(Apply(base, op, output, result) && !result.Changed(), "zero-area region no_change");
        op._region._size = {2.0f, 2.0f};
        op._region._center = {0.0f, 0.0f};
        Check(Apply(base, op, output, result) && result._changed_samples == 4u, "partially outside region clips to lattice");
        auto smooth = Op(ETerrainOperation::kSmooth);
        smooth._smooth_radius = 2.0f;
        std::fill(base._heights.begin(), base._heights.end(), 1.25f);
        Check(Apply(base, smooth, output, result) && !result.Changed(), "smooth constant unchanged byte exact");
        for (u32 z = 0u; z < 129u; ++z)
        {
            for (u32 x = 0u; x < 129u; ++x)
                base._heights[z * 129u + x] = static_cast<f32>((x * 37u + z * 13u) % 17u);
        }
        smooth._region._kind = ETerrainRegion::kRectangle;
        smooth._region._center = {2.0f, 2.0f};
        smooth._region._size = {4.0f, 4.0f};
        smooth._strength = 0.75f;
        Check(Apply(base, smooth, output, result), "frozen smooth border apply");
        for (i32 z = 0; z <= 4; ++z)
        {
            for (i32 x = 0; x <= 4; ++x)
            {
                f64 sum = 0.0;
                for (i32 dz = -2; dz <= 2; ++dz)
                {
                    for (i32 dx = -2; dx <= 2; ++dx)
                        sum += base._heights[std::clamp(z + dz, 0, 128) * 129 + std::clamp(x + dx, 0, 128)];
                }
                const f32 expected = static_cast<f32>(base._heights[z * 129 + x] * 0.25 + sum / 25.0 * 0.75);
                Check(Near(output._heights[z * 129 + x], expected), "independent 2D frozen clamped box oracle");
            }
        }
        Check(output._heights[5u * 129u + 5u] == base._heights[5u * 129u + 5u], "smooth reads halo writes only region");
    }
    void NoiseStampChecks(const TerrainData &base)
    {
        TerrainData a, b;
        TerrainEditResult result;
        auto noise = Op(ETerrainOperation::kNoise);
        noise._seed = 0x12345678u;
        noise._noise_offset = {-8.25f, 3.0f};
        noise._amplitude = 5.0f;
        Check(Apply(base, noise, a, result) && result.Changed(), "deterministic value fBm apply");
        Check(Apply(base, noise, b, result) && TerrainContentHash(a) == TerrainContentHash(b), "same seed byte identical noise replay");
        Check(std::all_of(a._heights.begin(), a._heights.end(), [](f32 h) { return h >= -5.0f && h <= 5.0f; }), "noise normalized signed range");
        ++noise._seed;
        Check(Apply(base, noise, b, result) && TerrainContentHash(a) != TerrainContentHash(b), "different seed different output");
        auto stamp = Op(ETerrainOperation::kStamp);
        stamp._stamp._resolution = {2u, 2u};
        stamp._stamp._heights = {0.0f, 2.0f, 4.0f, 6.0f};
        stamp._stamp._center = {64.0f, 64.0f};
        stamp._stamp._size = {2.0f, 2.0f};
        stamp._stamp._content_hash = TerrainStampHash(stamp._stamp);
        stamp._stamp._source_reference = "project://height/imported.alasset";
        Check(Apply(base, stamp, a, result) && a._heights[64u * 129u + 64u] == 3.0f, "stamp bilinear center analytic");
        Check(a._heights[63u * 129u + 63u] == 0.0f && a._heights[65u * 129u + 65u] == 6.0f, "stamp origin row direction and clamp endpoints");
        Check(a._heights[62u * 129u + 64u] == 0.0f, "stamp footprint clips even all region");
        Check(Apply(base, stamp, b, result) && TerrainContentHash(a) == TerrainContentHash(b), "stamp replay hash identical");
        stamp._stamp._rotation_degrees = 90.0f;
        stamp._stamp._height_scale = 2.0f;
        stamp._stamp._height_offset = -1.0f;
        Check(Apply(base, stamp, b, result) && Near(b._heights[64u * 129u + 64u], 5.0f), "rotated stamp scale offset");
        const u64 old_hash = TerrainContentHash(b);
        stamp._stamp._heights[0] = 99.0f;
        Check(!ApplyTerrainOperations(base, std::span(&stamp, 1u), b, result) && TerrainContentHash(b) == old_hash,
              "changed immutable stamp dependency fails without output mutation");
    }
    void WeightChecks(TerrainData base)
    {
        for (u32 index = 1u; index < 4u; ++index)
        {
            TerrainLayer layer;
            layer._guid = Guid::Generate();
            layer._name = "Layer" + std::to_string(index);
            base._layers.push_back(layer);
        }
        std::array<u8, 4> quantized = {};
        Check(QuantizeTerrainWeights({1.0f, 1.0f, 1.0f, 1.0f}, 4u, quantized) && quantized == std::array<u8, 4>{64u, 64u, 64u, 63u},
              "fractional tie stable layer order");
        Check(!QuantizeTerrainWeights({0.0f, 0.0f, 0.0f, 0.0f}, 4u, quantized), "all zero weight rejected");
        Check(!QuantizeTerrainWeights({1.0f, 0.0f, 0.0f, 1.0f}, 2u, quantized), "unused nonzero weight rejected");
        std::mt19937 random(12567u);
        for (u32 active = 1u; active <= 4u; ++active)
        {
            for (u32 sample = 0u; sample < 1024u; ++sample)
            {
                std::array<f32, 4> weights = {};
                for (u32 layer = 0u; layer < active; ++layer)
                    weights[layer] = static_cast<f32>(random() % 100000u + 1u) / 100000.0f;
                Check(QuantizeTerrainWeights(weights, active, quantized) &&
                      u32(quantized[0]) + quantized[1] + quantized[2] + quantized[3] == 255u, "random quantized sum exactly 255");
                bool unused_zero = true;
                for (u32 layer = active; layer < 4u; ++layer)
                    unused_zero &= quantized[layer] == 0u;
                Check(unused_zero, "random inactive channels zero");
            }
        }
        auto paint = Op(ETerrainOperation::kPaintLayer);
        paint._layer = base._layers[1]._guid;
        paint._strength = 0.5f;
        TerrainData output;
        TerrainEditResult result;
        Check(Apply(base, paint, output, result) && output._weights[0] == 128u && output._weights[1] == 127u,
              "paint ordered lerp stable quantization");
        Check(result._dirty_height_blocks.empty() && !result._dirty_weight_blocks.empty(),
              "paint publishes only dirty weight blocks without height blocks");
        paint._layer = base._layers[0]._guid;
        paint._strength = 1.0f;
        Check(Apply(output, paint, output, result) && output._weights[0] == 255u, "paint base erases without all-zero");
        auto rules = Op(ETerrainOperation::kPaintByRule);
        TerrainPaintRule first, last;
        first._layer = base._layers[1]._guid;
        last._layer = base._layers[2]._guid;
        rules._rules = {first, last};
        Check(Apply(base, rules, output, result) && output._weights[2] == 255u, "later declared rule overrides earlier");
        last._min_height = 1.0f;
        last._height_feather = 2.0f;
        rules._rules = {last};
        Check(Apply(base, rules, output, result) && output._weights[0] == 128u && output._weights[2] == 127u,
              "height feather exterior midpoint");
        for (u32 z = 0u; z < 129u; ++z)
        {
            for (u32 x = 0u; x < 129u; ++x)
                base._heights[z * 129u + x] = static_cast<f32>(x);
        }
        first._min_slope = 44.0f;
        first._max_slope = 46.0f;
        rules._rules = {first};
        Check(Apply(base, rules, output, result) && output._weights[1] == 255u, "45 degree triangle surface slope rule");
        rules._rules[0]._min_slope = 46.0f;
        rules._rules[0]._max_slope = 90.0f;
        Check(Apply(base, rules, output, result) && !result.Changed(), "slope threshold outside unchanged");
        rules._rules[0]._slope_feather = 2.0f;
        Check(Apply(base, rules, output, result) && output._weights[1] >= 127u && output._weights[1] <= 128u &&
              u32(output._weights[0]) + output._weights[1] == 255u,
              "slope feather midpoint within one UNorm step");
    }
    void FailureAndRecipeChecks(const TerrainData &base)
    {
        TerrainData output = base;
        TerrainEditResult result;
        result._changed_samples = 123u;
        const u64 before = TerrainContentHash(output);
        auto op = Op(ETerrainOperation::kAddHeight);
        op._height = 1.0f;
        auto invalid = op;
        invalid._strength = std::numeric_limits<f32>::quiet_NaN();
        Check(!ApplyTerrainOperations(base, std::span(&invalid, 1u), output, result) && TerrainContentHash(output) == before &&
              result._changed_samples == 123u, "invalid input preserves candidate result and source");
        invalid = op;
        invalid._height = 10001.0f;
        Check(!ApplyTerrainOperations(base, std::span(&invalid, 1u), output, result) && TerrainContentHash(output) == before,
              "out-of-range generated height rejects full candidate");
        const std::array duplicate = {op, op};
        Check(!ApplyTerrainOperations(base, duplicate, output, result) && TerrainContentHash(output) == before, "duplicate stable operation ID rejected");
        TerrainEditBudget budget;
        budget._max_footprint = 1u;
        Check(!ApplyTerrainOperations(base, std::span(&op, 1u), output, result, nullptr, budget) && TerrainContentHash(output) == before,
              "footprint budget fails before mutation");
        budget = {};
        budget._max_working_bytes = 1u;
        Check(!ApplyTerrainOperations(base, std::span(&op, 1u), output, result, nullptr, budget), "working memory budget preflight");
        budget = {};
        budget._max_operations = 0u;
        Check(!ApplyTerrainOperations(base, std::span(&op, 1u), output, result, nullptr, budget), "operation count budget");
        TerrainRecipeV1 recipe;
        recipe._base = base;
        recipe._base_hash = TerrainContentHash(base);
        auto noise = Op(ETerrainOperation::kNoise);
        noise._seed = 543u;
        auto flatten = Op(ETerrainOperation::kFlatten);
        flatten._region._kind = ETerrainRegion::kCircle;
        flatten._region._center = {64.0f, 64.0f};
        flatten._region._radius = 8.0f;
        flatten._height = -3.0f;
        recipe._operations = {noise, flatten};
        Check(ReplayTerrainRecipe(recipe, output, result), "recipe from immutable base apply");
        const u64 baked = TerrainContentHash(output);
        Check(ReplayTerrainRecipe(recipe, output, result) && TerrainContentHash(output) == baked, "recipe replay never readds baked noise");
        recipe._baked_content_hash = baked;
        String json;
        Check(SerializeTerrainRecipe(recipe, json), "recipe serialization");
        TerrainRecipeV1 restored;
        Check(DeserializeTerrainRecipe(json, restored) && restored._baked_content_hash == baked, "recipe serialized baked hash restore");
        Check(ReplayTerrainRecipe(restored, output, result) && TerrainContentHash(output) == baked, "save reopen replay exact hash");
        restored._operations[0]._enabled = false;
        Check(ReplayTerrainRecipe(restored, output, result) && output._heights[0] == 0.0f && output._heights[64u * 129u + 64u] == -3.0f,
              "disable noise rebuilds from base");
        restored._operations[1]._height = 5.0f;
        Check(ReplayTerrainRecipe(restored, output, result) && output._heights[64u * 129u + 64u] == 5.0f, "modify existing flatten replay");
        std::swap(restored._operations[0], restored._operations[1]);
        Check(ReplayTerrainRecipe(restored, output, result) && output._heights[64u * 129u + 64u] == 5.0f, "stable IDs survive reordering");
        restored._base._heights[0] = 9.0f;
        const u64 old_output = TerrainContentHash(output);
        Check(!ReplayTerrainRecipe(restored, output, result) && TerrainContentHash(output) == old_output, "missing changed base fails preserves output");
        const u64 old_recipe_hash = restored._base_hash;
        Check(!DeserializeTerrainRecipe("{}", restored) && restored._base_hash == old_recipe_hash, "malformed recipe preserves caller");
        String damaged = json;
        const auto key = damaged.find("payload_hex\":\"");
        Check(key != String::npos, "recipe includes immutable base bytes");
        if (key != String::npos)
        {
            damaged[key + 14u] = damaged[key + 14u] == '0' ? '1' : '0';
            Check(!DeserializeTerrainRecipe(damaged, restored), "corrupt base payload rejected");
        }
        String nested = "{\"ignored\":" + String(32u, '[') + "0" + String(32u, ']') + "}";
        Check(!DeserializeTerrainRecipe(nested, restored) && restored._base_hash == old_recipe_hash,
              "hostile deep JSON rejected before recursive parse without caller mutation");
        String invalid_utf8 = "{\"ignored\":\"";
        invalid_utf8.push_back(static_cast<char>(0xff));
        invalid_utf8 += "\"}";
        Check(!DeserializeTerrainRecipe(invalid_utf8, restored), "invalid UTF8 rejected");
        TerrainData large_metadata = base;
        large_metadata._import_source.assign(32768u, 'x');
        budget = {};
        budget._max_working_bytes = 64u * 1024u;
        Check(!ApplyTerrainOperations(large_metadata, std::span(&op, 1u), output, result, nullptr, budget),
              "working byte budget includes retained import metadata");
        recipe._operations[0]._algorithm_version = 99u;
        Check(!SerializeTerrainRecipe(recipe, json), "unknown algorithm version rejected");
    }

    void RecipeSidecarChecks()
    {
        TerrainData small_base;
        String error;
        Check(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, small_base, &error), "create long Recipe replay fixture");
        TerrainRecipe ordered_recipe;
        auto ordered_base = std::make_shared<TerrainRecipeBase>();
        ordered_base->_data = small_base;
        ordered_base->_content_hash = TerrainContentHash(small_base);
        ordered_recipe._base = ordered_base;
        auto flatten_record = std::make_shared<TerrainRecipeRecord>();
        flatten_record->_id = Guid::Generate();
        auto flatten = Op(ETerrainOperation::kFlatten);
        flatten._height = 0.0f;
        flatten_record->_operations.push_back(flatten);
        auto raise_record = std::make_shared<TerrainRecipeRecord>();
        raise_record->_id = Guid::Generate();
        auto raise = Op(ETerrainOperation::kAddHeight);
        raise._height = 2.0f;
        raise_record->_operations.push_back(raise);
        ordered_recipe._records = {flatten_record, raise_record};
        TerrainData ordered_result;
        TerrainEditResult ordered_changes;
        Check(ReplayTerrainRecipe(ordered_recipe, ordered_result, ordered_changes, &error) && ordered_result._heights[64u * 129u + 64u] == 2.0f,
              "grouped Recipe record order replays sequentially");
        auto reordered_recipe = ordered_recipe;
        std::swap(reordered_recipe._records[0], reordered_recipe._records[1]);
        Check(ReplayTerrainRecipe(reordered_recipe, ordered_result, ordered_changes, &error) &&
              ordered_result._heights[64u * 129u + 64u] == 0.0f, "record reorder changes deterministic replay order");
        auto disabled_record = std::make_shared<TerrainRecipeRecord>(*reordered_recipe._records[0]);
        disabled_record->_enabled = false;
        reordered_recipe._records[0] = disabled_record;
        Check(ReplayTerrainRecipe(reordered_recipe, ordered_result, ordered_changes, &error) &&
              ordered_result._heights[64u * 129u + 64u] == 0.0f, "record disable skips its complete grouped operation set");
        TerrainRecipe long_recipe;
        auto small_recipe_base = std::make_shared<TerrainRecipeBase>();
        small_recipe_base->_data = small_base;
        small_recipe_base->_content_hash = TerrainContentHash(small_base);
        long_recipe._base = small_recipe_base;
        for (u32 index = 0u; index < 4097u; ++index)
        {
            auto record = std::make_shared<TerrainRecipeRecord>();
            record->_id = Guid::Generate();
            auto operation = Op(ETerrainOperation::kAddHeight);
            operation._height = 0.001f;
            operation._region._kind = ETerrainRegion::kCircle;
            operation._region._center = {64.0f, 64.0f};
            operation._region._radius = 2.0f;
            record->_operations.push_back(std::move(operation));
            long_recipe._records.push_back(std::move(record));
        }
        Vector<u8> long_bytes;
        Check(SerializeTerrainRecipeSidecar(long_recipe, long_bytes, &error) && long_bytes.size() < 32ull * 1024ull * 1024ull,
              "4097 ordered Recipe records encode within the record metadata budget");
        TerrainRecipe decoded_long;
        Check(DeserializeTerrainRecipeSidecar(long_bytes, decoded_long, &error) && decoded_long._records.size() == 4097u,
              "V2 sidecar preserves more than the legacy 4096-operation cap");
        const auto retained_base = decoded_long._base;
        auto damaged_bytes = long_bytes;
        damaged_bytes.back() ^= 0x1u;
        Check(!DeserializeTerrainRecipeSidecar(damaged_bytes, decoded_long, &error) && decoded_long._base == retained_base &&
              decoded_long._records.size() == 4097u,
              "damaged V2 records fail closed without replacing the caller's Recipe");
        Check(!DeserializeTerrainRecipeSidecar(std::span<const u8>(long_bytes.data(), long_bytes.size() - 1u), decoded_long, &error) &&
              decoded_long._base == retained_base, "truncated V2 sidecar fails closed without replacing the caller's Recipe");
        TerrainEditBudget replay_budget;
        TerrainData long_result;
        TerrainEditResult long_changes;
        Check(ReplayTerrainRecipe(decoded_long, long_result, long_changes, &error, replay_budget) && long_changes.Changed(),
              "4097 grouped records replay in bounded batches without publishing intermediate states");

        TerrainData large_base;
        Check(CreateFlatTerrain({2049u, 2049u}, {2048.0f, 2048.0f}, 0.0f, large_base, &error),
              "create maximum-resolution flat recipe base");
        TerrainRecipe large_recipe;
        auto large_recipe_base = std::make_shared<TerrainRecipeBase>();
        large_recipe_base->_data = large_base;
        large_recipe_base->_content_hash = TerrainContentHash(large_base);
        large_recipe._base = large_recipe_base;
        auto large_record = std::make_shared<TerrainRecipeRecord>();
        large_record->_id = Guid::Generate();
        auto large_operation = Op(ETerrainOperation::kAddHeight);
        large_operation._height = 1.0f;
        large_operation._region._kind = ETerrainRegion::kCircle;
        large_operation._region._center = {1024.0f, 1024.0f};
        large_operation._region._radius = 2.0f;
        large_record->_operations.push_back(std::move(large_operation));
        large_recipe._records.push_back(std::move(large_record));
        Vector<u8> large_bytes;
        Check(SerializeTerrainRecipeSidecar(large_recipe, large_bytes, &error) && large_bytes.size() > 32ull * 1024ull * 1024ull,
              "2049-square Recipe base stores binary payload outside the old hex JSON cap");
        TerrainRecipe decoded_large;
        Check(DeserializeTerrainRecipeSidecar(large_bytes, decoded_large, &error), "2049-square Recipe sidecar decodes under the baked payload limit");
        TerrainData large_result;
        TerrainEditResult large_changes;
        Check(ReplayTerrainRecipe(decoded_large, large_result, large_changes, &error) && large_changes.Changed(),
              "2049-square Recipe replays one legal bounded operation");
    }
}

int main()
{
    RegionChecks();
    TerrainData base;
    Check(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, base), "authoring fixture");
    HeightChecks(base);
    NoiseStampChecks(base);
    WeightChecks(base);
    FailureAndRecipeChecks(base);
    RecipeSidecarChecks();
    std::cout << "TerrainAuthoringSmoke " << s_checks << " checks, " << s_failures << " failures\n";
    return s_failures == 0u ? 0 : 1;
}
