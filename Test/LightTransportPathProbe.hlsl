#ifndef LT_PROBE_DXR
#pragma kernel LightTransportPathProbe
#endif

#include "hlsl/light_transport/shared_math.hlsli"
#include "hlsl/light_transport/opaque_bsdf.hlsli"
#include "hlsl/light_transport/irradiance_types.hlsli"
#include "hlsl/light_transport/path_types.hlsli"
#include "hlsl/light_transport/transport_step.hlsli"

struct ProbeTriangle
{
    Vec3 _p0;
    Vec3 _p1;
    Vec3 _p2;
    Vec3 _albedo;
    float _roughness;
    float _metallic;
};

struct ProbeScene
{
    UInt _profile;
    UInt _mode;
    UInt _receiver_index;
    bool _environment_nee;
    Vec3 _receiver_position;
    Vec3 _receiver_normal;
    Vec3 _environment;
};

StructuredBuffer<ProbeTriangle> g_triangles : register(t0);
RWStructuredBuffer<UInt> g_output : register(u0);
#ifdef LT_PROBE_DXR
RaytracingAccelerationStructure g_scene : register(t1);
#endif

static const UInt kProbeTriangleCount = 4u;
static const UInt kProbeSamplesPerProfile = 64u;
static const UInt kProbeProfileCount = 2u;
static const UInt kProbeReceiverPointCount = 4u;
static const UInt kProbeReceiverModeCount = 3u;
static const UInt kProbePathModeCount = 2u;
static const UInt kProbeWordsPerRecord = 24u;
static const UInt kProbeStableId = 0x13579bdu;
static const UInt kProbeSeed = 0x2468ace0u;
static const UInt kProbeMaxDepth = 2u;

struct ProbeTriangleHit
{
    float _distance;
    float _bary_u;
    float _bary_v;
    UInt _triangle_index;
    UInt _front_face;
    Vec3 _geometric_normal;
};

#ifndef LT_PROBE_DXR
ProbeTriangleHit ProbeIntersectTriangle(Vec3 origin, Vec3 direction, ProbeTriangle triangle_data, UInt triangle_index,
                                        float closest_distance)
{
    ProbeTriangleHit hit = (ProbeTriangleHit)0;
    const Vec3 edge1 = triangle_data._p1 - triangle_data._p0;
    const Vec3 edge2 = triangle_data._p2 - triangle_data._p0;
    const Vec3 p = LT_Cross(direction, edge2);
    const float determinant = LT_Dot(edge1, p);
    if (abs(determinant) <= 1e-7f)
        return hit;
    const float inverse_determinant = 1.0f / determinant;
    const Vec3 t = origin - triangle_data._p0;
    const float u = LT_Dot(t, p) * inverse_determinant;
    if (u < 0.0f || u > 1.0f)
        return hit;
    const Vec3 q = LT_Cross(t, edge1);
    const float v = LT_Dot(direction, q) * inverse_determinant;
    if (v < 0.0f || u + v > 1.0f)
        return hit;
    const float distance = LT_Dot(edge2, q) * inverse_determinant;
    if (distance <= 1e-5f || distance >= closest_distance)
        return hit;
    hit._distance = distance;
    hit._bary_u = u;
    hit._bary_v = v;
    hit._triangle_index = triangle_index;
    hit._geometric_normal = LT_Normalize(LT_Cross(edge1, edge2));
    hit._front_face = determinant > 0.0f ? 1u : 0u;
    return hit;
}

