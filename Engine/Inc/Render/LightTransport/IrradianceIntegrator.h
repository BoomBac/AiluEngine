#pragma once

#include "Render/LightTransport/CpuTransportSceneAccess.h"

#include <span>

namespace Ailu::Render::LightTransport
{
    enum class ECpuIrradianceProfile : u32
    {
        kLambertReference,
        kOpaqueGgxSingleSurfaceScatter
    };

    struct CpuIrradianceReceiver
    {
        Vec3 _position = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _geometric_normal = Vec3(0.0f, 0.0f, 1.0f);
        Vec3 _shading_normal = Vec3(0.0f, 0.0f, 1.0f);
        UInt _material_index = kNoCpuTraceMaterial;
    };

    struct CpuIrradianceSettings
    {
        ECpuIrradianceProfile _profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        UInt _seed = 0u;
        UInt _sample_begin = 0u;
        UInt _sample_count = 0u;
        float _max_distance = 10000.0f;
        float _ray_offset = 1e-4f;
        bool _environment_nee = true;
    };

    struct CpuTransportDiagnostic
    {
        UInt _stable_id = 0u;
        UInt _sample_index = 0u;
        CpuTraceRay _initial_ray;
        CpuTransportPathHit _initial_hit;
        CpuTraceRay _secondary_ray;
        CpuTransportPathHit _secondary_hit;
        UInt _light_index = 0xffffffffu;
        float _light_pdf = 0.0f;
        float _light_selection_pmf = 0.0f;
        float _light_conditional_pdf = 0.0f;
        float _bsdf_pdf = 0.0f;
        float _mis_weight = 0.0f;
        float _nee_mis_weight = 0.0f;
        float _environment_nee_mis_weight = 0.0f;
        float _terminal_mis_weight = 0.0f;
        Vec3 _nee_contribution = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _terminal_contribution = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _contribution = Vec3(0.0f, 0.0f, 0.0f);
    };

    struct CpuIrradianceResult
    {
        Vec3 _irradiance = Vec3(0.0f, 0.0f, 0.0f);
        double _sum[3]{};
        UInt _sample_count = 0u;
        bool _success = false;
        String _error;
    };

    AILU_API CpuIrradianceResult IntegrateHemisphereConstantEnvironment(const CpuIrradianceReceiver &receiver,
                                                                          Vec3 incident_radiance,
                                                                          UInt stable_id,
                                                                          const CpuIrradianceSettings &settings);

    AILU_API CpuIrradianceResult IntegrateSingleBounceIndirect(const CpuTransportSceneAccess &scene_access,
                                                               const CpuIrradianceReceiver &receiver,
                                                               UInt stable_id,
                                                               const CpuIrradianceSettings &settings,
                                                               std::span<CpuTransportDiagnostic> diagnostics = {});

    AILU_API Vec3 EvaluateLambertReference(Vec3 albedo, Vec3 incident_radiance);
}
