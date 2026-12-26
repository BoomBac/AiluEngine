//info begin
//pass begin::
//name: foliage_gbuffer
//vert: FoliageGBufferVSMain
//pixel: FoliageGBufferPSMain
//Cull: Off
//Queue: Opaque
//Stencil: {Ref:1,Comp:Always,Pass:Replace}
//multi_compile _ ALPHA_TEST
//multi_compile _ FOLIAGE_INSTANCED
//multi_compile _ FOLIAGE_INDIRECT
//pass end::
//pass begin::
//name: ShadowCaster
//vert: FoliageShadowVSMain
//pixel: FoliageShadowPSMain
//Cull: Off
//Queue: Opaque
//multi_compile _ ALPHA_TEST
//multi_compile _ CAST_POINT_SHADOW
//multi_compile _ FOLIAGE_INSTANCED
//multi_compile _ FOLIAGE_INDIRECT
//pass end::
//pass begin::
//name: MotionVector
//vert: FoliageMotionVSMain
//pixel: FoliageMotionPSMain
//Cull: Off
//Queue: Opaque
//Fill: Solid
//ZTest: LEqual
//ZWrite: Off
//multi_compile _ ALPHA_TEST
//multi_compile _ FOLIAGE_INSTANCED
//multi_compile _ FOLIAGE_INDIRECT
//pass end::
//pass begin::
//name: DepthOnly
//vert: FoliageDepthOnlyVSMain
//pixel: FoliageDepthOnlyPSMain
//Cull: Off
//Queue: Opaque
//ZTest: LEqual
//ZWrite: On
//multi_compile _ ALPHA_TEST
//multi_compile _ FOLIAGE_INSTANCED
//multi_compile _ FOLIAGE_INDIRECT
//pass end::
//pass begin::
//name: FoliageWireframe
//vert: FoliageGBufferVSMain
//pixel: FoliageWireframePSMain
//Cull: Off
//Fill: Wireframe
//ZTest: LEqual
//ZWrite: Off
//multi_compile _ FOLIAGE_INSTANCED
//multi_compile _ FOLIAGE_INDIRECT
//pass end::
//Properties
//{
//	_AlphaCulloff("AlphaCulloff",Range(0,1)) = 0.45
//	_AlbedoTex("Albedo",Texture2D) = "white"
//	_NormalTex("Normal",Texture2D) = "white"
//	_RoughnessTex("Roughness Texture",Texture2D) = "white"
//	_AlbedoTexUV("Albedo UV Scale Offset",Vector) = (1,1,0,0)
//	_NormalTexUV("Normal UV Scale Offset",Vector) = (1,1,0,0)
//	_RoughnessTexUV("Roughness UV Scale Offset",Vector) = (1,1,0,0)
//	_AlbedoValue("BaseColor",Color) = (1,1,1,1)
//	_RoughnessValue("Roughness",Range(0,1)) = 0.65
//	_SubsurfaceColor("Subsurface Color",Color) = (0.35,0.65,0.18,1)
//	_SubsurfaceIntensity("Subsurface Intensity",Range(0,1)) = 0.55
//	_NormalUpBlend("Normal Up Blend",Range(0,1)) = 0.35
//	_HeightScale("Wind Height Scale",Float) = 1.0
//	_WindStrength("Wind Strength",Range(0,1)) = 0.05
//	_WindFlutter("Wind Flutter",Range(0,1)) = 0.015
//	_WindSpatialFrequency("Wind Spatial Frequency",Range(0,4)) = 1.0
//	_SecondaryAlbedoColor("Secondary Albedo Color",Color) = (1,1,1,1)
//	_TintVariationStrength("Tint Variation Strength",Range(0,1)) = 0.0
//	_MacroNoiseScale("Macro Noise Scale",Float) = 0.08
//	_MacroNoiseStrength("Macro Noise Strength",Range(0,1)) = 0.0
//}
//info end