ProbeTriangleHit ProbeTraceClosestTriangle(Vec3 origin, Vec3 direction)
{
    ProbeTriangleHit closest = (ProbeTriangleHit)0;
    closest._distance = 1e20f;
    closest._triangle_index = 0xffffffffu;
    [loop]
    for (UInt triangle_index = 0u; triangle_index < kProbeTriangleCount; ++triangle_index)
    {
        const ProbeTriangleHit candidate = ProbeIntersectTriangle(origin, direction, g_triangles[triangle_index],
                                                                  triangle_index, closest._distance);
        if (candidate._distance > 0.0f)
            closest = candidate;
    }
    return closest;
}
#else
[shader("closesthit")]
void ProbeClosestHit(inout ProbeTriangleHit hit, BuiltInTriangleIntersectionAttributes attributes)
{
    hit._distance = RayTCurrent();
    hit._bary_u = attributes.barycentrics.x;
    hit._bary_v = attributes.barycentrics.y;
    hit._triangle_index = PrimitiveIndex(); // BLAS vertex stream preserves packed source triangle order.
    const ProbeTriangle triangle_data = g_triangles[hit._triangle_index];
    hit._geometric_normal = LT_Normalize(LT_Cross(triangle_data._p1 - triangle_data._p0, triangle_data._p2 - triangle_data._p0));
    // The portable contract uses world winding, independent of the instance's raster front-face convention.
    hit._front_face = LT_Dot(WorldRayDirection(), hit._geometric_normal) < 0.0f ? 1u : 0u;
}

[shader("miss")]
void ProbeMiss(inout ProbeTriangleHit hit)
{
    hit._triangle_index = 0xffffffffu;
}

ProbeTriangleHit ProbeTraceClosestTriangle(Vec3 origin, Vec3 direction)
{
    ProbeTriangleHit hit = (ProbeTriangleHit)0;
    hit._distance = 1e20f;
    hit._triangle_index = 0xffffffffu;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 1e-5f;
    ray.TMax = 10000.0f;
    TraceRay(g_scene, RAY_FLAG_FORCE_OPAQUE, 0xffu, 0u, 0u, 0u, ray, hit);
    return hit;
}
#endif

Vec3 ProbeGetReceiverPosition(UInt receiver_index)
{
    if (receiver_index == 0u) return Vec3(0.0f, 0.0f, 0.0f);
    if (receiver_index == 1u) return Vec3(0.95f, 0.0f, 0.0f);
    if (receiver_index == 2u) return Vec3(0.0f, 0.0f, -0.25f);
    return Vec3(1.1f, 0.0f, 0.0f);
}

LtPathHit ProbeTraceClosest(ProbeScene scene, Vec3 origin, Vec3 direction)
{
    LtPathHit result = (LtPathHit)0;
    result._kind = kLtPathMiss;
    result._surface_token = 0xffffffffu;
    result._light_index = 0xffffffffu;
    result._distance = 1e20f;
    result._light_pdf = 0.0f;
    result._opacity = 1.0f;
    result._position = Vec3(0.0f, 0.0f, 0.0f);
    result._geometric_normal = Vec3(0.0f, 0.0f, 1.0f);
    result._shading_normal = Vec3(0.0f, 0.0f, 1.0f);
    result._albedo = Vec3(0.0f, 0.0f, 0.0f);
    result._radiance = Vec3(0.0f, 0.0f, 0.0f);
    result._emission = Vec3(0.0f, 0.0f, 0.0f);
    result._is_glass = false;
    result._is_emissive_light = false;
    result._front_face = 0u;

    const Vec3 receiver_delta = origin - scene._receiver_position;
    if ((scene._mode == 1u || scene._mode == 2u) && LT_Dot(receiver_delta, receiver_delta) < 1e-12f)
    {
        result._kind = kLtPathSurface;
        result._surface_token = 0xffffffffu;
        result._distance = 0.0f;
        result._position = scene._receiver_position;
        result._geometric_normal = scene._receiver_normal;
        result._shading_normal = scene._receiver_normal;
        result._albedo = Vec3(kTransportPi, kTransportPi, kTransportPi);
        return result;
    }

    const ProbeTriangleHit triangle_hit = ProbeTraceClosestTriangle(origin, direction);
    if (triangle_hit._triangle_index != 0xffffffffu)
    {
        const ProbeTriangle triangle_data = g_triangles[triangle_hit._triangle_index];
        result._kind = kLtPathSurface;
        result._surface_token = triangle_hit._triangle_index;
        result._distance = triangle_hit._distance;
        result._position = origin + direction * triangle_hit._distance;
        result._geometric_normal = triangle_hit._geometric_normal;
        result._front_face = triangle_hit._front_face;
        result._shading_normal = triangle_hit._front_face != 0u
            ? triangle_hit._geometric_normal : -triangle_hit._geometric_normal;
        result._albedo = triangle_data._albedo;
        result._emission = Vec3(0.0f, 0.0f, 0.0f);
    }
    return result;
}

