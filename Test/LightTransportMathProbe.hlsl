#pragma kernel LightTransportMathProbe
#include "hlsl/light_transport/shared_math.hlsli"
#include "hlsl/light_transport/opaque_bsdf.hlsli"

RWStructuredBuffer<uint> g_output : register(u0);

[numthreads(1, 1, 1)]
void LightTransportMathProbe(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint state = 0x12345678u;
    g_output[0] = PcgHash(state);
    g_output[1] = asuint(SampleUnit(state));
    g_output[2] = state;

    const float3 normal = float3(0.0f, 0.0f, 1.0f);
    const float3 direction = SampleCosineHemisphere(normal, float2(0.25f, 0.375f));
    g_output[3] = asuint(direction.x);
    g_output[4] = asuint(direction.y);
    g_output[5] = asuint(direction.z);
    g_output[6] = asuint(PdfCosineHemisphere(direction.z));
    g_output[7] = asuint(PowerHeuristic(0.25f, 0.5f));

    const float3 fresnel = FresnelSchlick(float3(0.04f, 0.2f, 0.8f), 1.0f, 0.4f);
    g_output[8] = asuint(fresnel.x);
    g_output[9] = asuint(fresnel.y);
    g_output[10] = asuint(fresnel.z);
    const float3 half_vector = normalize(float3(0.6f, 0.0f, 0.8f));
    g_output[11] = asuint(DPathGGX(0.3f, normal, half_vector));
    g_output[12] = asuint(PdfGGX_VNDF(0.3f, 0.8f, 0.6f, 0.9f));
    g_output[13] = asuint(SmithG1GGX(0.9f, 0.3f));
    g_output[14] = asuint(PdfAreaToSolidAngle(2.0f, 9.0f, 0.5f));
    g_output[15] = asuint(LightRangeAttenuation(2.0f, 10.0f));

    const float3 ggx = SampleGGX(normal, 0.3f, 0.4f, 0.2f);
    g_output[16] = asuint(ggx.x);
    g_output[17] = asuint(ggx.y);
    g_output[18] = asuint(ggx.z);
    const float3 view = normalize(float3(0.3f, 0.2f, 0.93f));
    const float3 vndf = SampleGGXVndf(normal, view, 0.3f, 0.4f, 0.2f);
    g_output[19] = asuint(vndf.x);
    g_output[20] = asuint(vndf.y);
    g_output[21] = asuint(vndf.z);

    OpaqueMaterial material;
    material._albedo = float3(1.0f, 1.0f, 1.0f);
    material._roughness = 0.5f;
    material._metallic = 0.0f;
    const OpaqueBsdfEval evaluation = EvaluateOpaqueBsdf(normal, normal, normal, material);
    const OpaqueBsdfSample bsdf_sample = SampleOpaqueBsdf(normal, normal, material, 0.99f, 0.25f, 0.25f);
    g_output[22] = asuint(evaluation._value.x);
    g_output[23] = asuint(evaluation._pdf);
    g_output[24] = asuint(bsdf_sample._wi.z);
    g_output[25] = asuint(bsdf_sample._weight.x);
    g_output[26] = asuint(bsdf_sample._pdf);
    g_output[27] = bsdf_sample._valid ? 1u : 0u;
    g_output[28] = bsdf_sample._is_delta ? 1u : 0u;
}
