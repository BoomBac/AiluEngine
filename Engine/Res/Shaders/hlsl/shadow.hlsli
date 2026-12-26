#ifndef __SHADOW_H__
#define __SHADOW_H__
#include "common.hlsli"

Texture2DArray _MainLightShadowMap : register(t10);
//Texture2D AddLightShadowMap : register(t11);
Texture2DArray _AddLightShadowMaps : register(t11);
//TextureCube PointLightShadowMap : register(t12);
TextureCubeArray _PointLightShadowMaps : register(t12);

float Random(float4 seed4)
{
	float dp = dot(seed4, float4(12.9898, 78.233, 45.164, 94.673));
	return frac(sin(dp) * 43758.5453);
}

cbuffer AAA : register(b5)
{
	float4 _aaaa;
};
float ShadowDistaanceAtten(float dis, float max_dis) 
{
	if(dis < 0.8 * max_dis)
		return 1;
	return lerp(1,0,(dis - 0.8*max_dis) / (0.2*max_dis));//lerp(0,1,(dis - 0.8*max_dis) / 0.2*max_dis);
//   float t = saturate(dis / (max_dis * 1.2));
//   return 1.0 - 0.5 * t * (3.0 - 2.0 * t);
}

float GetShadowAtten(float dis,float max_dis,float fade_out_factor)
{
	return fade_out_factor - dis / max_dis * fade_out_factor;
}

float GetShadowDepthBias(float nl,float constant_bias,float slope_bias)
{
	float c = nl;
	float s = sqrt(1 - c*c); // sin(acos(L·N))
	float t = s / c;    // tan(acos(L·N))
	float bias = constant_bias + clamp(t,0,slope_bias);
	/* or
	float offsetMod = 1.0 - clamp(dot(N, L), 0, 1)
	float offset = minOffset + maxSlopeOffset * offsetMod;
	*/
	return bias;
}

// Directional CSM uses this complete, symmetric 16-tap set directly. Do not use a prefix of poissonDisk below:
// its 64 points are not ordered as progressively uniform subsets.
static const float2 cascadePoissonDisk[16] =
{
    float2(-0.94201624f, -0.39906216f),
    float2(0.94558609f, -0.76890725f),
    float2(-0.09418410f, -0.92938870f),
    float2(0.34495938f, 0.29387760f),
    float2(-0.91588581f, 0.45771432f),
    float2(-0.81544232f, -0.87912464f),
    float2(-0.38277543f, 0.27676845f),
    float2(0.97484398f, 0.75648379f),
    float2(0.44323325f, -0.97511554f),
    float2(0.53742981f, -0.47373420f),
    float2(-0.26496911f, -0.41893023f),
    float2(0.79197514f, 0.19090188f),
    float2(-0.24188840f, 0.99706507f),
    float2(-0.81409955f, 0.91437590f),
    float2(0.19984126f, 0.78641367f),
    float2(0.14383161f, -0.14100790f),
};

