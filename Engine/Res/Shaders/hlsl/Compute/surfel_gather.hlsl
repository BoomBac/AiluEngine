#pragma kernel SurfelGatherCS
#pragma multi_compile SurfelGatherCS AL_RAY_QUERY_DXR_INLINE
#include "../common.hlsli"
#include "../surfel_common.hlsli"
#include "../ray_trace/ray_query.hlsli"
#include "../surfel_visibility.hlsli"
StructuredBuffer<SurfelData> _SurfelPool;
StructuredBuffer<SurfelLightingData> _SurfelLighting;
StructuredBuffer<uint> _SurfelState;
StructuredBuffer<uint2> _SurfelQueryGridCells;
StructuredBuffer<uint> _SurfelQueryGridIndices;
RWStructuredBuffer<uint> _SurfelQueryDebugCounters;


Texture2D<float> _CameraDepthTexture;
Texture2D<float2> _CameraNormalsTexture;
RWTexture2D<float4> _SurfelIrradianceOutput;
CBUFFER_START(SurfelGatherCB)
    float4x4 _GatherInverseVP;
    float4 _GatherSize;
    float4 _GatherSupportScale;
    uint _SurfelQueryEnabled;
    uint _SurfelGridResolution;
    uint _SurfelCascadeCount;
    uint _SurfelMaxCount;
    float _SurfelBaseCellSize;
    float _SurfelTanHalfFov;
    float _SurfelTargetPixelRadius;
    uint _SurfelQueryDebugEnabled;
    uint _SurfelTimeTick;
    uint _VisibilityLeafCount;
    float4 _SurfelGridCenter;
CBUFFER_END
#include "../surfel_visibility_bounds.hlsli"
#include "../surfel_query.hlsli"

[numthreads(8, 8, 1)]
void SurfelGatherCS(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= _GatherSize.xy)) return;
    const float depth = _CameraDepthTexture[id.xy];
    if (depth <= 0.0f) { _SurfelIrradianceOutput[id.xy] = 0.0f.xxxx; return; }
    const float2 uv = (float2(id.xy) + 0.5f) / _GatherSize.xy;
    const float3 position = ComputeWorldSpacePosition(uv, depth, _GatherInverseVP);
    const float3 normal = UnpackNormal(_CameraNormalsTexture[id.xy]);
    float3 irradiance;
    const bool valid = SampleSurfelIrradianceWithSupport(position, normal, _GatherSupportScale.x, _GatherSupportScale.y, irradiance);
    _SurfelIrradianceOutput[id.xy] = float4(irradiance, valid ? 1.0f : 0.0f);
}
