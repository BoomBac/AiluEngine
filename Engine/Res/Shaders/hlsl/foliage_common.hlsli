#ifndef __FOLIAGE_COMMON_HLSLI__
#define __FOLIAGE_COMMON_HLSLI__

#include "common.hlsli"
#include "input.hlsli"
#include "material_sampling.hlsli"
#include "lighting.hlsli"

#if defined(AL_PACKAGE_SHADER_INTEROP)
    #include "../ShaderFeatureInterop.h"
#elif defined(D3D_COMPILE)
    #include "Inc/Render/ShaderFeatureInterop.h"
#else
    #include "../../../Inc/Render/ShaderFeatureInterop.h"
#endif

Texture2D _AlbedoTex : register(t0);
Texture2D _NormalTex : register(t1);
Texture2D _RoughnessTex : register(t2);

#if defined(FOLIAGE_INSTANCED)
StructuredBuffer<FoliageInstanceData> _FoliageInstances : register(t14);
#if defined(FOLIAGE_INDIRECT)
StructuredBuffer<uint> _FoliageVisibleIndices : register(t15);
#endif
#endif

PerMaterialCBufferBegin
    float4 _AlbedoValue;
    float4 _SubsurfaceColor;
    float4 _AlbedoTexUV;
    float4 _NormalTexUV;
    float4 _RoughnessTexUV;
    float  _RoughnessValue;
    float  _AlphaCulloff;
    float  _SubsurfaceIntensity;
    float  _NormalUpBlend;
    float  _HeightScale;
    // Material-local response for the CBufferPerSceneData global wind field.
    float  _WindStrength;          // Bend amplitude in meters per m/s.
    float  _WindFlutter;           // Flutter amplitude in meters per m/s.
    float  _WindSpatialFrequency;  // Local traveling-wave frequency in rad/m.
    uint   _SamplerMask;
    uint   _AlbedoTexSamplerIndex;
    uint   _NormalTexSamplerIndex;
    uint   _RoughnessTexSamplerIndex;
    uint   _TextureViewMipBiasMask;
    uint   _TextureUVTransformMask;
    uint   _RoughnessChannel;
    uint   _FoliagePadding0;
    // 4-byte pad before the float4; reflection binds by bytecode offsets.
    float  _TintVariationStrength;
    float  _MacroNoiseScale;
    float  _MacroNoiseStrength;
    float4 _SecondaryAlbedoColor;
PerMaterialCBufferEnd

float FoliageMaterialViewMipBias(uint slot)
{
    return ResolveMaterialMipBias(_TextureViewMipBiasMask, slot, _TextureManualMipBias, _TextureMipBias);
}

float FoliageScalarTextureChannel(float4 sample_value, uint channel)
{
    return channel == 4u ? dot(sample_value.rgb, float3(0.2126f, 0.7152f, 0.0722f)) : sample_value[min(channel, 3u)];
}

float3 RotateFoliageVector(float3 v, float yaw, float tilt)
{
    const float ct = cos(tilt);
    const float st = sin(tilt);
    const float3 tilted = float3(v.x, v.y * ct - v.z * st, v.y * st + v.z * ct);
    const float cy = cos(yaw);
    const float sy = sin(yaw);
    return float3(tilted.x * cy + tilted.z * sy, tilted.y, -tilted.x * sy + tilted.z * cy);
}

float3 ApplyFoliageWind(float3 world_pos, float3 local_pos, float3 inst_origin_ws, float seed_01,
                        float3 wind_advection, float wind_gust_phase)
{
    const float wind_speed = max(_WindDirectionAndSpeed.w, 0.0f);
    const float2 raw_wind_dir = _WindDirectionAndSpeed.xz;
    const float wind_dir_len_sq = dot(raw_wind_dir, raw_wind_dir);
    const float height_weight = saturate(local_pos.y / max(_HeightScale, 1e-3f));
    const float weight = height_weight * height_weight;
    if (wind_speed <= 1e-4f || wind_dir_len_sq <= 1e-8f || weight <= 1e-4f)
        return world_pos;

    const float2 wind_dir = raw_wind_dir * rsqrt(wind_dir_len_sq);
    float local_strength = 1.0f;
#if defined(FOLIAGE_INSTANCED)
    if (_FoliageWindOverride.w > 0.5f)
        local_strength = max(_FoliageWindOverride.x, 0.0f);
#endif
    const float strength = max(_WindStrength, 0.0f) * local_strength;
    const float flutter_scale = max(_WindFlutter, 0.0f) * local_strength;
    if (strength <= 0.0f && flutter_scale <= 0.0f)
        return world_pos;

    const float gust_strength = max(_WindGustAndTurbulence.x, 0.0f);
    const float gust_spatial_frequency = max(_WindGustAndTurbulence.y, 0.0f);
    const float turbulence = max(_WindGustAndTurbulence.z, 0.0f);
    const float spatial_frequency = max(_WindSpatialFrequency, 0.0f);
    const float2 advected_origin = inst_origin_ws.xz - wind_advection.xz;
    const float gust_wave = sin(wind_gust_phase + dot(advected_origin, wind_dir) * gust_spatial_frequency);
    const float gust_scale = max(0.0f, 1.0f + gust_strength * gust_wave);

    const float phase = dot(advected_origin, wind_dir) * spatial_frequency + wind_gust_phase + seed_01 * 6.2831853f;
    const float primary_wave = sin(phase) * 0.65f + sin(phase * 2.13f + seed_01 * 3.1f) * 0.35f;
    const float wind_amplitude = strength * wind_speed * gust_scale;
    float3 offset = 0.0f.xxx;
    offset.xz = wind_dir * (primary_wave * wind_amplitude * weight);
    offset.y = -abs(primary_wave) * wind_amplitude * 0.22f * weight;

    const float flutter_amplitude = flutter_scale * wind_speed * gust_scale * (0.5f + turbulence);
    const float flutter_phase = dot(wind_advection.xz, wind_dir) * spatial_frequency * 3.7f +
                                wind_gust_phase * 3.7f + dot(world_pos, 2.3f.xxx) + seed_01 * 5.3f;
    const float flutter = sin(flutter_phase) * flutter_amplitude;
    offset += float3(-wind_dir.y, 0.3f, wind_dir.x) * (flutter * weight);
    return world_pos + offset;
}

