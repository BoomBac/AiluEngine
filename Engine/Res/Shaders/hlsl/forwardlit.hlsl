//info begin
//pass begin::
//name: forward_standard_lit
//vert: ForwardVSMain
//pixel: ForwardPSMain
//Cull: Back
//ZWrite: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc
//multi_compile _ ALPHA_TEST
//multi_compile _ EMISSION_TEXTURE_FACTOR
//multi_compile _ LINEAR_ALPHA
//multi_compile _ PER_OBJECT_CB
//multi_compile _ AL_SNOW_OPTICS AL_SNOW_GLINT
//pass end::
//pass begin::
//name: ShadowCaster
//vert: VSMain
//pixel: PSMain
//Cull: Back
//Queue: Opaque
//ZWrite: On
//multi_compile _ ALPHA_TEST
//multi_compile _ CAST_POINT_SHADOW
//pass end::
//pass begin::
//name: forward_standard_lit_preview
//vert: ForwardVSMain
//pixel: ForwardPSMain
//Cull: Back
//ZWrite: On
//Queue: Opaque
//multi_compile _ ALPHA_TEST
//multi_compile _ EMISSION_TEXTURE_FACTOR
//multi_compile _ LINEAR_ALPHA
//multi_compile _ PER_OBJECT_CB
//multi_compile _ AL_SNOW_OPTICS AL_SNOW_GLINT
//pass end::
//Properties
//{
//	_AlphaCulloff("AlphaCulloff",Range(0,1)) = 0
//	_AlbedoTex("Albedo",Texture2D) = "white"
//	_NormalTex("Normal",Texture2D) = "white"
//	_EmissionTex("Emission",Texture2D) = "white"
//	_RoughnessTex("Roughness Texture",Texture2D) = "white"
//	_MetallicTex("Metallic Texture",Texture2D) = "white"
//	_SpecularTex("Specular",Texture2D) = "white"
//	_AlbedoTexUV("Albedo UV Scale Offset",Vector) = (1,1,0,0)
//	_NormalTexUV("Normal UV Scale Offset",Vector) = (1,1,0,0)
//	_RoughnessTexUV("Roughness UV Scale Offset",Vector) = (1,1,0,0)
//	_MetallicTexUV("Metallic UV Scale Offset",Vector) = (1,1,0,0)
//	_SpecularTexUV("Specular UV Scale Offset",Vector) = (1,1,0,0)
//	_EmissionTexUV("Emission UV Scale Offset",Vector) = (1,1,0,0)
//	_AlbedoValue("BaseColor",Color) = (1,1,1,0)
//	[HDR]_EmissionValue("Emission",Color) = (0,0,0,0)
//	_SpecularValue("Specular",Color) = (0,0,0,0)
//	_RoughnessValue("Roughness",Range(0,1)) = 0
//	_MetallicValue("Metallic",Range(0,1)) = 0
//	_Anisotropy("Anisotropy",Range(0,1)) = 0
//	_SnowSurfaceOptics("Snow Optics (0 Off, 1 On)",Range(0,1)) = 0
//	_SnowCrystalStrength("Snow Crystal Strength",Range(0,1.5)) = 0
//	_SnowDiffuseFootprintMM("Snow Diffuse Footprint (mm)",Range(0,30)) = 0
//	_SnowNormalStrength("Snow Normal Strength",Range(0,1)) = 0.5833333
//	_SnowCrystalTextureMode("Snow Texture Crystal (0 V3, 1 T1)",Range(0,1)) = 0
//	_SnowCrystalGrainScale("Snow Crystal Grain Scale",Range(0.25,4)) = 1
//	_SnowCrystalTex("Snow Crystal Moments (linear)",Texture2D) = "black"
//	_IOR("IOR",Range(0,3)) = 1
//	_Transmission("Transmission",Range(0,1)) = 0
	//	_AttenuationColor("Attenuation Color",Color) = (1,1,1,1)
	//	_AttenuationDistance("Attenuation Distance",Range(0,1000)) = 1
//}
//info end

//PER_OBJECT_CB：资产预览等非场景绘制路径没有 scene primitive 缓冲，切回 per-object cbuffer
#if defined(AL_SNOW_GLINT)
#define AL_SNOW_OPTICS 1
#endif
#if defined(PER_OBJECT_CB)
#include "standard_lit_common.hlsli"
#include "lighting.hlsli"
#else
#define AL_SCENE_PRIMITIVE 1
#include "standard_lit_common.hlsli"
#include "primitive.hlsli"
#include "lighting.hlsli"
#include "shadow_caster.hlsli"
#endif
#include "volumetric_fog_common.hlsli"
#include "atmosphere_common.hlsli"
Texture2D _ThinGlassSceneColor;

StandardPSInput ForwardVSMain(StandardVSInput v)
{
	StandardPSInput result;
        result.object_pos = v.position;
        result.object_normal = v.normal;
	v.tangent.xyz *= v.tangent.w;
#if defined(PER_OBJECT_CB)
        result.position = TransformToClipSpace(v.position);
        result.world_pos = TransformObjectToWorld(v.position);
        result.primitive_index = UINT32_MAX;
	float3 T = TransformNormal(v.tangent.xyz);
	float3 B = TransformNormal(cross(v.tangent.xyz, v.normal));
	float3 N = TransformNormal(v.normal);
#else
        const PrimitiveData primitive = LoadPrimitive(v.instance_id);
        result.primitive_index = GetPrimitiveIndex(v.instance_id);
	result.position = TransformPrimitiveToClipSpace(primitive, v.position);
	result.world_pos = TransformPrimitiveToWorld(primitive, v.position);
	float3 T = TransformPrimitiveNormal(primitive, v.tangent.xyz);
	float3 B = TransformPrimitiveNormal(primitive, cross(v.tangent.xyz, v.normal));
	float3 N = TransformPrimitiveNormal(primitive, v.normal);
#endif
	result.normal = N;
	result.uv0 = v.uv0;
	result.btn = float3x3(T, B, N);
	return result;
}

