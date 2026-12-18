#pragma kernel SSAOGen
#pragma kernel SSAOBlurX
#pragma kernel SSAOBlurY
#pragma multi_compile SSAOGen _ CBR

#include "../screen_fx_common.hlsli"
#include "cs_common.hlsli"

#ifndef __SSAO_H__
#define __SSAO_H__

#define BLOCK_WIDTH 2
#define THREAD_NUM 8

// AO 算法切换（编译期）：0 = 原始 HBAO，1 = 教学版 GTAO。
// 修改后重新编译/热重载 Shader；C++、RenderGraph 及 Kernel 名称均不变。
#ifndef SSAO_USE_GTAO
#define SSAO_USE_GTAO 1
#endif

#if (SSAO_USE_GTAO != 0) && (SSAO_USE_GTAO != 1)
#error SSAO_USE_GTAO must be 0 or 1
#endif

// 保持原有 SSAO.cpp 的常量缓冲布局，不需要改动 C++ 侧的绑定。
CBUFFER_START(ComputeCB)
    float4 _HBAOParams;
    float4 _AOScreenParams;
    float _KernelSize;
    float _Space_Sigma;
    float _Range_Sigma;
CBUFFER_END

static const uint4 kCheckBoardOffset[2] =
{
    uint4(0, 0, 1, 1),
    uint4(1, 0, 0, 1)
};

// ====================================================================================================
// HBAO：仓库原始实现（仅将 ComputeAO 重命名为 ComputeHBAO，并移动到条件编译区）。
// 保留原始宏、辅助函数、参数、注释及数学行为，作为 A/B 对照基线。
// ====================================================================================================
#if SSAO_USE_GTAO == 0

#define QUALITY_HIGH

#define INTENSITY _HBAOParams.x
#define RADIUS _HBAOParams.y
#define MAXRADIUSPIXEL _HBAOParams.z
#define ANGLEBIAS _HBAOParams.w

static const float R = 1;
static const float R2 = R * R;
static const float NegInvR2 = - 1.0 / (R*R);
static const float TanBias = tan(30.0 * PI / 180.0);
static const float MaxRadiusPixels = 50.0;

#if defined(QUALITY_HIGH)
#define DIRECTION_COUNT 8
#define STEP_COUNT 6
static const float2 kDirections[8] = {
    float2(0, 1),
    float2(0, -1),
    float2(-1, 0),
    float2(1, 0),
    float2(-0.7071068, 0.7071068), // 45 degrees
    float2(0.7071068, -0.7071068), // 225 degrees
    float2(-0.7071068, -0.7071068), // 315 degrees
    float2(0.7071068, 0.7071068) // 135 degrees
};
#elif defined(QUALITY_MEDIUM)
#define DIRECTION_COUNT 6
#define STEP_COUNT 4
static const float2 kDirections[6] = {
    float2(0, 1),
    float2(0, -1),
    float2(-0.8660254, 0.5), // 60 degrees
    float2(0.8660254, -0.5), // 240 degrees
    float2(-0.8660254, -0.5), // 300 degrees
    float2(0.8660254, 0.5) // 120 degrees
};

#elif defined(QUALITY_LOW)
#define DIRECTION_COUNT 4
#define STEP_COUNT 2
static const float2 kDirections[4] = {
    float2(0,1),
    float2(0,-1),
    float2(-1,0),
    float2(1,0)
};
#endif

float2x2 BuildRotationMatrix(float2 uv)
{
    float r = Random(uv) * DoublePI;
    float cosAngle = cos(r);
    float sinAngle = sin(r);
    return float2x2(cosAngle, -sinAngle, sinAngle, cosAngle);
}

float3 MinDiff(float3 P, float3 Pr, float3 Pl)
{
    float3 V1 = Pr - P;
    float3 V2 = P - Pl;
    return (length(V1) < length(V2)) ? V1 : V2;
}


float TanToSin(float x)
{
	return x * rsqrt(x*x + 1.0);
}

float InvLength(float2 V)
{
	return rsqrt(dot(V,V));
}

float Tangent(float3 V)
{
	return V.z * InvLength(V.xy);
}

float BiasedTangent(float3 V)
{
	return V.z * InvLength(V.xy) + TanBias;
}

