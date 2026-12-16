#include "Render/Terrain/TerrainRenderStatus.h"
#include "Automation/AutomationTerrainService.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationTerrainAnalysis.h"
#include "Automation/AutomationReadModel.h"
#include "Terrain/TerrainEditSession.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Framework/Common/AssetSystem.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/TerrainComponents.h"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <format>
#include <stdexcept>

namespace Ailu::Editor
{
    namespace
    {
        using Type = EAutomationValueType;
        String Hex(u64 value) { return std::format("{:016x}", value); }
        AutomationValue Text(u64 value) { return AutomationValue(std::to_string(value)); }
        const AutomationValue *Member(const AutomationObject &object, const char *name)
        {
            auto it = object.find(name);
            return it == object.end() ? nullptr : &it->second;
        }
        bool ReadGuid(const String &text, Guid &guid)
        {
            if (text.size() != 36u)
                return false;
            for (size_t i = 0u; i < text.size(); ++i)
            {
                if (i == 8u || i == 13u || i == 18u || i == 23u)
                {
                    if (text[i] != '-')
                        return false;
                }
                else if (!std::isxdigit(static_cast<unsigned char>(text[i])))
                    return false;
            }
            guid = Guid(text);
            return guid.IsValid() && !guid.IsEmpty();
        }
        AutomationResult Failure(const String &code, const String &message, const String &path = {}, u64 revision = 0u)
        {
            auto error = AutomationError::Make(code, message);
            if (!path.empty())
                error._details.emplace("path", AutomationValue(path));
            if (revision)
                error._details.emplace("current_revision", Text(revision));
            return AutomationResult::Fail(std::move(error));
        }
        bool ReadU64(const AutomationObject &arguments, const char *key, u64 &value, int base = 10)
        {
            const auto *member = Member(arguments, key);
            if (!member || !member->IsString())
                return false;
            const auto text = member->AsString();
            if (text.empty() || (base == 16 && text.size() != 16u))
                return false;
            const auto [end, code] = std::from_chars(text.data(), text.data() + text.size(), value, base);
            return code == std::errc{} && end == text.data() + text.size();
        }
        AutomationParamDesc Field(const char *name, const char *description, Type type, bool required = false)
        {
            AutomationParamDesc field;
            field._name = name;
            field._description = description;
            field._type = type;
            field._required = required;
            field._strict = true;
            return field;
        }
        AutomationParamDesc Number(const char *name, const char *description, f64 minimum, f64 maximum, bool required = false, bool integer = false)
        {
            auto field = Field(name, description, integer ? Type::kInteger : Type::kFloat, required);
            field.SetRange(minimum, maximum);
            return field;
        }
        AutomationParamDesc Enum(const char *name, const char *description, Vector<String> values, bool required = false)
        {
            auto field = Field(name, description, Type::kEnum, required);
            field._enum_values = std::move(values);
            return field;
        }
        void Strict(AutomationParamDesc &field)
        {
            field._strict = true;
            for (auto &child : field._fields)
                Strict(child);
        }
        AutomationParamDesc OutputArray(const char *name, const char *description, Type item_type, u32 maximum, u32 minimum = 0u)
        {
            auto field = Field(name, description, item_type);
            field._is_array = true;
            field._min_items = minimum;
            field._max_items = maximum;
            return field;
        }
        AutomationParamDesc OutputTuple(const char *name, const char *description, u32 size, bool integer = false)
        {
            return OutputArray(name, description, integer ? Type::kInteger : Type::kFloat, size, size);
        }
        AutomationParamDesc OutputRectangle(const char *name)
        {
            auto field = Field(name, "Projected XZ bounds in requested coordinate space, meters.", Type::kObject);
            for (const auto *axis : {"min_x", "min_z", "max_x", "max_z"})
                field._fields.push_back(Field(axis, "Coordinate meters.", Type::kFloat));
            return field;
        }
        AutomationParamDesc OutputOwner(const char *name)
        {
            auto field = Field(name, "Independent owner observation; no cross-owner readiness implication.", Type::kObject, true);
            field._fields = {Enum("state", "Actual observed readiness.", {"not_required", "pending", "ready", "failed", "stale", "unsupported"}, true),
                Field("reason", "Failure or pending reason.", Type::kString)};
            for (const auto *key : {"instance_epoch", "applied_epoch", "observed_revision", "ready_revision", "uploaded_revision",
                                   "recorded_revision", "applied_revision", "frame_index"})
                field._fields.push_back(Field(key, "Owner-local decimal u64 string.", Type::kString));
            return field;
        }
        AutomationParamDesc OutputAffected()
        {
            auto field = Field("affected_instances", "Complete active-scene count with bounded identity list.", Type::kObject);
            auto ids = OutputArray("identities", "First 128 persistent identities, bounded summary of complete count.", Type::kObject, 128u);
            ids._fields = {Field("scene_guid", "Persistent scene GUID.", Type::kGuid), Field("entity_guid", "Persistent entity GUID.", Type::kGuid)};
            field._fields = {Field("count", "Complete active-scene count decimal u64 string.", Type::kString), ids,
                Field("identity_limit", "Enumeration limit.", Type::kInteger), Field("scope", "Count scope and shared asset publication effect.",
                    Type::kString)};
            return field;
        }
        Vector<AutomationParamDesc> OutputSample()
        {
            auto weights = OutputArray("layer_weights", "Stable-GUID normalized active weights.", Type::kObject, 4u);
            weights._fields = {Field("layer_guid", "Layer GUID.", Type::kGuid), Number("weight", "Normalized weight.", 0, 1)};
            auto masks = OutputArray("masks", "Semantic UNorm8 nearest-cell values from this immutable snapshot.", Type::kObject, 8u);
            masks._fields = {Field("mask_guid", "Stable semantic mask GUID.", Type::kGuid), Number("value", "UNorm8 byte.", 0, 255, false, true),
                Number("normalized", "Byte/255.", 0, 1), Field("protected", "Explicit editing protection.", Type::kBool)};
            return {masks, Field("mask_guid", "Chosen semantic mask GUID for kind=mask.", Type::kGuid),
                Number("mask_value", "Chosen UNorm8 byte for kind=mask.", 0, 255, false, true),
                Field("valid", "Whether this sample is valid.", Type::kBool), Enum("status", "Per-point outcome.", {"valid", "out_of_bounds"}),
                Field("reason", "Invalid sample reason.", Type::kString), Field("x", "Requested X meters.", Type::kFloat),
                Field("z", "Requested Z meters.", Type::kFloat), Field("height", "Height meters in requested space.", Type::kFloat),
                OutputTuple("position", "XYZ meters in requested space.", 3u), OutputTuple("normal", "Geometric XYZ unit normal.", 3u),
                Number("slope_deg", "Geometric slope degrees.", 0, 90), Field("dominant_layer", "Stable layer GUID.", Type::kGuid), weights};
        }
        void AddOutputSchema(AutomationSchema &schema, const String &method)
        {
            auto derived = Field("derived_data", "Render and collision status remain separate from CPU commit/save.", Type::kObject, true);
            derived._fields = {OutputOwner("render"), OutputOwner("collision"), Field("scope", "Observation scope.", Type::kString),
                Field("scene_guid", "Persistent scene GUID.", Type::kGuid), Field("entity_guid", "Persistent entity GUID.", Type::kGuid),
                Field("scene_lifetime", "Runtime scene lifetime decimal u64 string.", Type::kString), Field("epoch_contract",
                    "Owner epoch contract.", Type::kString)};
            schema._params = {Field("asset_guid", "Stable asset identity.", Type::kGuid, true),
                Field("revision", "Process-local registry snapshot revision, decimal u64 string.", Type::kString, true),
                Field("editing_revision", "AssetEditor revision for existing asset.save.", Type::kInteger, true),
                Field("content_hash", "Persistent baked hash16 hex.", Type::kString, true), derived,
                Enum("persistence", "Durable persistence independent from CPU publication.", {"dirty", "saved"}, true)};
            auto add = [&](AutomationParamDesc field) { schema._params.push_back(std::move(field)); };
            if (method == "terrain.describe")
            {
                for (const auto *key : {"asset_path", "type", "kind", "coordinate_contract", "recipe_hash", "base_hash"})
                    add(Field(key, "Asset URI, type, axes/units contract or persistent hash as named.", Type::kString));
                for (const auto *key : {"recipe_record_count", "recipe_dab_count", "recipe_estimated_bytes"})
                    add(Field(key, "Versioned Recipe record, dab or retained byte count; decimal string.", Type::kString));
                add(Field("recipe_version", "In-memory grouped Recipe schema version, zero when absent.", Type::kInteger));
                add(Field("checkpoint_available", "True when the current bounded Recipe can be explicitly rebased.", Type::kBool));
                add(OutputTuple("size", "Physical XZ meters.", 2u));
                add(OutputTuple("height_resolution", "Endpoint-inclusive samples.", 2u, true));
                add(OutputTuple("weight_resolution", "Cell-centered texels.", 2u, true));
                  add(Field("recipe_owned", "Persisted Terrain authoring history exists.", Type::kBool));
                auto binding = Field("instance_binding", "Use existing scene.add_component and scene.set_property/transaction; no Terrain-specific entity API.",
                                     Type::kObject, true);
                binding._fields = {Enum("component_type", "Stable component descriptor.", {"Ailu.ECS.TerrainComponent"}, true),
                    Enum("asset_property", "GUID property exposed by that component descriptor.", {"_terrain_guid"}, true)};
                add(binding);
                auto layers = OutputArray("layers", "Stable active material layers.", Type::kObject, 4u, 1u);
                layers._fields = {Field("guid", "Stable layer GUID.", Type::kGuid), Field("name", "Layer label.", Type::kString),
                    Field("channel", "Weight channel 0..3.", Type::kInteger), Field("albedo_guid", "Texture GUID or empty.", Type::kString),
                    Field("normal_guid", "Texture GUID or empty.", Type::kString), Field("mask_guid", "Texture GUID or empty.", Type::kString)};
                add(layers);
                add(OutputAffected());
                auto limits = Field("limits", "Published request and Undo bounds.", Type::kObject);
                limits._fields = {Field("batch_operations", "Maximum operations per request.", Type::kInteger),
                    Field("query_samples", "Maximum explicit points/statistics grid samples.", Type::kInteger),
                    Field("flat_cells", "Maximum connected-component coarse cells.", Type::kInteger),
                    Field("flat_probe_samples", "Maximum five probes per coarse cell.", Type::kInteger),
                    Field("map_resolution_max", "Maximum map axis.", Type::kInteger),
                    Field("history_bytes", "Default Undo budget, decimal bytes; overflow rejects.", Type::kString)};
                add(limits);
                add(OutputArray("supported_operations", "Supported deterministic CPU operations.", Type::kString, 11u, 11u));
                auto masks = OutputArray("masks", "Cell-centered UNorm8 semantic maps; any nonzero protected cell guards writes.", Type::kObject, 8u);
                masks._fields = {Field("guid", "Stable mask GUID.", Type::kGuid), Field("name", "Stable semantic label.", Type::kString),
                    Field("protected", "Explicit editing protection, independent of name.", Type::kBool),
                    OutputTuple("resolution", "Shared weight-map cell resolution.", 2u, true),
                    Field("nonzero_cells", "Number of nonzero cells, decimal u64 string.", Type::kString)};
                add(masks);
                auto bounds = Field("bounds", "Full-resolution local or translated world bounds.", Type::kObject);
                bounds._fields = {OutputTuple("min", "XYZ minimum meters.", 3u), OutputTuple("max", "XYZ maximum meters.", 3u),
                    Enum("space", "Bounds space.", {"local", "world"})};
                add(bounds);
                add(OutputArray("warnings", "Bounded warning descriptions.", Type::kString, 128u));
            }
            else if (method == "terrain.preview" || method == "terrain.apply")
            {
                add(Enum("status", "Actual authoring outcome.", {"preview", "committed", "no_change"}, true));
                for (const auto *key : {"candidate_hash", "changed_samples", "changed_weight_texels", "changed_mask_texels"})
                    add(Field(key, "Candidate hash16 hex or exact change count decimal u64 string, as named.", Type::kString));
                auto dirty = Field("dirty_tiles", "Complete dirty tile list bounded by max2049 axis samples.", Type::kObject);
                dirty._fields = {Field("count", "Dirty logical tile count.", Type::kInteger),
                    OutputArray("ids", "Each item is two uint32 values [tile_x,tile_z].", Type::kArray, 256u)};
                add(dirty);
                add(OutputAffected());
                for (const auto *key : {"before_stats", "after_stats"})
                {
                    auto stats = Field(key, "Exact terrain-local source height extrema.", Type::kObject);
                    stats._fields = {Field("min_height", "Minimum meters.", Type::kFloat), Field("max_height", "Maximum meters.", Type::kFloat)};
                    add(stats);
                }
                add(Field("mask_metadata_changed", "Stable mask metadata changed, independent of byte-change count.", Type::kBool));
                add(Field("committed", "Whether a new CPU revision was committed.", Type::kBool, true));
                add(Field("undoable", "Whether the successful apply retained an Undo command.", Type::kBool));
                add(Field("saved", "Explicitly requested save completed.", Type::kBool, true));
                add(OutputArray("warnings", "Bounded warnings.", Type::kString, 128u));
                add(OutputArray("conflicts", "Bounded conflict descriptions.", Type::kString, 128u));
            }
            else if (method == "terrain.checkpoint")
            {
                add(Enum("status", "Explicit immutable-base checkpoint result.", {"checkpointed"}, true));
                add(Field("recipe_version", "Grouped Recipe schema version.", Type::kInteger, true));
                add(Field("recipe_record_count", "Records after the checkpoint; decimal string.", Type::kString, true));
                add(Field("recipe_dab_count", "Dabs after the checkpoint; decimal string.", Type::kString, true));
                add(Field("checkpoint_available", "Whether further records can be checkpointed.", Type::kBool, true));
            }
            else if (method == "terrain.query")
            {
                auto samples = OutputArray("samples", "One result per point, including out-of-bounds points.", Type::kObject, 4096u, 1u);
                samples._fields = OutputSample();
                add(samples);
                add(Field("partial", "At least one point was invalid/out of bounds.", Type::kBool));
                for (auto field : OutputSample())
                    add(std::move(field));
                add(Field("hit", "Ray hit within max_distance.", Type::kBool));
                add(Field("distance_m", "Distance number on hit; null on miss.", Type::kAny));
                for (const auto *key : {"sample_count", "total_candidates", "visited_cells", "cell_count", "triangle_count"})
                    add(Field(key, "Count as named.", Type::kInteger));
                for (const auto *key : {"sample_step_m", "area_m2", "covered_area_m2", "min_height", "max_height", "mean_height",
                                        "min_slope_deg", "max_slope_deg", "mean_slope_deg", "height_span_m", "max_grade", "max_grade_deg"})
                    add(Field(key, "Meters, square meters or degrees as named; only applicable query kinds return it.", Type::kFloat));
                auto profile = OutputArray("profile", "Ordered canonical XYZ surface centerline samples, controls/endpoints included.", Type::kArray, 4096u);
                add(profile);
                auto mask_overlap = OutputArray("mask_overlap", "Maximum byte over every source cell touched by closed footprint AABB.", Type::kObject, 8u);
                mask_overlap._fields = {Field("mask_guid", "Stable mask GUID.", Type::kGuid), Number("max_value", "UNorm8 maximum.", 0, 255, false, true),
                    Field("protected", "Explicit editing protection.", Type::kBool)};
                add(mask_overlap);
                add(OutputRectangle("region"));
                add(OutputTuple("grid_resolution", "Coarse grid columns/rows.", 2u));
                add(Field("limited", "max_results selected a subset; total_candidates reports complete count.", Type::kBool));
                add(Field("approximation", "Explicit lattice/coarse-result limitations.", Type::kString));
                auto coverage = OutputArray("layer_coverage", "Sampled normalized layer coverage.", Type::kObject, 4u);
                coverage._fields = {Field("layer_guid", "Stable layer GUID.", Type::kGuid), Number("ratio", "Normalized sampled mean.", 0, 1)};
                add(coverage);
                auto flat = OutputArray("results", "Four-connected coarse regions; not a footprint-fit guarantee.", Type::kObject, 128u);
                flat._fields = {Field("area_m2", "Projected connected area.", Type::kFloat), Field("cell_count", "Connected cells.", Type::kInteger),
                    Field("first_cell_index", "Stable tie-break cell index.", Type::kInteger), OutputRectangle("bounds"),
                    OutputTuple("centroid", "XZ meters, may lie outside region.", 2u), OutputTuple("representative_cell", "Usable cell center XZ meters.", 2u),
                    Field("min_height", "Sampled minimum meters.", Type::kFloat), Field("max_height", "Sampled maximum meters.", Type::kFloat),
                    Field("max_slope_deg", "Maximum sampled geometric slope.", Type::kFloat), Field("coarse_candidate", "Always true.", Type::kBool)};
                add(flat);
            }
            else if (method == "terrain.capture")
            {
                for (const auto *key : {"image_path", "artifact_uri", "metadata_path", "image_hash", "mime_type", "image_base64"})
                    add(Field(key, "Controlled bounded PNG transport/artifact identity; no source float array is returned.", Type::kString));
                auto metadata = Field("metadata", "Reproducible map orientation, mapping, numeric ranges and legends.", Type::kObject, true);
                metadata._fields = {Enum("kind", "Data channel.", {"height", "slope", "weights", "dominant_layer", "mask"}),
                    Enum("column_axis", "Column direction.", {"+X"}), Enum("row_axis", "Row direction.", {"+Z"}),
                    OutputRectangle("region"), OutputRectangle("region_local"), OutputTuple("resolution", "Columns/rows.", 2u),
                    OutputTuple("pixel_origin_local", "Pixel0,0 local XZ meters.", 2u), OutputTuple("pixel_step_m", "Column/row meters per pixel.", 2u),
                    Enum("units", "Original numeric units.", {"meters", "degrees", "normalized_weight", "normalized_mask", "layer_guid"})};
                for (const auto *key : {"data_min", "data_max", "color_min", "color_max"})
                    metadata._fields.push_back(Field(key, "Original numeric or display-mapping range.", Type::kFloat));
                for (const auto *key : {"no_data", "color_mapping", "approximation", "image_hash", "content_hash", "revision"})
                    metadata._fields.push_back(Field(key, "Sentinel, mapping/precision contract, hash16 or decimal revision as named.", Type::kString));
                metadata._fields.push_back(Field("layer_guid", "Chosen weight-map layer.", Type::kGuid));
                metadata._fields.push_back(Field("mask_guid", "Chosen semantic mask.", Type::kGuid));
                auto legend = OutputArray("layer_legend", "Stable layer categorical colors.", Type::kObject, 4u);
                legend._fields = {Field("layer_guid", "Layer GUID.", Type::kGuid), Field("name", "Layer label.", Type::kString),
                    Field("channel", "Weight channel.", Type::kInteger), OutputTuple("color_rgb", "Display RGB bytes.", 3u, true)};
                metadata._fields.push_back(legend);
                add(metadata);
            }
            else if (method == "terrain.validate")
            {
                auto checks = OutputArray("checks", "Requested checks with actual independent statuses.", Type::kObject, 32u, 1u);
                checks._fields = {Enum("check", "Validation check.", {"data_valid", "finite_heights", "weight_sum", "masks_valid", "recipe_consistency",
                    "footprint_max_slope", "render_ready", "terrain_collision_ready", "height_query_vs_collision", "instance_epoch"}, true),
                    Enum("status", "Actual result; pending/unsupported never imply pass.", {"pass", "fail", "pending", "unsupported", "not_required"}, true),
                    Field("measured", "Number, actual owner observation object, or null when unavailable.", Type::kAny),
                    Field("limit", "Numeric acceptance threshold when applicable.", Type::kFloat), Field("reason", "Outcome reason.", Type::kString),
                    Field("sample_step_m", "Sample lattice stride meters.", Type::kFloat), Field("sample_count", "Samples used.", Type::kInteger),
                    Field("approximation", "Numerical precision and footprint limitations.", Type::kString)};
                add(checks);
                add(Field("passed", "All requested checks passed; unavailable checks do not pass.", Type::kBool, true));
            }
        }
        AutomationParamDesc OperationsSchema()
        {
            auto operations = Field("operations", "Ordered M3 operations, 1..128 per batch; stable unique GUID IDs; split requests over budget.",
                Type::kObject);
            operations._is_array = true;
            operations._min_items = 1u;
            operations._max_items = 128u;
            auto region = TerrainAutomationAnalysis::RegionSchema();
            operations._fields = {Field("id", "Stable operation GUID.", Type::kGuid, true),
                Enum("op", "TerrainAuthoring operation.", {"set_height", "add_height", "flatten", "smooth", "noise", "stamp", "paint_layer",
                    "paint_by_rule", "carve_spline", "flatten_spline", "generate_mask"}, true),
                Number("algorithm_version", "M3 algorithm version.", 1, 1, false, true), Field("enabled", "Default true.", Type::kBool), region,
                Number("strength", "Blend strength [0,1].", 0, 1), Number("height", "Absolute target or AddHeight signed meters.", -10000, 10000),
                Number("smooth_radius", "Smoothing meters.", 0.001, 32768), Number("smooth_iterations", "Iterations.", 1, 32, false, true),
                Number("seed", "Unsigned deterministic seed.", 0, 4294967295.0, false, true), Number("amplitude", "Noise meters.", 0, 10000),
                Number("wavelength", "Noise wavelength meters.", 0.001, 65536), Number("octaves", "Noise octaves.", 1, 16, false, true),
                Number("lacunarity", "Frequency multiplier.", 1, 16), Number("persistence", "Amplitude multiplier.", 0, 1),
                Number("offset_x", "Noise X offset meters.", -1e7, 1e7), Number("offset_z", "Noise Z offset meters.", -1e7, 1e7),
                Field("layer_guid", "Stable paint target layer.", Type::kGuid), Field("reset_to_base", "Paint rules reset base layer.", Type::kBool),
                Number("depth", "CarveSpline nonnegative depth meters; used unless bed_height/profile supplied.", 0, 20000),
                Number("bed_height", "CarveSpline absolute target meters; only cuts, never raises.", -10000, 10000),
                Field("mask_guid", "Stable semantic mask GUID for generate_mask.", Type::kGuid),
                Field("mask_name", "Required for generate_mask; stable nonempty name for its GUID, max128 chars; names grant no protection.", Type::kString),
                Field("protected", "Explicit protection; default false. Unprotect requires override_protected and destructive_write.", Type::kBool),
                Number("mask_value", "UNorm8 target0..255,default255.", 0, 255, false, true),
                Enum("combine", "set lerps inside coverage; max unions; subtract removes coverage-weighted value.", {"set", "max", "subtract"})};
            auto profile = Number("profile", "One absolute elevation per region.points control point; exclusive with 3D points/height/bed_height.",
                -10000, 10000);
            profile._is_array = true;
            profile._min_items = 2u;
            profile._max_items = 256u;
            operations._fields.push_back(profile);
            auto rules = Field("rules", "Ordered paint rules; later rules have priority.", Type::kObject);
            rules._is_array = true;
            rules._min_items = 1u;
            rules._max_items = 32u;
            rules._fields = {Field("layer_guid", "Stable layer GUID.", Type::kGuid, true), Number("min_height", "Meters.", -10000, 10000),
                Number("max_height", "Meters.", -10000, 10000), Number("height_feather_m", "Meters.", 0, 20000),
                Number("min_slope_deg", "Degrees.", 0, 90), Number("max_slope_deg", "Degrees.", 0, 90), Number("slope_feather_deg", "Degrees.", 0, 90),
                Field("mask_include", "Optional semantic mask GUID; cells must be >=min_mask.", Type::kGuid),
                Field("mask_exclude", "Optional semantic mask GUID; cells must be <min_mask.", Type::kGuid),
                Number("min_mask", "UNorm8 threshold1..255,default1.", 1, 255, false, true)};
            operations._fields.push_back(rules);
            auto stamp = Field("stamp", "Immutable embedded stamp, max4096 samples, no IO.", Type::kObject);
            stamp._fields = {Number("resolution_x", "Columns.", 2, 64, true, true), Number("resolution_z", "Rows +Z.", 2, 64, true, true),
                Field("content_hash", "TerrainStampHash16 hex digits.", Type::kString, true),
                Number("center_x", "X meters.", -1e7, 1e7, true), Number("center_z", "Z meters.", -1e7, 1e7, true),
                Number("size_x", "X meters.", 0.001, 65536, true), Number("size_z", "Z meters.", 0.001, 65536, true),
                Number("rotation_degrees", "Degrees.", -36000, 36000), Number("height_scale", "Scale.", -10000, 10000),
                Number("height_offset", "Meters.", -10000, 10000), Enum("blend", "Stamp blend.", {"add", "replace"})};
            auto heights = Number("heights", "Row-major columns+X rows+Z meters.", -10000, 10000, true);
            heights._is_array = true;
            heights._min_items = 4u;
            heights._max_items = 4096u;
            stamp._fields.push_back(heights);
            operations._fields.push_back(stamp);
            return operations;
        }
        bool Require(const AutomationObject &object, std::initializer_list<const char *> keys, String &error)
        {
            for (const auto *key : keys)
            {
                if (!Member(object, key))
                {
                    error = String("missing required operation field: ") + key;
                    return false;
                }
            }
            return true;
        }
        bool ParseOperations(const AutomationValue &value, Vector<TerrainOperation> &operations, Vector3f translation, String &error, u32 &index)
        {
            static const Vector<String> s_names = {"set_height", "add_height", "flatten", "smooth", "noise", "stamp", "paint_layer", "paint_by_rule",
                "carve_spline", "flatten_spline", "generate_mask"};
            index = 0u;
            for (const auto &row : value.AsArray())
            {
                const auto &object = row.AsObject();
                TerrainOperation operation;
                if (!ReadGuid(ReadStringMember(object, "id"), operation._id))
                {
                    error = "id must be a nonempty valid GUID";
                    return false;
                }
                const auto op = ReadStringMember(object, "op");
                const auto kind = std::find(s_names.begin(), s_names.end(), op);
                if (kind == s_names.end())
                {
                    error = "unsupported operation";
                    return false;
                }
                for (const auto &[field, ignored] : object)
                {
                    (void)ignored;
                    const bool common = field == "id" || field == "op" || field == "algorithm_version" || field == "enabled" ||
                                        field == "region" || field == "strength";
                    const bool height_field = field == "height" && (op == "set_height" || op == "add_height" || op == "flatten" || op == "flatten_spline");
                    const bool smooth_field = (field == "smooth_radius" || field == "smooth_iterations") && op == "smooth";
                    const bool noise_field = (field == "seed" || field == "amplitude" || field == "wavelength" || field == "octaves" ||
                        field == "lacunarity" || field == "persistence" || field == "offset_x" || field == "offset_z") && op == "noise";
                    const bool paint_field = field == "layer_guid" && op == "paint_layer";
                    const bool rule_field = (field == "rules" || field == "reset_to_base") && op == "paint_by_rule";
                    const bool spline_field = (field == "profile" && (op == "carve_spline" || op == "flatten_spline")) ||
                        ((field == "depth" || field == "bed_height") && op == "carve_spline");
                    const bool mask_field = (field == "mask_guid" || field == "mask_name" || field == "protected" || field == "mask_value" ||
                        field == "combine") && op == "generate_mask";
                    if (!common && !height_field && !smooth_field && !noise_field && !paint_field && !rule_field && !spline_field && !mask_field &&
                        !(field == "stamp" && op == "stamp"))
                    {
                        error = "operation field '" + field + "' does not apply to op='" + op + "'";
                        return false;
                    }
                }
                operation._kind = static_cast<ETerrainOperation>(kind - s_names.begin());
                operation._enabled = ReadBoolMember(object, "enabled", true);
                operation._strength = static_cast<f32>(ReadFloatMember(object, "strength", 1));
                operation._height = static_cast<f32>(ReadFloatMember(object, "height"));
                if (op == "set_height" || op == "flatten" || op == "add_height")
                {
                    if (!Require(object, {"height"}, error))
                        return false;
                    if (op != "add_height")
                        operation._height -= translation.y;
                }
                if (!TerrainAutomationAnalysis::ParseRegion(object, operation._region, translation, error))
                    return false;
                if (op == "carve_spline" || op == "flatten_spline")
                {
                    if (operation._region._kind != ETerrainRegion::kPolyline)
                    {
                        error = "spline operations require region.type=path";
                        return false;
                    }
                    const auto &point_rows = Member(Member(object, "region")->AsObject(), "points")->AsArray();
                    const bool three_dimensional = point_rows.front().AsArray().size() == 3u;
                    if (std::any_of(point_rows.begin(), point_rows.end(), [&](const auto &point) {
                        return (point.AsArray().size() == 3u) != three_dimensional; }))
                    {
                        error = "path points must use one consistent2D or3D coordinate shape";
                        return false;
                    }
                    if (three_dimensional)
                    {
                        for (const auto &point : point_rows)
                            operation._profile.push_back(static_cast<f32>(point.AsArray()[1].AsFloat()) - translation.y);
                    }
                    if (const auto *profile = Member(object, "profile"))
                    {
                        if (three_dimensional)
                        {
                            error = "profile is exclusive with3D path points";
                            return false;
                        }
                        for (const auto &height : profile->AsArray())
                            operation._profile.push_back(static_cast<f32>(height.AsFloat()) - translation.y);
                    }
                    if ((!operation._profile.empty() && (Member(object, "height") || Member(object, "bed_height"))) ||
                        (Member(object, "depth") && (Member(object, "bed_height") || !operation._profile.empty())))
                    {
                        error = "choose one spline target: depth, constant height/bed_height, or profile";
                        return false;
                    }
                    if (op == "flatten_spline" && operation._profile.empty())
                    {
                        if (!Require(object, {"height"}, error))
                            return false;
                        operation._height -= translation.y;
                    }
                    operation._depth = static_cast<f32>(ReadFloatMember(object, "depth"));
                    operation._use_bed_height = Member(object, "bed_height") != nullptr || !operation._profile.empty();
                    if (Member(object, "bed_height"))
                        operation._height = static_cast<f32>(ReadFloatMember(object, "bed_height")) - translation.y;
                    if (op == "carve_spline" && !operation._use_bed_height && !Require(object, {"depth"}, error))
                        return false;
                }
                if (op == "generate_mask")
                {
                    if (!Require(object, {"mask_name"}, error))
                        return false;
                    if (!ReadGuid(ReadStringMember(object, "mask_guid"), operation._mask))
                    {
                        error = "generate_mask requires valid stable mask_guid";
                        return false;
                    }
                    operation._mask_name = ReadStringMember(object, "mask_name");
                    operation._mask_protected = ReadBoolMember(object, "protected");
                    operation._mask_value = static_cast<u8>(ReadIntMember(object, "mask_value", 255));
                    const auto combine = ReadStringMember(object, "combine", "set");
                    operation._mask_blend = combine == "max" ? ETerrainMaskBlend::kMax : combine == "subtract" ? ETerrainMaskBlend::kSubtract :
                        ETerrainMaskBlend::kSet;
                }
                operation._smooth_radius = static_cast<f32>(ReadFloatMember(object, "smooth_radius", 2));
                operation._smooth_iterations = static_cast<u32>(ReadIntMember(object, "smooth_iterations", 1));
                operation._seed = static_cast<u32>(ReadIntMember(object, "seed"));
                operation._amplitude = static_cast<f32>(ReadFloatMember(object, "amplitude", 1));
                operation._wavelength = static_cast<f32>(ReadFloatMember(object, "wavelength", 32));
                operation._octaves = static_cast<u32>(ReadIntMember(object, "octaves", 4));
                operation._lacunarity = static_cast<f32>(ReadFloatMember(object, "lacunarity", 2));
                operation._persistence = static_cast<f32>(ReadFloatMember(object, "persistence", 0.5));
                operation._noise_offset = {static_cast<f32>(ReadFloatMember(object, "offset_x")), static_cast<f32>(ReadFloatMember(object, "offset_z"))};
                operation._reset_to_base = ReadBoolMember(object, "reset_to_base");
                if (op == "paint_layer" && !ReadGuid(ReadStringMember(object, "layer_guid"), operation._layer))
                {
                    error = "paint_layer requires valid layer_guid";
                    return false;
                }
                if (op == "paint_by_rule")
                {
                    if (!Require(object, {"rules"}, error))
                        return false;
                    for (const auto &rule_value : Member(object, "rules")->AsArray())
                    {
                        const auto &rule_object = rule_value.AsObject();
                        TerrainPaintRule rule;
                        if (!ReadGuid(ReadStringMember(rule_object, "layer_guid"), rule._layer))
                        {
                            error = "rule layer_guid must be valid";
                            return false;
                        }
                        rule._min_height = static_cast<f32>(ReadFloatMember(rule_object, "min_height", -10000)) - translation.y;
                        rule._max_height = static_cast<f32>(ReadFloatMember(rule_object, "max_height", 10000)) - translation.y;
                        rule._height_feather = static_cast<f32>(ReadFloatMember(rule_object, "height_feather_m"));
                        rule._min_slope = static_cast<f32>(ReadFloatMember(rule_object, "min_slope_deg"));
                        rule._max_slope = static_cast<f32>(ReadFloatMember(rule_object, "max_slope_deg", 90));
                        rule._slope_feather = static_cast<f32>(ReadFloatMember(rule_object, "slope_feather_deg"));
                        for (const auto *key : {"mask_include", "mask_exclude"})
                        {
                            if (Member(rule_object, key) && !ReadGuid(ReadStringMember(rule_object, key), StringView(key) == "mask_include" ?
                                rule._mask_include : rule._mask_exclude))
                            {
                                error = "paint rule mask filters require valid stable GUIDs";
                                return false;
                            }
                        }
                        rule._min_mask = static_cast<u8>(ReadIntMember(rule_object, "min_mask", 1));
                        operation._rules.push_back(rule);
                    }
                }
                if (op == "stamp")
                {
                    if (!Require(object, {"stamp"}, error))
                        return false;
                    const auto &stamp = Member(object, "stamp")->AsObject();
                    auto &target = operation._stamp;
                    target._resolution = {static_cast<u32>(ReadIntMember(stamp, "resolution_x")), static_cast<u32>(ReadIntMember(stamp, "resolution_z"))};
                    for (const auto &height : Member(stamp, "heights")->AsArray())
                        target._heights.push_back(static_cast<f32>(height.AsFloat()));
                    if (!ReadU64(stamp, "content_hash", target._content_hash, 16))
                    {
                        error = "stamp.content_hash requires16 hex digits";
                        return false;
                    }
                    target._center = {static_cast<f32>(ReadFloatMember(stamp, "center_x")) - translation.x,
                                      static_cast<f32>(ReadFloatMember(stamp, "center_z")) - translation.z};
                    target._size = {static_cast<f32>(ReadFloatMember(stamp, "size_x")), static_cast<f32>(ReadFloatMember(stamp, "size_z"))};
                    target._rotation_degrees = static_cast<f32>(ReadFloatMember(stamp, "rotation_degrees"));
                    target._height_scale = static_cast<f32>(ReadFloatMember(stamp, "height_scale", 1));
                    target._height_offset = static_cast<f32>(ReadFloatMember(stamp, "height_offset")) - translation.y;
                    target._blend = ReadStringMember(stamp, "blend", "replace") == "add" ? ETerrainStampBlend::kAdd : ETerrainStampBlend::kReplace;
                    if (target._blend == ETerrainStampBlend::kAdd)
                        target._height_offset += translation.y;
                }
                operations.push_back(std::move(operation));
                ++index;
            }
            return true;
        }
        SceneManagement::Scene *ActiveScene()
        {
            try { return SceneManagement::SceneMgr::Get().ActiveScene(); }
            catch (const std::logic_error &) { return nullptr; }
        }
        bool CanEdit()
        {
            try
            {
                return !SceneManagement::SceneMgr::Get().IsPlaying() && !SceneManagement::SceneMgr::Get().IsSimulating();
            }
            catch (const std::logic_error &) { return true; }
        }
        struct Target
        {
            Guid _guid = Guid::EmptyGuid();
            Ref<const TerrainAsset> _snapshot;
            u64 _revision = 0u;
            SceneManagement::Scene *_scene = nullptr;
            ECS::Entity _entity = ECS::kInvalidEntity;
            Vector3f _translation = Vector3f(0);
        };
        AutomationResult Resolve(const AutomationObject &arguments, Target &target, bool require_asset = false, bool load_payload = true)
        {
            auto *resources = AssetSystem::TryGet();
            if (!resources || !resources->Database().IsOwnerThread())
                return Failure("unsupported_mode", "Terrain tools require the active asset owner thread");
            const bool has_instance = Member(arguments, "scene_guid") || Member(arguments, "entity_guid");
            const bool world = ReadStringMember(arguments, "coordinate_space", "local") == "world";
            if (has_instance || world)
            {
                Guid scene_guid, entity_guid;
                if (!ReadGuid(ReadStringMember(arguments, "scene_guid"), scene_guid) || !ReadGuid(ReadStringMember(arguments, "entity_guid"), entity_guid))
                    return Failure("invalid_argument", "Instance/world queries require explicit valid scene_guid and entity_guid");
                target._scene = ActiveScene();
                if (!target._scene || target._scene->AssetGuid() != scene_guid)
                    return Failure("scene_not_found", "scene_guid must identify the active scene; no implicit MainCamera scene");
                target._entity = target._scene->FindEntity(entity_guid);
                auto *component = target._scene->IsValidEntity(target._entity)
                    ? target._scene->GetRegister().GetComponent<ECS::TerrainComponent>(target._entity) : nullptr;
                if (!component)
                    return Failure("entity_not_found", "The full live entity has no TerrainComponent");
                target._guid = component->_terrain.GetGuid();
                String error;
                if (!ResolveTerrainTranslation(*target._scene, target._entity, target._translation, &error))
                    return Failure("invalid_transform", error);
            }
            if (Member(arguments, "asset_guid"))
            {
                Guid asset_guid;
                if (!ReadGuid(ReadStringMember(arguments, "asset_guid"), asset_guid))
                    return Failure("invalid_argument", "asset_guid must be a nonempty GUID", "asset_guid");
                if (!target._guid.IsEmpty() && target._guid != asset_guid)
                    return Failure("invalid_argument", "asset_guid differs from selected instance binding");
                target._guid = asset_guid;
            }
            else if (require_asset || target._guid.IsEmpty())
                return Failure("invalid_argument", "asset_guid is required for mutations; describe/query may instead select explicit scene/entity");
            const auto record = resources->Database().Find(target._guid);
            if (!record)
                return Failure("asset_not_found", "Terrain asset was not found");
            if (record->_type != TerrainAsset::StaticType())
                return Failure("invalid_asset_type", "Asset is not TerrainAsset");
            target._snapshot = load_payload ? resources->LoadSnapshot<TerrainAsset>(target._guid) : resources->GetHandle<TerrainAsset>(target._guid).Resolve();
            if (!target._snapshot)
                return Failure("dependency_missing", "Terrain snapshot could not be loaded");
            target._revision = resources->GetHandle<TerrainAsset>(target._guid).GetRevision();
            if (Member(arguments, "expected_revision"))
            {
                u64 expected = 0u;
                if (!ReadU64(arguments, "expected_revision", expected))
                    return Failure("invalid_argument", "expected_revision is a decimal u64 string", "expected_revision", target._revision);
                if (expected != target._revision)
                    return Failure("revision_conflict", "Registry snapshot revision changed; inspect before deciding to retry",
                        "expected_revision", target._revision);
            }
            return AutomationResult::Ok();
        }
        AutomationValue Affected(const Target &target)
        {
            AutomationArray instances;
            u64 count = 0u;
            auto *scene = ActiveScene();
            if (scene)
            {
                const auto &registry = scene->GetRegister();
                u64 index = 0u;
                for (const auto &component : registry.View<ECS::TerrainComponent>())
                {
                    const auto entity = registry.GetEntity<ECS::TerrainComponent>(index++);
                    if (component._terrain.GetGuid() != target._guid)
                        continue;
                    ++count;
                    if (instances.size() < 128u)
                        instances.emplace_back(AutomationObject{{"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                            {"entity_guid", AutomationValue(scene->GetEntityGuid(entity).ToString())}});
                }
            }
            return AutomationValue(AutomationObject{{"count", Text(count)}, {"identities", AutomationValue(std::move(instances))},
                {"identity_limit", AutomationValue(128u)}, {"scope", AutomationValue("active_scene; all consumers of asset observe publication")}});
        }
        AutomationValue Derived(const Target &target)
        {
            const auto *resources = AssetSystem::TryGet();
            const bool cpu = !resources || resources->IsCpuOnly();
            AutomationObject render{{"state", AutomationValue(cpu ? "unsupported" : "pending")}, {"reason",
                AutomationValue("no matching instance observation")}};
            AutomationObject collision = render;
            if (!target._scene)
                return AutomationValue(AutomationObject{{"render", AutomationValue(render)}, {"collision", AutomationValue(collision)},
                    {"scope", AutomationValue("asset alone has no instance identity; provide scene_guid/entity_guid")}});
            auto &registry = target._scene->GetRegister();
            const auto *component = registry.GetComponent<ECS::TerrainComponent>(target._entity);
            const bool enabled = target._scene->IsEntityEnabled(target._entity) && registry.IsComponentEnabled<ECS::TerrainComponent>(target._entity) &&
                                 !target._scene->IsEntityPendingDelete(target._entity);
            if (!enabled || !component->_visible)
                render = {{"state", AutomationValue("not_required")}};
            if (!enabled || !component->_enable_collision)
                collision = {{"state", AutomationValue("not_required")}};
            if (!cpu && enabled && component->_visible)
            {
                auto *renderer = Render::RenderPipeline::Get().GetRenderer();
                if (renderer)
                {
                    for (const auto &status : renderer->GetTerrainRuntimeStatuses())
                    {
                        if (status._scene_identity != target._scene->ID() || status._entity_identity != target._entity || status._asset_guid != target._guid)
                            continue;
                        const auto *tag = registry.GetComponent<ECS::TagComponent>(target._entity);
                        const bool current = status._asset_revision == target._revision && status._translation == target._translation &&
                            status._lod_error == component->_lod_error && status._cast_shadow == component->_cast_shadow &&
                            (!tag || status._layer_mask == tag->_layer_mask);
                        render = {{"state", AutomationValue(current ? TerrainDerivedStateName(status._state) : "pending")},
                            {"instance_epoch", Text(status._instance_epoch)}, {"observed_revision", Text(status._asset_revision)},
                            {"ready_revision", Text(status._ready_revision)}, {"uploaded_revision", Text(status._uploaded_revision)},
                            {"recorded_revision", Text(status._recorded_revision)}, {"frame_index", Text(status._frame_index)},
                            {"reason", AutomationValue(current ? status._error : "instance configuration or CPU revision changed")}};
                        break;
                    }
                }
            }
            if (enabled && component->_enable_collision)
            {
                if (auto *physics = registry.GetSystem<ECS::Physics3DSystem>())
                {
                    TerrainPhysicsStatus status;
                    if (physics->ReadTerrainStatus(target._entity, status) && status._scene_id == target._scene->ID() && status._asset_guid == target._guid)
                    {
                        const bool current = status._asset_revision == target._revision && status._translation == target._translation && status._active;
                        collision = {{"state", AutomationValue(current ? TerrainDerivedStateName(status._state) : "pending")},
                            {"instance_epoch", Text(status._instance_epoch)}, {"applied_epoch", Text(status._applied_epoch)},
                            {"observed_revision", Text(status._asset_revision)}, {"applied_revision", Text(status._applied_revision)},
                            {"reason", AutomationValue(current ? status._error : "instance configuration or CPU revision changed")}};
                    }
                }
            }
            return AutomationValue(AutomationObject{{"render", AutomationValue(render)}, {"collision", AutomationValue(collision)},
                {"scene_guid", AutomationValue(target._scene->AssetGuid().ToString())}, {"scene_lifetime", Text(target._scene->ID())},
                {"entity_guid", AutomationValue(target._scene->GetEntityGuid(target._entity).ToString())},
                {"epoch_contract", AutomationValue("render/physics epochs are independent owner observations, never a shared counter")}});
        }
        void Identity(AutomationObject &result, const Target &target)
        {
            const auto edit = AssetSystem::Get().Authoring().EditState(target._guid);
            result["asset_guid"] = AutomationValue(target._guid.ToString());
            result["revision"] = Text(target._revision);
            result["editing_revision"] = AutomationValue(edit._revision);
            result["content_hash"] = AutomationValue(Hex(TerrainContentHash(target._snapshot->GetData())));
            result["derived_data"] = Derived(target);
            result["persistence"] = AutomationValue(edit.IsDirty() ? "dirty" : "saved");
        }
        AutomationResult Describe(Target &target)
        {
            const auto &data = target._snapshot->GetData();
            Vector<u8> recipe_bytes;
            const bool has_recipe = target._snapshot->GetRecipe() != nullptr;
            String recipe_error;
            if (has_recipe && !SerializeTerrainRecipeSidecar(*target._snapshot->GetRecipe(), recipe_bytes, &recipe_error))
                return Failure("terrain_recipe_invalid", recipe_error);
            u64 recipe_dab_count = 0u;
            if (has_recipe)
            {
                for (const auto &record : target._snapshot->GetRecipe()->_records)
                {
                    if (record)
                        recipe_dab_count += record->_kind == TerrainRecipeRecord::EKind::kBrushStroke
                            ? record->_brush_stroke._samples.size() : record->_operations.size();
                }
            }
            const auto record = AssetSystem::Get().Database().Find(target._guid);
            AutomationArray layers;
            for (u32 index = 0u; index < data._layers.size(); ++index)
            {
                const auto &layer = data._layers[index];
                layers.emplace_back(AutomationObject{{"guid", AutomationValue(layer._guid.ToString())}, {"channel", AutomationValue(index)},
                    {"name", AutomationValue(layer._name)}, {"albedo_guid", AutomationValue(layer._albedo.ToString())},
                    {"normal_guid", AutomationValue(layer._normal.ToString())}, {"mask_guid", AutomationValue(layer._mask.ToString())}});
            }
            AutomationArray masks;
            for (const auto &mask : data._masks)
                masks.emplace_back(AutomationObject{{"guid", AutomationValue(mask._guid.ToString())}, {"name", AutomationValue(mask._name)},
                    {"protected", AutomationValue(mask._protected)}, {"resolution", AutomationValue(AutomationArray{
                        AutomationValue(data._weight_resolution.x), AutomationValue(data._weight_resolution.y)})},
                    {"nonzero_cells", Text(std::count_if(mask._values.begin(), mask._values.end(), [](u8 value) { return value != 0u; }))}});
            AutomationObject result{{"asset_path", AutomationValue(record->_uri)}, {"type", AutomationValue("Ailu.TerrainAsset")}, {"kind",
                AutomationValue("terrain")},
                {"size", ToAutomationValue(data._size)}, {"height_resolution", AutomationValue(AutomationArray{
                    AutomationValue(data._height_resolution.x), AutomationValue(data._height_resolution.y)})},
                {"weight_resolution", AutomationValue(AutomationArray{AutomationValue(data._weight_resolution.x), AutomationValue(data._weight_resolution.y)})},
                {"coordinate_contract", AutomationValue("local XZ meters,+Y up,minimum XZ corner; columns+X,rows+Z; h00-h11 triangles")},
                {"layers", AutomationValue(std::move(layers))}, {"affected_instances", Affected(target)},
                {"recipe_owned", AutomationValue(has_recipe)}, {"recipe_hash", AutomationValue(Hex(has_recipe ? TerrainPayloadHash(recipe_bytes) : 0u))},
                {"recipe_version", AutomationValue(has_recipe ? target._snapshot->GetRecipe()->_version : 0u)},
                {"recipe_record_count", Text(has_recipe ? target._snapshot->GetRecipe()->_records.size() : 0u)},
                {"recipe_dab_count", Text(recipe_dab_count)}, {"recipe_estimated_bytes", Text(recipe_bytes.size())},
                {"checkpoint_available", AutomationValue(has_recipe && !target._snapshot->GetRecipe()->_records.empty())},
                {"limits", AutomationValue(AutomationObject{{"batch_operations", AutomationValue(128u)}, {"query_samples", AutomationValue(4096u)},
                    {"map_resolution_max", AutomationValue(256u)}, {"history_bytes", Text(kTerrainHistoryBudgetBytes)}})},
                {"supported_operations", AutomationValue(AutomationArray{AutomationValue("set_height"), AutomationValue("add_height"),
                    AutomationValue("flatten"),
                    AutomationValue("smooth"), AutomationValue("noise"), AutomationValue("stamp"), AutomationValue("paint_layer"),
                        AutomationValue("paint_by_rule"), AutomationValue("carve_spline"), AutomationValue("flatten_spline"),
                        AutomationValue("generate_mask")})},
                {"masks", AutomationValue(std::move(masks))}, {"warnings", AutomationValue(AutomationArray{})}};
            result.emplace("instance_binding", AutomationValue(AutomationObject{{"component_type", AutomationValue("Ailu.ECS.TerrainComponent")},
                {"asset_property", AutomationValue("_terrain_guid")}}));
            result.at("limits").Object().emplace("flat_cells", AutomationValue(4096u));
            result.at("limits").Object().emplace("flat_probe_samples", AutomationValue(20480u));
            if (has_recipe)
                result.emplace("base_hash", AutomationValue(Hex(target._snapshot->GetRecipe()->_base->_content_hash)));
            const auto range = std::minmax_element(data._heights.begin(), data._heights.end());
            result.emplace("bounds", AutomationValue(AutomationObject{{"min", ToAutomationValue(target._translation + Vector3f(0, *range.first, 0))},
                {"max", ToAutomationValue(target._translation + Vector3f(data._size.x, *range.second, data._size.y))},
                {"space", AutomationValue(target._scene ? "world" : "local")}}));
            Identity(result, target);
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }
        void TargetSchema(AutomationSchema &schema, bool mutation)
        {
            schema._params.push_back(Field("asset_guid", "Stable asset GUID; mutation affects all instances.", Type::kGuid, mutation));
            schema._params.push_back(Field("scene_guid", "Explicit active scene GUID for instance/world operations.", Type::kGuid));
            schema._params.push_back(Field("entity_guid", "Persistent live Terrain entity GUID; no name lookup.", Type::kGuid));
            schema._params.push_back(Enum("coordinate_space", "Positions/heights local or world meters; world requires instance.", {"local", "world"}));
            schema._params.push_back(Field("expected_revision", "Decimal u64 registry snapshot revision string; inspect before retry.",
                Type::kString, mutation));
        }
        void EditSchema(AutomationSchema &schema, bool apply)
        {
            TargetSchema(schema, true);
            schema._params.push_back(OperationsSchema());
            auto recipe = Field("recipe", "Replay existing immutable base; V1 flat operations remain supported and V2 records preserve brush groups.",
                                Type::kObject);
            recipe._fields = {Field("base_hash", "Existing base hash16 hex.", Type::kString, true),
                Number("version", "Recipe API version.", 1, 2, true, true), Number("algorithm_version", "Evaluator version.", 1, 1, true, true)};
            auto operations = OperationsSchema();
            operations._required = false;
            recipe._fields.push_back(std::move(operations));
            auto records = Field("records", "Ordered V2 history records; each record may group one brush stroke's ordered dabs.", Type::kObject);
            records._is_array = true;
            records._min_items = 1u;
            records._max_items = 16384u;
            records._fields = {Field("id", "Stable record GUID.", Type::kGuid, true), Field("enabled", "Record replay state.", Type::kBool),
                OperationsSchema()};
            records._fields.back()._required = true;
            recipe._fields.push_back(std::move(records));
            schema._params.push_back(recipe);
            schema._params.push_back(Field("override_protected",
                "Explicit protection override/unprotect request; requires trusted destructive_write for preview and apply; default false.", Type::kBool));
            schema._params.push_back(Field("expected_hash", "Optional current baked content hash16 hex.", Type::kString));
            schema._params.push_back(Field("expected_candidate_hash", "Optional preview candidate content hash16 hex.", Type::kString));
            if (apply)
            {
                schema._params.push_back(Field("allow_non_undo",
                    "Explicitly publish when retained history exceeds its budget; requires destructive_write and clears all Editor command history.",
                    Type::kBool));
                schema._params.push_back(Field("save",
                    "Explicit save after commit requires the existing destructive_write save grant; failure retains Undo and reports "
                        "persistence.", Type::kBool));
            }
        }
        AutomationResult Edit(Target &target, const AutomationObject &arguments, bool apply, const std::shared_ptr<TerrainHistoryBudget> &history)
        {
            if (!CanEdit())
                return Failure("unsupported_mode", "Terrain preview/edit is available only in Edit mode");
            const auto *operations_value = Member(arguments, "operations");
            const auto *recipe_value = Member(arguments, "recipe");
            if ((operations_value != nullptr) == (recipe_value != nullptr))
                return Failure("invalid_argument", "Specify exactly one of operations or recipe");
            const auto hash = TerrainContentHash(target._snapshot->GetData());
            if (Member(arguments, "expected_hash"))
            {
                u64 expected = 0u;
                if (!ReadU64(arguments, "expected_hash", expected, 16))
                    return Failure("invalid_argument", "expected_hash requires16 hex digits");
                if (expected != hash)
                    return Failure("revision_conflict", "Expected content hash differs", "expected_hash", target._revision);
            }
            TerrainEditSession session(history);
            String error;
            if (!session.Begin(target._guid, &error))
                return Failure("revision_conflict", error, {}, target._revision);
            Vector<TerrainOperation> operations;
            const Vector3f translation = ReadStringMember(arguments, "coordinate_space", "local") == "world" ? target._translation : Vector3f(0);
            TerrainEditBudget budget;
            // 128 limits one request; the existing bounded persistent history may contain multiple batches.
            budget._max_operations = 4096u;
            budget._allow_protected = ReadBoolMember(arguments, "override_protected");
            bool evaluated = false;
            if (recipe_value)
            {
                const auto &recipe_args = recipe_value->AsObject();
                const auto version_it = recipe_args.find("version");
                const u32 recipe_version = version_it == recipe_args.end() ? 1u : version_it->second.AsUInt();
                if ((recipe_version == 1u && (!Member(recipe_args, "operations") || Member(recipe_args, "records"))) ||
                    (recipe_version == 2u && (!Member(recipe_args, "records") || Member(recipe_args, "operations"))) ||
                    (recipe_version != 1u && recipe_version != 2u))
                    return Failure("invalid_argument", "recipe version 1 requires operations; version 2 requires records", "recipe.version");
                u64 base_hash = 0u;
                if (!ReadU64(recipe_args, "base_hash", base_hash, 16))
                    return Failure("invalid_argument", "recipe.base_hash requires16 hex digits", "recipe.base_hash");
                if (!target._snapshot->GetRecipe() || !session.Recipe()._base || session.Recipe()._base->_content_hash != base_hash)
                    return Failure("revision_conflict", "Recipe is not owned or base_hash differs; use normal operations for manual assets",
                                   "recipe.base_hash", target._revision);
                if (recipe_version == 1u)
                {
                    u32 operation_index = 0u;
                    const auto *rows = Member(recipe_args, "operations");
                    if (!ParseOperations(*rows, operations, translation, error, operation_index))
                        return Failure("invalid_argument", error, std::format("operations[{}]", operation_index), target._revision);
                    TerrainRecipeV1 owned_recipe;
                    if (!session.ExportRecipeV1(owned_recipe, &error))
                        return Failure("terrain_recipe_invalid", error);
                    const auto &owned_operations = owned_recipe._operations;
                    if (operations.size() < owned_operations.size() ||
                        !std::equal(owned_operations.begin(), owned_operations.end(), operations.begin(),
                                    [](const auto &before, const auto &after) { return before._id == after._id; }))
                        return Failure("revision_conflict", "Recipe replacement would remove or reorder existing/manual history; preserve its stable IDs",
                                       "recipe.operations", target._revision);
                    owned_recipe._operations = std::move(operations);
                    owned_recipe._baked_content_hash = 0u;
                    evaluated = session.Replay(owned_recipe, &error, budget);
                }
                else
                {
                    TerrainRecipe recipe = session.Recipe();
                    recipe._records.clear();
                    const auto *records = Member(recipe_args, "records");
                    if (!records || !records->IsArray() || records->AsArray().empty() || records->AsArray().size() > 16384u)
                        return Failure("invalid_argument", "recipe.records must contain 1..16384 records", "recipe.records");
                    for (u32 record_index = 0u; record_index < records->AsArray().size(); ++record_index)
                    {
                        const auto &row = records->AsArray()[record_index].AsObject();
                        auto record = std::make_shared<TerrainRecipeRecord>();
                        if (!ReadGuid(ReadStringMember(row, "id"), record->_id))
                            return Failure("invalid_argument", "record id must be a stable nonempty GUID",
                                std::format("records[{}].id", record_index), target._revision);
                        record->_enabled = ReadBoolMember(row, "enabled", true);
                        const auto *record_operations = Member(row, "operations");
                        u32 operation_index = 0u;
                        Vector<TerrainOperation> parsed_operations;
                        if (!record_operations || !ParseOperations(*record_operations, parsed_operations, translation, error, operation_index))
                            return Failure("invalid_argument", error.empty() ? "record requires operations" : error,
                                std::format("records[{}].operations[{}]", record_index, operation_index), target._revision);
                        record->_operations = std::move(parsed_operations);
                        operations.insert(operations.end(), record->_operations.begin(), record->_operations.end());
                        recipe._records.push_back(std::move(record));
                    }
                    TerrainRecipeV1 owned_recipe;
                    if (!session.ExportRecipeV1(owned_recipe, &error))
                        return Failure("terrain_recipe_invalid", error);
                    for (size_t index = 0u; index < owned_recipe._operations.size(); ++index)
                    {
                        if (index >= operations.size() || owned_recipe._operations[index]._id != operations[index]._id)
                            return Failure("revision_conflict", "V2 record replacement cannot remove or reorder existing/manual history",
                                           "recipe.records", target._revision);
                    }
                    recipe._baked_content_hash = 0u;
                    evaluated = session.Replay(recipe, &error, budget);
                }
            }
            else
            {
                u32 operation_index = 0u;
                if (!ParseOperations(*operations_value, operations, translation, error, operation_index))
                    return Failure("invalid_argument", error, std::format("operations[{}]", operation_index), target._revision);
                evaluated = session.Apply(operations, &error, budget);
            }
            if (!evaluated)
                return Failure(error.find("protected") != String::npos ? "protected_conflict" :
                    error.find("budget") != String::npos ? "budget_exceeded" : "invalid_argument", error, "operations", target._revision);
            const auto candidate_hash = TerrainContentHash(session.Working());
            if (Member(arguments, "expected_candidate_hash"))
            {
                u64 expected = 0u;
                if (!ReadU64(arguments, "expected_candidate_hash", expected, 16))
                    return Failure("invalid_argument", "expected_candidate_hash requires16 hex digits");
                if (candidate_hash != expected)
                    return Failure("candidate_mismatch", "Candidate differs from preview; nothing committed", {}, target._revision);
            }
            const auto &difference = session.LastResult();
            AutomationArray tiles;
            for (const auto &tile : difference._affected_tiles)
                tiles.emplace_back(AutomationArray{AutomationValue(tile.x), AutomationValue(tile.y)});
            const auto before_range = std::minmax_element(target._snapshot->GetData()._heights.begin(), target._snapshot->GetData()._heights.end());
            const auto after_range = std::minmax_element(session.Working()._heights.begin(), session.Working()._heights.end());
            AutomationObject result{{"status", AutomationValue(apply ? "committed" : "preview")}, {"candidate_hash", AutomationValue(Hex(candidate_hash))},
                {"changed_samples", Text(difference._changed_samples)}, {"changed_weight_texels", Text(difference._changed_weight_texels)},
                {"changed_mask_texels", Text(difference._changed_mask_texels)}, {"mask_metadata_changed", AutomationValue(difference._mask_metadata_changed)},
                {"dirty_tiles", AutomationValue(AutomationObject{{"count", AutomationValue(static_cast<u32>(tiles.size()))}, {"ids",
                    AutomationValue(std::move(tiles))}})},
                {"affected_instances", Affected(target)}, {"warnings", AutomationValue(AutomationArray{})}, {"conflicts", AutomationValue(AutomationArray{})},
                {"before_stats", AutomationValue(AutomationObject{{"min_height", AutomationValue(*before_range.first)}, {"max_height",
                    AutomationValue(*before_range.second)}})},
                {"after_stats", AutomationValue(AutomationObject{{"min_height", AutomationValue(*after_range.first)}, {"max_height",
                    AutomationValue(*after_range.second)}})},
                {"committed", AutomationValue(false)}, {"saved", AutomationValue(false)}};
            if (apply)
            {
                // Existing command validates registry/edit lineage again at the main-thread publication boundary.
                const auto commit = session.Commit(ReadBoolMember(arguments, "allow_non_undo"));
                if (!commit._success)
                    return Failure(commit._error_code == "terrain_history_budget" ? "budget_exceeded" :
                        commit._error_code == "terrain_protected_conflict" ? "protected_conflict" : "revision_conflict", commit._message, {}, target._revision);
                result["committed"] = AutomationValue(commit._message != "no_change");
                result["status"] = AutomationValue(commit._message == "no_change" ? "no_change" : "committed");
                result["undoable"] = AutomationValue(commit._message != "no_change" && commit._message.find("without Undo") == String::npos);
                target._snapshot = AssetSystem::Get().LoadSnapshot<TerrainAsset>(target._guid);
                target._revision = AssetSystem::Get().GetHandle<TerrainAsset>(target._guid).GetRevision();
                if (ReadBoolMember(arguments, "save"))
                {
                    // Cancel keeps identity/lineage; Save refreshes it even after a no-change commit, preserving existing Undo.
                    const bool saved = session.Save(&error);
                    if (!saved)
                    {
                        Identity(result, target);
                        auto failure = AutomationError::Make("save_failed", error.empty() ? "Save failed; dirty publication and Undo retained" : error);
                        failure._details = std::move(result);
                        return AutomationResult::Fail(std::move(failure));
                    }
                    target._snapshot = AssetSystem::Get().LoadSnapshot<TerrainAsset>(target._guid);
                    target._revision = AssetSystem::Get().GetHandle<TerrainAsset>(target._guid).GetRevision();
                    result["saved"] = AutomationValue(true);
                }
            }
            Identity(result, target);
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }
        AutomationResult Checkpoint(Target &target, const AutomationObject &arguments,
                                     const std::shared_ptr<TerrainHistoryBudget> &history)
        {
            if (!CanEdit())
                return Failure("unsupported_mode", "Terrain Recipe checkpoint is available only in Edit mode");
            const auto &snapshot = target._snapshot;
            if (!snapshot || !snapshot->GetRecipe())
                return Failure("invalid_argument", "Terrain asset has no Recipe to checkpoint");
            const auto *expected = Member(arguments, "expected_hash");
            if (!expected || !expected->IsString() || Hex(TerrainContentHash(snapshot->GetData())) != expected->AsString())
                return Failure("revision_conflict", "Expected baked content hash differs", "expected_hash", target._revision);
            TerrainEditSession session(history);
            String error;
            if (!session.Begin(target._guid, &error))
                return Failure("revision_conflict", error, {}, target._revision);
            if (session.Recipe()._records.empty())
                return Failure("invalid_argument", "Terrain Recipe already has no prior records to checkpoint");
            TerrainData baked = session.Working();
            if (!session.ResetBase(std::move(baked), &error))
                return Failure("invalid_argument", error, "checkpoint", target._revision);
            const auto committed = session.Commit();
            if (!committed._success)
                return Failure(committed._error_code, committed._message, "checkpoint", target._revision);
            target._snapshot = AssetSystem::Get().LoadSnapshot<TerrainAsset>(target._guid);
            target._revision = AssetSystem::Get().GetHandle<TerrainAsset>(target._guid).GetRevision();
              AutomationObject result{{"status", AutomationValue("checkpointed")}, {"recipe_version", AutomationValue(3u)},
                {"recipe_record_count", Text(0u)}, {"recipe_dab_count", Text(0u)}, {"checkpoint_available", AutomationValue(false)}};
            Identity(result, target);
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        void AddDerivedChecks(AutomationObject &result, const Target &target, const AutomationObject &arguments)
        {
            auto &checks = result["checks"].EnsureArray();
            const auto derived = Derived(target);
            const auto *requested = Member(arguments, "checks");
            if (!requested)
                return;
            bool passed = ReadBoolMember(result, "passed", true);
            for (const auto *name : {"render_ready", "terrain_collision_ready", "height_query_vs_collision", "instance_epoch"})
            {
                if (requested && std::none_of(requested->AsArray().begin(), requested->AsArray().end(),
                    [&](const auto &value) { return value.AsString() == name; }))
                    continue;
                String state = "unsupported", reason = "requires explicit scene_guid/entity_guid and an observed instance";
                AutomationValue measured;
                if (target._scene && StringView(name) != "height_query_vs_collision")
                {
                    const auto &owner = derived.AsObject().at(StringView(name) == "render_ready" ? "render" : "collision").AsObject();
                    const auto actual = ReadStringMember(owner, "state");
                    state = actual == "ready" ? "pass" : actual == "failed" || actual == "stale" ? "fail" : actual;
                    reason = ReadStringMember(owner, "reason");
                    measured = AutomationValue(owner);
                }
                if (target._scene && StringView(name) == "instance_epoch")
                {
                    const auto &render = derived.AsObject().at("render").AsObject();
                    const auto &collision = derived.AsObject().at("collision").AsObject();
                    const String render_state = ReadStringMember(render, "state"), collision_state = ReadStringMember(collision, "state");
                    const auto ready = [](const String &value) { return value == "ready" || value == "not_required"; };
                    const bool render_epoch = render_state == "not_required" || Member(render, "instance_epoch");
                    const bool collision_epoch = collision_state == "not_required" || Member(collision, "instance_epoch");
                    state = render_state == "failed" || collision_state == "failed" ? "fail" :
                            render_state == "unsupported" || collision_state == "unsupported" ? "unsupported" :
                            ready(render_state) && ready(collision_state) && render_epoch && collision_epoch ? "pass" : "pending";
                    reason = "Epochs are independent owner observations; each matches this instance/current configuration, never the other owner's counter";
                    measured = derived;
                }
                if (StringView(name) == "height_query_vs_collision")
                    reason = "Use explicit physics raycast and same instance/revision; CPU-only does not establish collision agreement";
                passed &= state == "pass" || state == "not_required";
                checks.emplace_back(AutomationObject{{"check", AutomationValue(name)}, {"status", AutomationValue(state)},
                    {"measured", std::move(measured)}, {"reason", AutomationValue(reason)}});
            }
            result["passed"] = AutomationValue(passed);
        }
    }

    AutomationResult AutomationTerrainService::Inspect(const Guid &guid, bool load_payload)
    {
        Target target;
        auto resolved = Resolve({{"asset_guid", AutomationValue(guid.ToString())}}, target, false, load_payload);
        return resolved._success ? Describe(target) : resolved;
    }

    void AutomationTerrainService::Register(EditorAutomationRegistry &registry)
    {
        // Registry owns one bounded editing context, so repeated RPCs cannot reset its history budget.
        auto history = TerrainEditSession::SharedHistoryBudget();
        for (const auto *name : {"terrain.describe", "terrain.query", "terrain.preview", "terrain.apply", "terrain.checkpoint", "terrain.capture", "terrain.validate"})
        {
            const String method(name);
            AutomationMethodDesc desc;
            desc._name = method;
            desc._version = 1u;
            desc._strict_input = true;
            desc._description = "Immutable Terrain authoring/observation; positions/heights meters, slopes degrees; revision decimal u64 "
                "string, hash16 hex. Bounded requests.";
            const bool apply = method == "terrain.apply", preview = method == "terrain.preview", checkpoint = method == "terrain.checkpoint";
            desc._permission = apply ? EAutomationPermission::kSafeWrite : checkpoint ? EAutomationPermission::kDestructiveWrite :
                EAutomationPermission::kReadOnly;
            desc._run_mode = apply || preview || checkpoint ? EAutomationRunMode::kEdit : EAutomationRunMode::kAny;
            if (apply || preview)
                EditSchema(desc._input_schema, apply);
            else if (checkpoint)
            {
                TargetSchema(desc._input_schema, true);
                desc._input_schema._params.push_back(Field("expected_hash", "Current baked content hash16 hex; required to prevent blind rebase.",
                    Type::kString, true));
            }
            else
            {
                TargetSchema(desc._input_schema, false);
                if (method == "terrain.query")
                    TerrainAutomationAnalysis::AddQuerySchema(desc._input_schema);
                else if (method == "terrain.capture")
                    TerrainAutomationAnalysis::AddCaptureSchema(desc._input_schema);
                else if (method == "terrain.validate")
                    TerrainAutomationAnalysis::AddValidateSchema(desc._input_schema);
            }
            for (auto &field : desc._input_schema._params)
            {
                Strict(field);
                if (field._name == "points" || field._name == "checks")
                {
                    field._min_items = 1u;
                    field._max_items = field._name == "points" ? 4096u : 32u;
                }
            }
            AddOutputSchema(desc._output_schema, method);
            registry.Register(method, std::move(desc), [method, history](EditorAutomationContext &context, const AutomationObject &arguments)
            {
                if (method == "terrain.apply" && ReadBoolMember(arguments, "save") &&
                    (!context._policy || !context._policy->Allows(EAutomationPermission::kDestructiveWrite)))
                    return Failure("permission_denied",
                        "Explicit Terrain save requires the existing asset.save destructive_write grant; nothing committed", "save");
                if (method == "terrain.apply" && ReadBoolMember(arguments, "allow_non_undo") &&
                    (!context._policy || !context._policy->Allows(EAutomationPermission::kDestructiveWrite)))
                    return Failure("permission_denied", "Non-Undo Terrain publication requires destructive_write; nothing committed", "allow_non_undo");
                if ((method == "terrain.preview" || method == "terrain.apply") && ReadBoolMember(arguments, "override_protected") &&
                    (!context._policy || !context._policy->Allows(EAutomationPermission::kDestructiveWrite)))
                    return Failure("permission_denied", "Protection override/unprotect requires trusted destructive_write; nothing evaluated or committed",
                        "override_protected");
                Target target;
                auto resolved = Resolve(arguments, target, method == "terrain.apply" || method == "terrain.preview" || method == "terrain.checkpoint");
                if (!resolved._success)
                    return resolved;
                if (method == "terrain.describe")
                    return Describe(target);
                if (method == "terrain.preview" || method == "terrain.apply")
                    return Edit(target, arguments, method == "terrain.apply", history);
                if (method == "terrain.checkpoint")
                {
                    if (!context._policy || !context._policy->Allows(EAutomationPermission::kDestructiveWrite))
                        return Failure("permission_denied", "Recipe checkpoint requires an explicit destructive_write grant", "checkpoint");
                    return Checkpoint(target, arguments, history);
                }
                const Vector3f translation = ReadStringMember(arguments, "coordinate_space", "local") == "world" ? target._translation : Vector3f(0);
                AutomationResult result = method == "terrain.query" ? TerrainAutomationAnalysis::Query(*target._snapshot, arguments, translation) :
                    method == "terrain.capture" ? TerrainAutomationAnalysis::Capture(*target._snapshot, arguments, translation, target._revision) :
                    TerrainAutomationAnalysis::Validate(*target._snapshot, arguments, translation);
                if (result._success)
                {
                    if (method == "terrain.validate")
                        AddDerivedChecks(result._data.Object(), target, arguments);
                    Identity(result._data.Object(), target);
                }
                return result;
            });
        }
    }
}
