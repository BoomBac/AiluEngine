#pragma kernel CSMain
#pragma kernel CSStabilize

#include "cs_common.hlsli"
#include "../color_space_utils.hlsli"
#define GROUP_SIZE 8

CBUFFER_START(TAA_CB)
    float4 _SourceTex_TexelSize;
    float4 _Jitter;
    float _ClampQuality;
    float _HistoryQuality;
    float _MotionQuality;
    float _VarianceClampScale;
    float _Sharpness;
    float _HistoryFactor;
    float _HistoryValid;
    float _CloudMotionAvailable;
    float _CloudTranslationHistory;
    float _ReactiveValid;
    float _CurrentPreExposureTextureValid;
    float _PreviousPreExposureTextureValid;
    float _CurrentPreExposure;
    float _PreviousPreExposure;
CBUFFER_END

TEXTURE2D(_CurrentColor)
TEXTURE2D(_HistoryColor)
TEXTURE2D(_CurrentPreExposureEV)
TEXTURE2D(_PreviousPreExposureEV)
TEXTURE2D(_CameraDepthTexture)
TEXTURE2D(_MotionVectorTexture)
Texture2D<float4> _TAACloudColor;
Texture2D<float> _TAACloudDistance;
TEXTURE2D(_OpaqueColor)
TEXTURE2D(_PreviousReactive)
RWTEXTURE2D(_CurrentTarget,float3)
RWTEXTURE2D(_CurrentReactive,float)
TEXTURE2D(_ResolvedColor)
TEXTURE2D(_ResolvedReactive)
RWTEXTURE2D(_StableTarget,float3)

#define _JitterPrev _Jitter.xy
#define _JitterCur _Jitter.zw

#define TAA_YCOCG 0
#define _USE_DILATION 1
#define _FILTER_CENTER 0

// HDR-safe FidelityFX CAS-style local adaptive sharpening (applied only to presentation output).
float3 ApplyPresentationSharpen(int2 pixel_index, int2 dims, float sharpness)
{
    const float3 e = max(_ResolvedColor[pixel_index].rgb, 0.0.xxx);
    if (sharpness <= 0.001)
        return e;

    const int2 max_coord = dims - 1;
    const float3 b = max(_ResolvedColor[clamp(pixel_index + int2( 0, -1), int2(0, 0), max_coord)].rgb, 0.0.xxx);
    const float3 h = max(_ResolvedColor[clamp(pixel_index + int2( 0,  1), int2(0, 0), max_coord)].rgb, 0.0.xxx);
    const float3 d = max(_ResolvedColor[clamp(pixel_index + int2(-1,  0), int2(0, 0), max_coord)].rgb, 0.0.xxx);
    const float3 f = max(_ResolvedColor[clamp(pixel_index + int2( 1,  0), int2(0, 0), max_coord)].rgb, 0.0.xxx);

    const float3 mn = min(min(min(d, e), min(f, b)), h);
    const float3 mx = max(max(max(d, e), max(f, b)), h);

    // Estimate CAS contrast attenuation in Reinhard-compressed [0, 1] space so HDR > 1.0 stays safe.
    const float3 mn_n = mn * rcp(1.0 + mn);
    const float3 mx_n = mx * rcp(1.0 + mx);
    const float3 amp = sqrt(saturate(min(mn_n, 1.0 - mx_n) * rcp(max(mx_n, 1e-5))));

    // Maps TemporalAA._sharpness Range(0, 4) smoothly into CAS lobe strength [0, -0.189]
    // so the entire slider responds and 1 + 4 * w always stays strictly positive.
    const float s = clamp(sharpness, 0.0, 4.0);
    const float peak = -0.22 * (s / (s + 0.65));
    const float3 w = amp * peak;

    const float3 rcp_weight = rcp(1.0 + 4.0 * w);
    const float3 out_color = (b * w + d * w + f * w + h * w + e) * rcp_weight;
    return max(out_color, 0.0.xxx);
}