#if !defined(FOLIAGE_INSTANCED)
    #define AL_SCENE_PRIMITIVE 1
#endif
#include "foliage_common.hlsli"
#if !defined(FOLIAGE_INSTANCED)
    #include "primitive.hlsli"
#endif

void ApplyFoliageDitherClip(float2 pixel_pos, float fade)
{
    if (fade >= 0.999f)
        return;
    if (fade <= 0.001f)
    {
        clip(-1.0f);
        return;
    }
    const float noise = frac(52.9829189f * frac(dot(pixel_pos, float2(0.06711056f, 0.00583715f))));
    clip(fade - noise);
}

void ApplyFoliageAlphaTest(float alpha)
{
    // TextureImporter generates dilated, alpha-weighted, coverage-preserving mip chains for cutout
    // color textures, so deterministic thresholding keeps silhouettes consistent across GBuffer,
    // ShadowCaster, MotionVector and DepthOnly without static stipple noise.
    clip(alpha - _AlphaCulloff);
}

float FoliageHash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float FoliageValueNoise2D(float2 p)
{
    const float2 origin = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0f - 2.0f * f);
    const float a = FoliageHash21(origin);
    const float b = FoliageHash21(origin + float2(1.0f, 0.0f));
    const float c = FoliageHash21(origin + float2(0.0f, 1.0f));
    const float d = FoliageHash21(origin + float2(1.0f, 1.0f));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

struct FoliagePSInput
{
    float4 position : SV_POSITION;
    float3 world_pos : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
    float3x3 btn : BTN;
    float4 tint : TEXCOORD3;
    nointerpolation uint primitive_index : TEXCOORD4;
    float fade : TEXCOORD5;
};

struct FoliageGBufferOutput
{
    float2 packed_normal : SV_Target0;
    float4 color_roughness : SV_Target1;
    float4 subsurface_metallic : SV_Target2;
    half4  irradiance_subsurface : SV_Target3;
    uint   surface_primitive : SV_Target4;
};

FoliagePSInput FoliageGBufferVSMain(StandardVSInput v)
{
    FoliagePSInput result;
    result.uv0 = v.uv0;
    v.tangent.xyz *= v.tangent.w;

#if defined(FOLIAGE_INSTANCED)
    const FoliageDecodedInstance inst = DecodeFoliageInstance(v.instance_id, v.position, v.normal, v.tangent.xyz);
    float3 world_pos = inst.origin_ws + mul((float3x3)_MatrixWorld, inst.local_pos_scaled);
    world_pos = ApplyFoliageWind(world_pos, v.position * inst.fade, inst.origin_ws, inst.seed,
                                 _WindAdvectionCur.xyz, _WindAdvectionCur.w);
    float3 T = normalize(mul((float3x3)_MatrixWorld, inst.tangent_ls));
    float3 N = normalize(mul((float3x3)_MatrixWorld, inst.normal_ls));
    N = normalize(lerp(N, float3(0.0f, 1.0f, 0.0f), _NormalUpBlend));
    float3 B = normalize(cross(T, N));
    result.btn = float3x3(T, B, N);
    result.normal = N;
    result.world_pos = world_pos;
    result.position = mul(_MatrixVP, float4(world_pos, 1.0f));
    result.tint = inst.tint;
    result.primitive_index = UINT32_MAX;
    result.fade = inst.fade;
#else
    const PrimitiveData primitive = LoadPrimitive(v.instance_id);
    const float3 origin_ws = float3(primitive._local_to_world[0][3], primitive._local_to_world[1][3], primitive._local_to_world[2][3]);
    float3 world_pos = TransformPrimitiveToWorld(primitive, v.position);
    world_pos = ApplyFoliageWind(world_pos, v.position, origin_ws, 0.0f, _WindAdvectionCur.xyz, _WindAdvectionCur.w);
    float3 T = TransformPrimitiveNormal(primitive, v.tangent.xyz);
    float3 N = TransformPrimitiveNormal(primitive, v.normal);
    N = normalize(lerp(N, float3(0.0f, 1.0f, 0.0f), _NormalUpBlend));
    float3 B = TransformPrimitiveNormal(primitive, cross(v.tangent.xyz, v.normal));
    result.btn = float3x3(T, B, N);
    result.normal = N;
    result.world_pos = world_pos;
    result.position = mul(_MatrixVP, float4(world_pos, 1.0f));
    result.tint = float4(1.0f, 1.0f, 1.0f, 1.0f);
    result.primitive_index = GetPrimitiveIndex(v.instance_id);
    result.fade = 1.0f;
#endif
    return result;
}

