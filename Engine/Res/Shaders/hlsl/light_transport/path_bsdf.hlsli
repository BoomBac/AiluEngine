#ifndef AILU_LIGHT_TRANSPORT_PATH_BSDF_HLSLI
#define AILU_LIGHT_TRANSPORT_PATH_BSDF_HLSLI

#include "opaque_bsdf.hlsli"

#ifndef SAMPLE_BRDF_VNDF_GGX
#define SAMPLE_BRDF_VNDF_GGX 1
#define LT_PATH_BSDF_DEFAULT_VNDF
#endif

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_PATH_BSDF_INLINE inline
#define LT_PATH_BSDF_OUT(type) type &
#define LT_PATH_BSDF_ZERO3 float3(0.0f, 0.0f, 0.0f)
#define LT_PATH_BSDF_ZERO_SAMPLE LtBsdfSample{}
#define LT_PATH_BSDF_ZERO_BOUNCE LtDielectricBounce{}
#define LT_PATH_BSDF_ZERO_OPAQUE OpaqueMaterial{}
#define LT_PATH_BSDF_ZERO_CONTEXT TraceContext{}
#define LT_PATH_BSDF_ALL_ZERO(value) ((value).x == 0.0f && (value).y == 0.0f && (value).z == 0.0f)
#define LT_PATH_BSDF_ANY_NONZERO(value) ((value).x != 0.0f || (value).y != 0.0f || (value).z != 0.0f)
    constexpr uint kLtBsdfLobeReflection = 0u;
    constexpr uint kLtBsdfLobeTransmission = 1u;
    constexpr uint kLtBsdfLobeAnalytic = 2u;
    constexpr uint kLtBsdfLobeOpaque = 3u;
    LT_PATH_BSDF_INLINE float LtBsdfAbs(float value) { return std::abs(value); }
    LT_PATH_BSDF_INLINE float LtBsdfSqrt(float value) { return std::sqrt(value); }
    LT_PATH_BSDF_INLINE float LtBsdfRsqrt(float value) { return 1.0f / std::sqrt(value); }
    LT_PATH_BSDF_INLINE float3 LtBsdfReflect(float3 incident, float3 normal) { return LT_Reflect(incident, normal); }
    LT_PATH_BSDF_INLINE float3 LtBsdfRefract(float3 incident, float3 normal, float eta)
    {
        const float cosine = LT_Dot(normal, incident);
        const float discriminant = 1.0f - eta * eta * (1.0f - cosine * cosine);
        if (discriminant < 0.0f)
            return LT_PATH_BSDF_ZERO3;
        return eta * incident - (eta * cosine + std::sqrt(discriminant)) * normal;
    }
    LT_PATH_BSDF_INLINE float LtBsdfExp(float value) { return std::exp(value); }
#else
#define LT_PATH_BSDF_INLINE
#define LT_PATH_BSDF_OUT(type) out type
#define LT_PATH_BSDF_ZERO3 0.0.xxx
#define LT_PATH_BSDF_ZERO_SAMPLE (LtBsdfSample)0
#define LT_PATH_BSDF_ZERO_BOUNCE (LtDielectricBounce)0
#define LT_PATH_BSDF_ZERO_OPAQUE (OpaqueMaterial)0
#define LT_PATH_BSDF_ZERO_CONTEXT (TraceContext)0
#define LT_PATH_BSDF_ALL_ZERO(value) all((value) == 0.0.xxx)
#define LT_PATH_BSDF_ANY_NONZERO(value) any((value) != 0.0.xxx)
static const uint kLtBsdfLobeReflection = 0u;
static const uint kLtBsdfLobeTransmission = 1u;
static const uint kLtBsdfLobeAnalytic = 2u;
static const uint kLtBsdfLobeOpaque = 3u;
float LtBsdfAbs(float value) { return abs(value); }
float LtBsdfSqrt(float value) { return sqrt(value); }
float LtBsdfRsqrt(float value) { return rsqrt(value); }
float3 LtBsdfReflect(float3 incident, float3 normal) { return reflect(incident, normal); }
float3 LtBsdfRefract(float3 incident, float3 normal, float eta) { return refract(incident, normal, eta); }
float LtBsdfExp(float value) { return exp(value); }
#endif