//urp TemporalAA.hlsl
half4 PostFxSpaceToLinear(float4 src)
{
// gamma 2.0 is a good enough approximation
#if TAA_GAMMA_SPACE_POST
    return half4(src.xyz * src.xyz, src.w);
#else
    return src;
#endif
}

half4 LinearToPostFxSpace(float4 src)
{
#if TAA_GAMMA_SPACE_POST
    return half4(sqrt(src.xyz), src.w);
#else
    return src;
#endif
}

// Unbiased HDR-safe YCoCg helpers (avoiding the 8-bit 128/255 chroma bias in color_space_utils.hlsli).
float3 RGBToYCoCgHDR(float3 rgb)
{
    float3 ycocg;
    ycocg.x = dot(rgb, float3(0.25, 0.5, 0.25));
    ycocg.y = dot(rgb, float3(0.5, 0.0, -0.5));
    ycocg.z = dot(rgb, float3(-0.25, 0.5, -0.25));
    return ycocg;
}

float3 YCoCgToRGBHDR(float3 ycocg)
{
    float y = ycocg.x;
    float co = ycocg.y;
    float cg = ycocg.z;
    return float3(y + co - cg, y + cg, y - co - cg);
}

// Working Space: The color space that we will do the calculation in.
// Scene: The incoming/outgoing scene color. Either linear or gamma space
half4 SceneToWorkingSpace(half4 src)
{
    half4 linColor = PostFxSpaceToLinear(src);
#if TAA_YCOCG
    half4 dst = half4(RGBToYCoCgHDR(linColor.xyz), linColor.w);
#else
    half4 dst = src;
#endif
    return dst;
}

half4 WorkingSpaceToScene(half4 src)
{
#if TAA_YCOCG
    half4 linColor = half4(YCoCgToRGBHDR(src.xyz), src.w);
#else
    half4 linColor = src;
#endif

    half4 dst = LinearToPostFxSpace(linColor);
    return dst;
}

float MitchellFilter(float x, float a = 0.3333) 
{
    x = abs(x);
    float x2 = x * x;
    float x3 = x2 * x;

    if (x < 1.0)
        return (a + 2.0) * x3 - (a + 3.0) * x2 + 1.0;
    else if (x < 2.0)
        return a * x3 - 5.0 * a * x2 + 8.0 * a * x - 4.0 * a;
    return 0.0;
}

//https://www.gdcvault.com/play/1022970/Temporal-Reprojection-Anti-Aliasing-in EdgeMotion
//当物体遮挡关系发生改变时，突然出现的物体不存在于历史帧，这里选择离相机最近的点来减弱这个影响;Inside中使用3x3的范围
float2 GetClosestFragment(float2 uv)
{
    float2 k = _SourceTex_TexelSize.xy;
    #if defined(_REVERSED_Z)
        #define COMPARE_DEPTH(a, b) step(b, a)
    #else
        #define COMPARE_DEPTH(a, b) step(a, b)
    #endif
    // Full 3x3 depth dilation so horizontal/vertical thin geometry is never missed.
    float3 result = float3(0.0, 0.0, SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv), 0).r);
    const float d_nw = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2(-k.x, -k.y)), 0).r;
    const float d_n  = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2( 0.0, -k.y)), 0).r;
    const float d_ne = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2( k.x, -k.y)), 0).r;
    const float d_w  = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2(-k.x,  0.0)), 0).r;
    const float d_e  = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2( k.x,  0.0)), 0).r;
    const float d_sw = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2(-k.x,  k.y)), 0).r;
    const float d_s  = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2( 0.0,  k.y)), 0).r;
    const float d_se = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, saturate(uv + float2( k.x,  k.y)), 0).r;
    result = lerp(result, float3(-1.0, -1.0, d_nw), COMPARE_DEPTH(d_nw, result.z));
    result = lerp(result, float3( 0.0, -1.0, d_n ), COMPARE_DEPTH(d_n,  result.z));
    result = lerp(result, float3( 1.0, -1.0, d_ne), COMPARE_DEPTH(d_ne, result.z));
    result = lerp(result, float3(-1.0,  0.0, d_w ), COMPARE_DEPTH(d_w,  result.z));
    result = lerp(result, float3( 1.0,  0.0, d_e ), COMPARE_DEPTH(d_e,  result.z));
    result = lerp(result, float3(-1.0,  1.0, d_sw), COMPARE_DEPTH(d_sw, result.z));
    result = lerp(result, float3( 0.0,  1.0, d_s ), COMPARE_DEPTH(d_s,  result.z));
    result = lerp(result, float3( 1.0,  1.0, d_se), COMPARE_DEPTH(d_se, result.z));
    return saturate(uv + result.xy * k);
}

