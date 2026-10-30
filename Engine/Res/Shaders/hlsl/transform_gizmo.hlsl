//info begin
//pass begin::
//name: transform_gizmo
//vert: VSMain
//pixel: PSMain
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc
//ZTest: Always
//ZWrite: Off
//multi_compile _ _CIRCLE _RIBBON
//pass end::
//info end

#include "cbuffer.hlsli"
#include "common.hlsli"

#if defined(_RIBBON)
StructuredBuffer<float4x4> _ProbeInstanceData;
#endif

struct VSInput
{
	float3 position : POSITION;
	float3 normal : NORMAL;
#if defined(_RIBBON)
    uint instance_id : SV_InstanceID;
#endif
};
PerMaterialCBufferBegin
    float4 _color;
	float _radius;
    float4 _ribbon_params;
PerMaterialCBufferEnd

struct PSInput
{
	float4 position : SV_POSITION;
    float3 normal : NORMAL;
#if defined(_RIBBON)
    noperspective float edge : TEXCOORD2;
#endif
#if defined(_CIRCLE)
	float3 world_pos : TEXCOORD0;
	float3 center_pos : TEXCOORD1;
#endif
};

PSInput VSMain(VSInput v)
{
	PSInput result;
#if defined(_RIBBON)
    const float4x4 instance_matrix = _ProbeInstanceData[v.instance_id];
    const float4 start = TransformWorldToHClipNoJitter(mul(instance_matrix, float4(0, 0, -0.5, 1)).xyz);
    const float4 end = TransformWorldToHClipNoJitter(mul(instance_matrix, float4(0, 0, 0.5, 1)).xyz);
    const float2 viewport = max(_ribbon_params.xy, float2(1, 1));
    const float2 delta = (end.xy / end.w - start.xy / start.w) * viewport;
    const float2 tangent = delta / max(length(delta), 1e-5);
    const float2 normal = float2(-tangent.y, tangent.x);
    result.position = v.position.z < 0 ? start : end;
    // An extra pixel on each side provides analytic antialiasing coverage.
    result.position.xy += normal * (v.position.x * (_ribbon_params.z + 2.0)) * 2.0 / viewport * result.position.w;
    result.edge = v.position.x * (_ribbon_params.z + 2.0);
    result.normal = 0;
    return result;
#else
	float3 world_pos = TransformObjectToWorld(v.position).xyz;
	result.position = TransformWorldToHClipNoJitter(world_pos);
	result.normal = TransformNormal(v.normal);
#if defined(_CIRCLE)
	result.center_pos = TransformObjectToWorld(float3(0.0, 0.0, 0.0));
	result.world_pos = world_pos;
#endif
	return result;
#endif
}

float4 PSMain(PSInput input) : SV_TARGET
{
#if defined(_RIBBON)
    const float alpha = 1.0 - smoothstep(_ribbon_params.z * 0.5, _ribbon_params.z * 0.5 + 1.0, abs(input.edge));
    return float4(_color.rgb, _color.a * alpha);
#elif defined(_CIRCLE)
	float d = distance(input.world_pos,input.center_pos);
	float r = _radius;
	float w = _radius * 0.05;
	float outerAlpha = smoothstep(r - w, r, d);
	float innerAlpha = smoothstep(r, r + w, d);
	float alpha = pow(saturate(outerAlpha * (1.0 - innerAlpha)),2);
	return float4(_color.rgb, _color.a * alpha);
#else
	return _color;
#endif
}
