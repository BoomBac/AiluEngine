//info begin
//pass begin::
//name: water_surface
//vert: WaterVSMain
//pixel: WaterPSMain
//Cull: None
//ZWrite: On
//Queue: Transparent
//Blend: Src,OneMinusSrc
//pass end::
//pass begin::
//name: water_underwater
//vert: WaterUnderwaterVSMain
//pixel: WaterUnderwaterPSMain
//Cull: None
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//Properties
//{
//  _WaterSizeAndGrid("WaterSizeAndGrid",Vector) = (20,20,64,0)
//  _WaterShallowColor("WaterShallowColor",Color) = (0.10,0.42,0.46,1)
//  _WaterDeepColor("WaterDeepColor",Color) = (0.015,0.08,0.14,1)
//  _WaterAbsorption("WaterAbsorption",Vector) = (0.42,0.14,0.08,0.035)
//  _WaterWaveParams("WaterWaveParams",Vector) = (0.06,0.85,1.0,1.0)
//  _WaterSurfaceParams("WaterSurfaceParams",Vector) = (0.06,0.55,0.45,0.12)
//  _WaterFoamParams("WaterFoamParams",Vector) = (0.45,0.65,0.0,0.0)
//  _WaterP2WaveAndCaustics("WaterP2WaveAndCaustics",Vector) = (0.32,0.45,0.65,1.1)
//  _WaterP2ReflectionAndSubmerge("WaterP2ReflectionAndSubmerge",Vector) = (0.85,28.0,0.35,0.0)
//}
//info end

#include "common.hlsli"
#include "lighting.hlsli"
#include "volumetric_fog_common.hlsli"

Texture2D _WaterSceneColor;
Texture2D _CameraDepthTexture;
Texture2D _WaterNormalMap;
Texture2D _WaterFoamMap;
Texture2D _WaterCausticsMap;

PerMaterialCBufferBegin
    float4x4 _WaterWorldMatrix;
    float4 _WaterSizeAndGrid;            // xy: size XZ, z: grid resolution, w: reserved
    float4 _WaterShallowColor;           // rgb: shallow tint
    float4 _WaterDeepColor;              // rgb: deep tint
    float4 _WaterAbsorption;             // xyz: RGB Beer-Lambert extinction, w: refraction strength
    float4 _WaterWaveParams;             // x: wave amplitude, y: wave frequency, z: wave speed, w: wind influence
    float4 _WaterSurfaceParams;          // x: roughness, y: normal strength, z: normal scale, w: edge fade depth
    float4 _WaterFoamParams;             // x: foam depth, y: foam intensity, z/w: reserved
    float4 _WaterP2WaveAndCaustics;      // x: wave steepness, y: sss intensity, z: caustics intensity, w: caustics scale
    float4 _WaterP2ReflectionAndSubmerge;// x: ssr intensity, y: ssr max distance, z: underwater fog density, w: surface world Y
PerMaterialCBufferEnd

struct WaterPSInput
{
    float4 position : SV_POSITION;
    float3 world_pos : TEXCOORD0;
    float2 rest_xz : TEXCOORD1;
    float2 grid_uv : TEXCOORD2;
    float wave_height_norm : TEXCOORD3;
};

struct WaterUnderwaterPSInput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

static const float2 kWaterQuadCorners[6] =
{
    float2(0.0f, 0.0f),
    float2(0.0f, 1.0f),
    float2(1.0f, 1.0f),
    float2(0.0f, 0.0f),
    float2(1.0f, 1.0f),
    float2(1.0f, 0.0f)
};

float2 GetWaterFlowDirection(out float flow_speed_scale)
{
    float wind_influence = saturate(_WaterWaveParams.w);
    float2 wind_dir = _WindDirectionAndSpeed.xz;
    float wind_len = length(wind_dir);
    float2 default_dir = normalize(float2(0.82f, 0.57f));
    if (wind_influence > 0.001f && wind_len > 1e-4f && _WindDirectionAndSpeed.w > 1e-4f)
    {
        float2 norm_wind = wind_dir / wind_len;
        flow_speed_scale = lerp(1.0f, clamp(_WindDirectionAndSpeed.w * 0.45f, 0.35f, 3.0f), wind_influence);
        return normalize(lerp(default_dir, norm_wind, wind_influence));
    }
    flow_speed_scale = 1.0f;
    return default_dir;
}