half4 GetCurColorSamples(float2 uv, out half4 samples[9],bool filter_center = false)
{
    const static float2 kOffsets[9] = 
    {
        float2(-1, -1), float2( 0, -1), float2( 1, -1),
        float2(-1,  0), float2( 0,  0), float2( 1,  0),
        float2(-1,  1), float2( 0,  1), float2( 1,  1)
    };
    for(int i = 0; i < 9; i++)
    {
        samples[i] = SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(_CurrentColor, g_LinearClampSampler, saturate(uv + _SourceTex_TexelSize.xy * kOffsets[i]), 0));
    }
    if (filter_center)
    {
        float4 center = 0.0.xxxx;
        float weight_sum = 0.0;
        for(int i = 0; i < 9; i++)
        {
            float weight = MitchellFilter(length(kOffsets[i]));
            center += samples[i] * weight;
            weight_sum += weight;
        }
        return center / weight_sum;
    }
    return samples[4];
}

void MinMax(half4 samples[9], out half4 min_color, out half4 max_color, float clamp_quality)
{
    min_color = max_color = samples[0];
    for (int i = 1; i < 9; ++i)
    {
        min_color = min(samples[i], min_color);
        max_color = max(samples[i], max_color);
    }
    // Use FP32 moments so bright HDR values (> 255.9) cannot overflow FP16 squares to Inf - Inf = NaN.
    if (clamp_quality >= 1)
    {
        float4 m1 = 0.0.xxxx;
        float4 m2 = 0.0.xxxx;
        for (int i = 0; i < 9; ++i)
        {
            float4 c = float4(samples[i]);
            m1 += c;
            m2 += c * c;
        }
        const float inv_n = 1.0 / 9.0;
        float4 mean = m1 * inv_n;
        float4 variance = max(m2 * inv_n - mean * mean, 0.0.xxxx);
        float4 std_dev = sqrt(variance);
        float4 dev_min = mean - _VarianceClampScale * std_dev;
        float4 dev_max = mean + _VarianceClampScale * std_dev;
        // Variance rejection intersects the current color envelope; it must not admit stale brighter/darker colors.
        min_color = max(min_color, (half4)dev_min);
        max_color = min(max_color, (half4)dev_max);
    }
}
//clamp和clip，想象一个二维空间将点p限制到一个aabb，前者去aabb 四个顶点的其中一个，后者则表示p到aabb中心的连线与aabb边的交点
half4 ClipColor(half4 color,half4 min_color, half4 max_color)
{
    half4 p_clip = 0.5 * (max_color + min_color);
    half4 e_clip = 0.5 * (max_color - min_color) + FLOAT_EPSILON;

    half4 v_clip = color - p_clip;
    half4 v_unit = v_clip / e_clip;
    half4 a_unit = abs(v_unit);
    half ma_unit = max(a_unit.x, max(a_unit.y, a_unit.z));

    if (ma_unit > 1.0)
        return p_clip + v_clip / ma_unit;
    else
        return color;
}

bool ColorDiffers(float3 a, float3 b)
{
    float3 scale = max(abs(a), abs(b));
    return any(abs(a - b) > max(1e-4.xxx, scale * 1e-3));
}

