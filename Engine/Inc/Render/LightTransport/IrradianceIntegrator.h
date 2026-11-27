#pragma once

#include "Render/LightTransport/CpuTransportSceneAccess.h"

#include <span>

namespace Ailu::Render::LightTransport
{
    enum class ECpuIrradianceProfile : u32
    {
        kLambertReference,
        kOpaqueGgxSingleSurfaceScatter,
        kStandardSurface
    };

    struct CpuIrradianceReceiver
    {
        float3 _position = float3(0.0f, 0.0f, 0.0f);
        float3 _geometric_normal = float3(0.0f, 0.0f, 1.0f);
        float3 _shading_normal = float3(0.0f, 0.0f, 1.0f);
        uint _material_index = kNoCpuTraceMaterial;
    };

    struct CpuIrradianceSettings
    {
        ECpuIrradianceProfile _profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        uint _seed = 0u;
        uint _sample_begin = 0u;
        uint _sample_count = 0u;
        float _max_distance = 10000.0f;
        float _ray_offset = 1e-4f;
        bool _environment_nee = true;
    };

    struct CpuTransportDiagnostic
    {
        uint _stable_id = 0u;
        uint _sample_index = 0u;
        CpuTraceRay _initial_ray;
        CpuTransportPathHit _initial_hit;
        CpuTraceRay _secondary_ray;
        CpuTransportPathHit _secondary_hit;
        uint _light_index = 0xffffffffu;
        float _light_pdf = 0.0f;
        float _light_selection_pmf = 0.0f;
        float _light_conditional_pdf = 0.0f;
        float _bsdf_pdf = 0.0f;
        float _mis_weight = 0.0f;
        float _nee_mis_weight = 0.0f;
        float _environment_nee_mis_weight = 0.0f;
        float _terminal_mis_weight = 0.0f;
        float3 _nee_contribution = float3(0.0f, 0.0f, 0.0f);
        float3 _terminal_contribution = float3(0.0f, 0.0f, 0.0f);
        float3 _contribution = float3(0.0f, 0.0f, 0.0f);
    };

    struct CpuIrradianceResult
    {
        float3 _irradiance = float3(0.0f, 0.0f, 0.0f);
        double _sum[3]{};
        uint _sample_count = 0u;
        bool _success = false;
        String _error;
    };

    AILU_API CpuIrradianceResult IntegrateHemisphereConstantEnvironment(const CpuIrradianceReceiver &receiver,
                                                                          float3 incident_radiance,
                                                                          uint stable_id,
                                                                          const CpuIrradianceSettings &settings);

    AILU_API CpuIrradianceResult IntegrateSingleBounceIndirect(const CpuTransportSceneAccess &scene_access,
                                                               const CpuIrradianceReceiver &receiver,
                                                               uint stable_id,
                                                               const CpuIrradianceSettings &settings,
                                                               std::span<CpuTransportDiagnostic> diagnostics = {});

    AILU_API float3 EvaluateLambertReference(float3 albedo, float3 incident_radiance);
}
