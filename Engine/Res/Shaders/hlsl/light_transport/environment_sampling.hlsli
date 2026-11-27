#ifndef AILU_LIGHT_TRANSPORT_ENVIRONMENT_SAMPLING_HLSLI
#define AILU_LIGHT_TRANSPORT_ENVIRONMENT_SAMPLING_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_ENV_INLINE inline
#define LT_ENV_OUT(type) type &
#define LT_ENV_INOUT(type) type &
    LT_ENV_INLINE float EnvironmentAtan2(float y, float x) { return std::atan2(y, x); }
#else
#define LT_ENV_INLINE
#define LT_ENV_OUT(type) out type
#define LT_ENV_INOUT(type) inout type
float EnvironmentAtan2(float y, float x) { return atan2(y, x); }
#endif

LT_ENV_INLINE float3 CubeFaceDirection(uint face, float2 uv)
{
    float3 direction;
    if (face == 0u) direction = float3(1.0f, -uv.y, -uv.x);
    else if (face == 1u) direction = float3(-1.0f, -uv.y, uv.x);
    else if (face == 2u) direction = float3(uv.x, 1.0f, uv.y);
    else if (face == 3u) direction = float3(uv.x, -1.0f, -uv.y);
    else if (face == 4u) direction = float3(uv.x, -uv.y, 1.0f);
    else direction = float3(-uv.x, -uv.y, -1.0f);
    return LT_Normalize(direction);
}

LT_ENV_INLINE void DirectionToCubeFace(float3 direction, LT_ENV_OUT(uint) face, LT_ENV_OUT(float2) uv)
{
    const float3 absolute_direction = float3(LT_Abs(direction.x), LT_Abs(direction.y), LT_Abs(direction.z));
    if (absolute_direction.x >= absolute_direction.y && absolute_direction.x >= absolute_direction.z)
    {
        if (direction.x >= 0.0f) { face = 0u; uv = float2(-direction.z, -direction.y) / absolute_direction.x; }
        else { face = 1u; uv = float2(direction.z, -direction.y) / absolute_direction.x; }
    }
    else if (absolute_direction.y >= absolute_direction.z)
    {
        if (direction.y >= 0.0f) { face = 2u; uv = float2(direction.x, direction.z) / absolute_direction.y; }
        else { face = 3u; uv = float2(direction.x, -direction.z) / absolute_direction.y; }
    }
    else
    {
        if (direction.z >= 0.0f) { face = 4u; uv = float2(direction.x, -direction.y) / absolute_direction.z; }
        else { face = 5u; uv = float2(-direction.x, -direction.y) / absolute_direction.z; }
    }
}

LT_ENV_INLINE float CubeAreaElement(float x, float y)
{
    return EnvironmentAtan2(x * y, LT_Sqrt(x * x + y * y + 1.0f));
}

LT_ENV_INLINE float CubeTexelSolidAngle(uint pixel_x, uint pixel_y, uint resolution)
{
    const float2 lower = (float2(float(pixel_x), float(pixel_y)) / float(resolution)) * 2.0f - float2(1.0f, 1.0f);
    const float2 upper = (float2(float(pixel_x + 1u), float(pixel_y + 1u)) / float(resolution)) * 2.0f - float2(1.0f, 1.0f);
    return CubeAreaElement(upper.x, upper.y) - CubeAreaElement(lower.x, upper.y) -
           CubeAreaElement(upper.x, lower.y) + CubeAreaElement(lower.x, lower.y);
}

LT_ENV_INLINE float EnvironmentTexelJacobian(float2 uv)
{
    const float inverse_length = LT_Rsqrt(1.0f + LT_Dot(uv, uv));
    return inverse_length * inverse_length * inverse_length;
}

LT_ENV_INLINE float EnvironmentCellPdf(float cell_probability, uint resolution, float2 uv)
{
    const float uv_cell_area = 4.0f / (float(resolution) * resolution);
    return cell_probability / LT_Max(uv_cell_area * EnvironmentTexelJacobian(uv), 1e-12f);
}

LT_ENV_INLINE float3 RotateEnvironmentDirection(float3 direction, float rotation)
{
    const float sine = LT_Sin(rotation);
    const float cosine = LT_Cos(rotation);
    return float3(cosine * direction.x - sine * direction.z, direction.y, sine * direction.x + cosine * direction.z);
}

LT_ENV_INLINE float3 InverseRotateEnvironmentDirection(float3 direction, float rotation)
{
    const float sine = LT_Sin(rotation);
    const float cosine = LT_Cos(rotation);
    return float3(cosine * direction.x + sine * direction.z, direction.y, -sine * direction.x + cosine * direction.z);
}

LT_ENV_INLINE float2 EnvironmentFaceUv(uint pixel_x, uint pixel_y, uint resolution, float2 jitter)
{
    return ((float2(float(pixel_x), float(pixel_y)) + jitter) / float(resolution)) * 2.0f - float2(1.0f, 1.0f);
}

LT_ENV_INLINE float3 DecodeDistributionRadiance(float3 radiance)
{
    return LT_Max(radiance, float3(0.0f, 0.0f, 0.0f));
}

LT_ENV_INLINE float EnvironmentLuminance(float3 color)
{
    return LT_Dot(color, float3(0.2126f, 0.7152f, 0.0722f));
}

LT_ENV_INLINE bool EnvironmentUsesSolidAngleFallback(float total_weight) { return total_weight <= 1e-12f; }
LT_ENV_INLINE float EnvironmentCdfValue(float cumulative, float total_weight) { return LT_Min(cumulative / total_weight, 1.0f); }

struct EnvironmentCdfSearch
{
    uint _lower;
    uint _upper;
    float _lower_cdf;
    float _upper_cdf;
};

LT_ENV_INLINE EnvironmentCdfSearch BeginEnvironmentCdfSearch(uint count)
{
    EnvironmentCdfSearch search;
    search._lower = 0u;
    search._upper = count - 1u;
    search._lower_cdf = 0.0f;
    search._upper_cdf = 1.0f;
    return search;
}

LT_ENV_INLINE uint EnvironmentCdfSearchMiddle(EnvironmentCdfSearch search)
{
    return search._lower + (search._upper - search._lower) / 2u;
}

LT_ENV_INLINE void AdvanceEnvironmentCdfSearch(LT_ENV_INOUT(EnvironmentCdfSearch) search, uint middle, float cdf, float target)
{
    if (cdf < target)
    {
        search._lower = middle + 1u;
        search._lower_cdf = cdf;
    }
    else
    {
        search._upper = middle;
        search._upper_cdf = cdf;
    }
}

#undef LT_ENV_INLINE
#undef LT_ENV_OUT
#undef LT_ENV_INOUT
#ifdef __cplusplus
}
#endif
#endif
