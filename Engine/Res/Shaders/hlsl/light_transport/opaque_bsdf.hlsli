#ifndef AILU_LIGHT_TRANSPORT_OPAQUE_BSDF_HLSLI
#define AILU_LIGHT_TRANSPORT_OPAQUE_BSDF_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_OPAQUE_INLINE inline
#else
#define LT_OPAQUE_INLINE
#endif

LT_OPAQUE_INLINE float OpaqueLuminance(float3 color)
{
    return LT_Dot(color, float3(0.2126f, 0.7152f, 0.0722f));
}

LT_OPAQUE_INLINE float OpaqueSpecularSamplingProbability(OpaqueMaterial material)
{
    const float3 f0 = LT_Lerp(float3(0.04f, 0.04f, 0.04f), material._albedo, material._metallic);
    const float diffuse_weight = OpaqueLuminance(material._albedo * (1.0f - material._metallic));
    const float specular_weight = OpaqueLuminance(f0);
    const float denominator = LT_Max(diffuse_weight + specular_weight, 1e-5f);
    return diffuse_weight <= 0.0f ? 1.0f : LT_Clamp(specular_weight / denominator, 0.05f, 0.95f);
}

LT_OPAQUE_INLINE float OpaqueSmithVisibility(float dot_nv, float dot_nl, float alpha)
{
    const float alpha_squared = alpha * alpha;
    const float lambda_v = dot_nl * LT_Sqrt((dot_nv - alpha_squared * dot_nv) * dot_nv + alpha_squared);
    const float lambda_l = dot_nv * LT_Sqrt((dot_nl - alpha_squared * dot_nl) * dot_nl + alpha_squared);
    return LT_Min(0.5f / (lambda_v + lambda_l), 65504.0f);
}

LT_OPAQUE_INLINE float3 OpaqueReflectionDirection(float3 wo, float3 h)
{
    return LT_Reflect(-wo, h);
}

LT_OPAQUE_INLINE OpaqueBsdfEval EvaluateOpaqueBsdfProfile(float3 n, float3 wo, float3 wi, OpaqueMaterial material,
                                                          bool use_vndf, bool has_sampled_h, float3 sampled_h)
{
    OpaqueBsdfEval result;
    result._value = float3(0.0f, 0.0f, 0.0f);
    result._pdf = 0.0f;
    result._valid = false;

    const float dot_nv = LT_Saturate(LT_Dot(n, wo));
    const float dot_nl = LT_Saturate(LT_Dot(n, wi));
    const float3 half_sum = wi + wo;
    const float half_length_squared = LT_Dot(half_sum, half_sum);
    if (dot_nv <= 0.0f || dot_nl <= 0.0f ||
        (has_sampled_h ? LT_Dot(sampled_h, sampled_h) <= 1e-12f : half_length_squared <= 1e-12f))
        return result;

    const float3 h = has_sampled_h ? sampled_h : half_sum * LT_Rsqrt(half_length_squared);
    const float dot_nh = LT_Saturate(LT_Dot(n, h));
    const float dot_vh = LT_Max(LT_Saturate(LT_Dot(wo, h)), 1e-4f);
    const float alpha = RoughnessToAlpha(material._roughness);
    const float distribution = material._roughness <= 1e-3f ? 0.0f : DPathGGX(alpha, n, h);
    const float visibility = OpaqueSmithVisibility(dot_nv, dot_nl, alpha);
    const float3 f0 = LT_Lerp(float3(0.04f, 0.04f, 0.04f), material._albedo, material._metallic);
    const float3 fresnel = FresnelSchlick(f0, 1.0f, dot_vh);
    const float3 diffuse_weight = (float3(1.0f, 1.0f, 1.0f) - fresnel) * (1.0f - material._metallic);
    const float3 diffuse = material._albedo / kTransportPi;
    const float3 specular = fresnel * (distribution * visibility);
    const float specular_probability = OpaqueSpecularSamplingProbability(material);
    const float diffuse_pdf = PdfCosineHemisphere(dot_nl);
    float specular_pdf = distribution * dot_nh / (4.0f * dot_vh + 1e-6f);
    if (use_vndf)
    {
        const float g1_over_nv = 2.0f / (dot_nv + LT_Sqrt(alpha * alpha + (1.0f - alpha * alpha) * dot_nv * dot_nv));
        specular_pdf = distribution * g1_over_nv * 0.25f;
    }

    result._value = diffuse_weight * diffuse + specular;
    result._pdf = LT_Lerp(diffuse_pdf, specular_pdf, specular_probability);
    result._valid = true;
    return result;
}