#ifdef LT_PROBE_DXR
// Preserve this adapter boundary: DXC -Od otherwise miscompiles its returned state across TraceRay in the caller's loop.
[noinline]
#endif
LtPathScatterStep ProbeEvaluateScatter(ProbeScene scene, LtPathHit hit, Vec3 outgoing,
                                       UInt depth, inout RandomState random_state)
{
    LtPathScatterStep result = (LtPathScatterStep)0;
    result._direct_lighting = Vec3(0.0f, 0.0f, 0.0f);
    result._ray_origin = Vec3(0.0f, 0.0f, 0.0f);
    result._ray_direction = Vec3(0.0f, 0.0f, 1.0f);
    result._throughput_weight = Vec3(0.0f, 0.0f, 0.0f);
    result._next_medium_sigma_a = Vec3(0.0f, 0.0f, 0.0f);
    result._bsdf_pdf = 0.0f;
    result._valid = false;
    result._carry_mis = false;
    result._is_transmission = false;

    Vec3 normal = hit._shading_normal;
    if (LT_Dot(normal, outgoing) <= 0.0f)
        normal = hit._geometric_normal;
    const bool synthetic_receiver = hit._surface_token == 0xffffffffu;
    Vec3 direct_lighting = Vec3(0.0f, 0.0f, 0.0f);
    if (scene._environment_nee)
    {
        const float environment_u = SampleUnit(random_state);
        const float environment_v = SampleUnit(random_state);
        const float environment_z = 1.0f - 2.0f * environment_u;
        const float environment_radius = LT_Sqrt(LT_Max(0.0f, 1.0f - environment_z * environment_z));
        const float environment_phi = 2.0f * kTransportPi * environment_v;
        const Vec3 environment_direction = Vec3(environment_radius * LT_Cos(environment_phi),
            environment_radius * LT_Sin(environment_phi), environment_z);
        const float environment_pdf = 1.0f / (4.0f * kTransportPi);
        const float cosine = LT_Max(LT_Dot(normal, environment_direction), 0.0f);
        if (cosine > 0.0f)
        {
            float environment_bsdf_pdf = 0.0f;
            Vec3 environment_bsdf;
            if (synthetic_receiver || scene._profile == 0u)
            {
                environment_bsdf = hit._albedo * (1.0f / kTransportPi);
                environment_bsdf_pdf = PdfCosineHemisphere(cosine);
            }
            else
            {
                OpaqueMaterial material;
                material._albedo = hit._albedo;
                material._roughness = 0.5f;
                material._metallic = 0.0f;
                const OpaqueBsdfEval evaluation = EvaluateOpaqueBsdf(normal, outgoing, environment_direction, material);
                environment_bsdf = evaluation._value;
                environment_bsdf_pdf = evaluation._pdf;
            }
            const float side = LT_Dot(hit._geometric_normal, environment_direction) >= 0.0f ? 1.0f : -1.0f;
            const Vec3 shadow_origin = hit._position + hit._geometric_normal * (side * 1e-4f);
            const LtPathHit blocker = ProbeTraceClosest(scene, shadow_origin, environment_direction);
            if (blocker._kind == kLtPathMiss)
            {
                const float mis_weight = PowerHeuristic(environment_pdf, environment_bsdf_pdf);
                direct_lighting = TransportNeeContribution(scene._environment, environment_bsdf, cosine,
                                                           environment_pdf, mis_weight);
            }
        }
    }
    Vec3 direction;
    Vec3 weight;
    float pdf = 0.0f;
    if (synthetic_receiver || scene._profile == 0u)
    {
        const float sample_u = SampleUnit(random_state);
        const float sample_v = SampleUnit(random_state);
        direction = SampleCosineHemisphere(normal, Vec2(sample_u, sample_v));
        weight = hit._albedo;
        pdf = PdfCosineHemisphere(LT_Dot(normal, direction));
    }
    else
    {
        OpaqueMaterial material;
        material._albedo = hit._albedo;
        material._roughness = 0.5f;
        material._metallic = 0.0f;
        const float select_u = SampleUnit(random_state);
        const float sample_u = SampleUnit(random_state);
        const float sample_v = SampleUnit(random_state);
        const OpaqueBsdfSample sample = SampleOpaqueBsdf(normal, outgoing, material, select_u, sample_u, sample_v);
        const float legacy_extra_bsdf_sample = SampleUnit(random_state);
        direction = sample._wi;
        weight = sample._weight;
        pdf = sample._pdf;
        if (!sample._valid || sample._is_delta)
            return result;
    }
    if (pdf <= 1e-7f || !all(isfinite(direction)) || !all(isfinite(weight)))
        return result;

    const float side = LT_Dot(hit._geometric_normal, direction) >= 0.0f ? 1.0f : -1.0f;
    result._direct_lighting = direct_lighting;
    result._ray_origin = hit._position + hit._geometric_normal * (side * 1e-4f);
    result._ray_direction = direction;
    result._throughput_weight = weight;
    result._bsdf_pdf = pdf;
    result._valid = true;
    result._carry_mis = true;
    return result;
}

