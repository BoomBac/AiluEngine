#ifndef PATH_TRACER_BINDINGS_HLSLI
#define PATH_TRACER_BINDINGS_HLSLI

#include "../gpu_scene.hlsli"
#endif // PATH_TRACER_BINDINGS_HLSLI

// Keep resource groups independently includable so each algorithm adds only the bindings it uses.
#ifndef PATH_TRACER_COMMON_BINDINGS_DECLARED
#define PATH_TRACER_COMMON_BINDINGS_DECLARED
#if defined(DXR)
RaytracingAccelerationStructure Scene : register(t0, space0);
StructuredBuffer<MaterialData> g_material_buffer : register(t7);

ConstantBuffer<CBufferPerSceneData> g_perSceneData : register(b0);
ConstantBuffer<CBufferPerCameraData> g_perCamData : register(b1);
ConstantBuffer<UnifiedLightBufferConfig> _UnifiedLightConfig : register(b2);
cbuffer PathTracerSettings : register(b3)
{
    uint _enable_environment_nee;
    uint _PathGuideSampleCount;
};

RWTexture2D<float4> RenderTarget : register(u0);
StructuredBuffer<uint> _PathLightLookup : register(t9, space0);
#if defined(PATH_TRACER_POWER_LIGHT_SAMPLING)
StructuredBuffer<UnifiedLightSamplingData> _UnifiedLightSamplingTable : register(t8, space0);
#endif
#else
StructuredBuffer<MaterialData> g_material_buffer;
StructuredBuffer<uint> _PathLightLookup;
#if defined(PATH_TRACER_POWER_LIGHT_SAMPLING)
StructuredBuffer<UnifiedLightSamplingData> _UnifiedLightSamplingTable;
#endif
#endif
#endif

#if defined(PATH_TRACER_ENVIRONMENT_BINDINGS) && !defined(PATH_TRACER_ENVIRONMENT_BINDINGS_DECLARED)
#define PATH_TRACER_ENVIRONMENT_BINDINGS_DECLARED
TextureCube _EnvironmentSky : register(t3, space0);
#if defined(DXR)
Texture2D<float4> _EnvironmentDistribution : register(t4, space0);
#else
Texture2D<float4> _EnvironmentDistribution;
#if defined(PATH_TRACER_ENVIRONMENT_CDF)
RWTexture2D<float4> _EnvironmentDistributionOutput;
#endif
#endif
#endif

#if defined(PATH_TRACER_GUIDE_BINDINGS) && defined(PATH_TRACER_OIDN_GUIDES) && !defined(PATH_TRACER_GUIDE_BINDINGS_DECLARED)
#define PATH_TRACER_GUIDE_BINDINGS_DECLARED
#if defined(DXR)
RWTexture2D<float4> _PathGuideAlbedo : register(u1);
RWTexture2D<float4> _PathGuideNormal : register(u2);
#else
RWTexture2D<float4> _PathGuideAlbedo;
RWTexture2D<float4> _PathGuideNormal;
#endif
#endif
