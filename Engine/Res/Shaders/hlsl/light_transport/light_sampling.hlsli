#ifndef AILU_LIGHT_TRANSPORT_LIGHT_SAMPLING_HLSLI
#define AILU_LIGHT_TRANSPORT_LIGHT_SAMPLING_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_LIGHT_INLINE inline
#define LT_LIGHT_INOUT(type) type &
#define LT_LIGHT_OUT(type) type &
#else
#define LT_LIGHT_INLINE
#define LT_LIGHT_INOUT(type) inout type
#define LT_LIGHT_OUT(type) out type
#endif

static const uint kLtLightDirectional = 0u;
static const uint kLtLightPoint = 1u;
static const uint kLtLightSpot = 2u;
static const uint kLtLightRectangle = 3u;
static const uint kLtLightTriangle = 4u;
static const float kLtLightEpsilon = 1e-6f;

struct LtLightTriangle
{
    float3 _v0;
    float3 _v1;
    float3 _v2;
    float2 _uv0;
    float2 _uv1;
    float2 _uv2;
};

LT_LIGHT_INLINE LightSample LtEmptyLightSample()
{
#ifdef __cplusplus
    LightSample result{};
#else
    LightSample result = (LightSample)0;
#endif
    return result;
}

LT_LIGHT_INLINE float LtLightRcp(float value)
{
#ifdef __cplusplus
    return 1.0f / value;
#else
    return rcp(value);
#endif
}

LT_LIGHT_INLINE float LtLightLength(float3 value)
{
#ifdef __cplusplus
    return LT_Sqrt(LT_Dot(value, value));
#else
    return length(value);
#endif
}

LT_LIGHT_INLINE float LtLightDistance(float3 left, float3 right)
{
#ifdef __cplusplus
    return LtLightLength(left - right);
#else
    return distance(left, right);
#endif
}

LT_LIGHT_INLINE float LtUniformLightSelectionPmf(uint light_count)
{
    return light_count > 0u ? LtLightRcp(float(light_count)) : 0.0f;
}

LT_LIGHT_INLINE uint LtUniformLightIndex(float random_value, uint light_count)
{
    if (light_count == 0u) return 0u;
    const float safe_random = LT_Min(LT_Max(random_value, 0.0f), 0.99999994f);
    const uint index = uint(safe_random * float(light_count));
    return index < light_count ? index : light_count - 1u;
}

LT_LIGHT_INLINE uint LtAliasBucketIndex(float random_value, uint light_count)
{
    if (light_count == 0u) return 0u;
    const float safe_random = LT_Min(random_value, 0.99999994f);
    const float scaled_random = safe_random * float(light_count);
    const uint index = uint(scaled_random);
    return index < light_count ? index : light_count - 1u;
}

LT_LIGHT_INLINE float LtAliasResidual(float random_value, uint light_count)
{
    const float scaled_random = LT_Min(random_value, 0.99999994f) * float(light_count);
#ifdef __cplusplus
    return scaled_random - std::floor(scaled_random);
#else
    return frac(scaled_random);
#endif
}

LT_LIGHT_INLINE uint LtResolveAliasLightIndex(uint bucket_index, float residual, float alias_probability, uint alias_index)
{
    return residual < alias_probability ? bucket_index : alias_index;
}

LT_LIGHT_INLINE uint LtAliasLightIndex(float random_value, uint light_count, float alias_probability, uint alias_index)
{
    return LtResolveAliasLightIndex(LtAliasBucketIndex(random_value, light_count), LtAliasResidual(random_value, light_count),
                                    alias_probability, alias_index);
}

LT_LIGHT_INLINE float3 LtTriangleLightNormal(LtLightTriangle tri)
{
    return LT_Normalize(LT_Cross(tri._v1 - tri._v0, tri._v2 - tri._v0));
}

LT_LIGHT_INLINE float2 LtTriangleLightUV(LtLightTriangle tri, float2 bary)
{
    const float bary0 = 1.0f - bary.x - bary.y;
    return tri._uv0 * bary0 + tri._uv1 * bary.x + tri._uv2 * bary.y;
}

