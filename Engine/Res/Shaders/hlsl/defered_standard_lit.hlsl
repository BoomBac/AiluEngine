//info begin
//pass begin::
//name: defered_standard_lit
//vert: GBufferVSMain
//pixel: GBufferPSMain
//Cull: Back
//Queue: Opaque
//Stencil: {Ref:1,Comp:Always,Pass:Replace}
//multi_compile _ ALPHA_TEST
//multi_compile _ EMISSION_TEXTURE_FACTOR
//pass end::
//pass begin::
//name: ShadowCaster
//vert: VSMain
//pixel: PSMain
//Cull: Back
//Queue: Opaque
//multi_compile _ ALPHA_TEST
//multi_compile _ CAST_POINT_SHADOW
//pass end::
//pass begin::
//name: VoxelLit
//vert: VoxelVSMain
//geometry: VoxelGSMain
//pixel: VoxelPSMain
//Cull: Off
//ZTest: Always
//ZWrite: Off
//Conservative: On
//Queue: Opaque
//multi_compile _ ALPHA_TEST
//multi_compile _ EMISSION_TEXTURE_FACTOR
//pass end::
//pass begin::
//name: MotionVector
//vert: MotionVectorVSMain
//pixel: MotionVectorPSMain
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: LEqual
//ZWrite: Off
//multi_compile _ ALPHA_TEST
//multi_compile _ CPU_DEFORM
//pass end::
//pass begin::
//name: DepthOnly
//vert: DepthOnlyVSMain
//pixel: DepthOnlyPSMain
//Cull: Back
//Queue: Opaque
//ZTest: LEqual
//ZWrite: On
//multi_compile _ ALPHA_TEST
//pass end::
//Properties
//{
//	_AlphaCulloff("AlphaCulloff",Range(0,1)) = 0
//	_AlbedoTex("Albedo",Texture2D) = "white"
//	_NormalTex("Normal",Texture2D) = "white"
//	_EmissionTex("Emission",Texture2D) = "white"
//	_RoughnessTex("Roughness Texture",Texture2D) = "white"
//	_MetallicTex("Metallic Texture",Texture2D) = "white"
//	_SpecularTex("Specular",Texture2D) = "white"
//	_AlbedoTexUV("Albedo UV Scale Offset",Vector) = (1,1,0,0)
//	_NormalTexUV("Normal UV Scale Offset",Vector) = (1,1,0,0)
//	_RoughnessTexUV("Roughness UV Scale Offset",Vector) = (1,1,0,0)
//	_MetallicTexUV("Metallic UV Scale Offset",Vector) = (1,1,0,0)
//	_SpecularTexUV("Specular UV Scale Offset",Vector) = (1,1,0,0)
//	_EmissionTexUV("Emission UV Scale Offset",Vector) = (1,1,0,0)
//	_AlbedoValue("BaseColor",Color) = (1,1,1,0)
//	[HDR]_EmissionValue("Emission",Color) = (0,0,0,0)
//	_SpecularValue("Specular",Color) = (0,0,0,0)
//	_RoughnessValue("Roughness",Range(0,1)) = 0
//	_MetallicValue("Metallic",Range(0,1)) = 0
//	_Anisotropy("Anisotropy",Range(0,1)) = 0
//	_IOR("IOR",Range(0,3)) = 1
//	_Transmission("Transmission",Range(0,1)) = 0
	//	_AttenuationColor("Attenuation Color",Color) = (1,1,1,1)
	//	_AttenuationDistance("Attenuation Distance",Range(0,1000)) = 1
//}
//info end

#define AL_SCENE_PRIMITIVE 1
#include "standard_lit_common.hlsli"
#include "primitive.hlsli"
#include "lighting.hlsli"
#include "shadow_caster.hlsli"
#include "pixel_packing.hlsli"
#include "voxel_gi.hlsli"

struct GBuffer
{
	float2 packed_normal : SV_Target0;
	float4 color_roughness : SV_Target1;
	float4 specular_metallic : SV_Target2;
        half4  irradiance : SV_Target3;
        uint surface_primitive : SV_Target4;
};

