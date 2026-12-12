#pragma once

#include "Terrain/TerrainAsset.h"
#include <array>
#include <map>
#include <memory>
#include <span>

namespace Ailu
{
    inline constexpr u32 kTerrainAuthoringVersion = 1u;
    inline constexpr u64 kTerrainHistoryBudgetBytes = 64ull * 1024ull * 1024ull;
    inline constexpr u32 kTerrainEditBlockSize = 64u;

    enum class ETerrainRegion : u8 { kAll, kRectangle, kCircle, kPolygon, kPolyline };
    enum class ETerrainOperation : u8
    {
        kSetHeight, kAddHeight, kFlatten, kSmooth, kNoise, kStamp, kPaintLayer, kPaintByRule, kCarveSpline, kFlattenSpline, kGenerateMask
    };
    enum class ETerrainMaskBlend : u8 { kSet, kMax, kSubtract };
    enum class ETerrainStampBlend : u8 { kAdd, kReplace };

    struct TerrainRegion
    {
        ETerrainRegion _kind = ETerrainRegion::kAll;
        Math::Vector2f _center = {0.0f, 0.0f};
        Math::Vector2f _size = {10.0f, 10.0f};
        f32 _radius = 5.0f;
        f32 _rotation_degrees = 0.0f; // Positive rotates local +X toward local +Z.
        f32 _falloff = 0.0f; // Exterior meters; boundary is included. Polygon winding may be either direction.
        Vector<Math::Vector2f> _vertices; // Polygon vertices or ordered polyline control points.
        f32 _width = 1.0f; // Polyline full core width in meters, with round caps.
    };

    struct TerrainPaintRule
    {
        Guid _layer = Guid::EmptyGuid();
        f32 _min_height = -10000.0f;
        f32 _max_height = 10000.0f;
        f32 _height_feather = 0.0f;
        f32 _min_slope = 0.0f;
        f32 _max_slope = 90.0f;
        f32 _slope_feather = 0.0f;
        Guid _mask_include = Guid::EmptyGuid();
        Guid _mask_exclude = Guid::EmptyGuid();
        u8 _min_mask = 1u; // Include >= threshold; exclude >= threshold.
    };

    struct TerrainStamp
    {
        Math::Vector2UInt _resolution = {0u, 0u};
        Vector<f32> _heights; // Immutable embedded row-major patch, row zero is minimum Z; bilinear clamp.
        u64 _content_hash = 0u; // Must match TerrainStampHash; an absent/changed input fails before editing.
        String _source_reference; // Provenance only. The algorithm never opens a path.
        Math::Vector2f _center = {0.0f, 0.0f};
        Math::Vector2f _size = {10.0f, 10.0f};
        f32 _rotation_degrees = 0.0f;
        f32 _height_scale = 1.0f;
        f32 _height_offset = 0.0f;
        ETerrainStampBlend _blend = ETerrainStampBlend::kReplace;
    };

    struct TerrainOperation
    {
        Guid _id = Guid::EmptyGuid(); // Caller assigns a stable unique ID; duplicate/empty IDs are rejected.
        u32 _algorithm_version = kTerrainAuthoringVersion;
        bool _enabled = true;
        ETerrainOperation _kind = ETerrainOperation::kAddHeight;
        TerrainRegion _region;
        f32 _strength = 1.0f;
        f32 _height = 0.0f; // Absolute target for Set/Flatten, signed meters for Add.
        f32 _smooth_radius = 2.0f; // Separable box v1, ceil(radius / axis spacing), clamped boundary.
        u32 _smooth_iterations = 1u;
        u32 _seed = 0u;
        f32 _amplitude = 1.0f;
        f32 _wavelength = 32.0f;
        u32 _octaves = 4u;
        f32 _lacunarity = 2.0f;
        f32 _persistence = 0.5f;
        Math::Vector2f _noise_offset = {0.0f, 0.0f};
        TerrainStamp _stamp;
        Guid _layer = Guid::EmptyGuid(); // PaintLayer; paint base to erase.
        Vector<TerrainPaintRule> _rules; // Declaration order: later rules have priority through ordered lerp.
        bool _reset_to_base = false;
        f32 _depth = 1.0f;
        bool _use_bed_height = false;
        Vector<f32> _profile; // One elevation per polyline point; empty uses constant _height.
        Guid _mask = Guid::EmptyGuid();
        String _mask_name;
        bool _mask_protected = false;
        u8 _mask_value = 255u;
        ETerrainMaskBlend _mask_blend = ETerrainMaskBlend::kSet;
    };

