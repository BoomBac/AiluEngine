#ifndef __GPU_SCENE__
#define __GPU_SCENE__
#if defined(AL_PACKAGE_SHADER_INTEROP)
#include "../../ShaderInterop.h"
#include "../../ShaderFeatureInterop.h"
#else
#include "../../../../Inc/Render/ShaderInterop.h"
#include "../../../../Inc/Render/ShaderFeatureInterop.h"
#endif

StructuredBuffer<PrimitiveData> g_primitive_data : register(t1);
StructuredBuffer<UnifiedLightData> _UnifiedLights : register(t2);

StructuredBuffer<TriangleData> g_scene;
StructuredBuffer<LBVHNode> g_tlas_buffer;
StructuredBuffer<LBVHNode> g_blas_buffer;

#endif
