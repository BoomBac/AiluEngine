#ifndef __STANDARD_LIT_COMMON__
#define __STANDARD_LIT_COMMON__

#include "common.hlsli"
#include "input.hlsli"
#include "material_sampling.hlsli"
#include "object_box_bump.hlsli"

Texture2D _AlbedoTex : register(t0);
Texture2D _NormalTex : register(t1);
Texture2D _RoughnessTex : register(t2);
Texture2D _MetallicTex : register(t5);
Texture2D _SpecularTex : register(t3);
Texture2D _EmissionTex : register(t4);

PerMaterialCBufferBegin
	float4 _AlbedoValue; //0
	float4 _EmissionValue; //16
	float4 _SpecularValue; //32
	float  _RoughnessValue;
	float  _MetallicValue; //40
	float  _Anisotropy;
	uint   _SamplerMask; //44
	uint   _MaterialID;
	float  _AlphaCulloff;
	float _IOR;
	float _Transmission;
	float4 _AttenuationColor;
	float _AttenuationDistance;
    uint _AlbedoTexSamplerIndex;
    uint _NormalTexSamplerIndex;
    uint _RoughnessTexSamplerIndex;
    uint _MetallicTexSamplerIndex;
    uint _SpecularTexSamplerIndex;
    uint _EmissionTexSamplerIndex;
    uint _TextureViewMipBiasMask;
    uint _UseSourceDielectric;
    uint _TextureUVTransformMask; // Fill existing padding before the original float4; keep old field offsets unchanged.
    uint _RoughnessChannel; // RGBA = 0..3, RGB luminance = 4; default zero preserves legacy Red sampling. Reuse CB padding.
    uint _MetallicChannel;
    float4 _NormalHeightParameters; // strength, distance, BOX blend, mode (0=tangent, 1=height, 2=height+RGB)
    float4 _AlbedoTexUV; // Full per-slot authoring scale/offset
    float4 _NormalTexUV;
    float4 _RoughnessTexUV;
    float4 _MetallicTexUV;
    float4 _SpecularTexUV;
    float4 _EmissionTexUV;
    uint _AlbedoMultiplyRoughnessR; // Preview source Base Color multiply, not ambient occlusion. Legacy zero disables.
PerMaterialCBufferEnd


float MaterialViewMipBias(uint slot)
{
    return ResolveMaterialMipBias(_TextureViewMipBiasMask, slot, _TextureManualMipBias, _TextureMipBias);
}

float ScalarTextureChannel(float4 sample_value, uint channel)
{
    return channel == 4u ? dot(sample_value.rgb, float3(0.2126, 0.7152, 0.0722)) : sample_value[min(channel, 3u)];
}

float ResolveDielectricSpecular(SurfaceData surface)
{
    if (_UseSourceDielectric != 0u)
        return saturate(surface.specular.r);
    const float ior = max(_IOR, 1.0);
    return _Transmission > 0.0 ? pow((ior - 1.0) / (ior + 1.0), 2.0) : 0.04;
}

// Double-sided raster surfaces use the same shaded hemisphere in deferred and forward passes.
void OrientSurfaceToFace(inout SurfaceData surface, bool is_front_face)
{
    const float face_sign = is_front_face ? 1.0 : -1.0;
    surface.wnormal *= face_sign;
    surface.bitangent *= face_sign;
}

