#pragma kernel SunVisibility

#include "cs_common.hlsli"

Texture2D<float> _CameraDepthTexture;
RWTexture2D<float> _SunVisibility;

CBUFFER_START(VisCB)
    float _tan_half_fov_y;
    float _depth_tex_width;
    float _depth_tex_height;
CBUFFER_END


#define DISK_SAMPLE_COUNT 32
#define RESPONSE_TIME 0.2
[shader("compute")]
[numthreads(1, 1, 1)]
void SunVisibility(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    float3 light_dir = -_MainlightWorldPosition.xyz;
    float4 sun_clip = mul(_MatrixVP_NoJitter, float4(light_dir,0.0));
    bool sun_in_front = sun_clip.w > 1e-6;
    if (!sun_in_front)
    {
        _SunVisibility[uint2(0u, 0u)] = 0.0;
        return;
    }
    float2 sun_ndc = sun_clip.xy / sun_clip.w;
    float2 sun_uv = float2(sun_ndc.x * 0.5 + 0.5,0.5 - sun_ndc.y * 0.5);
    float focal_y_px = 0.5 * _depth_tex_height / _tan_half_fov_y;
    float r_pixel = focal_y_px * radians(_DirectionalLights[0]._LightParam0);
    float2 depth_tex_size = float2(_depth_tex_width, _depth_tex_height);
    float2 radius_uv = r_pixel / depth_tex_size;
    const float kGoldenAngle = 2.399963229728653;
    float visibility = 0.0;
    for (int i = 0; i < DISK_SAMPLE_COUNT; ++i)
    {
        float radius = sqrt((i + 0.5) / DISK_SAMPLE_COUNT);
        float angle = i * kGoldenAngle;
        float2 offset = radius_uv * radius * float2(cos(angle), sin(angle));
        float2 sample_uv = sun_uv.xy + offset;
        if (any(sample_uv < 0.0) || any(sample_uv > 1.0))
            continue;
        uint2 sample_pixel = min((uint2)(sample_uv * depth_tex_size), (uint2)depth_tex_size - 1u);
        // Point loads keep the depth clear value exact and avoid filtering partial coverage into a blocked sample.
        float depth = _CameraDepthTexture.Load(int3(sample_pixel, 0));
        visibility += depth == kZFar ? 1.0 : 0.0;
    }
    visibility /= DISK_SAMPLE_COUNT;
    float prev = _SunVisibility[uint2(0u, 0u)];
    float alpha = 1.0 - exp(-_DeltaTime.x / RESPONSE_TIME);
    _SunVisibility[uint2(0u, 0u)] = lerp(prev, visibility, alpha);
}