static const float2 poissonDisk[64] =
{
	float2(-0.5119625f, -0.4827938f),
    float2(-0.2171264f, -0.4768726f),
    float2(-0.7552931f, -0.2426507f),
    float2(-0.7136765f, -0.4496614f),
    float2(-0.5938849f, -0.6895654f),
    float2(-0.3148003f, -0.7047654f),
    float2(-0.42215f, -0.2024607f),
    float2(-0.9466816f, -0.2014508f),
    float2(-0.8409063f, -0.03465778f),
    float2(-0.6517572f, -0.07476326f),
    float2(-0.1041822f, -0.02521214f),
    float2(-0.3042712f, -0.02195431f),
    float2(-0.5082307f, 0.1079806f),
    float2(-0.08429877f, -0.2316298f),
    float2(-0.9879128f, 0.1113683f),
    float2(-0.3859636f, 0.3363545f),
    float2(-0.1925334f, 0.1787288f),
    float2(0.003256182f, 0.138135f),
    float2(-0.8706837f, 0.3010679f),
    float2(-0.6982038f, 0.1904326f),
    float2(0.1975043f, 0.2221317f),
    float2(0.1507788f, 0.4204168f),
    float2(0.3514056f, 0.09865579f),
    float2(0.1558783f, -0.08460935f),
    float2(-0.0684978f, 0.4461993f),
    float2(0.3780522f, 0.3478679f),
    float2(0.3956799f, -0.1469177f),
    float2(0.5838975f, 0.1054943f),
    float2(0.6155105f, 0.3245716f),
    float2(0.3928624f, -0.4417621f),
    float2(0.1749884f, -0.4202175f),
    float2(0.6813727f, -0.2424808f),
    float2(-0.6707711f, 0.4912741f),
    float2(0.0005130528f, -0.8058334f),
    float2(0.02703013f, -0.6010728f),
    float2(-0.1658188f, -0.9695674f),
    float2(0.4060591f, -0.7100726f),
    float2(0.7713396f, -0.4713659f),
    float2(0.573212f, -0.51544f),
    float2(-0.3448896f, -0.9046497f),
    float2(0.1268544f, -0.9874692f),
    float2(0.7418533f, -0.6667366f),
    float2(0.3492522f, 0.5924662f),
    float2(0.5679897f, 0.5343465f),
    float2(0.5663417f, 0.7708698f),
    float2(0.7375497f, 0.6691415f),
    float2(0.2271994f, -0.6163502f),
    float2(0.2312844f, 0.8725659f),
    float2(0.4216993f, 0.9002838f),
    float2(0.4262091f, -0.9013284f),
    float2(0.2001408f, -0.808381f),
    float2(0.149394f, 0.6650763f),
    float2(-0.09640376f, 0.9843736f),
    float2(0.7682328f, -0.07273844f),
    float2(0.04146584f, 0.8313184f),
    float2(0.9705266f, -0.1143304f),
    float2(0.9670017f, 0.1293385f),
    float2(0.9015037f, -0.3306949f),
    float2(-0.5085648f, 0.7534177f),
    float2(0.9055501f, 0.3758393f),
    float2(0.7599946f, 0.1809109f),
    float2(-0.2483695f, 0.7942952f),
    float2(-0.4241052f, 0.5581087f),
    float2(-0.1020106f, 0.6724468f),
};

// float ApplyShadow(float4 shadow_coord, float nl, float3 world_pos,float shadow_distance)
// {
// 	float dis = distance(_CameraPos.xyz,world_pos);
// 	if(dis > shadow_distance)
// 		return 1.0;	
// 	float z_bias = 0.025 * tan(acos(nl));
// 	z_bias = clamp(z_bias, 0, 0.001);
// 	shadow_coord.xyz /= shadow_coord.w;
// 	float depth = saturate(shadow_coord.z);
// 	float2 shadow_uv;
// 	shadow_uv.x = shadow_coord.x * 0.5f + 0.5f;
// 	shadow_uv.y = shadow_coord.y * -0.5f + 0.5f;
// 	float shadow_factor = 0.0;
// 	for (int i = 0; i < 8; i++)
// 	{
// 		uint random_index = uint(8.0 * Random(float4(world_pos.xyy, i))) % 8;
// 		//uint random_index = i;
// 		shadow_factor += lerp(0.0, 0.125, _MainLightShadowMap.SampleCmpLevelZero(g_ShadowSampler, shadow_uv.xy + poissonDisk[random_index] * 0.00048828125, depth - z_bias).r);
// 	}
// 	shadow_factor =  (1.0 - shadow_factor) * ShadowDistaanceAtten(dis,shadow_distance);
// 	return 1.0 - shadow_factor;// *= lerp(1,0.0,saturate(dis/_MainLightShadowDistance));
// }

#define _SOFT_SAMPLE_COUNT 16

// Static shader selection: 0 keeps the fixed-radius PCF path, 1 enables directional PCSS.
#ifndef AILU_DIRECTIONAL_SHADOW_PCSS
#define AILU_DIRECTIONAL_SHADOW_PCSS 1
#endif