void InitSurfaceData(StandardPSInput input,out SurfaceData surface)
{
    const float2 albedo_uv = ResolveMaterialUV(input.uv0, _AlbedoTexUV, _TextureUVTransformMask, 0u);
    const float2 normal_uv = ResolveMaterialUV(input.uv0, _NormalTexUV, _TextureUVTransformMask, 1u);
    const float2 roughness_uv = ResolveMaterialUV(input.uv0, _RoughnessTexUV, _TextureUVTransformMask, 2u);
    const float2 metallic_uv = ResolveMaterialUV(input.uv0, _MetallicTexUV, _TextureUVTransformMask, 3u);
    const float2 specular_uv = ResolveMaterialUV(input.uv0, _SpecularTexUV, _TextureUVTransformMask, 4u);
    const float2 emission_uv = ResolveMaterialUV(input.uv0, _EmissionTexUV, _TextureUVTransformMask, 5u);
	surface.albedo = _AlbedoValue;
	if ((_SamplerMask & 2) && _NormalHeightParameters.w > 1.5)
	{
        surface.albedo = float4(EvaluateObjectBoxColor(_NormalTex, g_material_samplers[_NormalTexSamplerIndex],
            input, _NormalHeightParameters.z, MaterialViewMipBias(0u)), 1.0);
	}
	else if (_SamplerMask & 1)
	{
		surface.albedo *= _AlbedoTex.SampleBias(g_material_samplers[_AlbedoTexSamplerIndex], albedo_uv, MaterialViewMipBias(0u));
	}
	if(_SamplerMask & 2)
	{
		if (_NormalHeightParameters.w > 0.5)
			surface.wnormal = EvaluateObjectBoxBump(_NormalTex, g_material_samplers[_NormalTexSamplerIndex],
                                                       input, _NormalHeightParameters, MaterialViewMipBias(1u));
		else
		{
		surface.wnormal = UnpackTangentNormal(_NormalTex.SampleBias(g_material_samplers[_NormalTexSamplerIndex], normal_uv, MaterialViewMipBias(1u)).xy);
		surface.wnormal = normalize(mul(surface.wnormal,input.btn));
		}
	}
	else
		surface.wnormal = normalize(input.normal);
	if(_SamplerMask & 4)
	{
		surface.emssive = _EmissionTex.SampleBias(g_material_samplers[_EmissionTexSamplerIndex], emission_uv, MaterialViewMipBias(5u)).rgb;
#ifdef EMISSION_TEXTURE_FACTOR
        surface.emssive *= _EmissionValue.rgb;
#endif
	}
	else 
		surface.emssive = _EmissionValue.rgb;
    surface.roughness = _RoughnessValue;
    surface.metallic = _MetallicValue;
    if (_SamplerMask & 8)
    {
        const float4 roughness_sample = _RoughnessTex.SampleBias(g_material_samplers[_RoughnessTexSamplerIndex], roughness_uv, MaterialViewMipBias(2u));
        surface.roughness *= ScalarTextureChannel(roughness_sample, _RoughnessChannel);
        if (_AlbedoMultiplyRoughnessR != 0u)
            surface.albedo.rgb *= roughness_sample.r;
    }
    if (_SamplerMask & 64)
        surface.metallic *= ScalarTextureChannel(_MetallicTex.SampleBias(g_material_samplers[_MetallicTexSamplerIndex], metallic_uv,
            MaterialViewMipBias(3u)), _MetallicChannel);
	if (_SamplerMask & 16)
		surface.specular = _SpecularTex.SampleBias(g_material_samplers[_SpecularTexSamplerIndex], specular_uv, MaterialViewMipBias(4u)).rgb;
	else
	surface.specular = _SpecularValue.rgb;
	surface.anisotropy = _Anisotropy; 
	surface.tangent =   normalize(input.btn[2]);
	surface.bitangent = normalize(input.btn[1]);
}
void InitSurfaceDataCheckboard(StandardPSInput input,out SurfaceData surface)
{
	float2 uv10 = ResolveMaterialUV(input.uv0, _AlbedoTexUV, _TextureUVTransformMask, 0u) * 10;
	float2 uv100 = uv10 * 10;
	float3 c0 = lerp(0.4,1,_AlbedoTex.SampleBias(g_material_samplers[_AlbedoTexSamplerIndex], uv10, MaterialViewMipBias(0u)).b).rrr;
	float4 t1 = _AlbedoTex.SampleBias(g_material_samplers[_AlbedoTexSamplerIndex], uv100, MaterialViewMipBias(0u));
	float camera_fadeout =  1 - saturate(distance(_CameraPos.xyz,input.world_pos) / 10);
	float c1 = 1 - (lerp(0.4,1,t1.g) * t1.r * camera_fadeout);
	c0 *= c1.xxx;
	surface.albedo = c0.xxxx;
    const float2 normal_uv = ResolveMaterialUV(input.uv0, _NormalTexUV, _TextureUVTransformMask, 1u) * 200;
	surface.wnormal = UnpackTangentNormal(_NormalTex.SampleBias(g_material_samplers[_NormalTexSamplerIndex], normal_uv, MaterialViewMipBias(1u)).xy, 0.3f);
	surface.wnormal = lerp(float3(0,0,1),surface.wnormal,camera_fadeout);
	surface.wnormal = normalize(mul(surface.wnormal,input.btn));
	surface.emssive = 0.0.rrr;
	surface.roughness = lerp(0,1,c0.r);
	surface.metallic = 0;
	surface.specular = 0.0.xxx;
	surface.anisotropy = 0;
	surface.tangent = normalize(input.btn[2]);
	surface.bitangent = normalize(input.btn[1]);
}
#endif
