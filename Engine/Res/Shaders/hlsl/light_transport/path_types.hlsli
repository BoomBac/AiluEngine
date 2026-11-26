#ifndef AILU_LIGHT_TRANSPORT_PATH_TYPES_HLSLI
#define AILU_LIGHT_TRANSPORT_PATH_TYPES_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#endif

static const UInt kLtPathMiss = 0u;
static const UInt kLtPathAnalyticLight = 1u;
static const UInt kLtPathSurface = 2u;

struct LtPathHit
{
    UInt _kind;
    UInt _surface_token;
    UInt _light_index;
    float _distance;
    float _light_pdf;
    float _opacity;
    Vec3 _position;
    Vec3 _geometric_normal;
    Vec3 _shading_normal;
    Vec3 _albedo;
    Vec3 _radiance;
    Vec3 _emission;
    bool _is_glass;
    bool _is_emissive_light;
    UInt _front_face;
};

struct LtPathScatterStep
{
    Vec3 _direct_lighting;
    Vec3 _ray_origin;
    Vec3 _ray_direction;
    Vec3 _throughput_weight;
    Vec3 _next_medium_sigma_a;
    float _bsdf_pdf;
    bool _valid;
    bool _carry_mis;
    bool _is_delta;
    bool _is_transmission;
};

struct LtPathIntegratorState
{
    Vec3 _ray_origin;
    Vec3 _ray_direction;
    Vec3 _throughput;
    Vec3 _radiance;
    Vec3 _direct_radiance;
    Vec3 _indirect_radiance;
    Vec3 _medium_sigma_a;
    Vec3 _first_hit_albedo;
    Vec3 _first_hit_normal;
    float _first_hit_coverage;
    float _previous_bsdf_pdf;
    UInt _depth;
    UInt _scatter_count;
    bool _has_previous_bsdf_sample;
};

struct LtPathIntegratorResult
{
    Vec3 _radiance;
    Vec3 _direct_radiance;
    Vec3 _indirect_radiance;
    Vec3 _first_hit_albedo;
    Vec3 _first_hit_normal;
    float _first_hit_coverage;
    UInt _scatter_count;
};

#ifdef __cplusplus
}
#endif

#endif // AILU_LIGHT_TRANSPORT_PATH_TYPES_HLSLI
