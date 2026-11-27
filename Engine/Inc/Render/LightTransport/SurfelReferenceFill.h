#pragma once

#include "Render/LightTransport/IrradianceIntegrator.h"

#include <iosfwd>
#include <span>

namespace Ailu::Render::LightTransport
{
    enum class ESurfelReferenceMode : u32
    {
        kManualConstant,
        kAnalyticGradient,
        kCpuReference
    };

    struct SurfelReferencePoint
    {
        uint _stable_id = 0u;
        float3 _position = float3(0.0f, 0.0f, 0.0f);
        float3 _normal = float3(0.0f, 0.0f, 1.0f);
        float3 _irradiance = float3(0.0f, 0.0f, 0.0f);
        uint _sample_count = 0u;
    };

    struct SurfelReferenceSettings
    {
        ESurfelReferenceMode _mode = ESurfelReferenceMode::kManualConstant;
        float3 _manual_irradiance = float3(1.0f, 1.0f, 1.0f);
        float3 _gradient_axis = float3(0.0f, 0.0f, 1.0f);
        float3 _gradient_scale = float3(1.0f, 1.0f, 1.0f);
        float3 _gradient_offset = float3(0.0f, 0.0f, 0.0f);
        uint _seed = 0u;
        uint _samples_per_surfel = 4096u;
        u64 _max_total_samples = 16777216u;
        ECpuIrradianceProfile _profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        float _max_distance = 10000.0f;
        float _ray_offset = 1e-4f;
        bool _environment_nee = true;
        float3 _constant_environment = float3(0.0f, 0.0f, 0.0f);
        bool _environment_enabled = false;
    };

    struct SurfelReferenceFillResult
    {
        Vector<SurfelReferencePoint> _points;
        SurfelReferenceSettings _settings;
        u64 _scene_revision = 0u;
        u64 _point_revision = 0u;
        u64 _input_point_hash = 0u;
        u64 _output_point_hash = 0u;
        u64 _total_samples = 0u;
        float3 _minimum_irradiance = float3(0.0f, 0.0f, 0.0f);
        float3 _maximum_irradiance = float3(0.0f, 0.0f, 0.0f);
        double _elapsed_milliseconds = 0.0;
        uint _error_count = 0u;
        uint _non_finite_count = 0u;
        bool _success = false;
        String _error;
    };

    inline constexpr uint kMaxSurfelReferencePoints = 4096u;
    inline constexpr u64 kMaxSurfelReferenceTotalSamples = 16777216u;

    // Builds a complete candidate without changing the supplied point span. Callers publish only successful results.
    // scene may be null for ManualConstant and AnalyticGradient; CpuReference requires a current immutable snapshot.
    AILU_API SurfelReferenceFillResult FillSurfelReference(std::span<const SurfelReferencePoint> points,
                                                            const CpuTraceScene *scene, u64 scene_revision,
                                                            u64 point_revision,
                                                            const SurfelReferenceSettings &settings);

    struct SurfelReferenceSampleChunkResult
    {
        double _sum[3]{};
        uint _sample_count = 0u;
        bool _success = false;
        bool _non_finite = false;
        String _error;
    };

    AILU_API bool ValidateSurfelReferenceFillInput(std::span<const SurfelReferencePoint> points,
                                                   const CpuTraceScene *scene, u64 scene_revision,
                                                   const SurfelReferenceSettings &settings, String &error,
                                                   uint &error_count, uint &non_finite_count);
    AILU_API bool ValidateSurfelReferenceRequest(std::span<const SurfelReferencePoint> points,
                                                  const CpuTraceScene *scene, u64 scene_revision,
                                                  const SurfelReferenceSettings &settings, String &error);
    AILU_API SurfelReferenceSampleChunkResult IntegrateSurfelReferenceSampleChunk(
        const CpuTransportSceneAccess &scene_access, const SurfelReferencePoint &point,
        const SurfelReferenceSettings &settings, uint sample_begin, uint sample_count);
    AILU_API SurfelReferenceFillResult FinalizeSurfelReferenceFill(
        std::span<const SurfelReferencePoint> input_points, std::span<const float3> irradiance,
        std::span<const uint> sample_counts, const SurfelReferenceSettings &settings,
        u64 scene_revision, u64 point_revision, u64 total_samples, double elapsed_milliseconds,
        uint error_count = 0u, uint non_finite_count = 0u);

    AILU_API bool WriteSurfelReferenceCsv(std::ostream &output, const SurfelReferenceFillResult &result,
                                          String &error);
    AILU_API bool WriteSurfelReferenceJson(std::ostream &output, const SurfelReferenceFillResult &result,
                                           String &error);
}
