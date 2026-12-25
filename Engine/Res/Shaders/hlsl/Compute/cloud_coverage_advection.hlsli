#ifndef AILU_CLOUD_COVERAGE_ADVECTION_HLSLI
#define AILU_CLOUD_COVERAGE_ADVECTION_HLSLI

uint CloudCoverageHash(int2 cell)
{
    // Intentional uint overflow: continuous non-periodic value noise in world metres.
    uint h = asuint(cell.x) * 0x8da6b343u ^ asuint(cell.y) * 0xd8163841u ^ 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return h;
}

float CloudCoverageCell(int2 cell)
{
    return float(CloudCoverageHash(cell) & 0x00ffffffu) / 16777215.0;
}

float CloudCoverageValueNoise(float2 p)
{
    const float2 cell = floor(p);
    const int2 i = int2(cell);
    const float2 f = p - cell;
    const float2 s = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(CloudCoverageCell(i), CloudCoverageCell(i + int2(1, 0)), s.x),
                lerp(CloudCoverageCell(i + int2(0, 1)), CloudCoverageCell(i + int2(1, 1)), s.x), s.y);
}

float CloudCoverageFallback(float2 advected_xz)
{
    const float macro = CloudCoverageValueNoise(advected_xz / 11500.0);
    const float detail = CloudCoverageValueNoise(advected_xz / 5200.0 + float2(13.2, 29.1));
    // Sparse background. This is synthetic weather, not extrapolated NOAA observations.
    return 0.55 * smoothstep(0.35, 0.78, lerp(macro, detail, 0.25));
}

float2 CloudWeatherAtlasTileUv(float2 uv, float tile)
{
    // Two 128x128 tiles, no bilinear crossing over their shared seam.
    const float2 bounded = clamp(uv, 0.5 / 128.0, 1.0 - 0.5 / 128.0);
    return float2((bounded.x + tile) * 0.5, bounded.y);
}

float EvalAdvectedCloudCoverage(Texture2D<float4> weather, SamplerState clamp_sampler,
                                float2 advected_xz, float4 world_bounds, bool flow_atlas)
{
    if (!all(isfinite(world_bounds)) || any(world_bounds.zw <= 0.0))
        return 0.0;
    const float2 uv = (advected_xz - world_bounds.xy) * world_bounds.zw;
    const float2 edge_metres = min(uv, 1.0 - uv) / world_bounds.zw;
    [branch]
    if (any(edge_metres <= 0.0))
        return CloudCoverageFallback(advected_xz);
    const float observed = saturate(weather.SampleLevel(clamp_sampler, flow_atlas ? CloudWeatherAtlasTileUv(uv, 0.0) : uv, 0.0).r);
    const float fade_metres = min(2300.0, 0.16 / max(world_bounds.z, world_bounds.w));
    [branch]
    if (all(edge_metres >= fade_metres * 1.35))
        return observed;
    // Vary the feather width, not the weather coordinates. Avoid an obvious soft rectangle.
    const float feather_noise = CloudCoverageValueNoise(advected_xz / 3100.0 + float2(41.3, -24.8));
    const float varied_width = fade_metres * lerp(0.65, 1.35, feather_noise);
    const float2 axis_weight = smoothstep(0.0, varied_width, edge_metres);
    const float observed_weight = axis_weight.x * axis_weight.y;
    [branch]
    if (observed_weight >= 1.0)
        return observed;
    return lerp(CloudCoverageFallback(advected_xz), observed, observed_weight);
}

// Fixed world-space paint coefficients: RG = (retain base, add coverage), neutral = (1, 0).
// Sequential brush lerps can be baked without baking the moving base underneath.
float ApplyAnchoredCloudPaint(float moving_coverage, float2 paint_coefficients)
{
    return saturate(moving_coverage * paint_coefficients.x + paint_coefficients.y);
}

#endif