float Tangent(float3 P, float3 S)
{
    return -(P.z - S.z) * InvLength(S.xy - P.xy);
}

float2 SnapUVOffset(float2 uv,float2 screen_size)
{
    return round(uv * screen_size) * 1.0 / screen_size;
}

float Falloff(float d2)
{
	return d2 * NegInvR2 + 1.0f;
}

half ComputeHBAO(float2 uv,float4 texel_size)
{
    float3 vpos = GetPosViewSpace(uv);
    float3 vnormal = GetNormalViewSpace(uv);
    //vnormal.z *= -1;
    float2x2 rot = BuildRotationMatrix(uv);
    float2 noise = float2(Random(uv.xy),Random(uv.yx));
    half ao = 0.0;
    float3 pr = GetPosViewSpace(uv + float2(texel_size.x,0.0));
    float3 pl = GetPosViewSpace(uv + float2(-texel_size.x,0.0));
    float3 pt = GetPosViewSpace(uv + float2(0.0,texel_size.y));
    float3 pb = GetPosViewSpace(uv + float2(0.0,-texel_size.y));
    float3 dPdu = MinDiff(vpos, pr, pl);
    float3 dPdv = MinDiff(vpos, pt, pb) * (texel_size.w * texel_size.x);
    // stride 的单位是 texel：原来的 (0.1 * RADIUS / -vpos.z) / (STEP_COUNT+1) 缺了「世界单位 → texel」
    // 的换算，3m 处只有约 0.6 texel/步，6 步跨不到 4 个 texel —— 每个采样点几乎和自身共面，
    // tanH 还会因为 T≈0 退化，于是 tanS > tanH 几乎不成立、AO 恒等于 1（等于全屏没有遮蔽、没有接触阴影）。
    // 一个 texel 在世界空间的大小就是 |dPdu| / |dPdv|，所以半径(米) → texel 只差这一次除法。
    const float texel_world_size = max(min(length(dPdu), length(dPdv)), 1e-5f);
    const float stride = max(RADIUS / (texel_world_size * (STEP_COUNT + 1.0f)), 1.0f);
    for (int d = 0; d < DIRECTION_COUNT; d++) 
    {
        float2 ray_dir = mul(rot,kDirections[d]);
        float ray_length = frac(noise.y) * stride + 1.0;
        float2 deltaUV = ray_dir * ray_length * texel_size.xy;
        // Offset the first coord with some noise
        float2 cur_uv = uv;
        deltaUV = SnapUVOffset(deltaUV,texel_size.zw);
        float3 T = deltaUV.x * dPdu + deltaUV.y * dPdv;
        float tanH = BiasedTangent(T);
        float sinH = TanToSin(tanH);
        float tanS;
        float d2;
        float3 S;
        for (int s = 0; s < STEP_COUNT; s++) 
        {
            cur_uv += deltaUV;
            S = GetPosViewSpace(cur_uv);
            tanS = Tangent(vpos, S);
            d2 = length(S - vpos);
            if(d2 < R2 && tanS > tanH)
            {
                float sinS = TanToSin(tanS);
                // Apply falloff based on the distance
                ao += Falloff(d2) * (sinS - sinH);
                tanH = tanS;
                sinH = sinS;
            }
        }
    }
    ao = saturate(1.0 - ao / DIRECTION_COUNT * INTENSITY);
    return ao;
}

#else

// ====================================================================================================
// GTAO：保留上一版的逐步数学推导及实现。
// ====================================================================================================
// Reference GTAO：先保证数学与坐标系正确，再考虑优化。
#define GTAO_SLICE_COUNT 4
#define GTAO_STEP_COUNT 6
#define GTAO_MAX_RADIUS_PIXELS 64.0f  // 单位为 AO 输出纹理像素，而非全分辨率 GBuffer 像素
#define GTAO_FALLOFF_START 0.5f       // 距离超过 radius * 0.5 后，遮蔽逐渐减弱
#define GTAO_RADIUS _HBAOParams.y     // 沿用现有 C++ 参数，默认 0.5 世界单位
#define GTAO_INTENSITY _HBAOParams.x  // 数学验收时设置为 1.0；当前 C++ 默认 1.25

static const float kGtaoEpsilon = 1e-6f;

