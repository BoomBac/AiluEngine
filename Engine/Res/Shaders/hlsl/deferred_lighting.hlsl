//info begin
//pass begin::
//name: deferred_lighting
//vert: FullscreenVSMain
//pixel: DeferredLightingPSMain
//ZTest: Always
//ZWrite: Off
//Cull: Back
//Queue: Opaque
//multi_compile _ DEBUG_NORMAL DEBUG_ALBEDO DEBUG_WORLDPOS DEBUG_GI
//multi_compile _ STATIC_DIFFUSE_PROBE_GPU
//multi_compile _ AL_SNOW_OPTICS AL_SNOW_GLINT
//pass end::
//pass begin::
//name: deferred_lighting_stencil
//vert: FullscreenVSMain
//pixel: DeferredLightingPSMain
//ZTest: Always
//ZWrite: Off
//Cull: Back
//Stencil: {Ref:0,Comp:NotEqual,Pass:Keep}
//Queue: Opaque
//multi_compile _ DEBUG_NORMAL DEBUG_ALBEDO DEBUG_WORLDPOS DEBUG_GI
//multi_compile _ STATIC_DIFFUSE_PROBE_GPU
//multi_compile _ AL_SNOW_OPTICS AL_SNOW_GLINT
//pass end::
//Properties
//{
//}
//info end

#if defined(AL_SNOW_GLINT)
#define AL_SNOW_OPTICS 1
#endif
#include "common.hlsli"
#include "input.hlsli"
#include "cbuffer.hlsli"
#include "lighting.hlsli"
#include "cloud_solar_visibility.hlsli"
#include "atmosphere_common.hlsli"
#include "shadow.hlsli"
#include "fullscreen_quad.hlsli"
#include "static_diffuse_probe.hlsli"
#include "ray_trace/ddgi_common.hlsli"

#if defined(AL_PACKAGE_SHADER_INTEROP)
    #include "../ShaderFeatureInterop.h"
#else
    #include "../../../Inc/Render/ShaderFeatureInterop.h"
#endif


TEXTURE2D(_GBuffer0)
TEXTURE2D(_GBuffer1)
TEXTURE2D(_GBuffer2)
TEXTURE2D(_GBuffer3)
TEXTURE2D(_CameraDepthTexture)

Texture2D _DDGI_IrradianceAtlas : register(t22);
Texture2D<float2> _DDGI_DistanceAtlas : register(t23);
StructuredBuffer<DDGIProbeData> _DDGI_ProbeData : register(t24);
StructuredBuffer<Surfel> _SurfelBuffer : register(t25);
Texture2D<float4> _SurfaceCloudSolarAtlas : register(t26);
static const float kDDGIWeightCrushThreshold = 0.2f;

PerMaterialCBufferBegin
    float4x4 _DDGI_LocalToWorld;
    float4x4 _DDGI_WorldToLocal;
    float4 _DDGI_ProbeSpacing;
    float4 _DDGI_ProbeCount;
    float4 _DDGI_AtlasInfo;
    float4 _DDGI_DistanceAtlasInfo;
    float _DDGI_UseVisibility;
    float _DDGI_ProbeNormalBias;
    float _DDGI_ProbeViewBias;
    float _DDGI_UseProbeRelocation;
    float _DDGI_DebugMode;
    float _DDGI_Enabled;
    uint _SurfelCount;
    uint _override_background;
    float4 _background_color;
    int _SkipSpecularIBL;
    float4 _SurfaceCloudAtlasU;
    float4 _SurfaceCloudAtlasV;
    float4 _SurfaceCloudAtlasBounds; // x = cloud base; y = enabled for this view
PerMaterialCBufferEnd

bool SampleSurfelIrradiance(float3 world_position, float3 normal_ws, out float3 irradiance)
{
    // CPU Surfels are uploaded and bound here; the sampling/integration algorithm is intentionally user-owned.
    irradiance = 0.0f.xxx;
    return false;
}

float3 SampleDDGIProbeIrradiance(uint probe_index, float3 direction)
{
    const float2 oct_uv = DDGIOctEncode(direction);
    const uint tiles_x = (uint)_DDGI_AtlasInfo.z;
    const uint physical_resolution = kRadiancePhysicalResolution;
    const uint2 tile_origin = uint2(probe_index % tiles_x, probe_index / tiles_x) * physical_resolution;
    const float2 atlas_pixel = (float2)tile_origin + kRadianceBorderSize + oct_uv * kRadianceInteriorResolution;
    const float2 atlas_uv = atlas_pixel / _DDGI_AtlasInfo.xy;
    return _DDGI_IrradianceAtlas.SampleLevel(g_LinearClampSampler, atlas_uv, 0.0f).rgb;
}

