//info begin
//pass begin::
//name: SSRResolve
//vert: FullscreenVSMain
//pixel: SSRResolvePSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Blend: One,One,Zero,One
//Queue: Transparent
//pass end::
//pass begin::
//name: SSRDebug
//vert: FullscreenVSMain
//pixel: SSRDebugPSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Queue: Opaque
//pass end::
//info end

#include "common.hlsli"
#include "input.hlsli"
#include "cbuffer.hlsli"
#include "lighting.hlsli"
#include "snow_surface_optics.hlsli"
#include "fullscreen_quad.hlsli"

PerMaterialCBufferBegin
    int _SSRValid;
    int _SSRDebugMode;
PerMaterialCBufferEnd

TEXTURE2D(_SSRTexture)
TEXTURE2D(_GBuffer0)
TEXTURE2D(_GBuffer1)
TEXTURE2D(_GBuffer2)
TEXTURE2D(_GBuffer3)
TEXTURE2D(_CameraDepthTexture)

float4 SSRResolvePSMain(FullScreenPSInput input) : SV_TARGET
{
    const float2 uv = input.uv;
    const int2 pixel = int2(input.position.xy);
    const float depth = _CameraDepthTexture.Load(int3(pixel, 0)).r;
    if (depth == kZFar)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float2 gbuf0 = _GBuffer0.Load(int3(pixel, 0)).xy;
    const float4 gbuf1 = _GBuffer1.Load(int3(pixel, 0));
    const float4 gbuf2 = _GBuffer2.Load(int3(pixel, 0));
    const float4 environment_data = _GBuffer3.Load(int3(pixel, 0));
    const float3 world_pos = ComputeWorldSpacePosition(uv, depth, _MatrixIVP);
    const float3 normal = normalize(UnpackNormal(gbuf0));
    const float3 view_dir = normalize(_CameraPos.xyz - world_pos);
    const float3 albedo = gbuf1.rgb;
    const float roughness = gbuf1.w;
    const float metallic = gbuf2.w;
    const bool is_foliage_subsurface = environment_data.a < 0.0f;
    const bool snow_optics = IsSnowSurfaceEncoding(environment_data.a);
    const float dielectric_specular = is_foliage_subsurface ? 0.04f : DecodeSurfaceF0(environment_data.a);

    const float lod = roughness * PREFILTER_CUBEMAP_NUM;
    const float3 environment_reflection = RotateEnvironmentDirection(reflect(-view_dir, normal));
    const float3 prefiltered_radiance =
        SAMPLE_TEXTURECUBE_LOD(PrefilterEnvTex, g_AnisotropicClampSampler, environment_reflection, lod).rgb;
    const float environment_scale = (_RenderFeatureFlags & kRenderFeatureEnvironmentIbl) != 0u ? g_EnvironmentIntensity : 0.0f;
    float3 specular_radiance = prefiltered_radiance * environment_scale;
    if (_SSRValid != 0)
    {
        const float4 ssr_sample = SAMPLE_TEXTURE2D_LOD(_SSRTexture, g_LinearClampSampler, uv, 0);
        const float ssr_confidence = saturate(ssr_sample.a);
        specular_radiance = specular_radiance * (1.0f - ssr_confidence) + ssr_sample.rgb;
    }
    const float nv = saturate(dot(view_dir, normal));
    const float2 lut = SAMPLE_TEXTURE2D_LOD(IBLLut, g_LinearClampSampler, float2(nv, snow_optics ? 1.0f - roughness : roughness), 0.0).xy;
    const float ao = SAMPLE_TEXTURE2D(_OcclusionTex, g_LinearClampSampler, uv).r;
    const float3 specular = specular_radiance * EnvBRDF(metallic, albedo, lut, dielectric_specular);
    return float4(specular * (1.0f - DecodeSnowCrystalArea(environment_data.a)) * ao * GetPreExposure(), 0.0f);
}

float4 SSRDebugPSMain(FullScreenPSInput input) : SV_TARGET
{
    const float4 ssr_sample = SAMPLE_TEXTURE2D_LOD(_SSRTexture, g_LinearClampSampler, input.uv, 0);
    if (_SSRDebugMode == 2)
        return float4(ssr_sample.aaa, 1.0f);
    if (_SSRDebugMode == 3)
        return float4(ssr_sample.rgb, 1.0f);
    return float4(ssr_sample.rgb * GetPreExposure(), 1.0f);
}
