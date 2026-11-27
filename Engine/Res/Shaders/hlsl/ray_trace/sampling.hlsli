#ifndef __SAMPLING_HLSLI__
#define __SAMPLING_HLSLI__
#include "../light_transport/shared_math.hlsli"
#include "../light_transport/opaque_bsdf.hlsli"
#include "../light_transport/light_sampling.hlsli"
#include "../brdf.hlsli"
#include "../color_space_utils.hlsli"
#include "rt_common.hlsli"

struct RandomCtx
{
    uint4 seed;
    uint2 pixel;
};
void InitSeed(inout RandomCtx ctx,uint2 pixel, uint frame, uint bounce = 0)
{
    ctx.seed.x = pixel.x * 1973 + pixel.y * 9277 + frame * 26699 + bounce * 104729;
    ctx.pixel = pixel;
}

void pcg_hash(inout uint seed)
{
    seed = PcgHash(seed);
}

float rand(inout RandomCtx ctx)
{
    return SampleUnit(ctx.seed.x);
}

float2 rand2(inout RandomCtx ctx)
{
    return float2(rand(ctx), rand(ctx));
}

// 1: Heitz 2018 visible GGX normals; 0: legacy NDF sampling for controlled comparisons.
#ifndef SAMPLE_BRDF_VNDF_GGX
#define SAMPLE_BRDF_VNDF_GGX 1
#endif
#include "../light_transport/path_bsdf.hlsli"
//#define SAMPLE_BRDF_COSINE_HEMISPHERE 1
// n：单位法线（世界空间）
// 返回矩阵列为 (tangent, bitangent, normal)
void build_onb(float3 n, out float3 t, out float3 b)
{
    const Onb frame = BuildOnb(n);
    t = frame._tangent;
    b = frame._bitangent;
}

// seed 是 uint，用于产生随机数
float3 sample_cosine_hemisphere(float3 n, float r1, float r2)
{
    return SampleCosineHemisphere(n, float2(r1, r2));
}
//GTR2
float3 SampleGGX_VNDF(float3 n, float3 wo, float alpha, float u1, float u2)
{
    return SampleGGXVndf(n, wo, alpha, u1, u2);
}


// The cross product retains small slopes when dot(n, h) rounds to one.
float D_PathGGX(float alpha, float3 n, float3 h)
{
    return LtPathDggx(alpha, n, h);
}

float PdfGGX(float alpha, float dotNH, float dotVH)
{
    const float nh = saturate(dotNH);
    const float vh = max(saturate(dotVH), 1e-4f);
    const float a = max(alpha, 1e-6f);
    const float denominator = max(1.0f - nh * nh, 0.0f) + a * a * nh * nh;
    return (a * a / (PI * denominator * denominator)) * vh / 4.0f;
}

// 返回采样方向 wi 和对应的 PDF
struct SampleBRDFResult
{
    float3 wi;      // 采样方向（世界空间，指向表面外）
    float3 _delta_weight;
    float _delta_pdf;
    bool _is_delta; // 只有真正的离散镜面方向才可跳过光源 MIS；GGX 玻璃不是 delta
    // 这一步是折射（穿透）还是反射。体积吸收据此判断介质归属。
    bool _is_transmission;
    // 采样端实际选中的瓣和采样到的微表面法线。
    // 求值端必须原样使用这两个值，不能自己从 (wo, wi) 反推：
    // 近镜面时反推出来的 h 与 n 近乎垂直，反射解和折射解在数值上无法区分，
    // 反推会把方向与 pdf 算错（甚至把方向判掉），玻璃因此系统性偏暗。
    uint _lobe;
    float3 _h;
};

float ComputeBRDFSpecularSamplingProb(float3 base_color, float metallic)
{
    OpaqueMaterial material = (OpaqueMaterial)0;
    material._albedo = base_color;
    material._metallic = metallic;
    return OpaqueSpecularSamplingProbability(material);
}