FoliageGBufferOutput FoliageGBufferPSMain(FoliagePSInput input, bool is_front_face : SV_IsFrontFace) : SV_TARGET
{
    // Evaluate before alpha/dither clipping and the per-pixel normal guard.
    float3 dpdx = ddx_fine(input.world_pos);
    float3 dpdy = ddy_fine(input.world_pos);
    const float2 albedo_uv = ResolveMaterialUV(input.uv0, _AlbedoTexUV, _TextureUVTransformMask, 0u);
    const float2 normal_uv = ResolveMaterialUV(input.uv0, _NormalTexUV, _TextureUVTransformMask, 1u);
    const float2 roughness_uv = ResolveMaterialUV(input.uv0, _RoughnessTexUV, _TextureUVTransformMask, 2u);

    float4 albedo = _AlbedoValue;
    if ((_SamplerMask & 1u) != 0u)
        albedo *= _AlbedoTex.SampleBias(g_material_samplers[_AlbedoTexSamplerIndex], albedo_uv, FoliageMaterialViewMipBias(0u));
    const float3 tint_variation = lerp(float3(1.0f, 1.0f, 1.0f), _SecondaryAlbedoColor.rgb,
                                       saturate(input.tint.a * _TintVariationStrength));
    albedo.rgb *= input.tint.rgb * tint_variation;
    if (_MacroNoiseStrength > 0.0f)
    {
        const float macro_noise = FoliageValueNoise2D(input.world_pos.xz * _MacroNoiseScale);
        albedo.rgb *= lerp(1.0f - _MacroNoiseStrength, 1.0f + _MacroNoiseStrength, macro_noise);
    }

#ifdef ALPHA_TEST
    ApplyFoliageAlphaTest(albedo.a);
#endif
    ApplyFoliageDitherClip(input.position.xy, input.fade);

    float3 normal_ws = normalize(input.normal);
    if ((_SamplerMask & 2u) != 0u)
    {
        const float3 tangent_normal = UnpackTangentNormal(
            _NormalTex.SampleBias(g_material_samplers[_NormalTexSamplerIndex], normal_uv, FoliageMaterialViewMipBias(1u)).xy);
        normal_ws = normalize(mul(tangent_normal, input.btn));
    }
    if (!is_front_face)
        normal_ws = -normal_ws;

    const float3 view_dir = normalize(_CameraPos.xyz - input.world_pos);
    const float shading_nv = dot(normal_ws, view_dir);
    if (shading_nv < 0.05f)
    {
        float dx2 = dot(dpdx, dpdx);
        float dy2 = dot(dpdy, dpdy);
        // Test the derivative angle rather than world-space pixel area.
        float3 geometric_normal = (dx2 > 1e-30f && dy2 > 1e-30f) ? cross(dpdx * rsqrt(dx2), dpdy * rsqrt(dy2)) : float3(0,0,0);
        const float geometric_normal_length_sq = dot(geometric_normal, geometric_normal);
        if (geometric_normal_length_sq > 1e-8f)
        {
            geometric_normal *= rsqrt(geometric_normal_length_sq);
            if (dot(geometric_normal, view_dir) < 0.0f)
                geometric_normal = -geometric_normal;
            const float geometric_nv = dot(geometric_normal, view_dir);
            const float target_nv = min(0.05f, geometric_nv * 0.5f);
            if (shading_nv < target_nv && target_nv > 1e-4f)
            {
                const float normal_blend = saturate((target_nv - shading_nv) / (geometric_nv - shading_nv));
                normal_ws = normalize(lerp(normal_ws, geometric_normal, normal_blend));
            }
        }
    }

    float roughness = _RoughnessValue;
    if ((_SamplerMask & 8u) != 0u)
    {
        const float4 r_sample = _RoughnessTex.SampleBias(
            g_material_samplers[_RoughnessTexSamplerIndex], roughness_uv, FoliageMaterialViewMipBias(2u));
        roughness *= FoliageScalarTextureChannel(r_sample, _RoughnessChannel);
    }

    float3 irradiance = max(EvaluateEnvironmentIrradiance(normal_ws), 0.0f.xxx);
    float3 back_irradiance = (_SubsurfaceIntensity > 0.0f) ? max(EvaluateEnvironmentIrradiance(-normal_ws), 0.0f.xxx) : 0.0f.xxx;
#if !defined(FOLIAGE_INSTANCED)
    if (input.primitive_index != UINT32_MAX)
    {
        const PrimitiveData primitive = g_primitive_data[input.primitive_index];
        if (HasPrimitiveStaticGI(primitive))
        {
            irradiance = max(EvaluatePrimitiveStaticIrradiance(primitive, normal_ws), 0.0f.xxx);
            if (_SubsurfaceIntensity > 0.0f)
                back_irradiance = max(EvaluatePrimitiveStaticIrradiance(primitive, -normal_ws), 0.0f.xxx);
        }
    }
#endif
    if (_SubsurfaceIntensity > 0.0f)
        irradiance += back_irradiance * (_SubsurfaceColor.rgb * (_SubsurfaceIntensity * 0.45f));

    FoliageGBufferOutput output;
    output.packed_normal = PackNormal(normal_ws);
    output.color_roughness = float4(albedo.rgb, saturate(roughness));
    if (_SubsurfaceIntensity > 0.0f)
    {
        output.subsurface_metallic = float4(_SubsurfaceColor.rgb * albedo.rgb, 0.0f);
        output.irradiance_subsurface = half4(irradiance, -max(_SubsurfaceIntensity, 1e-3f));
    }
    else
    {
        output.subsurface_metallic = float4(0.0f, 0.0f, 0.0f, 0.0f);
        output.irradiance_subsurface = half4(irradiance, 0.04h);
    }
#if defined(FOLIAGE_INSTANCED)
    output.surface_primitive = 0u;
#else
    output.surface_primitive = input.primitive_index + 1u;
#endif
    return output;
}

