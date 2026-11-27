#include "../Engine/Res/Shaders/hlsl/light_transport/material_eval.hlsli"

Texture2D<float4> g_texture : register(t0);
SamplerState g_sampler : register(s0);
RWStructuredBuffer<float4> g_output : register(u0);

cbuffer Query : register(b0)
{
    uint g_output_index;
    float g_u;
    float g_v;
    float g_lod;
    float g_manual_bias;
    uint g_material_mode;
};

[numthreads(1, 1, 1)]
void Main()
{
    const float4 sample_value = g_texture.SampleLevel(g_sampler, float2(g_u, g_v), g_lod + g_manual_bias);
    PathMaterialParameters parameters;
    parameters._base_color = float3(0.8f, 0.4f, 0.2f);
    parameters._opacity = 0.6f;
    parameters._roughness = g_material_mode == 2u ? 3.0f : g_material_mode == 3u ? 0.0f : 0.8f;
    parameters._metallic = g_material_mode == 2u ? 4.0f : 0.6f;
    parameters._anisotropy = 0.2f;
    parameters._ior = g_material_mode == 5u ? 0.2f : 1.5f;
    parameters._transmission = g_material_mode == 3u ? 0.7f : 0.0f;
    parameters._sigma_a = float3(-0.1f, 0.2f, 0.3f);
    parameters._emission = float3(2.0f, 1.0f, 0.5f);
    parameters._emission_strength = g_material_mode == 2u ? -1.0f : 2.0f;
    parameters._alpha_blend = g_material_mode == 3u || g_material_mode == 5u;
    const float4 material_sample = g_material_mode == 4u ? float4(1.0f, 1.0f, 1.0f, 1.0f) : sample_value;
    const Material material = EvaluatePathMaterialSamples(parameters, material_sample.rgb, material_sample.a,
        material_sample.r, material_sample.r, material_sample.rgb, g_material_mode != 1u && g_material_mode != 4u);
    const uint output = g_output_index * 6u;
    g_output[output] = sample_value;
    g_output[output + 1u] = float4(material._albedo, material._opacity);
    g_output[output + 2u] = float4(material._emission, material._roughness);
    g_output[output + 3u] = float4(material._metallic, material._anisotropy, material._ior, material._transmission);
    g_output[output + 4u] = float4(material._sigma_a, material._is_glass ? 1.0f : 0.0f);
    g_output[output + 5u] = float4(material._is_smooth_dielectric ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
}