Vec3 ProbeMissContribution(ProbeScene scene, Vec3 throughput, Vec3 direction,
                           float previous_bsdf_pdf, bool has_previous_bsdf_sample)
{
    float mis_weight = 1.0f;
    if (scene._environment_nee && has_previous_bsdf_sample)
        mis_weight = PowerHeuristic(previous_bsdf_pdf, 1.0f / (4.0f * kTransportPi));
    return throughput * scene._environment * mis_weight;
}

Vec3 ProbeOffsetOrigin(ProbeScene scene, LtPathHit hit, Vec3 direction)
{
    const float side = LT_Dot(hit._geometric_normal, direction) >= 0.0f ? 1.0f : -1.0f;
    return hit._position + hit._geometric_normal * (side * 1e-4f);
}

#define LT_PATH_CONTEXT_PARAMETER ProbeScene scene
#define LT_PATH_CONTEXT scene
#define LT_PATH_RNG_TYPE RandomState
#define LT_PATH_SAMPLE_UNIT SampleUnit
#define LT_PATH_TRACE_CLOSEST ProbeTraceClosest
#define LT_PATH_EVALUATE_SCATTER ProbeEvaluateScatter
#define LT_PATH_MISS_CONTRIBUTION ProbeMissContribution
#define LT_PATH_OFFSET_ORIGIN ProbeOffsetOrigin
#define LT_PATH_CLASSIFY_DIRECT(context, state, event_kind) \
    (scene._mode == 0u ? (state)._depth == 0u : (state)._depth <= 1u)
#define LT_PATH_CAPTURE_GUIDES 1
#include "hlsl/light_transport/path_integrator.hlsli"
#undef LT_PATH_CAPTURE_GUIDES
#undef LT_PATH_CONTEXT_PARAMETER
#undef LT_PATH_CONTEXT
#undef LT_PATH_RNG_TYPE
#undef LT_PATH_SAMPLE_UNIT
#undef LT_PATH_TRACE_CLOSEST
#undef LT_PATH_EVALUATE_SCATTER
#undef LT_PATH_MISS_CONTRIBUTION
#undef LT_PATH_OFFSET_ORIGIN
#undef LT_PATH_CLASSIFY_DIRECT