// 背景没有有效表面。使用引擎自己的 Z 方向约定，不将 Device Depth 当作线性深度。
bool IsGTAOBackground(float depth)
{
#if defined(_REVERSED_Z)
    return depth <= 0.0f;
#else
    return depth >= 1.0f;
#endif
}

// 将切片内的单位方向 t 转换为屏幕空间的采样方向和搜索范围。
// GetPosViewSpace() 将原生 View Space 的 Z 翻转过一次，所以投影前必须翻回去。
// 这里使用投影的局部导数（在着色点处的屏幕位移/世界距离），避免透视投影下跨过近平面。
float2 GetGTAOScreenOffset(float3 view_pos, float3 slice_tangent, float radius, float2 ao_size)
{
    float4 clip_pos = mul(_MatrixP, float4(view_pos.xy, -view_pos.z, 1.0f));
    float4 clip_dir = mul(_MatrixP, float4(slice_tangent.xy, -slice_tangent.z, 0.0f));

    // NDC = clip.xy / clip.w。对沿 t 的位移求导，得到 d(NDC)/ds。
    float2 ndc = clip_pos.xy / clip_pos.w;
    float2 ndc_per_unit = (clip_dir.xy - ndc * clip_dir.w) / clip_pos.w;

    // NDC 范围为 [-1, 1]，而纹理 UV 范围为 [0, 1]；引擎的 UV 原点在左上。
    float2 offset_uv = ndc_per_unit * float2(0.5f, -0.5f) * radius;

    // 限制在 AO 输出纹理中的搜索半径，避免靠近相机时访问过远的屏幕区域。
    float radius_pixels = length(offset_uv * ao_size);
    return offset_uv * min(1.0f, GTAO_MAX_RADIUS_PIXELS / max(radius_pixels, kGtaoEpsilon));
}

// 在切片的一侧搜索最靠近 View Direction 的地平线。
// 输入/输出为 cos(|h|)，而不是 h 本身；cos 在 [0, PI] 上单调递减，取 max 就是收紧可见区间。
float SearchGTAOHorizon(float2 uv, float2 side_offset_uv, float2 depth_size, float3 view_pos, float3 view_dir, float radius, float open_cos)
{
    // 未找到遮挡物时，地平线就是当前切片中表面切平面的方向。
    float horizon_cos = open_cos;
    float2 center_texel = floor(uv * depth_size);

    for (int step_index = 0; step_index < GTAO_STEP_COUNT; ++step_index)
    {
        // 1. 从近到远沿切片在屏幕上的投影直线取样，不进行额外的时域抖动。
        float sample_fraction = float(step_index + 1) / float(GTAO_STEP_COUNT);
        float2 sample_uv = uv + side_offset_uv * sample_fraction;

        // 2. 不允许越界采样，更不能让 Wrap Sampler 把另一侧屏幕当作遮挡物。
        if (any(sample_uv < 0.0f) || any(sample_uv >= 1.0f))
            break;

        // 避免搜索半径太小时反复把中心像素当作遮挡物。
        if (all(floor(sample_uv * depth_size) == center_texel))
            continue;

        // 3. 点采样 Device Depth，避免在深度不连续处生成虚构的中间表面。
        float sample_depth = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, sample_uv, 0).r;
        if (IsGTAOBackground(sample_depth))
            continue;

        // 4. 使用引擎现有的深度重建函数，恢复采样点 S 的 View Space 位置。
        //    用连续的 sample_uv 重建，保持采样方向落在当前切片内；深度仍然是离散的点采样近似。
        float3 sample_pos = GetPosViewSpace(sample_uv, sample_depth);
        float3 delta = sample_pos - view_pos;
        float distance_sq = dot(delta, delta);
        if (distance_sq <= kGtaoEpsilon || distance_sq >= radius * radius)
            continue;

        // 5. 从 P 指向 S 的方向就是一个候选遮挡地平线。
        //    越靠近 V，|h| 越小，cos(|h|) 越大，意味着可见圆弧越短。
        float distance_to_sample = sqrt(distance_sq);
        float3 sample_dir = delta / distance_to_sample;
        float candidate_cos = clamp(dot(view_dir, sample_dir), -1.0f, 1.0f);

        // 6. 简单的有限半径衰减：近处完全生效，远处逐渐退回无遮挡地平线。
        //    这是实用的近似，而不是解析积分的一部分；不需要时可令 falloff = 1。
        float falloff = saturate((radius - distance_to_sample) / max(radius * (1.0f - GTAO_FALLOFF_START), kGtaoEpsilon));
        candidate_cos = lerp(open_cos, candidate_cos, falloff);

        // 7. 每一侧只保留最高的遮挡地平线，不累加每一个采样点的 AO。
        horizon_cos = max(horizon_cos, candidate_cos);
    }

    return clamp(horizon_cos, -1.0f, 1.0f);
}

