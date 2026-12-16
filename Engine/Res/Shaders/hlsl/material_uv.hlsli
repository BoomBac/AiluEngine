#ifndef AILU_MATERIAL_UV_HLSLI
#define AILU_MATERIAL_UV_HLSLI

#ifdef __cplusplus
#include "Render/ShaderInteropTypes.h"
namespace Ailu::Render
{
#define AL_UV_INLINE inline
#else
#define AL_UV_INLINE
#endif

// Full scale preserves tiny/zero/negative values. An unset derived slot bit makes a zero-initialized GPU block identity.
AL_UV_INLINE float2 ApplyMaterialUV(float2 uv, float4 transform)
{
    return float2(uv.x * transform.x + transform.z, uv.y * transform.y + transform.w);
}

AL_UV_INLINE float2 ResolveMaterialUV(float2 uv, float4 transform, uint mask, uint slot)
{
    return (mask & (1u << slot)) != 0u ? ApplyMaterialUV(uv, transform) : uv;
}

#undef AL_UV_INLINE
#ifdef __cplusplus
}
#endif
#endif