IrradiancePathHit ProbeTraceIrradianceClosest(ProbeScene scene, Vec3 origin, Vec3 direction, float maximum_distance)
{
    IrradiancePathHit result = (IrradiancePathHit)0;
    const LtPathHit path_hit = ProbeTraceClosest(scene, origin, direction);
    result._kind = path_hit._kind == kLtPathSurface ? kIrradianceHitSurface : kIrradianceHitMiss;
    result._surface._position = path_hit._position;
    result._surface._geometric_normal = path_hit._geometric_normal;
    result._surface._shading_normal = path_hit._shading_normal;
    result._surface._material_index = 0u;
    result._surface._triangle_index = path_hit._surface_token;
    result._surface._source_triangle_index = path_hit._surface_token;
    result._surface._front_face = path_hit._front_face != 0u;
    result._primitive_index = 0u;
    result._triangle_index = path_hit._surface_token;
    result._source_triangle_index = path_hit._kind == kLtPathSurface ? path_hit._surface_token : 0xffffffffu;
    result._barycentrics = Vec2(0.0f, 0.0f);
    result._front_face = path_hit._front_face != 0u;
    if (path_hit._kind == kLtPathSurface)
    {
        const ProbeTriangleHit triangle_hit = ProbeTraceClosestTriangle(origin, direction);
        result._barycentrics = Vec2(triangle_hit._bary_u, triangle_hit._bary_v);
        result._surface._barycentrics = result._barycentrics;
    }
    result._distance = path_hit._distance;
    result._light_index = 0xffffffffu;
    result._radiance = Vec3(0.0f, 0.0f, 0.0f);
    return result;
}

bool ProbeTraceIrradianceAny(ProbeScene scene, Vec3 origin, Vec3 direction, float maximum_distance)
{
    const LtPathHit hit = ProbeTraceClosest(scene, origin, direction);
    return hit._kind == kLtPathSurface && hit._distance < maximum_distance;
}

IrradianceSurface ProbeLoadIrradianceSurface(ProbeScene scene, IrradiancePathHit hit)
{
    return hit._surface;
}

IrradianceMaterial ProbeLoadIrradianceMaterial(ProbeScene scene, UInt material_index)
{
    IrradianceMaterial material = (IrradianceMaterial)0;
    material._albedo = Vec3(0.7f, 0.15f, 0.05f);
    material._emission = Vec3(0.0f, 0.0f, 0.0f);
    material._roughness = 0.5f;
    material._metallic = 0.0f;
    material._supported = material_index == 0u;
    return material;
}

IrradianceLightSample ProbeSampleIrradianceLight(ProbeScene scene, Vec3 position, Vec3 normal,
                                                float selection, Vec2 sample_uv)
{
    IrradianceLightSample light = (IrradianceLightSample)0;
    light._light_index = 0xffffffffu;
    light._valid = false;
    return light;
}

float ProbePdfIrradianceLightHit(ProbeScene scene, Vec3 position, IrradiancePathHit hit)
{
    return 0.0f;
}

IrradianceEnvironmentSample ProbeSampleIrradianceEnvironment(ProbeScene scene, Vec2 sample_uv)
{
    IrradianceEnvironmentSample sample = (IrradianceEnvironmentSample)0;
    if (!scene._environment_nee)
        return sample;
    const float z = 1.0f - 2.0f * sample_uv.x;
    const float radius = LT_Sqrt(LT_Max(0.0f, 1.0f - z * z));
    const float phi = 2.0f * kTransportPi * sample_uv.y;
    sample._direction = Vec3(radius * LT_Cos(phi), radius * LT_Sin(phi), z);
    sample._radiance = scene._environment;
    sample._pdf = 1.0f / (4.0f * kTransportPi);
    sample._valid = true;
    return sample;
}