// 6-wave dispersion Gerstner displacement with exact analytical tangent/bitangent normal.
void EvaluateGerstnerWave(float2 rest_xz, float time_sec, float amplitude, float frequency,
                          float speed_scale, float steepness, float2 flow_dir,
                          out float3 displacement, out float3 wave_normal, out float crest_fold)
{
    displacement = float3(0.0f, 0.0f, 0.0f);
    wave_normal = float3(0.0f, 1.0f, 0.0f);
    crest_fold = 0.0f;
    if (amplitude <= 1e-5f)
    {
        return;
    }

    static const float kWaveRatio[6] = { 1.00f, 1.37f, 1.89f, 2.53f, 3.31f, 4.27f };
    static const float kWaveAmp[6] = { 0.34f, 0.24f, 0.17f, 0.12f, 0.08f, 0.05f };
    static const float kWavePhase[6] = { 0.0f, 1.13f, 2.47f, 3.91f, 5.03f, 0.71f };
    // Fan angles relative to flow_dir: { 0°, +14°, +30°, +46°, -20°, -38° }.
    static const float2 kWaveRot[6] = {
        float2(1.0000000f, 0.0000000f),
        float2(0.9702957f, 0.2419219f),
        float2(0.8660254f, 0.5000000f),
        float2(0.6946584f, 0.7193398f),
        float2(0.9396926f, -0.3420201f),
        float2(0.7880108f, -0.6156615f)
    };

    float clamped_steepness = clamp(steepness, 0.0f, 0.72f);
    float3 disp = float3(0.0f, 0.0f, 0.0f);
    float3 tangent = float3(1.0f, 0.0f, 0.0f);
    float3 bitangent = float3(0.0f, 0.0f, 1.0f);
    float fold = 0.0f;

    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        float2 rot = kWaveRot[i];
        float2 d = float2(flow_dir.x * rot.x - flow_dir.y * rot.y,
                          flow_dir.x * rot.y + flow_dir.y * rot.x);
        float k = max(frequency * kWaveRatio[i], 1e-4f);
        float a = amplitude * kWaveAmp[i];
        float omega = sqrt(9.81f * k) * speed_scale;
        float qa = min((clamped_steepness / 6.0f) / k, a * 1.5f);
        float qka = qa * k;

        float p = dot(rest_xz, d) * k - time_sec * omega + kWavePhase[i];
        float s = sin(p);
        float c = cos(p);

        disp.x += qa * d.x * c;
        disp.z += qa * d.y * c;
        disp.y += a * s;

        tangent.x -= qka * d.x * d.x * s;
        tangent.y += a * k * d.x * c;
        tangent.z -= qka * d.x * d.y * s;

        bitangent.x -= qka * d.x * d.y * s;
        bitangent.y += a * k * d.y * c;
        bitangent.z -= qka * d.y * d.y * s;

        fold += qka * s;
    }

    displacement = disp;
    wave_normal = normalize(cross(bitangent, tangent));
    crest_fold = saturate(fold);
}

float EvaluateWaterHeight(float2 rest_xz, float time_sec, float amplitude, float frequency,
                          float speed_scale, float steepness, float2 flow_dir)
{
    float3 displacement;
    float3 wave_normal;
    float crest_fold;
    EvaluateGerstnerWave(rest_xz, time_sec, amplitude, frequency, speed_scale, steepness, flow_dir,
                         displacement, wave_normal, crest_fold);
    return displacement.y;
}

float EvaluateWaterEdgeFade(float2 grid_uv)
{
    float2 edge = min(grid_uv, 1.0f - grid_uv);
    return smoothstep(0.0f, 0.02f, min(edge.x, edge.y));
}

// Three-layer scrolling tangent-space detail normal sampled from the standard art texture.
float2 EvaluateDetailNormalSlope(float2 world_xz, float time_sec, float2 flow_dir, float flow_speed_scale,
                                 float normal_freq_scale, float normal_strength, float cam_dist)
{
    float detail_freq_scale = clamp(normal_freq_scale / 0.45f, 0.25f, 2.0f);
    float flow_time = time_sec * max(_WaterWaveParams.z * flow_speed_scale, 0.0f);

    // Layer 0: mid-scale swell ~2.8m tile, slow scroll along flow.
    float2 uv0 = (world_xz - flow_dir * (flow_time * 0.15f)) * (detail_freq_scale / 2.8f);
    float3 n0 = UnpackTangentNormal(_WaterNormalMap.Sample(g_LinearWrapSampler, uv0).rg, 1.0f);
    float2 slope0 = n0.xy / max(n0.z, 0.25f);

    // Layer 1: small wind ripples ~1.05m tile, rotated +28 deg, medium scroll, lightly warped by layer 0.
    const float c1 = 0.8829476f;
    const float s1 = 0.4694716f;
    float2 p1 = float2(c1 * world_xz.x - s1 * world_xz.y, s1 * world_xz.x + c1 * world_xz.y);
    float2 flow1 = float2(c1 * flow_dir.x - s1 * flow_dir.y, s1 * flow_dir.x + c1 * flow_dir.y);
    float2 uv1 = (p1 - flow1 * (flow_time * 0.24f)) * (detail_freq_scale / 1.05f);
    uv1 += n0.xy * 0.07f;
    float3 n1 = UnpackTangentNormal(_WaterNormalMap.Sample(g_LinearWrapSampler, uv1).rg, 1.0f);
    float2 slope1 = n1.xy / max(n1.z, 0.25f);
    slope1 = float2(c1 * slope1.x + s1 * slope1.y, -s1 * slope1.x + c1 * slope1.y);

    // Layer 2: high-frequency capillary detail ~0.35m tile, rotated -37 deg, faster scroll, distance faded.
    const float c2 = 0.7986355f;
    const float s2 = -0.6018150f;
    float2 p2 = float2(c2 * world_xz.x - s2 * world_xz.y, s2 * world_xz.x + c2 * world_xz.y);
    float2 flow2 = float2(c2 * flow_dir.x - s2 * flow_dir.y, s2 * flow_dir.x + c2 * flow_dir.y);
    float2 uv2 = (p2 - flow2 * (flow_time * 0.36f)) * (detail_freq_scale / 0.35f);
    float3 n2 = UnpackTangentNormal(_WaterNormalMap.Sample(g_LinearWrapSampler, uv2).rg, 1.0f);
    float2 slope2 = n2.xy / max(n2.z, 0.25f);
    slope2 = float2(c2 * slope2.x + s2 * slope2.y, -s2 * slope2.x + c2 * slope2.y);

    float near_fade = saturate(1.0f - cam_dist / 45.0f);
    return (slope0 * 0.55f + slope1 * 0.35f + slope2 * (0.22f * near_fade)) * normal_strength;
}