// 对从 theta = 0 到有符号地平线 h 的可见圆弧做解析积分。
// I(h, gamma) = integral[0..h] cos(theta - gamma) * sin(theta) dtheta。
// 对负 h，反向积分区间与 |sin(theta)| 的负号相互抵消，故左右两侧可共用该公式。
float IntegrateGTAOArc(float h, float gamma, float cos_gamma, float sin_gamma)
{
    return 0.25f * (cos_gamma + 2.0f * h * sin_gamma - cos(2.0f * h - gamma));
}

half ComputeGTAO(float2 uv, float4 texel_size)
{
    // Step 1. 读取着色点 P 的深度与法线。
    // AO 可能在半分辨率运行；将中心对齐到实际 Depth Texel，避免混合不同表面的深度和法线。
    uint depth_width, depth_height;
    _CameraDepthTexture.GetDimensions(depth_width, depth_height);
    float2 depth_size = float2(depth_width, depth_height);
    uv = (floor(uv * depth_size) + 0.5f) / depth_size;

    float depth = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, uv, 0).r;
    if (IsGTAOBackground(depth))
        return 1.0h;

    float3 view_pos = GetPosViewSpace(uv, depth);
    float2 packed_normal = SAMPLE_TEXTURE2D_LOD(_CameraNormalsTexture, g_PointClampSampler, uv, 0).xy;
    float3 view_normal = normalize(GetNormalViewSpace(uv, UnpackNormal(packed_normal)));

    // Step 2. 以 P 指向 Camera 的单位向量 V 为所有切片的公共旋转轴。
    // 引擎的 GetPosViewSpace() 使用翻转 Z 的 View Space；正交投影的视线方向为 +Z。
    float3 view_dir = _MatrixP[3][3] > 0.5f ? float3(0.0f, 0.0f, 1.0f) : normalize(-view_pos);

    // 本教学版假设 N 面向相机。极端背向的 shading normal 暂不参与 GTAO，避免跨 PI 的积分区间处理。
    if (dot(view_normal, view_dir) < 0.0f || GTAO_RADIUS <= kGtaoEpsilon)
        return 1.0h;

    // Step 3. 构造垂直于 V 的一组正交基 X、Y。
    // 这样 phi 是真正绕 V 均匀分布的方位角，而不是简单把屏幕像素方向当成球面方位角。
    float3 reference_dir = abs(view_dir.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 tangent_x = normalize(cross(reference_dir, view_dir));
    float3 tangent_y = cross(view_dir, tangent_x);

    float visibility_sum = 0.0f;
    float rotation = Random(uv) * PI; // 固定的逐像素旋转；暂不引入 FrameIndex / temporal accumulation

    for (int slice_index = 0; slice_index < GTAO_SLICE_COUNT; ++slice_index)
    {
        // Step 4. 当前切片由 V 和 T 张成，B 垂直于切片。
        // 每个切片搜索左右两侧，所以 phi 只需覆盖长度为 PI 的角度区间。
        float phi = rotation + PI * float(slice_index) / float(GTAO_SLICE_COUNT);
        float3 slice_tangent = tangent_x * cos(phi) + tangent_y * sin(phi);
        float3 slice_normal = cross(view_dir, slice_tangent);

        // Step 5. 法线投影 N_parallel = N - dot(N, B) * B。
        // 垂直切片的法线分量与切片内任何光线点积都为零，因此该投影是精确的。
        float3 projected_normal = view_normal - dot(view_normal, slice_normal) * slice_normal;
        float projected_length = length(projected_normal);
        if (projected_length <= kGtaoEpsilon)
            continue; // 此切片内的所有方向均为掠射方向，Lambert 贡献为零。

        // Step 6. 取得投影法线相对于 V 的有符号角度 gamma，并保留投影长度 l。
        // theta 与 gamma 均以 V 为零点、朝 T 为正方向，角度单位为弧度。
        float3 unit_projected_normal = projected_normal / projected_length;
        float cos_gamma = clamp(dot(unit_projected_normal, view_dir), -1.0f, 1.0f);
        float sin_gamma = clamp(dot(unit_projected_normal, slice_tangent), -1.0f, 1.0f);
        float gamma = atan2(sin_gamma, cos_gamma);

        // Step 7. 无遮挡时的可见区间为 [gamma - PI/2, gamma + PI/2]。
        // 区间外 dot(N, omega) <= 0，没有漫反射贡献。
        float open_left = gamma - HalfPI;
        float open_right = gamma + HalfPI;

        // Step 8. 将 T 投影到屏幕，分别向 -T 和 +T 搜索地平线。
        float2 offset_uv = GetGTAOScreenOffset(view_pos, slice_tangent, GTAO_RADIUS, texel_size.zw);
        float left_cos = SearchGTAOHorizon(uv, -offset_uv, depth_size, view_pos, view_dir, GTAO_RADIUS, cos(open_left));
        float right_cos = SearchGTAOHorizon(uv, offset_uv, depth_size, view_pos, view_dir, GTAO_RADIUS, cos(open_right));

        // Step 9. acos 返回 [0, PI] 的无符号角度，左侧要恢复负号。
        // 再与法线正面半球求交；理论上 cosine 搜索的初值已实现这一裁剪，这里显式写出便于理解。
        float h_left = max(-acos(left_cos), open_left);
        float h_right = min(acos(right_cos), open_right);

        // Step 10. 对两侧可见圆弧进行解析积分。
        // Lambert 权重 cos(theta - gamma) 与球面面积权重 |sin(theta)| 都已包含在 IntegrateGTAOArc 中。
        // 不能忘记乘上投影法线长度 l，否则归一化会放大当前切片的贡献。
        float arc_left = IntegrateGTAOArc(h_left, gamma, cos_gamma, sin_gamma);
        float arc_right = IntegrateGTAOArc(h_right, gamma, cos_gamma, sin_gamma);
        visibility_sum += projected_length * (arc_left + arc_right);
    }

    // Step 11. 外层方位角积分：(1/PI) * sum(slice * PI / slice_count)，即所有切片求平均。
    // 单个切片贡献可能大于 1，必须在求平均之后才 saturate，不能逐切片截断。
    float visibility = saturate(visibility_sum / float(GTAO_SLICE_COUNT));

    // Step 12. 应用现有 SSAO 强度参数。输出仍为 visibility：1 表示无遮挡，0 表示完全遮挡。
    return half(saturate(1.0f - (1.0f - visibility) * max(GTAO_INTENSITY, 0.0f)));
}