#if AILU_DIRECTIONAL_SHADOW_PCSS
#ifndef AILU_DIRECTIONAL_PCSS_BLOCKER_SAMPLES
#define AILU_DIRECTIONAL_PCSS_BLOCKER_SAMPLES 32
#endif
#ifndef AILU_DIRECTIONAL_PCSS_FILTER_SAMPLES
#define AILU_DIRECTIONAL_PCSS_FILTER_SAMPLES 32
#endif
#if AILU_DIRECTIONAL_PCSS_BLOCKER_SAMPLES < 2 || AILU_DIRECTIONAL_PCSS_FILTER_SAMPLES < 1
#error Directional PCSS requires at least two blocker samples and one filter sample.
#endif
static const int kPcssBlockerSampleCount = AILU_DIRECTIONAL_PCSS_BLOCKER_SAMPLES;
static const int kPcssFilterSampleCount = AILU_DIRECTIONAL_PCSS_FILTER_SAMPLES;

float2 CascadePcssDisk(int sample_index, int sample_count, float2 rotation)
{
    // The unrolled base disk folds to constants; only the final rotation depends on the pixel.
    float radius = sqrt((float(sample_index) + 0.5f) / float(sample_count));
    float sine, cosine;
    sincos(float(sample_index) * 2.39996323f, sine, cosine);
    float2 disk = float2(cosine, sine) * radius;
    return float2(dot(disk, float2(rotation.x, -rotation.y)), dot(disk, rotation.yx));
}

float2 CascadePcssRotation(float2 pixel_position, float2 stream_offset)
{
    // Interleaved gradient noise decorrelates neighboring kernels without frame-varying noise or temporal-AA dependence.
    float noise = frac(52.9829189f * frac(dot(pixel_position + stream_offset, float2(0.06711056f, 0.00583715f))));
    float sine, cosine;
    sincos(noise * 6.283185307f, sine, cosine);
    return float2(cosine, sine);
}

// At grazing incidence the geometric receiver plane is almost parallel to a light ray.
// Its projected UV Jacobian becomes ill-conditioned: a sub-texel depth error can invent
// a huge blocker separation and hence a many-texel PCSS penumbra. Use a geometric (not
// normal-mapped) incidence test and retain the original gradient on well-conditioned planes.
float2 CascadeReceiverDepthGradient(int cascade_index, float3 world_dx, float3 world_dy,
                                    out float receiver_plane_weight)
{
    receiver_plane_weight = 0.0f;
    const float3 receiver_normal = cross(world_dx, world_dy);
    const float normal_length_sq = dot(receiver_normal, receiver_normal);
    const float3 depth_axis = _DirectionalShadowMatrix[cascade_index][2].xyz;
    const float depth_axis_length_sq = dot(depth_axis, depth_axis);
    if (normal_length_sq <= 1e-20f || depth_axis_length_sq <= 1e-20f)
        return 0.0f;

    const float incidence = saturate(abs(dot(receiver_normal, depth_axis)) *
        rsqrt(normal_length_sq) * rsqrt(depth_axis_length_sq));
    // Fade between a stable reconstruction-only PCF and ordinary PCSS over approximately
    // 0.6 to 1.7 degrees from grazing. Do not evaluate an unbounded plane at the tangent.
    receiver_plane_weight = smoothstep(0.01f, 0.03f, incidence);
    if (receiver_plane_weight <= 0.0f)
        return 0.0f;

    float3 shadow_dx = mul(_DirectionalShadowMatrix[cascade_index], float4(world_dx, 0.0f)).xyz;
    float3 shadow_dy = mul(_DirectionalShadowMatrix[cascade_index], float4(world_dy, 0.0f)).xyz;
    float2 uv_dx = shadow_dx.xy * float2(0.5f, -0.5f);
    float2 uv_dy = shadow_dy.xy * float2(0.5f, -0.5f);
    float determinant = uv_dx.x * uv_dy.y - uv_dx.y * uv_dy.x;
    if (abs(determinant) < 1e-4f * max(length(uv_dx) * length(uv_dy), 1e-20f))
    {
        receiver_plane_weight = 0.0f;
        return 0.0f;
    }
    const float2 gradient = float2(uv_dy.y * shadow_dx.z - uv_dx.y * shadow_dy.z,
        uv_dx.x * shadow_dy.z - uv_dy.x * shadow_dx.z) / determinant;
    // Finite derivative guard at depth discontinuities, also bounded by the physical
    // projected tangent slope at the accepted grazing limit.
    const float world_extent = 2.0f * sqrt(max(_DirectionalShadowSplit[cascade_index].w, 1e-6f));
    const float max_gradient = world_extent * sqrt(depth_axis_length_sq) *
        sqrt(max(0.0f, 1.0f - incidence * incidence)) / max(incidence, 0.01f);
    if (!all(isfinite(gradient)))
    {
        receiver_plane_weight = 0.0f;
        return 0.0f;
    }
    // The analytic plane bound and finite differences can differ slightly due to float
    // rounding. Limit only the magnitude (retain the original direction).
    return gradient * min(1.0f, (max_gradient + 1e-6f) / max(length(gradient), 1e-6f));
}