float FoliageDistanceFade(float3 world_origin, float cull_distance, float fade_range)
{
    if (cull_distance <= 0.0f)
        return 1.0f;
    const float dist = distance(_CameraPos.xyz, world_origin);
    if (dist >= cull_distance)
        return 0.0f;
    if (fade_range <= 1e-3f)
        return 1.0f;
    return saturate((cull_distance - dist) / fade_range);
}

#if defined(FOLIAGE_INSTANCED)
struct FoliageDecodedInstance
{
    float3 origin_ws;
    float3 prev_origin_ws;
    float3 local_pos_scaled;
    float3 normal_ls;
    float3 tangent_ls;
    float4 tint;
    float  yaw;
    float  tilt;
    float  seed;
    float  fade;
};

FoliageDecodedInstance DecodeFoliageInstance(uint instance_id, float3 local_pos, float3 local_normal, float3 local_tangent)
{
    FoliageDecodedInstance decoded;
#if defined(FOLIAGE_INDIRECT)
    const FoliageInstanceData inst = _FoliageInstances[_FoliageVisibleIndices[_ObjectID + instance_id]];
#else
    const FoliageInstanceData inst = _FoliageInstances[_ObjectID + instance_id];
#endif
    decoded.yaw = (float(inst._packed_rot_seed & 0xffffu) / 65535.0f) * 6.283185307f;
    decoded.tilt = (float((inst._packed_rot_seed >> 16u) & 0xffu) / 255.0f) - 0.5f;
    decoded.seed = float((inst._packed_rot_seed >> 24u) & 0xffu) / 255.0f;
    decoded.tint = float4(
        float(inst._packed_tint & 0xffu),
        float((inst._packed_tint >> 8u) & 0xffu),
        float((inst._packed_tint >> 16u) & 0xffu),
        float((inst._packed_tint >> 24u) & 0xffu)) / 255.0f;

    decoded.origin_ws = mul(_MatrixWorld, float4(inst._position, 1.0f)).xyz;
    decoded.prev_origin_ws = mul(_MatrixWorld_Pre, float4(inst._position, 1.0f)).xyz;
    decoded.fade = FoliageDistanceFade(decoded.origin_ws, _MotionVectorParam.z, _MotionVectorParam.w);

    const float3 scaled = local_pos * inst._scale;
    decoded.local_pos_scaled = RotateFoliageVector(scaled, decoded.yaw, decoded.tilt);
    const float3 inv_scale = 1.0f / max(abs(inst._scale), 1e-4f.xxx);
    decoded.normal_ls = normalize(RotateFoliageVector(local_normal * inv_scale, decoded.yaw, decoded.tilt));
    decoded.tangent_ls = normalize(RotateFoliageVector(local_tangent, decoded.yaw, decoded.tilt));
    return decoded;
}
#endif

float3 CalculateFoliageNdcMotion(float4 clip_pos_cur, float4 clip_pos_pre)
{
    clip_pos_cur *= rcp(clip_pos_cur.w);
    clip_pos_pre *= rcp(clip_pos_pre.w);
    float2 velocity = (clip_pos_cur.xy - clip_pos_pre.xy) * float2(0.5f, -0.5f);
    float depth_delta = Linear01Depth(clip_pos_cur.z, _ProjectionParams.y, _ProjectionParams.z) -
                        Linear01Depth(clip_pos_pre.z, _ProjectionParams.y, _ProjectionParams.z);
    return float3(velocity, depth_delta);
}

#endif