StandardPSInput GBufferVSMain(StandardVSInput v)
{
	StandardPSInput result;
        result.object_pos = v.position;
        result.object_normal = v.normal;
	const PrimitiveData primitive = LoadPrimitive(v.instance_id);
	result.position = TransformPrimitiveToClipSpace(primitive, v.position);
	result.normal = v.normal;
	result.uv0 = v.uv0;
	v.tangent.xyz *= v.tangent.w;
	float3 T = TransformPrimitiveNormal(primitive, v.tangent.xyz);
	float3 B = TransformPrimitiveNormal(primitive, cross(v.tangent.xyz, v.normal));
	float3 N = TransformPrimitiveNormal(primitive, v.normal);
	result.btn = float3x3(T, B, N);
	result.normal = N;
        result.world_pos = TransformPrimitiveToWorld(primitive, v.position);
        result.primitive_index = GetPrimitiveIndex(v.instance_id);
	return result;
}

float3 Checkerboard(float2 uv, float scale)
{
    // 放大 UV，控制棋盘密度
    float2 grid = uv * scale;

    // 取整，得到当前格子坐标
    int2 cell = int2(floor(grid));

    // 奇偶判断：x + y 为偶数/奇数
    int checker = (cell.x + cell.y) & 1;

    // 返回黑白
    return checker ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
}

GBuffer GBufferPSMain(StandardPSInput input, bool is_front_face : SV_IsFrontFace) : SV_TARGET
{
	SurfaceData surface_data;
	if (_MaterialID != 2)// Default, including legacy or unsupported material IDs.
	{
		InitSurfaceData(input, surface_data);
	}
	else // checkerboard
	{
		InitSurfaceDataCheckboard(input, surface_data);
		//surface_data.albedo.rgb = Checkerboard(input.uv0, 20);
	}
	OrientSurfaceToFace(surface_data, is_front_face);
	const float3 view_dir = normalize(_CameraPos.xyz - input.world_pos);
	const float shading_nv = dot(surface_data.wnormal, view_dir);
	if (is_front_face && shading_nv < 0.05f)
	{
		float3 geometric_normal = cross(ddx(input.world_pos), ddy(input.world_pos));
		const float geometric_normal_length_sq = dot(geometric_normal, geometric_normal);
		if (geometric_normal_length_sq > 1e-12f)
		{
			geometric_normal *= rsqrt(geometric_normal_length_sq);
			if (dot(geometric_normal, view_dir) < 0.0f)
				geometric_normal = -geometric_normal;
			const float geometric_nv = dot(geometric_normal, view_dir);
			const float target_nv = min(0.05f, geometric_nv * 0.5f);
			if (shading_nv < target_nv && target_nv > 1e-4f)
			{
				const float normal_blend = saturate((target_nv - shading_nv) / (geometric_nv - shading_nv));
				surface_data.wnormal = normalize(lerp(surface_data.wnormal, geometric_normal, normal_blend));
			}
		}
	}
#ifdef ALPHA_TEST
	clip(surface_data.albedo.a - _AlphaCulloff);
#endif
	GBuffer output;
        output.surface_primitive = input.primitive_index + 1u;
	output.packed_normal = PackNormal(surface_data.wnormal);
	output.color_roughness = float4(surface_data.albedo.rgb, surface_data.roughness);
	//output.specular_metallic = float4(surface_data.specular, surface_data.metallic);
        output.specular_metallic = float4(surface_data.emssive.rgb, surface_data.metallic);
        const PrimitiveData primitive = g_primitive_data[input.primitive_index];
        float3 irradiance = EvaluateEnvironmentIrradiance(surface_data.wnormal);
        if (HasPrimitiveStaticGI(primitive))
            irradiance = EvaluatePrimitiveStaticIrradiance(primitive, surface_data.wnormal);
        output.irradiance = half4(irradiance, ResolveDielectricSpecular(surface_data));
	return output;
}

//---------------------shadow caster-------------------------
PSInput VSMain(VSInput v);
float PSMain(PSInput input);

//---------------------voxel light---------------------------
#include "lighting.hlsli"
struct VoxelGSInput
{
        float3 object_pos : TEXCOORD4;
        float3 object_normal : TEXCOORD5;
	float2 uv0 : TEXCOORD0;
	float3 normal : TEXCOORD1;
	float3 world_pos : TEXCOORD2;
};
struct VoxelPSInput
{
	float4 position : SV_POSITION;
	float2 uv0 : TEXCOORD0;
	float3 normal : TEXCOORD1;
	float3 world_pos : TEXCOORD2;
};