LT_OPAQUE_INLINE OpaqueBsdfEval EvaluateOpaqueBsdf(float3 n, float3 wo, float3 wi, OpaqueMaterial material)
{
    return EvaluateOpaqueBsdfProfile(n, wo, wi, material, true, false, float3(0.0f, 0.0f, 0.0f));
}

LT_OPAQUE_INLINE OpaqueBsdfEval EvaluateOpaqueBsdf(float3 n, float3 wo, float3 wi, OpaqueMaterial material, float3 sampled_h)
{
    const bool has_sampled_h = LT_Dot(sampled_h, sampled_h) > 0.0f;
    return EvaluateOpaqueBsdfProfile(n, wo, wi, material, true, has_sampled_h, sampled_h);
}

LT_OPAQUE_INLINE OpaqueBsdfEval EvaluateOpaqueBsdfWithHalfVector(float3 n, float3 wo, float3 wi, OpaqueMaterial material,
                                                                 float3 sampled_h, bool use_vndf)
{
    return EvaluateOpaqueBsdfProfile(n, wo, wi, material, use_vndf, true, sampled_h);
}

// Direction-only callers evaluate the accepted lobe separately; weight/PDF are supplied here only for a delta event.
LT_OPAQUE_INLINE OpaqueBsdfSample SampleOpaqueBsdfDirectionProfile(float3 n, float3 wo, OpaqueMaterial material, float r_select,
                                                                   float u1, float u2, bool use_vndf)
{
    OpaqueBsdfSample result;
    result._wi = float3(0.0f, 0.0f, 0.0f);
    result._weight = float3(0.0f, 0.0f, 0.0f);
    result._h = float3(0.0f, 0.0f, 0.0f);
    result._pdf = 0.0f;
    result._is_delta = false;
    result._valid = false;

    const float specular_probability = OpaqueSpecularSamplingProbability(material);
    if (r_select < specular_probability)
    {
        if (material._roughness <= 1e-3f)
        {
            result._wi = LT_Normalize(OpaqueReflectionDirection(wo, n));
            result._h = n;
            const float3 f0 = LT_Lerp(float3(0.04f, 0.04f, 0.04f), material._albedo, material._metallic);
            result._weight = FresnelSchlick(f0, 1.0f, LT_Saturate(LT_Dot(n, wo))) / specular_probability;
            result._pdf = specular_probability;
            result._is_delta = true;
            result._valid = LT_Dot(n, result._wi) > 0.0f;
            return result;
        }

        const float alpha = RoughnessToAlpha(material._roughness);
        const float3 h = use_vndf ? SampleGGXVndf(n, wo, alpha, u1, u2) : SampleGGX(n, alpha, u1, u2);
        result._h = h;
        result._wi = OpaqueReflectionDirection(wo, h);

        result._valid = true;
        return result;
    }
    else
    {
        result._h = float3(0.0f, 0.0f, 0.0f);
        result._wi = SampleCosineHemisphere(n, float2(u1, u2));
    }

    result._valid = true;
    return result;
}

LT_OPAQUE_INLINE OpaqueBsdfSample SampleOpaqueBsdfProfile(float3 n, float3 wo, OpaqueMaterial material, float r_select,
                                                          float u1, float u2, bool use_vndf)
{
    OpaqueBsdfSample result = SampleOpaqueBsdfDirectionProfile(n, wo, material, r_select, u1, u2, use_vndf);
    if (result._is_delta)
        return result;
    result._valid = false;
    const bool has_sampled_h = LT_Dot(result._h, result._h) > 0.0f;
    const OpaqueBsdfEval evaluation = EvaluateOpaqueBsdfProfile(n, wo, result._wi, material, use_vndf, has_sampled_h, result._h);
    if (!evaluation._valid || evaluation._pdf <= 0.0f)
        return result;

    result._weight = evaluation._value * (LT_Saturate(LT_Dot(n, result._wi)) / evaluation._pdf);
    result._pdf = evaluation._pdf;
    result._valid = true;
    return result;
}

LT_OPAQUE_INLINE OpaqueBsdfSample SampleOpaqueBsdf(float3 n, float3 wo, OpaqueMaterial material, float r_select, float u1, float u2)
{
    return SampleOpaqueBsdfProfile(n, wo, material, r_select, u1, u2, true);
}

#ifdef __cplusplus
}
#endif

#undef LT_OPAQUE_INLINE
#endif // AILU_LIGHT_TRANSPORT_OPAQUE_BSDF_HLSLI