float2 SampleDDGIProbeDistance(uint probe_index, float3 direction)
{
    const float2 oct_uv = DDGIOctEncode(direction);
    const uint tiles_x = (uint)_DDGI_DistanceAtlasInfo.z;
    const uint physical_resolution = kDistancePhysicalResolution;
    const uint2 tile_origin = uint2(probe_index % tiles_x, probe_index / tiles_x) * physical_resolution;
    const float2 atlas_pixel = (float2)tile_origin + kDistanceBorderSize + oct_uv * kDistanceInteriorResolution;
    const float2 atlas_uv = atlas_pixel / _DDGI_DistanceAtlasInfo.xy;
    return _DDGI_DistanceAtlas.SampleLevel(g_LinearClampSampler, atlas_uv, 0.0f);
}

float DDGIGetNormalWeight(float3 normal_ws, float3 direction_to_probe)
{
    const float wrap = saturate((dot(normal_ws, direction_to_probe) + 1.0f) * 0.5f);
    return wrap * wrap + 0.2f;
}

float DDGIGetProbeStateWeight(float state)
{
    const float base_state = DDGIProbeStateWithoutHistoryReset(state);
    if (base_state >= kDDGIProbeStateBackfaceRejected)
        return 0.0f;
    if (base_state >= kDDGIProbeStateBackfaceNear)
        return 0.5f;
    return 1.0f;
}

float DDGIGetVisibilityWeight(uint probe_index, float3 probe_to_surface_direction, float surface_distance)
{
    const float2 moments = SampleDDGIProbeDistance(probe_index, probe_to_surface_direction);
    const float mean_distance = max(moments.x, 0.0f);
    const float variance = max(moments.y - mean_distance * mean_distance, 0.0f);
    const float distance_delta = max(surface_distance - mean_distance, 0.0f);
    if (distance_delta <= 0.0f)
        return 1.0f;
    float chebyshev_weight = variance / max(variance + distance_delta * distance_delta, 1e-5f);
    chebyshev_weight = max(chebyshev_weight * chebyshev_weight * chebyshev_weight, 0.0f);
    return max(0.05f, chebyshev_weight);
}

float3 DDGIGetSurfaceBias(float3 surface_normal, float3 camera_direction)
{
    return surface_normal * _DDGI_ProbeNormalBias - camera_direction * _DDGI_ProbeViewBias;
}