void ExpandStaticCoverageBounds(float2 uv, float2 motion, half4 history_color, half4 samples[9],
                                inout half4 min_color, inout half4 max_color)
{
    // A jittered subpixel feature can miss the inner 3x3. Keep clipping to current colors, but include a one-pixel
    // coverage guard for stationary geometry. Moving geometry retains the original rejection footprint.
    if (any(abs(motion) * _SourceTex_TexelSize.zw >= 0.5) ||
        (!any(history_color.rgb < min_color.rgb) && !any(history_color.rgb > max_color.rgb)))
        return;
    for (int i = 1; i < 9; ++i)
    {
        if (ColorDiffers(samples[i].rgb, samples[0].rgb))
            return;
    }
    half4 guard_min = min_color;
    half4 guard_max = max_color;
    int coverage_samples = 0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            if (abs(x) != 2 && abs(y) != 2)
                continue;
            half4 sample_color = SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(_CurrentColor, g_PointClampSampler,
                uv + float2(x, y) * _SourceTex_TexelSize.xy, 0));
            coverage_samples += ColorDiffers(sample_color.rgb, samples[0].rgb) ? 1 : 0;
            guard_min = min(guard_min, sample_color);
            guard_max = max(guard_max, sample_color);
        }
    }
    // At most one quarter of the 16 outer taps may differ: sparse thin coverage, not a filled edge.
    if (coverage_samples > 0 && coverage_samples <= 4)
    {
        min_color = guard_min;
        max_color = guard_max;
    }
}

half4 ClipHistoryChroma(half4 history_color, half4 samples[9])
{
#if !TAA_YCOCG
    // Preserve the accepted RGB luminance/coverage filter. Clipping the full YCoCg ray makes tiny
    // R11G11B10 quantization chroma differences unnecessarily reject luminance history on thin geometry.
    float2 chroma_min = RGBToYCoCgHDR(samples[0].rgb).yz;
    float2 chroma_max = chroma_min;
    for (int i = 1; i < 9; ++i)
    {
        float2 chroma = RGBToYCoCgHDR(samples[i].rgb).yz;
        chroma_min = min(chroma_min, chroma);
        chroma_max = max(chroma_max, chroma);
    }
    float3 history_ycocg = RGBToYCoCgHDR(history_color.rgb);
    history_ycocg.yz = clamp(history_ycocg.yz, chroma_min, chroma_max);
    history_color.rgb = max(YCoCgToRGBHDR(history_ycocg), 0.0.xxx);
#endif
    return history_color;
}



// From Filmic SMAA presentation[Jimenez 2016]
// A bit more verbose that it needs to be, but makes it a bit better at latency hiding
// (half version based on HDRP impl)
half4 SampleBicubic5TapHalf(Texture2D sourceTexture, float2 UV, float4 sourceTexture_TexelSize)
{
    const float2 sourceTextureSize = sourceTexture_TexelSize.zw;
    const float2 sourceTexelSize = sourceTexture_TexelSize.xy;

    float2 samplePos = UV * sourceTextureSize;
    float2 tc1 = floor(samplePos - 0.5) + 0.5;
    half2 f = samplePos - tc1;
    half2 f2 = f * f;
    half2 f3 = f * f2;

    half c = 0.5;

    half2 w0 = -c         * f3 +  2.0 * c         * f2 - c * f;
    half2 w1 =  (2.0 - c) * f3 - (3.0 - c)        * f2          + 1.0;
    half2 w2 = -(2.0 - c) * f3 + (3.0 - 2.0 * c)  * f2 + c * f;
    half2 w3 = c          * f3 - c                * f2;

    half2 w12 = w1 + w2;
    float2 tc0 = sourceTexelSize  * (tc1 - 1.0);
    float2 tc3 = sourceTexelSize  * (tc1 + 2.0);
    float2 tc12 = sourceTexelSize * (tc1 + w2 / w12);

    half4 s0 = SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(sourceTexture, g_LinearClampSampler, float2(tc12.x, tc0.y),0));
    half4 s1 = SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(sourceTexture, g_LinearClampSampler, float2(tc0.x, tc12.y),0));
    half4 s2 = SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(sourceTexture, g_LinearClampSampler, float2(tc12.x, tc12.y),0));
    half4 s3 = SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(sourceTexture, g_LinearClampSampler, float2(tc3.x, tc12.y),0));
    half4 s4 = SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(sourceTexture, g_LinearClampSampler, float2(tc12.x, tc3.y),0));

    half cw0 = (w12.x * w0.y);
    half cw1 = (w0.x * w12.y);
    half cw2 = (w12.x * w12.y);
    half cw3 = (w3.x * w12.y);
    half cw4 = (w12.x *  w3.y);

    s0 *= cw0;
    s1 *= cw1;
    s2 *= cw2;
    s3 *= cw3;
    s4 *= cw4;

    half4 historyFiltered = s0 + s1 + s2 + s3 + s4;
    half weightSum = cw0 + cw1 + cw2 + cw3 + cw4;

    half4 filteredVal = historyFiltered / weightSum;//* rcp(weightSum); make hlsl tool happy

    return filteredVal;
}