struct LtBsdfSample
{
    float3 _wi;
    float3 _delta_weight;
    float3 _h;
    float _delta_pdf;
    uint _lobe;
    bool _is_delta;
    bool _is_transmission;
};

struct LtDielectricBounce
{
    float3 _direction;
    float3 _throughput_weight;
    float _pdf;
    bool _valid;
    bool _is_transmission;
};

LT_PATH_BSDF_INLINE TraceContext LtCreateTraceContext(Material material, bool front_face)
{
    TraceContext context = LT_PATH_BSDF_ZERO_CONTEXT;
    context._mat = material;
    context._ior_i = front_face ? 1.0f : material._ior;
    context._ior_t = front_face ? material._ior : 1.0f;
    context._eta = context._ior_i / LT_Max(context._ior_t, 1e-6f);
    context._lobe = kLtBsdfLobeAnalytic;
    return context;
}

LT_PATH_BSDF_INLINE bool LtHasContinuousBsdf(Material material)
{
    if (material._roughness > 1e-3f)
        return true;
    return material._metallic < 1.0f && (!material._is_glass || material._transmission < 1.0f);
}

LT_PATH_BSDF_INLINE float LtFresnelDielectric(float cos_i, float ior_i, float ior_t)
{
    cos_i = LT_Saturate(LtBsdfAbs(cos_i));
    const float eta = ior_i / LT_Max(ior_t, 1e-6f);
    const float sin_t2 = eta * eta * LT_Max(0.0f, 1.0f - cos_i * cos_i);
    if (sin_t2 >= 1.0f)
        return 1.0f;

    const float cos_t = LtBsdfSqrt(LT_Max(0.0f, 1.0f - sin_t2));
    const float rs = (ior_i * cos_i - ior_t * cos_t) / LT_Max(ior_i * cos_i + ior_t * cos_t, 1e-6f);
    const float rp = (ior_t * cos_i - ior_i * cos_t) / LT_Max(ior_t * cos_i + ior_i * cos_t, 1e-6f);
    return LT_Saturate(0.5f * (rs * rs + rp * rp));
}

LT_PATH_BSDF_INLINE float LtGlassReflectionSelectProbability(TraceContext context, float3 outgoing, float3 half_vector)
{
    return LtFresnelDielectric(LT_Dot(outgoing, half_vector), context._ior_i, context._ior_t);
}

LT_PATH_BSDF_INLINE float3 LtBuildReflectionHalfVector(float3 outgoing, float3 incoming)
{
    float3 half_vector = outgoing + incoming;
    const float length_squared = LT_Dot(half_vector, half_vector);
    return length_squared > 1e-12f ? half_vector * LtBsdfRsqrt(length_squared) : LT_PATH_BSDF_ZERO3;
}

LT_PATH_BSDF_INLINE float3 LtBuildTransmissionHalfVector(float3 outgoing, float3 incoming, float ior_i, float ior_t)
{
    float3 half_vector = incoming * ior_t + outgoing * ior_i;
    const float length_squared = LT_Dot(half_vector, half_vector);
    if (length_squared <= 1e-12f)
        return LT_PATH_BSDF_ZERO3;
    half_vector *= LtBsdfRsqrt(length_squared);
    return LT_Dot(half_vector, outgoing) < 0.0f ? -half_vector : half_vector;
}

LT_PATH_BSDF_INLINE float LtPathDggx(float alpha, float3 normal, float3 half_vector)
{
    return DPathGGX(alpha, normal, half_vector);
}

LT_PATH_BSDF_INLINE float LtPathPdfMicrofacetNormal(float alpha, float3 normal, float3 outgoing, float3 half_vector)
{
#if SAMPLE_BRDF_VNDF_GGX
    const float normal_out = LtBsdfAbs(LT_Dot(normal, outgoing));
    const float view_half = LT_Dot(outgoing, half_vector);
    if (normal_out <= 0.0f || view_half <= 0.0f || LT_Dot(normal, half_vector) <= 0.0f)
        return 0.0f;
    const float g1_over_nv = 2.0f / (normal_out + LtBsdfSqrt(alpha * alpha + (1.0f - alpha * alpha) * normal_out * normal_out));
    return LtPathDggx(alpha, normal, half_vector) * g1_over_nv * view_half;
#else
    return LtPathDggx(alpha, normal, half_vector) * LT_Saturate(LtBsdfAbs(LT_Dot(normal, half_vector)));
#endif
}

