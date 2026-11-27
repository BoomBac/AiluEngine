#ifndef AILU_LIGHT_TRANSPORT_LIGHTING_CASES_HLSLI
#define AILU_LIGHT_TRANSPORT_LIGHTING_CASES_HLSLI

#include "../Engine/Res/Shaders/hlsl/light_transport/environment_sampling.hlsli"
#include "../Engine/Res/Shaders/hlsl/light_transport/light_sampling.hlsli"

#ifdef __cplusplus
namespace LightingProbe
{
using namespace Ailu::Render::LightTransport;
using ProbeVec4 = Ailu::Math::Vector4f;
#define LP_INLINE inline
#define LP_ZERO(type) type{}
#else
typedef float4 ProbeVec4;
#define LP_INLINE
#define LP_ZERO(type) (type)0
#endif

static const uint kLightingProbeCount = 100u;
static const uint kLightingCubeProbeCount = 98u;
static const uint kLightingCubeResolution = 4u;

LP_INLINE ProbeVec4 LightingCubeTexel(uint face, uint x, uint y)
{
    return ProbeVec4(0.0625f + float(face) * 0.125f + float(x) * 0.015625f,
                     0.125f + float(y) * 0.0625f + float(face) * 0.015625f,
                     0.875f - float(face) * 0.0625f - float(x) * 0.03125f - float(y) * 0.015625f, 1.0f);
}

LP_INLINE float3 LightingCubeProbeDirection(uint index)
{
    if (index < 6u)
        return CubeFaceDirection(index, float2(0.0f, 0.0f));
    const float3 edges[12] = {float3(1.0f, 1.0f, 0.0f), float3(1.0f, -1.0f, 0.0f), float3(-1.0f, 1.0f, 0.0f), float3(-1.0f, -1.0f, 0.0f),
                            float3(1.0f, 0.0f, 1.0f), float3(1.0f, 0.0f, -1.0f), float3(-1.0f, 0.0f, 1.0f), float3(-1.0f, 0.0f, -1.0f),
                            float3(0.0f, 1.0f, 1.0f), float3(0.0f, 1.0f, -1.0f), float3(0.0f, -1.0f, 1.0f), float3(0.0f, -1.0f, -1.0f)};
    if (index < 18u)
        return LT_Normalize(edges[index - 6u]);
    if (index < 26u)
    {
        const uint corner = index - 18u;
        return LT_Normalize(float3((corner & 1u) != 0u ? 1.0f : -1.0f, (corner & 2u) != 0u ? 1.0f : -1.0f,
                                 (corner & 4u) != 0u ? 1.0f : -1.0f));
    }
    if (index < 74u)
    {
        const uint edge = (index - 26u) / 4u;
        const uint variation = (index - 26u) % 4u;
        const float offsets[4] = {0.999f, 0.9999f, 1.0001f, 1.001f};
        float3 direction = edges[edge];
        if (direction.x != 0.0f) direction.x *= offsets[variation];
        else direction.y *= offsets[variation];
        return LT_Normalize(direction);
    }
    const uint face = (index - 74u) / 4u;
    const uint point_index = (index - 74u) % 4u;
    return CubeFaceDirection(face, float2((point_index & 1u) != 0u ? 0.37f : -0.37f, (point_index & 2u) != 0u ? 0.63f : -0.63f));
}

LP_INLINE SampleLightData MakeProbeLight(uint type)
{
    SampleLightData light = LP_ZERO(SampleLightData);
    light._color = float3(2.0f, 3.0f, 4.0f);
    light._type = type;
    light._position = float3(0.0f, 0.0f, 2.0f);
    light._direction = type == kLtLightDirectional ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 0.0f, -1.0f);
    light._radius_or_sun_angle = type == kLtLightDirectional ? 0.2f : 0.5f;
    light._range = 10.0f;
    light._light_u = type == kLtLightSpot ? float3(10.0f, -9.0f, 0.0f) : float3(2.0f, 0.0f, 0.0f);
    light._light_v = float3(0.0f, 2.0f, 0.0f);
    light._is_double_sided = false;
    return light;
}

LP_INLINE LtLightTriangle MakeProbeTriangle()
{
    LtLightTriangle triangle_data;
    triangle_data._v0 = float3(-1.0f, -1.0f, 2.0f);
    triangle_data._v1 = float3(0.0f, 1.0f, 2.0f);
    triangle_data._v2 = float3(1.0f, -1.0f, 2.0f);
    triangle_data._uv0 = float2(0.0f, 0.0f);
    triangle_data._uv1 = float2(0.5f, 1.0f);
    triangle_data._uv2 = float2(1.0f, 0.0f);
    return triangle_data;
}