float SampleCascadeGrazingPcf(float2 shadow_uv, float receiver_depth, int cascade_index)
{
    const float2 texel_size = _DirectionalShadowMapParams.xy;
    const float2 filter_radius = texel_size * _DirectionalShadowMapParams.z;
    const float world_extent = 2.0f * sqrt(max(_DirectionalShadowSplit[cascade_index].w, 1e-6f));
    const float depth_scale = length(_DirectionalShadowMatrix[cascade_index][2].xyz);
    // A quarter of a shadow texel in world-space, converted to this cascade's device
    // depth. No singular slope extrapolation and no globally inflated user bias.
    const float safe_bias = max(1e-6f, 0.25f * world_extent * max(texel_size.x, texel_size.y) * depth_scale);
#if defined(_REVERSED_Z)
    const float comparison_depth = receiver_depth + safe_bias;
#else
    const float comparison_depth = receiver_depth - safe_bias;
#endif
    float visibility = 0.0f;
    [unroll]
    for (int i = 0; i < 16; ++i)
    {
        float2 sample_uv = shadow_uv + cascadePoissonDisk[i] * filter_radius;
        if (any(sample_uv < 0.0f) || any(sample_uv > 1.0f))
        {
            visibility += 1.0f;
            continue;
        }
        sample_uv = clamp(sample_uv, texel_size * 0.5f, 1.0f - texel_size * 0.5f);
        float comparison = _MainLightShadowMap.SampleCmpLevelZero(g_ShadowSampler,
            float3(sample_uv, cascade_index), comparison_depth).r;
#if defined(_REVERSED_Z)
        comparison = 1.0f - comparison;
#endif
        visibility += comparison;
    }
    return visibility / 16.0f;
}