float4 FoliageWireframePSMain(FoliagePSInput input) : SV_TARGET
{
    return float4(0.25f, 0.85f, 0.35f, 1.0f);
}

//---------------------ShadowCaster-------------------------
struct FoliageShadowVSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD;
    float4 tangent : TANGENT;
    uint instance_id : SV_INSTANCEID;
};

struct FoliageShadowPSInput
{
    float4 position : SV_POSITION;
    float2 uv0 : TEXCOORD0;
    float3 world_pos : TEXCOORD1;
};

FoliageShadowPSInput FoliageShadowVSMain(FoliageShadowVSInput v)
{
    FoliageShadowPSInput result;
    result.uv0 = v.uv0;

#if defined(FOLIAGE_INSTANCED)
    const FoliageDecodedInstance inst = DecodeFoliageInstance(v.instance_id, v.position, v.normal, v.tangent.xyz);
    float3 world_pos = inst.origin_ws + mul((float3x3)_MatrixWorld, inst.local_pos_scaled);
    world_pos = ApplyFoliageWind(world_pos, v.position * inst.fade, inst.origin_ws, inst.seed,
                                 _WindAdvectionCur.xyz, _WindAdvectionCur.w);
#else
    const PrimitiveData primitive = LoadPrimitive(v.instance_id);
    const float3 origin_ws = float3(primitive._local_to_world[0][3], primitive._local_to_world[1][3], primitive._local_to_world[2][3]);
    float3 world_pos = TransformPrimitiveToWorld(primitive, v.position);
    world_pos = ApplyFoliageWind(world_pos, v.position, origin_ws, 0.0f, _WindAdvectionCur.xyz, _WindAdvectionCur.w);
#endif
    result.world_pos = world_pos;
    result.position = mul(_MatrixVP, float4(world_pos, 1.0f));
#ifndef CAST_POINT_SHADOW
    if (_ZBufferParams.z > 0.0f)
    {
#if defined(_REVERSED_Z)
        result.position.z = min(result.position.z, result.position.w);
#else
        result.position.z = max(result.position.z, 0.0f);
#endif
    }
#endif
    return result;
}

