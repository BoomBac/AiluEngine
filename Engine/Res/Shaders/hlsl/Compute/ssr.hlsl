#pragma kernel SSRTrace
#pragma kernel SSRSpatialFilter
#pragma kernel SSRUpsample
#pragma kernel SSRTemporalAccum

#include "cs_common.hlsli"
#include "../snow_surface_optics.hlsli"

CBUFFER_START(SSR_CB)
    float4 _SSRParams;        // x: max roughness, y: roughness fade start, z: thickness, w: half-res flag
    float4 _SSRTraceParams;   // x: max steps, y: debug mode, z: scalar pre-exposure, w: EV texture valid
    float4 _SSRScreenParams;  // xy: 1/full size, zw: full size
    float4 _SSRHiZParams;     // x: max HZB mip index
    float4 _SSRDenoiseParams; // x: temporal weight, y: history valid
    float4 _SSRJitter;        // xy: previous uv jitter, zw: current uv jitter
CBUFFER_END

TEXTURE2D(_SSRSceneColor)
TEXTURE2D(_CameraDepthTexture)
TEXTURE2D(_HZBuffer)
TEXTURE2D(_GBuffer0)
TEXTURE2D(_GBuffer1)
TEXTURE2D(_GBuffer2)
TEXTURE2D(_GBuffer3)
TEXTURE2D(_CurrentPreExposureEV)
TEXTURE2D(_SSRSource)
TEXTURE2D(_SSRHistory)
TEXTURE2D(_MotionVectorTexture)
RWTEXTURE2D(_SSRResult, float4)

#define SSR_SMOOTH_ROUGHNESS 0.08f
#define SSR_EDGE_FADE_PIXELS 24.0f
#define SSR_BILATERAL_NORMAL_POWER 32.0f
#define SSR_BILATERAL_ROUGHNESS_SHARPNESS 16.0f

bool SSRIsFrontOfScene(float ray_depth, float scene_depth)
{
#if defined(_REVERSED_Z)
    return ray_depth > scene_depth;
#else
    return ray_depth < scene_depth;
#endif
}

