#ifndef __COMMON_CBUFFER__
#define __COMMON_CBUFFER__

#define kMaxDirectionalLight 2
#define kMaxPointLight 32
#define kMaxSpotLight 4
#define kMaxAreaLight 4
#define kMaxCascadeShadowMapSplit 4

#if defined(_REVERSED_Z)
    #define kZFar  0.0f
    #define kZNear 1.0f
#else
    #define kZFar  1.0f
    #define kZNear 0.0f
#endif

#ifdef __cplusplus
    #include <cstddef>
    #include "Framework/Math/ALMath.hpp"
    #include "ShaderInteropTypes.h"
#endif//__cplusplus

#if defined(__cplusplus) || defined(AL_SHADER_INTEROP_CBUFFER_AS_STRUCT)
    #define AL_SHADER_INTEROP_CBUFFER_BEGIN(name, slot) struct name
    #define AL_SHADER_INTEROP_CBUFFER_END ;
#else
    #define AL_SHADER_INTEROP_CBUFFER_BEGIN(name, slot) cbuffer name : register(slot)
    #define AL_SHADER_INTEROP_CBUFFER_END
#endif

// Must stay in sync with Ailu::Render::EMaterialID.
#define AL_MATERIAL_ID_STANDARD 0u
#define AL_MATERIAL_ID_SUBSURFACE 1u
#define AL_MATERIAL_ID_CHECKER 2u
#define AL_MATERIAL_FLAG_ALPHA_BLEND 1u
// C++
#ifdef __cplusplus
namespace Ailu::Render
{
#endif//__cplusplus
    struct ShaderDirectionalAndPointLightData
    {
#ifdef __cplusplus
        ShaderDirectionalAndPointLightData() {};
        union
        {
            float3 _LightDir;
            float3 _LightPos;
        };
#else
    float3 _LightPosOrDir;
#endif//__cplusplus
        float _LightParam0;
        float3 _LightColor;
        float _LightParam1;
        int _shadowmap_index;
        float _ShadowDistance;
        float _constant_bias;
        float _slope_bias;
    };

    struct ShaderSpotlLightData
    {
        float3 _LightDir;
        float _Rdius;
        float3 _LightPos;
        float _LightAngleScale;
        float3 _LightColor;
        float _LightAngleOffset;
        int _shadowmap_index;
        float _ShadowDistance;
        float _constant_bias;
        float _slope_bias;
        float4x4 _shadow_matrix;
    };
    struct ShaderPunctualIESData
    {
        float3 _axis;
        uint _texture_plus_one; // zero = legacy punctual light
        float3 _c0;
        float _ies_pad0;
        float3 _c90;
        float _ies_pad1;
        float3 _radiometric_color_per_cd;
        uint _revision_low; // runtime asset revision for lighting-history invalidation
    };
    struct ShaderArealLightData
    {
        float4 _points[4];
        float3 _LightColor;
        int _is_twosided;
        int _shadowmap_index;
        float _ShadowDistance;
        float _constant_bias;
        float _slope_bias;
        float4x4 _shadow_matrix;
    };

#ifdef __cplusplus
    enum EPrimitiveFlags : uint
    {
        kPrimitiveNone = 0u,
        kPrimitivePerObjectMotion = 1u << 0u,
        kPrimitiveForceZeroMotion = 1u << 1u,
        kPrimitiveSkinned = 1u << 2u
    };
#else
    static const uint kPrimitiveNone = 0u;
    static const uint kPrimitivePerObjectMotion = 1u << 0u;
    static const uint kPrimitiveForceZeroMotion = 1u << 1u;
    static const uint kPrimitiveSkinned = 1u << 2u;
#endif

#ifdef __cplusplus
    enum EPrimitiveDrawFlags : uint
    {
        kPrimitiveDrawNone = 0u,
        kPrimitiveDrawUseInstanceIndex = 1u << 0u
    };
#else
    static const uint kPrimitiveDrawNone = 0u;
    static const uint kPrimitiveDrawUseInstanceIndex = 1u << 0u;
#endif

