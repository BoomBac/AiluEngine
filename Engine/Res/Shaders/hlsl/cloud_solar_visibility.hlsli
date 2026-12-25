#ifndef AILU_CLOUD_SOLAR_VISIBILITY_INCLUDED
#define AILU_CLOUD_SOLAR_VISIBILITY_INCLUDED

#include "atmosphere_geometry.hlsli"

// The atlas stores full-column sun transmittance only for receivers below the cloud shell.
float SampleCloudSolarVisibility(Texture2D<float4> atlas, float3 world_pos,
                                 float4 world_to_u, float4 world_to_v, float base_height)
{
    const float4 p = float4(world_pos, 1.0f);
    const float2 uv = float2(dot(p, world_to_u), dot(p, world_to_v));
    const float receiver_shell = AtmosphereSphereTerm(world_pos,base_height);
    if (!isfinite(receiver_shell) || receiver_shell >= 0.0f || any(!isfinite(uv)) ||
        any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    const float4 solar = atlas.SampleLevel(g_LinearClampSampler, uv, 0);
    if (!all(isfinite(solar.ra)) || solar.a < 0.999f) return 1.0f;
    uint width, height;
    atlas.GetDimensions(width, height);
    const float2 edge_texels = min(uv, 1.0f - uv) * float2(width, height);
    const float edge_width_texels = min(4.0f, 450.0f * min(abs(world_to_u.x) * width, abs(world_to_v.z) * height));
    const float weight = smoothstep(0.0f, max(1e-3f, edge_width_texels), min(edge_texels.x, edge_texels.y));
    return lerp(1.0f, saturate(solar.r), weight);
}
#endif
