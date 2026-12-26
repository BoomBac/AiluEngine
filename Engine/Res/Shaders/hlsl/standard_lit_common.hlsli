#ifndef __STANDARD_LIT_COMMON__
#define __STANDARD_LIT_COMMON__

#include "common.hlsli"
#include "input.hlsli"
#include "material_sampling.hlsli"
#include "object_box_bump.hlsli"
#if defined(AL_SNOW_OPTICS)
#include "snow_surface_optics.hlsli"
#endif

Texture2D _AlbedoTex : register(t0);
Texture2D _NormalTex : register(t1);
Texture2D _RoughnessTex : register(t2);
Texture2D _MetallicTex : register(t5);
Texture2D _SpecularTex : register(t3);
Texture2D _EmissionTex : register(t4);
#if defined(AL_SNOW_GLINT)
Texture2D _SnowCrystalTex : register(t27);
#endif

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
#if defined(AL_SNOW_OPTICS)
    float _SnowSurfaceOptics; // 0 = StandardLit; 1 = opaque dielectric snow. Existing CB tail padding.
    float _SnowCrystalStrength; // Opt-in sparse polished grains; no new texture or material pass.
    float _SnowDiffuseFootprintMM; // 0 = same normal as spec; positive = optical grain-scale normal average.
#if defined(AL_SNOW_GLINT)
    float _SnowNormalStrength; // V3 only; relative to original BC5 slope.
    float _SnowCrystalTextureMode; // 0 V3, 1 T1, opt-in.
    float _SnowCrystalGrainScale; // 1 = validated .256 m tile, >1 = larger grains.
    uint _SnowCrystalTexSamplerIndex;
#endif
#endif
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
#if defined(AL_SNOW_OPTICS)
}

// Snow optics are an explicit opaque-dielectric mode, not thin foliage.
bool UseSnowSurfaceOptics(SurfaceData surface)
{
    return _SnowSurfaceOptics >= 0.5f && surface.metallic <= 1e-4f && _Transmission <= 1e-4f
        && all(abs(surface.emssive) <= 1e-6f); // Snow cannot repurpose the emission payload if emissive is nonzero.
}

uint SnowCrystalHash(uint2 cell)
{
    uint h = cell.x * 0x9e3779b9u ^ cell.y * 0x85ebca6bu;
    h ^= h >> 16u; h *= 0x7feb352du; h ^= h >> 15u; h *= 0x846ca68bu; h ^= h >> 16u;
    return h;
}