Vec3 ProbeEvaluateIrradianceEnvironment(ProbeScene scene, Vec3 direction)
{
    return scene._environment;
}

float ProbePdfIrradianceEnvironment(ProbeScene scene, Vec3 direction)
{
    return scene._environment_nee ? 1.0f / (4.0f * kTransportPi) : 0.0f;
}

#define LT_IRRADIANCE_CONTEXT_PARAMETER ProbeScene scene
#define LT_IRRADIANCE_CONTEXT scene
#define LT_IRRADIANCE_TRACE_CLOSEST ProbeTraceIrradianceClosest
#define LT_IRRADIANCE_TRACE_ANY ProbeTraceIrradianceAny
#define LT_IRRADIANCE_LOAD_SURFACE ProbeLoadIrradianceSurface
#define LT_IRRADIANCE_LOAD_MATERIAL ProbeLoadIrradianceMaterial
#define LT_IRRADIANCE_SAMPLE_LIGHT ProbeSampleIrradianceLight
#define LT_IRRADIANCE_PDF_LIGHT_HIT ProbePdfIrradianceLightHit
#define LT_IRRADIANCE_SAMPLE_ENVIRONMENT ProbeSampleIrradianceEnvironment
#define LT_IRRADIANCE_EVALUATE_ENVIRONMENT ProbeEvaluateIrradianceEnvironment
#define LT_IRRADIANCE_PDF_ENVIRONMENT ProbePdfIrradianceEnvironment
#include "hlsl/light_transport/irradiance_integrator.hlsli"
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