LT_PATH_BSDF_INLINE float LtPathSmithVisibility(float normal_out, float normal_in, float alpha)
{
    return OpaqueSmithVisibility(normal_out, normal_in, alpha);
}

LT_PATH_BSDF_INLINE float3 LtEvaluateGlassReflectionLobe(float3 normal, float3 outgoing, float3 incoming, float3 half_vector,
                                                      float alpha, float fresnel, LT_PATH_BSDF_OUT(float) pdf)
{
    pdf = 0.0f;
    if (LT_PATH_BSDF_ALL_ZERO(half_vector))
        return LT_PATH_BSDF_ZERO3;
    const float normal_in = LtBsdfAbs(LT_Dot(normal, incoming));
    const float normal_out = LtBsdfAbs(LT_Dot(normal, outgoing));
    const float view_half = LtBsdfAbs(LT_Dot(outgoing, half_vector));
    if (normal_in <= 1e-6f || normal_out <= 1e-6f || view_half <= 1e-6f)
        return LT_PATH_BSDF_ZERO3;
    const float distribution = LtPathDggx(alpha, normal, half_vector);
    const float geometry = 4.0f * normal_in * normal_out * LtPathSmithVisibility(normal_out, normal_in, alpha);
    pdf = LtPathPdfMicrofacetNormal(alpha, normal, outgoing, half_vector) / LT_Max(4.0f * view_half, 1e-6f);
    const float value = distribution * geometry * fresnel / LT_Max(4.0f * normal_in * normal_out, 1e-6f);
    return float3(value, value, value);
}

LT_PATH_BSDF_INLINE float3 LtEvaluateGlassTransmissionLobe(float3 normal, float3 outgoing, float3 incoming, float3 half_vector,
                                                        float alpha, float fresnel, float ior_i, float ior_t,
                                                        LT_PATH_BSDF_OUT(float) pdf)
{
    pdf = 0.0f;
    if (LT_PATH_BSDF_ALL_ZERO(half_vector))
        return LT_PATH_BSDF_ZERO3;
    const float normal_in = LtBsdfAbs(LT_Dot(normal, incoming));
    const float normal_out = LtBsdfAbs(LT_Dot(normal, outgoing));
    const float view_half = LtBsdfAbs(LT_Dot(outgoing, half_vector));
    if (normal_in <= 1e-6f || normal_out <= 1e-6f || view_half <= 1e-6f)
        return LT_PATH_BSDF_ZERO3;
    const float incoming_half = LT_Dot(incoming, half_vector);
    const float outgoing_half = LT_Dot(outgoing, half_vector);
    const float eta = ior_t / LT_Max(ior_i, 1e-6f);
    const float denominator = incoming_half + outgoing_half / eta;
    if (LtBsdfAbs(denominator) <= 1e-6f)
        return LT_PATH_BSDF_ZERO3;
    const float distribution = LtPathDggx(alpha, normal, half_vector);
    const float geometry = 4.0f * normal_in * normal_out * LtPathSmithVisibility(normal_out, normal_in, alpha);
    const float denominator_squared = denominator * denominator;
    pdf = LtPathPdfMicrofacetNormal(alpha, normal, outgoing, half_vector) * LtBsdfAbs(incoming_half) / denominator_squared;
    const float value = (1.0f - fresnel) * distribution * geometry * LtBsdfAbs(incoming_half * outgoing_half) /
                        (LT_Max(normal_in * normal_out, 1e-6f) * denominator_squared * eta * eta);
    return float3(value, value, value);
}