// A physically bounded roughness variation, not a stochastic screen-space light source.
// NormalTex UV is meter-calibrated: one period = .512 m. Fixed 2.5 mm grain cells;
// ~1/8 carry a polished face. Pixel footprint fades unresolved patches into the base GGX.
// Keep original perturbed normals and F0 so highlight direction follows real illumination.
#if defined(AL_SNOW_GLINT)
bool UseSnowCrystalOptics(SurfaceData surface) {
    return _SnowSurfaceOptics >= 0.5f && UseSnowSurfaceOptics(surface) && ResolveDielectricSpecular(surface) <= 0.062f;
}
float3 SnowScaleNormal(float3 n, float3 geometric) {
    float strength = saturate(_SnowNormalStrength);
    return normalize(lerp(geometric, n, strength));
}
// For V3 the smooth bed is independently retained in GBuffer0. GBuffer2.rg
// holds the orientation of a sparse, physical polished patch, not a color.
void EvaluateSnowCrystalPatch(StandardPSInput input, SurfaceData surface, out float3 crystal_normal, out float crystal_area)
{
    crystal_normal = surface.wnormal;
    crystal_area = 0.0f;
    const float2 uv = ResolveMaterialUV(input.uv0, _NormalTexUV, _TextureUVTransformMask, 1u);
    const float2 q = uv * (0.512f / 0.0016f);
    const float footprint = max(length(ddx(q)), length(ddy(q)));
    const float fade = 1.0f - smoothstep(0.25f, 0.75f, footprint);
    if (!UseSnowCrystalOptics(surface) || fade <= 0.0f || _SnowCrystalStrength <= 0.0f) return;
    const uint2 cell = asuint(int2(floor(q)));
    const uint hash = SnowCrystalHash(cell);
    if ((hash & 3u) != 0u) return;
    const uint orientation = SnowCrystalHash(cell ^ uint2(0x794fbc29u,0x356792adu));
    const float2 center = 0.5f.xx + (float2((hash >> 3u) & 255u, (hash >> 11u) & 255u) / 255.0f - 0.5f) * 0.16f;
    const float radius = lerp(0.30f,0.42f,float((hash >> 19u) & 255u)/255.0f);
    // Analytic edge coverage and continuous LOD fade; far field returns the broad base lobe.
    const float w = max(0.04f, footprint * 0.65f);
    const float coverage = saturate(0.5f + (radius - length(frac(q)-center))/w);
    const float angle = 6.28318530718f * float(orientation & 65535u)/65536.0f;
    const float slope = 0.24f * sqrt(float((orientation >> 16u) & 65535u)/65536.0f);
    float3 tangent,bitangent;
    OrthonormalBasis(surface.wnormal,tangent,bitangent);
    crystal_normal = normalize(surface.wnormal + slope * (cos(angle)*tangent+sin(angle)*bitangent));
    crystal_area = saturate(_SnowCrystalStrength) * 0.25f * coverage * fade;
}
#endif
#if defined(AL_SNOW_GLINT)
#include "snow_texture_crystal.hlsli"
#endif
void ApplySnowCrystalRoughness(StandardPSInput input, inout SurfaceData surface)
{
#if defined(AL_SNOW_GLINT)
    if (_SnowSurfaceOptics < 0.5f || _SnowCrystalStrength <= 0.0f || UseSnowCrystalOptics(surface))
#else
    if (_SnowSurfaceOptics < 0.5f || _SnowCrystalStrength <= 0.0f)
#endif
        return;
    const float2 uv = ResolveMaterialUV(input.uv0, _NormalTexUV, _TextureUVTransformMask, 1u);
    const float2 q = uv * (0.512f / 0.0025f);
    const float footprint = max(length(ddx(q)), length(ddy(q)));
    const float lod_fade = 1.0f - smoothstep(0.18f, 0.42f, footprint);
    if (lod_fade <= 0.0f || !UseSnowSurfaceOptics(surface)) return;
    const uint h = SnowCrystalHash(asuint(int2(floor(q))));
    if ((h & 7u) != 0u) return;
    const float2 center = 0.5f.xx + (float2((h >> 3u) & 255u, (h >> 11u) & 255u) / 255.0f - 0.5f) * 0.22f;
    const float radius = lerp(0.25f, 0.34f, float((h >> 19u) & 255u) / 255.0f);
    const float edge = max(0.035f, footprint * 0.5f);
    const float coverage = saturate((radius - length(frac(q) - center)) / edge);
    surface.roughness = lerp(surface.roughness, min(surface.roughness, 0.14f), saturate(_SnowCrystalStrength) * coverage * lod_fade);
}

// Directional normal-footprint surrogate for transport across neighboring grains.
// This does not transfer irradiance across silhouettes/shadows and is NOT BSSRDF.
// One normal-map period is .512 m; material UV scale must be physically calibrated.
bool HasSnowDiffuseFootprint(SurfaceData surface)
{
    return UseSnowSurfaceOptics(surface) && _SnowDiffuseFootprintMM > 0.0f && (_SamplerMask & 2u) != 0u
        && _NormalHeightParameters.w <= 0.5f;
}
float3 EvaluateSnowDiffuseNormal(StandardPSInput input, SurfaceData surface, bool is_front_face)
{
    [branch] if (_SnowSurfaceOptics < 0.5f || _SnowDiffuseFootprintMM <= 0.0f || (_SamplerMask & 2u) == 0u || _NormalHeightParameters.w > 0.5f) return surface.wnormal;
    const float2 uv = ResolveMaterialUV(input.uv0, _NormalTexUV, _TextureUVTransformMask, 1u);
    uint width, height, mip_count;
    _NormalTex.GetDimensions(0u, width, height, mip_count);
    const float2 dim = float2(width,height);
    const float lod_screen = log2(max(max(length(ddx(uv)*dim),length(ddy(uv)*dim)),1.0f));
    if (!UseSnowSurfaceOptics(surface)) return surface.wnormal;
    const float lod_physical = log2(max(_SnowDiffuseFootprintMM * 0.001f * max(dim.x,dim.y) / 0.512f,1.0f));
    const float lod = min(max(lod_screen,lod_physical),float(max(mip_count,1u)-1u));
    const float3 n = UnpackTangentNormal(_NormalTex.SampleLevel(g_material_samplers[_NormalTexSamplerIndex], uv, lod).xy);
    return normalize(mul(n,input.btn)) * (is_front_face ? 1.0f : -1.0f);
#endif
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
