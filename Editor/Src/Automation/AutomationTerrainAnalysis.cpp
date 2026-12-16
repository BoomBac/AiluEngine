#include "Framework/Common/StringUtils.h"
#include "Automation/AutomationTerrainAnalysis.h"
#include "Automation/AutomationJson.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/ImageCapture/PngCaptureEncoder.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainQuery.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <queue>

namespace Ailu::Editor::TerrainAutomationAnalysis
{
    namespace
    {
        constexpr u32 kMaxSamples = 4096u;
        constexpr std::array<std::array<u8, 3>, 4> kLayerColors = {{{75u, 166u, 76u}, {145u, 124u, 95u}, {220u, 226u, 235u}, {95u, 140u, 205u}}};
        struct Region
        {
            f32 _min_x = 0.0f, _min_z = 0.0f, _max_x = 0.0f, _max_z = 0.0f;
            bool Empty() const { return _max_x <= _min_x || _max_z <= _min_z; }
        };
        AutomationValue Vec2(f64 x, f64 z) { return AutomationValue(AutomationArray{AutomationValue(x), AutomationValue(z)}); }
        AutomationValue Vec3(Math::Vector3f v)
        {
            return AutomationValue(AutomationArray{AutomationValue(v.x), AutomationValue(v.y), AutomationValue(v.z)});
        }
        AutomationValue RegionValue(const Region &r, Math::Vector3f t = {})
        {
            return AutomationValue(AutomationObject{{"min_x", AutomationValue(r._min_x + t.x)}, {"min_z", AutomationValue(r._min_z + t.z)},
                {"max_x", AutomationValue(r._max_x + t.x)}, {"max_z", AutomationValue(r._max_z + t.z)}});
        }
        void Number(AutomationSchema &schema, const char *name, const char *description, f64 minimum, f64 maximum)
        {
            schema.AddParam(name, description, EAutomationValueType::kFloat).SetRange(minimum, maximum);
        }
        void AddRegionSchema(AutomationSchema &schema)
        {
            auto &region = schema.AddParam("region", "XZ rectangle in requested coordinate_space, meters; clipped to terrain. Empty overlap is valid=false.",
                EAutomationValueType::kObject);
            for (const char *name : {"min_x", "min_z", "max_x", "max_z"})
                region.AddField(name, "Coordinate in meters.", EAutomationValueType::kFloat, true).SetRange(-1e9, 1e9);
        }
        bool ReadRegion(const TerrainData &data, const AutomationObject &args, Math::Vector3f t, Region &r, String &error)
        {
            r = {0.0f, 0.0f, data._size.x, data._size.y};
            if (const auto it = args.find("region"); it != args.end())
            {
                if (!it->second.IsObject())
                {
                    error = "region must be a rectangle object";
                    return false;
                }
                const auto &o = it->second.AsObject();
                for (const char *key : {"min_x", "min_z", "max_x", "max_z"})
                {
                    const auto value = o.find(key);
                    if (value == o.end() || !value->second.IsNumber() || !std::isfinite(value->second.AsFloat()))
                    {
                        error = std::format("region.{} must be finite meters", key);
                        return false;
                    }
                }
                r = {static_cast<f32>(ReadFloatMember(o, "min_x") - t.x), static_cast<f32>(ReadFloatMember(o, "min_z") - t.z),
                    static_cast<f32>(ReadFloatMember(o, "max_x") - t.x), static_cast<f32>(ReadFloatMember(o, "max_z") - t.z)};
                if (r._min_x > r._max_x || r._min_z > r._max_z)
                {
                    error = "region min coordinates must not exceed max coordinates";
                    return false;
                }
            }
            r._min_x = std::clamp(r._min_x, 0.0f, data._size.x);
            r._max_x = std::clamp(r._max_x, 0.0f, data._size.x);
            r._min_z = std::clamp(r._min_z, 0.0f, data._size.y);
            r._max_z = std::clamp(r._max_z, 0.0f, data._size.y);
            return true;
        }
        bool Grid(const Region &r, const AutomationObject &args, u32 &width, u32 &height, f32 &step, String &error, bool cells = false)
        {
            const f32 default_step = std::max(r._max_x - r._min_x, r._max_z - r._min_z) / (cells ? 64.0f : 63.0f);
            const f32 rounded_step = std::nextafter(std::max(default_step, 0.001f), std::numeric_limits<f32>::infinity());
            step = static_cast<f32>(ReadFloatMember(args, "sample_step_m", rounded_step));
            if (!std::isfinite(step) || step <= 0.0f)
            {
                error = "sample_step_m must be finite and positive";
                return false;
            }
            if (r.Empty())
            {
                width = height = 0u;
                return true;
            }
            const f64 nx = std::ceil(static_cast<f64>(r._max_x - r._min_x) / step) + (cells ? 0.0 : 1.0);
            const f64 nz = std::ceil(static_cast<f64>(r._max_z - r._min_z) / step) + (cells ? 0.0 : 1.0);
            if (nx > kMaxSamples || nz > kMaxSamples || nx * nz > kMaxSamples)
            {
                error = "sampling budget exceeds4096 points/cells; increase sample_step_m or split region";
                return false;
            }
            width = static_cast<u32>(nx);
            height = static_cast<u32>(nz);
            return true;
        }
        AutomationValue SampleValue(const TerrainData &data, const TerrainSample &sample, Math::Vector3f t)
        {
            AutomationArray weights;
            for (u32 index = 0u; index < data._layers.size(); ++index)
                weights.emplace_back(AutomationObject{{"layer_guid", AutomationValue(data._layers[index]._guid.ToString())},
                    {"weight", AutomationValue(sample._weights[index])}});
            AutomationArray masks;
            for (const auto &mask : data._masks)
            {
                u8 value = 0u;
                if (SampleTerrainMask(data, mask._guid, {sample._position.x, sample._position.z}, value))
                    masks.emplace_back(AutomationObject{{"mask_guid", AutomationValue(mask._guid.ToString())},
                        {"value", AutomationValue(value)}, {"normalized", AutomationValue(value / 255.0)}, {"protected", AutomationValue(mask._protected)}});
            }
            return AutomationValue(AutomationObject{{"masks", AutomationValue(std::move(masks))},
                {"valid", AutomationValue(true)}, {"status", AutomationValue("valid")},
                {"height", AutomationValue(sample._position.y + t.y)}, {"position", Vec3(sample._position + t)}, {"normal", Vec3(sample._normal)},
                {"slope_deg", AutomationValue(sample._slope_deg)}, {"dominant_layer", AutomationValue(sample._dominant_layer.ToString())},
                {"layer_weights", AutomationValue(std::move(weights))}});
        }
        AutomationResult RegionStatistics(const TerrainData &data, const AutomationObject &args, Math::Vector3f t)
        {
            Region r;
            String error;
            if (!ReadRegion(data, args, t, r, error))
                return AutomationResult::Fail("invalid_argument", error);
            u32 width = 0u, height = 0u;
            f32 step = 0.0f;
            if (!Grid(r, args, width, height, step, error))
                return AutomationResult::Fail("budget_exceeded", error);
            const f64 area = static_cast<f64>(r._max_x - r._min_x) * (r._max_z - r._min_z);
            AutomationObject result{{"valid", AutomationValue(!r.Empty())}, {"sample_count", AutomationValue(width * height)},
                {"sample_step_m", AutomationValue(step)}, {"region", RegionValue(r, t)}, {"area_m2", AutomationValue(area)},
                {"covered_area_m2", AutomationValue(area)},
                {"approximation", AutomationValue("clipped endpoint lattice; sampled means/layer coverage, projected XZ area; local peaks may be missed")}};
            if (r.Empty())
                return AutomationResult::Ok(AutomationValue(std::move(result)));
            f64 min_h = std::numeric_limits<f64>::max(), max_h = std::numeric_limits<f64>::lowest(), sum_h = 0.0;
            f64 min_s = 90.0, max_s = 0.0, sum_s = 0.0;
            std::array<f64, 4> weights{};
            for (u32 z = 0u; z < height; ++z)
            {
                for (u32 x = 0u; x < width; ++x)
                {
                    TerrainSample sample;
                    const Math::Vector2f point{std::min(r._min_x + x * step, r._max_x), std::min(r._min_z + z * step, r._max_z)};
                    if (!SampleSurface(data, point, sample, &error))
                        return AutomationResult::Fail("invalid_argument", error);
                    const f64 value = sample._position.y + t.y;
                    min_h = std::min(min_h, value);
                    max_h = std::max(max_h, value);
                    sum_h += value;
                    min_s = std::min(min_s, static_cast<f64>(sample._slope_deg));
                    max_s = std::max(max_s, static_cast<f64>(sample._slope_deg));
                    sum_s += sample._slope_deg;
                    for (u32 layer = 0u; layer < data._layers.size(); ++layer)
                        weights[layer] += sample._weights[layer];
                }
            }
            const f64 count = width * height;
            AutomationArray coverage;
            for (u32 layer = 0u; layer < data._layers.size(); ++layer)
                coverage.emplace_back(AutomationObject{{"layer_guid", AutomationValue(data._layers[layer]._guid.ToString())},
                    {"ratio", AutomationValue(weights[layer] / count)}});
            result.emplace("min_height", AutomationValue(min_h));
            result.emplace("max_height", AutomationValue(max_h));
            result.emplace("mean_height", AutomationValue(sum_h / count));
            result.emplace("min_slope_deg", AutomationValue(min_s));
            result.emplace("max_slope_deg", AutomationValue(max_s));
            result.emplace("mean_slope_deg", AutomationValue(sum_s / count));
            result.emplace("layer_coverage", AutomationValue(std::move(coverage)));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }
        AutomationResult FlatRegions(const TerrainData &data, const AutomationObject &args, Math::Vector3f t)
        {
            Region r;
            String error;
            if (!ReadRegion(data, args, t, r, error))
                return AutomationResult::Fail("invalid_argument", error);
            u32 width = 0u, height = 0u;
            f32 step = 0.0f;
            if (!Grid(r, args, width, height, step, error, true))
                return AutomationResult::Fail("budget_exceeded", error);
            const f64 max_slope = ReadFloatMember(args, "max_slope_deg", 5.0), max_span = ReadFloatMember(args, "max_height_span_m", 20000.0);
            const f64 min_area = ReadFloatMember(args, "min_area_m2", 0.0), min_weight = ReadFloatMember(args, "min_layer_weight", 0.0);
            i32 filter_layer = -1;
            if (const String guid = ReadStringMember(args, "layer_guid"); !guid.empty())
            {
                for (u32 index = 0u; index < data._layers.size(); ++index)
                {
                    if (data._layers[index]._guid.ToString() == guid)
                        filter_layer = static_cast<i32>(index);
                }
                if (filter_layer < 0)
                    return AutomationResult::Fail("invalid_argument", "layer_guid is not an active terrain layer");
            }
            struct Cell
            {
                bool _valid = false, _visited = false;
                f32 _min_height = 0.0f, _max_height = 0.0f, _max_slope = 0.0f;
            };
            Vector<Cell> cells(static_cast<size_t>(width) * height);
            for (u32 z = 0u; z < height; ++z)
            {
                for (u32 x = 0u; x < width; ++x)
                {
                    Cell &cell = cells[static_cast<size_t>(z) * width + x];
                    const f32 x0 = r._min_x + x * step, z0 = r._min_z + z * step;
                    const f32 x1 = std::min(x0 + step, r._max_x), z1 = std::min(z0 + step, r._max_z);
                    cell._valid = true;
                    cell._min_height = std::numeric_limits<f32>::max();
                    cell._max_height = std::numeric_limits<f32>::lowest();
                    for (const auto point : {Math::Vector2f{x0, z0}, Math::Vector2f{x1, z0}, Math::Vector2f{x0, z1},
                        Math::Vector2f{x1, z1}, Math::Vector2f{(x0 + x1) * 0.5f, (z0 + z1) * 0.5f}})
                    {
                        TerrainSample sample;
                        if (!SampleSurface(data, point, sample, &error))
                            return AutomationResult::Fail("invalid_argument", error);
                        cell._min_height = std::min(cell._min_height, sample._position.y);
                        cell._max_height = std::max(cell._max_height, sample._position.y);
                        cell._max_slope = std::max(cell._max_slope, sample._slope_deg);
                        cell._valid &= sample._slope_deg <= max_slope && (filter_layer < 0 || sample._weights[filter_layer] >= min_weight);
                    }
                    cell._valid &= cell._max_height - cell._min_height <= max_span;
                }
            }
            struct Candidate
            {
                u32 _first = 0u, _count = 0u;
                Region _bounds;
                f64 _area = 0.0, _centroid_x = 0.0, _centroid_z = 0.0;
                f32 _min_height = std::numeric_limits<f32>::max(), _max_height = std::numeric_limits<f32>::lowest(), _max_slope = 0.0f;
            };
            Vector<Candidate> candidates;
            for (u32 start = 0u; start < cells.size(); ++start)
            {
                if (!cells[start]._valid || cells[start]._visited)
                    continue;
                Candidate candidate;
                candidate._first = start;
                candidate._bounds = {r._max_x, r._max_z, r._min_x, r._min_z};
                std::queue<u32> pending;
                pending.push(start);
                cells[start]._visited = true;
                while (!pending.empty())
                {
                    const u32 index = pending.front();
                    pending.pop();
                    const u32 x = index % width, z = index / width;
                    const f32 x0 = r._min_x + x * step, z0 = r._min_z + z * step;
                    const f32 x1 = std::min(x0 + step, r._max_x), z1 = std::min(z0 + step, r._max_z);
                    const f64 area = static_cast<f64>(x1 - x0) * (z1 - z0);
                    candidate._area += area;
                    candidate._centroid_x += (x0 + x1) * 0.5 * area;
                    candidate._centroid_z += (z0 + z1) * 0.5 * area;
                    candidate._bounds._min_x = std::min(candidate._bounds._min_x, x0);
                    candidate._bounds._min_z = std::min(candidate._bounds._min_z, z0);
                    candidate._bounds._max_x = std::max(candidate._bounds._max_x, x1);
                    candidate._bounds._max_z = std::max(candidate._bounds._max_z, z1);
                    candidate._min_height = std::min(candidate._min_height, cells[index]._min_height);
                    candidate._max_height = std::max(candidate._max_height, cells[index]._max_height);
                    candidate._max_slope = std::max(candidate._max_slope, cells[index]._max_slope);
                    ++candidate._count;
                    const std::array<i64, 4> neighbors{x > 0u ? static_cast<i64>(index) - 1 : -1, x + 1u < width ? static_cast<i64>(index) + 1 : -1,
                        z > 0u ? static_cast<i64>(index) - width : -1, z + 1u < height ? static_cast<i64>(index) + width : -1};
                    for (const i64 neighbor : neighbors)
                    {
                        if (neighbor >= 0 && cells[neighbor]._valid && !cells[neighbor]._visited)
                        {
                            cells[neighbor]._visited = true;
                            pending.push(static_cast<u32>(neighbor));
                        }
                    }
                }
                if (candidate._area >= min_area && candidate._max_height - candidate._min_height <= max_span)
                    candidates.push_back(candidate);
            }
            std::sort(candidates.begin(), candidates.end(), [](const Candidate &left, const Candidate &right)
            {
                return left._area != right._area ? left._area > right._area : left._first < right._first;
            });
            const i64 limit_arg = ReadIntMember(args, "max_results", 16);
            if (limit_arg < 1 || limit_arg > 128)
                return AutomationResult::Fail("budget_exceeded", "max_results must be1..128");
            const size_t max_results = static_cast<size_t>(limit_arg);
            AutomationArray results;
            for (size_t index = 0u; index < std::min(max_results, candidates.size()); ++index)
            {
                const auto &c = candidates[index];
                const u32 x = c._first % width, z = c._first / width;
                const f32 x0 = r._min_x + x * step, z0 = r._min_z + z * step;
                const f32 x1 = std::min(x0 + step, r._max_x), z1 = std::min(z0 + step, r._max_z);
                results.emplace_back(AutomationObject{{"area_m2", AutomationValue(c._area)}, {"cell_count", AutomationValue(c._count)},
                    {"first_cell_index", AutomationValue(c._first)}, {"bounds", RegionValue(c._bounds, t)},
                    {"centroid", Vec2(c._centroid_x / c._area + t.x, c._centroid_z / c._area + t.z)},
                    {"representative_cell", Vec2((x0 + x1) * 0.5 + t.x, (z0 + z1) * 0.5 + t.z)},
                    {"min_height", AutomationValue(c._min_height + t.y)}, {"max_height", AutomationValue(c._max_height + t.y)},
                    {"max_slope_deg", AutomationValue(c._max_slope)}, {"coarse_candidate", AutomationValue(true)}});
            }
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"results", AutomationValue(std::move(results))},
                {"total_candidates", AutomationValue(static_cast<u32>(candidates.size()))}, {"limited", AutomationValue(candidates.size() > max_results)},
                {"sample_step_m", AutomationValue(step)}, {"grid_resolution", Vec2(width, height)}, {"region", RegionValue(r, t)},
                {"approximation", AutomationValue("4-connected coarse probes; peaks may be missed; centroid may be outside; no footprint guarantee")}}));
        }
        AutomationResult Footprint(const TerrainData &data, const AutomationObject &args, Math::Vector3f t)
        {
            const auto found = args.find("region");
            if (found == args.end() || !found->second.IsObject())
                return AutomationResult::Fail("invalid_argument", "footprint requires explicit region AABB in meters");
            const auto &object = found->second.AsObject();
            const f64 min_x = ReadFloatMember(object, "min_x", std::numeric_limits<f64>::quiet_NaN()) - t.x;
            const f64 min_z = ReadFloatMember(object, "min_z", std::numeric_limits<f64>::quiet_NaN()) - t.z;
            const f64 max_x = ReadFloatMember(object, "max_x", std::numeric_limits<f64>::quiet_NaN()) - t.x;
            const f64 max_z = ReadFloatMember(object, "max_z", std::numeric_limits<f64>::quiet_NaN()) - t.z;
            TerrainFootprintResult footprint;
            String error;
            if (!AnalyzeTerrainFootprint(data, {static_cast<f32>(min_x), static_cast<f32>(min_z)},
                {static_cast<f32>(max_x), static_cast<f32>(max_z)}, footprint, &error))
                return AutomationResult::Fail(error.find("budget") != String::npos ? "budget_exceeded" : "invalid_argument", error);
            AutomationArray masks;
            for (size_t index = 0u; index < data._masks.size(); ++index)
                masks.emplace_back(AutomationObject{{"mask_guid", AutomationValue(data._masks[index]._guid.ToString())},
                    {"max_value", AutomationValue(footprint._mask_max[index])}, {"protected", AutomationValue(data._masks[index]._protected)}});
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"valid", AutomationValue(true)},
                {"cell_count", AutomationValue(footprint._cell_count)}, {"triangle_count", AutomationValue(footprint._triangle_count)},
                {"min_height", AutomationValue(footprint._min_height + t.y)}, {"max_height", AutomationValue(footprint._max_height + t.y)},
                {"max_slope_deg", AutomationValue(footprint._max_slope_deg)},
                {"height_span_m", AutomationValue(footprint._max_height - footprint._min_height)},
                {"mask_overlap", AutomationValue(std::move(masks))},
                {"approximation", AutomationValue("conservative closed AABB; both canonical triangles of every touched source cell; no clipping")}}));
        }
        String EncodeBase64(const Vector<u8> &bytes)
        {
            constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            String encoded;
            encoded.reserve(((bytes.size() + 2u) / 3u) * 4u);
            for (size_t index = 0u; index < bytes.size(); index += 3u)
            {
                const u32 value = (static_cast<u32>(bytes[index]) << 16u) |
                    (index + 1u < bytes.size() ? static_cast<u32>(bytes[index + 1u]) << 8u : 0u) |
                    (index + 2u < bytes.size() ? bytes[index + 2u] : 0u);
                encoded += kAlphabet[(value >> 18u) & 63u];
                encoded += kAlphabet[(value >> 12u) & 63u];
                encoded += index + 1u < bytes.size() ? kAlphabet[(value >> 6u) & 63u] : '=';
                encoded += index + 2u < bytes.size() ? kAlphabet[value & 63u] : '=';
            }
            return encoded;
        }
        bool Within(const std::filesystem::path &root, const std::filesystem::path &candidate)
        {
            auto part = candidate.begin();
            for (const auto &expected : root)
            {
                if (part == candidate.end() || StringUtils::ToLowerAscii(PathUtils::ToUtf8(*part)) != StringUtils::ToLowerAscii(PathUtils::ToUtf8(expected)))
                    return false;
                ++part;
            }
            return part != candidate.end();
        }
    }

    AutomationParamDesc RegionSchema(const char *name)
    {
        using Type = EAutomationValueType;
        auto Field = [](const char *field_name, const char *description, Type type, bool required = false) {
            AutomationParamDesc field;
            field._name = field_name;
            field._description = description;
            field._type = type;
            field._required = required;
            field._strict = true;
            return field;
        };
        auto Number = [&](const char *field_name, const char *description, f64 minimum, f64 maximum, bool required = false) {
            auto field = Field(field_name, description, Type::kFloat, required);
            field.SetRange(minimum, maximum);
            return field;
        };
        auto Enum = [&](const char *field_name, const char *description, Vector<String> values, bool required = false) {
            auto field = Field(field_name, description, Type::kEnum, required);
            field._enum_values = std::move(values);
            return field;
        };
        auto OutputArray = [&](const char *field_name, const char *description, Type type, u32 maximum, u32 minimum) {
            auto field = Field(field_name, description, type);
            field._is_array = true;
            field._min_items = minimum;
            field._max_items = maximum;
            return field;
        };
        auto region = Field(name, "Terrain-local XZ meters; world requires explicit instance.", Type::kObject);
        region._fields = {Enum("type", "Region geometry.", {"all", "rectangle", "circle", "polygon", "path"}, true),
            Number("center_x", "Center X meters.", -1e7, 1e7), Number("center_z", "Center Z meters.", -1e7, 1e7),
            Number("size_x", "Rectangle X extent meters.", 0.001, 65536), Number("size_z", "Rectangle Z extent meters.", 0.001, 65536),
            Number("radius", "Circle radius meters.", 0.001, 65536), Number("rotation_degrees", "+X toward +Z degrees.", -36000, 36000),
            Number("falloff", "Exterior falloff meters.", 0, 65536)};
        auto vertices = Field("vertices", "Ordered polygon vertices.", Type::kObject);
        vertices._is_array = true;
        vertices._min_items = 3u;
        vertices._max_items = 256u;
        vertices._fields = {Number("x", "X meters.", -1e7, 1e7, true), Number("z", "Z meters.", -1e7, 1e7, true)};
        region._fields.push_back(vertices);
        auto points = OutputArray("points", "Path control points [[x,z],...] or [[x,y,z],...]; finite meters,2..256, no crossings.",
            Type::kArray, 256u, 2u);
        region._fields.push_back(points);
        region._fields.push_back(Number("width", "Path full core width meters; round end caps; falloff is exterior.", 0.001, 65536));
        return region;
    }

    bool ParseRegion(const AutomationObject &arguments, TerrainRegion &region, Math::Vector3f translation, String &error)
    {
        const auto Member = [](const AutomationObject &object, const char *key) -> const AutomationValue * {
            const auto found = object.find(key);
            return found == object.end() ? nullptr : &found->second;
        };
        const auto Require = [&](const AutomationObject &object, std::initializer_list<const char *> keys, String &message) {
            for (const auto *key : keys)
            {
                if (!Member(object, key))
                {
                    message = String("missing required region field: ") + key;
                    return false;
                }
            }
            return true;
        };
        const auto *value = Member(arguments, "region");
        if (!value)
            return true;
        const auto &object = value->AsObject();
        const auto type = ReadStringMember(object, "type");
        if (type != "all" && type != "rectangle" && type != "circle" && type != "polygon" && type != "path")
        {
            error = "unknown region type";
            return false;
        }
        for (const auto &[field, ignored] : object)
        {
            (void)ignored;
            const bool common = field == "type" || field == "falloff";
            const bool centered = (field == "center_x" || field == "center_z") && (type == "rectangle" || type == "circle");
            const bool rectangle = (field == "size_x" || field == "size_z" || field == "rotation_degrees") && type == "rectangle";
            if (!common && !centered && !rectangle && !(field == "radius" && type == "circle") &&
                !(field == "vertices" && type == "polygon") && !((field == "points" || field == "width") && type == "path"))
            {
                error = "region field '" + field + "' does not apply to type='" + type + "'";
                return false;
            }
        }
        if (type == "rectangle")
        {
            region._kind = ETerrainRegion::kRectangle;
            if (!Require(object, {"center_x", "center_z", "size_x", "size_z"}, error))
                return false;
        }
        else if (type == "circle")
        {
            region._kind = ETerrainRegion::kCircle;
            if (!Require(object, {"center_x", "center_z", "radius"}, error))
                return false;
        }
        else if (type == "polygon")
        {
            region._kind = ETerrainRegion::kPolygon;
            if (!Require(object, {"vertices"}, error))
                return false;
            for (const auto &point : Member(object, "vertices")->AsArray())
                region._vertices.push_back({static_cast<f32>(ReadFloatMember(point.AsObject(), "x")) - translation.x,
                                           static_cast<f32>(ReadFloatMember(point.AsObject(), "z")) - translation.z});
        }
        else if (type == "path")
        {
            region._kind = ETerrainRegion::kPolyline;
            if (!Require(object, {"points", "width"}, error))
                return false;
            for (const auto &point : Member(object, "points")->AsArray())
            {
                if (!point.IsArray() || (point.AsArray().size() != 2u && point.AsArray().size() != 3u))
                {
                    error = "path points must be [x,z] or [x,y,z]";
                    return false;
                }
                const auto &tuple = point.AsArray();
                if (std::any_of(tuple.begin(), tuple.end(), [](const auto &number) { return !number.IsNumber() || !std::isfinite(number.AsFloat()); }))
                {
                    error = "path point coordinates must be finite numbers";
                    return false;
                }
                region._vertices.push_back({static_cast<f32>(tuple[0].AsFloat()) - translation.x,
                    static_cast<f32>(tuple.back().AsFloat()) - translation.z});
            }
            region._width = static_cast<f32>(ReadFloatMember(object, "width"));
        }
        region._center = {static_cast<f32>(ReadFloatMember(object, "center_x")) - translation.x,
                          static_cast<f32>(ReadFloatMember(object, "center_z")) - translation.z};
        region._size = {static_cast<f32>(ReadFloatMember(object, "size_x", 10)), static_cast<f32>(ReadFloatMember(object, "size_z", 10))};
        region._radius = static_cast<f32>(ReadFloatMember(object, "radius", 5));
        region._rotation_degrees = static_cast<f32>(ReadFloatMember(object, "rotation_degrees"));
        region._falloff = static_cast<f32>(ReadFloatMember(object, "falloff"));
        return ValidateTerrainRegion(region, &error);
    }

    void AddQuerySchema(AutomationSchema &schema)
    {
        auto &kind = schema.AddParam("kind", "Structured CPU query from one immutable snapshot.", EAutomationValueType::kEnum, true);
        kind._enum_values = {"sample", "mask", "region_stats", "find_flat_regions", "raycast", "footprint", "path_profile"};
        schema._params.push_back(RegionSchema("path"));
        schema.AddParam("mask_guid", "For mask query: required stable semantic mask GUID; sample returns all masks.", EAutomationValueType::kGuid);
        auto &points = schema.AddParam("points", "For sample:1..4096 XZ objects in coordinate_space, meters; out-of-bounds points retained.",
            EAutomationValueType::kObject, false, true);
        points.AddField("x", "X coordinate, meters.", EAutomationValueType::kFloat, true).SetRange(-1e9, 1e9);
        points.AddField("z", "Z coordinate, meters.", EAutomationValueType::kFloat, true).SetRange(-1e9, 1e9);
        AddRegionSchema(schema);
        Number(schema, "sample_step_m", "Lattice stride meters; default fits4096 samples/cells; smaller steps must still fit budget.", 0.000001, 1e9);
        Number(schema, "min_area_m2", "Flat candidate minimum projected area, square meters.", 0.0, 1e12);
        Number(schema, "max_slope_deg", "Flat candidate geometric slope limit, degrees, default5.", 0.0, 90.0);
        Number(schema, "max_height_span_m", "Maximum sampled cell and connected-region height span, meters.", 0.0, 20000.0);
        Number(schema, "min_layer_weight", "Minimum normalized chosen layer weight at coarse probes,[0,1].", 0.0, 1.0);
        schema.AddParam("layer_guid", "Optional active layer GUID filter for flat cells.", EAutomationValueType::kGuid);
        schema.AddParam("max_results", "Flat limit default16; total_candidates/limited report selection.", EAutomationValueType::kInteger).SetRange(1.0, 128.0);
        for (const char *name : {"origin", "direction"})
        {
            auto &vector = schema.AddParam(name, "Raycast XYZ object; origin meters; direction normalized internally.", EAutomationValueType::kObject);
            for (const char *axis : {"x", "y", "z"})
                vector.AddField(axis, "Finite component.", EAutomationValueType::kFloat, true).SetRange(-1e9, 1e9);
        }
        Number(schema, "max_distance", "Ray distance limit meters, default100000.", 0.000001, 1e9);
    }
    void AddCaptureSchema(AutomationSchema &schema)
    {
        auto &kind = schema.AddParam("kind", "Top-down map, column+X/row+Z. PNG visualizes original numeric samples.", EAutomationValueType::kEnum, true);
        kind._enum_values = {"height", "slope", "weights", "dominant_layer", "mask"};
        AddRegionSchema(schema);
        for (const char *axis : {"resolution_x", "resolution_z"})
            schema.AddParam(axis, "Dimensions default128,max256. Endpoint pixels map to clipped bounds.", EAutomationValueType::kInteger).SetRange(2.0, 256.0);
        schema.AddParam("layer_guid", "For weights: active layer GUID. Dominant map includes all layer legend entries.", EAutomationValueType::kGuid);
        schema.AddParam("mask_guid", "For mask: required semantic GUID; nearest cell UNorm8 with linear display mapping.", EAutomationValueType::kGuid);
    }
    void AddValidateSchema(AutomationSchema &schema)
    {
        auto &checks = schema.AddParam("checks", "Explicit checks; derived checks observed without rebuild.", EAutomationValueType::kEnum, false, true);
        checks._enum_values = {"finite_heights", "weight_sum", "masks_valid", "data_valid", "recipe_consistency", "footprint_max_slope", "render_ready",
            "terrain_collision_ready", "height_query_vs_collision", "instance_epoch"};
        AddRegionSchema(schema);
        Number(schema, "max_slope_deg", "Conservative source-triangle AABB footprint slope limit degrees,default5.", 0.0, 90.0);
        Number(schema, "sample_step_m", "Bounded sampled validation lattice stride meters.", 0.000001, 1e9);
    }
    AutomationResult Query(const TerrainAsset &asset, const AutomationObject &args, Math::Vector3f t)
    {
        const auto &data = asset.GetData();
        const String kind = ReadStringMember(args, "kind");
        if (kind == "region_stats")
            return RegionStatistics(data, args, t);
        if (kind == "find_flat_regions")
            return FlatRegions(data, args, t);
        if (kind == "footprint")
            return Footprint(data, args, t);
        if (kind == "path_profile")
        {
            const auto found = args.find("path");
            if (found == args.end())
                return AutomationResult::Fail("invalid_argument", "path_profile requires path geometry");
            TerrainRegion path;
            String error;
            if (!ParseRegion({{"region", found->second}}, path, t, error) || path._kind != ETerrainRegion::kPolyline)
                return AutomationResult::Fail("invalid_argument", error.empty() ? "path.type must equal path" : error);
            TerrainPathProfileResult profile;
            if (!AnalyzeTerrainPath(data, path, static_cast<f32>(ReadFloatMember(args, "sample_step_m", 1.0)), profile, &error))
                return AutomationResult::Fail(error.find("budget") != String::npos ? "budget_exceeded" : "invalid_argument", error);
            AutomationArray points;
            for (const auto &point : profile._samples)
                points.push_back(Vec3(point + t));
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"profile", AutomationValue(std::move(points))},
                {"sample_count", AutomationValue(static_cast<u64>(profile._samples.size()))},
                {"sample_step_m", AutomationValue(profile._sample_step_m)}, {"max_grade", AutomationValue(profile._max_grade)},
                {"max_grade_deg", AutomationValue(profile._max_grade_deg)},
                {"approximation", AutomationValue("canonical centerline includes controls/endpoints; "
                    "maximum adjacent |dy|/horizontal distance; sampled, not mean grade")}}));
        }
        if (kind == "sample" || kind == "mask")
        {
            const TerrainMask *chosen_mask = nullptr;
            if (kind == "mask")
            {
                const auto text = ReadStringMember(args, "mask_guid");
                if (text.empty() || !(chosen_mask = FindTerrainMask(data, Guid(text))))
                    return AutomationResult::Fail("invalid_argument", "mask query requires an existing stable mask_guid");
            }
            const auto it = args.find("points");
            if (it == args.end() || !it->second.IsArray() || it->second.AsArray().empty())
                return AutomationResult::Fail("invalid_argument", "points must contain1..4096 XZ objects");
            if (it->second.AsArray().size() > kMaxSamples)
                return AutomationResult::Fail("budget_exceeded", "points exceeds4096; split query into smaller requests");
            AutomationArray samples;
            bool partial = false;
            for (const auto &point : it->second.AsArray())
            {
                if (!point.IsObject())
                    return AutomationResult::Fail("invalid_argument", "each point must be an XZ object");
                const auto &object = point.AsObject();
                const f64 x = ReadFloatMember(object, "x", std::numeric_limits<f64>::quiet_NaN());
                const f64 z = ReadFloatMember(object, "z", std::numeric_limits<f64>::quiet_NaN());
                if (!std::isfinite(x) || !std::isfinite(z))
                    return AutomationResult::Fail("invalid_argument", "point coordinates must be finite");
                TerrainSample sample;
                String error;
                AutomationValue value;
                if (SampleSurface(data, {static_cast<f32>(x - t.x), static_cast<f32>(z - t.z)}, sample, &error))
                    value = SampleValue(data, sample, t);
                else
                {
                    partial = true;
                    value = AutomationValue(AutomationObject{{"valid", AutomationValue(false)}, {"status", AutomationValue("out_of_bounds")},
                        {"reason", AutomationValue(error)}});
                }
                if (chosen_mask && ReadBoolMember(value.AsObject(), "valid"))
                {
                    u8 mask_value = 0u;
                    if (!SampleTerrainMask(data, chosen_mask->_guid, {static_cast<f32>(x - t.x), static_cast<f32>(z - t.z)}, mask_value, &error))
                        return AutomationResult::Fail("invalid_argument", error);
                    value.SetMember("mask_guid", AutomationValue(chosen_mask->_guid.ToString()));
                    value.SetMember("mask_value", AutomationValue(mask_value));
                }
                value.SetMember("x", AutomationValue(x));
                value.SetMember("z", AutomationValue(z));
                samples.push_back(std::move(value));
            }
            return AutomationResult::Ok(AutomationValue(AutomationObject{
                {"samples", AutomationValue(std::move(samples))}, {"partial", AutomationValue(partial)}}));
        }
        if (kind == "raycast")
        {
            Math::Vector3f origin{}, direction{};
            for (const char *name : {"origin", "direction"})
            {
                const auto it = args.find(name);
                if (it == args.end() || !it->second.IsObject())
                    return AutomationResult::Fail("invalid_argument", std::format("{} XYZ object is required", name));
                const auto &object = it->second.AsObject();
                const f64 x = ReadFloatMember(object, "x", std::numeric_limits<f64>::quiet_NaN());
                const f64 y = ReadFloatMember(object, "y", std::numeric_limits<f64>::quiet_NaN());
                const f64 z = ReadFloatMember(object, "z", std::numeric_limits<f64>::quiet_NaN());
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
                    return AutomationResult::Fail("invalid_argument", "ray vector components must be finite");
                (StringView(name) == "origin" ? origin : direction) = {static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)};
            }
            if (direction.x == 0.0f && direction.y == 0.0f && direction.z == 0.0f)
                return AutomationResult::Fail("invalid_argument", "ray direction must be nonzero");
            TerrainHit hit;
            String error;
            const bool found = RaycastTerrain(data, Ray(origin - t, direction), static_cast<f32>(ReadFloatMember(args, "max_distance", 100000.0)), hit, &error);
            AutomationValue value = found ? SampleValue(data, hit._sample, t) : AutomationValue(AutomationObject{{"valid", AutomationValue(false)}});
            value.SetMember("hit", AutomationValue(found));
            value.SetMember("distance_m", found ? AutomationValue(hit._distance) : AutomationValue(nullptr));
            value.SetMember("visited_cells", AutomationValue(hit._visited_cells));
            if (!found)
                value.SetMember("reason", AutomationValue(error));
            return AutomationResult::Ok(std::move(value));
        }
        return AutomationResult::Fail("invalid_argument", "unknown terrain query kind");
    }

    AutomationResult Capture(const TerrainAsset &asset, const AutomationObject &args, Math::Vector3f t, u64 revision)
    {
        const auto &data = asset.GetData();
        const String kind = ReadStringMember(args, "kind");
        if (kind != "height" && kind != "slope" && kind != "weights" && kind != "dominant_layer" && kind != "mask")
            return AutomationResult::Fail("invalid_argument", "unknown terrain map kind");
        Region r;
        String error;
        if (!ReadRegion(data, args, t, r, error))
            return AutomationResult::Fail("invalid_argument", error);
        if (r.Empty())
            return AutomationResult::Fail("out_of_bounds", "capture region has no projected area on terrain");
        const i64 width_arg = ReadIntMember(args, "resolution_x", 128), height_arg = ReadIntMember(args, "resolution_z", 128);
        if (width_arg < 2 || height_arg < 2 || width_arg > 256 || height_arg > 256)
            return AutomationResult::Fail("budget_exceeded", "map dimensions must be2..256; split region instead of increasing resolution");
        const u32 width = static_cast<u32>(width_arg), height = static_cast<u32>(height_arg);
        i32 chosen_layer = -1;
        if (kind == "weights")
        {
            const String guid = ReadStringMember(args, "layer_guid");
            for (u32 index = 0u; index < data._layers.size(); ++index)
            {
                if (data._layers[index]._guid.ToString() == guid)
                    chosen_layer = static_cast<i32>(index);
            }
            if (chosen_layer < 0)
                return AutomationResult::Fail("invalid_argument", "weights map requires an active layer_guid");
        }
        const TerrainMask *chosen_mask = nullptr;
        if (kind == "mask")
        {
            const auto text = ReadStringMember(args, "mask_guid");
            if (text.empty() || !(chosen_mask = FindTerrainMask(data, Guid(text))))
                return AutomationResult::Fail("invalid_argument", "mask map requires an existing stable mask_guid");
        }
        Vector<TerrainSample> samples(static_cast<size_t>(width) * height);
        Vector<u8> mask_values(chosen_mask ? samples.size() : 0u);
        f32 min_value = std::numeric_limits<f32>::max(), max_value = std::numeric_limits<f32>::lowest();
        for (u32 z = 0u; z < height; ++z)
        {
            for (u32 x = 0u; x < width; ++x)
            {
                auto &sample = samples[static_cast<size_t>(z) * width + x];
                const Math::Vector2f point{r._min_x + (r._max_x - r._min_x) * x / (width - 1u),
                    r._min_z + (r._max_z - r._min_z) * z / (height - 1u)};
                if (!SampleSurface(data, point, sample, &error))
                    return AutomationResult::Fail("invalid_argument", error);
                const size_t pixel_index = static_cast<size_t>(z) * width + x;
                if (chosen_mask && !SampleTerrainMask(data, chosen_mask->_guid, point, mask_values[pixel_index], &error))
                    return AutomationResult::Fail("invalid_argument", error);
                const f32 value = kind == "height" ? sample._position.y + t.y : kind == "slope" ? sample._slope_deg :
                    kind == "weights" ? sample._weights[chosen_layer] : chosen_mask ? mask_values[pixel_index] / 255.0f : 0.0f;
                min_value = std::min(min_value, value);
                max_value = std::max(max_value, value);
            }
        }
        const f32 color_min = kind == "height" ? min_value : 0.0f;
        const f32 color_max = kind == "height" ? max_value : kind == "slope" ? 90.0f : 1.0f;
        Vector<u8> pixels(static_cast<size_t>(width) * height * 4u);
        for (size_t index = 0u; index < samples.size(); ++index)
        {
            const auto &sample = samples[index];
            std::array<u8, 3> color{};
            if (kind == "dominant_layer")
            {
                for (u32 layer = 0u; layer < data._layers.size(); ++layer)
                {
                    if (data._layers[layer]._guid == sample._dominant_layer)
                        color = kLayerColors[layer];
                }
            }
            else
            {
                const f32 value = kind == "height" ? sample._position.y + t.y : kind == "slope" ? sample._slope_deg :
                    chosen_mask ? mask_values[index] / 255.0f : sample._weights[chosen_layer];
                const f32 normalized = color_max > color_min ? std::clamp((value - color_min) / (color_max - color_min), 0.0f, 1.0f) : 0.5f;
                const u8 gray = static_cast<u8>(std::lround(normalized * 255.0f));
                color = {gray, gray, gray};
            }
            for (u32 channel = 0u; channel < 3u; ++channel)
                pixels[index * 4u + channel] = color[channel];
            pixels[index * 4u + 3u] = 255u;
        }
        // Controlled project Automation-root convention; no caller path and no overwrite of existing artifacts.
        const auto *resources = AssetSystem::TryGet();
        if (!resources || !resources->Storage().FindMount(EAssetDomain::kProject) || resources->Storage().ProjectRoot().empty())
            return AutomationResult::Fail("project_not_open", "a project must be open to retain terrain capture artifacts");
        std::error_code ec;
        const auto project_root = std::filesystem::weakly_canonical(resources->Storage().ProjectRoot(), ec);
        if (ec)
            return AutomationResult::Fail("path_not_allowed", "project canonical root could not be resolved");
        const auto root = std::filesystem::weakly_canonical(project_root / "Saved" / "Automation" / "TerrainCapture", ec);
        if (ec || !Within(project_root, root))
            return AutomationResult::Fail("path_not_allowed", "terrain artifact root escaped project canonical root");
        std::filesystem::create_directories(root, ec);
        if (ec)
            return AutomationResult::Fail("content_write_failed", "could not create controlled terrain artifact root");
        const auto directory = root / ("capture_" + Guid::Generate().ToString());
        if (!Within(root, std::filesystem::weakly_canonical(directory, ec)) || ec || !std::filesystem::create_directory(directory, ec) || ec)
            return AutomationResult::Fail("path_not_allowed", "could not reserve unique controlled terrain artifact directory");
        const auto image_path = directory / "map.png";
        Render::ImageCaptureCpuImage image;
        image._format = EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB;
        image._width = width;
        image._height = height;
        Render::ImageCaptureCpuSubresource sub;
        sub._data = pixels.data();
        sub._data_size = pixels.size();
        sub._row_pitch = width * 4u;
        sub._slice_pitch = width * height * 4u;
        sub._width = width;
        sub._height = height;
        image._sub_resources.push_back(sub);
        Render::PngCaptureEncoder encoder(false);
        if (!encoder.Encode(image, image_path.wstring(), error))
            return AutomationResult::Fail("content_write_failed", error);
        std::ifstream stream(image_path, std::ios::binary | std::ios::ate);
        const auto byte_count = stream ? stream.tellg() : std::streampos(-1);
        if (byte_count < 0 || byte_count > 1024 * 1024)
            return AutomationResult::Fail("artifact_too_large", "terrain PNG exceeds bounded1MiB transport");
        Vector<u8> bytes(static_cast<size_t>(byte_count));
        stream.seekg(0);
        if (!stream.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
            return AutomationResult::Fail("content_write_failed", "could not read encoded terrain map");
        AutomationArray legend;
        for (u32 layer = 0u; layer < data._layers.size(); ++layer)
            legend.emplace_back(AutomationObject{{"layer_guid", AutomationValue(data._layers[layer]._guid.ToString())},
                {"name", AutomationValue(data._layers[layer]._name)}, {"channel", AutomationValue(layer)},
                {"color_rgb", AutomationValue(AutomationArray{AutomationValue(kLayerColors[layer][0]),
                    AutomationValue(kLayerColors[layer][1]), AutomationValue(kLayerColors[layer][2])})}});
        AutomationObject metadata{{"kind", AutomationValue(kind)}, {"column_axis", AutomationValue("+X")}, {"row_axis", AutomationValue("+Z")},
            {"region", RegionValue(r, t)}, {"region_local", RegionValue(r)}, {"resolution", Vec2(width, height)},
            {"pixel_origin_local", Vec2(r._min_x, r._min_z)},
            {"pixel_step_m", Vec2((r._max_x - r._min_x) / (width - 1u), (r._max_z - r._min_z) / (height - 1u))},
            {"units", AutomationValue(kind == "height" ? "meters" : kind == "slope" ? "degrees" :
                kind == "weights" ? "normalized_weight" : kind == "mask" ? "normalized_mask" : "layer_guid")},
            {"data_min", AutomationValue(min_value)}, {"data_max", AutomationValue(max_value)}, {"color_min", AutomationValue(color_min)},
            {"color_max", AutomationValue(color_max)}, {"no_data", AutomationValue("transparent alpha0; clipped rectangle contains no no-data pixels")},
            {"color_mapping", AutomationValue(kind == "dominant_layer" ? "categorical RGB legend" : "linear display-byte grayscale0..255; constant range=128")},
            {"layer_legend", AutomationValue(std::move(legend))},
            {"approximation", AutomationValue("endpoint pixel samples;8-bit visualization is not numeric validation")}};
        if (chosen_mask)
            metadata.emplace("mask_guid", AutomationValue(chosen_mask->_guid.ToString()));
        if (chosen_layer >= 0)
            metadata.emplace("layer_guid", AutomationValue(data._layers[chosen_layer]._guid.ToString()));
        const String image_hash = std::format("{:016x}", TerrainPayloadHash(bytes));
        metadata.emplace("image_hash", AutomationValue(image_hash));
        metadata.emplace("revision", AutomationValue(std::to_string(revision)));
        metadata.emplace("content_hash", AutomationValue(std::format("{:016x}", TerrainContentHash(data))));
        std::ofstream manifest(directory / "metadata.json", std::ios::binary);
        const String json = AutomationJson::Write(AutomationValue(metadata));
        if (!manifest || !manifest.write(json.data(), static_cast<std::streamsize>(json.size())))
            return AutomationResult::Fail("content_write_failed", "could not save terrain map numeric metadata");
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"image_path", AutomationValue(PathUtils::ToUtf8(image_path))},
            {"artifact_uri", AutomationValue(PathUtils::ToUtf8(image_path))},
            {"metadata_path", AutomationValue(PathUtils::ToUtf8(directory / "metadata.json"))},
            {"image_hash", AutomationValue(image_hash)}, {"mime_type", AutomationValue("image/png")}, {"image_base64", AutomationValue(EncodeBase64(bytes))},
            {"metadata", AutomationValue(std::move(metadata))}}));
    }
    AutomationResult Validate(const TerrainAsset &asset, const AutomationObject &args, Math::Vector3f translation)
    {
        const auto &data = asset.GetData();
        AutomationArray requested;
        if (const auto it = args.find("checks"); it != args.end())
            requested = it->second.AsArray();
        else
            requested = {AutomationValue("data_valid"), AutomationValue("finite_heights"),
                AutomationValue("weight_sum"), AutomationValue("masks_valid"), AutomationValue("recipe_consistency")};
        if (requested.empty() || requested.size() > 32u)
            return AutomationResult::Fail("budget_exceeded", "checks must contain1..32 entries");
        AutomationArray checks;
        bool passed = true;
        for (const auto &request : requested)
        {
            const String check = request.AsString();
            AutomationObject result{{"check", AutomationValue(check)}};
            bool valid = true;
            String error;
            if (check == "data_valid")
                valid = ValidateTerrainData(data, &error);
            else if (check == "finite_heights")
            {
                u64 invalid = 0u;
                for (const f32 height : data._heights)
                {
                    if (!std::isfinite(height))
                        ++invalid;
                }
                valid = invalid == 0u;
                result.emplace("measured", AutomationValue(invalid));
                result.emplace("limit", AutomationValue(0u));
            }
            else if (check == "masks_valid")
            {
                valid = ValidateTerrainData(data, &error);
                result.emplace("measured", AutomationValue(static_cast<u32>(data._masks.size())));
                result.emplace("limit", AutomationValue(8u));
            }
            else if (check == "weight_sum")
            {
                u64 invalid = 0u;
                for (size_t index = 0u; index < data._weights.size(); index += 4u)
                {
                    u32 sum = 0u;
                    bool unused_zero = true;
                    for (u32 layer = 0u; layer < 4u; ++layer)
                    {
                        if (layer < data._layers.size())
                            sum += data._weights[index + layer];
                        else
                            unused_zero &= data._weights[index + layer] == 0u;
                    }
                    if (sum != 255u || !unused_zero)
                        ++invalid;
                }
                valid = invalid == 0u;
                result.emplace("measured", AutomationValue(invalid));
                result.emplace("limit", AutomationValue(0u));
            }
            else if (check == "recipe_consistency")
            {
                if (!asset.GetRecipe())
                    error = "no authoring recipe; baked data remains authoritative";
                else
                {
                    TerrainRecipeV1 recipe;
                    valid = ExportTerrainRecipeV1(*asset.GetRecipe(), recipe, &error) &&
                        recipe._baked_content_hash == TerrainContentHash(data);
                    if (valid)
                    {
                        TerrainData replayed;
                        TerrainEditResult replay_result;
                        TerrainEditBudget read_budget;
                        // This validates historical baked data only; it has no commit/publication capability.
                        read_budget._allow_protected = true;
                        valid = ReplayTerrainRecipe(recipe, replayed, replay_result, &error, read_budget) &&
                            TerrainContentHash(replayed) == TerrainContentHash(data);
                    }
                    if (!valid && error.empty())
                        error = "recipe baked hash or replay differs from current content";
                }
            }
            else if (check == "footprint_max_slope")
            {
                auto stats = Footprint(data, args, translation);
                if (!stats._success)
                    return stats;
                const auto &object = stats._data.AsObject();
                const bool has_samples = ReadBoolMember(object, "valid");
                const f64 measured = ReadFloatMember(object, "max_slope_deg"), limit = ReadFloatMember(args, "max_slope_deg", 5.0);
                valid = has_samples && measured <= limit;
                result.emplace("measured", has_samples ? AutomationValue(measured) : AutomationValue(nullptr));
                result.emplace("limit", AutomationValue(limit));
                result.emplace("sample_count", object.at("triangle_count"));
                result.emplace("approximation", object.at("approximation"));
                if (!has_samples)
                    error = "region has no samples";
            }
            else
                continue; // Instance-derived checks are appended from actual render/physics state by the owning service.
            passed &= valid;
            result.emplace("status", AutomationValue(valid ? "pass" : "fail"));
            result.emplace("reason", AutomationValue(error));
            checks.emplace_back(std::move(result));
        }
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"checks", AutomationValue(std::move(checks))}, {"passed", AutomationValue(passed)}}));
    }
}
