#ifndef AILU_LIGHT_TRANSPORT_IRRADIANCE_TYPES_HLSLI
#define AILU_LIGHT_TRANSPORT_IRRADIANCE_TYPES_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#endif

static const UInt kIrradianceHitMiss = 0u;
static const UInt kIrradianceHitSurface = 1u;
static const UInt kIrradianceHitAnalyticLight = 2u;
static const UInt kIrradianceHitEmitterSurface = 3u;
static const UInt kIrradianceProfileLambertReference = 0u;
static const UInt kIrradianceProfileOpaqueGgx = 1u;

struct IrradianceSurface
{
    Vec3 _position;
    Vec3 _geometric_normal;
    Vec3 _shading_normal;
    UInt _material_index;
    UInt _primitive_index;
    UInt _submesh_index;
    UInt _triangle_index;
    UInt _source_triangle_index;
    Vec2 _barycentrics;
    bool _front_face;
};

struct IrradianceMaterial
{
    Vec3 _albedo;
    Vec3 _emission;
    float _roughness;
    float _metallic;
    bool _supported;
};

struct IrradiancePathHit
{
    UInt _kind;
    IrradianceSurface _surface;
    UInt _light_index;
    float _distance;
    Vec3 _radiance;
    UInt _primitive_index;
    UInt _submesh_index;
    UInt _triangle_index;
    UInt _source_triangle_index;
    Vec2 _barycentrics;
    bool _front_face;
};

struct IrradianceLightSample
{
    UInt _light_index;
    Vec3 _position;
    Vec3 _direction;
    Vec3 _radiance;
    float _pdf;
    float _selection_pmf;
    float _conditional_pdf;
    float _distance;
    bool _is_delta;
    bool _valid;
};

struct IrradianceEnvironmentSample
{
    Vec3 _direction;
    Vec3 _radiance;
    float _pdf;
    bool _valid;
};

struct IrradianceBsdfSample
{
    Vec3 _direction;
    Vec3 _weight;
    float _pdf;
    bool _valid;
    bool _is_delta;
};

struct IrradianceSingleSampleResult
{
    Vec3 _irradiance;
    IrradiancePathHit _initial_hit;
    IrradiancePathHit _terminal_hit;
    UInt _light_index;
    Vec3 _initial_ray_origin;
    Vec3 _initial_ray_direction;
    Vec3 _terminal_ray_origin;
    Vec3 _terminal_ray_direction;
    float _light_pdf;
    float _bsdf_pdf;
    float _mis_weight;
    float _light_selection_pmf;
    float _light_conditional_pdf;
    float _nee_mis_weight;
    float _terminal_mis_weight;
    float _environment_nee_mis_weight;
    Vec3 _nee_contribution;
    Vec3 _terminal_contribution;
    bool _valid;
};

#ifdef __cplusplus
}
#endif

#endif // AILU_LIGHT_TRANSPORT_IRRADIANCE_TYPES_HLSLI