// Two-layer scrolling caustic network projected onto the refracted floor.
float3 EvaluateWaterCaustics(float3 floor_pos, float3 sun_dir, float time_sec, float2 flow_dir,
                             float caustics_scale, float vertical_depth)
{
    float sun_elev = max(sun_dir.y, 0.25f);
    float2 proj_xz = floor_pos.xz - sun_dir.xz * (vertical_depth / sun_elev);
    float2 base_uv = proj_xz * caustics_scale;
    float2 flow_scroll = flow_dir * (time_sec * 0.035f);

    // Layer 0: slow drift along flow.
    float2 uv0 = base_uv - flow_scroll;
    // Layer 1: rotated ~23 deg, different tile scale and opposing drift.
    const float c = 0.9205049f;
    const float s = 0.3907311f;
    float2 uv1 = float2(c * base_uv.x - s * base_uv.y, s * base_uv.x + c * base_uv.y) * 1.37f
               + flow_scroll * 0.6f + float2(0.37f, 0.61f);

    // Only the second layer gets a tiny shallow-water chromatic dispersion offset.
    float dispersion = 0.006f * saturate(1.0f - vertical_depth * 0.25f);
    float layer0 = _WaterCausticsMap.Sample(g_LinearWrapSampler, uv0).r;
    float3 layer1;
    layer1.r = _WaterCausticsMap.Sample(g_LinearWrapSampler, uv1 + float2(dispersion, 0.0f)).r;
    layer1.g = _WaterCausticsMap.Sample(g_LinearWrapSampler, uv1).g;
    layer1.b = _WaterCausticsMap.Sample(g_LinearWrapSampler, uv1 - float2(dispersion, 0.0f)).b;

    return layer0.xxx * layer1 * 2.5f;
}

float3 ReconstructWorldPosFromDepth(float2 screen_uv, float device_depth)
{
    float2 ndc_xy = float2(screen_uv.x * 2.0f - 1.0f, (1.0f - screen_uv.y) * 2.0f - 1.0f);
    float4 clip_pos = float4(ndc_xy, device_depth, 1.0f);
    float4 world_pos = mul(_MatrixIVP, clip_pos);
    return world_pos.xyz / max(abs(world_pos.w), 1e-6f);
}

// Screen-space reflection raymarch against _CameraDepthTexture with binary refinement.
// Returns RGB linear HDR color and confidence weight in A.
float4 TraceWaterSSR(float3 world_pos, float3 refl_dir, float2 pixel_pos, float max_dist, float roughness, float pre_exposure)
{
    float rough_fade = 1.0f - saturate((roughness - 0.04f) * 3.2f);
    if (rough_fade <= 0.01f || max_dist <= 0.5f)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }

    // Interleaved gradient noise jitter per pixel to hide step banding.
    float jitter = frac(52.9829189f * frac(dot(pixel_pos, float2(0.06711056f, 0.00583715f))));

    const int kSteps = 24;
    float3 ray_origin = world_pos + float3(0.0f, 0.05f, 0.0f);
    float prev_t = 0.0f;
    float hit_t = -1.0f;
    float2 hit_uv = float2(0.0f, 0.0f);

    [loop]
    for (int i = 0; i < kSteps; ++i)
    {
        // Quadratic step progression: finer near the water surface, wider at distance.
        float frac_t = ((float)i + 0.35f + 0.65f * jitter) / (float)kSteps;
        float cur_t = max_dist * frac_t * frac_t;
        float3 sample_pos = ray_origin + refl_dir * cur_t;

        float4 clip_pos = mul(_MatrixVP, float4(sample_pos, 1.0f));
        if (clip_pos.w <= 1e-4f)
        {
            break;
        }
        float3 ndc = clip_pos.xyz / clip_pos.w;
        float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        if (uv.x <= 0.001f || uv.x >= 0.999f || uv.y <= 0.001f || uv.y >= 0.999f)
        {
            break;
        }

        float ray_depth = LinearEyeDepth(ndc.z, _ProjectionParams.y, _ProjectionParams.z);
        float raw_scene_d = _CameraDepthTexture.SampleLevel(g_PointClampSampler, uv, 0).r;
        float scene_depth = LinearEyeDepth(raw_scene_d, _ProjectionParams.y, _ProjectionParams.z);

        // Skip far sky pixels (handled cleanly by IBL cubemap fallback).
        if (raw_scene_d != kZFar)
        {
            float depth_diff = ray_depth - scene_depth;
            float step_len = max(cur_t - prev_t, 0.15f);
            float thickness = 0.25f + step_len * 0.75f;
            if (depth_diff > 0.02f && depth_diff < thickness)
            {
                // Binary search refinement between prev_t and cur_t.
                float lo = prev_t;
                float hi = cur_t;
                hit_uv = uv;
                [unroll]
                for (int b = 0; b < 4; ++b)
                {
                    float mid = 0.5f * (lo + hi);
                    float3 mid_pos = ray_origin + refl_dir * mid;
                    float4 mid_clip = mul(_MatrixVP, float4(mid_pos, 1.0f));
                    if (mid_clip.w <= 1e-4f)
                    {
                        break;
                    }
                    float3 mid_ndc = mid_clip.xyz / mid_clip.w;
                    float2 mid_uv = float2(mid_ndc.x * 0.5f + 0.5f, 0.5f - mid_ndc.y * 0.5f);
                    if (any(mid_uv <= 0.001f) || any(mid_uv >= 0.999f))
                    {
                        break;
                    }
                    float mid_ray_d = LinearEyeDepth(mid_ndc.z, _ProjectionParams.y, _ProjectionParams.z);
                    float mid_raw_d = _CameraDepthTexture.SampleLevel(g_PointClampSampler, mid_uv, 0).r;
                    if (mid_raw_d == kZFar)
                    {
                        lo = mid;
                        continue;
                    }
                    float mid_scene_d = LinearEyeDepth(mid_raw_d, _ProjectionParams.y, _ProjectionParams.z);
                    if (mid_ray_d > mid_scene_d)
                    {
                        hi = mid;
                        hit_uv = mid_uv;
                    }
                    else
                    {
                        lo = mid;
                    }
                }
                hit_t = hi;
                break;
            }
        }
        prev_t = cur_t;
    }

    if (hit_t < 0.0f)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }

    float3 ssr_preexposed = _WaterSceneColor.SampleLevel(g_LinearClampSampler, hit_uv, 0).rgb;
    float3 ssr_linear = ssr_preexposed / max(pre_exposure, 1e-6f);

    float2 edge_dist = min(hit_uv, 1.0f - hit_uv);
    float edge_fade = saturate(min(edge_dist.x, edge_dist.y) * 9.0f);
    float dist_fade = 1.0f - smoothstep(max_dist * 0.65f, max_dist, hit_t);
    float confidence = edge_fade * dist_fade * rough_fade;
    return float4(ssr_linear, confidence);
}

