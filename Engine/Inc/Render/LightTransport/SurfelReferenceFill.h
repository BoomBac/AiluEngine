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
        UInt _stable_id = 0u;
        Vec3 _position = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _normal = Vec3(0.0f, 0.0f, 1.0f);
        Vec3 _irradiance = Vec3(0.0f, 0.0f, 0.0f);
        UInt _sample_count = 0u;
    };

    struct SurfelReferenceSettings
    {
        ESurfelReferenceMode _mode = ESurfelReferenceMode::kManualConstant;
        Vec3 _manual_irradiance = Vec3(1.0f, 1.0f, 1.0f);
        Vec3 _gradient_axis = Vec3(0.0f, 0.0f, 1.0f);
        Vec3 _gradient_scale = Vec3(1.0f, 1.0f, 1.0f);
        Vec3 _gradient_offset = Vec3(0.0f, 0.0f, 0.0f);
        UInt _seed = 0u;
        UInt _samples_per_surfel = 4096u;
        u64 _max_total_samples = 16777216u;
        ECpuIrradianceProfile _profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        float _max_distance = 10000.0f;
        float _ray_offset = 1e-4f;
        bool _environment_nee = true;
        Vec3 _constant_environment = Vec3(0.0f, 0.0f, 0.0f);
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
        Vec3 _minimum_irradiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _maximum_irradiance = Vec3(0.0f, 0.0f, 0.0f);
        double _elapsed_milliseconds = 0.0;
        UInt _error_count = 0u;
        UInt _non_finite_count = 0u;
        bool _success = false;
        String _error;
    };

    inline constexpr UInt kMaxSurfelReferencePoints = 4096u;
    inline constexpr u64 kMaxSurfelReferenceTotalSamples = 16777216u;

    // Builds a complete candidate without changing the supplied point span. Callers publish only successful results.
    // scene may be null for ManualConstant and AnalyticGradient; CpuReference requires a current immutable snapshot.
    AILU_API SurfelReferenceFillResult FillSurfelReference(std::span<const SurfelReferencePoint> points,
                                                            const CpuTraceScene *scene, u64 scene_revision,
                                                            u64 point_revision,
                                                            const SurfelReferenceSettings &settings);

    AILU_API bool WriteSurfelReferenceCsv(std::ostream &output, const SurfelReferenceFillResult &result,
                                          String &error);
    AILU_API bool WriteSurfelReferenceJson(std::ostream &output, const SurfelReferenceFillResult &result,
                                           String &error);
}
