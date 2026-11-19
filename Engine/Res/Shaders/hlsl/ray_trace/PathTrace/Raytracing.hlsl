//*********************************************************
//
// Copyright (c) Microsoft. All rights reserved.
// This code is licensed under the MIT License (MIT).
//
//*********************************************************

#ifndef RAYTRACING_HLSL
#define RAYTRACING_HLSL

#define AL_SHADER_INTEROP_CBUFFER_AS_STRUCT 1
#define DXR

#pragma multi_compile _ PATH_TRACER_MNEE
#pragma multi_compile _ PATH_TRACER_POWER_LIGHT_SAMPLING
#pragma multi_compile _ PATH_TRACER_OIDN_GUIDES

#if defined(AL_PACKAGE_SHADER_INTEROP)
#include "../../../ShaderInterop.h"
#else
#include "../../../../../Inc/Render/ShaderInterop.h"
#endif

#include "path_tracer_bindings.hlsli"
#include "../rt_common.hlsli"
#include "../sampling.hlsli"
#include "../../sampler.hlsli"
#include "../../bindless.hlsli"

#ifndef RAY_FLAG_NONE
#define RAY_FLAG_NONE 0x0
#endif

// 路径最大顶点数（界面穿越次数）。
uint GetUnifiedLightCount()
{
    return _UnifiedLightConfig._light_count;
}

float3 RayUnproject(float2 screen_pos, float depth, float4x4 inv_vp)
{
    screen_pos.y = 1.0f - screen_pos.y;
    float4 clip_pos = float4(2.0f * screen_pos - 1.0f, depth, 1.0f);
    float4 world_pos = mul(inv_vp, clip_pos);
    world_pos /= world_pos.w;
    return world_pos.xyz;
}

#include "path_tracer_dxr_backend.hlsli"

#endif // RAYTRACING_HLSL