WaterPSInput WaterVSMain(uint vertex_id : SV_VertexID)
{
    WaterPSInput output = (WaterPSInput)0;
    uint grid_res = max((uint)_WaterSizeAndGrid.z, 1u);
    uint cell_index = vertex_id / 6u;
    uint corner_index = vertex_id % 6u;
    uint cell_x = cell_index % grid_res;
    uint cell_z = cell_index / grid_res;

    float2 uv = (float2(cell_x, cell_z) + kWaterQuadCorners[corner_index]) / (float)grid_res;
    float2 local_xz = (uv - 0.5f) * _WaterSizeAndGrid.xy;

    float3 rest_world = mul(_WaterWorldMatrix, float4(local_xz.x, 0.0f, local_xz.y, 1.0f)).xyz;

    float flow_speed_scale = 1.0f;
    float2 flow_dir = GetWaterFlowDirection(flow_speed_scale);
    float edge_fade = EvaluateWaterEdgeFade(uv);
    float wave_amplitude = _WaterWaveParams.x * edge_fade;
    float3 disp = float3(0.0f, 0.0f, 0.0f);
    float3 wave_normal = float3(0.0f, 1.0f, 0.0f);
    float crest_fold = 0.0f;
    EvaluateGerstnerWave(rest_world.xz, _Time.y, wave_amplitude, _WaterWaveParams.y,
                         _WaterWaveParams.z * flow_speed_scale, _WaterP2WaveAndCaustics.x,
                         flow_dir, disp, wave_normal, crest_fold);

    float3 world_pos = rest_world + disp;
    output.world_pos = world_pos;
    output.rest_xz = rest_world.xz;
    output.grid_uv = uv;
    output.wave_height_norm = wave_amplitude > 1e-4f ? clamp(disp.y / wave_amplitude, -1.0f, 1.0f) : 0.0f;
    output.position = mul(_MatrixVP, float4(world_pos, 1.0f));
    return output;
}