LT_PATH_BSDF_INLINE float3 LtEvaluateOpaqueBrdf(TraceContext context, float3 normal, float3 outgoing, float3 incoming,
                                             LT_PATH_BSDF_OUT(float) pdf)
{
    OpaqueMaterial opaque_material = LT_PATH_BSDF_ZERO_OPAQUE;
    opaque_material._albedo = context._mat._albedo;
    opaque_material._roughness = context._mat._roughness;
    opaque_material._metallic = context._mat._metallic;
#if SAMPLE_BRDF_VNDF_GGX
    const bool use_vndf = true;
#else
    const bool use_vndf = false;
#endif
    const bool has_sampled_half = !context._mat._is_glass && context._lobe == kLtBsdfLobeReflection &&
                                  LT_PATH_BSDF_ANY_NONZERO(context._sampled_h);
    const OpaqueBsdfEval evaluation = EvaluateOpaqueBsdfProfile(normal, outgoing, incoming, opaque_material,
                                                                 use_vndf, has_sampled_half, context._sampled_h);
    pdf = evaluation._pdf;
    return evaluation._value;
}

LT_PATH_BSDF_INLINE float3 LtEvaluateGlassLobe(TraceContext context, float3 normal, float3 outgoing, float3 incoming,
                                             float3 half_vector, bool is_reflection, float reflect_probability,
                                             LT_PATH_BSDF_OUT(float) pdf)
{
    const float alpha = RoughnessToAlpha(context._mat._roughness);
    if (is_reflection)
    {
        const float3 value = LtEvaluateGlassReflectionLobe(normal, outgoing, incoming, half_vector, alpha, reflect_probability, pdf);
        pdf *= reflect_probability;
        return value;
    }
    const float3 value = LtEvaluateGlassTransmissionLobe(normal, outgoing, incoming, half_vector, alpha, reflect_probability,
                                                       context._ior_i, context._ior_t, pdf);
    pdf *= 1.0f - reflect_probability;
    return value;
}

LT_PATH_BSDF_INLINE float3 LtEvaluateGlassBsdfAnalytic(TraceContext context, float3 normal, float3 outgoing, float3 incoming,
                                                     LT_PATH_BSDF_OUT(float) pdf);

LT_PATH_BSDF_INLINE float3 LtEvaluateGlassBsdf(TraceContext context, float3 normal, float3 outgoing, float3 incoming,
                                             uint lobe, float3 sampled_half, LT_PATH_BSDF_OUT(float) pdf)
{
    pdf = 0.0f;
    const float transmission = LT_Saturate(context._mat._transmission);
    const float opaque_weight = 1.0f - transmission;
    if (lobe == kLtBsdfLobeOpaque)
        return LtEvaluateGlassBsdfAnalytic(context, normal, outgoing, incoming, pdf);
    float pdf_opaque = 0.0f;
    const float3 opaque_value = opaque_weight > 0.0f
        ? opaque_weight * LtEvaluateOpaqueBrdf(context, normal, outgoing, incoming, pdf_opaque) : LT_PATH_BSDF_ZERO3;
    const float reflect_probability = LtGlassReflectionSelectProbability(context, outgoing, sampled_half);
    float pdf_lobe = 0.0f;
    const float3 lobe_value = LtEvaluateGlassLobe(context, normal, outgoing, incoming, sampled_half,
                                                lobe == kLtBsdfLobeReflection, reflect_probability, pdf_lobe);
    pdf = transmission * pdf_lobe + opaque_weight * pdf_opaque;
    return transmission * lobe_value + opaque_value;
}

