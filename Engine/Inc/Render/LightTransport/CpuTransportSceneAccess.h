#pragma once

#include "Render/LightTransport/CpuTraceScene.h"
#include "Render/LightTransport/LightSelection.h"
#include "Render/LightTransport/CpuEnvironmentSnapshot.h"

#include <optional>
#include <span>

namespace Ailu::Render::LightTransport
{
    enum class CpuTransportLightProfile : uint { kReferenceUniform, kGpuUniform, kGpuPower };

    struct CpuTransportSceneOptions
    {
        CpuTransportLightProfile _light_profile = CpuTransportLightProfile::kReferenceUniform;
        const CpuEnvironmentSnapshot *_environment_snapshot = nullptr; // Copied during construction; never retained as a pointer.
        float _material_mip_bias = 0.0f;
    };
    enum class CpuTransportHitType : uint
    {
        kMiss,
        kSurface,
        kAnalyticLight,
        kEmitterSurface
    };

    struct CpuTransportPathHit
    {
        CpuTransportHitType _type = CpuTransportHitType::kMiss;
        CpuTraceHit _trace_hit;
        CpuTraceSurface _surface;
        Material _material{};
        uint _light_index = 0xffffffffu;
        float3 _radiance = float3(0.0f, 0.0f, 0.0f);
        float _t = 0.0f;
        float _light_pdf = 0.0f;
    };

    struct CpuTransportLightSample
    {
        uint _light_index = 0xffffffffu;
        float3 _wi = float3(0.0f, 0.0f, 1.0f);
        float3 _radiance = float3(0.0f, 0.0f, 0.0f);
        float3 _position = float3(0.0f, 0.0f, 0.0f);
        float3 _normal = float3(0.0f, 0.0f, 0.0f);
        float _pdf = 0.0f;
        float _selection_pmf = 0.0f;
        float _conditional_pdf = 0.0f;
        float _distance = 0.0f;
        bool _is_delta = false;
        bool _valid = false;
    };

    struct CpuTransportEnvironmentSample
    {
        float3 _direction = float3(0.0f, 0.0f, 1.0f);
        float3 _radiance = float3(0.0f, 0.0f, 0.0f);
        float _pdf = 0.0f;
        bool _valid = false;
    };

    struct CpuTransportEmitter
    {
        uint _scene_light_index = 0xffffffffu;
        uint _source_triangle_index = 0xffffffffu;
        uint _material_index = kNoCpuTraceMaterial;
        float3 _radiance = float3(0.0f, 0.0f, 0.0f);
        float _area = 0.0f;
        SampleLightData _light{};
        bool _is_triangle = false;
        bool _is_double_sided = false;
    };

    // Borrows a completed immutable scene for the duration of synchronous adapter calls.
    // Environment radiance is explicit per request and is never read from Scene or GPU state.
    struct CpuTransportSceneAccess
    {
        const CpuTraceScene *_scene = nullptr;
        Vector<CpuTransportEmitter> _emitters;
        Vector<uint> _triangle_emitter_indices;
        float3 _constant_environment = float3(0.0f, 0.0f, 0.0f);
        bool _environment_enabled = false;
        u64 _snapshot_revision = 0u;
        float _material_mip_bias = 0.0f;
        CpuTransportLightProfile _light_profile = CpuTransportLightProfile::kReferenceUniform;
        Vector<CpuLightSamplingData> _sampling_table;
        Vector<uint> _directional_emitters;
        std::optional<CpuEnvironmentSnapshot> _environment_snapshot;

        std::span<const CpuTransportEmitter> Emitters() const { return _emitters; }
    };

    AILU_API bool BuildCpuTransportSceneAccess(const CpuTraceScene &scene, const float3 &constant_environment,
                                               bool environment_enabled, CpuTransportSceneAccess &access, String &error, float material_mip_bias = 0.0f);
    AILU_API bool BuildCpuTransportSceneAccess(const CpuTraceScene &scene, const float3 &constant_environment,
                                               bool environment_enabled, CpuTransportSceneAccess &access, String &error,
                                               const CpuTransportSceneOptions &options);
    AILU_API CpuTransportPathHit TraceClosest(const CpuTransportSceneAccess &access, const CpuTraceRay &ray);
    AILU_API bool IsOccluded(const CpuTransportSceneAccess &access, const float3 &origin, const float3 &direction,
                             float max_t, uint mask = 0xffffffffu);
    AILU_API CpuTransportLightSample SampleLight(const CpuTransportSceneAccess &access, const float3 &position,
                                                 float selection_u, const float2 &shape_u);
    AILU_API CpuTransportLightSample SampleLightByIndex(const CpuTransportSceneAccess &access, uint emitter_index,
                                                        const float3 &position, const float2 &shape_u, bool independent = false);
    AILU_API float LightSelectionPmf(const CpuTransportSceneAccess &access, uint emitter_index);
    AILU_API float3 EvaluateDirectionalMiss(const CpuTransportSceneAccess &access, const float3 &direction, float bsdf_pdf, bool carry_mis);
    // Includes the light-selection PMF and conditional solid-angle density. Delta emitters return their selection PMF.
    AILU_API float PdfLightForHit(const CpuTransportSceneAccess &access, const float3 &position,
                                  const CpuTransportPathHit &hit);
    AILU_API CpuTransportEnvironmentSample SampleEnvironment(const CpuTransportSceneAccess &access, const float2 &u);
    AILU_API CpuTransportEnvironmentSample SampleEnvironment(const CpuTransportSceneAccess &access, RandomState &random_state);
    AILU_API float3 EvaluateEnvironment(const CpuTransportSceneAccess &access, const float3 &direction);
    AILU_API float PdfEnvironment(const CpuTransportSceneAccess &access, const float3 &direction);
}