float4 WaterPSMain(WaterPSInput input, bool is_front_face : SV_IsFrontFace) : SV_TARGET
{
    float2 screen_uv = saturate(input.position.xy * _ScreenParams.xy);
    float3 cam_pos = GetCameraPositionWS();
    float3 to_cam = cam_pos - input.world_pos;
    float cam_dist = max(length(to_cam), 1e-4f);
    float3 view_dir = to_cam / cam_dist;
    bool is_underwater_view = !is_front_face;

    float flow_speed_scale = 1.0f;
    float2 flow_dir = GetWaterFlowDirection(flow_speed_scale);

    float edge_fade = EvaluateWaterEdgeFade(input.grid_uv);
    float wave_amplitude = _WaterWaveParams.x * edge_fade;

    // Evaluate analytical Gerstner wave normal per-pixel (zero facet seams).
    float3 unused_disp = float3(0.0f, 0.0f, 0.0f);
    float3 wave_normal = float3(0.0f, 1.0f, 0.0f);
    float crest_fold = 0.0f;
    EvaluateGerstnerWave(input.rest_xz, _Time.y, wave_amplitude, _WaterWaveParams.y,
                         _WaterWaveParams.z * flow_speed_scale, _WaterP2WaveAndCaustics.x,
                         flow_dir, unused_disp, wave_normal, crest_fold);

    // Reconstruct underwater floor depth from opaque scene depth.
    float raw_scene_depth = _CameraDepthTexture.SampleLevel(g_PointClampSampler, screen_uv, 0).r;
    float3 floor_world_pos = ReconstructWorldPosFromDepth(screen_uv, raw_scene_depth);
    float water_view_depth = LinearEyeDepth(input.position.z, _ProjectionParams.y, _ProjectionParams.z);
    float scene_view_depth = LinearEyeDepth(raw_scene_depth, _ProjectionParams.y, _ProjectionParams.z);
    float optical_depth = max(scene_view_depth - water_view_depth, 0.0f);
    float vertical_depth = max(input.world_pos.y - floor_world_pos.y, 0.0f);

    // Three-layer scrolling detail normal from the standard art normal map; calm ripples in very shallow water.
    float shallow_ripple_damp = lerp(0.35f, 1.0f, saturate(vertical_depth / 0.15f));
    float2 detail_slope = EvaluateDetailNormalSlope(input.world_pos.xz, _Time.y, flow_dir, flow_speed_scale,
                                                    _WaterSurfaceParams.z, _WaterSurfaceParams.y, cam_dist);
    detail_slope *= shallow_ripple_damp;

    // Blend analytical Gerstner wave normal with capillary detail slopes.
    float2 base_slope = -wave_normal.xz / max(wave_normal.y, 0.15f);
    float2 total_slope = base_slope + detail_slope;
    float3 world_normal = normalize(float3(-total_slope.x, 1.0f, -total_slope.y));
    if (is_underwater_view)
    {
        world_normal = -world_normal;
    }

    // Specular AA: convert screen-space normal variance into additional GGX roughness.
    float3 dndx = ddx(world_normal);
    float3 dndy = ddy(world_normal);
    float normal_variance = max(dot(dndx, dndx), dot(dndy, dndy));
    float kernel_roughness2 = min(2.0f * normal_variance, 0.25f);
    float base_roughness = clamp(_WaterSurfaceParams.x, 0.02f, 0.95f);
    float effective_roughness = max(0.035f, sqrt(saturate(base_roughness * base_roughness + kernel_roughness2)));

    float ndotv = max(dot(world_normal, view_dir), 0.001f);

    // View-space refraction offset stays consistent with camera rotation.
    float3 normal_delta_ws = world_normal - float3(0.0f, 1.0f, 0.0f);
    float3 normal_delta_vs = mul((float3x3)_MatrixV, normal_delta_ws);
    float aspect = max(_ScreenParams.z * _ScreenParams.y, 1e-3f); // width / height
    float2 refract_dir_uv = float2(normal_delta_vs.x / aspect, -normal_delta_vs.y);
    float refract_scale = _WaterAbsorption.w * saturate(optical_depth * 1.8f) / (1.0f + cam_dist * 0.05f);
    float2 refract_offset = refract_dir_uv * refract_scale;
    float2 texel = _ScreenParams.xy;
    float2 candidate_uv = clamp(screen_uv + refract_offset, texel * 1.5f, 1.0f - texel * 1.5f);

    // Soft foreground-occlusion guard: reject offsets that cross in front of the water surface.
    float cand_raw_d = _CameraDepthTexture.SampleLevel(g_PointClampSampler, candidate_uv, 0).r;
    float cand_view_d = LinearEyeDepth(cand_raw_d, _ProjectionParams.y, _ProjectionParams.z);
    float2 half_uv = clamp(screen_uv + refract_offset * 0.5f, texel * 1.5f, 1.0f - texel * 1.5f);
    float half_raw_d = _CameraDepthTexture.SampleLevel(g_PointClampSampler, half_uv, 0).r;
    float half_view_d = LinearEyeDepth(half_raw_d, _ProjectionParams.y, _ProjectionParams.z);
    float valid_full = step(water_view_depth + 0.02f, cand_view_d);
    float valid_half = step(water_view_depth + 0.02f, half_view_d);
    float refract_valid = valid_full * valid_half * saturate((cand_view_d - water_view_depth) * 4.0f);

    float2 refract_uv = lerp(screen_uv, candidate_uv, refract_valid);
    float refract_raw_depth = _CameraDepthTexture.SampleLevel(g_PointClampSampler, refract_uv, 0).r;
    float refract_view_depth = LinearEyeDepth(refract_raw_depth, _ProjectionParams.y, _ProjectionParams.z);
    if (refract_view_depth < water_view_depth)
    {
        refract_uv = screen_uv;
        refract_raw_depth = raw_scene_depth;
        refract_view_depth = scene_view_depth;
    }
    float refracted_optical_depth = max(refract_view_depth - water_view_depth, 0.0f);
    float3 refracted_floor_pos = ReconstructWorldPosFromDepth(refract_uv, refract_raw_depth);
    float refracted_vertical_depth = max(input.world_pos.y - refracted_floor_pos.y, 0.0f);

    // _WaterSceneColor is already in the pre-exposed HDR domain and already fogged.
    float pre_exposure = GetPreExposure();
    float3 bg_preexposed = _WaterSceneColor.SampleLevel(g_LinearClampSampler, refract_uv, 0).rgb;
    float3 bg_linear = bg_preexposed / max(pre_exposure, 1e-6f);

    // Lighting setup (IBL + directional sun + soft CSM shadow).
    float environment_scale = ((_RenderFeatureFlags & kRenderFeatureEnvironmentIbl) != 0u && g_EnvironmentIntensity > 0.0f)
                                ? g_EnvironmentIntensity : 0.0f;
    float3 sky_irradiance = float3(0.25f, 0.35f, 0.45f);
    if (environment_scale > 0.0f)
    {
        sky_irradiance = RadianceTex.SampleLevel(g_LinearClampSampler, RotateEnvironmentDirection(float3(0.0f, 1.0f, 0.0f)), 0).rgb * environment_scale;
    }
    float3 direct_sun_color = 0.0f.xxx;
    float3 direct_sun_dir = float3(0.0f, 1.0f, 0.0f);
    float sun_shadow = 1.0f;
    if (GetGlobalDirectionalLightCount() > 0u)
    {
        LightData sun = GetDirectionalLight(0u);
        direct_sun_color = sun.light_color;
        direct_sun_dir = normalize(sun.light_dir);
        if (_DirectionalLights[0]._shadowmap_index != -1)
        {
            float sun_nl = saturate(dot(world_normal, direct_sun_dir));
            float3 shadow_bias_pos = input.world_pos + world_normal * 0.05f;
            sun_shadow = ApplyCascadeShadow(sun_nl, cam_pos, shadow_bias_pos,
                                            _DirectionalLights[0]._ShadowDistance,
                                            _DirectionalLights[0]._constant_bias,
                                            _DirectionalLights[0]._slope_bias,
                                            _DirectionalLights[0]._LightParam0);
        }
    }

    // Underwater underside rendering: Snell's Window + Total Internal Reflection (TIR).
    if (is_underwater_view)
    {
        float tir = smoothstep(0.72f, 0.50f, ndotv);
        float3 under_ambient = _WaterDeepColor.rgb * (sky_irradiance * INV_PI + direct_sun_color * (saturate(direct_sun_dir.y) * 0.25f * INV_PI));
        float3 snell_color = lerp(bg_linear * float3(0.85f, 0.95f, 1.0f), under_ambient * 1.4f, tir);
        return float4(snell_color * pre_exposure, 1.0f);
    }

    // Remove air fog baked into the refracted background at floor depth; final fog is applied once below.
    if (_volumetric_fog_enabled > 0.5f)
    {
        float4 fog_floor = SampleVolumetricFog(refract_uv, refract_view_depth);
        bg_linear = max((bg_linear - fog_floor.rgb) / max(fog_floor.a, 0.05f), 0.0f);
    }

    // Underwater caustics projected onto the refracted floor before Beer-Lambert absorption.
    float3 floor_dx = ddx(refracted_floor_pos);
    float3 floor_dy = ddy(refracted_floor_pos);
    float3 floor_normal_raw = cross(floor_dy, floor_dx);
    float floor_normal_len2 = dot(floor_normal_raw, floor_normal_raw);
    float3 floor_normal = floor_normal_len2 > 1e-12f
                        ? floor_normal_raw * rsqrt(floor_normal_len2)
                        : float3(0.0f, 1.0f, 0.0f);
    if (dot(floor_normal, view_dir) < 0.0f)
    {
        floor_normal = -floor_normal;
    }
    if (_WaterP2WaveAndCaustics.z > 1e-4f && refract_view_depth < _ProjectionParams.z * 0.95f)
    {
        float floor_ndotl = saturate(dot(floor_normal, direct_sun_dir));
        float floor_up = saturate(floor_normal.y * 2.0f);
        float caustic_shadow = sun_shadow;
        if (GetGlobalDirectionalLightCount() > 0u && _DirectionalLights[0]._shadowmap_index != -1 &&
            refracted_vertical_depth > 0.3f)
        {
            caustic_shadow = ApplyCascadeShadow(floor_ndotl, cam_pos, refracted_floor_pos + floor_normal * 0.05f,
                                                _DirectionalLights[0]._ShadowDistance,
                                                _DirectionalLights[0]._constant_bias,
                                                _DirectionalLights[0]._slope_bias,
                                                _DirectionalLights[0]._LightParam0);
        }
        float depth_env = smoothstep(0.0f, 0.08f, refracted_vertical_depth)
                        * lerp(0.55f, 1.0f, saturate(refracted_vertical_depth / 0.20f))
                        * exp(-refracted_vertical_depth * 0.45f);
        float3 caustics = EvaluateWaterCaustics(refracted_floor_pos, direct_sun_dir, _Time.y * _WaterWaveParams.z,
                                                flow_dir, _WaterP2WaveAndCaustics.w, refracted_vertical_depth);
        float3 floor_albedo_guard = lerp(0.25f.xxx, saturate(bg_linear * 2.5f), 0.75f);
        bg_linear += caustics * floor_albedo_guard * direct_sun_color
                     * (_WaterP2WaveAndCaustics.z * depth_env * floor_ndotl * floor_up * caustic_shadow * 0.32f);
    }

    // Beer-Lambert spectral absorption (transmission) decoupled from volumetric in-scattering.
    float3 absorption = max(_WaterAbsorption.xyz, 0.001f.xxx);
    float3 transmittance = exp(-refracted_optical_depth * absorption);
    float depth_blend = 1.0f - exp(-refracted_vertical_depth * 0.65f);
    float3 water_body_color = lerp(_WaterShallowColor.rgb, _WaterDeepColor.rgb, saturate(depth_blend));

    // Volume in-scattering uses macro wave normal + sun elevation rather than high-frequency ripple Lambert.
    float macro_ndotl = saturate(dot(wave_normal, direct_sun_dir) * 0.5f + 0.5f);
    float sun_penetration = saturate(direct_sun_dir.y * 1.6f + 0.15f) * lerp(0.75f, 1.0f, macro_ndotl);
    float scatter_shadow = lerp(0.28f, 1.0f, sun_shadow);
    float3 scatter_lighting = sky_irradiance * INV_PI + direct_sun_color * (sun_penetration * scatter_shadow * INV_PI);
    float3 scatter_linear = water_body_color * scatter_lighting;
    float scatter_ext = dot(absorption, float3(0.20f, 0.50f, 0.30f));
    float scatter_opacity = 1.0f - exp(-refracted_optical_depth * max(scatter_ext, 0.05f));
    float3 underwater_radiance = bg_linear * transmittance + scatter_linear * scatter_opacity;

    // P2 View-dependent Subsurface Scattering (SSS) on backlit wave crests.
    if (_WaterP2WaveAndCaustics.y > 1e-4f && GetGlobalDirectionalLightCount() > 0u)
    {
        float3 sss_light_dir = normalize(direct_sun_dir + wave_normal * 0.45f);
        float sss_vdotl = pow(saturate(dot(view_dir, -sss_light_dir)), 4.0f);
        float crest_factor = saturate(input.wave_height_norm * 0.5f + 0.5f);
        float grazing_boost = 0.4f + 0.6f * (1.0f - ndotv);
        float depth_gate = saturate(refracted_vertical_depth * 2.0f);
        float3 sss_color = _WaterShallowColor.rgb * direct_sun_color *
                           (sss_vdotl * crest_factor * grazing_boost * sun_shadow *
                            _WaterP2WaveAndCaustics.y * 0.85f * depth_gate);
        underwater_radiance += sss_color;
    }

    // Reflection: IBL prefiltered environment + screen-space reflection + GGX direct sun specular.
    float3 refl_dir = reflect(-view_dir, world_normal);
    float3 env_refl_dir = normalize(float3(refl_dir.x, max(refl_dir.y, 0.02f), refl_dir.z));
    float env_mip = effective_roughness * (float)(PREFILTER_CUBEMAP_NUM - 1);
    float3 env_refl = 0.0f.xxx;
    if ((_RenderFeatureFlags & kRenderFeatureEnvironmentIbl) != 0u && g_EnvironmentIntensity > 0.0f)
    {
        env_refl = PrefilterEnvTex.SampleLevel(g_AnisotropicClampSampler,
                                               RotateEnvironmentDirection(env_refl_dir), env_mip).rgb * g_EnvironmentIntensity;
    }

    float2 brdf_lut = IBLLut.SampleLevel(g_LinearClampSampler, float2(ndotv, effective_roughness), 0.0f).xy;
    float env_fresnel = saturate(0.02f * brdf_lut.x + brdf_lut.y);

    if (_WaterP2ReflectionAndSubmerge.x > 1e-4f && refl_dir.y > -0.15f)
    {
        float4 ssr = TraceWaterSSR(input.world_pos, normalize(refl_dir), input.position.xy,
                                   _WaterP2ReflectionAndSubmerge.y, effective_roughness, pre_exposure);
        float ssr_backward_fade = saturate(dot(normalize(refl_dir), -view_dir) * 4.0f);
        env_refl = lerp(env_refl, ssr.rgb, saturate(ssr.a * _WaterP2ReflectionAndSubmerge.x * ssr_backward_fade));
    }

    float sun_ndotl = saturate(dot(world_normal, direct_sun_dir));
    float3 direct_spec = 0.0f.xxx;
    if (GetGlobalDirectionalLightCount() > 0u && sun_ndotl > 0.0f)
    {
        float3 half_vec = normalize(view_dir + direct_sun_dir);
        float ndoth = saturate(dot(world_normal, half_vec));
        float vdoth = saturate(dot(view_dir, half_vec));
        float linear_roughness = effective_roughness * effective_roughness;
        float a2 = max(linear_roughness * linear_roughness, 1e-5f);
        float D = D_GGX(a2, ndoth);
        float V = V_SmithGGXCorrelated(ndotv, sun_ndotl, linear_roughness);
        float F = 0.02f + 0.98f * pow(1.0f - vdoth, 5.0f);
        direct_spec = direct_sun_color * sun_shadow * (D * V * F * sun_ndotl);
    }

    // Shoreline foam, contact bubbles and wind-driven whitecaps from the standard foam mask.
    float foam_factor = 0.0f;
    if (_WaterFoamParams.y > 1e-4f)
    {
        float2 foam_uv = input.world_pos.xz - flow_dir * (_Time.y * _WaterWaveParams.z * 0.22f);
        float breakup = _WaterFoamMap.Sample(g_LinearWrapSampler, foam_uv * 0.27f).r;
        float lace_foam = _WaterFoamMap.Sample(g_LinearWrapSampler, foam_uv * 1.65f).r;
        float foam_depth = max(_WaterFoamParams.x, 1e-4f);
        float distorted_depth = vertical_depth + (breakup - 0.5f) * foam_depth * 0.45f;
        float shore_mask = 1.0f - saturate(distorted_depth / foam_depth);
        float surge = 0.5f + 0.5f * sin(distorted_depth * 15.0f - _Time.y * _WaterWaveParams.z * 3.0f + breakup * 4.0f);
        float threshold = lerp(0.80f, 0.16f, shore_mask) - 0.16f * pow(surge, 4.0f) * shore_mask;
        float shore_foam = smoothstep(threshold, threshold + 0.18f, lace_foam * (0.55f + 0.45f * breakup));
        shore_foam *= shore_mask;

        // Thin contact line keeps the water hugging stones/banks at very shallow depth.
        float contact_line = (1.0f - smoothstep(0.0f, 0.06f, vertical_depth)) * (0.55f + 0.45f * lace_foam);
        float contact_foam = saturate(contact_line * 0.85f);

        // Whitecaps only on steep, high crests under sufficiently strong wind.
        float wind_drive = saturate((_WindDirectionAndSpeed.w - 1.5f) / 6.5f);
        float amp_drive = saturate((_WaterWaveParams.x - 0.04f) / 0.18f);
        float crest_fold_norm = saturate(crest_fold / max(_WaterP2WaveAndCaustics.x, 0.05f));
        float whitecap_drive = wind_drive * amp_drive;
        float whitecap = smoothstep(0.42f, 0.80f, crest_fold_norm)
                       * saturate(input.wave_height_norm) * whitecap_drive;
        float lace_bubbles = smoothstep(0.30f, 0.75f, lace_foam * (0.55f + 0.45f * breakup));
        float whitecap_foam = whitecap * lace_bubbles;

        foam_factor = saturate(max(max(shore_foam, contact_foam), whitecap_foam)) * saturate(_WaterFoamParams.y);
    }

    // Combine underwater radiance, Fresnel-weighted reflection/specular and foam.
    float3 final_linear = underwater_radiance * (1.0f - env_fresnel)
                        + env_refl * env_fresnel
                        + direct_spec;
    if (foam_factor > 1e-4f)
    {
        const float foam_roughness = 0.85f;
        float3 foam_lighting = sky_irradiance * INV_PI
                             + direct_sun_color * (sun_ndotl * sun_shadow * INV_PI);
        float3 foam_env_spec = 0.0f.xxx;
        if ((_RenderFeatureFlags & kRenderFeatureEnvironmentIbl) != 0u && g_EnvironmentIntensity > 0.0f)
        {
            float foam_mip = foam_roughness * (float)(PREFILTER_CUBEMAP_NUM - 1);
            foam_env_spec = PrefilterEnvTex.SampleLevel(g_AnisotropicClampSampler,
                                                        RotateEnvironmentDirection(env_refl_dir), foam_mip).rgb
                            * g_EnvironmentIntensity;
        }
        float2 foam_lut = IBLLut.SampleLevel(g_LinearClampSampler, float2(ndotv, foam_roughness), 0.0f).xy;
        float foam_fresnel = saturate(0.02f * foam_lut.x + foam_lut.y);
        float3 foam_color = float3(0.90f, 0.94f, 0.97f) * foam_lighting + foam_env_spec * foam_fresnel;
        final_linear = lerp(final_linear, foam_color, foam_factor);
    }

    // Apply volumetric fog once for the whole water-surface result at water depth.
    float4 fog_water = SampleVolumetricFog(screen_uv, water_view_depth);
    final_linear = final_linear * saturate(fog_water.a) + fog_water.rgb;

    // Soft shoreline alpha feathering uses the smaller of optical path and vertical depth.
    float edge_depth = min(optical_depth, vertical_depth * 1.6f);
    float edge_alpha = _WaterSurfaceParams.w > 1e-4f
                     ? smoothstep(0.0f, _WaterSurfaceParams.w, edge_depth)
                     : 1.0f;

    return float4(final_linear * pre_exposure, edge_alpha);
}