VoxelGSInput VoxelVSMain(StandardVSInput v)
{
	VoxelGSInput result;
        result.object_pos = v.position;
        result.object_normal = v.normal;
	const PrimitiveData primitive = LoadPrimitive(v.instance_id);
	//result.position = TransformToClipSpace(v.position);
	result.normal = v.normal;
	result.uv0 = v.uv0;
	v.tangent.xyz *= v.tangent.w;
	float3 N = TransformPrimitiveNormal(primitive, v.normal);
	result.normal = TransformPrimitiveNormal(primitive, v.normal);
	result.world_pos = TransformPrimitiveToWorld(primitive, v.position);
	return result;
}
[maxvertexcount(6)]
void VoxelGSMain(triangle VoxelGSInput g[3],inout TriangleStream<StandardPSInput> results)
{
	float3 face_nromal = abs(g[0].normal + g[1].normal + g[2].normal);
	uint maxi = face_nromal[1] > face_nromal[0] ? 1 : 0;
	maxi = face_nromal[2] > face_nromal[maxi] ? 2 : maxi;
	for(uint i = 0; i < 3; i++)
	{
		StandardPSInput result;
		result.position = float4((g[i].world_pos.xyz - g_VXGI_Center.xyz) / g_VXGI_GridSize.xyz,1.0);
		if (maxi == 0)
			result.position.xyz = result.position.zyx;
		else if (maxi == 1)
			result.position.xyz = result.position.xzy;
		result.position.xy /= g_VXGI_GridNum.xy * 0.5;
		result.position.z = 1.0f;
		result.normal = g[i].normal;
                result.object_pos = g[i].object_pos;
                result.object_normal = g[i].object_normal;
		result.uv0 = g[i].uv0;
		result.btn = float3x3(float3(1,0,0),float3(0,1,0),float3(0,0,3));
                result.world_pos = g[i].world_pos;
                result.primitive_index = UINT32_MAX;
		results.Append(result);
	}
}

uint CalculateGridIndex(float3 world_pos)
{
    float3 rela_pos = world_pos - g_VXGI_Center.xyz;
	float3 voxel_pos = rela_pos / g_VXGI_GridSize.xyz;
    int3 rela_index = int3(floor(voxel_pos));
    rela_index.xyz += g_VXGI_GridNum.xyz / 2;
    rela_index.x = max(0, min(rela_index.x, g_VXGI_GridNum.x - 1));
    rela_index.y = max(0, min(rela_index.y, g_VXGI_GridNum.y - 1));
    rela_index.z = max(0, min(rela_index.z, g_VXGI_GridNum.z - 1));
	return ToLinearIndex(rela_index,g_VXGI_GridNum.xyz);
}
#include "color_space_utils.hlsli"
RWStructuredBuffer<uint> g_voxel_data_block;
void VoxelPSMain(StandardPSInput input)
{
	SurfaceData surface_data;
	InitSurfaceData(input, surface_data);
#ifdef ALPHA_TEST
	clip(surface_data.albedo.a - _AlphaCulloff);
#endif
    float alpha = surface_data.albedo.a;
    float3 light = max(0.0, CalculateLightSimple(surface_data, input.world_pos,input.uv0));
    light += surface_data.emssive;
	light.rgb += 0.01.xxx;
	//light = ACESFilm(light);
	uint index = CalculateGridIndex(input.world_pos);
	InterlockedMax(g_voxel_data_block[index],EncodeRGBE(light,1));
}


//---------------------motion vector--------------------------------------------------
#include "motion_vector.hlsl"
VertOutput MotionVectorVSMain(VertInput v);
float4 MotionVectorPSMain(VertOutput input);
//---------------------motion vector---------------------------------------------------

//---------------------depth only pass---------------------------------------------------
#include "depth_only.hlsli"
DepthPSInput DepthOnlyVSMain(DepthVSInput v);
float DepthOnlyPSMain(DepthPSInput input) : SV_Depth;
//---------------------depth only pass---------------------------------------------------