    struct PrimitiveData
    {
        float4x4 _local_to_world;
        float4x4 _world_to_local;
        float4x4 _prev_local_to_world;
        float _max_inv_scale;
        uint _entity_id;
        uint _material_id;
        uint _submesh_id;
        uint _flags;
        uint _global_triangle_offset;
        uint _blas_node_start;
        uint _blas_node_count;
        uint _position_bindless_idx;
        uint _normal_bindless_idx;
        uint _uv_bindless_idx;
        uint _tangent_bindless_idx;
        uint _index_bindless_idx;
        uint _submesh_triangle_offset;
        uint _submesh_triangle_count;
        uint _gi_data_index;
    };

#if defined(__cplusplus) || defined(AL_SCENE_PRIMITIVE)
    AL_SHADER_INTEROP_CBUFFER_BEGIN(CBufferPrimitiveDrawData, b0)
    {
        uint _primitive_base;
        uint _instance_index_offset;
        uint _flags;
        uint _reserved0;
    } AL_SHADER_INTEROP_CBUFFER_END
#endif

    struct TriangleData
    {
        float3 v0;
        float3 v1;
        float3 v2;
        float3 n0;
        float3 n1;
        float3 n2;
        float2 uv0;
        float2 uv1;
        float2 uv2;
    };

    struct MaterialData
    {
        // -------------------------------------------------
        // Base parameters
        // -------------------------------------------------

        float3 _base_color;          // albedo / baseColor
        float  _metallic;            // [0,1]

        float3 _emission;            // radiance (W·sr⁻¹·m⁻²)
        float  _emission_strength;

        float  _roughness;           // perceptual roughness [0,1]
        float  _specular;            // specular weight (dielectric F0 control)
        float _anisotropy;          // anisotropy [0,1], 0 is isotropic, 1 is fully anisotropic
        float  _ior;                 // index of refraction (1.0 ~ 2.5)
        float  _transmission;        // [0,1] 1 = 全部按玻璃折射, <1 的剩余部分按不透明表面着色

        // -------------------------------------------------
        // Texture indices (bindless / array)
        // -------------------------------------------------

        uint _base_color_tex;
        uint _normal_tex;
        uint _roughness_tex;
        uint _metallic_tex;
        uint _emission_tex;

        float _opacity;             // Base alpha; texture alpha comes from _base_color_tex. Reuses reserved slot.
        uint _material_id;           // EMaterialID (AL_MATERIAL_ID_*), decides how the maps above are interpreted
        // RGB 体积吸收系数 (1/世界单位)，Beer-Lambert: T = exp(-sigma_a * 介质内行程)。
        float3 _sigma_a;
        uint _flags;                 // MaterialFlags
        uint _base_color_sampler;
        uint _normal_sampler;
        uint _roughness_sampler;
        uint _metallic_sampler;
        uint _emission_sampler;
        uint _sampler_padding[3];
        // Full per-slot scale/offset; the derived mask preserves identity for a zero-initialized record.
        float4 _base_color_uv;
        float4 _normal_uv;
        float4 _roughness_uv;
        float4 _metallic_uv;
        float4 _specular_uv;
        float4 _emission_uv;
        uint _uv_transform_mask;
        uint _uv_padding[3];
    };

#ifdef __cplusplus
    static_assert(offsetof(MaterialData, _sigma_a) == 80u, "MaterialData::_sigma_a layout changed");
    static_assert(offsetof(MaterialData, _flags) == 92u, "MaterialData::_flags layout changed");
    static_assert(offsetof(MaterialData, _base_color_uv) == 128u, "MaterialData UV extension changed");
    static_assert(offsetof(MaterialData, _emission_uv) == 208u, "MaterialData emission UV layout changed");
    static_assert(offsetof(MaterialData, _uv_transform_mask) == 224u, "MaterialData UV mask layout changed");
    static_assert(sizeof(MaterialData) == 240u, "MaterialData stride changed");
#endif

    
    struct LBVHNode
    {
        float3 _min;
        float _left_or_tri_offset_or_inst_idx;
        float3 _max;
        float _neg_right_or_tri_count;
    };

#if !defined(AL_SCENE_PRIMITIVE)
    AL_SHADER_INTEROP_CBUFFER_BEGIN(CBufferPerObjectData, b0)
    {
        float4x4 _MatrixWorld;
        float4x4 _MatrixInvWorld;
        float4x4 _MatrixWorld_Pre;
        //x is dynamic,y is force off
        float4 _MotionVectorParam;
        uint _ObjectID;
        uint _SubmeshID;
        // HLSL cbuffer 将数组/float4 对齐到 16-byte 向量边界：用两个标量填充显式占满 216..223，
        // 使 _FoliageWindOverride 在 C++ 与 HLSL 中都位于 offset 224，并与尾部 [4] 填充共同复用原 10 个填充 float。
        float _cbo_padding_prefix0;
        float _cbo_padding_prefix1;
        // x = local strength scale, y/z unused, w = override_active (>0.5). Global wind owns direction/speed/gust.
        float4 _FoliageWindOverride;
        float _cbo_paddings[4];// Padding so the constant buffer is 256-byte aligned.
    } AL_SHADER_INTEROP_CBUFFER_END
#endif

