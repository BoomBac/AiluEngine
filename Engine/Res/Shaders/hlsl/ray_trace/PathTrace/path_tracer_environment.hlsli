#ifndef PATH_TRACER_ENVIRONMENT_HLSLI
#define PATH_TRACER_ENVIRONMENT_HLSLI

#include "../rt_common.hlsli"
#include "../sampling.hlsli"
#include "../../sampler.hlsli"
#include "../../light_transport/environment_sampling.hlsli"
#define PATH_TRACER_ENVIRONMENT_BINDINGS
#include "path_tracer_bindings.hlsli"

float3 EvaluateEnvironmentRadiance(float3 direction);
float3 RotatePathEnvironmentDirection(float3 direction);

struct EnvironmentSample
{
    float3 _direction;
    float3 _radiance;
    float _pdf;
};

float CubeTexelSolidAngle(uint2 pixel, uint resolution)
{
    return CubeTexelSolidAngle(pixel.x, pixel.y, resolution);
}

float3 InverseRotatePathEnvironmentDirection(float3 direction)
{
#if defined(DXR)
    const float rotation = g_perSceneData.g_EnvironmentRotation;
#else
    const float rotation = g_EnvironmentRotation;
#endif
    return InverseRotateEnvironmentDirection(direction, rotation);
}

uint2 EnvironmentDistributionTexel(uint index, uint resolution, uint width)
{
    return uint2(index % width, index / width);
}

float PdfEnvironment(float3 world_direction)
{
    uint width, height;
    _EnvironmentDistribution.GetDimensions(width, height);
    uint resolution = height;
    if (resolution == 0u || width != resolution * 6u)
        return 1.0f / (4.0f * PI);

    uint face;
    float2 uv;
    DirectionToCubeFace(RotatePathEnvironmentDirection(normalize(world_direction)), face, uv);
    uint2 pixel = min((uint2)((uv * 0.5f + 0.5f) * resolution), resolution - 1u);
    uint index = face * resolution * resolution + pixel.y * resolution + pixel.x;
    uint2 cdf_texel = EnvironmentDistributionTexel(index, resolution, width);
    float4 distribution = _EnvironmentDistribution.Load(int3(cdf_texel, 0));
    float previous_cdf = 0.0f;
    if (index > 0u)
    {
        uint2 previous_texel = EnvironmentDistributionTexel(index - 1u, resolution, width);
        previous_cdf = _EnvironmentDistribution.Load(int3(previous_texel, 0)).x;
    }
    float cell_probability = max(distribution.x - previous_cdf, 0.0f);
    return EnvironmentCellPdf(cell_probability, resolution, uv);
}

EnvironmentSample SampleEnvironment(inout RandomCtx random_ctx)
{
    EnvironmentSample sample = (EnvironmentSample)0;
    uint width, height;
    _EnvironmentDistribution.GetDimensions(width, height);
    uint resolution = height;
    if (resolution == 0u || width != resolution * 6u)
    {
        float z = 1.0f - 2.0f * rand(random_ctx);
        float phi = 2.0f * PI * rand(random_ctx);
        float radius = sqrt(max(0.0f, 1.0f - z * z));
        sample._direction = float3(radius * cos(phi), z, radius * sin(phi));
        sample._pdf = 1.0f / (4.0f * PI);
        sample._radiance = EvaluateEnvironmentRadiance(sample._direction);
        return sample;
    }

    uint count = 6u * resolution * resolution;
    float target = rand(random_ctx);
    EnvironmentCdfSearch search = BeginEnvironmentCdfSearch(count);
    [loop]
    while (search._lower < search._upper)
    {
        uint middle = EnvironmentCdfSearchMiddle(search);
        float cdf = _EnvironmentDistribution.Load(int3(EnvironmentDistributionTexel(middle, resolution, width), 0)).x;
        AdvanceEnvironmentCdfSearch(search, middle, cdf, target);
    }

    uint index = search._lower;
    uint2 pixel = uint2(index % resolution, (index / resolution) % resolution);
    uint face = index / (resolution * resolution);
    float2 face_uv = EnvironmentFaceUv(pixel.x, pixel.y, resolution, rand2(random_ctx));
    sample._direction = InverseRotatePathEnvironmentDirection(CubeFaceDirection(face, face_uv));
    sample._pdf = EnvironmentCellPdf(max(search._upper_cdf - search._lower_cdf, 0.0f), resolution, face_uv);
    sample._radiance = EvaluateEnvironmentRadiance(sample._direction);
    return sample;
}

