//info begin
//pass begin::
//name: blender_dust
//vert: DustVSMain
//pixel: DustPSMain
//Cull: Off
//Queue: Transparent
//ZWrite: Off
//Blend: One,One,Zero,One
//multi_compile _ PER_OBJECT_CB
//pass end::
//Properties
//{
// _DustEmission("Dust Emission RGB Scale",Vector) = (0,0,0,0)
// _DustFresnelRamp("Dust IOR FresnelScale RampPositions",Vector) = (1,0,0,1)
// _DustRampSpatial("Dust RampValues SpatialGain Floor",Vector) = (0,0,0,0)
// _DustControl0Row0("Dust Control 0 Row 0",Vector) = (0,0,0,0)
// _DustControl0Row1("Dust Control 0 Row 1",Vector) = (0,0,0,0)
// _DustControl0Row2("Dust Control 0 Row 2",Vector) = (0,0,0,0)
// _DustControl1Row0("Dust Control 1 Row 0",Vector) = (0,0,0,0)
// _DustControl1Row1("Dust Control 1 Row 1",Vector) = (0,0,0,0)
// _DustControl1Row2("Dust Control 1 Row 2",Vector) = (0,0,0,0)
//}
//info end

// Restricted Add(Emission, white Transparent) recipe. No surface scattering, opacity, depth write or shadow pass.
#if !defined(PER_OBJECT_CB)
#define AL_SCENE_PRIMITIVE 1
#endif
#include "common.hlsli"
#include "input.hlsli"
#if !defined(PER_OBJECT_CB)
#include "primitive.hlsli"
#endif
#include "volumetric_fog_common.hlsli"

PerMaterialCBufferBegin
    float4 _DustEmission; // RGB, strength scale
    float4 _DustFresnelRamp; // IOR, Fresnel scale, ascending ramp positions
    float4 _DustRampSpatial; // ramp values, spatial gain, floor
    float4 _DustControl0Row0;
    float4 _DustControl0Row1;
    float4 _DustControl0Row2;
    float4 _DustControl1Row0;
    float4 _DustControl1Row1;
    float4 _DustControl1Row2;
    uint _DustControlCount;
PerMaterialCBufferEnd

struct DustPSInput
{
    float4 position : SV_POSITION;
    float3 world_pos : TEXCOORD0;
    float3 normal : TEXCOORD1;
};

DustPSInput DustVSMain(StandardVSInput input)
{
    DustPSInput result;
#if defined(PER_OBJECT_CB)
    result.position = TransformToClipSpace(input.position);
    result.world_pos = TransformObjectToWorld(input.position);
    result.normal = TransformNormal(input.normal);
#else
    const PrimitiveData primitive = LoadPrimitive(input.instance_id);
    result.position = TransformPrimitiveToClipSpace(primitive, input.position);
    result.world_pos = TransformPrimitiveToWorld(primitive, input.position);
    result.normal = TransformPrimitiveNormal(primitive, input.normal);
#endif
    return result;
}

float DustDielectricFresnel(float cosine, float eta)
{
    const float c = saturate(abs(cosine));
    const float discriminant = eta * eta - 1.0 + c * c;
    if (discriminant <= 0.0)
        return 1.0;
    const float g = sqrt(discriminant);
    const float a = (g - c) / (g + c);
    const float b = (c * (g + c) - 1.0) / (c * (g - c) + 1.0);
    return 0.5 * a * a * (1.0 + b * b);
}

float DustSphere(float4 world_pos, float4 row0, float4 row1, float4 row2)
{
    const float3 coordinate = float3(dot(row0, world_pos), dot(row1, world_pos), dot(row2, world_pos));
    // Cycles SPHERICAL gradient uses this slightly inset radius before clamping.
    return saturate(0.999999 - length(coordinate));
}

float4 DustPSMain(DustPSInput input, bool is_front_face : SV_ISFRONTFACE) : SV_Target
{
    const float3 normal = normalize(input.normal);
    const float3 view = abs(_MatrixP[3][3]) > 0.5 ? -normalize(_MatrixV[2].xyz) : normalize(GetCameraPositionWS() - input.world_pos);
    const float source_eta = max(_DustFresnelRamp.x, 1e-5);
    const float eta = is_front_face ? source_eta : rcp(source_eta);
    const float fresnel = DustDielectricFresnel(dot(normal, view), eta) * _DustFresnelRamp.y;
    const float t = saturate((fresnel - _DustFresnelRamp.z) / max(_DustFresnelRamp.w - _DustFresnelRamp.z, 1e-8));
    const float ease = t * t * (3.0 - 2.0 * t);
    const float ramp = lerp(_DustRampSpatial.x, _DustRampSpatial.y, ease);
    float spatial = _DustRampSpatial.w;
    if (_DustControlCount == 2u)
    {
        const float4 world_pos = float4(input.world_pos, 1.0);
        const float first = DustSphere(world_pos, _DustControl0Row0, _DustControl0Row1, _DustControl0Row2);
        const float second = DustSphere(world_pos, _DustControl1Row0, _DustControl1Row1, _DustControl1Row2);
        const float screen = 1.0 - (1.0 - first) * (1.0 - second);
        spatial = max(_DustRampSpatial.z * screen, _DustRampSpatial.w);
    }
    const float strength = max(0.0, _DustEmission.w * ramp * spatial);
    const float view_depth = mul(_MatrixV, float4(input.world_pos, 1.0)).z;
    float3 medium_radiance, transmission;
    QueryViewMedium(input.position.xy * _ScreenParams.xy, view_depth, medium_radiance, transmission);
    // The background is already fogged. Add only attenuated radiance, preserving its color/alpha and full white-transparent throughput.
    return float4(_DustEmission.rgb * strength * saturate(transmission) * GetPreExposure(), 0.0);
}