bool SampleDDGIIrradiance(float3 world_position, float3 normal_ws, out float3 irradiance)
{
    irradiance = 0.0f.xxx;
    if (_DDGI_Enabled < 0.5f || any(_DDGI_ProbeCount.xyz < 1.0f) ||
        any(_DDGI_AtlasInfo.xy <= 0.0f) || _DDGI_AtlasInfo.z < 1.0f ||
        any(_DDGI_DistanceAtlasInfo.xy <= 0.0f) || _DDGI_DistanceAtlasInfo.z < 1.0f)
    {
        return false;
    }

    const uint3 probe_count = uint3(_DDGI_ProbeCount.xyz);
    const float3 half_extent = (float3(probe_count) - 1.0f.xxx) * _DDGI_ProbeSpacing.xyz * 0.5f;
    const float3 local_position = mul(_DDGI_WorldToLocal, float4(world_position, 1.0f)).xyz;
    if (any(abs(local_position) > half_extent + 1e-4f.xxx))
        return false;

    const float3 surface_normal = normalize(normal_ws);
    const float3 camera_to_surface = world_position - _CameraPos.xyz;
    const float camera_distance = length(camera_to_surface);
    const float3 camera_direction = camera_distance > 1e-4f
        ? camera_to_surface / camera_distance : float3(0.0f, 0.0f, 0.0f);
    const float3 surface_bias = DDGIGetSurfaceBias(surface_normal, camera_direction);
    const float3 biased_world_position = world_position + surface_bias;
    const float3 biased_local_position = mul(_DDGI_WorldToLocal, float4(biased_world_position, 1.0f)).xyz;
    const float3 grid_position = clamp((biased_local_position + half_extent) / max(_DDGI_ProbeSpacing.xyz, 1e-4f.xxx),
                                        0.0f.xxx, float3(probe_count - 1u));
    const uint3 base = uint3(floor(grid_position));
    const float3 fraction = grid_position - base;
    const uint probe_count_xy = probe_count.x * probe_count.y;
    float weight_sum = 0.0f;
    float max_probe_weight = 0.0f;
    [unroll]
    for (uint z = 0u; z <= 1u; ++z)
        [unroll]
        for (uint y = 0u; y <= 1u; ++y)
            [unroll]
            for (uint x = 0u; x <= 1u; ++x)
            {
                const uint3 coordinate = min(base + uint3(x, y, z), probe_count - 1u);
                const float trilinear_weight = (x != 0u ? fraction.x : 1.0f - fraction.x) *
                                               (y != 0u ? fraction.y : 1.0f - fraction.y) *
                                               (z != 0u ? fraction.z : 1.0f - fraction.z);
                if (trilinear_weight <= 0.0f)
                    continue;

                const uint probe_index = coordinate.x + coordinate.y * probe_count.x + coordinate.z * probe_count_xy;
                float3 probe_local_position = DDGIProbeLocalPosition(coordinate, probe_count,
                                                                       _DDGI_ProbeSpacing.xyz);
                if (_DDGI_UseProbeRelocation > 0.5f)
                    probe_local_position += _DDGI_ProbeData[probe_index]._relocation_offset;
                const float3 probe_position_ws = mul(_DDGI_LocalToWorld,
                                                     float4(probe_local_position, 1.0f)).xyz;
                const float3 probe_to_biased_surface = biased_world_position - probe_position_ws;
                const float surface_distance = length(probe_to_biased_surface);
                const float3 direction_to_probe = surface_distance > 1e-4f
                    ? -probe_to_biased_surface / surface_distance : -surface_normal;
                const float3 probe_to_surface_direction = surface_distance > 1e-4f
                    ? probe_to_biased_surface / surface_distance : float3(0.0f, 0.0f, 1.0f);
                const float normal_weight = DDGIGetNormalWeight(surface_normal, direction_to_probe);
                const float visibility_weight = _DDGI_UseVisibility > 0.5f
                    ? DDGIGetVisibilityWeight(probe_index, probe_to_surface_direction, surface_distance) : 1.0f;
                const float probe_state_weight = DDGIGetProbeStateWeight(_DDGI_ProbeData[probe_index]._state);
                float weight = max(normal_weight * visibility_weight * probe_state_weight, 1e-6f);
                if (weight < kDDGIWeightCrushThreshold)
                {
                    weight *= weight * weight / (kDDGIWeightCrushThreshold * kDDGIWeightCrushThreshold);
                }
                weight *= trilinear_weight;
                irradiance += SampleDDGIProbeIrradiance(probe_index, surface_normal) * weight;
                weight_sum += weight;
                max_probe_weight = max(max_probe_weight, weight);
            }
    if (weight_sum <= 1e-4f)
    {
        irradiance = 0.0f.xxx;
        return false;
    }
    irradiance /= weight_sum;
    if ((uint)_DDGI_DebugMode == kDDGIProbeDebugModeFinalWeight)
    {
        const float final_weight = saturate(max_probe_weight / weight_sum);
        irradiance = final_weight.xxx;
    }
    return true;
}

// float3 GetViewRay(float2 uv)
// {
//     float2 ndc = uv * 2.0 - 1.0;
//     float3 ray;
//     ray.x = ndc.x / _MatrixP._11;
//     ray.y = ndc.y / _MatrixP._22;
//     ray.z = 1.0;
//     return normalize(ray);
// }

FullScreenPSInput FullscreenVSMain(FullScreenVSInput i);