LT_PATH_BSDF_INLINE float3 LtEvaluateGlassBsdfAnalytic(TraceContext context, float3 normal, float3 outgoing, float3 incoming,
                                                     LT_PATH_BSDF_OUT(float) pdf)
{
    pdf = 0.0f;
    const float transmission = LT_Saturate(context._mat._transmission);
    const float opaque_weight = 1.0f - transmission;
    const float alpha = RoughnessToAlpha(context._mat._roughness);
    float pdf_opaque = 0.0f;
    const float3 opaque_value = opaque_weight > 0.0f
        ? opaque_weight * LtEvaluateOpaqueBrdf(context, normal, outgoing, incoming, pdf_opaque) : LT_PATH_BSDF_ZERO3;
    if (context._mat._is_smooth_dielectric)
    {
        pdf = opaque_weight * pdf_opaque;
        return opaque_value;
    }
    float3 half_reflection = LtBuildReflectionHalfVector(outgoing, incoming);
    if (LT_Dot(half_reflection, outgoing) < 0.0f)
        half_reflection = -half_reflection;
    const bool is_reflection = LT_Dot(normal, outgoing) * LT_Dot(normal, incoming) > 0.0f;
    const float3 half_transmission = LtBuildTransmissionHalfVector(outgoing, incoming, context._ior_i, context._ior_t);
    if (LT_PATH_BSDF_ALL_ZERO(half_transmission))
    {
        if (!is_reflection)
        {
            pdf = opaque_weight * pdf_opaque;
            return opaque_value;
        }
        float pdf_reflect_only = 0.0f;
        const float reflect_only_probability = LtGlassReflectionSelectProbability(context, outgoing, half_reflection);
        const float3 reflection_only = LtEvaluateGlassReflectionLobe(normal, outgoing, incoming, half_reflection, alpha,
                                                                    reflect_only_probability, pdf_reflect_only);
        pdf = transmission * reflect_only_probability * pdf_reflect_only + opaque_weight * pdf_opaque;
        return transmission * reflection_only + opaque_value;
    }
    const float reflect_probability = LtGlassReflectionSelectProbability(context, outgoing, half_reflection);
    const float transmit_probability = 1.0f - LtGlassReflectionSelectProbability(context, outgoing, half_transmission);
    float pdf_reflection = 0.0f;
    float pdf_transmission = 0.0f;
    const float3 reflection = is_reflection && reflect_probability > 0.0f
        ? LtEvaluateGlassReflectionLobe(normal, outgoing, incoming, half_reflection, alpha, reflect_probability, pdf_reflection)
        : LT_PATH_BSDF_ZERO3;
    const float3 refraction = !is_reflection && transmit_probability > 0.0f
        ? LtEvaluateGlassTransmissionLobe(normal, outgoing, incoming, half_transmission, alpha,
                                          1.0f - transmit_probability, context._ior_i, context._ior_t, pdf_transmission)
        : LT_PATH_BSDF_ZERO3;
    pdf = transmission * (reflect_probability * pdf_reflection + transmit_probability * pdf_transmission) +
          opaque_weight * pdf_opaque;
    return transmission * (reflection + refraction) + opaque_value;
}

LT_PATH_BSDF_INLINE float3 LtEvaluateBsdf(TraceContext context, float3 normal, float3 outgoing, float3 incoming,
                                        LT_PATH_BSDF_OUT(float) pdf)
{
    pdf = 1.0f;
    if (context._mat._is_glass)
    {
        if (context._lobe == kLtBsdfLobeAnalytic)
            return LtEvaluateGlassBsdfAnalytic(context, normal, outgoing, incoming, pdf);
        return LtEvaluateGlassBsdf(context, normal, outgoing, incoming, context._lobe, context._sampled_h, pdf);
    }
    return LtEvaluateOpaqueBrdf(context, normal, outgoing, incoming, pdf);
}

LT_PATH_BSDF_INLINE bool LtSampleGlassLobeDirection(TraceContext context, float3 normal, float3 outgoing,
                                                     float u1, float u2, float lobe_u,
                                                     LT_PATH_BSDF_OUT(uint) lobe,
                                                     LT_PATH_BSDF_OUT(float3) half_vector,
                                                     LT_PATH_BSDF_OUT(float3) incoming)
{
    lobe = kLtBsdfLobeReflection;
#if SAMPLE_BRDF_VNDF_GGX
    half_vector = SampleGGXVndf(normal, outgoing, RoughnessToAlpha(context._mat._roughness), u1, u2);
#else
    half_vector = SampleGGX(normal, RoughnessToAlpha(context._mat._roughness), u1, u2);
#endif
    if (LT_Dot(half_vector, normal) < 0.0f)
        half_vector = -half_vector;
    const float reflect_probability = LtGlassReflectionSelectProbability(context, outgoing, half_vector);
    const float outgoing_side = LT_Dot(outgoing, normal);
    if (lobe_u < reflect_probability)
    {
        incoming = LtBsdfReflect(-outgoing, half_vector);
        return LT_Dot(incoming, normal) * outgoing_side > 0.0f;
    }
    const float3 refracted = LtBsdfRefract(-outgoing, half_vector, context._eta);
#ifdef __cplusplus
    if (LT_Dot(refracted, refracted) < 1e-12f)
#else
    if (dot(refracted, refracted) < 1e-12f)
#endif
    {
        incoming = LtBsdfReflect(-outgoing, half_vector);
        return LT_Dot(incoming, normal) * outgoing_side > 0.0f;
    }
    lobe = kLtBsdfLobeTransmission;
    incoming = refracted;
    return true;
}