float SampleCascadePcss(float2 shadow_uv, float receiver_depth, int cascade_index, float angular_radius_degrees, float2 depth_gradient,
                        float2 pixel_position)
{
    // Orthographic device depth is affine: row 2 has length 1 / (far - near), even under reversed Z.
    float depth_range = rcp(max(length(_DirectionalShadowMatrix[cascade_index][2].xyz), 1e-6f));
    float world_to_uv = 0.5f * rsqrt(max(_DirectionalShadowSplit[cascade_index].w, 1e-6f));
    float receiver_distance = DeviceDepthToLogic(receiver_depth) * depth_range;
    // LightData::_angular_radius / _LightParam0 is an angular RADIUS in degrees, not a full cone angle.
    float angular_radius = tan(radians(clamp(angular_radius_degrees, 0.0f, 5.0f)));
    float2 texel_size = _DirectionalShadowMapParams.xy;
    float2 search_radius = max(texel_size, receiver_distance * angular_radius * world_to_uv);
    float2 blocker_rotation = CascadePcssRotation(pixel_position, float2(0.0f, 0.0f));
    float2 filter_rotation = CascadePcssRotation(pixel_position, float2(73.0f, 191.0f));
    float blocker_separation_sum = 0.0f;
    float blocker_count = 0.0f;
    [unroll]
    for (int sample_index = 0; sample_index < kPcssBlockerSampleCount; ++sample_index)
    {
        // Keep one explicit center tap for blockers thinner than the search disk's inner stratum.
        float2 disk = sample_index == 0 ? 0.0f : CascadePcssDisk(sample_index - 1, kPcssBlockerSampleCount - 1, blocker_rotation);
        float2 sample_uv = shadow_uv + disk * search_radius;
        if (any(sample_uv < 0.0f) || any(sample_uv >= 1.0f))
        {
            continue;
        }
        // Compare at the actual point-sampled texel center, not at the unsnapped requested UV.
        sample_uv = (floor(sample_uv / texel_size) + 0.5f) * texel_size;
        float sample_depth = _MainLightShadowMap.SampleLevel(g_PointClampSampler, float3(sample_uv, cascade_index), 0).r;
        if (DeviceDepthToLogic(sample_depth) >= 1.0f)
        {
            continue;
        }
        float plane_depth = receiver_depth + dot(depth_gradient, sample_uv - shadow_uv);
        if (plane_depth < 0.0f || plane_depth > 1.0f)
            continue;
        float separation = DeviceDepthToLogic(plane_depth) - DeviceDepthToLogic(sample_depth);
        if (separation > 1e-6f)
        {
            blocker_separation_sum += separation;
            blocker_count += 1.0f;
        }
    }
    // Parallel light rays: penumbra radius = blocker/receiver world separation * tan(angular radius).
    // Keep the reconstruction filter even when a sparse blocker search misses a sub-texel silhouette.
    float separation = blocker_separation_sum / max(blocker_count, 1.0f) * depth_range;
    // Preserve the existing PCF reconstruction footprint when the physical penumbra is sub-texel in a distant cascade.
    float2 filter_radius = max(texel_size * _DirectionalShadowMapParams.z, separation * angular_radius * world_to_uv);
    // Account for the 2x2 footprint inside a hardware comparison sample as well as its center offset.
    float footprint_bias = dot(abs(depth_gradient), texel_size) * 0.5f + 1e-6f;
    float visibility = 0.0f;
    [unroll]
    for (int filter_index = 0; filter_index < kPcssFilterSampleCount; ++filter_index)
    {
        float2 sample_uv = shadow_uv + CascadePcssDisk(filter_index, kPcssFilterSampleCount, filter_rotation) * filter_radius;
        // Treat unavailable coverage as lit, independently of the fixed sampler's black border.
        if (any(sample_uv < 0.0f) || any(sample_uv > 1.0f))
        {
            visibility += 1.0f;
            continue;
        }
        sample_uv = clamp(sample_uv, texel_size * 0.5f, 1.0f - texel_size * 0.5f);
        float comparison_depth = receiver_depth + dot(depth_gradient, sample_uv - shadow_uv);
#if defined(_REVERSED_Z)
        comparison_depth += footprint_bias;
#else
        comparison_depth -= footprint_bias;
#endif
        float comparison = _MainLightShadowMap.SampleCmpLevelZero(g_ShadowSampler, float3(sample_uv, cascade_index), comparison_depth).r;
        // The existing static comparison sampler uses LESS for both depth conventions.
#if defined(_REVERSED_Z)
        comparison = 1.0f - comparison;
#endif
        visibility += comparison;
    }
    return visibility / float(kPcssFilterSampleCount);
}
#endif