float PdfSpecularBRDF(float3 n, float3 wo, float3 wi, float alpha)
{
    float nv = saturate(dot(n, wo));
    float nl = saturate(dot(n, wi));
    if (nv <= 0.0 || nl <= 0.0)
        return 0.0;

    float3 h = normalize(wi + wo);
    float nh = saturate(dot(n, h));
    float vh = max(saturate(dot(wo, h)), 1e-4);

#if SAMPLE_BRDF_VNDF_GGX
    float D = D_PathGGX(alpha, n, h);
    // p(h|wo) = D(h) G1(wo) (wo.h)/(n.wo); reflection Jacobian cancels wo.h.
    float g1_over_nv = 2.0f / (nv + sqrt(alpha * alpha + (1.0f - alpha * alpha) * nv * nv));
    return D * g1_over_nv * 0.25f;
#else
    float D = D_PathGGX(alpha, n, h);
    return D * nh / (4.0 * vh + 1e-6);
#endif
}

float PdfDiffuseBRDF(float3 n, float3 wi)
{
    return PdfCosineHemisphere(dot(n, wi));
}

float PdfMixedBRDF(float3 n, float3 wo, float3 wi, float alpha, float3 base_color, float metallic)
{
    float specular_prob = ComputeBRDFSpecularSamplingProb(base_color, metallic);
    float diffuse_pdf = PdfDiffuseBRDF(n, wi);
    float specular_pdf = PdfSpecularBRDF(n, wo, wi, alpha);
    return lerp(diffuse_pdf, specular_pdf, specular_prob);
}

float PdfMicrofacetNormal(float alpha, float3 n, float3 wo, float3 h)
{
    return LtPathPdfMicrofacetNormal(alpha, n, wo, h);
}

float3 BuildReflectionHalfVector(float3 wo, float3 wi)
{
    return LtBuildReflectionHalfVector(wo, wi);
}

// 折射瓣使用的半程向量。约定：wo 指回观察侧、wi 是出射方向，两者都朝表面之外。
//
// 对称配方 h = normalize(wi + wo) 对折射瓣不成立（约束两侧系数不同）。
// 正确解是系数交叉的加权和：
//   h = normalize(wi * ior_t + wo * ior_i)        （再做一次定向，使 dot(h, wo) > 0）
// 与折射采样端使用同一个微表面法线；后续 Jacobian 的分母必须按这两个 IOR 的系数构造。
//
// 注意两个容易踩的坑：
//   1) 系数不能写成 wi*ior_i + wo*ior_t（那是差值形式的等价物，大角度下完全错）；
//   2) 分子是「和」不是「差」——折射角小时 wi 与 wo 近乎反向，差值会灾难性相消。
// 该构造在透明（ior_i < ior_t）与出射（ior_i > ior_t）两种情况下都成立。
float3 BuildTransmissionHalfVector(float3 wo, float3 wi, float ior_i, float ior_t)
{
    return LtBuildTransmissionHalfVector(wo, wi, ior_i, ior_t);
}

float FresnelDielectric(float cos_i, float ior_i, float ior_t)
{
    return LtFresnelDielectric(cos_i, ior_i, ior_t);
}

// 采到该半程向量后选择反射（而非折射）的概率。采样与求值必须共用同一个函数，
// 否则 BSDF 采样分布和 NEE 的 pdf 对不上。
float GlassReflectionSelectProb(TraceContext ctx, float3 wo, float3 h)
{
    return LtGlassReflectionSelectProbability(ctx, wo, h);
}

// 反射瓣：f = D * G * F / (4 |n·wo| |n·wi|)，pdf = p(h|wo) / (4 |wo·h|)
//
// pdf 里那个 1/(4|wo·h|) 不能省：它是「半程向量分布 -> 出射方向分布」的 Jacobian。
// 少了它 pdf 会偏大 4 倍，反射能量被压到 1/4（法线入射实测 0.013 而非 0.052）。
float3 EvalGlassReflectionLobe(float3 n, float3 wo, float3 wi, float3 h,
                               float alpha, float fresnel, out float pdf)
{
    return LtEvaluateGlassReflectionLobe(n, wo, wi, h, alpha, fresnel, pdf);
}

// Walter 的粗糙介质 BTDF，按 radiance transport 加上 (ior_i/ior_t)^2。
// eta = ior_t/ior_i；denom = wi·h + wo·h/eta，与 h = normalize(wo*ior_i + wi*ior_t) 一致。
float3 EvalGlassTransmissionLobe(float3 n, float3 wo, float3 wi, float3 h,
                                 float alpha, float fresnel, float ior_i, float ior_t,
                                 out float pdf)
{
    return LtEvaluateGlassTransmissionLobe(n, wo, wi, h, alpha, fresnel, ior_i, ior_t, pdf);
}

