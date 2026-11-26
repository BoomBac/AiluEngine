#ifndef PATH_TRACER_CORE_HLSLI
#define PATH_TRACER_CORE_HLSLI

#include "path_tracer_common.hlsli"
#include "path_tracer_environment.hlsli"
#include "path_tracer_material.hlsli"
#include "path_tracer_manifold.hlsli"
#include "../../light_transport/transport_step.hlsli"
#include "../../light_transport/path_types.hlsli"
#define PATH_TRACER_GUIDE_BINDINGS
#include "path_tracer_bindings.hlsli"

#if defined(PATH_TRACER_OIDN_GUIDES)
void StorePathGuides(uint2 pixel, float4 albedo, float4 normal)
{
    // Match Reference's box reconstruction filter; average unit sample normals without renormalizing the mean.
    const float weight = rcp(float(min(_PathGuideSampleCount, 16777215u)) + 1.0f);
    if (_PathGuideSampleCount > 0u)
    {
        albedo = lerp(_PathGuideAlbedo[pixel], albedo, weight);
        normal = lerp(_PathGuideNormal[pixel], normal, weight);
    }
    _PathGuideAlbedo[pixel] = albedo;
    _PathGuideNormal[pixel] = normal;
}
#endif


float3 EvaluatePathDirectLighting(PathHit hit, TraceContext trace_context, float3 wo, inout RandomCtx random_context)
{
    float3 direct_lighting = 0.0.xxx;
    // Ordinary NEE evaluates only continuous lobes. Delta emission hits are handled by TracePath.
    if (!HasContinuousPathBSDF(hit._material))
        return direct_lighting;
    uint light_count = GetUnifiedLightCount();
    if (light_count > 0u)
    {
        float light_selection_pmf = 0.0f;
        uint light_index = SamplePathUnifiedLightIndex(rand(random_context), light_count, light_selection_pmf);
        LightSample light_sample = SampleUnifiedLight(light_index, hit._world_position, hit._shading_normal,
                                                      random_context);
        const float light_pdf = light_sample._pdf * light_selection_pmf;
        float cos_theta = DirectLightCosTheta(trace_context._mat, hit._shading_normal, light_sample._wi);
        if (light_pdf > 1e-6f && any(light_sample._radiance > 0.0.xxx) &&
            (hit._material._is_glass || cos_theta > 1e-6f))
        {
            const float shadow_t_max = GetLightShadowRayTMax(light_sample) * 0.98f;
            const float3 shadow_origin = OffsetPathRayOrigin(hit._world_position, hit._geometric_normal,
                                                            light_sample._wi, hit._hit_t);
#if defined(PATH_TRACER_MNEE)
            const PathHit blocker = TracePathSegment(shadow_origin, light_sample._wi, shadow_t_max);
            if (blocker._type == kPathHitMiss)
            {
#else
            if (!IsPathOccluded(shadow_origin, light_sample._wi, shadow_t_max))
            {
#endif
                if (cos_theta > 1e-6f)
                {
                    float bsdf_pdf = 0.0f;
                    const float3 bsdf = EvalBRDF(trace_context, hit._shading_normal, wo, light_sample._wi, bsdf_pdf);
                    const SampleLightData selected_light = DecodeUnifiedLightEntry(LoadUnifiedLight(light_index));
                    const float mis_weight = selected_light._type == LIGHT_TYPE_DIRECTIONAL
                        ? PowerHeuristicThree(light_pdf, bsdf_pdf, light_sample._pdf)
                        : PowerHeuristic(light_pdf, bsdf_pdf);
                    direct_lighting += TransportNeeContribution(light_sample._radiance, bsdf, cos_theta, light_pdf, mis_weight);
                }
            }
#if defined(PATH_TRACER_MNEE)
            else if (blocker._type == kPathHitSurface && blocker._material._is_smooth_dielectric && blocker._front_face != 0u)
            {
                direct_lighting += EvaluateManifoldDirectLighting(hit, trace_context, wo, light_index,
                                                                  light_selection_pmf, light_sample, blocker);
            }
#endif
        }
    }

    // Sample the few directional lights independently: thousands of mesh emitters must not starve the sun.
    for (uint direction_index = 0u; direction_index < _PathLightLookup[1]; ++direction_index)
    {
        const uint light_index = _PathLightLookup[4u + direction_index];
        const LightSample light_sample = SampleUnifiedLight(light_index, hit._world_position,
                                                            hit._shading_normal, random_context);
        const float cos_theta = DirectLightCosTheta(trace_context._mat, hit._shading_normal, light_sample._wi);
        if (light_sample._pdf <= 0.0f || cos_theta <= 1e-6f || !any(light_sample._radiance > 0.0.xxx))
            continue;
        const float3 shadow_origin = OffsetPathRayOrigin(hit._world_position, hit._geometric_normal,
                                                        light_sample._wi, hit._hit_t);
        if (IsPathOccluded(shadow_origin, light_sample._wi, GetLightShadowRayTMax(light_sample)))
            continue;
        float bsdf_pdf = 0.0f;
        const float3 bsdf = EvalBRDF(trace_context, hit._shading_normal, wo, light_sample._wi, bsdf_pdf);
        const float unified_pdf = light_sample._pdf * GetPathUnifiedLightSelectionPMF(light_index, light_count);
        const float mis_weight = PowerHeuristicThree(light_sample._pdf, unified_pdf, bsdf_pdf);
        direct_lighting += TransportNeeContribution(light_sample._radiance, bsdf, cos_theta, light_sample._pdf, mis_weight);
    }

    if (_enable_environment_nee)
    {
        EnvironmentSample environment_sample = SampleEnvironment(random_context);
        float environment_cos_theta = DirectLightCosTheta(trace_context._mat, hit._shading_normal,
                                                           environment_sample._direction);
        if (environment_sample._pdf > 1e-8f && any(environment_sample._radiance > 0.0.xxx) &&
            (hit._material._is_glass || environment_cos_theta > 1e-6f))
        {
            const float3 shadow_origin = OffsetPathRayOrigin(hit._world_position, hit._geometric_normal,
                                                            environment_sample._direction, hit._hit_t);
            if (!IsPathOccluded(shadow_origin, environment_sample._direction, kPathMaxRayT))
            {
                float bsdf_pdf = 0.0f;
                const float3 bsdf = EvalBRDF(trace_context, hit._shading_normal, wo,
                                             environment_sample._direction, bsdf_pdf);
                const float mis_weight = PowerHeuristic(environment_sample._pdf, bsdf_pdf);
                direct_lighting += TransportNeeContribution(environment_sample._radiance, bsdf, environment_cos_theta,
                                                            environment_sample._pdf, mis_weight);
            }
        }
    }
    return direct_lighting;
}

PathBounceSample MakeOpaqueDeltaBounce(PathHit hit, SampleBRDFResult sample)
{
    PathBounceSample bounce = (PathBounceSample)0;
    bounce._valid = sample._delta_pdf > 0.0f && dot(hit._shading_normal, sample.wi) > 0.0f;
    bounce._is_delta = true;
    bounce._carry_mis = false;
    bounce._pdf = sample._delta_pdf;
    bounce._throughput_weight = sample._delta_weight;
    bounce._ray_direction = sample.wi;
    bounce._ray_origin = OffsetPathRayOrigin(hit._world_position, hit._geometric_normal, sample.wi, hit._hit_t);
    return bounce;
}

PathBounceSample SamplePathBounce(PathHit hit, TraceContext trace_context, float3 wo, inout RandomCtx random_context)
{
    PathBounceSample bounce = (PathBounceSample)0;
    if (hit._material._is_smooth_dielectric)
    {
        const float transmission = saturate(hit._material._transmission);
        const float lobe_sample = rand(random_context);
        if (lobe_sample < transmission)
        {
            bounce._is_delta = true;
            const float3 normal = hit._geometric_normal;
            const float fresnel = FresnelDielectric(dot(wo, normal), trace_context._ior_i, trace_context._ior_t);
            const float event_sample = rand(random_context);
            if (event_sample < fresnel)
            {
                bounce._ray_direction = normalize(reflect(-wo, normal));
                bounce._pdf = transmission * fresnel;
                bounce._throughput_weight = 1.0.xxx;
            }
            else
            {
                const float3 refracted = refract(-wo, normal, trace_context._eta);
                if (dot(refracted, refracted) <= 1e-12f)
                {
                    bounce._ray_direction = normalize(reflect(-wo, normal));
                    bounce._pdf = transmission;
                    bounce._throughput_weight = 1.0.xxx;
                }
                else
                {
                    bounce._ray_direction = normalize(refracted);
                    bounce._pdf = transmission * (1.0f - fresnel);
                    // Radiance transport scales transmission by (eta_i / eta_t)^2.
                    bounce._throughput_weight = (trace_context._eta * trace_context._eta).xxx;
                    bounce._is_transmission = true;
                }
            }
            bounce._valid = bounce._pdf > 1e-6f;
            bounce._carry_mis = false;
            bounce._ray_origin = OffsetPathRayOrigin(hit._world_position, normal, bounce._ray_direction, hit._hit_t);
            return bounce;
        }

        const float3 random_values = float3(rand(random_context), rand(random_context), rand(random_context));
        SampleBRDFResult opaque_sample = SampleBRDF(trace_context, hit._shading_normal, wo,
                                                    transmission + (1.0f - transmission) * random_values.x,
                                                    random_values.y, random_values.z, rand(random_context));
        if (all(opaque_sample.wi == 0.0.xxx))
            return bounce;
        if (opaque_sample._is_delta)
            return MakeOpaqueDeltaBounce(hit, opaque_sample);

        float opaque_pdf = 0.0f;
        trace_context._lobe = opaque_sample._lobe;
        trace_context._sampled_h = opaque_sample._h;
        const float3 opaque_bsdf = EvalBRDF(trace_context, hit._shading_normal, wo, opaque_sample.wi, opaque_pdf);
        const float opaque_cos_theta = abs(dot(hit._shading_normal, opaque_sample.wi));
        if (opaque_pdf <= 1e-6f || opaque_cos_theta <= 1e-6f || all(opaque_bsdf == 0.0.xxx))
            return bounce;

        bounce._valid = true;
        bounce._carry_mis = true;
        bounce._pdf = opaque_pdf;
        bounce._throughput_weight = opaque_bsdf * (opaque_cos_theta / opaque_pdf);
        bounce._ray_direction = opaque_sample.wi;
        bounce._ray_origin = OffsetPathRayOrigin(hit._world_position, hit._geometric_normal,
                                                 opaque_sample.wi, hit._hit_t);
        return bounce;
    }

    float3 random_values = float3(rand(random_context), rand(random_context), rand(random_context));
    SampleBRDFResult sample = SampleBRDF(trace_context, hit._shading_normal, wo,
                                         random_values.x, random_values.y, random_values.z, rand(random_context));
    if (all(sample.wi == 0.0.xxx))
        return bounce;
    if (sample._is_delta)
        return MakeOpaqueDeltaBounce(hit, sample);

    float bsdf_pdf = 0.0f;
    // 关键：把采样端选中的瓣和采样到的半程向量回填进 trace_context 再求值。
    // 之前这里漏了回填，EvalBRDF 只能从 (wo, wi) 反推半程向量，
    // 近镜面折射下反推出的 h 与 n 近乎垂直、符号由浮点噪声决定，
    // 方向与 pdf 会被算错，玻璃因此系统性偏暗。
    trace_context._lobe = sample._lobe;
    trace_context._sampled_h = sample._h;
    float3 bsdf = EvalBRDF(trace_context, hit._shading_normal, wo, sample.wi, bsdf_pdf);
    float cos_theta = abs(dot(hit._shading_normal, sample.wi));
    if (bsdf_pdf <= 1e-6f || cos_theta <= 1e-6f || all(bsdf == 0.0.xxx))
        return bounce;

    // delta 瓣方向精确，pdf 无意义，不参与光源 MIS
    bounce._valid = true;
    bounce._is_delta = sample._is_delta;
    bounce._carry_mis = !sample._is_delta;
    bounce._is_transmission = sample._is_transmission;
    bounce._pdf = bsdf_pdf;
    bounce._throughput_weight = bsdf * (cos_theta / bsdf_pdf);
    bounce._ray_direction = sample.wi;
    // 统一用几何法线做偏移：它指向射线来的那一侧，能满足「沿射线方向离开当前表面」的语义；
    // shading normal 在背面（折射进入介质后）朝向与几何法线不一致，会把偏移推到表面内部
    bounce._ray_origin = OffsetPathRayOrigin(hit._world_position, hit._geometric_normal, sample.wi, hit._hit_t);
    return bounce;
}

struct PathIntegratorGpuContext
{
    PathHit _backend_hit;
#if defined(PATH_TRACER_MNEE)
    bool _has_manifold_receiver;
    float _manifold_receiver_bsdf_pdf;
    float3 _manifold_receiver_position;
    ManifoldPath _manifold_path;
#endif
};

LtPathHit BuildLtPathHit(PathHit path_hit)
{
    LtPathHit hit = (LtPathHit)0;
    hit._kind = path_hit._type == kPathHitMiss ? kLtPathMiss
        : path_hit._type == kPathHitLight ? kLtPathAnalyticLight : kLtPathSurface;
    hit._surface_token = path_hit._primitive_index;
    hit._light_index = path_hit._light_index;
    hit._distance = path_hit._hit_t;
    hit._light_pdf = path_hit._light_pdf;
    hit._opacity = path_hit._type == kPathHitSurface ? path_hit._material._opacity : 1.0f;
    hit._position = path_hit._world_position;
    hit._geometric_normal = path_hit._geometric_normal;
    hit._shading_normal = path_hit._shading_normal;
    hit._albedo = path_hit._material._albedo;
    hit._radiance = path_hit._light_radiance;
    hit._emission = path_hit._material._emission;
    hit._is_glass = path_hit._material._is_glass;
    hit._is_emissive_light = path_hit._type == kPathHitSurface && path_hit._light_index != 0xffffffffu;
    hit._front_face = path_hit._front_face;
    return hit;
}

LtPathHit TracePathIntegratorClosest(inout PathIntegratorGpuContext context, float3 ray_origin, float3 ray_direction)
{
    context._backend_hit = TracePathRay(ray_origin, ray_direction);
    return BuildLtPathHit(context._backend_hit);
}

LtPathScatterStep EvaluatePathIntegratorScatter(inout PathIntegratorGpuContext context, LtPathHit hit,
                                                 float3 wo, uint depth, inout RandomCtx random_context)
{
    LtPathScatterStep result = (LtPathScatterStep)0;
    PathHit backend_hit = context._backend_hit;
    TraceContext trace_context = CreatePathTraceContext(backend_hit._material, backend_hit._front_face != 0u);
    if (dot(backend_hit._shading_normal, wo) <= 0.0f)
        backend_hit._shading_normal = backend_hit._geometric_normal;
#if defined(PROBE_GEOMETRY_ONLY)
    result._direct_lighting = 0.0.xxx;
#else
    result._direct_lighting = EvaluatePathDirectLighting(backend_hit, trace_context, wo, random_context);
#endif
    const PathBounceSample bounce = SamplePathBounce(backend_hit, trace_context, wo, random_context);
    result._valid = bounce._valid;
    result._carry_mis = bounce._carry_mis;
    result._is_delta = bounce._is_delta;
    result._is_transmission = bounce._is_transmission;
    result._bsdf_pdf = bounce._pdf;
    result._ray_origin = bounce._ray_origin;
    result._ray_direction = bounce._ray_direction;
    result._throughput_weight = bounce._throughput_weight;
    result._next_medium_sigma_a = backend_hit._front_face != 0u ? backend_hit._material._sigma_a : 0.0.xxx;
    return result;
}

float3 PathIntegratorMissContribution(PathIntegratorGpuContext context, float3 throughput, float3 ray_direction,
                                      float previous_bsdf_pdf, bool has_previous_bsdf_sample)
{
    float environment_mis_weight = 1.0f;
    if (_enable_environment_nee && has_previous_bsdf_sample)
        environment_mis_weight = PowerHeuristic(previous_bsdf_pdf, PdfEnvironment(ray_direction));
    return throughput * EvaluateEnvironmentRadiance(ray_direction) * environment_mis_weight +
           throughput * EvaluateDirectionalLightMiss(GetUnifiedLightCount(), ray_direction,
                                                       previous_bsdf_pdf, has_previous_bsdf_sample);
}

float3 PathIntegratorAbsorption(PathIntegratorGpuContext context, float3 sigma_a, float distance)
{
    return ApplyMediumAbsorption(sigma_a, distance);
}

#if defined(PATH_TRACER_MNEE)
float PathIntegratorLightHitMis(PathIntegratorGpuContext context, LtPathHit hit, LtPathIntegratorState state)
{
    if (context._has_manifold_receiver && context._manifold_path._vertex_count > 0u)
    {
        const uint light_count = GetUnifiedLightCount();
        return EvaluateManifoldHitMIS(context._manifold_path, context._manifold_receiver_position,
                                      hit._light_index, context._manifold_receiver_bsdf_pdf,
                                      context._backend_hit._world_position,
                                      GetPathUnifiedLightSelectionPMF(hit._light_index, light_count));
    }
    return state._has_previous_bsdf_sample ? PowerHeuristic(state._previous_bsdf_pdf, hit._light_pdf) : 1.0f;
}

float PathIntegratorSurfaceEmissionMis(PathIntegratorGpuContext context, LtPathHit hit, LtPathIntegratorState state)
{
    if (context._has_manifold_receiver && context._manifold_path._vertex_count > 0u)
        return EvaluateManifoldHitMIS(context._manifold_path, context._manifold_receiver_position, hit._light_index,
            context._manifold_receiver_bsdf_pdf, context._backend_hit._world_position,
            GetPathUnifiedLightSelectionPMF(hit._light_index, GetUnifiedLightCount()));
    return state._has_previous_bsdf_sample ? PowerHeuristic(state._previous_bsdf_pdf, hit._light_pdf) : 1.0f;
}

void PathIntegratorAfterBounce(inout PathIntegratorGpuContext context, LtPathHit hit, LtPathScatterStep bounce,
                               LtPathIntegratorState state)
{
    const PathHit backend_hit = context._backend_hit;
    if (bounce._is_delta)
    {
        if (context._has_manifold_receiver && bounce._is_transmission &&
            context._manifold_path._vertex_count < kMaxManifoldVertices &&
            AppendManifoldVertex(context._manifold_path, backend_hit))
        {
            context._manifold_path._event_pdf *= bounce._bsdf_pdf;
        }
        else
        {
            context._has_manifold_receiver = false;
        }
    }
    else
    {
        context._has_manifold_receiver = true;
        context._manifold_receiver_bsdf_pdf = bounce._bsdf_pdf;
        context._manifold_receiver_position = backend_hit._world_position;
        context._manifold_path = (ManifoldPath)0;
        context._manifold_path._event_pdf = 1.0f;
    }
}
#endif

#define LT_PATH_CONTEXT_PARAMETER inout PathIntegratorGpuContext context
#define LT_PATH_CONTEXT context
#define LT_PATH_RNG_TYPE RandomCtx
#define LT_PATH_SAMPLE_UNIT(random_state) rand(random_state)
#define LT_PATH_TRACE_CLOSEST(context, origin, direction) TracePathIntegratorClosest(context, origin, direction)
#define LT_PATH_EVALUATE_SCATTER(context, hit, outgoing, depth, random_state) \
    EvaluatePathIntegratorScatter(context, hit, outgoing, depth, random_state)
#define LT_PATH_MISS_CONTRIBUTION(context, throughput, direction, previous_pdf, has_previous) \
    PathIntegratorMissContribution(context, throughput, direction, previous_pdf, has_previous)
#define LT_PATH_OFFSET_ORIGIN(context, hit, direction) \
    OffsetPathRayOrigin(hit._position, hit._geometric_normal, direction, hit._distance)
#define LT_PATH_MEDIUM_ABSORPTION(context, sigma, distance) PathIntegratorAbsorption(context, sigma, distance)
#if defined(PATH_TRACER_MNEE)
#define LT_PATH_LIGHT_HIT_MIS(context, hit, state) PathIntegratorLightHitMis(context, hit, state)
#define LT_PATH_SURFACE_EMISSION_MIS(context, hit, state) PathIntegratorSurfaceEmissionMis(context, hit, state)
#define LT_PATH_AFTER_BOUNCE(context, hit, bounce, state) PathIntegratorAfterBounce(context, hit, bounce, state)
#endif
#define LT_PATH_ACCEPTED_SURFACE(context, hit, depth) ((void)0)
#if defined(PATH_TRACER_OIDN_GUIDES)
#define LT_PATH_CAPTURE_GUIDES 1
#endif
#include "../../light_transport/path_integrator.hlsli"
#if defined(PATH_TRACER_OIDN_GUIDES)
#undef LT_PATH_CAPTURE_GUIDES
#endif
#undef LT_PATH_ACCEPTED_SURFACE
#if defined(PATH_TRACER_MNEE)
#undef LT_PATH_AFTER_BOUNCE
#undef LT_PATH_SURFACE_EMISSION_MIS
#undef LT_PATH_LIGHT_HIT_MIS
#endif
#undef LT_PATH_MEDIUM_ABSORPTION
#undef LT_PATH_OFFSET_ORIGIN
#undef LT_PATH_MISS_CONTRIBUTION
#undef LT_PATH_EVALUATE_SCATTER
#undef LT_PATH_TRACE_CLOSEST
#undef LT_PATH_SAMPLE_UNIT
#undef LT_PATH_RNG_TYPE
#undef LT_PATH_CONTEXT
#undef LT_PATH_CONTEXT_PARAMETER

float3 TracePath(uint2 pixel, float3 ray_origin, float3 ray_direction, uint max_depth,
                 inout RandomCtx random_context)
{
    PathIntegratorGpuContext context = (PathIntegratorGpuContext)0;
    const LtPathIntegratorResult result = IntegratePath(context, ray_origin, ray_direction, max_depth, random_context);
#if defined(PATH_TRACER_OIDN_GUIDES)
    StorePathGuides(pixel, float4(result._first_hit_albedo, result._first_hit_coverage),
                    float4(result._first_hit_normal, result._first_hit_coverage));
#endif
    return result._radiance;
}

#endif // PATH_TRACER_CORE_HLSLI
