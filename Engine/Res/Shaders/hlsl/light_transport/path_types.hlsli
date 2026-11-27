#ifndef AILU_LIGHT_TRANSPORT_PATH_TYPES_HLSLI
#define AILU_LIGHT_TRANSPORT_PATH_TYPES_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#endif

static const uint kLtPathMiss = 0u;
static const uint kLtPathAnalyticLight = 1u;
static const uint kLtPathSurface = 2u;

struct LtPathHit
{
    uint _kind;
    uint _surface_token;
    uint _light_index;
    float _distance;
    float _light_pdf;
    float _opacity;
    float3 _position;
    float3 _geometric_normal;
    float3 _shading_normal;
    float3 _albedo;
    float3 _radiance;
    float3 _emission;
    bool _is_glass;
    bool _is_emissive_light;
    uint _front_face;
};

struct LtPathScatterStep
{
    float3 _direct_lighting;
    float3 _ray_origin;
    float3 _ray_direction;
    float3 _throughput_weight;
    float3 _next_medium_sigma_a;
    float _bsdf_pdf;
    bool _valid;
    bool _carry_mis;
    bool _is_delta;
    bool _is_transmission;
};

struct LtPathIntegratorState
{
    float3 _ray_origin;
    float3 _ray_direction;
    float3 _throughput;
    float3 _radiance;
    float3 _direct_radiance;
    float3 _indirect_radiance;
    float3 _medium_sigma_a;
    float3 _first_hit_albedo;
    float3 _first_hit_normal;
    float _first_hit_coverage;
    float _previous_bsdf_pdf;
    uint _depth;
    uint _scatter_count;
    bool _has_previous_bsdf_sample;
};

struct LtPathIntegratorResult
{
    float3 _radiance;
    float3 _direct_radiance;
    float3 _indirect_radiance;
    float3 _first_hit_albedo;
    float3 _first_hit_normal;
    float _first_hit_coverage;
    uint _scatter_count;
};

#ifdef __cplusplus
}
#endif

#endif // AILU_LIGHT_TRANSPORT_PATH_TYPES_HLSLI