// Cloud representative depth is a proxy for one dominant cloud layer, not a general deep motion field.
// Preserve the original geometry motion and reset around all opaque silhouettes.
bool GetCloudMotion(float2 uv, float2 curUV, out float2 mv)
{
    mv = 0;
    if (_CloudMotionAvailable < .5) return false;
    float dev = _CameraDepthTexture.SampleLevel(g_PointClampSampler, GetClosestFragment(curUV), 0).r;
#if defined(_REVERSED_Z)
    if (dev > 0) return false;
#else
    if (dev < 1) return false;
#endif
    uint2 dim; _TAACloudDistance.GetDimensions(dim.x, dim.y);
    float ds = 0, dw = 0;
    // Match CloudNeedsUpsampling/LoadCloudBlitDistance: point for native full size, coverage-weighted bilinear otherwise.
    if (all(dim == uint2(_SourceTex_TexelSize.zw)))
    {
        int2 p = clamp(int2(curUV * dim), int2(0,0), int2(dim)-1);
        float d = _TAACloudDistance.Load(int3(p,0));
        float w = saturate(1-_TAACloudColor.Load(int3(p,0)).a);
        if (d > 0 && isfinite(d)) { ds = w*d; dw = w; }
    }
    else
    {
        float2 loc = curUV * dim - .5; int2 lo = int2(floor(loc)); float2 f = frac(loc);
        [unroll] for (int y = 0; y < 2; ++y) [unroll] for (int x = 0; x < 2; ++x)
        {
            int2 p = clamp(lo + int2(x,y), int2(0,0), int2(dim)-1);
            float d = _TAACloudDistance.Load(int3(p,0));
            float t = _TAACloudColor.Load(int3(p,0)).a;
            float w = (x ? f.x : 1-f.x) * (y ? f.y : 1-f.y) * saturate(1-t);
            if (d > 0 && isfinite(d)) { ds += w*d; dw += w; }
        }
    }
    if (dw <= 1e-5) return false;
    float d = ds/dw;
    float2 ndc = curUV * float2(2,-2) + float2(-1,1);
    float2 v = (ndc*_MatrixP[3][2]-float2(_MatrixP[0][2],_MatrixP[1][2])) / float2(_MatrixP[0][0],_MatrixP[1][1]);
    float3 ray = normalize(mul(transpose((float3x3)_MatrixV), float3(v,1)));
    float3 world = _CameraPos.xyz + ray*d;
    float4 prevClip = mul(_MatrixVP_Pre, float4(world,1));
    if (prevClip.w <= 0 || !all(isfinite(prevClip))) return false;
    float2 prev = prevClip.xy / prevClip.w * float2(.5,-.5)+.5;
    if (any(prev < 0) || any(prev > 1)) return false;
    mv = uv-prev;
    return true;
}

