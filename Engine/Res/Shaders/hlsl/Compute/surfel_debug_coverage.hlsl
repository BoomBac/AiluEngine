#pragma kernel SurfelDebugCoverageCS

#include "../common.hlsli"
#include "../surfel_debug_common.hlsli"

StructuredBuffer<SurfelDebugData> _DebugSurfelPool;

CBUFFER_START(SurfelDebugCoverageCB)
    float4x4 _DebugCoverageInvVP;
    float4 _DebugCoverageSize;
    uint _DebugSurfelCount;
    uint3 _DebugCoveragePadding;
CBUFFER_END

TEXTURE2D(_CameraDepthTexture)
TEXTURE2D(_CameraNormalsTexture)
RWTEXTURE2D(_DebugCoverageTexture, float)

static const float kInvalidCoverage = 1.0e20f;

bool IsBackgroundDepth(float depth)
{
#if defined(_REVERSED_Z)
    return depth <= 0.00001f;
#else
    return depth >= 0.99999f;
#endif
}

float ComputeDebugCoverageWeight(float3 position, float3 normal, SurfelDebugData surfel)
{
    if ((surfel._flags & kSurfelDebugValidFlag) == 0u || surfel._radius <= 0.0f)
        return 0.0f;
    float normal_len_sq = dot(surfel._normal, surfel._normal);
    float3 surfel_normal = normal_len_sq > 1e-8f ? surfel._normal * rsqrt(normal_len_sq) : float3(0.0f, 1.0f, 0.0f);
    float3 delta = position - surfel._position;
    float plane_distance = abs(dot(delta, surfel_normal));
    float distance_sq = dot(delta, delta);
    float tangent_distance = sqrt(max(distance_sq - plane_distance * plane_distance, 0.0f));
    float radial_weight = saturate(1.0f - tangent_distance / surfel._radius);
    float normal_weight = saturate(dot(normal, surfel_normal));
    float plane_weight = saturate(1.0f - plane_distance / surfel._radius);
    return radial_weight * normal_weight * plane_weight;
}

[numthreads(16, 16, 1)]
void SurfelDebugCoverageCS(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    uint2 pixel_index = dispatch_thread_id.xy;
    uint width = (uint)_DebugCoverageSize.x;
    uint height = (uint)_DebugCoverageSize.y;
    if (pixel_index.x >= width || pixel_index.y >= height)
        return;

    float depth = _CameraDepthTexture.Load(int3(pixel_index, 0)).r;
    if (IsBackgroundDepth(depth))
    {
        _DebugCoverageTexture[pixel_index] = kInvalidCoverage;
        return;
    }

    float2 packed_normal = _CameraNormalsTexture.Load(int3(pixel_index, 0)).xy;
    float3 world_normal = UnpackNormal(packed_normal);
    if (dot(world_normal, world_normal) < 0.5f)
    {
        _DebugCoverageTexture[pixel_index] = kInvalidCoverage;
        return;
    }

    float2 uv = (float2(pixel_index) + 0.5f) * _DebugCoverageSize.zw;
    float3 world_position = Unproject(uv, depth, _DebugCoverageInvVP);

    float coverage = 0.0f;
    for (uint i = 0u; i < _DebugSurfelCount; ++i)
    {
        coverage += ComputeDebugCoverageWeight(world_position, world_normal, _DebugSurfelPool[i]);
    }
    _DebugCoverageTexture[pixel_index] = coverage;
}