    enum class ETerrainBrushTool : u8 { kSculpt, kSmooth, kFlatten, kPaint };
    enum class ETerrainBrushProfile : u8 { kSoft, kHard, kSphere, kTip };
    enum class ETerrainStrokeSampleFlag : u8 { kReverse = 1u };

    struct TerrainBrushSettings
    {
        ETerrainBrushTool _tool = ETerrainBrushTool::kSculpt;
        ETerrainBrushProfile _profile = ETerrainBrushProfile::kSoft;
        f32 _radius = 8.0f;
        f32 _strength = 0.35f;
        f32 _hardness = 0.2f;
        f32 _height_rate = 2.0f;
        f32 _response_rate = 6.0f;
        f32 _smooth_radius = 2.0f;
        f32 _target_height = 0.0f;
        Guid _layer = Guid::EmptyGuid();
    };

    struct TerrainStrokeSample
    {
        Math::Vector2f _position = Math::Vector2f::kZero;
        f32 _duration = 0.0f;
        u8 _flags = 0u;
    };

    struct TerrainBrushStroke
    {
        u32 _version = 1u;
        TerrainBrushSettings _settings;
        Vector<TerrainStrokeSample> _samples;
    };

    // Sparse float weights retain sub-UNorm8 Paint contributions across interactive batches and replay.
    struct TerrainBrushAccumulator
    {
        std::map<std::pair<u32, u32>, Vector<f32>> _weight_blocks;
    };

    struct TerrainEditBudget
    {
        bool _allow_protected = false; // Trusted owner policy only; never persisted as an operation.
        u32 _max_operations = 4096u;
        u64 _max_footprint = 64ull * 1024ull * 1024ull; // Sum of candidate lattice visits, checked before mutation/allocation.
        u64 _max_working_bytes = 256ull * 1024ull * 1024ull;
    };

    struct TerrainEditResult
    {
        TerrainEditRect _dirty_height_samples;
        TerrainEditRect _dirty_weight_texels;
        TerrainEditRect _dirty_mask_texels;
        Vector<TerrainEditRect> _dirty_height_blocks;
        Vector<TerrainEditRect> _dirty_weight_blocks;
        Vector<TerrainMaskEditBlock> _dirty_mask_blocks;
        u64 _changed_mask_texels = 0u;
        bool _mask_metadata_changed = false;
        bool _layer_metadata_changed = false;
        u64 _changed_samples = 0u;
        u64 _changed_weight_texels = 0u;
        Vector<Math::Vector2UInt> _affected_tiles;
        bool Changed() const { return _changed_samples != 0u || _changed_weight_texels != 0u || _changed_mask_texels != 0u ||
            _mask_metadata_changed || _layer_metadata_changed; }
    };

    struct TerrainRecipeV1
    {
        u32 _version = 1u;
        u32 _algorithm_version = kTerrainAuthoringVersion;
        TerrainData _base; // Owned immutable replay origin. Never replace with the current baked output implicitly.
        u64 _base_hash = 0u;
        Vector<TerrainOperation> _operations;
        u64 _baked_content_hash = 0u;
    };

    struct TerrainRecipeBase
    {
        TerrainData _data; // Baked only; recursive authoring metadata is always empty.
        u64 _content_hash = 0u;
    };

    struct TerrainRecipeRecord
    {
        enum class EKind : u8 { kOperations, kBrushStroke, kLayerConfig };
        Guid _id = Guid::EmptyGuid();
        bool _enabled = true;
        EKind _kind = EKind::kOperations;
        Vector<TerrainOperation> _operations;
        TerrainBrushStroke _brush_stroke;
        Guid _layer_guid = Guid::EmptyGuid();
        TerrainLayer _layer_config;
    };