LT_PATH_BSDF_INLINE LtBsdfSample LtSampleOpaqueBrdf(TraceContext context, float3 normal, float3 outgoing,
                                                     float select_u, float u1, float u2)
{
    const Material material = context._mat;
    OpaqueMaterial opaque_material = LT_PATH_BSDF_ZERO_OPAQUE;
    opaque_material._albedo = material._albedo;
    opaque_material._roughness = material._roughness;
    opaque_material._metallic = material._metallic;
#if SAMPLE_BRDF_VNDF_GGX
    const bool use_vndf = true;
#else
    const bool use_vndf = false;
#endif
    const OpaqueBsdfSample sampled = SampleOpaqueBsdfDirectionProfile(normal, outgoing, opaque_material,
                                                                       select_u, u1, u2, use_vndf);
    LtBsdfSample result = LT_PATH_BSDF_ZERO_SAMPLE;
    result._lobe = material._is_glass ? kLtBsdfLobeOpaque : kLtBsdfLobeAnalytic;
    result._wi = sampled._wi;
    result._h = sampled._h;
    result._is_delta = sampled._is_delta;
    result._delta_weight = sampled._weight;
    if (sampled._is_delta)
        result._delta_pdf = (material._is_glass ? 1.0f - LT_Saturate(material._transmission) : 1.0f) * sampled._pdf;
#ifdef __cplusplus
    if (sampled._is_delta && !material._is_glass && sampled._valid == false)
        result._wi = LT_PATH_BSDF_ZERO3;
#else
    if (sampled._is_delta && !material._is_glass && !sampled._valid)
        result._wi = LT_PATH_BSDF_ZERO3;
#endif
    if (!sampled._is_delta && select_u < OpaqueSpecularSamplingProbability(opaque_material) && !material._is_glass)
        result._lobe = kLtBsdfLobeReflection;
    return result;
}

LT_PATH_BSDF_INLINE LtBsdfSample LtSampleBrdf(TraceContext context, float3 normal, float3 outgoing,
                                               float select_u, float u1, float u2, float lobe_u)
{
    LtBsdfSample result = LT_PATH_BSDF_ZERO_SAMPLE;
    const Material material = context._mat;
    if (material._is_glass)
    {
        const float transmission = LT_Saturate(material._transmission);
        if (select_u >= transmission)
            return LtSampleOpaqueBrdf(context, normal, outgoing, lobe_u, u1, u2);
        result._lobe = kLtBsdfLobeReflection;
        if (!LtSampleGlassLobeDirection(context, normal, outgoing, u1, u2, lobe_u,
                                        result._lobe, result._h, result._wi))
        {
            result._wi = LT_PATH_BSDF_ZERO3;
            return result;
        }
        result._is_delta = false;
        result._is_transmission = result._lobe == kLtBsdfLobeTransmission;
        return result;
    }
    return LtSampleOpaqueBrdf(context, normal, outgoing, select_u, u1, u2);
}

