#include "light_transport/shared_math.hlsli"
#include "light_transport/opaque_bsdf.hlsli"
#include "Render/ShaderFeatureInterop.h"
#include "Render/ShaderFeatureInterop.h"

#if defined(LT_INLINE) || defined(LT_INOUT) || defined(LT_PI) || defined(LT_OPAQUE_INLINE)
#error Light transport private macros must not leak into C++ consumers.
#endif

#if defined(float2) || defined(float3) || defined(float4) || defined(float4x4) || defined(int4) || defined(uint)
#error Shader interop types must be C++ aliases, not macros that rewrite qualified LightTransport names.
#endif

#if defined(float2) || defined(float3) || defined(float4) || defined(float4x4) || defined(int4) || defined(uint)
#error Shader interop types must be C++ aliases, not macros that rewrite qualified LightTransport names.
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace
{
    using namespace Ailu::Render::LightTransport;

    bool Check(bool condition, const char *message)
    {
        if (!condition)
            std::fprintf(stderr, "LightTransportMathSmoke: %s\n", message);
        return condition;
    }

    bool Near(float actual, float expected, float tolerance = 2.0e-6f)
    {
        return std::isfinite(actual) && std::abs(actual - expected) <= tolerance;
    }

    float Dot(const float3 &lhs, const float3 &rhs)
    {
        return lhs.x * rhs.x + lhs.y * rhs.y + lhs.z * rhs.z;
    }

    float Length(const float3 &value)
    {
        return std::sqrt(Dot(value, value));
    }

    bool TestPcgAndUnitSamples()
    {
        constexpr std::array<uint32_t, 8> kExpectedPcg{
            0x07BB2FE2u, 0x30BE035Eu, 0x7FDDB461u, 0x8D324821u,
            0x36DFF3B3u, 0x2FC72C1Du, 0xA1449479u, 0x52DD18B8u};
        uint32_t state = 0u;
        for (uint32_t expected : kExpectedPcg)
        {
            state = PcgHash(state);
            if (!Check(state == expected, "PCG sequence differs from fixed uint32 oracle"))
                return false;
        }

        uint32_t sample_state = 0u;
        constexpr std::array<float, 4> kExpectedSamples{0.0301999976f, 0.190399371f, 0.499476694f, 0.551548489f};
        for (float expected : kExpectedSamples)
        {
            const float sample = SampleUnit(sample_state);
            if (!Check(Near(sample, expected, 1.0e-7f) && sample >= 0.0f && sample < 1.0f,
                       "unit RNG sample differs from fixed sequence or escaped [0, 1)"))
                return false;
        }

        const RandomState first_seed = InitSampleSeed(17u, 29u, 43u);
        const RandomState repeated_seed = InitSampleSeed(17u, 29u, 43u);
        const RandomState next_sample_seed = InitSampleSeed(17u, 30u, 43u);
        const RandomState next_user_seed = InitSampleSeed(17u, 29u, 44u);
        if (!Check(first_seed._seed == 5311159u && first_seed._seed == repeated_seed._seed &&
                       first_seed._seed != next_sample_seed._seed &&
                       first_seed._seed != next_user_seed._seed,
                   "stable sample seed must repeat and distinguish sample index and user seed"))
            return false;
        return true;
    }

    bool TestOnbAndCosineSampling()
    {
        const float3 normal(0.26726124f, -0.53452248f, 0.80178373f);
        const Onb basis = BuildOnb(normal);
        if (!Check(Near(Dot(basis._tangent, basis._tangent), 1.0f) &&
                       Near(Dot(basis._bitangent, basis._bitangent), 1.0f) &&
                       Near(Dot(normal, basis._tangent), 0.0f) && Near(Dot(normal, basis._bitangent), 0.0f) &&
                       Near(Dot(basis._tangent, basis._bitangent), 0.0f),
                   "ONB vectors are not an orthonormal tangent frame"))
            return false;

        const float3 z_normal(0.0f, 0.0f, 1.0f);
        const float3 pole = SampleCosineHemisphere(z_normal, float2(0.0f, 0.37f));
        if (!Check(Near(pole.x, 0.0f) && Near(pole.y, 0.0f) && Near(pole.z, 1.0f),
                   "cosine sample at the pole differs from analytic direction"))
            return false;

        for (uint32_t index = 0u; index < 64u; ++index)
        {
            const float u = (static_cast<float>(index) + 0.5f) / 64.0f;
            const float v = std::fmod(static_cast<float>(index) * 0.61803398875f, 1.0f);
            const float3 direction = SampleCosineHemisphere(normal, float2(u, v));
            const float cosine = Dot(normal, direction);
            if (!Check(std::isfinite(direction.x) && std::isfinite(direction.y) && std::isfinite(direction.z) &&
                           Near(Length(direction), 1.0f, 3.0e-6f) && cosine >= -1.0e-6f &&
                           Near(PdfCosineHemisphere(cosine), std::max(cosine, 0.0f) * 0.31830988618f, 3.0e-6f),
                       "cosine sample or solid-angle PDF is invalid"))
                return false;
        }
        return Check(PdfCosineHemisphere(-0.2f) == 0.0f && std::isfinite(PdfCosineHemisphere(1.0f)),
                     "cosine PDF must be zero below the hemisphere and finite at the pole");
    }

    bool TestMisFresnelAndGgx()
    {
        if (!Check(PowerHeuristic(1.0f, 1.0f) == 0.5f && PowerHeuristic(2.0f, 1.0f) == 0.8f &&
                       Near(PowerHeuristic(1.0f, 2.0f) + PowerHeuristic(2.0f, 1.0f), 1.0f) &&
                       PowerHeuristic(0.0f, 0.0f) == 0.0f && PowerHeuristic(0.0f, 3.0f) == 0.0f,
                   "power heuristic fails balance, dominance, or zero-density cases"))
            return false;

        const float3 f0(0.04f, 0.2f, 0.8f);
        const float3 grazing = FresnelSchlick(f0, 1.0f, 0.0f);
        const float3 normal_incidence = FresnelSchlick(f0, 1.0f, 1.0f);
        if (!Check(Near(grazing.x, 1.0f) && Near(grazing.y, 1.0f) && Near(grazing.z, 1.0f) &&
                       Near(normal_incidence.x, f0.x) && Near(normal_incidence.y, f0.y) &&
                       Near(normal_incidence.z, f0.z),
                   "Schlick Fresnel misses its grazing or normal-incidence limit"))
            return false;

        if (!Check(Near(RoughnessToAlpha(0.5f), 0.25f) && Near(DPathGGX(0.5f, float3(0, 0, 1), float3(0, 0, 1)),
                                                                  1.27323954f) &&
                       Near(SmithG1GGX(1.0f, 0.5f), 1.0f) &&
                       Near(PdfGGX_VNDF(0.5f, 0.5f, 0.5f, 0.5f), 0.0518940343f, 3.0e-6f),
                   "GGX alpha, normal distribution, masking, or VNDF PDF differs from analytic oracle"))
            return false;

        const float grazing_pdf = PdfGGX_VNDF(0.5f, 0.5f, 0.5f, 1.0e-8f);
        if (!Check(std::isfinite(grazing_pdf) && grazing_pdf >= 0.0f,
                   "grazing VNDF PDF is not finite and non-negative"))
            return false;

        const float3 normal(0.0f, 0.0f, 1.0f);
        const float3 wo(0.3f, 0.4f, 0.866025404f);
        for (uint32_t index = 0u; index < 64u; ++index)
        {
            const float u = (static_cast<float>(index) + 0.5f) / 64.0f;
            const float v = std::fmod(static_cast<float>(index) * 0.61803398875f, 1.0f);
            const float3 ggx_h = SampleGGX(normal, 0.25f, u, v);
            const float3 vndf_h = SampleGGXVndf(normal, wo, 0.25f, u, v);
            if (!Check(std::isfinite(Length(ggx_h)) && Near(Length(ggx_h), 1.0f, 3.0e-6f) &&
                           Dot(normal, ggx_h) >= -1.0e-6f && std::isfinite(Length(vndf_h)) &&
                           Near(Length(vndf_h), 1.0f, 3.0e-6f) && Dot(normal, vndf_h) >= -1.0e-6f &&
                           Dot(wo, vndf_h) >= -1.0e-6f,
                       "GGX/VNDF half-vector sample is non-finite, non-unit, or outside its visible hemisphere"))
                return false;
        }
        return true;
    }

    bool TestLightPdfAndRange()
    {
        if (!Check(Near(PdfAreaToSolidAngle(0.5f, 9.0f, 0.6f), 7.5f) &&
                       PdfAreaToSolidAngle(1.0f, 1.0f, 0.0f) == 0.0f &&
                       PdfAreaToSolidAngle(-1.0f, 2.0f, 0.5f) == 0.0f &&
                       Near(PdfSolidAngleToArea(0.5f, 9.0f, 0.6f), 1.0f / 30.0f) &&
                       PdfSolidAngleToArea(0.0f, 9.0f, 0.6f) == 0.0f &&
                       PdfSolidAngleToArea(0.5f, 9.0f, 0.0f) == 0.0f,
                   "area/solid-angle density conversions fail the geometric Jacobian or invalid edge cases"))
            return false;

        if (!Check(Near(LightRangeAttenuation(5.0f, 10.0f), 0.87890625f) &&
                       LightRangeAttenuation(10.0f, 10.0f) == 0.0f &&
                       LightRangeAttenuation(2.0f, 0.0f) == 1.0f,
                   "light range attenuation differs from fixed range oracle"))
            return false;
        if (!Check(std::isfinite(LightRangeAttenuation(0.0f, 1.0f)),
                   "light range attenuation is not finite at the source"))
            return false;

        const float3 light_position(0.0f, 0.0f, 0.0f);
        const float point_attenuation = PointLightDistanceAttenuation(light_position, 0.0f, float3(0.0f, 0.0f, 2.0f));
        if (!Check(Near(point_attenuation, 0.25f),
                   "unranged point light must preserve inverse-square attenuation"))
            return false;

        constexpr float kPi = 3.14159265358979323846f;
        const float point_solid_angle = PointLightSolidAngle(light_position, 1.0f, float3(0.0f, 0.0f, 2.0f));
        const float expected_solid_angle = 2.0f * kPi * (1.0f - std::sqrt(0.75f));
        if (!Check(Near(point_solid_angle, expected_solid_angle) &&
                       Near(PointLightSolidAngle(light_position, 1.0f, light_position), 4.0f * kPi),
                   "point light subtended solid angle differs outside or inside its source"))
            return false;

        const float3 spot_direction(0.0f, 0.0f, 1.0f);
        const float spot_inside = SpotLightAngleAttenuation(light_position, spot_direction, 2.0f, -1.0f,
                                                            float3(3.0f, 0.0f, 4.0f));
        const float spot_outside = SpotLightAngleAttenuation(light_position, spot_direction, 2.0f, -1.0f,
                                                             float3(1.0f, 0.0f, 0.0f));
        return Check(Near(spot_inside, 0.36f) && spot_outside == 0.0f,
                     "spot angular attenuation differs from fixed cone boundary fixtures");
    }

    bool TestOpaqueBsdf()
    {
        const float3 n(0.0f, 0.0f, 1.0f);
        const OpaqueMaterial material{float3(1.0f, 1.0f, 1.0f), 0.5f, 0.0f};
        const OpaqueBsdfEval normal_eval = EvaluateOpaqueBsdf(n, n, n, material);
        if (!Check(normal_eval._valid && Near(normal_eval._value.x, 0.356507073f, 3.0e-6f) &&
                       Near(normal_eval._value.y, 0.356507073f, 3.0e-6f) &&
                       Near(normal_eval._value.z, 0.356507073f, 3.0e-6f) &&
                       Near(normal_eval._pdf, 0.366056369f, 3.0e-6f),
                   "white diffuse-plus-GGX BSDF value or VNDF mixture PDF differs from old GPU formula oracle"))
            return false;

        const OpaqueBsdfSample diffuse_sample = SampleOpaqueBsdf(n, n, material, 0.99f, 0.25f, 0.25f);
        if (!Check(diffuse_sample._valid && !diffuse_sample._is_delta && Near(Length(diffuse_sample._wi), 1.0f) &&
                       Near(Dot(n, diffuse_sample._wi), 0.866025404f),
                   "opaque BSDF cosine sample has invalid direction"))
            return false;

        const OpaqueBsdfEval sampled_eval = EvaluateOpaqueBsdf(n, n, diffuse_sample._wi, material);
        if (!Check(sampled_eval._valid && Near(diffuse_sample._pdf, sampled_eval._pdf, 4.0e-6f) &&
                       Near(diffuse_sample._weight.x, sampled_eval._value.x * Dot(n, diffuse_sample._wi) / sampled_eval._pdf, 4.0e-6f) &&
                       Near(diffuse_sample._weight.y, sampled_eval._value.y * Dot(n, diffuse_sample._wi) / sampled_eval._pdf, 4.0e-6f) &&
                       Near(diffuse_sample._weight.z, sampled_eval._value.z * Dot(n, diffuse_sample._wi) / sampled_eval._pdf, 4.0e-6f),
                   "sampled opaque throughput is inconsistent with BSDF value, cosine, and mixed PDF"))
            return false;

        const OpaqueMaterial metallic{float3(0.8f, 0.4f, 0.2f), 0.5f, 1.0f};
        const OpaqueBsdfEval below_surface = EvaluateOpaqueBsdf(n, n, float3(0.0f, 0.0f, -1.0f), metallic);
        if (!Check(below_surface._pdf == 0.0f &&
                       (!below_surface._valid || (below_surface._value.x == 0.0f && below_surface._value.y == 0.0f &&
                                                  below_surface._value.z == 0.0f)),
                   "opaque BSDF must reject below-surface directions"))
            return false;

        const OpaqueMaterial smooth_metal{float3(0.8f, 0.4f, 0.2f), 0.0f, 1.0f};
        const OpaqueBsdfSample delta = SampleOpaqueBsdf(n, n, smooth_metal, 0.5f, 0.37f, 0.81f);
        if (!Check(delta._valid && delta._is_delta && Near(Length(delta._wi), 1.0f) && Near(delta._wi.x, n.x) &&
                       Near(delta._wi.y, n.y) && Near(delta._wi.z, n.z) && Near(delta._pdf, 1.0f) &&
                       Near(delta._weight.x, smooth_metal._albedo.x) &&
                       Near(delta._weight.y, smooth_metal._albedo.y) &&
                       Near(delta._weight.z, smooth_metal._albedo.z),
                   "smooth pure-metal delta reflection differs from analytic normal-incidence fixture"))
            return false;

        const float3 grazing_wo(0.99995f, 0.0f, 0.01f);
        const OpaqueMaterial grazing_material{float3(0.8f, 0.6f, 0.4f), 0.1f, 0.2f};
        const OpaqueBsdfEval grazing_eval = EvaluateOpaqueBsdf(n, grazing_wo, grazing_wo, grazing_material);
        return Check(grazing_eval._valid && std::isfinite(grazing_eval._value.x) &&
                         std::isfinite(grazing_eval._value.y) && std::isfinite(grazing_eval._value.z) &&
                         std::isfinite(grazing_eval._pdf) && grazing_eval._pdf >= 0.0f,
                     "opaque BSDF grazing evaluation must stay finite");
    }
}

int main()
{
    const bool passed = TestPcgAndUnitSamples() && TestOnbAndCosineSampling() && TestMisFresnelAndGgx() &&
                        TestLightPdfAndRange() && TestOpaqueBsdf();
    std::printf("LightTransportMathSmoke %s\n", passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}