uint SSRPcgHash(uint seed)
{
    const uint state = seed * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float SSRNextRandom(inout uint seed)
{
    seed = SSRPcgHash(seed);
    return (float)seed / 4294967296.0f;
}

float GetSSRPreExposure()
{
    if (_SSRTraceParams.w > 0.5f)
        return exp2(_CurrentPreExposureEV.Load(int3(0, 0, 0)).r);
    return max(_SSRTraceParams.z, 1e-6f);
}

float3 SampleSSRVndf(float3 n, float3 wo, float alpha, float u1, float u2)
{
    float3 t;
    float3 b;
    OrthonormalBasis(n, t, b);
    const float3 view = float3(dot(wo, t), dot(wo, b), dot(wo, n));
    const float3 stretched = normalize(float3(alpha * view.x, alpha * view.y, view.z));
    const float2 stretched_xy = stretched.xy;
    const float length_sq = dot(stretched_xy, stretched_xy);
    const float3 tangent = length_sq > 0.0f
        ? float3(-stretched.y, stretched.x, 0.0f) * rsqrt(length_sq)
        : float3(1.0f, 0.0f, 0.0f);
    const float3 bitangent = cross(stretched, tangent);
    const float radius = sqrt(saturate(u1));
    const float phi = 2.0f * PI * u2;
    const float t1 = radius * cos(phi);
    float t2 = radius * sin(phi);
    const float blend = 0.5f * (1.0f + stretched.z);
    const float disk_y = sqrt(max(0.0f, 1.0f - t1 * t1));
    t2 = lerp(disk_y, t2, blend);
    const float normal_z = sqrt(max(0.0f, 1.0f - t1 * t1 - t2 * t2));
    const float3 micro_normal = tangent * t1 + bitangent * t2 + stretched * normal_z;
    const float3 h = normalize(float3(alpha * micro_normal.x, alpha * micro_normal.y, max(0.0f, micro_normal.z)));
    return normalize(t * h.x + b * h.y + n * h.z);
}

struct SSRGeometry
{
    bool valid;
    float depth;
    float linear_depth;
    float3 world_pos;
    float3 normal;
    float roughness;
    float metallic;
    float dielectric_specular;
};

// Full geometry channel set used by trace/filter/upsample/temporal pixel validity checks.
SSRGeometry SSRLoadGeometry(uint2 pixel, uint2 full_size)
{
    SSRGeometry geometry;
    geometry.valid = false;
    geometry.depth = kZFar;
    geometry.linear_depth = 0.0f;
    geometry.world_pos = float3(0.0f, 0.0f, 0.0f);
    geometry.normal = float3(0.0f, 0.0f, 1.0f);
    geometry.roughness = 1.0f;
    geometry.metallic = 0.0f;
    geometry.dielectric_specular = 0.0f;
    if (full_size.x == 0u || full_size.y == 0u)
        return geometry;

    const uint2 clamped = min(pixel, full_size - uint2(1u, 1u));
    const int2 coordinate = int2(clamped);
    const float depth = _CameraDepthTexture.Load(int3(coordinate, 0)).r;
    geometry.depth = depth;
    if (depth == kZFar)
        return geometry;

    const float2 uv = (float2(clamped) + float2(0.5f, 0.5f)) *
                      float2(1.0f / (float)full_size.x, 1.0f / (float)full_size.y);
    geometry.linear_depth = LinearEyeDepth(depth, _ProjectionParams.y, _ProjectionParams.z);
    geometry.world_pos = ComputeWorldSpacePosition(uv, depth, _MatrixIVP);
    const float2 packed_normal = _GBuffer0.Load(int3(coordinate, 0)).xy;
    geometry.normal = normalize(UnpackNormal(packed_normal));
    geometry.roughness = _GBuffer1.Load(int3(coordinate, 0)).w;
    geometry.metallic = _GBuffer2.Load(int3(coordinate, 0)).w;
    geometry.dielectric_specular = DecodeSurfaceF0(_GBuffer3.Load(int3(coordinate, 0)).a);
    geometry.valid = true;
    return geometry;
}

// Lighter geometry subset used for bilateral filtering weights and edge rejection.
SSRGeometry SSRLoadWeightGeometry(uint2 pixel, uint2 full_size)
{
    SSRGeometry geometry;
    geometry.valid = false;
    geometry.depth = kZFar;
    geometry.linear_depth = 0.0f;
    geometry.world_pos = float3(0.0f, 0.0f, 0.0f);
    geometry.normal = float3(0.0f, 0.0f, 1.0f);
    geometry.roughness = 1.0f;
    geometry.metallic = 0.0f;
    geometry.dielectric_specular = 0.0f;
    if (full_size.x == 0u || full_size.y == 0u)
        return geometry;

    const uint2 clamped = min(pixel, full_size - uint2(1u, 1u));
    const int2 coordinate = int2(clamped);
    const float depth = _CameraDepthTexture.Load(int3(coordinate, 0)).r;
    geometry.depth = depth;
    if (depth == kZFar)
        return geometry;

    const float2 uv = (float2(clamped) + float2(0.5f, 0.5f)) *
                      float2(1.0f / (float)full_size.x, 1.0f / (float)full_size.y);
    geometry.linear_depth = LinearEyeDepth(depth, _ProjectionParams.y, _ProjectionParams.z);
    geometry.world_pos = ComputeWorldSpacePosition(uv, depth, _MatrixIVP);
    const float2 packed_normal = _GBuffer0.Load(int3(coordinate, 0)).xy;
    geometry.normal = normalize(UnpackNormal(packed_normal));
    geometry.roughness = _GBuffer1.Load(int3(coordinate, 0)).w;
    geometry.valid = true;
    return geometry;
}

bool SSRIsReflectiveGeometry(SSRGeometry geometry, float max_roughness)
{
    if (!geometry.valid)
        return false;
    if (geometry.roughness > max_roughness)
        return false;
    if (geometry.dielectric_specular < 0.0f)
        return false;
    if (geometry.dielectric_specular <= 0.0f && geometry.metallic <= 0.0f)
        return false;
    return true;
}

bool SSRIsReflectivePixel(uint2 pixel, float max_roughness)
{
    const float depth = _CameraDepthTexture.Load(int3(int2(pixel), 0)).r;
    if (depth == kZFar)
        return false;
    const float4 color_roughness = _GBuffer1.Load(int3(int2(pixel), 0));
    const float4 specular_metallic = _GBuffer2.Load(int3(int2(pixel), 0));
    const float4 irradiance_data = _GBuffer3.Load(int3(int2(pixel), 0));
    if (color_roughness.w > max_roughness)
        return false;
    if (irradiance_data.a < 0.0f)
        return false;
    if (DecodeSurfaceF0(irradiance_data.a) <= 0.0f && specular_metallic.w <= 0.0f)
        return false;
    return true;
}

float SSRBilateralWeight(SSRGeometry center, SSRGeometry sample, float spatial_weight)
{
    if (!center.valid || !sample.valid)
        return 0.0f;
    const float normal_agreement = saturate(dot(center.normal, sample.normal));
    const float normal_weight = pow(normal_agreement, SSR_BILATERAL_NORMAL_POWER);
    const float plane_distance = abs(dot(sample.world_pos - center.world_pos, center.normal));
    const float plane_scale = max(center.linear_depth * 0.005f, 0.001f);
    const float plane_weight = exp(-plane_distance / plane_scale);
    const float roughness_weight = exp(-abs(center.roughness - sample.roughness) * SSR_BILATERAL_ROUGHNESS_SHARPNESS);
    return spatial_weight * normal_weight * plane_weight * roughness_weight;
}

uint2 SSRSelectTracePixel(uint2 trace_pixel, uint2 full_size, float max_roughness)
{
    const uint2 base = min(trace_pixel * 2u, full_size - uint2(1u, 1u));
    uint2 best = base;
    float best_depth = 3.402823466e+38f;
    bool found = false;
    for (uint i = 0u; i < 4u; ++i)
    {
        const uint2 offset = uint2(i & 1u, i >> 1u);
        const uint2 candidate = min(base + offset, full_size - uint2(1u, 1u));
        if (!SSRIsReflectivePixel(candidate, max_roughness))
            continue;
        const float depth = _CameraDepthTexture.Load(int3(int2(candidate), 0)).r;
        const float linear_depth = LinearEyeDepth(depth, _ProjectionParams.y, _ProjectionParams.z);
        if (!found || linear_depth < best_depth)
        {
            found = true;
            best_depth = linear_depth;
            best = candidate;
        }
    }
    return best;
}

struct SSRScreenRay
{
    float2 start_uv;
    float2 end_uv;
    float start_depth;
    float end_depth;
    bool valid;
};

bool SSRClipRayPlane(inout float t0, inout float t1, float f0, float f1)
{
    if (f0 < 0.0f && f1 < 0.0f)
        return false;
    if (f0 >= 0.0f && f1 >= 0.0f)
        return true;
    const float t = f0 / (f0 - f1);
    if (f0 < 0.0f)
        t0 = max(t0, t);
    else
        t1 = min(t1, t);
    return t0 <= t1;
}

SSRScreenRay SSRBuildScreenRay(float3 origin, float3 direction)
{
    SSRScreenRay result;
    result.start_uv = float2(0.0f, 0.0f);
    result.end_uv = float2(0.0f, 0.0f);
    result.start_depth = 0.0f;
    result.end_depth = 0.0f;
    result.valid = false;
    const float max_distance = max(_ProjectionParams.z * 1.5f, 1.0f);
    const float4 clip_start = mul(_MatrixVP, float4(origin, 1.0f));
    const float4 clip_end = mul(_MatrixVP, float4(origin + direction * max_distance, 1.0f));
    float t0 = 0.0f;
    float t1 = 1.0f;
    const float near_eps = max(_ProjectionParams.y * 0.01f, 1e-4f);
    if (!SSRClipRayPlane(t0, t1, clip_start.w - near_eps, clip_end.w - near_eps))
        return result;
    if (!SSRClipRayPlane(t0, t1, clip_start.x + clip_start.w, clip_end.x + clip_end.w))
        return result;
    if (!SSRClipRayPlane(t0, t1, clip_start.w - clip_start.x, clip_end.w - clip_end.x))
        return result;
    if (!SSRClipRayPlane(t0, t1, clip_start.y + clip_start.w, clip_end.y + clip_end.w))
        return result;
    if (!SSRClipRayPlane(t0, t1, clip_start.w - clip_start.y, clip_end.w - clip_end.y))
        return result;
    if (!SSRClipRayPlane(t0, t1, clip_start.z, clip_end.z))
        return result;
    if (!SSRClipRayPlane(t0, t1, clip_start.w - clip_start.z, clip_end.w - clip_end.z))
        return result;
    if (t1 - t0 <= 1e-5f)
        return result;
    const float4 clipped_start = lerp(clip_start, clip_end, t0);
    const float4 clipped_end = lerp(clip_start, clip_end, t1);
    if (clipped_start.w <= 1e-4f || clipped_end.w <= 1e-4f)
        return result;
    const float2 start_ndc = clipped_start.xy / clipped_start.w;
    const float2 end_ndc = clipped_end.xy / clipped_end.w;
    result.start_uv = float2(start_ndc.x * 0.5f + 0.5f, 0.5f - start_ndc.y * 0.5f);
    result.end_uv = float2(end_ndc.x * 0.5f + 0.5f, 0.5f - end_ndc.y * 0.5f);
    result.start_depth = clipped_start.z / clipped_start.w;
    result.end_depth = clipped_end.z / clipped_end.w;
    result.valid = true;
    return result;
}

uint2 SSRHiZSize(uint2 base_size, uint mip)
{
    return max(base_size >> mip, uint2(1u, 1u));
}

float SSRComputeCellExitPx(float2 p, float2 dir, float2 cell_min, float2 cell_max, float max_px)
{
    float exit_px = max_px;
    if (abs(dir.x) > 1e-6f)
    {
        const float boundary_x = dir.x > 0.0f ? cell_max.x : cell_min.x;
        exit_px = min(exit_px, max((boundary_x - p.x) / dir.x, 0.0f));
    }
    if (abs(dir.y) > 1e-6f)
    {
        const float boundary_y = dir.y > 0.0f ? cell_max.y : cell_min.y;
        exit_px = min(exit_px, max((boundary_y - p.y) / dir.y, 0.0f));
    }
    return exit_px;
}

bool SSRTraceHiZ(SSRScreenRay ray, uint2 full_size, float thickness, uint max_steps, uint max_hzb_mip,
                 out float2 hit_uv, out uint hit_mip, out uint used_steps)
{
    hit_uv = ray.start_uv;
    hit_mip = 0u;
    used_steps = 0u;
    const float2 full_size_f = float2(full_size);
    const float2 start_px = ray.start_uv * full_size_f;
    const float2 end_px = ray.end_uv * full_size_f;
    const float2 seg_vec = end_px - start_px;
    const float seg_len = length(seg_vec);
    if (seg_len < 1e-4f)
        return false;
    const float2 dir = seg_vec / seg_len;
    const uint2 base_hzb_size = (full_size + uint2(1u, 1u)) >> 1u;
    // Level 0 tests full-res 1x1 _CameraDepthTexture; level m >= 1 tests _HZBuffer mip (m - 1).
    const uint max_level = max_hzb_mip + 1u;
    const float2 start_cell_min = floor(clamp(start_px, float2(0.0f, 0.0f), full_size_f - float2(1.0f, 1.0f)));
    const float origin_exit_px = SSRComputeCellExitPx(start_px, dir, start_cell_min, start_cell_min + float2(1.0f, 1.0f), seg_len);
    float lambda = min((origin_exit_px + 0.02f) / seg_len, 1.0f);
    uint level = min(max_level, 2u);
    int2 failed_level1_cell = int2(-1, -1);
    const uint max_iters = max_steps * 2u;
    for (uint iter = 0u; iter < max_iters && used_steps < max_steps; ++iter)
    {
        if (lambda >= 1.0f)
            break;
        const float2 p = start_px + seg_vec * lambda;
        if (any(p < float2(0.0f, 0.0f)) || any(p >= full_size_f))
            break;
        const uint cell_size = 1u << level;
        const uint2 raw_cell = (uint2)floor(p / (float)cell_size);
        if (level > 0u)
        {
            const uint hzb_mip = level - 1u;
            const uint2 hzb_size = SSRHiZSize(base_hzb_size, hzb_mip);
            if (any(raw_cell >= hzb_size))
            {
                --level;
                continue;
            }
            hit_mip = max(hit_mip, hzb_mip);
            const float2 hzb_minmax = _HZBuffer.Load(int3(int2(raw_cell), (int)hzb_mip)).rg;
            const float closest_depth = hzb_minmax.x;
            const float farthest_depth = hzb_minmax.y;
            const float2 cell_min = float2(raw_cell) * (float)cell_size;
            const float2 cell_max = cell_min + (float)cell_size;
            const float exit_px = SSRComputeCellExitPx(p, dir, cell_min, cell_max, seg_len * (1.0f - lambda));
            const float lambda_exit = min(lambda + (exit_px + 0.02f) / seg_len, 1.0f);
            if (closest_depth == kZFar)
            {
                lambda = lambda_exit;
                level = min(max_level, level + 1u);
                ++used_steps;
                continue;
            }
            const float ray_d0 = lerp(ray.start_depth, ray.end_depth, lambda);
            const float ray_d1 = lerp(ray.start_depth, ray.end_depth, lambda_exit);
            const float ray_linear_0 = LinearEyeDepth(ray_d0, _ProjectionParams.y, _ProjectionParams.z);
            const float ray_linear_1 = LinearEyeDepth(ray_d1, _ProjectionParams.y, _ProjectionParams.z);
            const float ray_min_lin = min(ray_linear_0, ray_linear_1);
            const float ray_max_lin = max(ray_linear_0, ray_linear_1);
            const float closest_linear = LinearEyeDepth(closest_depth, _ProjectionParams.y, _ProjectionParams.z);
            const float farthest_linear = farthest_depth == kZFar
                ? 3.402823466e+38f
                : LinearEyeDepth(farthest_depth, _ProjectionParams.y, _ProjectionParams.z);
            if (ray_max_lin >= closest_linear && ray_min_lin <= farthest_linear + thickness)
            {
                // Advance to the exact depth-plane crossing when entering from in front of the cell's closest depth.
                if (SSRIsFrontOfScene(ray_d0, closest_depth) && abs(ray_d1 - ray_d0) > 1e-7f)
                {
                    const float cross_frac = saturate((closest_depth - ray_d0) / (ray_d1 - ray_d0));
                    lambda = lerp(lambda, lambda_exit, max(cross_frac - 0.001f, 0.0f));
                }
                if (level == 1u)
                    failed_level1_cell = int2(raw_cell);
                --level;
            }
            else
            {
                lambda = lambda_exit;
                level = min(max_level, level + 1u);
                ++used_steps;
            }
        }
        else
        {
            const uint2 full_pixel = min(raw_cell, full_size - uint2(1u, 1u));
            const float2 cell_min = float2(full_pixel);
            const float2 cell_max = cell_min + float2(1.0f, 1.0f);
            const float exit_px = SSRComputeCellExitPx(p, dir, cell_min, cell_max, seg_len * (1.0f - lambda));
            const float lambda_exit = min(lambda + (exit_px + 0.02f) / seg_len, 1.0f);
            const float scene_depth = _CameraDepthTexture.Load(int3(int2(full_pixel), 0)).r;
            if (scene_depth != kZFar)
            {
                const float ray_d0 = lerp(ray.start_depth, ray.end_depth, lambda);
                const float ray_d1 = lerp(ray.start_depth, ray.end_depth, lambda_exit);
                const float scene_linear = LinearEyeDepth(scene_depth, _ProjectionParams.y, _ProjectionParams.z);
                const float ray_linear_0 = LinearEyeDepth(ray_d0, _ProjectionParams.y, _ProjectionParams.z);
                const float ray_linear_1 = LinearEyeDepth(ray_d1, _ProjectionParams.y, _ProjectionParams.z);
                if (ray_linear_0 <= scene_linear + thickness && max(ray_linear_0, ray_linear_1) >= scene_linear)
                {
                    ++used_steps;
                    hit_uv = (float2(full_pixel) + float2(0.5f, 0.5f)) / full_size_f;
                    return true;
                }
            }
            lambda = lambda_exit;
            ++used_steps;
            const int2 next_level1_cell = int2(floor((start_px + seg_vec * lambda) * 0.5f));
            if (any(next_level1_cell != failed_level1_cell))
            {
                failed_level1_cell = int2(-1, -1);
                level = min(max_level, 1u);
            }
        }
    }
    return false;
}

[numthreads(8, 8, 1)]
void SSRTrace(CSInput input)
{
    const uint2 trace_pixel = input.DispatchThreadID.xy;
    const uint2 full_size = uint2((uint)_SSRScreenParams.z, (uint)_SSRScreenParams.w);
    if (full_size.x == 0u || full_size.y == 0u)
        return;
    const bool half_res = _SSRParams.w > 0.5f;
    const uint2 trace_size = half_res ? ((full_size + uint2(1u, 1u)) >> 1u) : full_size;
    const bool out_of_bounds = any(trace_pixel >= trace_size);
    const float max_roughness = max(_SSRParams.x, 1e-4f);
    const float fade_start = clamp(_SSRParams.y, 0.0f, max_roughness - 1e-4f);
    const float thickness = max(_SSRParams.z, 1e-4f);
    uint2 full_pixel = uint2(0u, 0u);
    if (!out_of_bounds)
        full_pixel = half_res ? SSRSelectTracePixel(trace_pixel, full_size, max_roughness) : trace_pixel;
    const float depth = _CameraDepthTexture.Load(int3(int2(full_pixel), 0)).r;
    const float4 color_roughness = _GBuffer1.Load(int3(int2(full_pixel), 0));
    const float4 specular_metallic = _GBuffer2.Load(int3(int2(full_pixel), 0));
    const float4 irradiance_data = _GBuffer3.Load(int3(int2(full_pixel), 0));
    const float roughness = color_roughness.w;
    const float metallic = specular_metallic.w;
    const float dielectric_specular = DecodeSurfaceF0(irradiance_data.a);
    const bool invalid = out_of_bounds || depth == kZFar || roughness > max_roughness || dielectric_specular < 0.0f ||
                         (dielectric_specular <= 0.0f && metallic <= 0.0f);
    if (WaveActiveAllTrue(invalid))
    {
        if (!out_of_bounds)
            _SSRResult[trace_pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    if (invalid)
    {
        if (!out_of_bounds)
            _SSRResult[trace_pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float2 uv = (float2(full_pixel) + float2(0.5f, 0.5f)) * _SSRScreenParams.xy;
    const float2 packed_normal = _GBuffer0.Load(int3(int2(full_pixel), 0)).xy;
    const float3 normal = normalize(UnpackNormal(packed_normal));
    const float3 world_pos = ComputeWorldSpacePosition(uv, depth, _MatrixIVP);
    const float3 view_dir = normalize(_CameraPos.xyz - world_pos);
    float3 reflected_dir;
    if (roughness < SSR_SMOOTH_ROUGHNESS)
    {
        reflected_dir = reflect(-view_dir, normal);
    }
    else
    {
        const float alpha = max(roughness * roughness, 1e-4f);
        uint seed = full_pixel.x * 1973u + full_pixel.y * 9277u + _FrameIndex * 26699u + 1u;
        const float u1 = SSRNextRandom(seed);
        const float u2 = SSRNextRandom(seed);
        const float3 half_vector = SampleSSRVndf(normal, view_dir, alpha, u1, u2);
        reflected_dir = reflect(-view_dir, half_vector);
    }
    reflected_dir = normalize(reflected_dir);
    if (dot(reflected_dir, normal) <= 0.0f)
        reflected_dir = reflect(-view_dir, normal);

    const float scene_linear_depth = LinearEyeDepth(depth, _ProjectionParams.y, _ProjectionParams.z);
    const float bias = max(0.01f, scene_linear_depth * 0.001f);
    const float3 ray_origin = world_pos + normal * bias;
    const SSRScreenRay screen_ray = SSRBuildScreenRay(ray_origin, reflected_dir);
    const uint max_steps = (uint)max(_SSRTraceParams.x, 1.0f);
    const uint max_hzb_mip = (uint)max(_SSRHiZParams.x, 0.0f);
    float2 hit_uv = float2(0.0f, 0.0f);
    uint trace_mip = 0u;
    uint used_steps = 0u;
    bool hit = false;
    if (screen_ray.valid)
        hit = SSRTraceHiZ(screen_ray, full_size, thickness, max_steps, max_hzb_mip, hit_uv, trace_mip, used_steps);

    float confidence = 0.0f;
    float3 scene_linear = float3(0.0f, 0.0f, 0.0f);
    if (hit)
    {
        const float pre_exposure = GetSSRPreExposure();
        const float3 hit_color = SAMPLE_TEXTURE2D_LOD(_SSRSceneColor, g_LinearClampSampler, hit_uv, 0).rgb;
        scene_linear = hit_color / max(pre_exposure, 1e-6f);
        const float2 edge_px = min(hit_uv, 1.0f - hit_uv) * float2(full_size);
        const float edge_fade = smoothstep(0.0f, SSR_EDGE_FADE_PIXELS, min(edge_px.x, edge_px.y));
        const float backface_fade = smoothstep(-0.15f, 0.15f, dot(-view_dir, reflected_dir));
        const float roughness_fade = 1.0f - smoothstep(fade_start, max_roughness, roughness);
        confidence = saturate(edge_fade * backface_fade * roughness_fade);
    }
    if (_SSRTraceParams.y > 2.5f)
    {
        const float max_mip_f = (float)max(max_hzb_mip, 1u);
        const float mip_f = (float)trace_mip / max_mip_f;
        const float steps_f = (float)used_steps / max(_SSRTraceParams.x, 1.0f);
        _SSRResult[trace_pixel] = float4(mip_f, steps_f, hit ? 1.0f : 0.0f, confidence);
        return;
    }
    _SSRResult[trace_pixel] = float4(scene_linear * confidence, confidence);
}

// Remove 1-texel reflection silhouette spikes and soften half-res confidence steps on smooth mirrors without blurring highlights.
float4 SSRFilterSmoothContour(uint2 trace_pixel, uint2 trace_size, uint2 full_size, bool half_res,
                              SSRGeometry center_geometry, float4 center_sample)
{
    static const int2 kCardinalOffsets[4] = {
        int2(-1, 0),
        int2(1, 0),
        int2(0, -1),
        int2(0, 1),
    };
    float4 neighbors[4];
    bool neighbor_valid[4];
    float4 accum = center_sample;
    float accum_weight = 1.0f;
    float min_a = center_sample.a;
    float max_a = center_sample.a;
    const int2 trace_coord = int2(trace_pixel);
    const int2 trace_max = int2(trace_size) - int2(1, 1);
    for (int i = 0; i < 4; ++i)
    {
        const int2 coord = trace_coord + kCardinalOffsets[i];
        neighbor_valid[i] = false;
        neighbors[i] = center_sample;
        if (coord.x < 0 || coord.y < 0 || coord.x > trace_max.x || coord.y > trace_max.y)
            continue;
        const uint2 sample_trace = uint2(coord);
        const uint2 sample_full = min(half_res ? sample_trace * 2u + uint2(1u, 1u) : sample_trace,
                                      full_size - uint2(1u, 1u));
        const SSRGeometry sample_geometry = SSRLoadWeightGeometry(sample_full, full_size);
        const float bw = SSRBilateralWeight(center_geometry, sample_geometry, 1.0f);
        if (bw <= 0.5f)
            continue;
        const float4 s = _SSRSource.Load(int3(coord, 0));
        neighbors[i] = s;
        neighbor_valid[i] = true;
        accum += s * bw;
        accum_weight += bw;
        min_a = min(min_a, s.a);
        max_a = max(max_a, s.a);
    }

    float4 result = center_sample;
    // Prune 1-texel contour spikes where opposite neighbors agree, without erasing 1-texel contact bridges.
    for (int axis = 0; axis < 2; ++axis)
    {
        const int a_idx = axis * 2;
        const int b_idx = axis * 2 + 1;
        const int other_a = (1 - axis) * 2;
        const int other_b = (1 - axis) * 2 + 1;
        if (!neighbor_valid[a_idx] || !neighbor_valid[b_idx])
            continue;
        const float4 sa = neighbors[a_idx];
        const float4 sb = neighbors[b_idx];
        const float luma_a = dot(sa.rgb, float3(0.299f, 0.587f, 0.114f));
        const float luma_b = dot(sb.rgb, float3(0.299f, 0.587f, 0.114f));
        const float luma_ref = max(max(luma_a, luma_b), 0.05f);
        if (abs(sa.a - sb.a) < 0.15f && length(sa.rgb - sb.rgb) <= 0.25f * luma_ref)
        {
            const float4 avg = 0.5f * (sa + sb);
            const float avg_luma = max(dot(avg.rgb, float3(0.299f, 0.587f, 0.114f)), 0.05f);
            const bool center_outliers = abs(result.a - avg.a) > 0.25f || length(result.rgb - avg.rgb) > 0.3f * avg_luma;
            if (!center_outliers)
                continue;
            const float res_luma = max(dot(result.rgb, float3(0.299f, 0.587f, 0.114f)), 0.05f);
            const bool bridges_other_axis = neighbor_valid[other_a] && neighbor_valid[other_b] &&
                abs(neighbors[other_a].a - result.a) < 0.15f && abs(neighbors[other_b].a - result.a) < 0.15f &&
                length(neighbors[other_a].rgb - result.rgb) <= 0.3f * res_luma &&
                length(neighbors[other_b].rgb - result.rgb) <= 0.3f * res_luma;
            if (!bridges_other_axis)
                result = avg;
        }
    }

    if (half_res && (max_a - min_a > 0.25f) && accum_weight > 1.0f)
    {
        const float4 cross_avg = accum / accum_weight;
        result = lerp(result, cross_avg, 0.5f);
    }
    return result;
}

// Spatial bilateral filter over the trace-resolution buffer. Smooth mirrors run contour anti-spiking only.
[numthreads(8, 8, 1)]
void SSRSpatialFilter(CSInput input)
{
    const uint2 trace_pixel = input.DispatchThreadID.xy;
    const uint2 full_size = uint2((uint)_SSRScreenParams.z, (uint)_SSRScreenParams.w);
    if (full_size.x == 0u || full_size.y == 0u)
        return;
    const bool half_res = _SSRParams.w > 0.5f;
    const uint2 trace_size = half_res ? ((full_size + uint2(1u, 1u)) >> 1u) : full_size;
    if (any(trace_pixel >= trace_size))
        return;

    const int2 trace_coordinate = int2(trace_pixel);
    const float4 center_sample = _SSRSource.Load(int3(trace_coordinate, 0));
    const float max_roughness = max(_SSRParams.x, 1e-4f);
    const uint2 center_full_pixel = min(half_res ? trace_pixel * 2u + uint2(1u, 1u) : trace_pixel,
                                        full_size - uint2(1u, 1u));
    const SSRGeometry center_geometry = SSRLoadGeometry(center_full_pixel, full_size);
    if (!SSRIsReflectiveGeometry(center_geometry, max_roughness))
    {
        _SSRResult[trace_pixel] = center_sample;
        return;
    }
    if (center_geometry.roughness < SSR_SMOOTH_ROUGHNESS)
    {
        _SSRResult[trace_pixel] = SSRFilterSmoothContour(trace_pixel, trace_size, full_size, half_res,
                                                         center_geometry, center_sample);
        return;
    }

    const int radius = center_geometry.roughness < 0.25f ? 1 : 2;
    const float sigma = radius == 1 ? 1.0f : 1.6f;
    const float inv_two_sigma_sq = 1.0f / (2.0f * sigma * sigma);
    float4 accumulated = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight_sum = 0.0f;
    for (int dy = -radius; dy <= radius; ++dy)
    {
        for (int dx = -radius; dx <= radius; ++dx)
        {
            const int2 coordinate = trace_coordinate + int2(dx, dy);
            if (coordinate.x < 0 || coordinate.y < 0 ||
                coordinate.x >= (int)trace_size.x || coordinate.y >= (int)trace_size.y)
                continue;
            const uint2 sample_trace_pixel = uint2(coordinate);
            const uint2 sample_full_pixel = min(half_res ? sample_trace_pixel * 2u + uint2(1u, 1u) : sample_trace_pixel,
                                                full_size - uint2(1u, 1u));
            const SSRGeometry sample_geometry = SSRLoadWeightGeometry(sample_full_pixel, full_size);
            const float spatial_weight = exp(-(float)(dx * dx + dy * dy) * inv_two_sigma_sq);
            const float weight = SSRBilateralWeight(center_geometry, sample_geometry, spatial_weight);
            if (weight <= 1e-6f)
                continue;
            accumulated += _SSRSource.Load(int3(coordinate, 0)) * weight;
            weight_sum += weight;
        }
    }
    _SSRResult[trace_pixel] = weight_sum > 1e-6f ? accumulated / weight_sum : center_sample;
}

// Bilateral upsample from trace resolution back to full resolution using full-res geometry.
[numthreads(8, 8, 1)]
void SSRUpsample(CSInput input)
{
    const uint2 full_pixel = input.DispatchThreadID.xy;
    const uint2 full_size = uint2((uint)_SSRScreenParams.z, (uint)_SSRScreenParams.w);
    if (full_size.x == 0u || full_size.y == 0u)
        return;
    if (any(full_pixel >= full_size))
        return;

    const bool half_res = _SSRParams.w > 0.5f;
    const uint2 trace_size = half_res ? ((full_size + uint2(1u, 1u)) >> 1u) : full_size;
    const float max_roughness = max(_SSRParams.x, 1e-4f);
    const SSRGeometry center_geometry = SSRLoadGeometry(full_pixel, full_size);
    const float2 uv = (float2(full_pixel) + float2(0.5f, 0.5f)) *
                      float2(1.0f / (float)full_size.x, 1.0f / (float)full_size.y);
    const float2 trace_coordinate = uv * float2(trace_size) - float2(0.5f, 0.5f);
    const int2 base = int2(floor(trace_coordinate));
    const float2 fraction = trace_coordinate - floor(trace_coordinate);
    const int2 trace_max = int2(trace_size) - int2(1, 1);

    if (!SSRIsReflectiveGeometry(center_geometry, max_roughness))
    {
        const int2 nearest = min(max(base + int2(fraction.x >= 0.5f ? 1 : 0, fraction.y >= 0.5f ? 1 : 0),
                                     int2(0, 0)), trace_max);
        _SSRResult[full_pixel] = _SSRSource.Load(int3(nearest, 0));
        return;
    }

    float4 accumulated = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight_sum = 0.0f;
    for (int j = 0; j < 2; ++j)
    {
        for (int i = 0; i < 2; ++i)
        {
            const int2 coordinate = min(max(base + int2(i, j), int2(0, 0)), trace_max);
            const float bilinear_weight = (i != 0 ? fraction.x : 1.0f - fraction.x) *
                                          (j != 0 ? fraction.y : 1.0f - fraction.y);
            if (bilinear_weight <= 1e-5f)
                continue;
            const uint2 sample_full_pixel = min(half_res
                                                   ? uint2(coordinate) * 2u + uint2(1u, 1u)
                                                   : uint2(coordinate),
                                               full_size - uint2(1u, 1u));
            const SSRGeometry sample_geometry = SSRLoadWeightGeometry(sample_full_pixel, full_size);
            const float weight = SSRBilateralWeight(center_geometry, sample_geometry, bilinear_weight);
            if (weight <= 1e-6f)
                continue;
            accumulated += _SSRSource.Load(int3(coordinate, 0)) * weight;
            weight_sum += weight;
        }
    }
    if (weight_sum <= 1e-6f)
    {
        const int2 nearest = min(max(base + int2(fraction.x >= 0.5f ? 1 : 0, fraction.y >= 0.5f ? 1 : 0),
                                     int2(0, 0)), trace_max);
        accumulated = _SSRSource.Load(int3(nearest, 0));
        weight_sum = 1.0f;
    }
    _SSRResult[full_pixel] = accumulated / weight_sum;
}

bool SSRHasGeometryDiscontinuity(uint2 pixel, uint2 full_size, SSRGeometry center)
{
    static const int2 kNeighborOffsets[4] = {
        int2(1, 0),
        int2(-1, 0),
        int2(0, 1),
        int2(0, -1),
    };
    const int2 coordinate = int2(pixel);
    const int2 maximum = int2(full_size) - int2(1, 1);
    const float plane_scale = max(center.linear_depth * 0.02f, 0.01f);
    for (int i = 0; i < 4; ++i)
    {
        const int2 neighbor_coordinate = min(max(coordinate + kNeighborOffsets[i], int2(0, 0)), maximum);
        if (all(neighbor_coordinate == coordinate))
            continue;
        const SSRGeometry neighbor = SSRLoadWeightGeometry(uint2(neighbor_coordinate), full_size);
        if (!neighbor.valid)
            return true;
        if (dot(center.normal, neighbor.normal) < 0.9f)
            return true;
        if (abs(center.roughness - neighbor.roughness) > 0.12f)
            return true;
        const float plane_distance = abs(dot(neighbor.world_pos - center.world_pos, center.normal));
        if (plane_distance > plane_scale)
            return true;
    }
    return false;
}

// Temporal accumulation in SceneLinear with surface motion vectors and 3x3 variance clipping.
[numthreads(8, 8, 1)]
void SSRTemporalAccum(CSInput input)
{
    const uint2 pixel = input.DispatchThreadID.xy;
    const uint2 full_size = uint2((uint)_SSRScreenParams.z, (uint)_SSRScreenParams.w);
    if (full_size.x == 0u || full_size.y == 0u)
        return;
    if (any(pixel >= full_size))
        return;

    const float4 current = _SSRSource.Load(int3(int2(pixel), 0));
    const float max_roughness = max(_SSRParams.x, 1e-4f);
    const SSRGeometry center = SSRLoadGeometry(pixel, full_size);
    if (!SSRIsReflectiveGeometry(center, max_roughness))
    {
        _SSRResult[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float history_weight = saturate(_SSRDenoiseParams.x);
    if (_SSRDenoiseParams.y < 0.5f || history_weight <= 1e-5f)
    {
        _SSRResult[pixel] = current;
        return;
    }

    const float2 uv = (float2(pixel) + float2(0.5f, 0.5f)) *
                      float2(1.0f / (float)full_size.x, 1.0f / (float)full_size.y);
    const float4 motion_sample = _MotionVectorTexture.Load(int3(int2(pixel), 0));
    if (!(abs(motion_sample.x) <= 1.0f) || !(abs(motion_sample.y) <= 1.0f))
    {
        _SSRResult[pixel] = current;
        return;
    }
    const float2 previous_uv = uv - motion_sample.xy + (_SSRJitter.xy - _SSRJitter.zw);
    if (!(previous_uv.x >= 0.0f && previous_uv.x <= 1.0f && previous_uv.y >= 0.0f && previous_uv.y <= 1.0f))
    {
        _SSRResult[pixel] = current;
        return;
    }
    if (SSRHasGeometryDiscontinuity(pixel, full_size, center))
    {
        _SSRResult[pixel] = current;
        return;
    }

    float4 first_moment = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 second_moment = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 minimum_color = float4(3.402823466e+38f, 3.402823466e+38f, 3.402823466e+38f, 3.402823466e+38f);
    float4 maximum_color = float4(-3.402823466e+38f, -3.402823466e+38f, -3.402823466e+38f, -3.402823466e+38f);
    const int2 coordinate = int2(pixel);
    const int2 maximum = int2(full_size) - int2(1, 1);
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int2 sample_coordinate = min(max(coordinate + int2(dx, dy), int2(0, 0)), maximum);
            const float4 sample_color = _SSRSource.Load(int3(sample_coordinate, 0));
            first_moment += sample_color;
            second_moment += sample_color * sample_color;
            minimum_color = min(minimum_color, sample_color);
            maximum_color = max(maximum_color, sample_color);
        }
    }
    const float inv_sample_count = 1.0f / 9.0f;
    const float4 mean = first_moment * inv_sample_count;
    const float4 variance = max(second_moment * inv_sample_count - mean * mean, float4(0.0f, 0.0f, 0.0f, 0.0f));
    const float4 sigma = sqrt(variance);
    // Spatially denoised 1-spp VNDF inputs have artificially tight 3x3 spatial variance while still boiling temporally.
    // Keep tight 1.25*sigma clamping for sharp mirrors to prevent parallax ghosting, and widen rapidly once VNDF activates (>= 0.08).
    const float ramp_end = max(min(max_roughness, 0.22f), SSR_SMOOTH_ROUGHNESS + 1e-4f);
    const float roughness_t = smoothstep(SSR_SMOOTH_ROUGHNESS, ramp_end, center.roughness);
    const float clip_scale = lerp(1.25f, 4.5f, roughness_t);
    const float4 sigma_floor = float4(abs(mean.rgb) * (0.25f * roughness_t), 0.25f * roughness_t);
    const float4 effective_sigma = max(sigma, sigma_floor);
    const float4 tight_min = max(minimum_color, mean - 1.25f * sigma);
    const float4 tight_max = min(maximum_color, mean + 1.25f * sigma);
    const float4 wide_min = max(float4(0.0f, 0.0f, 0.0f, 0.0f), mean - clip_scale * effective_sigma);
    const float4 wide_max = mean + clip_scale * effective_sigma;
    const float4 clip_min = lerp(tight_min, wide_min, roughness_t);
    const float4 clip_max = lerp(tight_max, wide_max, roughness_t);

    float4 history = SAMPLE_TEXTURE2D_LOD(_SSRHistory, g_LinearClampSampler, previous_uv, 0);
    history = clamp(history, clip_min, clip_max);
    float4 result = lerp(current, history, history_weight);
    result.a = saturate(result.a);
    _SSRResult[pixel] = result;
}
