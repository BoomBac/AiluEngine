#pragma kernel FoliagePrepare
#pragma kernel FoliageCull

#include "cs_common.hlsli"
#if defined(AL_PACKAGE_SHADER_INTEROP)
    #include "../ShaderFeatureInterop.h"
#elif defined(D3D_COMPILE)
    #include "Inc/Render/ShaderFeatureInterop.h"
#else
    #include "../../../../Inc/Render/ShaderFeatureInterop.h"
#endif

StructuredBuffer<FoliageInstanceData> _FoliageInstances;
StructuredBuffer<FoliageGpuBucketDesc> _FoliageBuckets;
StructuredBuffer<FoliageCullItem> _FoliageCullItems;
// Stored as tightly packed uints (5 per D3D12_DRAW_INDEXED_ARGUMENTS) so the count field can be
// atomically incremented without a separate count pass. D3D12 ExecuteIndirect reads the raw bytes.
RWStructuredBuffer<uint> _FoliageBatchArgs;
RWStructuredBuffer<uint> _FoliageVisibleIndices;
RWStructuredBuffer<uint> _FoliageCullStats;
Texture2D _FoliageHistoryHZB;

CBUFFER_START(FoliageCullCB)
    float4x4 _FoliageViewProj;
    float4x4 _FoliagePrevViewProj;
    float4x4 _FoliageWorld;
    float4 _FoliageCameraPos;
    // x: viewport width, y: viewport height, z: projection x scale, w: projection y scale
    float4 _FoliageViewParams;
    // x: previous HZB base width, y: previous HZB base height, z: previous HZB mip count, w: previous projection y scale
    float4 _FoliagePrevViewParams;
    // x: use history HZB, y: shadow view, z: depth bias, w: reserved
    float4 _FoliageCullParams;
    // x: item offset for this dispatch, y: item count, z: total bucket count, w: total item count
    float4 _FoliageDispatchParams;
    // x: total candidate instances for this stage
    float4 _FoliageStatsParams;
CBUFFER_END

[numthreads(64, 1, 1)]
void FoliagePrepare(CSInput input)
{
    const uint tid = input.GroupThreadID.x;
    const uint total_buckets = (uint)_FoliageDispatchParams.z;
    if (tid == 0u)
    {
        _FoliageCullStats[0] = (uint)_FoliageStatsParams.x;
        _FoliageCullStats[1] = 0u;
        _FoliageCullStats[2] = 0u;
        _FoliageCullStats[3] = 0u;
        _FoliageCullStats[4] = 0u;
        _FoliageCullStats[5] = total_buckets;
        _FoliageCullStats[6] = (uint)_FoliageDispatchParams.w;
        _FoliageCullStats[7] = 0u;
    }
    for (uint bucket_index = tid; bucket_index < total_buckets; bucket_index += 64u)
    {
        const FoliageGpuBucketDesc bucket = _FoliageBuckets[bucket_index];
        const uint base = bucket._args_index * 5u;
        _FoliageBatchArgs[base + 0u] = bucket._index_count;
        _FoliageBatchArgs[base + 1u] = 0u;
        _FoliageBatchArgs[base + 2u] = bucket._start_index_location;
        _FoliageBatchArgs[base + 3u] = (uint)bucket._base_vertex_location;
        _FoliageBatchArgs[base + 4u] = bucket._visible_offset;
    }
}

