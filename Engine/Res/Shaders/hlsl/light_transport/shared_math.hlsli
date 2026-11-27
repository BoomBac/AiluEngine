#ifndef AILU_LIGHT_TRANSPORT_SHARED_MATH_HLSLI
#define AILU_LIGHT_TRANSPORT_SHARED_MATH_HLSLI

#ifdef __cplusplus
#include "Render/ShaderInteropTypes.h"
#include "Framework/Math/VectorMath.hpp"
#include <cmath>
#include <cstdint>
namespace Ailu::Render::LightTransport
{
    using Ailu::Render::float2;
    using Ailu::Render::float3;
    using Ailu::Render::uint;
#define LT_INLINE inline
#define LT_INOUT(type) type &
    constexpr float kTransportPi = 3.14159265358979323846f;
    LT_INLINE float LT_Sqrt(float value) { return std::sqrt(value); }
    LT_INLINE float LT_Rsqrt(float value) { return 1.0f / std::sqrt(value); }
    LT_INLINE float LT_Sin(float value) { return std::sin(value); }
    LT_INLINE float LT_Cos(float value) { return std::cos(value); }
    LT_INLINE float LT_Pow(float value, float exponent) { return std::pow(value, exponent); }
    LT_INLINE float LT_Abs(float value) { return std::abs(value); }
    LT_INLINE float LT_Max(float left, float right) { return left > right ? left : right; }
    LT_INLINE float LT_Min(float left, float right) { return left < right ? left : right; }
    LT_INLINE float LT_Clamp(float value, float low, float high) { return LT_Min(LT_Max(value, low), high); }
    LT_INLINE float LT_Saturate(float value) { return LT_Clamp(value, 0.0f, 1.0f); }
    LT_INLINE float LT_Dot(float2 left, float2 right) { return left.x * right.x + left.y * right.y; }
    LT_INLINE float LT_Dot(float3 left, float3 right) { return left.x * right.x + left.y * right.y + left.z * right.z; }
    LT_INLINE float3 LT_Cross(float3 left, float3 right)
    {
        return float3(left.y * right.z - left.z * right.y, left.z * right.x - left.x * right.z,
                    left.x * right.y - left.y * right.x);
    }
    LT_INLINE float3 LT_Normalize(float3 value) { return value * LT_Rsqrt(LT_Dot(value, value)); }
    LT_INLINE float3 LT_Reflect(float3 incident, float3 normal) { return incident - normal * (2.0f * LT_Dot(normal, incident)); }
    LT_INLINE float LT_Lerp(float left, float right, float amount) { return left + (right - left) * amount; }
    LT_INLINE float3 LT_Lerp(float3 left, float3 right, float amount) { return left + (right - left) * amount; }
    LT_INLINE float3 LT_Max(float3 left, float3 right)
    {
        return float3(LT_Max(left.x, right.x), LT_Max(left.y, right.y), LT_Max(left.z, right.z));
    }
#else
#define LT_INLINE
#define LT_INOUT(type) inout type
static const float kTransportPi = 3.14159265358979323846f;
float LT_Sqrt(float value) { return sqrt(value); }
float LT_Rsqrt(float value) { return rsqrt(value); }
float LT_Sin(float value) { return sin(value); }
float LT_Cos(float value) { return cos(value); }
float LT_Pow(float value, float exponent) { return pow(value, exponent); }
float LT_Abs(float value) { return abs(value); }
float LT_Max(float left, float right) { return max(left, right); }
float LT_Min(float left, float right) { return min(left, right); }
float LT_Clamp(float value, float low, float high) { return clamp(value, low, high); }
float LT_Saturate(float value) { return saturate(value); }
float LT_Dot(float2 left, float2 right) { return dot(left, right); }
float LT_Dot(float3 left, float3 right) { return dot(left, right); }
float3 LT_Cross(float3 left, float3 right) { return cross(left, right); }
float3 LT_Normalize(float3 value) { return normalize(value); }
float3 LT_Reflect(float3 incident, float3 normal) { return reflect(incident, normal); }
float LT_Lerp(float left, float right, float amount) { return lerp(left, right, amount); }
float3 LT_Lerp(float3 left, float3 right, float amount) { return lerp(left, right, amount); }
float3 LT_Max(float3 left, float3 right) { return max(left, right); }
#endif

struct Onb
{
    float3 _tangent;
    float3 _bitangent;
};

struct RandomState
{
    uint _seed;
};

struct OpaqueMaterial
{
    float3 _albedo;
    float _roughness;
    float _metallic;
};

struct OpaqueBsdfEval
{
    float3 _value;
    float _pdf;
    bool _valid;
};

struct OpaqueBsdfSample
{
    float3 _wi;
    float3 _h;
    float3 _weight;
    float _pdf;
    bool _is_delta;
    bool _valid;
};

struct Material
{
    float3 _albedo;
    float _roughness;
    float _metallic;
    float _anisotropy;
    float _ior;
    float _transmission;
    float _opacity;
    float3 _sigma_a;
    float3 _emission;
    bool _is_glass;
    bool _is_smooth_dielectric;
};

struct TraceContext
{
    Material _mat;
    float _eta;
    float _ior_i;
    float _ior_t;
    uint _lobe;
    float3 _sampled_h;
};

struct SampleLightData
{
    float3 _color;
    uint _type;
    float3 _position;
    float _radius_or_sun_angle;
    float _range;
    float3 _direction;
    float3 _light_u;
    float3 _light_v;
    uint _instance_index;
    uint _tri_index;
    uint _emissive_map;
    bool _is_double_sided;
};

struct LightSample
{
    float3 _wi;
    float _pdf;
    float _pdf_area;
    float3 _normal;
    float _t;
    float3 _radiance;
    float3 _position;
    float2 _uv;
};

LT_INLINE uint PcgHash(uint seed)
{
    const uint state = seed * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

LT_INLINE RandomState InitSampleSeed(uint stable_id, uint sample_index, uint seed)
{
    RandomState state;
    state._seed = stable_id * 1973u + sample_index * 26699u + seed * 104729u;
    return state;
}

LT_INLINE float SampleUnit(LT_INOUT(uint) seed)
{
    seed = PcgHash(seed);
    return float(seed) / 4294967296.0f;
}

LT_INLINE float SampleUnit(LT_INOUT(RandomState) state)
{
    return SampleUnit(state._seed);
}

LT_INLINE Onb BuildOnb(float3 normal)
{
    const float sign = normal.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (sign + normal.z);
    const float b = normal.x * normal.y * a;
    Onb frame;
    frame._tangent = float3(1.0f + sign * normal.x * normal.x * a, sign * b, -sign * normal.x);
    frame._bitangent = float3(b, sign + normal.y * normal.y * a, -normal.y);
    return frame;
}

LT_INLINE float3 SampleCosineHemisphere(float3 normal, float2 sample_uv)
{
    const float radius = LT_Sqrt(sample_uv.x);
    const float phi = 2.0f * kTransportPi * sample_uv.y;
    const float local_x = radius * LT_Cos(phi);
    const float local_y = radius * LT_Sin(phi);
    const float local_z = LT_Sqrt(LT_Max(0.0f, 1.0f - sample_uv.x));
    const Onb frame = BuildOnb(normal);
    return LT_Normalize(frame._tangent * local_x + frame._bitangent * local_y + normal * local_z);
}

LT_INLINE float PdfCosineHemisphere(float cosine)
{
    return LT_Saturate(cosine) / kTransportPi;
}

LT_INLINE float PowerHeuristic(float pdf_a, float pdf_b)
{
    const float a_squared = pdf_a * pdf_a;
    const float b_squared = pdf_b * pdf_b;
    return a_squared / LT_Max(a_squared + b_squared, 1e-6f);
}

LT_INLINE float PowerHeuristicThree(float technique_pdf, float other_pdf, float third_pdf)
{
    const float scale = LT_Max(technique_pdf, LT_Max(other_pdf, third_pdf));
    if (scale <= 0.0f)
        return 0.0f;
    const float a = technique_pdf / scale;
    const float b = other_pdf / scale;
    const float c = third_pdf / scale;
    return a * a / (a * a + b * b + c * c);
}

LT_INLINE float RoughnessToAlpha(float roughness)
{
    return LT_Max(roughness * roughness, 1e-6f);
}

LT_INLINE float DPathGGX(float alpha, float3 n, float3 h)
{
    const float alpha_squared = alpha * alpha;
    const float nh = LT_Dot(n, h);
    const float3 tangent_h = LT_Cross(n, h);
    const float denominator = LT_Dot(tangent_h, tangent_h) + alpha_squared * nh * nh;
    return alpha_squared / (kTransportPi * denominator * denominator);
}

LT_INLINE float PdfGGX_VNDF(float alpha, float dot_nh, float dot_vh, float dot_nv)
{
    const float nh = LT_Saturate(dot_nh);
    const float vh = LT_Max(LT_Saturate(dot_vh), 1e-4f);
    const float nv = LT_Max(LT_Saturate(dot_nv), 1e-4f);
    const float a = LT_Max(alpha, 1e-6f);
    const float distribution = a * a / (kTransportPi * LT_Pow(LT_Max(1.0f - nh * nh, 0.0f) + a * a * nh * nh, 2.0f));
    const float smith_g1 = 2.0f * nv / (nv + LT_Sqrt(a * a + nv * nv - a * a * nv * nv));
    return distribution * smith_g1 / (4.0f * nv);
}

LT_INLINE float SmithG1GGX(float dot_nv, float alpha)
{
    const float n_dot_v = dot_nv;
    const float a_squared = alpha * alpha;
    const float b = n_dot_v * n_dot_v;
    return 2.0f * n_dot_v / (n_dot_v + LT_Sqrt(a_squared + b - a_squared * b));
}

LT_INLINE float3 FresnelSchlick(float3 f0, float f90, float cos_theta)
{
    const float complement = 1.0f - cos_theta;
    const float factor = complement * complement * complement * complement * complement;
    const float3 f90_rgb = float3(f90, f90, f90);
    return f0 + (f90_rgb - f0) * factor;
}

LT_INLINE float PdfAreaToSolidAngle(float pdf_area, float distance_squared, float cos_light)
{
    if (pdf_area <= 0.0f || distance_squared <= 1e-6f || cos_light <= 0.0f)
        return 0.0f;
    return pdf_area * distance_squared / cos_light;
}

LT_INLINE float LightRangeAttenuation(float light_distance, float light_range)
{
    if (light_range <= 0.0f)
        return 1.0f;
    const float normalized_distance = light_distance / light_range;
    if (normalized_distance >= 1.0f)
        return 0.0f;
    const float attenuation = LT_Saturate(1.0f - LT_Pow(normalized_distance, 4.0f));
    return attenuation * attenuation;
}

LT_INLINE float PdfSolidAngleToArea(float pdf_omega, float distance_squared, float cos_light)
{
    if (pdf_omega <= 0.0f || distance_squared <= 1e-6f || cos_light <= 0.0f)
        return 0.0f;
    return pdf_omega * cos_light / distance_squared;
}

LT_INLINE float PointLightDistanceAttenuation(float3 light_position, float light_range, float3 position, float source_radius = 0.01f)
{
    const float3 to_light = light_position - position;
    const float distance_squared = LT_Dot(to_light, to_light);
    const float distance_to_center = LT_Sqrt(distance_squared);
    const float radius = LT_Max(source_radius, 1e-4f);
    const float clamped_distance_squared = LT_Max(distance_squared, radius * radius);
    return LightRangeAttenuation(distance_to_center, light_range) / clamped_distance_squared;
}

LT_INLINE float PointLightSolidAngle(float3 light_position, float light_radius, float3 position)
{
    const float3 to_light = light_position - position;
    const float distance_squared = LT_Dot(to_light, to_light);
    const float radius = LT_Max(light_radius, 1e-6f);
    if (distance_squared <= radius * radius)
        return 4.0f * kTransportPi;
    const float sin_theta_max_squared = LT_Saturate(radius * radius / distance_squared);
    const float cos_theta_max = LT_Sqrt(LT_Max(0.0f, 1.0f - sin_theta_max_squared));
    return 2.0f * kTransportPi * (1.0f - cos_theta_max);
}

LT_INLINE float SpotLightAngleAttenuation(float3 light_position, float3 light_direction, float angle_scale, float angle_offset,
                                          float3 position)
{
    const float3 light_to_surface = LT_Normalize(position - light_position);
    const float cosine = LT_Dot(LT_Normalize(light_direction), light_to_surface);
    const float attenuation = LT_Saturate(cosine * angle_scale + angle_offset);
    return attenuation * attenuation;
}

LT_INLINE float DirectionalLightAngularRadius(SampleLightData light)
{
    return LT_Max(light._radius_or_sun_angle, 1e-4f) * (kTransportPi / 180.0f);
}

LT_INLINE float DirectionalLightOneMinusCos(SampleLightData light)
{
    const float sine = LT_Sin(0.5f * DirectionalLightAngularRadius(light));
    return 2.0f * sine * sine;
}

LT_INLINE float DirectionalLightSolidAngle(SampleLightData light)
{
    return 2.0f * kTransportPi * DirectionalLightOneMinusCos(light);
}

LT_INLINE float3 SampleGGX(float3 n, float alpha, float u1, float u2)
{
    const float a_squared = alpha * alpha;
    const float denominator = (1.0f - u1) + a_squared * u1;
    const float cos_theta = LT_Sqrt(LT_Max(0.0f, (1.0f - u1) / denominator));
    const float sin_theta = LT_Sqrt(LT_Max(0.0f, a_squared * u1 / denominator));
    const float phi = 2.0f * kTransportPi * u2;
    const Onb frame = BuildOnb(n);
    return LT_Normalize(frame._tangent * (sin_theta * LT_Cos(phi)) + frame._bitangent * (sin_theta * LT_Sin(phi)) + n * cos_theta);
}

LT_INLINE float3 SampleGGXVndf(float3 n, float3 wo, float alpha, float u1, float u2)
{
    const Onb frame = BuildOnb(n);
    const float3 view = float3(LT_Dot(wo, frame._tangent), LT_Dot(wo, frame._bitangent), LT_Dot(wo, n));
    const float3 stretched_view = LT_Normalize(float3(alpha * view.x, alpha * view.y, view.z));
    const float2 stretched_xy = float2(stretched_view.x, stretched_view.y);
    const float length_squared = LT_Dot(stretched_xy, stretched_xy);
    float3 tangent = length_squared > 0.0f
        ? float3(-stretched_view.y, stretched_view.x, 0.0f) * LT_Rsqrt(length_squared) : float3(1.0f, 0.0f, 0.0f);
    const float3 bitangent = LT_Cross(stretched_view, tangent);
    const float radius = LT_Sqrt(LT_Saturate(u1));
    const float phi = 2.0f * kTransportPi * u2;
    const float t1 = radius * LT_Cos(phi);
    float t2 = radius * LT_Sin(phi);
    const float blend = 0.5f * (1.0f + stretched_view.z);
    const float disk_y = LT_Sqrt(LT_Max(0.0f, 1.0f - t1 * t1));
    t2 = LT_Lerp(disk_y, t2, blend);
    const float normal_z = LT_Sqrt(LT_Max(0.0f, 1.0f - t1 * t1 - t2 * t2));
    const float3 normal = tangent * t1 + bitangent * t2 + stretched_view * normal_z;
    const float3 h = LT_Normalize(float3(alpha * normal.x, alpha * normal.y, LT_Max(0.0f, normal.z)));
    return LT_Normalize(frame._tangent * h.x + frame._bitangent * h.y + n * h.z);
}

#ifdef __cplusplus
}
#endif

#undef LT_INOUT
#undef LT_INLINE
#endif