[numthreads(GROUP_SIZE,GROUP_SIZE,1)]
void CSMain(CSInput input)
{
    VALID_INDEX(_SourceTex_TexelSize.zw)
    int2 pixel_index = input.DispatchThreadID.xy;
    float2 uv = (input.DispatchThreadID.xy + 0.5.xx) * _SourceTex_TexelSize.xy;
    // History lives on the unjittered presentation grid so stationary pixels reproject to exact
    // texel centers without recursive subpixel resampling blur. Align only the current input once.
    float2 cur_uv = saturate(uv + _JitterCur);
    float3 raw_current = _CurrentColor[pixel_index].rgb;
    // A changed composed color is responsive even when its blended layer has no object velocity.
    float reactive = _ReactiveValid > 0.5 && any(abs(raw_current - _OpaqueColor[pixel_index].rgb) > 0.001) ? 1 : 0;
    _CurrentReactive[pixel_index] = reactive;

    half4 samples[9];
    half4 raw_min, raw_max;
    GetCurColorSamples(cur_uv, samples, false);
    MinMax(samples, raw_min, raw_max, 0.0);
    half4 cur_color = clamp(SampleBicubic5TapHalf(_CurrentColor, cur_uv, _SourceTex_TexelSize), raw_min, raw_max);
    float2 cloudMV;
    bool cloudPixel = GetCloudMotion(uv, cur_uv, cloudMV);
    if ((_HistoryValid < 0.5 && !(cloudPixel && _CloudTranslationHistory > .5)) || _HistoryFactor <= 0.0)
    {
        _CurrentTarget[pixel_index] = max(WorkingSpaceToScene(cur_color).xyz, 0.0.xxx);
        return;
    }
#ifdef _USE_DILATION
    float2 mv = SAMPLE_TEXTURE2D_LOD(_MotionVectorTexture, g_PointClampSampler, GetClosestFragment(cur_uv), 0).xy;
#else
    float2 mv = SAMPLE_TEXTURE2D_LOD(_MotionVectorTexture, g_PointClampSampler, cur_uv, 0).xy;
#endif//_USE_DILATION
    if (cloudPixel) mv = cloudMV;
    float2 prev_uv = uv - mv;
    if (any(prev_uv != saturate(prev_uv)))
    {
        _CurrentTarget[pixel_index] = max(WorkingSpaceToScene(cur_color).xyz, 0.0.xxx);
        return;
    }
    if (_ReactiveValid > 0.5)
    {
        // Retain previous coverage to reject color on newly uncovered background. Expand for history filter support.
        float previous_reactive = 0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
                previous_reactive = max(previous_reactive, SAMPLE_TEXTURE2D_LOD(_PreviousReactive,
                    g_LinearClampSampler, prev_uv + float2(x, y) * _SourceTex_TexelSize.xy, 0).r);
        if (reactive > 0 || previous_reactive > 0)
        {
            // Write unjittered current color so reactive pixels stay aligned with the presentation grid.
            _CurrentTarget[pixel_index] = max(WorkingSpaceToScene(cur_color).xyz, 0.0.xxx);
            return;
        }
    }
    half4 aabb_min, aabb_max;
    MinMax(samples, aabb_min, aabb_max, _ClampQuality);
    // Relax tight variance clipping toward the full 3x3 neighborhood envelope on stationary pixels
    // so Halton jitter shifting across high-contrast static edges does not cause sawtooth history resets.
    const float motion_px = length(mv * _SourceTex_TexelSize.zw);
    const half static_relax = (half)(1.0 - smoothstep(0.1, 0.75, motion_px));
    aabb_min = lerp(aabb_min, raw_min, static_relax);
    aabb_max = lerp(aabb_max, raw_max, static_relax);
    // Avoid resampling when reprojecting onto the exact same texel center (stationary camera/object).
    const float2 prev_offset_px = abs(prev_uv - uv) * _SourceTex_TexelSize.zw;
    half4 history_color;
    if (all(prev_offset_px < 1e-3))
    {
        history_color = SceneToWorkingSpace(float4(_HistoryColor[pixel_index].rgb, 1));
    }
    else
    {
        history_color = _HistoryQuality >= 2
            ? SampleBicubic5TapHalf(_HistoryColor, prev_uv, _SourceTex_TexelSize)
            : SceneToWorkingSpace(SAMPLE_TEXTURE2D_LOD(_HistoryColor, g_LinearClampSampler, prev_uv, 0));
    }
    float current_pre_exposure = _CurrentPreExposureTextureValid > 0.5
        ? exp2(_CurrentPreExposureEV.Load(int3(0, 0, 0)).r) : _CurrentPreExposure;
    float previous_pre_exposure = _PreviousPreExposureTextureValid > 0.5
        ? exp2(_PreviousPreExposureEV.Load(int3(0, 0, 0)).r) : _PreviousPreExposure;
    if (!isfinite(current_pre_exposure) || current_pre_exposure <= 0.0)
        current_pre_exposure = isfinite(_CurrentPreExposure) && _CurrentPreExposure > 0.0 ? _CurrentPreExposure : 1.0;
    if (!isfinite(previous_pre_exposure) || previous_pre_exposure <= 0.0)
        previous_pre_exposure = isfinite(_PreviousPreExposure) && _PreviousPreExposure > 0.0 ? _PreviousPreExposure : 1.0;
    float exposure_ratio = clamp(current_pre_exposure / max(previous_pre_exposure, 1e-6), 1e-4, 1e4);
    history_color.rgb *= exposure_ratio;
    ExpandStaticCoverageBounds(cur_uv, mv, history_color, samples, aabb_min, aabb_max);
    half4 clamped_history = _ClampQuality >= 2 ? ClipColor(history_color, aabb_min, aabb_max) : clamp(history_color, aabb_min, aabb_max);
    clamped_history = ClipHistoryChroma(clamped_history, samples);
    float history_factor = saturate(_HistoryFactor);
    // Karis luminance weighting suppresses HDR specular/thin-edge temporal flicker during blending.
    float w_cur = (1.0 - history_factor) * rcp(1.0 + max(Luminance(cur_color.rgb), 0.0));
    float w_hist = history_factor * rcp(1.0 + max(Luminance(clamped_history.rgb), 0.0));
    float w_sum = w_cur + w_hist;
    float3 blended_rgb = w_sum > 1e-6
        ? (cur_color.rgb * w_cur + clamped_history.rgb * w_hist) / w_sum
        : cur_color.rgb;
    half4 final_color = half4(blended_rgb, lerp(cur_color.a, clamped_history.a, (half)history_factor));
    _CurrentTarget[pixel_index] = max(WorkingSpaceToScene(final_color).xyz, 0.0.xxx);
}