LT_PATH_BSDF_INLINE LtDielectricBounce LtSampleSmoothDielectric(TraceContext context, float3 normal, float3 outgoing,
                                                                 float lobe_u, float event_u)
{
    LtDielectricBounce result = LT_PATH_BSDF_ZERO_BOUNCE;
    const float transmission = LT_Saturate(context._mat._transmission);
    if (lobe_u >= transmission)
        return result;
    result._throughput_weight = float3(1.0f, 1.0f, 1.0f);
    const float fresnel = LtFresnelDielectric(LT_Dot(outgoing, normal), context._ior_i, context._ior_t);
    if (event_u < fresnel)
    {
        result._direction = LT_Normalize(LtBsdfReflect(-outgoing, normal));
        result._pdf = transmission * fresnel;
    }
    else
    {
        const float3 refracted = LtBsdfRefract(-outgoing, normal, context._eta);
        if (LT_Dot(refracted, refracted) <= 1e-12f)
        {
            result._direction = LT_Normalize(LtBsdfReflect(-outgoing, normal));
            result._pdf = transmission;
        }
        else
        {
            result._direction = LT_Normalize(refracted);
            result._pdf = transmission * (1.0f - fresnel);
            const float eta_squared = context._eta * context._eta;
            result._throughput_weight = float3(eta_squared, eta_squared, eta_squared);
            result._is_transmission = true;
        }
    }
    result._valid = result._pdf > 1e-6f;
    return result;
}

LT_PATH_BSDF_INLINE float LtDirectLightCosTheta(Material material, float3 normal, float3 incoming)
{
    const float cosine = LT_Dot(normal, incoming);
    return material._is_glass ? LtBsdfAbs(cosine) : LT_Saturate(cosine);
}

LT_PATH_BSDF_INLINE float3 LtPathShadingNormal(float3 geometric_normal, float3 shading_normal, float3 outgoing)
{
    return LT_Dot(shading_normal, outgoing) <= 0.0f ? geometric_normal : shading_normal;
}

LT_PATH_BSDF_INLINE float3 LtApplyMediumAbsorption(float3 sigma_a, float distance)
{
    float3 absorption = LT_Max(sigma_a, LT_PATH_BSDF_ZERO3);
#ifdef __cplusplus
    if (std::isnan(absorption.x)) absorption.x = 0.0f;
    if (std::isnan(absorption.y)) absorption.y = 0.0f;
    if (std::isnan(absorption.z)) absorption.z = 0.0f;
#else
    absorption = select(absorption != absorption, LT_PATH_BSDF_ZERO3, absorption);
#endif
    absorption = float3(LT_Min(absorption.x, 1e6f), LT_Min(absorption.y, 1e6f), LT_Min(absorption.z, 1e6f));
    float medium_distance = LT_Max(distance, 0.0f);
#ifdef __cplusplus
    if (std::isnan(medium_distance)) medium_distance = 0.0f;
#else
    medium_distance = medium_distance != medium_distance ? 0.0f : medium_distance;
#endif
    medium_distance = LT_Min(medium_distance, 1e6f);
    return float3(LtBsdfExp(-absorption.x * medium_distance), LtBsdfExp(-absorption.y * medium_distance),
                LtBsdfExp(-absorption.z * medium_distance));
}

LT_PATH_BSDF_INLINE float3 LtOffsetRayOrigin(float3 position, float3 geometric_normal, float3 ray_direction, float hit_t)
{
    const float epsilon = 1.0f / 65536.0f;
    const float cosine = LT_Max(LtBsdfAbs(LT_Dot(ray_direction, geometric_normal)), 1e-3f);
    const float offset = LT_Min(epsilon / cosine, 1.0f / 64.0f);
    const float side = LT_Dot(ray_direction, geometric_normal) >= 0.0f ? offset : -offset;
    return position + geometric_normal * side;
}

#undef LT_PATH_BSDF_INLINE
#undef LT_PATH_BSDF_OUT
#undef LT_PATH_BSDF_ZERO3
#undef LT_PATH_BSDF_ZERO_SAMPLE
#undef LT_PATH_BSDF_ZERO_BOUNCE
#undef LT_PATH_BSDF_ZERO_OPAQUE
#undef LT_PATH_BSDF_ZERO_CONTEXT
#undef LT_PATH_BSDF_ALL_ZERO
#undef LT_PATH_BSDF_ANY_NONZERO
#ifdef LT_PATH_BSDF_DEFAULT_VNDF
#undef SAMPLE_BRDF_VNDF_GGX
#undef LT_PATH_BSDF_DEFAULT_VNDF
#endif
#ifdef __cplusplus
}
#endif
#endif
