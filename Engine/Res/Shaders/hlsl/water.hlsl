//info begin
//pass begin::
//name: forward_water
//vert: ForwardVSMain
//pixel: ForwardPSMain
//Cull: Back
//ZWrite: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc
//multi_compile _ PER_OBJECT_CB
//pass end::
//pass begin::
//name: ShadowCaster
//vert: VSMain
//pixel: PSMain
//Cull: Back
//Queue: Opaque
//multi_compile _ CAST_POINT_SHADOW
//multi_compile _ PER_OBJECT_CB
//pass end::
//Properties
//{
//  _DeepColor("DeepColor",Color) = (1,1,1,1)
//  _LightColor("LightColor",Color) = (1,1,1,1)
//	_NormalTex("Normal",Texture2D) = "white"
//}
//info end

#if !defined(PER_OBJECT_CB)
#define AL_SCENE_PRIMITIVE 1
#endif
#include "common.hlsli"
#if !defined(PER_OBJECT_CB)
#include "primitive.hlsli"
#endif
#include "lighting.hlsli"
#include "volumetric_fog_common.hlsli"

PerMaterialCBufferBegin
	float4 _DeepColor;
	float4 _LightColor;
PerMaterialCBufferEnd

StandardPSInput BuildWaterVertex(StandardVSInput v)
{
    StandardPSInput result = (StandardPSInput)0;
    result.uv0 = v.uv0;
    v.tangent.xyz *= v.tangent.w;
#if defined(PER_OBJECT_CB)
    result.world_pos = TransformObjectToWorld(v.position);
    float3 tangent = TransformNormal(v.tangent.xyz);
    float3 bitangent = TransformNormal(cross(v.tangent.xyz, v.normal));
    float3 normal = TransformNormal(v.normal);
#else
    const PrimitiveData primitive = LoadPrimitive(v.instance_id);
    result.primitive_index = GetPrimitiveIndex(v.instance_id);
    result.world_pos = TransformPrimitiveToWorld(primitive, v.position);
    float3 tangent = TransformPrimitiveNormal(primitive, v.tangent.xyz);
    float3 bitangent = TransformPrimitiveNormal(primitive, cross(v.tangent.xyz, v.normal));
    float3 normal = TransformPrimitiveNormal(primitive, v.normal);
#endif
    result.normal = normal;
    result.btn = float3x3(tangent, bitangent, normal);
    result.world_pos.y += sin(_Time.x * 100 + result.world_pos.x * 4) * 0.25;
    result.position = mul(_MatrixVP, float4(result.world_pos, 1.0));
    return result;
}

StandardPSInput ForwardVSMain(StandardVSInput v)
{
    return BuildWaterVertex(v);
}

float4 ForwardPSMain(StandardPSInput input) : SV_TARGET
{
    float3 color = _DeepColor.rgb;
    float view_depth = mul(_MatrixV, float4(input.world_pos, 1.0f)).z;
    color = ApplyVolumetricFogStraight(color, input.position.xy * _ScreenParams.xy, view_depth);
    return float4(color * GetPreExposure(), _DeepColor.a);
}

StandardPSInput VSMain(StandardVSInput v)
{
    return BuildWaterVertex(v);
}
float PSMain(StandardPSInput input) : SV_Depth
{
#ifdef CAST_POINT_SHADOW
	float dis = distance(input.world_pos,_CameraPos.xyz);
	float linear_z = saturate((dis - _ZBufferParams.x) / (_ZBufferParams.y - _ZBufferParams.x));
	return linear_z;
#else
	return input.position.z;
#endif
}