float ApplyCascadeShadow(float nl, float3 cam_pos, float3 world_pos, float shadow_distance, float constant_bias, float slope_bias,
                         float angular_radius_degrees)
{
#if AILU_DIRECTIONAL_SHADOW_PCSS
    // Derivatives must be evaluated before the per-pixel cascade selection diverges.
    float3 world_dx = ddx(world_pos);
    float3 world_dy = ddy(world_pos);
    float4 clip_position = mul(_MatrixVP, float4(world_pos, 1.0f));
    // _ScreenParams = (inverse width, inverse height, width, height).
    float2 pixel_position = floor((clip_position.xy / clip_position.w * float2(0.5f, -0.5f) + 0.5f) * _ScreenParams.zw);
#endif
	float dis = distance(cam_pos.xyz,world_pos);
	float z_bias = GetShadowDepthBias(nl, constant_bias, slope_bias);
	float atten = saturate((_DirectionalShadowParams.y * (1.0 - dis * _DirectionalShadowParams.z)));
	int cascade_count = (int)_DirectionalShadowParams.x;
	for(int cascade_index = 0;cascade_index < cascade_count;cascade_index++)
	{
		if(SqrDistance(world_pos,_DirectionalShadowSplit[cascade_index].xyz) <= _DirectionalShadowSplit[cascade_index].w)
		{
			float4 shadow_coord = mul(_DirectionalShadowMatrix[cascade_index],float4(world_pos,1.0));
			if (shadow_coord.x < -1 || shadow_coord.x > 1 || shadow_coord.y < -1 || shadow_coord.y > 1)
				return 1.0f;
			shadow_coord.xyz /= shadow_coord.w;
			float depth = saturate(shadow_coord.z);
		#if defined(_REVERSED_Z)
			depth += z_bias;
		#else
			depth -= z_bias;
		#endif
			float2 shadow_uv;
			shadow_uv.x = shadow_coord.x * 0.5f + 0.5f;
			shadow_uv.y = shadow_coord.y * -0.5f + 0.5f;
#if AILU_DIRECTIONAL_SHADOW_PCSS
            float receiver_plane_weight;
            float2 depth_gradient = CascadeReceiverDepthGradient(cascade_index, world_dx, world_dy,
                receiver_plane_weight);
            [branch] if (receiver_plane_weight <= 0.0f)
                return lerp(1.0f, SampleCascadeGrazingPcf(shadow_uv, depth, cascade_index), atten);
            float visibility = SampleCascadePcss(shadow_uv, depth, cascade_index, angular_radius_degrees,
                depth_gradient, pixel_position);
            [branch] if (receiver_plane_weight < 1.0f)
                visibility = lerp(SampleCascadeGrazingPcf(shadow_uv, depth, cascade_index),
                    visibility, receiver_plane_weight);
            return lerp(1.0f, visibility, atten);
#else
			float shadow_factor = 0.0;
			for (int i = 0; i < _SOFT_SAMPLE_COUNT; i++)
			{
				shadow_factor += 1 - _MainLightShadowMap.SampleCmpLevelZero(g_ShadowSampler, 
					float3(shadow_uv.xy + cascadePoissonDisk[i] * _DirectionalShadowMapParams.xy * _DirectionalShadowMapParams.z,
					       cascade_index), depth).r;
			}
			shadow_factor /= _SOFT_SAMPLE_COUNT;
			shadow_factor =  (1.0 - shadow_factor);
			return 1.0 - shadow_factor * atten;
#endif
		}
	}
	return 1.0;
}

float ApplyCascadeShadowHard(float nl, float3 cam_pos, float3 world_pos, float shadow_distance, float constant_bias, float slope_bias)
{
	float dis = distance(cam_pos.xyz,world_pos);
	float z_bias = GetShadowDepthBias(nl, constant_bias, slope_bias);
	float atten = saturate((_DirectionalShadowParams.y * (1.0 - dis * _DirectionalShadowParams.z)));
	int cascade_count = (int)_DirectionalShadowParams.x;
	for(int cascade_index = 0;cascade_index < cascade_count;cascade_index++)
	{
		if(SqrDistance(world_pos,_DirectionalShadowSplit[cascade_index].xyz) <= _DirectionalShadowSplit[cascade_index].w)
		{
			float4 shadow_coord = mul(_DirectionalShadowMatrix[cascade_index],float4(world_pos,1.0));
			if (shadow_coord.x < -1 || shadow_coord.x > 1 || shadow_coord.y < -1 || shadow_coord.y > 1)
				return 1.0f;
			shadow_coord.xyz /= shadow_coord.w;
			float depth = saturate(shadow_coord.z);
		#if defined(_REVERSED_Z)
			depth += z_bias;
		#else
			depth -= z_bias;
		#endif
			float2 shadow_uv;
			shadow_uv.x = shadow_coord.x * 0.5f + 0.5f;
			shadow_uv.y = shadow_coord.y * -0.5f + 0.5f;
			float shadow_factor = 1 - _MainLightShadowMap.SampleCmpLevelZero(g_ShadowSampler, float3(shadow_uv.xy,cascade_index), depth).r;
			shadow_factor =  (1.0 - shadow_factor);
			return 1.0 - shadow_factor * atten;
		}
	}
	return 1.0;
}