float4 ForwardPSMain(StandardPSInput input, bool is_front_face : SV_IsFrontFace) : SV_TARGET
{
	SurfaceData surface_data;
	InitSurfaceData(input, surface_data);
    OrientSurfaceToFace(surface_data, is_front_face);
#if defined(AL_SNOW_OPTICS)
    ApplySnowCrystalRoughness(input, surface_data);
#endif
	float alpha = surface_data.albedo.a;
#ifndef LINEAR_ALPHA
	alpha = pow(alpha,0.4545);
#endif
#ifdef ALPHA_TEST
	clip(alpha - _AlphaCulloff);
#endif
#if defined(AL_SNOW_OPTICS)
#if defined(AL_SNOW_GLINT)
    float3 diffuse_normal = EvaluateSnowDiffuseNormal(input, surface_data, is_front_face);
    if (UseSnowCrystalOptics(surface_data)) {
        const float3 geometric = normalize(input.normal)*(is_front_face ? 1.0f : -1.0f);
        surface_data.wnormal = SnowScaleNormal(normalize(lerp(surface_data.wnormal,diffuse_normal,0.5f)), geometric);
        diffuse_normal = surface_data.wnormal;
    }
    float3 crystal_normal; float crystal_area;
    EvaluateSnowCrystalMaterial(input,surface_data,crystal_normal,crystal_area);
#else
    const float3 diffuse_normal = EvaluateSnowDiffuseNormal(input, surface_data, is_front_face);
#endif
    float3 irradiance = EvaluateEnvironmentIrradiance(diffuse_normal);
#else
    float3 irradiance = EvaluateEnvironmentIrradiance(surface_data.wnormal);
#endif
#if !defined(PER_OBJECT_CB)
    const PrimitiveData primitive = g_primitive_data[input.primitive_index];
    if (HasPrimitiveStaticGI(primitive))
#if defined(AL_SNOW_OPTICS)
        irradiance = EvaluatePrimitiveStaticIrradiance(primitive, diffuse_normal);
#else
        irradiance = EvaluatePrimitiveStaticIrradiance(primitive, surface_data.wnormal);
#endif
#endif
    float2 screen_uv = input.position.xy * _ScreenParams.xy;
    float transmission = saturate(_Transmission) * (1.0 - saturate(surface_data.metallic));
#if defined(PER_OBJECT_CB)
    transmission = 0.0;
#else
    uint glass_width, glass_height;
    _ThinGlassSceneColor.GetDimensions(glass_width, glass_height);
    transmission *= glass_width > 1 && glass_height > 1 ? 1.0 : 0.0;
#endif
    float dielectric_specular = ResolveDielectricSpecular(surface_data);
#if defined(AL_SNOW_OPTICS)
    float3 light;
    [branch] if(UseSnowSurfaceOptics(surface_data))
        light = CalculateLightPBR(surface_data, input.world_pos, input.uv0, irradiance, irradiance,
            false, 1.0f - transmission, dielectric_specular, 0.0f.xxx, 0.0f, false, 1.0f,
#if defined(AL_SNOW_GLINT)
            AtmosphereMainSunTransmission(input.world_pos), true, diffuse_normal, crystal_area, crystal_normal);
#else
            AtmosphereMainSunTransmission(input.world_pos), true, diffuse_normal);
#endif
    else
        light = CalculateLightPBR(surface_data, input.world_pos, input.uv0, irradiance, irradiance,
            false, 1.0f - transmission, dielectric_specular, 0.0f.xxx, 0.0f, false, 1.0f,
            AtmosphereMainSunTransmission(input.world_pos), false);
    light = max(0.0f, light);
#else
    float3 light = max(0.0, CalculateLightPBR(surface_data, input.world_pos, input.uv0, irradiance, irradiance,
                                            false, 1.0 - transmission, dielectric_specular,
                                            0.0.xxx, 0.0, false, 1.0, AtmosphereMainSunTransmission(input.world_pos)));
#endif
    light += surface_data.emssive;
    float view_depth = mul(_MatrixV, float4(input.world_pos, 1.0f)).z;
    if (transmission > 0.0)
    {
        float nv = saturate(abs(dot(normalize(_CameraPos.xyz - input.world_pos), surface_data.wnormal)));
        float fresnel = dielectric_specular > 0.0 ? F_Schlick(dielectric_specular.xxx, nv).r : 0.0;
        float3 throughput = transmission * (1.0 - fresnel) * saturate(surface_data.albedo.rgb);
        // The snapshot is already fogged. Only the new surface contribution needs foreground fog.
        float3 L,T; QueryViewMedium(screen_uv,view_depth,L,T);
        light = light*T+(1.0-throughput)*L;
        light += throughput * _ThinGlassSceneColor.SampleLevel(g_LinearClampSampler, screen_uv, 0).rgb;
    }
    else
        light = ApplyVolumetricFogStraight(light, screen_uv, view_depth);
    return float4(light * GetPreExposure(), alpha);
}