float4 DeferredLightingPSMain(FullScreenPSInput input) : SV_TARGET
{
	//float2 gbuf0 = _GBuffer0.SampleLevel(g_LinearWrapSampler,input.uv,0).xy;
	float2 gbuf0 = SAMPLE_TEXTURE2D_LOD(_GBuffer0, g_LinearClampSampler, input.uv,0).xy;
#if defined(AL_SNOW_OPTICS)
	float4 gbuf1 = _GBuffer1.Load(int3(int2(input.position.xy),0)); // snow roughness encoding is discrete
	float4 gbuf2 = _GBuffer2.Load(int3(int2(input.position.xy),0)); // discrete snow payload
	float4 environment_data = _GBuffer3.Load(int3(int2(input.position.xy), 0)); // Material encoding must not be bilinearly interpolated.
#else
	float4 gbuf1 = _GBuffer1.Sample(g_LinearWrapSampler,input.uv);
	float4 gbuf2 = _GBuffer2.Sample(g_LinearWrapSampler,input.uv);
	float4 environment_data = SAMPLE_TEXTURE2D_LOD(_GBuffer3, g_LinearClampSampler, input.uv, 0);
#endif
    float3 environment_irradiance = environment_data.rgb;
	float3 diffuse_irradiance = environment_irradiance;
	float depth = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture,g_LinearWrapSampler,input.uv,0).r;
    if (_override_background != 0u && depth == kZFar)
    {
        return float4(_background_color.rgb * GetPreExposure(), _background_color.a);
    }
	float3 world_pos = ComputeWorldSpacePosition(input.uv,depth,_MatrixIVP);
	//float3 world_pos = _CameraPos.xyz + UnprojectByCameraRay(input.uv,depth);
	SurfaceData surface_data;
	surface_data.wnormal = UnpackNormal(gbuf0);
	surface_data.albedo = float4(gbuf1.rgb,1.0f);
	surface_data.roughness = gbuf1.w;
	surface_data.metallic = gbuf2.w;
	surface_data.specular = 1.0.xxx;
	surface_data.anisotropy = 0.0f;
	const bool is_foliage_subsurface = environment_data.a < 0.0f;
#if defined(AL_SNOW_OPTICS)
	const bool snow_optics = IsSnowSurfaceEncoding(environment_data.a);
    if(snow_optics) surface_data.roughness = surface_data.roughness * surface_data.roughness; // GBuffer snow roughness is perceptual.
    const float2 payload_rg = gbuf2.rg;
#if defined(AL_SNOW_GLINT)
    const bool crystal_mode = IsSnowCrystalEncoding(environment_data.a);
#endif
    const bool filtered_snow_normal = snow_optics && any(payload_rg > 0.0f);
#if defined(AL_SNOW_GLINT)
    const float3 payload_normal = filtered_snow_normal ? UnpackNormal(saturate((payload_rg * 255.0f - 1.0f) / 253.0f)) : surface_data.wnormal;
    const float3 diffuse_normal = crystal_mode ? surface_data.wnormal : payload_normal;
    const float crystal_area = DecodeSnowCrystalArea(environment_data.a);
#else
    const float3 diffuse_normal = filtered_snow_normal ? UnpackNormal(saturate((payload_rg * 255.0f - 1.0f) / 253.0f)) : surface_data.wnormal;
#endif
	const float dielectric_specular = is_foliage_subsurface ? 0.04f : DecodeSurfaceF0(environment_data.a);
	const float3 subsurface_color = is_foliage_subsurface ? gbuf2.rgb : 0.0f.xxx;
	const float subsurface_strength = is_foliage_subsurface ? -environment_data.a : 0.0f;
	surface_data.emssive = (is_foliage_subsurface || snow_optics) ? 0.0f.xxx : gbuf2.rgb;
	OrthonormalBasis(surface_data.wnormal,surface_data.tangent,surface_data.bitangent);
	float3 surfel_irradiance;
	const bool has_surfel_irradiance = SampleSurfelIrradiance(world_pos, diffuse_normal, surfel_irradiance);
#else
	const float dielectric_specular = is_foliage_subsurface ? 0.04f : environment_data.a;
	const float3 subsurface_color = is_foliage_subsurface ? gbuf2.rgb : 0.0f.xxx;
	const float subsurface_strength = is_foliage_subsurface ? -environment_data.a : 0.0f;
	surface_data.emssive = is_foliage_subsurface ? 0.0f.xxx : gbuf2.rgb;
	OrthonormalBasis(surface_data.wnormal,surface_data.tangent,surface_data.bitangent);
	float3 surfel_irradiance;
	const bool has_surfel_irradiance = SampleSurfelIrradiance(world_pos, surface_data.wnormal, surfel_irradiance);
#endif
	if (has_surfel_irradiance)
	    diffuse_irradiance = surfel_irradiance;
	float3 ddgi_irradiance;
	const bool has_ddgi_irradiance = !has_surfel_irradiance &&
#if defined(AL_SNOW_OPTICS)
	    SampleDDGIIrradiance(world_pos, diffuse_normal, ddgi_irradiance);
#else
	    SampleDDGIIrradiance(world_pos, surface_data.wnormal, ddgi_irradiance);
