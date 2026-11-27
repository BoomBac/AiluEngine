#ifndef AILU_LIGHT_TRANSPORT_MATERIAL_EVAL_HLSLI
#define AILU_LIGHT_TRANSPORT_MATERIAL_EVAL_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_MATERIAL_INLINE inline
#else
#define LT_MATERIAL_INLINE
#endif

// Logical material parameters, independent of GPU ABI and texture storage.
struct PathMaterialParameters
{
    float3 _base_color;
    float _opacity;
    float _roughness;
    float _metallic;
    float _anisotropy;
    float _ior;
    float _transmission;
    float3 _sigma_a;
    float3 _emission;
    float _emission_strength;
    bool _alpha_blend;
};

LT_MATERIAL_INLINE Material EvaluatePathMaterialSamples(PathMaterialParameters parameters, float3 base_rgb, float base_alpha,
                                                        float roughness_sample, float metallic_sample, float3 emission_rgb, bool emission_textured)
{
    Material material;
    material._albedo = LT_Max(parameters._base_color * base_rgb, float3(0.0f, 0.0f, 0.0f));
    material._opacity = parameters._alpha_blend ? LT_Saturate(parameters._opacity * base_alpha) : 1.0f;
    material._roughness = LT_Clamp(parameters._roughness * roughness_sample, 0.0f, 1.0f);
    material._metallic = LT_Saturate(parameters._metallic * metallic_sample);
    material._anisotropy = parameters._anisotropy;
    material._ior = LT_Max(parameters._ior, 1.0001f);
    material._transmission = LT_Saturate(parameters._transmission);
    material._sigma_a = LT_Max(parameters._sigma_a, float3(0.0f, 0.0f, 0.0f));
    const float3 emission = emission_textured ? emission_rgb : parameters._emission;
    material._emission = LT_Max(emission * LT_Max(parameters._emission_strength, 0.0f), float3(0.0f, 0.0f, 0.0f));
    material._is_glass = material._transmission > 0.0f && material._metallic < 1.0f;
    material._is_smooth_dielectric = material._is_glass && material._roughness <= 1e-3f;
    return material;
}

#undef LT_MATERIAL_INLINE
#ifdef __cplusplus
}
#endif
#endif
