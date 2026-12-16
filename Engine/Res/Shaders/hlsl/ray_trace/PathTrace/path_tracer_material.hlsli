#ifndef PATH_TRACER_MATERIAL_HLSLI
#define PATH_TRACER_MATERIAL_HLSLI

#include "../rt_common.hlsli"
#include "../sampling.hlsli"
#include "../../bindless.hlsli"
#include "../../sampler.hlsli"
#include "../../material_sampling.hlsli"
#include "../../light_transport/material_eval.hlsli"
#include "../../light_transport/path_bsdf.hlsli"

float4 SamplePathTexture2D(uint texture_handle, uint sampler_index, float bias, float2 uv)
{
    if (!valid_bindless_handle(texture_handle))
        return 1.0.xxxx;
    return SampleMaterialTextureLevel(g_bindless_texture2d[NonUniformResourceIndex(texture_handle)], sampler_index, uv, 0.0f, bias + MATERIAL_MANUAL_MIP_BIAS);
}

bool IsPathMaterialTransmissive(MaterialData material_data)
{
    return material_data._transmission > 0.0f &&
           (valid_bindless_handle(material_data._metallic_tex) || material_data._metallic < 1.0f);
}

Material CreatePathMaterial(MaterialData material_data, float2 uv)
{
    const float2 base_color_uv = ResolveMaterialUV(uv, material_data._base_color_uv, material_data._uv_transform_mask, 0u);
    const float2 roughness_uv = ResolveMaterialUV(uv, material_data._roughness_uv, material_data._uv_transform_mask, 2u);
    const float2 metallic_uv = ResolveMaterialUV(uv, material_data._metallic_uv, material_data._uv_transform_mask, 3u);
    const float2 emission_uv = ResolveMaterialUV(uv, material_data._emission_uv, material_data._uv_transform_mask, 5u);
    PathMaterialParameters parameters;
    parameters._base_color = material_data._base_color;
    parameters._opacity = material_data._opacity;
    parameters._roughness = material_data._roughness;
    parameters._metallic = material_data._metallic;
    parameters._anisotropy = material_data._anisotropy;
    parameters._ior = material_data._ior;
    parameters._transmission = material_data._transmission;
    parameters._sigma_a = material_data._sigma_a;
    parameters._emission = material_data._emission;
    parameters._emission_strength = material_data._emission_strength;
    parameters._alpha_blend = (material_data._flags & AL_MATERIAL_FLAG_ALPHA_BLEND) != 0u;
    float4 base_sample = SamplePathTexture2D(material_data._base_color_tex, material_data._base_color_sampler, 0.0f, base_color_uv);
    float roughness_sample = SamplePathTexture2D(material_data._roughness_tex, material_data._roughness_sampler, 0.0f, roughness_uv).r;
    float metallic_sample = SamplePathTexture2D(material_data._metallic_tex, material_data._metallic_sampler, 0.0f, metallic_uv).r;
    float3 emission = material_data._emission;
    if (valid_bindless_handle(material_data._emission_tex))
        emission = SamplePathTexture2D(material_data._emission_tex, material_data._emission_sampler, 0.0f, emission_uv).rgb;
    return EvaluatePathMaterialSamples(parameters, base_sample.rgb, base_sample.a, roughness_sample, metallic_sample,
                                       emission, valid_bindless_handle(material_data._emission_tex));
}

TraceContext CreatePathTraceContext(Material material, bool front_face)
{
    return LtCreateTraceContext(material, front_face);
}

bool HasContinuousPathBSDF(Material material)
{
    return LtHasContinuousBsdf(material);
}

// 介质内传播的 Beer-Lambert 衰减。
// absorption 是每单位长度的吸收系数 (1/世界单位)，distance 是这一段在介质里走的距离。
// absorption 为 0 时严格返回 1（exp(-0) == 1），所以无损介质的行为与改动前逐像素一致。
// 这是「厚度感」的来源：全反射陷阱里的光行程远大于直穿光，会自然衰减，
// 薄处亮、厚处暗；没有它，无损介质里被困住的光永远不会损失。
//
// 注意量级：系数是「每世界单位」，所以对直径 0.88 的球，0.01 只损失 0.88%，
// 要有明显厚度感需要 1~10 这个量级。范围不该由 UI 滑条限定。
float3 ApplyMediumAbsorption(float3 sigma_a, float distance)
{
    return LtApplyMediumAbsorption(sigma_a, distance);
}

float3 OffsetPathRayOrigin(float3 position, float3 geometric_normal, float3 ray_direction, float hit_t)
{
    return LtOffsetRayOrigin(position, geometric_normal, ray_direction, hit_t);
}

#endif // PATH_TRACER_MATERIAL_HLSLI
