#ifndef AILU_LIGHT_TRANSPORT_PATH_INTEGRATOR_HLSLI
#define AILU_LIGHT_TRANSPORT_PATH_INTEGRATOR_HLSLI

#include "path_types.hlsli"
#include "transport_step.hlsli"

#ifndef LT_PATH_CONTEXT_PARAMETER
#error Define LT_PATH_CONTEXT_PARAMETER before including the path integrator.
#endif
#ifndef LT_PATH_CONTEXT
#error Define LT_PATH_CONTEXT before including the path integrator.
#endif
#ifndef LT_PATH_RNG_TYPE
#error Define LT_PATH_RNG_TYPE before including the path integrator.
#endif
#ifndef LT_PATH_SAMPLE_UNIT
#error Define LT_PATH_SAMPLE_UNIT before including the path integrator.
#endif
#ifndef LT_PATH_TRACE_CLOSEST
#error Define LT_PATH_TRACE_CLOSEST before including the path integrator.
#endif
#ifndef LT_PATH_EVALUATE_SCATTER
#error Define LT_PATH_EVALUATE_SCATTER before including the path integrator.
#endif
#ifndef LT_PATH_MISS_CONTRIBUTION
#error Define LT_PATH_MISS_CONTRIBUTION before including the path integrator.
#endif
#ifndef LT_PATH_OFFSET_ORIGIN
#error Define LT_PATH_OFFSET_ORIGIN before including the path integrator.
#endif
#ifndef LT_PATH_CLASSIFY_DIRECT
#define LT_PATH_CLASSIFY_DIRECT(context, state, event_kind) ((state)._depth == 0u)
#define LT_PATH_DEFAULT_CLASSIFY_DIRECT
#endif
#ifndef LT_PATH_CAPTURE_GUIDES
#define LT_PATH_CAPTURE_GUIDES 0
#define LT_PATH_DEFAULT_CAPTURE_GUIDES
#endif

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_PATH_INLINE inline
#define LT_PATH_INOUT(type) type &
#define LT_PATH_ZERO(type) type{}
#define LT_PATH_EXP(value) std::exp(value)
#define LT_PATH_LOOP
#define LT_PATH_ISFINITE(value) std::isfinite(value)
#else
#define LT_PATH_INLINE
#define LT_PATH_INOUT(type) inout type
#define LT_PATH_ZERO(type) (type)0
#define LT_PATH_EXP(value) exp(value)
#define LT_PATH_LOOP [loop]
#define LT_PATH_ISFINITE(value) isfinite(value)
#endif

LT_PATH_INLINE float3 LtPathApplyMediumAbsorption(LT_PATH_CONTEXT_PARAMETER, float3 sigma_a, float distance)
{
#ifdef LT_PATH_MEDIUM_ABSORPTION
    return LT_PATH_MEDIUM_ABSORPTION(LT_PATH_CONTEXT, sigma_a, distance);
#else
    return float3(LT_PATH_EXP(-sigma_a.x * distance), LT_PATH_EXP(-sigma_a.y * distance),
                LT_PATH_EXP(-sigma_a.z * distance));
#endif
}

LT_PATH_INLINE bool LtPathApplyRussianRoulette(uint depth, LT_PATH_INOUT(LT_PATH_RNG_TYPE) random_state,
                                                LT_PATH_INOUT(float3) throughput)
{
    if (depth <= 2u)
        return true;
    const float survival_probability = LT_Saturate(LT_Max(throughput.x, LT_Max(throughput.y, throughput.z)));
    if (LT_PATH_SAMPLE_UNIT(random_state) > survival_probability)
        return false;
    throughput /= LT_Max(survival_probability, 1e-6f);
    return true;
}