float EnvironmentDistributionWeight(uint index, uint resolution)
{
    uint face = index / (resolution * resolution);
    uint local_index = index % (resolution * resolution);
    uint2 pixel = uint2(local_index % resolution, local_index / resolution);
    float2 uv = EnvironmentFaceUv(pixel.x, pixel.y, resolution, float2(0.5f, 0.5f));
    float3 radiance = DecodeDistributionRadiance(
        _EnvironmentSky.SampleLevel(g_LinearClampSampler, CubeFaceDirection(face, uv), 0.0f).rgb);
    return EnvironmentLuminance(radiance) * CubeTexelSolidAngle(pixel, resolution);
}

#if defined(PATH_TRACER_ENVIRONMENT_CDF) && !defined(DXR)
[numthreads(8, 8, 1)]
void BuildEnvironmentWeights(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    uint width, height;
    _EnvironmentDistributionOutput.GetDimensions(width, height);
    uint2 output_pixel = dispatch_thread_id.xy;
    if (output_pixel.x >= width || output_pixel.y >= height)
        return;
    uint resolution = height;
    uint index = output_pixel.y * width + output_pixel.x;
    uint face = index / (resolution * resolution);
    uint local_index = index % (resolution * resolution);
    uint2 pixel = uint2(local_index % resolution, local_index / resolution);
    float solid_angle = CubeTexelSolidAngle(pixel, resolution);
    float weight = EnvironmentDistributionWeight(index, resolution);
    _EnvironmentDistributionOutput[output_pixel] = float4(0.0f, weight, solid_angle, (float)face);
}

[numthreads(1, 1, 1)]
void BuildEnvironmentCDF(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    if (any(dispatch_thread_id != 0u))
        return;
    uint width, height;
    _EnvironmentDistributionOutput.GetDimensions(width, height);
    uint resolution = height;
    uint count = 6u * resolution * resolution;
    float total_weight = 0.0f;
    [loop]
    for (uint weight_index = 0u; weight_index < count; ++weight_index)
    {
        uint2 texel = EnvironmentDistributionTexel(weight_index, resolution, width);
        total_weight += _EnvironmentDistributionOutput[texel].y;
    }
    const bool use_solid_angle_fallback = EnvironmentUsesSolidAngleFallback(total_weight);
    if (use_solid_angle_fallback)
        total_weight = 4.0f * PI;
    float cumulative = 0.0f;
    [loop]
    for (uint output_index = 0u; output_index < count; ++output_index)
    {
        uint2 output_pixel = EnvironmentDistributionTexel(output_index, resolution, width);
        float4 distribution = _EnvironmentDistributionOutput[output_pixel];
        float weight = use_solid_angle_fallback ? distribution.z : distribution.y;
        // Normalize the accumulated weights once. Summing normalized increments can overshoot 1
        // under high dynamic range and make the forced final CDF entry decrease.
        cumulative += weight;
        distribution.x = EnvironmentCdfValue(cumulative, total_weight);
        _EnvironmentDistributionOutput[output_pixel] = distribution;
    }
    _EnvironmentDistributionOutput[uint2(width - 1u, height - 1u)].x = 1.0f;
}
#endif

float3 RotatePathEnvironmentDirection(float3 direction)
{
#if defined(DXR)
    const float rotation = g_perSceneData.g_EnvironmentRotation;
#else
    const float rotation = g_EnvironmentRotation;
#endif
    return RotateEnvironmentDirection(direction, rotation);
}

float GetPathEnvironmentIntensity()
{
#if defined(DXR)
    return g_perSceneData.g_EnvironmentIntensity;
#else
    return g_EnvironmentIntensity;
#endif
}

float3 EvaluateEnvironmentRadiance(float3 direction)
{
    direction = RotatePathEnvironmentDirection(normalize(direction));
    return _EnvironmentSky.SampleLevel(g_LinearClampSampler, direction, 0.0f).rgb *
           GetPathEnvironmentIntensity();
}

#endif // PATH_TRACER_ENVIRONMENT_HLSLI
