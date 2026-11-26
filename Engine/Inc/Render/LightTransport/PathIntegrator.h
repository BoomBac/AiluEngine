#pragma once

#include "Render/LightTransport/IrradianceIntegrator.h"

namespace Ailu::Render::LightTransport
{
    enum class ECpuPathIntegratorMode : UInt
    {
        kPathRadiance,
        kSingleBounceIndirect,
        kDirectIrradiance,
        kFullIrradiance
    };

    struct CpuPathIntegratorSettings
    {
        ECpuPathIntegratorMode _mode = ECpuPathIntegratorMode::kPathRadiance;
        ECpuIrradianceProfile _profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        UInt _seed = 0u;
        UInt _sample_begin = 0u;
        UInt _sample_count = 1u;
        UInt _max_scatter_depth = 3u;
        float _max_distance = 10000.0f;
        float _ray_offset = 1e-4f;
        bool _environment_nee = true;
    };

    struct CpuPathIntegratorResult
    {
        Vec3 _radiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _direct_radiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _indirect_radiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _direct_irradiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _indirect_irradiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _irradiance = Vec3(0.0f, 0.0f, 0.0f);
        double _sum[3]{};
        UInt _sample_count = 0u;
        // Last-sample diagnostics for the shared path loop; the legacy SingleBounceIndirect entry leaves these zero.
        // The loop count includes the synthetic receiver in Direct/Full modes; the request budget excludes it.
        UInt _scatter_count = 0u;
        UInt _final_rng_state = 0u;
        bool _success = false;
        String _error;
    };

    // Camera/path radiance uses the shared path loop and keeps radiance units.
    AILU_API CpuPathIntegratorResult IntegratePathRadiance(const CpuTransportSceneAccess &scene_access,
                                                            const CpuTraceRay &ray, UInt stable_id,
                                                            const CpuPathIntegratorSettings &settings);

    // Irradiance modes use a synthetic unit-BSDF receiver, so receiver albedo does not affect the result.
    AILU_API CpuPathIntegratorResult IntegrateSurfaceIrradiance(const CpuTransportSceneAccess &scene_access,
                                                                 const CpuIrradianceReceiver &receiver,
                                                                 UInt stable_id,
                                                                 const CpuPathIntegratorSettings &settings);
}