float FoliageShadowPSMain(FoliageShadowPSInput input) : SV_Depth
{
#ifdef ALPHA_TEST
    const float2 albedo_uv = ResolveMaterialUV(input.uv0, _AlbedoTexUV, _TextureUVTransformMask, 0u);
    float alpha = _AlbedoValue.a;
    if ((_SamplerMask & 1u) != 0u)
        alpha *= _AlbedoTex.SampleBias(g_material_samplers[_AlbedoTexSamplerIndex], albedo_uv, _TextureManualMipBias).a;
    ApplyFoliageAlphaTest(alpha);
#endif

#ifdef CAST_POINT_SHADOW
    const float dis = distance(input.world_pos, _CameraPos.xyz);
    float linear_z = saturate((dis - _ZBufferParams.x) / (_ZBufferParams.y - _ZBufferParams.x));
#if defined(_REVERSED_Z)
    linear_z = 1.0f - linear_z;
#endif
    return linear_z;
#else
    return input.position.z;
#endif
}

//---------------------MotionVector-------------------------
struct FoliageMotionPSInput
{
    float4 position : SV_POSITION;
    float4 clip_pos_cur : TEXCOORD0;
    float4 clip_pos_pre : TEXCOORD1;
    float2 uv0 : TEXCOORD2;
    nointerpolation uint force_zero : TEXCOORD3;
    float fade : TEXCOORD5;
};

FoliageMotionPSInput FoliageMotionVSMain(StandardVSInput v)
{
    FoliageMotionPSInput result;
    result.uv0 = v.uv0;

#if defined(FOLIAGE_INSTANCED)
    const FoliageDecodedInstance inst = DecodeFoliageInstance(v.instance_id, v.position, v.normal, v.tangent.xyz);
    float3 cur_world_pos = inst.origin_ws + mul((float3x3)_MatrixWorld, inst.local_pos_scaled);
    cur_world_pos = ApplyFoliageWind(cur_world_pos, v.position * inst.fade, inst.origin_ws, inst.seed,
                                      _WindAdvectionCur.xyz, _WindAdvectionCur.w);
    float3 pre_world_pos = inst.prev_origin_ws + mul((float3x3)_MatrixWorld_Pre, inst.local_pos_scaled);
    pre_world_pos = ApplyFoliageWind(pre_world_pos, v.position * inst.fade, inst.prev_origin_ws, inst.seed,
                                      _WindAdvectionPrev.xyz, _WindAdvectionPrev.w);
    result.force_zero = 0u;
    result.fade = inst.fade;
#else
    const PrimitiveData primitive = LoadPrimitive(v.instance_id);
    const float3 origin_ws = float3(primitive._local_to_world[0][3], primitive._local_to_world[1][3], primitive._local_to_world[2][3]);
    const float3 prev_origin_ws = float3(primitive._prev_local_to_world[0][3], primitive._prev_local_to_world[1][3], primitive._prev_local_to_world[2][3]);
    float3 cur_world_pos = TransformPrimitiveToWorld(primitive, v.position);
    cur_world_pos = ApplyFoliageWind(cur_world_pos, v.position, origin_ws, 0.0f,
                                      _WindAdvectionCur.xyz, _WindAdvectionCur.w);
    float3 pre_world_pos = TransformPrimitivePreviousToWorld(primitive, v.position);
    pre_world_pos = ApplyFoliageWind(pre_world_pos, v.position, prev_origin_ws, 0.0f,
                                      _WindAdvectionPrev.xyz, _WindAdvectionPrev.w);
    result.force_zero = (primitive._flags & kPrimitiveForceZeroMotion) != 0u ? 1u : 0u;
    result.fade = 1.0f;
#endif
    result.position = mul(_MatrixVP, float4(cur_world_pos, 1.0f));
    result.clip_pos_cur = mul(_MatrixVP_NoJitter, float4(cur_world_pos, 1.0f));
    result.clip_pos_pre = mul(_MatrixVP_Pre, float4(pre_world_pos, 1.0f));
    return result;
}