float ApplyShadowAddLight(float4 shadow_coord,float nl, float3 world_pos,int shadowmap_index,float const_bias,float slope_bias)
{
	float dis = distance(_CameraPos.xyz,world_pos);
	// if(dis > shadow_distance)
	// 	return 1.0;	
	float z_bias = GetShadowDepthBias(nl,const_bias,slope_bias);
	shadow_coord.xyz /= shadow_coord.w;
	float depth = saturate(shadow_coord.z);
	float2 shadow_uv;
	shadow_uv.x = shadow_coord.x * 0.5f + 0.5f;
	shadow_uv.y = shadow_coord.y * -0.5f + 0.5f;
	float shadow_factor = 0.0; 
#if defined(_REVERSED_Z)
	depth += z_bias;
#else
	depth -= z_bias;
#endif
	for (int i = 0; i < 16; i++)
	{
		uint random_index = uint(16.0 * Random(float4(world_pos.xyy, i))) % 16;
		//uint random_index = i;
		shadow_factor += lerp(0.0, 0.0625, 1 - _AddLightShadowMaps.SampleCmpLevelZero(g_ShadowSampler, float3(shadow_uv.xy + 
			poissonDisk[random_index] * 0.0009765625,shadowmap_index), depth).r);
	}
	shadow_factor =  (1.0 - shadow_factor);// * ShadowDistaanceAtten(dis,shadow_distance);
	return 1.0 - shadow_factor;// *= lerp(1,0.0,saturate(dis/_MainLightShadowDistance));
}


float ApplyShadowPointLightIndexed(float shadow_near, float shadow_far, float nl, float3 world_pos,
    float3 light_pos, int light_index, int shadow_index)
{
	float dis = distance(light_pos,world_pos);
	if(dis > shadow_far)
		return 1.0;
	float z_bias = GetShadowDepthBias(nl,_PointLights[light_index]._constant_bias,_PointLights[light_index]._slope_bias);
	//z_bias = clamp(z_bias, 0, 0.5);
	float3 shaodw_dir = normalize(world_pos - light_pos);
#if defined(_REVERSED_Z)
	float linear_z = 1 - saturate((dis - shadow_near) / (shadow_far - shadow_near));
	linear_z += z_bias;
#else
	float linear_z = saturate((dis - shadow_near) / (shadow_far - shadow_near));
	linear_z -= z_bias;
#endif
	float shadow_factor = 0.0;
	for (int q = 0; q < 16; q++)
	{
		uint random_index = uint(16.0 * Random(float4(floor(world_pos.xyy), q))) % 16;
		shaodw_dir.xz += poissonDisk[random_index] * 0.0009765625;
		float cur_sample = _PointLightShadowMaps.SampleCmpLevelZero(g_ShadowSampler, float4(shaodw_dir,(float)shadow_index),linear_z);
	#if defined(_REVERSED_Z)
		cur_sample = 1 - cur_sample;
	#endif
		shadow_factor += cur_sample * 0.0625;
	}
	//shadow_factor =  (1.0 - shadow_factor) * ShadowDistaanceAtten(dis,shadow_far);
	return shadow_factor;// *= lerp(1,0.0,saturate(dis/_MainLightShadowDistance));
}
float ApplyShadowPointLight(float shadow_near, float shadow_far, float nl, float3 world_pos,
    float3 light_pos, int shadow_index)
{
    return ApplyShadowPointLightIndexed(shadow_near, shadow_far, nl, world_pos, light_pos, shadow_index, shadow_index);
}
#endif