[numthreads(GROUP_SIZE,GROUP_SIZE,1)]
void CSStabilize(CSInput input)
{
    VALID_INDEX(_SourceTex_TexelSize.zw)
    int2 pixel_index = input.DispatchThreadID.xy;
    int2 dims = int2(_SourceTex_TexelSize.zw);
    // _ResolvedColor is already on the unjittered presentation grid; skip the second bicubic resample
    // that previously blurred every stationary pixel.
    if (_ReactiveValid > 0.5)
    {
        float2 uv = (pixel_index + 0.5.xx) * _SourceTex_TexelSize.xy;
        float2 cur_uv = saturate(uv + _JitterCur);
        float reactive = _ResolvedReactive[pixel_index].r;
        if (_HistoryValid > 0.5)
        {
            float2 motion = SAMPLE_TEXTURE2D_LOD(_MotionVectorTexture, g_PointClampSampler, GetClosestFragment(cur_uv), 0).xy;
            float2 previous_uv = uv - motion;
            if (all(previous_uv == saturate(previous_uv)))
                for (int y = -1; y <= 1; ++y)
                    for (int x = -1; x <= 1; ++x)
                        reactive = max(reactive, SAMPLE_TEXTURE2D_LOD(_PreviousReactive, g_LinearClampSampler,
                            previous_uv + float2(x, y) * _SourceTex_TexelSize.xy, 0).r);
        }
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
                reactive = max(reactive, SAMPLE_TEXTURE2D_LOD(_ResolvedReactive, g_PointClampSampler,
                    uv + float2(x, y) * _SourceTex_TexelSize.xy, 0).r);
        if (reactive > 0)
        {
            _StableTarget[pixel_index] = max(_ResolvedColor[pixel_index].rgb, 0.0.xxx);
            return;
        }
    }
    _StableTarget[pixel_index] = max(ApplyPresentationSharpen(pixel_index, dims, _Sharpness), 0.0.xxx);
}