// 不透明表面的 BRDF（GGX 高光 + Lambert 漫反射）。抽出来是为了让玻璃分支在
// `_transmission < 1` 时能把「非透射的那部分」按不透明表面着色。
float3 EvalOpaqueBRDF(TraceContext ctx, float3 n, float3 wo, float3 wi, out float pdf)
{
    return LtEvaluateOpaqueBrdf(ctx, n, wo, wi, pdf);
}

// 求值单个玻璃瓣。采样端与求值端共用这一份公式，任何一侧改了都必须同步。
//   reflect_prob：采样端选反射瓣的概率；只乘进 pdf，不能再乘进已包含 Fresnel 的 BSDF。
//   is_reflection：本次求值算的是反射瓣还是折射瓣。
float3 EvalGlassLobe(TraceContext ctx, float3 n, float3 wo, float3 wi, float3 h,
                     bool is_reflection, float reflect_prob, out float pdf)
{
    return LtEvaluateGlassLobe(ctx, n, wo, wi, h, is_reflection, reflect_prob, pdf);
}

// 完整的粗糙玻璃 BSDF：反射 + 折射，按 Fresnel 分瓣，
// 再按 `_transmission` 与不透明表面着色混合：
//   f = transmission * (f_R + f_T) + (1 - transmission) * f_opaque
// transmission = 1 时退化为纯玻璃，= 0 时退化为标准 PBR。
//
// BSDF 采样路径必须把「采样端选中的瓣 + 采样到的半程向量」传进来（lobe / sampled_h）。
// 不要试图从 (wo, wi) 反推 h 来判断瓣：近镜面玻璃下 h 与 n 近乎垂直，
// 反射解和折射解的 dot(n, h) 都趋近于 0、符号由浮点噪声决定，反推必然出错。
float3 EvalGlassBSDFAnalytic(TraceContext ctx, float3 n, float3 wo, float3 wi, out float pdf);

float3 EvalGlassBSDF(TraceContext ctx, float3 n, float3 wo, float3 wi,
                     uint lobe, float3 sampled_h, out float pdf)
{
    return LtEvaluateGlassBsdf(ctx, n, wo, wi, lobe, sampled_h, pdf);
}

// 任意方向求值（NEE / MIS）。
// 这里没有采样端上下文，只能由 (wo, wi) 解析反推对应瓣的半程向量。
// 近镜面时反推的权重不可靠，但这条路径只用于光源采样方向的 MIS 权重，
// 而近镜面玻璃采到的是 delta 瓣（不做光源 MIS），影响可以忽略。
float3 EvalGlassBSDFAnalytic(TraceContext ctx, float3 n, float3 wo, float3 wi, out float pdf)
{
    return LtEvaluateGlassBsdfAnalytic(ctx, n, wo, wi, pdf);
}

float PdfAreaFromSolidAngle(float pdf_omega, float dist2, float cos_theta_l)
{
    return PdfSolidAngleToArea(pdf_omega, dist2, cos_theta_l);
}

float PdfSolidAngleFromArea(float pdf_area, float dist2, float cos_theta_l)
{
    return PdfAreaToSolidAngle(pdf_area, dist2, cos_theta_l);
}

// SampleBRDFResult SampleSpecularBRDF_Direction(float3 n, float3 wo, float alpha, float r1, float r2)
// {
//     SampleBRDFResult result = (SampleBRDFResult)0;
// #if defined(SAMPLE_BRDF_VNDF_GGX)
//     result.h = SampleGGX_VNDF(n, wo, alpha, r1, r2);
//     result.wi = reflect(-wo, result.h);
//     if (dot(result.wi, n) <= 0.0)
//     {
//         result.pdf = 0.0;
//         return result;
//     }
//     float nh = saturate(dot(n, result.h));
//     float vh = max(saturate(dot(wo, result.h)), 1e-4);
//     float nv = max(saturate(dot(n, wo)), 1e-4);
//     float D = D_PathGGX(alpha, n, h);
//     float G1 = SmithG1GGX(nv, alpha);
//     result.pdf = D * G1 * nh / (4.0 * vh * nv + 1e-6);
// #else
//     result.h = SampleGGX(n, alpha, r1, r2);
//     result.wi = reflect(-wo, result.h);
//     if (dot(result.wi, n) <= 0.0)
//     {
//         return result;
//     }
// #endif
//     return result;
// }

