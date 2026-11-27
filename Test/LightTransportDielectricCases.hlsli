#ifndef AILU_LIGHT_TRANSPORT_DIELECTRIC_CASES_HLSLI
#define AILU_LIGHT_TRANSPORT_DIELECTRIC_CASES_HLSLI

#include "../Engine/Res/Shaders/hlsl/light_transport/path_bsdf.hlsli"

#ifdef __cplusplus
namespace LightTransportDielectricProbe
{
using namespace Ailu::Render::LightTransport;
using DielectricProbeValue = Ailu::Math::Vector4f;
#define LT_DIELECTRIC_INLINE inline
#define LT_DIELECTRIC_SQRT(value) std::sqrt(value)
#define LT_DIELECTRIC_ZERO(type) type{}
#else
typedef float4 DielectricProbeValue;
#define LT_DIELECTRIC_INLINE
#define LT_DIELECTRIC_SQRT(value) sqrt(value)
#define LT_DIELECTRIC_ZERO(type) (type)0
#endif

static const uint kDielectricProbeCount = 24u;

LT_DIELECTRIC_INLINE DielectricProbeValue EvaluateDielectricProbe(uint index)
{
    const float3 normal = float3(0.0f, 0.0f, 1.0f);
    if (index < 6u)
    {
        const float cosines[6] = {1.0f, 0.8660254038f, 0.5f, 0.2f, 0.0f, 0.754f};
        const float ior_inside[6] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.5f};
        const float ior_outside[6] = {1.5f, 1.5f, 1.5f, 1.5f, 1.5f, 1.0f};
        const float fresnel = LtFresnelDielectric(cosines[index], ior_inside[index], ior_outside[index]);
        return DielectricProbeValue(fresnel, cosines[index], ior_inside[index], ior_outside[index]);
    }

    if (index < 12u)
    {
        const uint test_index = index - 6u;
        Material material = LT_DIELECTRIC_ZERO(Material);
        material._albedo = float3(0.8f, 0.5f, 0.25f);
        material._roughness = 0.0f;
        material._metallic = 0.0f;
        material._ior = 1.5f;
        material._transmission = 0.75f;
        material._is_glass = true;
        material._is_smooth_dielectric = true;
        const bool front_face = test_index < 4u;
        const TraceContext context = LtCreateTraceContext(material, front_face);
        const float cos_theta = test_index >= 4u ? 0.2f : 0.8660254038f;
        const float3 outgoing = float3(LT_DIELECTRIC_SQRT(1.0f - cos_theta * cos_theta), 0.0f, cos_theta);
        const float lobe_samples[6] = {0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.9f};
        const float event_samples[6] = {0.0f, 0.5f, 0.99f, 0.5f, 0.99f, 0.5f};
        const LtDielectricBounce bounce = LtSampleSmoothDielectric(
            context, normal, outgoing, lobe_samples[test_index], event_samples[test_index]);
        return DielectricProbeValue(bounce._direction.x, bounce._direction.y, bounce._direction.z, bounce._pdf);
    }

    if (index < 15u)
    {
        const uint test_index = index - 12u;
        Material material = LT_DIELECTRIC_ZERO(Material);
        material._albedo = float3(0.8f, 0.5f, 0.25f);
        material._roughness = 0.35f;
        material._metallic = 0.0f;
        material._ior = 1.5f;
        material._transmission = test_index == 1u ? 1.0f : test_index == 2u ? 0.65f : 0.75f;
        material._is_glass = true;
        material._is_smooth_dielectric = false;
        const TraceContext context = LtCreateTraceContext(material, true);
        const float3 outgoing = LT_Normalize(float3(0.25f, 0.0f, 0.9682458366f));
        const float lobe_samples[3] = {0.0f, 0.99f, 0.99f};
        const LtBsdfSample sample = LtSampleBrdf(context, normal, outgoing, 0.1f, 0.27f, 0.41f,
                                                 lobe_samples[test_index]);
        TraceContext sampled_context = context;
        sampled_context._lobe = sample._lobe;
        sampled_context._sampled_h = sample._h;
        float pdf = 0.0f;
        const float3 value = LtEvaluateBsdf(sampled_context, normal, outgoing, sample._wi, pdf);
        return DielectricProbeValue(sample._wi.x, sample._wi.z, pdf, value.x);
    }

    if (index < 18u)
    {
        const uint test_index = index - 15u;
        Material material = LT_DIELECTRIC_ZERO(Material);
        material._albedo = float3(0.8f, 0.5f, 0.25f);
        material._roughness = 0.35f;
        material._metallic = 0.0f;
        material._ior = 1.5f;
        material._transmission = test_index == 0u ? 1.0f : test_index == 1u ? 0.65f : 0.0f;
        material._is_glass = test_index != 2u;
        material._is_smooth_dielectric = false;
        const TraceContext context = LtCreateTraceContext(material, true);
        const float3 outgoing = LT_Normalize(float3(0.25f, 0.0f, 0.9682458366f));
        const float3 half_vector = LT_Normalize(float3(0.2f, 0.0f, 0.9797958971f));
        const LtBsdfSample sample = LtSampleBrdf(context, normal, outgoing, 0.99f, 0.27f, 0.41f, 0.2f);
        float pdf = 0.0f;
        const float3 value = LtEvaluateBsdf(context, normal, outgoing, sample._wi, pdf);
        return DielectricProbeValue(sample._wi.x, sample._wi.z, pdf, value.x);
    }

    const float3 sigma_a = float3(0.1f, 0.5f, 2.0f);
    const float distances[6] = {0.0f, 1.25f, 2.0f, 0.0f, 1.25f, 2.0f};
    const float3 attenuation = LtApplyMediumAbsorption(sigma_a, distances[index - 18u]);
    return DielectricProbeValue(attenuation.x, attenuation.y, attenuation.z, distances[index - 18u]);
}

#ifdef __cplusplus
}
#endif

#undef LT_DIELECTRIC_INLINE
#undef LT_DIELECTRIC_SQRT
#undef LT_DIELECTRIC_ZERO
#endif