    AL_SHADER_INTEROP_CBUFFER_BEGIN(CBufferPerSceneData, b2)
    {
        float3 _MainlightWorldPosition;
        uint   _FrameIndex;
        float3 _MainlightColor;
        float _cbs_padding1;
        ShaderDirectionalAndPointLightData _DirectionalLights[kMaxDirectionalLight];
        ShaderDirectionalAndPointLightData _PointLights[kMaxPointLight];
        ShaderSpotlLightData _SpotLights[kMaxSpotLight];
        ShaderArealLightData _AreaLights[kMaxAreaLight];
        float4 _ActiveLightCount;
        float4 _Time;     // (t/20,t,t*2,t*3)
        float4 _SinTime;  // sin(t/8),sin(t/4),sin(t/2),sin(t)
        float4 _CosTime;  // cos(t/8),cos(t/4),cos(t/2),cos(t)
        float4 _DeltaTime;//(dt,1/dt,smoothDt,1/smoothDt)
        // x,y,z
        int4 g_VXGI_GridNum;
        //XYZ:center,w:max distance
        float4 g_VXGI_Center;
        //XYZ:cell size,w:min distance
        float4 g_VXGI_GridSize;
        float4 g_VXGI_Size;
        float g_IndirectLightingIntensity;
        float g_EnvironmentIntensity;
        float g_EnvironmentRotation;
        uint _atmosphere_sun_lut_plus_one; // 0 = disabled/unavailable, otherwise bindless SRV + 1
        float4 _WindDirectionAndSpeed;  // xyz: normalized direction, w: base speed (m/s)
        float4 _WindGustAndTurbulence;  // x: gust_strength, y: gust_spatial_freq, z: turbulence, w: cloud_speed_scale
        float4 _WindAdvectionCur;       // xyz: current integrated advection offset, w: current gust phase
        float4 _WindAdvectionPrev;      // xyz: previous integrated advection offset, w: previous gust phase
        float4 _AtmospherePlanet; // xyz: world surface anchor, w: ground radius (m)
        float4 _AtmospherePlanetExtra; // x: atmosphere thickness (m), y: ground albedo
        float4 _WeatherPrecipitation; // effective precipitation, snow fraction, accumulation, master weight
        float4 _WeatherEnvironment; // cloud target, fog target, temperature, humidity
        ShaderPunctualIESData _PointIES[kMaxPointLight];
        ShaderPunctualIESData _SpotIES[kMaxSpotLight];
#ifdef __cplusplus
        float4 _WeatherAlignmentPadding[14]; // preserve CBV 256-byte size contract
#endif
        //float4x4 _JointMatrix[80];
    } AL_SHADER_INTEROP_CBUFFER_END

