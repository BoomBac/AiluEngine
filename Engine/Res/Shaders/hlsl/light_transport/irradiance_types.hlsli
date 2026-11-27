#ifndef AILU_LIGHT_TRANSPORT_IRRADIANCE_TYPES_HLSLI
#define AILU_LIGHT_TRANSPORT_IRRADIANCE_TYPES_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#endif

static const uint kIrradianceHitMiss = 0u;
static const uint kIrradianceHitSurface = 1u;
static const uint kIrradianceHitAnalyticLight = 2u;
static const uint kIrradianceHitEmitterSurface = 3u;
static const uint kIrradianceProfileLambertReference = 0u;
static const uint kIrradianceProfileOpaqueGgx = 1u;

struct IrradianceSurface
{
    float3 _position;
    float3 _geometric_normal;
    float3 _shading_normal;
    uint _material_index;
    uint _primitive_index;
    uint _submesh_index;
    uint _triangle_index;
    uint _source_triangle_index;
    float2 _barycentrics;
    float2 _uv;
    bool _front_face;
};

struct IrradianceMaterial
{
    float3 _albedo;
    float3 _emission;
    float _roughness;
    float _metallic;
    bool _supported;
};

struct IrradiancePathHit
{
    uint _kind;
    IrradianceSurface _surface;
    uint _light_index;
    float _distance;
    float _light_pdf;
    float3 _radiance;
    uint _primitive_index;
    uint _submesh_index;
    uint _triangle_index;
    uint _source_triangle_index;
    float2 _barycentrics;
    bool _front_face;
};

struct IrradianceLightSample
{
    uint _light_index;
    float3 _position;
    float3 _direction;
    float3 _radiance;
    float _pdf;
    float _selection_pmf;
    float _conditional_pdf;
    float _distance;
    bool _is_delta;
    bool _valid;
    float _additional_nee_pdf;
    float _shadow_fraction;
};

struct IrradianceEnvironmentSample
{
    float3 _direction;
    float3 _radiance;
    float _pdf;
    bool _valid;
};

struct IrradianceBsdfSample
{
    float3 _direction;
    float3 _weight;
    float _pdf;
    bool _valid;
    bool _is_delta;
};

struct IrradianceSingleSampleResult
{
    float3 _irradiance;
    IrradiancePathHit _initial_hit;
    IrradiancePathHit _terminal_hit;
    uint _light_index;
    float3 _initial_ray_origin;
    float3 _initial_ray_direction;
    float3 _terminal_ray_origin;
    float3 _terminal_ray_direction;
    float _light_pdf;
    float _bsdf_pdf;
    float _mis_weight;
    float _light_selection_pmf;
    float _light_conditional_pdf;
    float _nee_mis_weight;
    float _terminal_mis_weight;
    float _environment_nee_mis_weight;
    float3 _nee_contribution;
    float3 _terminal_contribution;
    bool _valid;
};

#ifdef __cplusplus
}
#endif

#endif // AILU_LIGHT_TRANSPORT_IRRADIANCE_TYPES_HLSLI