LT_LIGHT_INLINE LightSample LtSamplePointLight(SampleLightData light, float3 x, float2 u)
{
    LightSample result = LtEmptyLightSample();
    float3 center = light._position;
    float radius = light._radius_or_sun_angle;

    float3 wc = center - x;
    float dist2 = LT_Dot(wc, wc);
    float dist = LT_Sqrt(dist2);

    // inside sphere fallback
    if (dist <= radius)
    {
        float z = 1.0f - 2.0f * u.x;
        float xy = LT_Sqrt(LT_Max(0.0f, 1.0f - z * z));
        float phi = 2.0f * kTransportPi * u.y;

        // Keep point-light PDFs in solid-angle measure for MIS.
        float3 wi = float3(xy * LT_Cos(phi), xy * LT_Sin(phi), z);
        float3 oc = x - center;
        float b = LT_Dot(wi, oc);
        float c = LT_Dot(oc, oc) - radius * radius;
        float h = b * b - c;
        if (h < 0.0f)
            return result;

        float t = -b + LT_Sqrt(h);
        if (t <= 1e-6f)
            return result;

        float3 y = x + t * wi;
        float3 light_normal = LT_Normalize(y - center);

        result._pdf = 1.0f / (4.0f * kTransportPi);
        result._wi = wi;
        result._t = t;
        result._normal = light_normal;
        result._position = y;
        result._pdf_area = result._pdf * LT_Abs(LT_Dot(light_normal, -wi)) / LT_Max(t * t, 1e-6f);
        float irradiance = PointLightDistanceAttenuation(light._position, light._range, x, light._radius_or_sun_angle);
        float solid_angle = PointLightSolidAngle(light._position, light._radius_or_sun_angle, x);
        result._radiance = light._color * irradiance / LT_Max(solid_angle, 1e-6f);
        return result;
    }

    // ===== solid angle sampling =====

    float3 w = wc / dist;
    float sin_theta_max2 = radius * radius / dist2;
    float cos_theta_max = LT_Sqrt(LT_Max(0.0f, 1.0f - sin_theta_max2));

    float cos_theta = 1.0f - u.x * (1.0f - cos_theta_max);
    float sin_theta = LT_Sqrt(LT_Max(0.0f, 1.0f - cos_theta * cos_theta));
    float phi = 2.0f * kTransportPi * u.y;
    float3 local_dir = float3(LT_Cos(phi) * sin_theta, LT_Sin(phi) * sin_theta, cos_theta);

    float3 up = LT_Abs(w.z) < 0.999f ? float3(0.0f, 0.0f, 1.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 tangent = LT_Normalize(LT_Cross(up, w));
    float3 bitangent = LT_Cross(w, tangent);
    float3 wi = LT_Normalize(local_dir.x * tangent + local_dir.y * bitangent + local_dir.z * w);

    float3 oc = x - center;
    float b = LT_Dot(wi, oc);
    float c = LT_Dot(oc, oc) - radius * radius;
    float h = b * b - c;
    if (h < 0.0f)
        return result;

    float t = -b - LT_Sqrt(h);
    float3 y = x + t * wi;
    float3 light_normal = LT_Normalize(y - center);
    float cos_theta_l = LT_Dot(light_normal, -wi);
    if (cos_theta_l <= 0.0f)
        return result;

    result._pdf = 1.0f / (2.0f * kTransportPi * (1.0f - cos_theta_max));
    result._wi = wi;
    result._t = t;
    result._normal = light_normal;
    result._position = y;
    result._pdf_area = result._pdf * cos_theta_l / LT_Max(t * t, 1e-6f);
    float irradiance = PointLightDistanceAttenuation(light._position, light._range, x, light._radius_or_sun_angle);
    float solid_angle = PointLightSolidAngle(light._position, light._radius_or_sun_angle, x);
    result._radiance = light._color * irradiance / LT_Max(solid_angle, 1e-6f);
    return result;
}

LT_LIGHT_INLINE LightSample LtSampleSpotLight(SampleLightData light, float3 x, float2 u)
{
    LightSample result = LtSamplePointLight(light, x, u);
    if (result._pdf <= 0.0f)
        return result;

    float attenuation = SpotLightAngleAttenuation(
        light._position, light._direction, light._light_u.x, light._light_u.y, x);
    if (attenuation <= 0.0f)
    {
        result._radiance = float3(0.0f, 0.0f, 0.0f);
        return result;
    }

    result._radiance *= attenuation;
    return result;
}

LT_LIGHT_INLINE LightSample LtSampleDirectionalLight(SampleLightData light, float2 u)
{
    LightSample result = LtEmptyLightSample();
    float3 light_dir = LT_Normalize(light._direction);
    float one_minus_cos_theta = u.x * DirectionalLightOneMinusCos(light);
    float cos_theta = 1.0f - one_minus_cos_theta;
    float sin_theta = LT_Sqrt(LT_Max(0.0f, one_minus_cos_theta * (2.0f - one_minus_cos_theta)));
    float phi = 2.0f * kTransportPi * u.y;

    const Onb frame = BuildOnb(light_dir);
    float3 tangent = frame._tangent;
    float3 bitangent = frame._bitangent;

    float3 wi = LT_Normalize(
        LT_Cos(phi) * sin_theta * tangent +
        LT_Sin(phi) * sin_theta * bitangent +
        cos_theta * light_dir);

    float sun_solid_angle = DirectionalLightSolidAngle(light);
    result._pdf = 1.0f / sun_solid_angle;
    result._wi = wi;
    result._t = 1e6f; // directional light 没有具体位置，设置一个很大的距离
    result._radiance = light._color / sun_solid_angle;
    return result;
}

// The RNG wrapper historically attenuates at the sampled distance; the explicit-UV wrapper omits range attenuation.
LT_LIGHT_INLINE LightSample LtSampleRectangleLight(SampleLightData light, float3 x, float2 u, bool apply_range_at_sample)
{
    LightSample result = LtEmptyLightSample();
    float3 light_u = light._light_u;
    float3 light_v = light._light_v;
    float3 light_normal = -LT_Normalize(LT_Cross(light_u, light_v));
    u -= float2(0.5f, 0.5f);
    float3 y = light._position + u.x * light_u + u.y * light_v;
    float3 wi = y - x;
    float r2 = LT_Dot(wi, wi);
    float r = LT_Sqrt(r2);
    wi = LT_Normalize(wi);
    float cos_theta_l = LT_Dot(light_normal, -wi);
    float area = LtLightLength(LT_Cross(light_u, light_v));
    result._pdf_area = LtLightRcp(LT_Max(area, 1e-6f));
    result._position = y;
    result._normal = light_normal;
    result._radiance = apply_range_at_sample ? light._color * LightRangeAttenuation(r, light._range) : light._color;
    if (light._is_double_sided)
        cos_theta_l = LT_Abs(cos_theta_l);
    if (cos_theta_l <= 0)
        return result;

    result._pdf = PdfAreaToSolidAngle(result._pdf_area, r2, cos_theta_l);
    result._wi = wi;
    result._t = r;
    return result;
}

LT_LIGHT_INLINE LightSample LtSampleTriangleLight(SampleLightData light, LtLightTriangle tri, float3 x, float2 random_uv)
{
    LightSample result = LtEmptyLightSample();
    float sqrt_r0 = LT_Sqrt(random_uv.x);
    float bary0 = 1.0f - sqrt_r0;
    float bary1 = sqrt_r0 * (1.0f - random_uv.y);
    float bary2 = sqrt_r0 * random_uv.y;

    float3 y = tri._v0 * bary0 + tri._v1 * bary1 + tri._v2 * bary2;
    float3 wi = y - x;
    float r2 = LT_Dot(wi, wi);
    if (r2 <= kLtLightEpsilon)
        return result;

    float r = LT_Sqrt(r2);
    wi /= r;

    float3 light_normal = LtTriangleLightNormal(tri);
    float cos_theta_l = LT_Dot(light_normal, -wi);
    if (light._is_double_sided)
        cos_theta_l = LT_Abs(cos_theta_l);

    float area = 0.5f * LtLightLength(LT_Cross(tri._v1 - tri._v0, tri._v2 - tri._v0));
    result._pdf_area = LtLightRcp(LT_Max(area, 1e-6f));
    result._pdf = cos_theta_l > kLtLightEpsilon ? PdfAreaToSolidAngle(result._pdf_area, r2, cos_theta_l) : 0.0f;
    result._wi = wi;
    result._t = r;
    result._normal = light_normal;
    result._position = y;
    result._uv = tri._uv0 * bary0 + tri._uv1 * bary1 + tri._uv2 * bary2;
    result._radiance = light._color;
    return result;
}

LT_LIGHT_INLINE bool LtHitRectangleLight(SampleLightData light, float3 ray_origin, float3 ray_dir, LT_LIGHT_INOUT(float) t)
{
    float3 p0 = light._position - 0.5f * light._light_u - 0.5f * light._light_v;
    float3 e1 = light._light_u;
    float3 e2 = light._light_v;
    float3 n = -LT_Normalize(LT_Cross(e1, e2));
    float denom = LT_Dot(ray_dir, n);

    if (!light._is_double_sided && denom >= -kLtLightEpsilon)
        return false;

    if (LT_Abs(denom) < kLtLightEpsilon)
        return false;

    float light_t = LT_Dot(p0 - ray_origin, n) / denom;
    if (light_t <= kLtLightEpsilon)
        return false;

    float3 hit = ray_origin + light_t * ray_dir;
    float3 rel = hit - p0;
    float uu = LT_Dot(e1, e1);
    float vv = LT_Dot(e2, e2);
    float uv = LT_Dot(e1, e2);
    float ru = LT_Dot(rel, e1);
    float rv = LT_Dot(rel, e2);
    float det = uu * vv - uv * uv;
    if (LT_Abs(det) < kLtLightEpsilon)
        return false;

    float inv_det = 1.0f / det;
    float a = (ru * vv - rv * uv) * inv_det;
    float b = (rv * uu - ru * uv) * inv_det;

    if (a < 0.0f || a > 1.0f || b < 0.0f || b > 1.0f)
        return false;

    t = light_t;
    return true;
}

LT_LIGHT_INLINE bool LtHitPointLight(SampleLightData light, float3 ray_origin, float3 ray_dir, LT_LIGHT_INOUT(float) t)
{
    // Preserve the production sphere-query algebra and distance result, including the second-root fallback.
    const float3 oc = ray_origin - light._position;
    const float a = LT_Dot(ray_dir, ray_dir);
    const float b = 2.0f * LT_Dot(oc, ray_dir);
    const float c = LT_Dot(oc, oc) - light._radius_or_sun_angle * light._radius_or_sun_angle;
    const float discriminant = b * b - 4.0f * a * c;
    if (discriminant < 0.0f)
    {
        t = 0.0f;
        return false;
    }
    float hit_t = (-b - LT_Sqrt(discriminant)) / (2.0f * a);
    if (hit_t < 0.0f)
        hit_t = (-b + LT_Sqrt(discriminant)) / (2.0f * a);
    const float3 hit = ray_origin + hit_t * ray_dir;
    t = LtLightLength(hit - ray_origin);
    return true;
}

LT_LIGHT_INLINE bool LtHitTriangleLight(SampleLightData light, LtLightTriangle tri, float3 ray_origin, float3 ray_dir,
                                         LT_LIGHT_OUT(float) t, LT_LIGHT_OUT(float2) bary)
{
    const float3 e1 = tri._v1 - tri._v0;
    const float3 e2 = tri._v2 - tri._v0;
    const float3 p = LT_Cross(ray_dir, e2);
    const float det = LT_Dot(p, e1);
    t = 0.0f;
    bary = float2(0.0f, 0.0f);
    if (light._is_double_sided ? LT_Abs(det) < kLtLightEpsilon : det < kLtLightEpsilon)
        return false;
    const float inv_det = 1.0f / det;
    const float3 s = ray_origin - tri._v0;
    bary.x = LT_Dot(p, s) * inv_det;
    if (bary.x < -kLtLightEpsilon || bary.x > 1.0f + kLtLightEpsilon)
        return false;
    const float3 q = LT_Cross(s, e1);
    bary.y = LT_Dot(q, ray_dir) * inv_det;
    if (bary.y < -kLtLightEpsilon || bary.x + bary.y > 1.0f + kLtLightEpsilon)
        return false;
    t = LT_Dot(q, e2) * inv_det;
    return t > kLtLightEpsilon;
}

LT_LIGHT_INLINE float3 LtPointLightRadiance(SampleLightData light, float3 x)
{
    float irradiance = PointLightDistanceAttenuation(light._position, light._range, x, light._radius_or_sun_angle);
    float solid_angle = PointLightSolidAngle(light._position, light._radius_or_sun_angle, x);
    return light._color * irradiance / LT_Max(solid_angle, 1e-6f);
}

LT_LIGHT_INLINE float3 LtEvaluateAnalyticLightRadiance(SampleLightData light, float3 position)
{
    if (light._type == kLtLightRectangle)
        return light._color * LightRangeAttenuation(LtLightDistance(light._position, position), light._range);
    if (light._type == kLtLightSpot)
        return LtPointLightRadiance(light, position) * SpotLightAngleAttenuation(
            light._position, light._direction, light._light_u.x, light._light_u.y, position);
    if (light._type == kLtLightPoint)
        return LtPointLightRadiance(light, position);
    return float3(0.0f, 0.0f, 0.0f);
}

LT_LIGHT_INLINE float LtPdfRectangleLight(SampleLightData light, float3 x, float3 wi)
{
    float3 p0 = light._position - 0.5f * light._light_u - 0.5f * light._light_v;
    float3 light_u = light._light_u;
    float3 light_v = light._light_v;
    float3 light_normal = -LT_Normalize(LT_Cross(light_u, light_v));

    float denom = LT_Dot(wi, light_normal);
    if (!light._is_double_sided && denom >= -kLtLightEpsilon)
        return 0;
    if (LT_Abs(denom) < kLtLightEpsilon)
        return 0;

    float t = LT_Dot(p0 - x, light_normal) / denom;
    if (t <= kLtLightEpsilon)
        return 0;

    float3 y = x + wi * t;
    float3 rel = y - p0;
    float uu = LT_Dot(light_u, light_u);
    float vv = LT_Dot(light_v, light_v);
    float uv = LT_Dot(light_u, light_v);
    float ru = LT_Dot(rel, light_u);
    float rv = LT_Dot(rel, light_v);
    float det = uu * vv - uv * uv;
    if (LT_Abs(det) < kLtLightEpsilon)
        return 0;

    float inv_det = 1.0f / det;
    float a = (ru * vv - rv * uv) * inv_det;
    float b = (rv * uu - ru * uv) * inv_det;
    if (a < 0.0f || a > 1.0f || b < 0.0f || b > 1.0f)
        return 0;

    float cos_theta_l = LT_Dot(light_normal, -wi);
    if (light._is_double_sided)
        cos_theta_l = LT_Abs(cos_theta_l);
    if (cos_theta_l <= 0)
        return 0;

    float area = LtLightLength(LT_Cross(light_u, light_v));
    return PdfAreaToSolidAngle(1.0f / LT_Max(area, 1e-6f), t * t, cos_theta_l);
}

LT_LIGHT_INLINE float LtPdfPointLight(SampleLightData light, float3 x, float3 wi)
{
    float radius = LT_Max(light._radius_or_sun_angle, 1e-6f);
    float3 to_center = light._position - x;
    float dist2_center = LT_Dot(to_center, to_center);
    if (dist2_center <= radius * radius)
        return 1.0f / (4.0f * kTransportPi);

    float light_t;
    if (!LtHitPointLight(light, x, wi, light_t))
        return 0.0f;

    float3 y = x + light_t * wi;
    float3 light_normal = LT_Normalize(y - light._position);
    float cos_theta_l = LT_Dot(light_normal, -wi);
    if (cos_theta_l <= 0.0f)
        return 0.0f;

    float sin_theta_max2 = LT_Saturate(radius * radius / dist2_center);
    float cos_theta_max = LT_Sqrt(LT_Max(0.0f, 1.0f - sin_theta_max2));
    return 1.0f / LT_Max(2.0f * kTransportPi * (1.0f - cos_theta_max), 1e-6f);
}

LT_LIGHT_INLINE float LtPdfTriangleLight(SampleLightData light, LtLightTriangle tri, float3 x, float3 wi)
{
    float light_t = 0.0f;
    float2 bary = float2(0.0f, 0.0f);
    if (!LtHitTriangleLight(light, tri, x, wi, light_t, bary))
        return 0.0f;

    float3 light_normal = LtTriangleLightNormal(tri);
    float cos_theta_l = LT_Dot(light_normal, -wi);
    if (light._is_double_sided)
        cos_theta_l = LT_Abs(cos_theta_l);
    if (cos_theta_l <= kLtLightEpsilon)
        return 0.0f;

    float area = 0.5f * LtLightLength(LT_Cross(tri._v1 - tri._v0, tri._v2 - tri._v0));
    return PdfAreaToSolidAngle(LtLightRcp(LT_Max(area, 1e-6f)), light_t * light_t, cos_theta_l);
}

LT_LIGHT_INLINE float LtPdfDirectionalLight(SampleLightData light, float3 wi)
{
    float3 light_direction = LT_Normalize(light._direction);
    float3 tangent_direction = LT_Cross(light_direction, wi);
    float sine_radius = LT_Sin(DirectionalLightAngularRadius(light));
    if (LT_Dot(light_direction, wi) <= 0.0f || LT_Dot(tangent_direction, tangent_direction) > sine_radius * sine_radius)
        return 0.0f;
    return 1.0f / DirectionalLightSolidAngle(light);
}

LT_LIGHT_INLINE float LtTriangleSurfaceLightPdf(SampleLightData light, LtLightTriangle tri, float3 ray_direction,
                                                 float hit_t, float selection_pmf)
{
    const float3 normal = LtTriangleLightNormal(tri);
    const float light_cos = light._is_double_sided ? LT_Abs(LT_Dot(normal, -ray_direction)) : LT_Dot(normal, -ray_direction);
    const float area = 0.5f * LtLightLength(LT_Cross(tri._v1 - tri._v0, tri._v2 - tri._v0));
    return light_cos > kLtLightEpsilon && area > kLtLightEpsilon ? selection_pmf * hit_t * hit_t / (area * light_cos) : 0.0f;
}

LT_LIGHT_INLINE float LtPdfAnalyticLight(SampleLightData light, float3 position, float3 wi)
{
    if (light._type == kLtLightDirectional) return LtPdfDirectionalLight(light, wi);
    if (light._type == kLtLightRectangle) return LtPdfRectangleLight(light, position, wi);
    if (light._type == kLtLightPoint) return LtPdfPointLight(light, position, wi);
    if (light._type == kLtLightSpot)
    {
        float light_t = 0.0f;
        if (!LtHitPointLight(light, position, wi, light_t)) return 0.0f;
        const float3 hit_position = position + light_t * wi;
        const float angle_attenuation = SpotLightAngleAttenuation(
            light._position, light._direction, light._light_u.x, light._light_u.y, hit_position);
        return angle_attenuation > 0.0f ? LtPdfPointLight(light, position, wi) : 0.0f;
    }
    return 0.0f;
}

LT_LIGHT_INLINE float3 LtDirectionalMissRadiance(SampleLightData light, float light_pdf, float bsdf_pdf,
                                               float selection_pmf, bool carry_mis)
{
    const float mis_weight = carry_mis ? PowerHeuristicThree(bsdf_pdf, light_pdf * selection_pmf, light_pdf) : 1.0f;
    return light._color * light_pdf * mis_weight;
}

#undef LT_LIGHT_INLINE
#undef LT_LIGHT_INOUT
#undef LT_LIGHT_OUT
#ifdef __cplusplus
}
#endif
#endif