#endif // SSAO_USE_GTAO

// ====================================================================================================
// 共享入口、生成 Kernel 与双边模糊：不引入新的资源或 C++ 参数。
// ====================================================================================================
half ComputeAO(float2 uv, float4 texel_size)
{
#if SSAO_USE_GTAO == 1
    return ComputeGTAO(uv, texel_size);
#else
    return ComputeHBAO(uv, texel_size);
#endif
}

RWTEXTURE2D(_AOResult, float)

// 保留原有 kernel 名称及 Checkerboard variant，并补充 dispatch 越界检查。
// 注意：当前 C++ RenderGraph 的 AO 纹理为 transient，CBR 没有有效的 history/未写入像素重建。
// 在完成棋盘格重建方案之前，建议保持 _is_cbr = false（当前 C++ 默认值）。
[numthreads(THREAD_NUM, THREAD_NUM, 1)]
void SSAOGen(CSInput input)
{
    uint2 pixel_index = input.DispatchThreadID.xy;
    uint2 ao_size = uint2(_AOScreenParams.zw);
#if defined(CBR)
    pixel_index *= BLOCK_WIDTH;
    uint4 offset = kCheckBoardOffset[_FrameIndex % BLOCK_WIDTH];
    uint2 index_a = pixel_index + offset.xy;
    uint2 index_b = pixel_index + offset.zw;
    if (all(index_a < ao_size))
        _AOResult[index_a] = ComputeAO((index_a + 0.5f) * _AOScreenParams.xy, _AOScreenParams);
    if (all(index_b < ao_size))
        _AOResult[index_b] = ComputeAO((index_b + 0.5f) * _AOScreenParams.xy, _AOScreenParams);
#else
    if (any(pixel_index >= ao_size))
        return;
    _AOResult[pixel_index] = ComputeAO((pixel_index + 0.5f) * _AOScreenParams.xy, _AOScreenParams);
#endif
}