float4 FoliageMotionPSMain(FoliageMotionPSInput input) : SV_TARGET
{
    if (input.force_zero != 0u)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
#ifdef ALPHA_TEST
    const float2 albedo_uv = ResolveMaterialUV(input.uv0, _AlbedoTexUV, _TextureUVTransformMask, 0u);
    float alpha = _AlbedoValue.a;
    if ((_SamplerMask & 1u) != 0u)
        alpha *= _AlbedoTex.SampleBias(g_material_samplers[_AlbedoTexSamplerIndex], albedo_uv, FoliageMaterialViewMipBias(0u)).a;
    ApplyFoliageAlphaTest(alpha);
#endif
    ApplyFoliageDitherClip(input.position.xy, input.fade);
    return float4(CalculateFoliageNdcMotion(input.clip_pos_cur, input.clip_pos_pre), 1.0f);
}

//---------------------DepthOnly-------------------------
struct FoliageDepthPSInput
{
    float4 position : SV_POSITION;
    float2 uv0 : TEXCOORD0;
};

FoliageDepthPSInput FoliageDepthOnlyVSMain(StandardVSInput v)
{
    FoliageDepthPSInput result;
    result.uv0 = v.uv0;

#if defined(FOLIAGE_INSTANCED)
    const FoliageDecodedInstance inst = DecodeFoliageInstance(v.instance_id, v.position, v.normal, v.tangent.xyz);
    float3 world_pos = inst.origin_ws + mul((float3x3)_MatrixWorld, inst.local_pos_scaled);
    world_pos = ApplyFoliageWind(world_pos, v.position * inst.fade, inst.origin_ws, inst.seed,
                                 _WindAdvectionCur.xyz, _WindAdvectionCur.w);
#else
    const PrimitiveData primitive = LoadPrimitive(v.instance_id);
    const float3 origin_ws = float3(primitive._local_to_world[0][3], primitive._local_to_world[1][3], primitive._local_to_world[2][3]);
    float3 world_pos = TransformPrimitiveToWorld(primitive, v.position);
    world_pos = ApplyFoliageWind(world_pos, v.position, origin_ws, 0.0f, _WindAdvectionCur.xyz, _WindAdvectionCur.w);
#endif
    result.position = mul(_MatrixVP, float4(world_pos, 1.0f));
    return result;
}

float FoliageDepthOnlyPSMain(FoliageDepthPSInput input) : SV_Depth
{
#ifdef ALPHA_TEST
    const float2 albedo_uv = ResolveMaterialUV(input.uv0, _AlbedoTexUV, _TextureUVTransformMask, 0u);
    float alpha = _AlbedoValue.a;
    if ((_SamplerMask & 1u) != 0u)
        alpha *= _AlbedoTex.SampleBias(g_material_samplers[_AlbedoTexSamplerIndex], albedo_uv, FoliageMaterialViewMipBias(0u)).a;
    ApplyFoliageAlphaTest(alpha);
#endif
    return input.position.z;
}