LP_INLINE ProbeVec4 EvaluateLightingProbe(uint index)
{
    const float2 face_uv = float2(0.25f, -0.5f);
    if (index < 6u)
    {
        const float3 direction = CubeFaceDirection(index, face_uv);
        return ProbeVec4(direction.x, direction.y, direction.z, float(index));
    }
    if (index < 12u)
    {
        uint face;
        float2 uv;
        DirectionToCubeFace(CubeFaceDirection(index - 6u, face_uv), face, uv);
        return ProbeVec4(float(face), uv.x, uv.y, EnvironmentTexelJacobian(uv));
    }
    if (index < 18u)
        return ProbeVec4(CubeTexelSolidAngle(0u, 0u, 1u), EnvironmentCellPdf(1.0f / 6.0f, 1u, face_uv),
                         EnvironmentLuminance(float3(2.0f, 3.0f, 4.0f)), float(index - 12u));
    if (index < 22u)
    {
        const float rotation = float(index - 17u) * kTransportPi * 0.5f;
        const float3 original = LT_Normalize(float3(0.2f, 0.7f, 0.3f));
        const float3 direction = InverseRotateEnvironmentDirection(RotateEnvironmentDirection(original, rotation), rotation);
        return ProbeVec4(direction.x, direction.y, direction.z, rotation);
    }
    if (index < 32u)
    {
        const float targets[10] = {0.0f, 0.05f, 0.1f, 0.11f, 0.2f, 0.4f, 0.41f, 0.75f, 0.99f, 1.0f};
        const float cdf[3] = {0.1f, 0.4f, 1.0f};
        const float target = targets[index - 22u];
        EnvironmentCdfSearch search = BeginEnvironmentCdfSearch(3u);
        while (search._lower < search._upper)
        {
            const uint middle = EnvironmentCdfSearchMiddle(search);
            AdvanceEnvironmentCdfSearch(search, middle, cdf[middle], target);
        }
        return ProbeVec4(float(search._lower), search._lower_cdf, search._upper_cdf, target);
    }
    if (index < 52u)
    {
        const uint type = (index - 32u) / 4u;
        const uint record = (index - 32u) % 4u;
        const SampleLightData light = MakeProbeLight(type);
        const LtLightTriangle triangle_data = MakeProbeTriangle();
        const float3 position = float3(0.0f, 0.0f, 0.0f);
        const float2 sample_uv = float2(0.37f, 0.61f);
        LightSample sample = LP_ZERO(LightSample);
        if (type == kLtLightDirectional) sample = LtSampleDirectionalLight(light, sample_uv);
        else if (type == kLtLightPoint) sample = LtSamplePointLight(light, position, sample_uv);
        else if (type == kLtLightSpot) sample = LtSampleSpotLight(light, position, sample_uv);
        else if (type == kLtLightRectangle) sample = LtSampleRectangleLight(light, position, sample_uv, true);
        else sample = LtSampleTriangleLight(light, triangle_data, position, sample_uv);
        if (record == 0u) return ProbeVec4(sample._wi.x, sample._wi.y, sample._wi.z, sample._pdf);
        if (record == 1u) return ProbeVec4(sample._radiance.x, sample._radiance.y, sample._radiance.z, sample._t);
        if (record == 2u) return ProbeVec4(sample._position.x, sample._position.y, sample._position.z, sample._pdf_area);
        float pdf;
        if (type == kLtLightDirectional) pdf = LtPdfDirectionalLight(light, sample._wi);
        else if (type == kLtLightPoint || type == kLtLightSpot) pdf = LtPdfPointLight(light, position, sample._wi);
        else if (type == kLtLightRectangle) pdf = LtPdfRectangleLight(light, position, sample._wi);
        else pdf = LtPdfTriangleLight(light, triangle_data, position, sample._wi);
        return ProbeVec4(sample._normal.x, sample._normal.y, sample._normal.z, pdf);
    }
    if (index < 68u)
    {
        const float random_value = (float(index - 52u) + 0.25f) / 16.0f;
        const uint bucket = LtAliasBucketIndex(random_value, 3u);
        const float alias_probability = bucket == 0u ? 0.3f : bucket == 1u ? 0.9f : 1.0f;
        const uint selected = LtAliasLightIndex(random_value, 3u, alias_probability, 2u);
        const float pmf = selected == 0u ? 0.1f : selected == 1u ? 0.3f : 0.6f;
        return ProbeVec4(float(selected), pmf, float(bucket), random_value);
    }
    if (index < 84u)
    {
        const float random_value = (float(index - 68u) - 1.0f) / 14.0f;
        return ProbeVec4(float(LtUniformLightIndex(random_value, 3u)), LtUniformLightSelectionPmf(3u), random_value, 0.0f);
    }
    const uint pixel = index - 84u;
    const float2 uv = float2((float(pixel % 4u) + 0.5f) * 0.5f - 1.0f, (float(pixel / 4u) + 0.5f) * 0.5f - 1.0f);
    const float3 decoded = DecodeDistributionRadiance(float3(-1.0f, float(pixel) * 0.25f, 2.0f));
    return ProbeVec4(CubeTexelSolidAngle(pixel % 4u, pixel / 4u, 4u), EnvironmentTexelJacobian(uv), decoded.y, decoded.x);
}

#undef LP_INLINE
#undef LP_ZERO
#ifdef __cplusplus
}
#endif
#endif
