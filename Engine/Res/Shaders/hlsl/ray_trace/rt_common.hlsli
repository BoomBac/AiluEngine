#ifndef RT_COMMON_HLSLI
#define RT_COMMON_HLSLI

#include "../light_transport/shared_math.hlsli"
#include "../cbuffer.hlsli"
#if defined(AL_PACKAGE_SHADER_INTEROP)
#include "../../ShaderFeatureInterop.h"
#else
#include "../../../../Inc/Render/ShaderFeatureInterop.h"
#endif

struct DebugRay
{
    float3 pos;
    uint color;
    int aabb_idx;
    uint3 padding;
};
static const uint kMaxDepth = 9;

// 本次求值/采样走的是哪个瓣
static const uint kBSDFLobeReflection = 0u;
static const uint kBSDFLobeTransmission = 1u;
// `_transmission < 1` 时玻璃材质里混合进来的那一份不透明表面着色
static const uint kBSDFLobeOpaque = 3u;

#define LIGHT_TYPE_DIRECTIONAL AL_UNIFIED_LIGHT_TYPE_DIRECTIONAL
#define LIGHT_TYPE_POINT AL_UNIFIED_LIGHT_TYPE_POINT
#define LIGHT_TYPE_SPOT AL_UNIFIED_LIGHT_TYPE_SPOT
#define LIGHT_TYPE_RECT_AREA AL_UNIFIED_LIGHT_TYPE_RECT_AREA
#define LIGHT_TYPE_TRIANGLE_AREA AL_UNIFIED_LIGHT_TYPE_TRIANGLE_AREA
#endif//RT_COMMON_HLSLI