    AL_SHADER_INTEROP_CBUFFER_BEGIN(CBufferPerCameraData, b3)
    {
        float4x4 _MatrixV;
        float4x4 _MatrixP;
        float4x4 _MatrixVP;//can include jitter
        float4x4 _MatrixVP_NoJitter;
        float4x4 _MatrixIVP;//can include jitter
        float4x4 _MatrixVP_Pre;//no jitter
        float4 _CameraPos;
        //(1/w,1/h,w,h)
        float4 _ScreenParams;
        // x = 1-far/near
        // y = far/near
        // z = x/far
        // w = y/far
        // or in case of a reversed depth buffer (_REVERSED_Z is 1)
        // x = -1+far/near
        // y = 1
        // z = x/far
        // w = 1/far
        float4 _ZBufferParams;
        // x = 1 or -1 (-1 if projection is flipped) 详见https://www.jianshu.com/p/07ccf5ea1494，dx下值为1，这里不使用
        // y = near plane
        // z = far plane
        // w = 1/far plane
        float4 _ProjectionParams;
        float3 _LT;
        float  _matrix_jitter_x;
        float3 _RT;
        float _matrix_jitter_y;
        float3 _LB;
        float _uv_jitter_x;
        float3 _RB;
        float _uv_jitter_y;
        float4x4 _DirectionalShadowMatrix[kMaxCascadeShadowMapSplit];
        float4 _DirectionalShadowSplit[kMaxCascadeShadowMapSplit];
        float4 _DirectionalShadowParams;
        float4 _DirectionalShadowMapParams;
        uint _RenderFeatureFlags;
        float _volumetric_fog_far;
        float _volumetric_fog_enabled;
        float _TextureMipBias;
        float _TextureManualMipBias;
        uint _pre_exposure_ev_texture_index;
        float _pre_exposure;
        float _atmosphere_transport_enabled; // Per-view: independent physical atmosphere transport
        // Hybrid height fog consumes reserved slots, without changing the camera CB size.
        float4 _HeightFogLayer0; // extinction at base (1/m), height (m), falloff (1/m), base medium active (0/1)
        float4 _HeightFogLayer1;
        float4 _HeightFogParams; // enabled, spherical height, far view depth (m), HG g
        float4 _HeightFogFarSource; // ambient source RGB, direct sun multiplier
        float4 _render_view_padding[4];
    } AL_SHADER_INTEROP_CBUFFER_END

#ifdef __cplusplus
    static_assert((sizeof(PrimitiveData) % 16) == 0, "PrimitiveData must preserve StructuredBuffer element alignment");
    //	struct ScenePerMaterialData
    //	{
    //		float4 _BaseColor;
    //		float	 _Roughness;
    //		float3 _Emssive;
    //		float	 _Metallic;
    //		float    _Specular;
    //		// low_bit: metallic|roughness|emssive|normal|albedo
    //		u32 _SamplerMask;
    //		u32 _MaterialID;
    //        float _AlphaCulloff;
    //		float padding2[51]; // Padding so the constant buffer is 256-byte aligned.
    //	};
    static_assert(sizeof(CBufferPrimitiveDrawData) == 16, "Primitive draw root constants must be 16 bytes");
#if !defined(AL_SCENE_PRIMITIVE)
    static_assert(sizeof(CBufferPerObjectData) == 256u, "CBufferPerObjectData must keep its 256-byte layout");
    static_assert(offsetof(CBufferPerObjectData, _FoliageWindOverride) == 224u, "CBufferPerObjectData::_FoliageWindOverride must match HLSL cbuffer alignment");
#endif
    static_assert(sizeof(ShaderPunctualIESData) == 64, "IES profile must match four 16-byte slots");
    static_assert(sizeof(CBufferPerSceneData) <= 65536, "Scene constant buffer exceeds the DX12 CBV limit");
    static_assert((sizeof(CBufferPerSceneData) % 256) == 0, "Constant Buffer size must be 256-byte aligned");
    static_assert((offsetof(CBufferPerSceneData, _WindDirectionAndSpeed) % 16) == 0, "Wind scene constants must be 16-byte aligned");
    static_assert((offsetof(CBufferPerSceneData, _WindAdvectionPrev) - offsetof(CBufferPerSceneData, _WindDirectionAndSpeed)) == 48,
                  "Wind scene constants must stay contiguous");
    //static_assert((sizeof(ScenePerMaterialData) % 256) == 0, "Constant Buffer size must be 256-byte aligned");
    static_assert((sizeof(CBufferPerCameraData) % 256) == 0, "Constant Buffer size must be 256-byte aligned");
#else
#define PerMaterialCBufferBegin                   \
    cbuffer CBufferPerMaterialData : register(b1) \
    {
#define PerMaterialCBufferEnd }
#endif//__cplusplus


#ifdef __cplusplus
}
#endif//__cplusplus


#undef AL_SHADER_INTEROP_CBUFFER_BEGIN
#undef AL_SHADER_INTEROP_CBUFFER_END


#endif// !COMMON_CBUFFER__
