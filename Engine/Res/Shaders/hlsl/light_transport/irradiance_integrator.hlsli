#ifndef AILU_LIGHT_TRANSPORT_IRRADIANCE_INTEGRATOR_HLSLI
#define AILU_LIGHT_TRANSPORT_IRRADIANCE_INTEGRATOR_HLSLI

#include "opaque_bsdf.hlsli"
#include "transport_step.hlsli"
#include "irradiance_types.hlsli"

#ifndef LT_IRRADIANCE_CONTEXT_PARAMETER
#error Define LT_IRRADIANCE_CONTEXT_PARAMETER before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_CONTEXT
#error Define LT_IRRADIANCE_CONTEXT before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_TRACE_CLOSEST
#error Define compile-time scene query adapters before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_TRACE_ANY
#error Define compile-time visibility adapters before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_LOAD_SURFACE
#error Define compile-time surface recovery before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_LOAD_MATERIAL
#error Define compile-time material loading before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_SAMPLE_LIGHT
#error Define compile-time light sampling before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_PDF_LIGHT_HIT
#error Define compile-time emitter PDF evaluation before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_SAMPLE_ENVIRONMENT
#error Define compile-time environment sampling before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_EVALUATE_ENVIRONMENT
#error Define compile-time environment evaluation before including the irradiance integrator.
#endif
#ifndef LT_IRRADIANCE_PDF_ENVIRONMENT
#error Define compile-time environment PDF evaluation before including the irradiance integrator.
#endif

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_IRRADIANCE_INLINE inline
#define LT_IRRADIANCE_OUT(type) type &
#define LT_IRRADIANCE_INOUT(type) type &
#define LT_IRRADIANCE_ZERO(type) type{}
LT_IRRADIANCE_INLINE bool IrradianceIsFinite(float value) { return std::isfinite(value); }
#else
#define LT_IRRADIANCE_INLINE
#define LT_IRRADIANCE_OUT(type) out type
#define LT_IRRADIANCE_INOUT(type) inout type
#define LT_IRRADIANCE_ZERO(type) (type)0
bool IrradianceIsFinite(float value) { return isfinite(value); }
#endif

LT_IRRADIANCE_INLINE Vec3 IrradianceOffsetRayOrigin(Vec3 position, Vec3 geometric_normal,
                                                   Vec3 direction, float offset_distance)
{
    const float sign = LT_Dot(geometric_normal, direction) >= 0.0f ? 1.0f : -1.0f;
    return position + geometric_normal * (sign * offset_distance);
}

LT_IRRADIANCE_INLINE IrradianceBsdfSample IrradianceSampleBsdf(UInt profile, IrradianceMaterial material,
                                                               Vec3 normal, Vec3 outgoing,
                                                               LT_IRRADIANCE_INOUT(RandomState) random_state)
{
    IrradianceBsdfSample result;
    result._direction = Vec3(0.0f, 0.0f, 0.0f);
    result._weight = Vec3(0.0f, 0.0f, 0.0f);
    result._pdf = 0.0f;
    result._valid = false;
    result._is_delta = false;
    if (profile == kIrradianceProfileLambertReference)
    {
        const float u = SampleUnit(random_state);
        const float v = SampleUnit(random_state);
        result._direction = SampleCosineHemisphere(normal, Vec2(u, v));
        result._weight = material._albedo;
        result._pdf = PdfCosineHemisphere(LT_Dot(normal, result._direction));
        result._valid = result._pdf > 0.0f;
        return result;
    }

    OpaqueMaterial opaque_material;
    opaque_material._albedo = material._albedo;
    opaque_material._roughness = material._roughness;
    opaque_material._metallic = material._metallic;
    const float select_u = SampleUnit(random_state);
    const float sample_u = SampleUnit(random_state);
    const float sample_v = SampleUnit(random_state);
    const OpaqueBsdfSample sample = SampleOpaqueBsdf(normal, outgoing, opaque_material,
                                                      select_u, sample_u, sample_v);
    result._direction = sample._wi;
    result._weight = sample._weight;
    result._pdf = sample._pdf;
    result._valid = sample._valid;
    result._is_delta = sample._is_delta;
    return result;
}