float4 NormalizeFoliagePlane(float4 plane)
{
    const float len = length(plane.xyz);
    return len > 1e-6f ? plane / len : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

float SampleHistoryHzbFar(uint2 pixel, uint mip)
{
    return _FoliageHistoryHZB.Load(int3(int2(pixel), (int)mip)).g;
}

bool IsFoliageOccludedByHistoryHzb(FoliageCullItem item, float3 center_ws, float radius)
{
    const float3 radii = radius.xxx;
    float4 clip[8];
    float min_ndc_x = 1.0e9f;
    float max_ndc_x = -1.0e9f;
    float min_ndc_y = 1.0e9f;
    float max_ndc_y = -1.0e9f;
#if defined(_REVERSED_Z)
    float near_depth = -1.0e9f;
#else
    float near_depth = 1.0e9f;
#endif
    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3((corner & 1u) != 0u ? radius : -radius,
                                     (corner & 2u) != 0u ? radius : -radius,
                                     (corner & 4u) != 0u ? radius : -radius);
        const float4 c = mul(_FoliagePrevViewProj, float4(center_ws + offset, 1.0f));
        if (c.w <= 1.0e-4f)
            return false;
        const float3 ndc = c.xyz / c.w;
        min_ndc_x = min(min_ndc_x, ndc.x);
        max_ndc_x = max(max_ndc_x, ndc.x);
        min_ndc_y = min(min_ndc_y, ndc.y);
        max_ndc_y = max(max_ndc_y, ndc.y);
#if defined(_REVERSED_Z)
        near_depth = max(near_depth, ndc.z);
#else
        near_depth = min(near_depth, ndc.z);
#endif
    }
    if (max_ndc_x < -1.0f || min_ndc_x > 1.0f || max_ndc_y < -1.0f || min_ndc_y > 1.0f)
        return false;
    const float2 hzb_size = float2(_FoliagePrevViewParams.x, _FoliagePrevViewParams.y);
    if (hzb_size.x < 1.0f || hzb_size.y < 1.0f || _FoliagePrevViewParams.z < 0.5f)
        return false;
    const float2 uv_min = float2(min_ndc_x * 0.5f + 0.5f, 0.5f - max_ndc_y * 0.5f);
    const float2 uv_max = float2(max_ndc_x * 0.5f + 0.5f, 0.5f - min_ndc_y * 0.5f);
    const float2 clamped_min = clamp(uv_min, float2(0.0f, 0.0f), float2(1.0f, 1.0f));
    const float2 clamped_max = clamp(uv_max, float2(0.0f, 0.0f), float2(1.0f, 1.0f));
    const uint2 base_size = max(uint2(hzb_size), uint2(1u, 1u));
    const uint2 pmin = min(uint2(clamped_min * float2(base_size)), base_size - uint2(1u, 1u));
    const uint2 pmax = min(uint2(clamped_max * float2(base_size)), base_size - uint2(1u, 1u));
    const float2 rect_px = float2(pmax - pmin) + float2(1.0f, 1.0f);
    const uint max_mip = (uint)max(_FoliagePrevViewParams.z - 1.0f, 0.0f);
    const uint mip = (uint)clamp(ceil(log2(max(rect_px.x, rect_px.y))), 0.0f, (float)max_mip);
    const uint2 mip_size = max(base_size >> mip, uint2(1u, 1u));
#if defined(_REVERSED_Z)
    float far_depth = 1.0f;
#else
    float far_depth = 0.0f;
#endif
    [unroll]
    for (uint index = 0u; index < 4u; ++index)
    {
        const uint2 source_px = uint2((index & 1u) != 0u ? pmax.x : pmin.x,
                                      (index & 2u) != 0u ? pmax.y : pmin.y);
        const uint2 pixel = min(source_px >> mip, mip_size - uint2(1u, 1u));
        const float sample_far = SampleHistoryHzbFar(pixel, mip);
#if defined(_REVERSED_Z)
        far_depth = min(far_depth, sample_far);
#else
        far_depth = max(far_depth, sample_far);
#endif
    }
    const float bias = max(_FoliageCullParams.z, 0.0f);
#if defined(_REVERSED_Z)
    return near_depth < far_depth - bias;
#else
    return near_depth > far_depth + bias;
#endif
}