// Pass 1: Fullscreen underwater view fog and Beer-Lambert absorption when camera is submerged.
WaterUnderwaterPSInput WaterUnderwaterVSMain(uint vertex_id : SV_VertexID)
{
    WaterUnderwaterPSInput output = (WaterUnderwaterPSInput)0;
    float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);
    output.position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    output.uv = uv;
    return output;
}

float4 WaterUnderwaterPSMain(WaterUnderwaterPSInput input) : SV_TARGET
{
    float2 uv = saturate(input.uv);
    float pre_exposure = GetPreExposure();
    float3 scene_linear = _WaterSceneColor.SampleLevel(g_LinearClampSampler, uv, 0).rgb / max(pre_exposure, 1e-6f);

    float raw_depth = _CameraDepthTexture.SampleLevel(g_PointClampSampler, uv, 0).r;
    float3 cam_pos = GetCameraPositionWS();
    float3 world_pos = ReconstructWorldPosFromDepth(uv, raw_depth);
    float3 cam_to_pixel = world_pos - cam_pos;
    float pixel_dist = length(cam_to_pixel);
    float3 view_ray = cam_to_pixel / max(pixel_dist, 1e-4f);

    float water_y = _WaterP2ReflectionAndSubmerge.w;
    float fog_density = _WaterP2ReflectionAndSubmerge.z;

    float flow_speed_scale = 1.0f;
    float2 flow_dir = GetWaterFlowDirection(flow_speed_scale);

    // Per-pixel local wave height at the ray/water-plane crossing (camera XZ when the ray has no forward hit).
    float t_plane = 0.0f;
    bool has_plane_crossing = abs(view_ray.y) > 1e-4f;
    if (has_plane_crossing)
    {
        t_plane = (water_y - cam_pos.y) / view_ray.y;
    }
    float2 wave_xz = (has_plane_crossing && t_plane > 0.0f) ? (cam_pos.xz + view_ray.xz * t_plane) : cam_pos.xz;
    float surface_y = water_y + EvaluateWaterHeight(wave_xz, _Time.y, _WaterWaveParams.x, _WaterWaveParams.y,
                                                    _WaterWaveParams.z * flow_speed_scale, _WaterP2WaveAndCaustics.x, flow_dir);

    float underwater_dist = 0.0f;
    if (cam_pos.y >= surface_y)
    {
        // Camera sits above the local wave surface (may still trigger this pass inside the wave-crest margin).
        if (view_ray.y >= -1e-4f)
        {
            return float4(scene_linear * pre_exposure, 1.0f);
        }
        float t_enter = (surface_y - cam_pos.y) / min(view_ray.y, -1e-4f);
        if (t_enter >= pixel_dist)
        {
            return float4(scene_linear * pre_exposure, 1.0f);
        }
        underwater_dist = pixel_dist - max(t_enter, 0.0f);
    }
    else
    {
        // Camera is truly below the local wave surface: cap the underwater path at the surface exit (Snell window).
        underwater_dist = pixel_dist;
        if (view_ray.y > 1e-4f)
        {
            float t_exit = (surface_y - cam_pos.y) / view_ray.y;
            if (t_exit > 0.0f)
            {
                underwater_dist = min(underwater_dist, t_exit);
            }
        }
    }
    underwater_dist = clamp(underwater_dist, 0.0f, 80.0f);
    if (underwater_dist <= 1e-4f)
    {
        return float4(scene_linear * pre_exposure, 1.0f);
    }

    float3 absorption = max(_WaterAbsorption.xyz, 0.02f.xxx) * max(fog_density, 1e-4f);
    float3 transmittance = exp(-underwater_dist * absorption);

    float submerge_depth = max(surface_y - cam_pos.y, 0.0f);
    float3 sky_irradiance = float3(0.18f, 0.30f, 0.38f);
    if ((_RenderFeatureFlags & kRenderFeatureEnvironmentIbl) != 0u && g_EnvironmentIntensity > 0.0f)
    {
        sky_irradiance = RadianceTex.SampleLevel(g_LinearClampSampler, RotateEnvironmentDirection(float3(0.0f, 1.0f, 0.0f)), 0).rgb * g_EnvironmentIntensity;
    }
    float3 sun_contrib = 0.0f.xxx;
    if (GetGlobalDirectionalLightCount() > 0u)
    {
        LightData sun = GetDirectionalLight(0u);
        float sun_forward = pow(saturate(dot(view_ray, normalize(sun.light_dir))), 6.0f);
        sun_contrib = sun.light_color * (0.18f + 0.55f * sun_forward) * saturate(sun.light_dir.y * 2.0f) * INV_PI;
    }

    float depth_darken = exp(-submerge_depth * 0.12f);
    float3 fog_tint = lerp(_WaterShallowColor.rgb, _WaterDeepColor.rgb, saturate(submerge_depth * 0.25f));
    float3 underwater_inscatter = fog_tint * (sky_irradiance * INV_PI + sun_contrib) * depth_darken;

    float3 final_linear = scene_linear * transmittance + underwater_inscatter * (1.0f - transmittance);
    return float4(final_linear * pre_exposure, 1.0f);
}