    struct TerrainRecipe
    {
        u32 _version = 3u;
        u32 _algorithm_version = kTerrainAuthoringVersion;
        std::shared_ptr<const TerrainRecipeBase> _base;
        Vector<std::shared_ptr<const TerrainRecipeRecord>> _records;
        u64 _baked_content_hash = 0u;
    };

    AILU_API bool ValidateTerrainProtectedChanges(const TerrainData &before, const TerrainData &after, bool allow_protected, String *error = nullptr);
    AILU_API bool ValidateTerrainRegion(const TerrainRegion &region, String *error = nullptr);
    AILU_API bool ValidateTerrainBrushSettings(const TerrainBrushSettings &settings, const TerrainData &data, String *error = nullptr);
    AILU_API bool ValidateTerrainBrushStroke(const TerrainBrushStroke &stroke, const TerrainData &data, String *error = nullptr);
    AILU_API f32 TerrainRegionCoverage(const TerrainRegion &region, Math::Vector2f position);
    AILU_API f32 EvaluateTerrainBrushWeight(f32 distance, const TerrainBrushSettings &settings);
    AILU_API u64 TerrainStampHash(const TerrainStamp &stamp);
    AILU_API u64 TerrainContentHash(const TerrainData &data);
    AILU_API bool QuantizeTerrainWeights(const std::array<f32, 4> &weights, u32 layer_count, std::array<u8, 4> &output);
    // Pure CPU candidate transaction. Any failure preserves output/result. Source and output may alias.
    AILU_API bool ApplyTerrainOperations(const TerrainData &source, std::span<const TerrainOperation> operations, TerrainData &output,
                                        TerrainEditResult &result, String *error = nullptr, const TerrainEditBudget &budget = {});
    // In-place stroke transaction for already-validated working data. Any failure restores modified blocks and preserves result.
    AILU_API bool ApplyTerrainOperationsIncremental(TerrainData &working, std::span<const TerrainOperation> operations,
                                                   TerrainEditResult &result, String *error = nullptr, const TerrainEditBudget &budget = {});
    AILU_API bool ApplyTerrainBrushSamplesIncremental(TerrainData &working, const TerrainBrushSettings &settings,
                                                      std::span<const TerrainStrokeSample> samples,
                                                      TerrainBrushAccumulator &accumulator, TerrainEditResult &result,
                                                      String *error = nullptr, const TerrainEditBudget &budget = {});
    AILU_API bool ApplyTerrainBrushStroke(const TerrainData &source, const TerrainBrushStroke &stroke, TerrainData &output,
                                          TerrainEditResult &result, String *error = nullptr, const TerrainEditBudget &budget = {});
    AILU_API TerrainRecipe UpgradeTerrainRecipe(const TerrainRecipeV1 &legacy);
    AILU_API bool ExportTerrainRecipeV1(const TerrainRecipe &recipe, TerrainRecipeV1 &legacy, String *error = nullptr);
    AILU_API bool FlattenTerrainRecipe(const TerrainRecipe &recipe, Vector<TerrainOperation> &operations, String *error = nullptr);
    AILU_API bool ReplayTerrainRecipe(const TerrainRecipe &recipe, TerrainData &output, TerrainEditResult &result,
                                     String *error = nullptr, const TerrainEditBudget &budget = {});
    AILU_API bool ReplayTerrainRecipe(const TerrainRecipeV1 &recipe, TerrainData &output, TerrainEditResult &result,
                                     String *error = nullptr, const TerrainEditBudget &budget = {});
    AILU_API bool SerializeTerrainRecipeSidecar(const TerrainRecipe &recipe, Vector<u8> &bytes, String *error = nullptr);
    AILU_API bool DeserializeTerrainRecipeSidecar(std::span<const u8> bytes, TerrainRecipe &recipe, String *error = nullptr);
    // V1 bounded JSON is retained only for legacy migration and explicit compatibility export.
    AILU_API bool SerializeTerrainRecipe(const TerrainRecipeV1 &recipe, String &json, String *error = nullptr);
    AILU_API bool DeserializeTerrainRecipe(StringView json, TerrainRecipeV1 &recipe, String *error = nullptr);
}
