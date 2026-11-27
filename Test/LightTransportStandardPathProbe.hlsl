#include "hlsl/light_transport/path_bsdf.hlsli"
#include "hlsl/light_transport/path_types.hlsli"
#include "hlsl/light_transport/transport_step.hlsli"

RWStructuredBuffer<float4> _Output : register(u0);

static const uint kStandardPathScenarioCount = 4u;
static const uint kStandardPathSamplesPerScenario = 64u;
static const uint kStandardPathStableId = 0x36a91u;
static const uint kStandardPathSeed = 0x75c20u;
static const uint kStandardPathMaxDepth = 4u;
static const uint kStandardPathRecordCount = kStandardPathScenarioCount * kStandardPathSamplesPerScenario;

struct StandardPathContext
{
    uint _scenario;
    uint _trace_count;
    Material _material;
};

float StandardPathPlaneHeight(uint scenario, uint plane_index)
{
    if (scenario == 0u)
        return plane_index == 0u ? 1.0f : plane_index == 1u ? 0.5f : 0.0f;
    return plane_index == 0u ? 1.0f : 0.0f;
}

uint StandardPathPlaneCount(uint scenario)
{
    return scenario == 0u ? 3u : 2u;
}

Material StandardPathMaterial(uint scenario, uint plane_index)
{
    Material material = (Material)0;
    material._albedo = 1.0.xxx;
    material._roughness = 0.5f;
    material._ior = 1.5f;
    material._opacity = 1.0f;
    if (scenario == 0u && plane_index < 2u)
    {
        material._roughness = 0.0f;
        material._transmission = 1.0f;
        material._sigma_a = float3(0.2f, 0.3f, 0.4f);
        material._is_glass = true;
        material._is_smooth_dielectric = true;
    }
    else if (scenario != 0u && plane_index == 0u)
    {
        material._opacity = scenario == 1u ? 0.0f : scenario == 2u ? 0.5f : 1.0f;
    }
    else
    {
        material._emission = float3(0.8f, 0.4f, 0.2f);
    }
    return material;
}

LtPathHit StandardPathTraceClosest(inout StandardPathContext path_context, float3 origin, float3 direction)
{
    LtPathHit result = (LtPathHit)0;
    result._kind = kLtPathMiss;
    result._light_index = 0xffffffffu;
    result._distance = 100.0f;
    result._position = origin + direction * result._distance;
    result._geometric_normal = float3(0.0f, 0.0f, 1.0f);
    result._shading_normal = result._geometric_normal;
    path_context._trace_count += 1u;

    const uint plane_count = StandardPathPlaneCount(path_context._scenario);
    [unroll]
    for (uint plane_index = 0u; plane_index < 3u; ++plane_index)
    {
        if (plane_index >= plane_count || abs(direction.z) <= 1e-8f)
            continue;
        const float plane_z = StandardPathPlaneHeight(path_context._scenario, plane_index);
        const float distance = (plane_z - origin.z) / direction.z;
        if (distance < 0.001f || distance >= result._distance)
            continue;
        const float3 position = origin + direction * distance;
        if (abs(position.x) > 10.0f || abs(position.y) > 10.0f)
            continue;

        const float normal_z = path_context._scenario == 0u && plane_index == 1u ? -1.0f : 1.0f;
        const float3 winding_normal = float3(0.0f, 0.0f, normal_z);
        const bool front_face = LT_Dot(direction, winding_normal) < 0.0f;
        const float3 oriented_normal = front_face ? winding_normal : -winding_normal;
        path_context._material = StandardPathMaterial(path_context._scenario, plane_index);
        result._kind = kLtPathSurface;
        result._surface_token = plane_index;
        result._distance = distance;
        result._position = position;
        result._geometric_normal = oriented_normal;
        result._shading_normal = oriented_normal;
        result._albedo = path_context._material._albedo;
        result._emission = path_context._material._emission;
        result._opacity = path_context._material._opacity;
        result._is_glass = path_context._material._is_glass;
        result._front_face = front_face ? 1u : 0u;
    }
    return result;
}