LT_IRRADIANCE_INLINE Vec3 IrradianceEvaluateBsdf(UInt profile, IrradianceMaterial material, Vec3 normal,
                                                 Vec3 outgoing, Vec3 incoming, LT_IRRADIANCE_OUT(float) pdf)
{
    if (profile == kIrradianceProfileLambertReference)
    {
        const float cosine = LT_Max(LT_Dot(normal, incoming), 0.0f);
        pdf = cosine / kTransportPi;
        return material._albedo * (1.0f / kTransportPi);
    }

    OpaqueMaterial opaque_material;
    opaque_material._albedo = material._albedo;
    opaque_material._roughness = material._roughness;
    opaque_material._metallic = material._metallic;
    const OpaqueBsdfEval evaluation = EvaluateOpaqueBsdf(normal, outgoing, incoming, opaque_material);
    pdf = evaluation._pdf;
    return evaluation._value;
}

// One CPU/GPU shared sample: first cosine ray from x, exactly one opaque scatter at y, then only terminal light/environment.
// All scene/resource operations are selected by the compile-time LT_IRRADIANCE_* adapter macros above.
LT_IRRADIANCE_INLINE IrradianceSingleSampleResult IntegrateSingleBounceIndirectSample(
    LT_IRRADIANCE_CONTEXT_PARAMETER, Vec3 receiver_position, Vec3 receiver_geometric_normal,
    Vec3 receiver_shading_normal, UInt receiver_material_index, UInt stable_id, UInt sample_index, UInt seed,
    UInt profile, bool environment_nee, float maximum_distance, float ray_offset)
{
    IrradianceSingleSampleResult result = LT_IRRADIANCE_ZERO(IrradianceSingleSampleResult);
    result._irradiance = Vec3(0.0f, 0.0f, 0.0f);
    result._initial_hit._kind = kIrradianceHitMiss;
    result._initial_hit._surface._position = Vec3(0.0f, 0.0f, 0.0f);
    result._initial_hit._surface._geometric_normal = Vec3(0.0f, 0.0f, 0.0f);
    result._initial_hit._surface._shading_normal = Vec3(0.0f, 0.0f, 0.0f);
    result._initial_hit._surface._material_index = 0xffffffffu;
    result._terminal_hit._kind = kIrradianceHitMiss;
    result._terminal_hit._surface._position = Vec3(0.0f, 0.0f, 0.0f);
    result._terminal_hit._surface._geometric_normal = Vec3(0.0f, 0.0f, 0.0f);
    result._terminal_hit._surface._shading_normal = Vec3(0.0f, 0.0f, 0.0f);
    result._terminal_hit._surface._material_index = 0xffffffffu;
    result._initial_hit._light_index = 0xffffffffu;
    result._initial_hit._distance = 0.0f;
    result._initial_hit._radiance = Vec3(0.0f, 0.0f, 0.0f);
    result._terminal_hit._light_index = 0xffffffffu;
    result._terminal_hit._distance = 0.0f;
    result._terminal_hit._radiance = Vec3(0.0f, 0.0f, 0.0f);
    result._light_index = 0xffffffffu;
    result._light_pdf = 0.0f;
    result._bsdf_pdf = 0.0f;
    result._mis_weight = 0.0f;
    result._light_selection_pmf = 0.0f;
    result._light_conditional_pdf = 0.0f;
    result._nee_mis_weight = 0.0f;
    result._environment_nee_mis_weight = 0.0f;
    result._terminal_mis_weight = 0.0f;
    result._nee_contribution = Vec3(0.0f, 0.0f, 0.0f);
    result._terminal_contribution = Vec3(0.0f, 0.0f, 0.0f);
    result._initial_ray_origin = Vec3(0.0f, 0.0f, 0.0f);
    result._initial_ray_direction = Vec3(0.0f, 0.0f, 0.0f);
    result._terminal_ray_origin = Vec3(0.0f, 0.0f, 0.0f);
    result._terminal_ray_direction = Vec3(0.0f, 0.0f, 0.0f);
    result._valid = false;
    (void)receiver_material_index; // Irradiance is independent of receiver albedo/material.

    RandomState random_state = InitSampleSeed(stable_id, sample_index, seed);
    Vec3 receiver_normal = LT_Normalize(receiver_shading_normal);
    const Vec3 receiver_geom_normal = LT_Normalize(receiver_geometric_normal);
    if (LT_Dot(receiver_normal, receiver_geom_normal) < 0.0f)
        receiver_normal = -receiver_normal;
    const float initial_u = SampleUnit(random_state);
    const float initial_v = SampleUnit(random_state);
    const Vec3 initial_direction = SampleCosineHemisphere(receiver_normal, Vec2(initial_u, initial_v));
    const Vec3 initial_origin = IrradianceOffsetRayOrigin(receiver_position, receiver_geometric_normal,
                                                           initial_direction, ray_offset);
    result._initial_ray_origin = initial_origin;
    result._initial_ray_direction = initial_direction;
    result._initial_hit = LT_IRRADIANCE_TRACE_CLOSEST(LT_IRRADIANCE_CONTEXT, initial_origin,
                                                       initial_direction, maximum_distance);
    // An initial miss/direct-emitter hit is not the one-scatter indirect partition. An emissive surface still scatters;
    // its own emission is excluded here and can contribute only after a later BSDF segment reaches it.
    if (result._initial_hit._kind != kIrradianceHitSurface &&
        result._initial_hit._kind != kIrradianceHitEmitterSurface)
    {
        result._valid = true;
        return result;
    }

    const IrradianceSurface surface = LT_IRRADIANCE_LOAD_SURFACE(LT_IRRADIANCE_CONTEXT, result._initial_hit);
    const IrradianceMaterial material = LT_IRRADIANCE_LOAD_MATERIAL(LT_IRRADIANCE_CONTEXT, surface._material_index);
    if (!material._supported)
        return result;

    const Vec3 outgoing = -initial_direction;
    Vec3 oriented_geometric_normal = LT_Normalize(surface._geometric_normal);
    if (LT_Dot(oriented_geometric_normal, outgoing) < 0.0f)
        oriented_geometric_normal = -oriented_geometric_normal;
    Vec3 normal = LT_Normalize(surface._shading_normal);
    if (LT_Dot(normal, oriented_geometric_normal) < 0.0f)
        normal = -normal;
    if (LT_Dot(normal, outgoing) <= 0.0f)
        normal = oriented_geometric_normal;
    if (LT_Dot(normal, outgoing) <= 0.0f)
        return result;
    Vec3 outgoing_radiance = Vec3(0.0f, 0.0f, 0.0f);

    const float light_select_u = SampleUnit(random_state);
    const float light_shape_u = SampleUnit(random_state);
    const float light_shape_v = SampleUnit(random_state);
    const IrradianceLightSample light_sample = LT_IRRADIANCE_SAMPLE_LIGHT(
        LT_IRRADIANCE_CONTEXT, surface._position, normal, light_select_u, Vec2(light_shape_u, light_shape_v));
    if (light_sample._valid && light_sample._pdf > 0.0f &&
        (!IrradianceIsFinite(light_sample._distance) || light_sample._distance < maximum_distance))
    {
        float bsdf_pdf = 0.0f;
        const Vec3 bsdf = IrradianceEvaluateBsdf(profile, material, normal, outgoing, light_sample._direction, bsdf_pdf);
        if (bsdf_pdf >= 0.0f && LT_Dot(normal, light_sample._direction) > 0.0f)
        {
            const Vec3 shadow_origin = IrradianceOffsetRayOrigin(surface._position, surface._geometric_normal,
                                                                  light_sample._direction, ray_offset);
            const Vec3 target_delta = light_sample._position - shadow_origin;
            const float target_distance_squared = LT_Dot(target_delta, target_delta);
            const bool finite_target = IrradianceIsFinite(light_sample._distance) && light_sample._distance > 0.0f &&
                                       target_distance_squared > 1e-10f;
            const Vec3 shadow_direction = finite_target ? target_delta * LT_Rsqrt(target_distance_squared)
                                                        : light_sample._direction;
            const float shadow_max = finite_target ? LT_Max(1e-5f, LT_Sqrt(target_distance_squared) - 1e-5f)
                                                    : maximum_distance;
            if (!LT_IRRADIANCE_TRACE_ANY(LT_IRRADIANCE_CONTEXT, shadow_origin,
                                         shadow_direction, shadow_max))
            {
                const float mis_weight = light_sample._is_delta ? 1.0f : PowerHeuristic(light_sample._pdf, bsdf_pdf);
                const Vec3 contribution = TransportNeeContribution(light_sample._radiance, bsdf,
                    LT_Max(LT_Dot(normal, light_sample._direction), 0.0f), light_sample._pdf, mis_weight);
                outgoing_radiance += contribution;
                result._nee_contribution += contribution;
                result._light_index = light_sample._light_index;
                result._light_pdf = light_sample._pdf;
                result._light_selection_pmf = light_sample._selection_pmf;
                result._light_conditional_pdf = light_sample._conditional_pdf;
                result._bsdf_pdf = bsdf_pdf;
                result._mis_weight = mis_weight;
                result._nee_mis_weight = mis_weight;
            }
        }
    }

    if (environment_nee)
    {
        const float environment_u = SampleUnit(random_state);
        const float environment_v = SampleUnit(random_state);
        const IrradianceEnvironmentSample environment_sample =
            LT_IRRADIANCE_SAMPLE_ENVIRONMENT(LT_IRRADIANCE_CONTEXT, Vec2(environment_u, environment_v));
        if (environment_sample._valid && environment_sample._pdf > 0.0f)
        {
            float bsdf_pdf = 0.0f;
            const Vec3 bsdf = IrradianceEvaluateBsdf(profile, material, normal, outgoing,
                                                     environment_sample._direction, bsdf_pdf);
            if (LT_Dot(normal, environment_sample._direction) > 0.0f)
            {
                const Vec3 shadow_origin = IrradianceOffsetRayOrigin(surface._position, surface._geometric_normal,
                                                                      environment_sample._direction, ray_offset);
                if (!LT_IRRADIANCE_TRACE_ANY(LT_IRRADIANCE_CONTEXT, shadow_origin,
                                             environment_sample._direction, maximum_distance))
                {
                    const float mis_weight = PowerHeuristic(environment_sample._pdf, bsdf_pdf);
                    const Vec3 contribution = TransportNeeContribution(environment_sample._radiance, bsdf,
                        LT_Max(LT_Dot(normal, environment_sample._direction), 0.0f), environment_sample._pdf, mis_weight);
                    outgoing_radiance += contribution;
                    result._nee_contribution += contribution;
                    result._environment_nee_mis_weight = mis_weight;
                }
            }
        }
    }

    const IrradianceBsdfSample bsdf_sample = IrradianceSampleBsdf(profile, material, normal, outgoing, random_state);
    if (bsdf_sample._valid && bsdf_sample._pdf > 0.0f)
    {
        const Vec3 secondary_origin = IrradianceOffsetRayOrigin(surface._position, surface._geometric_normal,
                                                                  bsdf_sample._direction, ray_offset);
        result._terminal_ray_origin = secondary_origin;
        result._terminal_ray_direction = bsdf_sample._direction;
        result._terminal_hit = LT_IRRADIANCE_TRACE_CLOSEST(LT_IRRADIANCE_CONTEXT, secondary_origin,
                                                            bsdf_sample._direction, maximum_distance);
        Vec3 terminal_radiance = Vec3(0.0f, 0.0f, 0.0f);
        float competing_pdf = 0.0f;
        if (result._terminal_hit._kind == kIrradianceHitMiss)
        {
            terminal_radiance = LT_IRRADIANCE_EVALUATE_ENVIRONMENT(LT_IRRADIANCE_CONTEXT, bsdf_sample._direction);
            if (environment_nee)
                competing_pdf = LT_IRRADIANCE_PDF_ENVIRONMENT(LT_IRRADIANCE_CONTEXT, bsdf_sample._direction);
        }
        else if (result._terminal_hit._kind == kIrradianceHitAnalyticLight ||
                 result._terminal_hit._kind == kIrradianceHitEmitterSurface)
        {
            terminal_radiance = result._terminal_hit._radiance;
            competing_pdf = LT_IRRADIANCE_PDF_LIGHT_HIT(LT_IRRADIANCE_CONTEXT, surface._position,
                                                         result._terminal_hit);
        }
        const float mis_weight = competing_pdf > 0.0f && !bsdf_sample._is_delta
            ? PowerHeuristic(bsdf_sample._pdf, competing_pdf) : 1.0f;
        result._terminal_contribution = TransportTerminalContribution(bsdf_sample._weight, terminal_radiance, mis_weight);
        outgoing_radiance += result._terminal_contribution;
        result._bsdf_pdf = bsdf_sample._pdf;
        result._terminal_mis_weight = mis_weight;
        if (competing_pdf > 0.0f)
            result._mis_weight = mis_weight;
    }

    result._irradiance = TransportCosineIrradianceSample(outgoing_radiance);
    result._valid = IrradianceIsFinite(result._irradiance.x) && IrradianceIsFinite(result._irradiance.y) &&
                    IrradianceIsFinite(result._irradiance.z);
    return result;
}

#ifdef __cplusplus
}
#endif

#undef LT_IRRADIANCE_INLINE
#undef LT_IRRADIANCE_OUT
#undef LT_IRRADIANCE_INOUT
#undef LT_IRRADIANCE_ZERO
#endif // AILU_LIGHT_TRANSPORT_IRRADIANCE_INTEGRATOR_HLSLI