// 双边模糊：空间高斯 × 三维法线相似度 × 线性深度差，避免植被边缘 AO 渗色与黑晕。
TEXTURE2D(_SourceTex)
half3 BilateralBlur(float2 uv, float2 offset, float space_sigma, float range_sigma)
{
    float weight_sum = 0;
    float3 color_sum = 0;
    const float3 normal_origin = UnpackNormal(
        SAMPLE_TEXTURE2D_LOD(_CameraNormalsTexture, g_PointClampSampler, uv, 0).xy);
    const float depth_origin = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, uv, 0).r;
    const float linear_depth_origin = LinearEyeDepth(depth_origin, _ProjectionParams.y, _ProjectionParams.z);
    const float range_sigma_sq = max(range_sigma * range_sigma, 1e-6f);
    half3 color = 0;
    for (int i = -_KernelSize; i < _KernelSize; i++)
    {
        // 空域高斯
        float2 sample_uv = uv + float2(i * _AOScreenParams.x * offset.x, i * _AOScreenParams.y * offset.y);
        float space_factor = -float(i * i) / (2.0f * space_sigma * space_sigma);
        float space_weight = exp(space_factor);

        // 值域高斯：法线解包到三维后用单位向量点积，避免旧实现只比较 packed x 分量。
        const float3 normal_neighbor = UnpackNormal(
            SAMPLE_TEXTURE2D_LOD(_CameraNormalsTexture, g_PointClampSampler, sample_uv, 0).xy);
        const float normal_weight = pow(saturate(dot(normal_origin, normal_neighbor)), 8.0f);

        // 深度域权重：点采样 device depth 后线性化，抑制跨边缘的 AO 渗色。
        const float depth_neighbor = SAMPLE_TEXTURE2D_LOD(_CameraDepthTexture, g_PointClampSampler, sample_uv, 0).r;
        const float linear_depth_neighbor = LinearEyeDepth(depth_neighbor, _ProjectionParams.y, _ProjectionParams.z);
        const float depth_delta = abs(linear_depth_neighbor - linear_depth_origin);
        const float depth_weight = exp(-(depth_delta * depth_delta) / (2.0f * range_sigma_sq));

        const float bilateral_weight = normal_weight * depth_weight;
        weight_sum += space_weight * bilateral_weight;
        color_sum += SAMPLE_TEXTURE2D_LOD(_SourceTex, g_LinearClampSampler, sample_uv, 0) * space_weight * bilateral_weight;
    }
    if (weight_sum > 0)
    {
        color = color_sum / weight_sum;
    }
    return color;
}

RWTEXTURE2D(_DenoiseResult, float)
[numthreads(THREAD_NUM, THREAD_NUM, 1)]
void SSAOBlurY(CSInput input)
{
    if (any(input.DispatchThreadID.xy >= uint2(_AOScreenParams.zw)))
        return;
    float2 uv = (input.DispatchThreadID.xy + 0.5f) * _AOScreenParams.xy;
    half3 c = BilateralBlur(uv, float2(0.0f, 1.0f), _Space_Sigma, _Range_Sigma);
    _DenoiseResult[input.DispatchThreadID.xy] = c.r;
}

[numthreads(THREAD_NUM, THREAD_NUM, 1)]
void SSAOBlurX(CSInput input)
{
    if (any(input.DispatchThreadID.xy >= uint2(_AOScreenParams.zw)))
        return;
    float2 uv = (input.DispatchThreadID.xy + 0.5f) * _AOScreenParams.xy;
    half3 c = BilateralBlur(uv, float2(1.0f, 0.0f), _Space_Sigma, _Range_Sigma);
    _DenoiseResult[input.DispatchThreadID.xy] = c.r;
}

#endif // __SSAO_H__