LtPathScatterStep StandardPathEvaluateScatter(inout StandardPathContext path_context, LtPathHit hit,
                                              float3 outgoing, uint depth, inout RandomState random_state)
{
    LtPathScatterStep result = (LtPathScatterStep)0;
    result._ray_origin = hit._position;
    result._ray_direction = float3(0.0f, 0.0f, 1.0f);
    result._next_medium_sigma_a = 0.0.xxx;
    const Material material = path_context._material;
    const TraceContext trace_context = LtCreateTraceContext(material, hit._front_face != 0u);

    if (material._is_smooth_dielectric)
    {
        const float lobe_sample = SampleUnit(random_state);
        if (lobe_sample < material._transmission)
        {
            const float event_sample = SampleUnit(random_state);
            const LtDielectricBounce bounce = LtSampleSmoothDielectric(trace_context, hit._geometric_normal,
                                                                        outgoing, lobe_sample, event_sample);
            result._ray_direction = bounce._direction;
            result._throughput_weight = bounce._throughput_weight;
            result._bsdf_pdf = bounce._pdf;
            result._valid = bounce._valid;
            result._is_delta = true;
            result._is_transmission = bounce._is_transmission;
            if (bounce._is_transmission && hit._front_face != 0u)
                result._next_medium_sigma_a = material._sigma_a;
            result._ray_origin = LtOffsetRayOrigin(hit._position, hit._geometric_normal,
                                                   result._ray_direction, hit._distance);
        }
        return result;
    }

    const float select_u = SampleUnit(random_state);
    const float sample_u = SampleUnit(random_state);
    const float sample_v = SampleUnit(random_state);
    const float lobe_u = SampleUnit(random_state);
    const LtBsdfSample sample = LtSampleBrdf(trace_context, hit._shading_normal, outgoing,
                                              select_u, sample_u, sample_v, lobe_u);
    if (all(sample._wi == 0.0.xxx))
        return result;
    if (sample._is_delta)
    {
        result._valid = sample._delta_pdf > 0.0f && LT_Dot(hit._shading_normal, sample._wi) > 0.0f;
        result._is_delta = true;
        result._bsdf_pdf = sample._delta_pdf;
        result._throughput_weight = sample._delta_weight;
        result._ray_direction = sample._wi;
        result._ray_origin = LtOffsetRayOrigin(hit._position, hit._geometric_normal, sample._wi, hit._distance);
        return result;
    }

    TraceContext sampled_context = trace_context;
    sampled_context._lobe = sample._lobe;
    sampled_context._sampled_h = sample._h;
    float pdf = 0.0f;
    const float3 bsdf = LtEvaluateBsdf(sampled_context, hit._shading_normal, outgoing, sample._wi, pdf);
    const float cosine = abs(LT_Dot(hit._shading_normal, sample._wi));
    if (pdf <= 1e-6f || cosine <= 1e-6f || all(bsdf == 0.0.xxx))
        return result;
    result._valid = true;
    result._carry_mis = !sample._is_delta;
    result._is_delta = sample._is_delta;
    result._is_transmission = sample._is_transmission;
    result._bsdf_pdf = pdf;
    result._throughput_weight = bsdf * (cosine / pdf);
    result._ray_direction = sample._wi;
    result._ray_origin = LtOffsetRayOrigin(hit._position, hit._geometric_normal, sample._wi, hit._distance);
    return result;
}

float3 StandardPathMissContribution(StandardPathContext path_context, float3 throughput, float3 direction,
                                 float previous_pdf, bool has_previous_sample)
{
    return float3(0.0f, 0.0f, 0.0f);
}

#define LT_PATH_CONTEXT_PARAMETER inout StandardPathContext path_context
#define LT_PATH_CONTEXT path_context
#define LT_PATH_RNG_TYPE RandomState
#define LT_PATH_SAMPLE_UNIT(random_state) SampleUnit(random_state)
#define LT_PATH_TRACE_CLOSEST(context, origin, direction) StandardPathTraceClosest(context, origin, direction)
#define LT_PATH_EVALUATE_SCATTER(context, hit, outgoing, depth, random_state) \
    StandardPathEvaluateScatter(context, hit, outgoing, depth, random_state)
#define LT_PATH_MISS_CONTRIBUTION(context, throughput, direction, previous_pdf, has_previous_sample) \
    StandardPathMissContribution(context, throughput, direction, previous_pdf, has_previous_sample)
#define LT_PATH_OFFSET_ORIGIN(context, hit, direction) \
    LtOffsetRayOrigin(hit._position, hit._geometric_normal, direction, hit._distance)
#define LT_PATH_MEDIUM_ABSORPTION(context, sigma_a, distance) LtApplyMediumAbsorption(sigma_a, distance)
#include "hlsl/light_transport/path_integrator.hlsli"
#undef LT_PATH_MEDIUM_ABSORPTION
#undef LT_PATH_OFFSET_ORIGIN
#undef LT_PATH_MISS_CONTRIBUTION
#undef LT_PATH_EVALUATE_SCATTER
#undef LT_PATH_TRACE_CLOSEST
#undef LT_PATH_SAMPLE_UNIT
#undef LT_PATH_RNG_TYPE
#undef LT_PATH_CONTEXT
#undef LT_PATH_CONTEXT_PARAMETER

[numthreads(64, 1, 1)]
void Main(uint3 dispatch_id : SV_DispatchThreadID)
{
    const uint query_index = dispatch_id.x;
    if (query_index >= kStandardPathRecordCount)
        return;
    const uint scenario = query_index / kStandardPathSamplesPerScenario;
    const uint sample_index = query_index % kStandardPathSamplesPerScenario;
    StandardPathContext context = (StandardPathContext)0;
    context._scenario = scenario;
    const RandomState random_state = InitSampleSeed(kStandardPathStableId, sample_index, kStandardPathSeed);
    RandomState sample_rng = random_state;
    const uint max_depth = scenario == 0u ? kStandardPathMaxDepth : 0u;
    const LtPathIntegratorResult result = IntegratePath(context, float3(0.0f, 0.0f, 2.0f),
                                                        float3(0.0f, 0.0f, -1.0f), max_depth, sample_rng);
    const uint record = query_index * 3u;
    _Output[record + 0u] = float4(result._radiance, asfloat(result._scatter_count));
    _Output[record + 1u] = float4(result._direct_radiance, asfloat(sample_rng._seed));
    _Output[record + 2u] = float4(result._indirect_radiance, asfloat(context._trace_count));
}