#endif
	if (has_ddgi_irradiance)
	    diffuse_irradiance = ddgi_irradiance;
	bool has_static_probe_irradiance = false;
	#if defined(STATIC_DIFFUSE_PROBE_GPU)
	    float3 static_probe_irradiance;
	    if (!has_surfel_irradiance && !has_ddgi_irradiance &&
#if defined(AL_SNOW_OPTICS)
	        SampleStaticDiffuseProbeIrradiance(world_pos, diffuse_normal, static_probe_irradiance))
#else
	        SampleStaticDiffuseProbeIrradiance(world_pos, surface_data.wnormal, static_probe_irradiance))
#endif
	    {
	        diffuse_irradiance = static_probe_irradiance;
	        has_static_probe_irradiance = true;
	    }
	#endif
	uint material_id = (uint)gbuf2.r;
#ifdef DEBUG_NORMAL
	return float4(surface_data.wnormal * GetPreExposure(),1);
#elif DEBUG_ALBEDO
	return float4(surface_data.albedo.rgb * GetPreExposure(), surface_data.albedo.a);
#elif DEBUG_WORLDPOS
	return float4(world_pos.xyz * GetPreExposure(),1);
#else
        const bool has_diffuse_gi = has_surfel_irradiance || has_ddgi_irradiance || has_static_probe_irradiance;
        if (has_diffuse_gi && is_foliage_subsurface && subsurface_strength > 0.0f)
        {
            float3 back_gi_irradiance = 0.0f.xxx;
            bool has_back_gi = has_surfel_irradiance &&
                SampleSurfelIrradiance(world_pos, -surface_data.wnormal, back_gi_irradiance);
            if (!has_back_gi && has_ddgi_irradiance)
                has_back_gi = SampleDDGIIrradiance(world_pos, -surface_data.wnormal, back_gi_irradiance);
        #if defined(STATIC_DIFFUSE_PROBE_GPU)
            if (!has_back_gi && has_static_probe_irradiance)
                has_back_gi = SampleStaticDiffuseProbeIrradiance(world_pos, -surface_data.wnormal, back_gi_irradiance);
        #endif
            if (has_back_gi)
                diffuse_irradiance += back_gi_irradiance * subsurface_color * (subsurface_strength * 0.35f);
        }
        float cloud_solar_visibility = 1.0f;
        [branch]
        if (_SurfaceCloudAtlasBounds.y > 0.0f && depth != kZFar)
        {
            cloud_solar_visibility = SampleCloudSolarVisibility(_SurfaceCloudSolarAtlas, world_pos.xyz,
                _SurfaceCloudAtlasU, _SurfaceCloudAtlasV, _SurfaceCloudAtlasBounds.x);
        }
        float3 solar_air=AtmosphereMainSunTransmission(world_pos.xyz);
#if defined(AL_SNOW_OPTICS)
        float3 light;
        // Separate literal branches allow DXC to specialize the heavy snow path.
        [branch] if(snow_optics)
            light = CalculateLightPBR(surface_data, world_pos.xyz, input.uv, diffuse_irradiance,
                environment_irradiance, has_diffuse_gi, 1.0, dielectric_specular, 0.0f.xxx, 0.0f,
#if defined(AL_SNOW_GLINT)
                _SkipSpecularIBL != 0, cloud_solar_visibility, solar_air, true, diffuse_normal, crystal_area, payload_normal);
#else
                _SkipSpecularIBL != 0, cloud_solar_visibility, solar_air, true, diffuse_normal);
#endif
        else
            light = CalculateLightPBR(surface_data, world_pos.xyz, input.uv, diffuse_irradiance,
                environment_irradiance, has_diffuse_gi, 1.0, dielectric_specular, subsurface_color, subsurface_strength,
                _SkipSpecularIBL != 0, cloud_solar_visibility, solar_air, false);
        light = max(0.0f, light);
#else
        float3 light = max(0.0, CalculateLightPBR(surface_data, world_pos.xyz, input.uv, diffuse_irradiance,
                                                 environment_irradiance, has_diffuse_gi, 1.0, dielectric_specular,
                                                 subsurface_color, subsurface_strength, _SkipSpecularIBL != 0,
                                                 cloud_solar_visibility, solar_air));
#endif
	light += surface_data.emssive;
	//light = LinearEyeDepth(depth,_ProjectionParams.z,_ProjectionParams.y).xxxx;
    //light = Linear01Depth(depth,_ZBufferParams).xxxx;
    //light = Linear01DepthNew(depth,100.0f,1.0f).xxxx;
	return float4(light * GetPreExposure(), 1.0); 
#endif 
}