[numthreads(64, 1, 1)]
void FoliageCull(CSInput input)
{
    const uint item_offset = (uint)_FoliageDispatchParams.x;
    const uint item_count = (uint)_FoliageDispatchParams.y;
    const uint group_item = input.GroupID.x;
    if (group_item >= item_count)
        return;
    const FoliageCullItem item = _FoliageCullItems[item_offset + group_item];
    const uint lod_count = max(1u, min(item._lod_count, 4u));
    const bool shadow_view = _FoliageCullParams.y > 0.5f;
    const bool use_hzb = _FoliageCullParams.x > 0.5f && !shadow_view;

    const float4 r0 = float4(_FoliageViewProj[0][0], _FoliageViewProj[0][1], _FoliageViewProj[0][2], _FoliageViewProj[0][3]);
    const float4 r1 = float4(_FoliageViewProj[1][0], _FoliageViewProj[1][1], _FoliageViewProj[1][2], _FoliageViewProj[1][3]);
    const float4 r2 = float4(_FoliageViewProj[2][0], _FoliageViewProj[2][1], _FoliageViewProj[2][2], _FoliageViewProj[2][3]);
    const float4 r3 = float4(_FoliageViewProj[3][0], _FoliageViewProj[3][1], _FoliageViewProj[3][2], _FoliageViewProj[3][3]);
    const float4 planes[6] = {
        NormalizeFoliagePlane(r3 + r0), // left
        NormalizeFoliagePlane(r3 - r0), // right
        NormalizeFoliagePlane(r3 + r1), // bottom
        NormalizeFoliagePlane(r3 - r1), // top
        NormalizeFoliagePlane(r2),      // near (clip z >= 0)
        NormalizeFoliagePlane(r3 - r2), // far (clip z <= w)
    };
    const float world_scale = max(length(mul((float3x3)_FoliageWorld, float3(1.0f, 0.0f, 0.0f))),
                                  max(length(mul((float3x3)_FoliageWorld, float3(0.0f, 1.0f, 0.0f))),
                                      length(mul((float3x3)_FoliageWorld, float3(0.0f, 0.0f, 1.0f)))));

    for (uint local_index = input.GroupThreadID.x; local_index < item._instance_count; local_index += 64u)
    {
        const uint instance_index = item._instance_offset + local_index;
        const FoliageInstanceData inst = _FoliageInstances[instance_index];
        const float max_scale = max(abs(inst._scale.x), max(abs(inst._scale.y), abs(inst._scale.z)));
        const float3 local_center = float3(0.0f, item._local_bounds_center_radius.y * inst._scale.y, 0.0f);
        const float3 center_ws = mul(_FoliageWorld, float4(inst._position + local_center, 1.0f)).xyz;
        // Conservative sphere expansion covers non-uniform scale, rotation and wind sway without reading material data.
        const float radius = max(item._local_bounds_center_radius.w, 1.0f) * max_scale * world_scale * 1.35f + 0.05f;

        bool frustum_outside = false;
        [unroll]
        for (uint plane_index = 0u; plane_index < 6u; ++plane_index)
        {
            // Directional shadow views pancake casters behind the light near plane; keep them visible.
            if (shadow_view && plane_index == 4u)
                continue;
            const float4 plane = planes[plane_index];
            const float distance_to_plane = dot(plane.xyz, center_ws) + plane.w;
            if (distance_to_plane < -radius)
            {
                frustum_outside = true;
                break;
            }
        }
        if (frustum_outside)
        {
            InterlockedAdd(_FoliageCullStats[1], 1u);
            continue;
        }

        const float distance_to_camera = length(center_ws - _FoliageCameraPos.xyz);
        if (item._cull_distance > 0.0f && distance_to_camera - radius > item._cull_distance)
        {
            InterlockedAdd(_FoliageCullStats[2], 1u);
            continue;
        }

        uint lod = 0u;
        if (!shadow_view && lod_count > 1u)
        {
            const float4 clip_center = mul(_FoliageViewProj, float4(center_ws, 1.0f));
            const float view_w = max(abs(clip_center.w), 1.0e-4f);
            const float screen_relative = radius * _FoliageViewParams.w / view_w;
            const float seed = float((inst._packed_rot_seed >> 24u) & 0xffu) / 255.0f;
            const float jitter = 0.9f + seed * 0.2f;
            for (uint lod_index = 0u; lod_index + 1u < lod_count; ++lod_index)
            {
                const FoliageGpuBucketDesc bucket = _FoliageBuckets[item._first_bucket + lod_index];
                bool downgrade = false;
                if (bucket._screen_transition > 0.0f && screen_relative < bucket._screen_transition * jitter)
                    downgrade = true;
                if (bucket._max_distance > 0.0f && distance_to_camera > bucket._max_distance * jitter)
                    downgrade = true;
                if (!downgrade)
                    break;
                lod = lod_index + 1u;
            }
        }

        if (use_hzb)
        {
            if (IsFoliageOccludedByHistoryHzb(item, center_ws, radius))
            {
                InterlockedAdd(_FoliageCullStats[3], 1u);
                continue;
            }
        }

        const uint bucket_index = item._first_bucket + lod;
        const FoliageGpuBucketDesc chosen = _FoliageBuckets[bucket_index];
        uint slot = 0u;
        InterlockedAdd(_FoliageBatchArgs[chosen._args_index * 5u + 1u], 1u, slot);
        _FoliageVisibleIndices[chosen._visible_offset + slot] = instance_index;
        InterlockedAdd(_FoliageCullStats[4], 1u);
    }
}