#ifdef LT_PROBE_DXR
[shader("raygeneration")]
void ProbeRayGen()
{
    const UInt sample_index = DispatchRaysIndex().x;
#else
[numthreads(64, 1, 1)]
void LightTransportPathProbe(uint3 dispatch_id : SV_DispatchThreadID)
{
    const UInt sample_index = dispatch_id.x;
#endif
    if (sample_index >= kProbeSamplesPerProfile)
        return;

    const Vec3 ray_origin = Vec3(0.05f, 0.1f, 0.5f);
    const Vec3 ray_direction = Vec3(0.0f, 0.0f, 1.0f);
    [loop]
    for (UInt profile = 0u; profile < 2u; ++profile)
    {
        ProbeScene scene = (ProbeScene)0;
        scene._profile = profile;
        scene._mode = 0u;
        scene._receiver_index = 0u;
        scene._environment_nee = false;
        scene._receiver_position = Vec3(0.0f, 0.0f, 0.0f);
        scene._receiver_normal = Vec3(0.0f, 0.0f, 1.0f);
        scene._environment = Vec3(0.25f, 0.5f, 1.0f);
        RandomState random_state = InitSampleSeed(kProbeStableId, sample_index, kProbeSeed);
        const LtPathHit primary_hit = ProbeTraceClosest(scene, ray_origin, ray_direction);
        const LtPathIntegratorResult result = IntegratePath(scene, ray_origin, ray_direction,
                                                            kProbeMaxDepth, random_state);
        const UInt record = 1u + profile * kProbeSamplesPerProfile + sample_index;
        const UInt output = record * kProbeWordsPerRecord;
        g_output[output + 0u] = asuint(result._radiance.x);
        g_output[output + 1u] = asuint(result._radiance.y);
        g_output[output + 2u] = asuint(result._radiance.z);
        g_output[output + 3u] = asuint(result._direct_radiance.x);
        g_output[output + 4u] = asuint(result._direct_radiance.y);
        g_output[output + 5u] = asuint(result._direct_radiance.z);
        g_output[output + 6u] = asuint(result._indirect_radiance.x);
        g_output[output + 7u] = asuint(result._indirect_radiance.y);
        g_output[output + 8u] = asuint(result._indirect_radiance.z);
        g_output[output + 9u] = result._scatter_count;
        g_output[output + 10u] = random_state._seed;
        g_output[output + 11u] = primary_hit._kind;
        g_output[output + 12u] = primary_hit._surface_token;
        g_output[output + 13u] = primary_hit._front_face;
        g_output[output + 14u] = asuint(primary_hit._distance);
        g_output[output + 15u] = asuint(result._first_hit_albedo.x);
        g_output[output + 16u] = asuint(result._first_hit_albedo.y);
        g_output[output + 17u] = asuint(result._first_hit_albedo.z);
        g_output[output + 18u] = asuint(result._first_hit_normal.x);
        g_output[output + 19u] = asuint(result._first_hit_normal.y);
        g_output[output + 20u] = asuint(result._first_hit_normal.z);
        g_output[output + 21u] = asuint(result._first_hit_coverage);
        g_output[output + 22u] = kProbeMaxDepth;
        g_output[output + 23u] = sample_index;
    }

    [loop]
    for (UInt mode_index = 0u; mode_index < 2u; ++mode_index)
    {
        [loop]
        for (UInt receiver_index = 0u; receiver_index < kProbeReceiverPointCount; ++receiver_index)
        {
            ProbeScene scene = (ProbeScene)0;
            scene._profile = 0u;
            scene._mode = mode_index == 0u ? 1u : 2u;
            scene._receiver_index = receiver_index;
            scene._environment_nee = true;
            scene._receiver_position = ProbeGetReceiverPosition(receiver_index);
            scene._receiver_normal = Vec3(0.0f, 0.0f, 1.0f);
            scene._environment = Vec3(0.25f, 0.5f, 1.0f);
            RandomState receiver_random = InitSampleSeed(kProbeStableId, sample_index, kProbeSeed);
            const UInt maximum_depth = mode_index == 0u ? 1u : 3u;
            LtPathIntegratorResult receiver_result = IntegratePath(scene, scene._receiver_position,
                -scene._receiver_normal, maximum_depth, receiver_random);
            if (mode_index == 0u)
            {
                receiver_result._radiance = receiver_result._direct_radiance;
                receiver_result._indirect_radiance = Vec3(0.0f, 0.0f, 0.0f);
            }
            const UInt receiver_record = 1u + kProbePathModeCount * kProbeSamplesPerProfile +
                (mode_index * kProbeReceiverPointCount + receiver_index) * kProbeSamplesPerProfile + sample_index;
            const UInt receiver_output = receiver_record * kProbeWordsPerRecord;
            g_output[receiver_output + 0u] = asuint(receiver_result._radiance.x);
            g_output[receiver_output + 1u] = asuint(receiver_result._radiance.y);
            g_output[receiver_output + 2u] = asuint(receiver_result._radiance.z);
            g_output[receiver_output + 3u] = asuint(receiver_result._direct_radiance.x);
            g_output[receiver_output + 4u] = asuint(receiver_result._direct_radiance.y);
            g_output[receiver_output + 5u] = asuint(receiver_result._direct_radiance.z);
            g_output[receiver_output + 6u] = asuint(receiver_result._indirect_radiance.x);
            g_output[receiver_output + 7u] = asuint(receiver_result._indirect_radiance.y);
            g_output[receiver_output + 8u] = asuint(receiver_result._indirect_radiance.z);
            g_output[receiver_output + 9u] = receiver_result._scatter_count;
            g_output[receiver_output + 10u] = receiver_random._seed;
            g_output[receiver_output + 11u] = receiver_index;
            g_output[receiver_output + 12u] = receiver_result._first_hit_coverage > 0.0f ? 1u : 0u;
            g_output[receiver_output + 13u] = asuint(receiver_result._first_hit_albedo.x);
            g_output[receiver_output + 14u] = asuint(receiver_result._first_hit_normal.z);
            g_output[receiver_output + 15u] = asuint(receiver_result._first_hit_coverage);
            g_output[receiver_output + 16u] = maximum_depth;
            g_output[receiver_output + 17u] = sample_index;
            g_output[receiver_output + 18u] = scene._mode;
            g_output[receiver_output + 19u] = 0u;
            g_output[receiver_output + 20u] = 0u;
            g_output[receiver_output + 21u] = 0u;
            g_output[receiver_output + 22u] = 0u;
            g_output[receiver_output + 23u] = 0u;
        }
    }

    [loop]
    for (UInt receiver_index = 0u; receiver_index < kProbeReceiverPointCount; ++receiver_index)
    {
        ProbeScene scene = (ProbeScene)0;
        scene._profile = 0u;
        scene._mode = 3u;
        scene._receiver_index = receiver_index;
        scene._environment_nee = false;
        scene._receiver_position = ProbeGetReceiverPosition(receiver_index);
        scene._receiver_normal = Vec3(0.0f, 0.0f, 1.0f);
        scene._environment = Vec3(0.25f, 0.5f, 1.0f);
        const IrradianceSingleSampleResult result = IntegrateSingleBounceIndirectSample(
            scene, scene._receiver_position, scene._receiver_normal, scene._receiver_normal, 0u,
            kProbeStableId, sample_index, kProbeSeed, kIrradianceProfileLambertReference, false, 10000.0f, 1e-4f);
        const UInt receiver_record = 1u + kProbeProfileCount * kProbeSamplesPerProfile +
            (2u * kProbeReceiverPointCount + receiver_index) * kProbeSamplesPerProfile + sample_index;
        const UInt receiver_output = receiver_record * kProbeWordsPerRecord;
        g_output[receiver_output + 0u] = asuint(result._irradiance.x);
        g_output[receiver_output + 1u] = asuint(result._irradiance.y);
        g_output[receiver_output + 2u] = asuint(result._irradiance.z);
        g_output[receiver_output + 3u] = 0u;
        g_output[receiver_output + 4u] = 0u;
        g_output[receiver_output + 5u] = 0u;
        g_output[receiver_output + 6u] = asuint(result._irradiance.x);
        g_output[receiver_output + 7u] = asuint(result._irradiance.y);
        g_output[receiver_output + 8u] = asuint(result._irradiance.z);
        g_output[receiver_output + 9u] = result._valid ? 1u : 0u;
        g_output[receiver_output + 10u] = result._initial_hit._kind;
        g_output[receiver_output + 11u] = result._initial_hit._source_triangle_index;
        g_output[receiver_output + 12u] = result._initial_hit._front_face ? 1u : 0u;
        g_output[receiver_output + 13u] = asuint(result._initial_hit._distance);
        g_output[receiver_output + 14u] = result._terminal_hit._kind;
        g_output[receiver_output + 15u] = asuint(result._terminal_mis_weight);
        g_output[receiver_output + 16u] = asuint(result._nee_mis_weight);
        g_output[receiver_output + 17u] = asuint(result._environment_nee_mis_weight);
        g_output[receiver_output + 18u] = receiver_index;
        g_output[receiver_output + 19u] = sample_index;
        g_output[receiver_output + 20u] = 3u;
        g_output[receiver_output + 21u] = asuint(result._initial_hit._barycentrics.x);
        g_output[receiver_output + 22u] = asuint(result._initial_hit._barycentrics.y);
        g_output[receiver_output + 23u] = 0u;
    }

    if (sample_index == 0u)
    {
        ProbeScene scene = (ProbeScene)0;
        scene._profile = 0u;
        scene._environment = Vec3(0.25f, 0.5f, 1.0f);
        const LtPathHit hit = ProbeTraceClosest(scene, ray_origin, ray_direction);
        g_output[0u] = asuint(hit._distance);
        g_output[1u] = hit._kind;
        g_output[2u] = hit._surface_token;
        g_output[3u] = hit._front_face;
        const ProbeTriangleHit hit_detail = ProbeTraceClosestTriangle(ray_origin, ray_direction);
        g_output[4u] = asuint(hit_detail._bary_u);
        g_output[5u] = asuint(hit_detail._bary_v);
    }
}