// lobe / sampled_h 只在「求值的是刚刚采样出来的方向」时有效；
// 求值任意方向（NEE、MIS）时传 kBSDFLobeAnalytic，函数内部按解析反推处理。
static const uint kBSDFLobeAnalytic = 2u;

float3 EvalBRDF(TraceContext ctx,float3 n,float3 wo, float3 wi,out float pdf)
{
    return LtEvaluateBsdf(ctx, n, wo, wi, pdf);
}

// 采样端用它来「先采半程向量，再按 Fresnel 决定这一票是反射还是折射」。
// 这与 EvalGlassLobe 的混合 pdf 是同一套权重，因此估计量无偏。
bool SampleGlassLobeDirection(TraceContext ctx, float3 n, float3 wo, float r1, float r2, float r_lobe,
                              out uint lobe, out float3 h, out float3 wi)
{
    return LtSampleGlassLobeDirection(ctx, n, wo, r1, r2, r_lobe, lobe, h, wi);
}

SampleBRDFResult SampleOpaqueBRDF(TraceContext ctx, float3 n, float3 wo, float r_select, float r1, float r2)
{
    const LtBsdfSample sampled = LtSampleOpaqueBrdf(ctx, n, wo, r_select, r1, r2);
    SampleBRDFResult result = (SampleBRDFResult)0;
    result._lobe = sampled._lobe;
    result.wi = sampled._wi;
    result._h = sampled._h;
    result._is_delta = sampled._is_delta;
    result._delta_weight = sampled._delta_weight;
    result._delta_pdf = sampled._delta_pdf;
    return result;
}

// 采样一个出射方向。四个随机数严格分工，不复用：
//   r_select：在「不透明瓣 / 玻璃瓣」之间二选一（权重 1-tr / tr）
//   r1, r2  ：用于采样微表面法线（或余弦半球）
//   r_lobe  ：在玻璃内部选反射/折射，或在不透明部分选高光/漫反射
// 复用采样方向的随机数选瓣会让两者相关，估计量有偏。
SampleBRDFResult SampleBRDF(TraceContext ctx, float3 n, float3 wo, float r_select, float r1, float r2,
                            float r_lobe)
{
    const LtBsdfSample sampled = LtSampleBrdf(ctx, n, wo, r_select, r1, r2, r_lobe);
    SampleBRDFResult result = (SampleBRDFResult)0;
    result._lobe = sampled._lobe;
    result.wi = sampled._wi;
    result._delta_weight = sampled._delta_weight;
    result._delta_pdf = sampled._delta_pdf;
    result._is_delta = sampled._is_delta;
    result._is_transmission = sampled._is_transmission;
    result._h = sampled._h;
    return result;
}

LightSample SamplePointLight(SampleLightData light, float3 x, float2 u)
{
    return LtSamplePointLight(light, x, u);
}

LightSample SampleSpotLight(SampleLightData light, float3 x, float2 u)
{
    return LtSampleSpotLight(light, x, u);
}

//返回指向光源的入射方向wi，pdf为该方向的概率密度
LightSample SampleLight(SampleLightData light, float3 x, float3 n, inout RandomCtx ctx)
{
    float2 u = rand2(ctx);
    if (light._type == LIGHT_TYPE_DIRECTIONAL)
        return LtSampleDirectionalLight(light, u);
    if (light._type == LIGHT_TYPE_RECT_AREA)
        return LtSampleRectangleLight(light, x, u, true);
    if (light._type == LIGHT_TYPE_SPOT)
        return LtSampleSpotLight(light, x, u);
    if (light._type == LIGHT_TYPE_POINT)
        return LtSamplePointLight(light, x, u);
    return (LightSample)0;
}

LightSample SampleLight(SampleLightData light, float3 x, float3 n, float2 u)
{
    if (light._type == LIGHT_TYPE_DIRECTIONAL)
        return LtSampleDirectionalLight(light, u);
    if (light._type == LIGHT_TYPE_RECT_AREA)
        return LtSampleRectangleLight(light, x, u, false);
    if (light._type == LIGHT_TYPE_SPOT)
        return LtSampleSpotLight(light, x, u);
    if (light._type == LIGHT_TYPE_POINT)
        return LtSamplePointLight(light, x, u);
    return (LightSample)0;
}

#endif// __SAMPLING_HLSLI__
