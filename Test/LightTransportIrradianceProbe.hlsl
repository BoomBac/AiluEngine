#pragma kernel LightTransportIrradianceProbe

#include "light_transport/shared_math.hlsli"
#include "light_transport/irradiance_types.hlsli"

struct ProbeScene
{
    uint _tag;
};

IrradiancePathHit ProbeTraceClosest(ProbeScene scene, Vec3 origin, Vec3 direction, float maximum_distance)
{
    IrradiancePathHit hit = (IrradiancePathHit)0;
    if (origin.z < 0.5f)
    {
        hit._kind = kIrradianceHitSurface;
        hit._surface._position = Vec3(0.0f, 0.0f, 1.0f);
        hit._surface._geometric_normal = Vec3(0.0f, 0.0f, -1.0f);
        hit._surface._shading_normal = Vec3(0.0f, 0.0f, -1.0f);
        hit._surface._material_index = 0u;
        hit._distance = 1.0f;
    }
    else if (direction.z < 0.0f && maximum_distance > 0.0f)
    {
        hit._kind = kIrradianceHitAnalyticLight;
        hit._light_index = 0u;
        hit._distance = 1.0f;
        hit._radiance = Vec3(0.0f, 2.0f, 0.0f);
    }
    else
    {
        hit._kind = kIrradianceHitMiss;
    }
    return hit;
}

bool ProbeTraceAny(ProbeScene scene, Vec3 origin, Vec3 direction, float maximum_distance)
{
    return false;
}

IrradianceSurface ProbeLoadSurface(ProbeScene scene, IrradiancePathHit hit)
{
    return hit._surface;
}

IrradianceMaterial ProbeLoadMaterial(ProbeScene scene, UInt material_index)
{
    IrradianceMaterial material = (IrradianceMaterial)0;
    material._albedo = Vec3(1.0f, 1.0f, 1.0f);
    material._roughness = 1.0f;
    material._metallic = 0.0f;
    material._supported = material_index == 0u;
    return material;
}

IrradianceLightSample ProbeSampleLight(ProbeScene scene, Vec3 position, Vec3 normal, float selection, Vec2 sample_uv)
{
    IrradianceLightSample light = (IrradianceLightSample)0;
    light._light_index = 0u;
    light._direction = Vec3(0.0f, 0.0f, -1.0f);
    light._radiance = Vec3(2.0f, 0.0f, 0.0f);
    light._pdf = 1.0f;
    light._distance = 1.0f;
    light._is_delta = true;
    light._valid = true;
    return light;
}

float ProbePdfLightHit(ProbeScene scene, Vec3 origin, IrradiancePathHit hit)
{
    return hit._kind == kIrradianceHitAnalyticLight ? 0.0f : 0.0f;
}

IrradianceEnvironmentSample ProbeSampleEnvironment(ProbeScene scene, Vec2 sample_uv)
{
    return (IrradianceEnvironmentSample)0;
}

Vec3 ProbeEvaluateEnvironment(ProbeScene scene, Vec3 direction)
{
    return Vec3(0.0f, 0.0f, 0.0f);
}

float ProbePdfEnvironment(ProbeScene scene, Vec3 direction)
{
    return 0.0f;
}

#define LT_IRRADIANCE_CONTEXT_PARAMETER ProbeScene context
#define LT_IRRADIANCE_CONTEXT context
#define LT_IRRADIANCE_TRACE_CLOSEST ProbeTraceClosest
#define LT_IRRADIANCE_TRACE_ANY ProbeTraceAny
#define LT_IRRADIANCE_LOAD_SURFACE ProbeLoadSurface
#define LT_IRRADIANCE_LOAD_MATERIAL ProbeLoadMaterial
#define LT_IRRADIANCE_SAMPLE_LIGHT ProbeSampleLight
#define LT_IRRADIANCE_PDF_LIGHT_HIT ProbePdfLightHit
#define LT_IRRADIANCE_SAMPLE_ENVIRONMENT ProbeSampleEnvironment
#define LT_IRRADIANCE_EVALUATE_ENVIRONMENT ProbeEvaluateEnvironment
#define LT_IRRADIANCE_PDF_ENVIRONMENT ProbePdfEnvironment
#include "light_transport/irradiance_integrator.hlsli"

RWStructuredBuffer<float4> g_output : register(u0);

[numthreads(1, 1, 1)]
void LightTransportIrradianceProbe(uint3 dispatch_id : SV_DispatchThreadID)
{
    ProbeScene scene;
    scene._tag = 0u;
    const IrradianceSingleSampleResult result = IntegrateSingleBounceIndirectSample(
        scene, Vec3(0.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 0.0f, 1.0f),
        0u, 17u, 0u, 123u, kIrradianceProfileLambertReference, false, 10.0f, 1e-4f);
    g_output[0] = float4(result._irradiance.x, result._irradiance.y, result._irradiance.z,
                         result._valid ? 1.0f : 0.0f);
    g_output[1] = float4(result._initial_hit._kind, result._terminal_hit._kind,
                         result._light_index, result._light_pdf);
}

#undef LT_IRRADIANCE_CONTEXT_PARAMETER
#undef LT_IRRADIANCE_CONTEXT
#undef LT_IRRADIANCE_TRACE_CLOSEST
#undef LT_IRRADIANCE_TRACE_ANY
#undef LT_IRRADIANCE_LOAD_SURFACE
#undef LT_IRRADIANCE_LOAD_MATERIAL
#undef LT_IRRADIANCE_SAMPLE_LIGHT
#undef LT_IRRADIANCE_PDF_LIGHT_HIT
#undef LT_IRRADIANCE_SAMPLE_ENVIRONMENT
#undef LT_IRRADIANCE_EVALUATE_ENVIRONMENT
#undef LT_IRRADIANCE_PDF_ENVIRONMENT