LT_PATH_INLINE LtPathIntegratorResult IntegratePath(LT_PATH_CONTEXT_PARAMETER, float3 ray_origin, float3 ray_direction,
                                                     uint max_depth, LT_PATH_INOUT(LT_PATH_RNG_TYPE) random_state)
{
    LtPathIntegratorState state = LT_PATH_ZERO(LtPathIntegratorState);
    state._ray_origin = ray_origin;
    state._ray_direction = ray_direction;
    state._throughput = float3(1.0f, 1.0f, 1.0f);
    state._radiance = float3(0.0f, 0.0f, 0.0f);
    state._direct_radiance = float3(0.0f, 0.0f, 0.0f);
    state._indirect_radiance = float3(0.0f, 0.0f, 0.0f);
    state._medium_sigma_a = float3(0.0f, 0.0f, 0.0f);
    state._first_hit_albedo = float3(0.0f, 0.0f, 0.0f);
    state._first_hit_normal = float3(0.0f, 0.0f, 0.0f);
    state._first_hit_coverage = 0.0f;
    state._previous_bsdf_pdf = 0.0f;
    state._depth = 0u;
    state._scatter_count = 0u;
    state._has_previous_bsdf_sample = false;

    LT_PATH_LOOP
    for (uint segment = 0u; segment <= max_depth + 16u; ++segment)
    {
        const LtPathHit hit = LT_PATH_TRACE_CLOSEST(LT_PATH_CONTEXT, state._ray_origin, state._ray_direction);
        if (hit._kind == kLtPathMiss)
        {
            state._throughput = state._throughput * LtPathApplyMediumAbsorption(
                LT_PATH_CONTEXT, state._medium_sigma_a, hit._distance);
            const float3 contribution = LT_PATH_MISS_CONTRIBUTION(
                LT_PATH_CONTEXT, state._throughput, state._ray_direction,
                state._previous_bsdf_pdf, state._has_previous_bsdf_sample);
            state._radiance += contribution;
            if (LT_PATH_CLASSIFY_DIRECT(LT_PATH_CONTEXT, state, kLtPathMiss))
                state._direct_radiance += contribution;
            else
                state._indirect_radiance += contribution;
            break;
        }

        if (hit._kind == kLtPathAnalyticLight)
        {
            state._throughput = state._throughput * LtPathApplyMediumAbsorption(
                LT_PATH_CONTEXT, state._medium_sigma_a, hit._distance);
            float mis_weight = 1.0f;
#ifdef LT_PATH_LIGHT_HIT_MIS
            mis_weight = LT_PATH_LIGHT_HIT_MIS(LT_PATH_CONTEXT, hit, state);
#else
            if (state._has_previous_bsdf_sample)
                mis_weight = PowerHeuristic(state._previous_bsdf_pdf, hit._light_pdf);
#endif
            const float3 contribution = state._throughput * hit._radiance * mis_weight;
            state._radiance += contribution;
            if (LT_PATH_CLASSIFY_DIRECT(LT_PATH_CONTEXT, state, kLtPathAnalyticLight))
                state._direct_radiance += contribution;
            else
                state._indirect_radiance += contribution;
            break;
        }

        state._throughput = state._throughput * LtPathApplyMediumAbsorption(
            LT_PATH_CONTEXT, state._medium_sigma_a, hit._distance);
        if (hit._opacity < 1.0f && LT_PATH_SAMPLE_UNIT(random_state) >= hit._opacity)
        {
            state._ray_origin = LT_PATH_OFFSET_ORIGIN(LT_PATH_CONTEXT, hit, state._ray_direction);
            continue;
        }

#ifdef LT_PATH_ACCEPTED_SURFACE
        LT_PATH_ACCEPTED_SURFACE(LT_PATH_CONTEXT, hit, state._depth);
#endif

#if LT_PATH_CAPTURE_GUIDES
        if (state._depth == 0u && state._first_hit_coverage == 0.0f)
        {
            float3 first_hit_normal = LT_Dot(hit._shading_normal, -state._ray_direction) > 0.0f
                ? hit._shading_normal : hit._geometric_normal;
            const float normal_length_squared = LT_Dot(first_hit_normal, first_hit_normal);
            if (normal_length_squared > 1e-12f && LT_PATH_ISFINITE(normal_length_squared))
                first_hit_normal = first_hit_normal * LT_Rsqrt(normal_length_squared);
            else
                first_hit_normal = float3(0.0f, 0.0f, 0.0f);
            state._first_hit_albedo = hit._is_glass
                ? float3(1.0f, 1.0f, 1.0f)
                : float3(LT_Saturate(hit._albedo.x), LT_Saturate(hit._albedo.y), LT_Saturate(hit._albedo.z));
            state._first_hit_normal = first_hit_normal;
            state._first_hit_coverage = 1.0f;
        }
#endif

        float emission_mis_weight = 1.0f;
        if (hit._is_emissive_light)
        {
            if (state._has_previous_bsdf_sample)
                emission_mis_weight = PowerHeuristic(state._previous_bsdf_pdf, hit._light_pdf);
#ifdef LT_PATH_SURFACE_EMISSION_MIS
            emission_mis_weight = LT_PATH_SURFACE_EMISSION_MIS(LT_PATH_CONTEXT, hit, state);
#endif
        }
        const float3 emission = hit._is_emissive_light ? hit._radiance : hit._emission;
        const float3 emission_contribution = state._throughput * emission * emission_mis_weight;
        state._radiance += emission_contribution;
        if (LT_PATH_CLASSIFY_DIRECT(LT_PATH_CONTEXT, state, kLtPathSurface))
            state._direct_radiance += emission_contribution;
        else
            state._indirect_radiance += emission_contribution;

        if (state._depth == max_depth)
            break;

        const float3 outgoing = -state._ray_direction;
        const LtPathScatterStep scatter = LT_PATH_EVALUATE_SCATTER(
            LT_PATH_CONTEXT, hit, outgoing, state._depth, random_state);
        const float3 direct_contribution = state._throughput * scatter._direct_lighting;
        state._radiance += direct_contribution;
        if (state._depth == 0u)
            state._direct_radiance += direct_contribution;
        else
            state._indirect_radiance += direct_contribution;
        if (!scatter._valid)
            break;

#ifdef LT_PATH_AFTER_BOUNCE
        LT_PATH_AFTER_BOUNCE(LT_PATH_CONTEXT, hit, scatter, state);
#endif
        if (scatter._is_transmission)
            state._medium_sigma_a = scatter._next_medium_sigma_a;
        state._throughput *= scatter._throughput_weight;
        if (!LtPathApplyRussianRoulette(state._depth, random_state, state._throughput))
            break;
        state._previous_bsdf_pdf = scatter._bsdf_pdf;
        state._has_previous_bsdf_sample = scatter._carry_mis;
        state._ray_origin = scatter._ray_origin;
        state._ray_direction = scatter._ray_direction;
        ++state._depth;
        ++state._scatter_count;
    }

    LtPathIntegratorResult result = LT_PATH_ZERO(LtPathIntegratorResult);
    result._radiance = LT_Max(state._radiance, float3(0.0f, 0.0f, 0.0f));
    result._direct_radiance = state._direct_radiance;
    result._indirect_radiance = state._indirect_radiance;
    result._first_hit_albedo = state._first_hit_albedo;
    result._first_hit_normal = state._first_hit_normal;
    result._first_hit_coverage = state._first_hit_coverage;
    result._scatter_count = state._scatter_count;
    return result;
}

#ifdef __cplusplus
}
#endif

#undef LT_PATH_INLINE
#undef LT_PATH_INOUT
#undef LT_PATH_ZERO
#undef LT_PATH_EXP
#undef LT_PATH_LOOP
#undef LT_PATH_ISFINITE
#ifdef LT_PATH_DEFAULT_CAPTURE_GUIDES
#undef LT_PATH_CAPTURE_GUIDES
#undef LT_PATH_DEFAULT_CAPTURE_GUIDES
#endif
#ifdef LT_PATH_DEFAULT_CLASSIFY_DIRECT
#undef LT_PATH_CLASSIFY_DIRECT
#undef LT_PATH_DEFAULT_CLASSIFY_DIRECT
#endif
#endif // AILU_LIGHT_TRANSPORT_PATH_INTEGRATOR_HLSLI
