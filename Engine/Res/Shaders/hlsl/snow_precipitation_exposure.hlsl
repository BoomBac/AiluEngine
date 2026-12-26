//info begin
//pass begin::
//name: SnowPrecipitationExposure
//vert: VSMain
//pixel: PSMain
//Cull: Off
//ZTest: LEqual
//ZWrite: On
//Queue: Opaque
//pass end::
//info end

#include "cbuffer.hlsli"

PerMaterialCBufferBegin
    float4 _SnowExposureBounds; // world minimum XZ, extent XZ
    float4 _SnowExposureVertical; // minimum world Y, inverse vertical extent
PerMaterialCBufferEnd

struct VSInput
{
    float3 position : POSITION;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float world_height : TEXCOORD0;
};

VSOutput VSMain(VSInput input)
{
    const float3 world = mul(_MatrixWorld, float4(input.position, 1.0f)).xyz;
    const float2 uv = (world.xz - _SnowExposureBounds.xy) / _SnowExposureBounds.zw;
    const float t = (world.y - _SnowExposureVertical.x) * _SnowExposureVertical.y;
    VSOutput output;
    // Positive world Y is nearer to the top-down camera. Maintain the engine's depth convention.
    output.position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, lerp(kZFar, kZNear, t), 1.0f);
    output.world_height = world.y;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    return float4(input.world_height,0.0f,0.0f,1.0f);
}
