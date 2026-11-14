#pragma kernel SurfelVisibilityBoundsCS
#pragma kernel SurfelVisibilityReduceCS
#include "../common.hlsli"
#include "../bindless.hlsli"

StructuredBuffer<PrimitiveData> _VisibilityPrimitives;
RWStructuredBuffer<float4> _VisibilityBoundsWrite;
cbuffer VisibilityBoundsCB
{
    uint _VisibilityPrimitiveCount;
    uint _VisibilityLeafCount;
    uint _VisibilityBuildOffset;
    uint _VisibilityBuildCount;
    uint _VisibilityBoundsSupported;
};
groupshared float3 s_minimum[64];
groupshared float3 s_maximum[64];

[numthreads(64, 1, 1)]
void SurfelVisibilityBoundsCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    const uint leaf = group.x + group.y * 65535u;
    if (leaf >= _VisibilityLeafCount) return;
    float3 minimum = 3.402823e38f.xxx, maximum = -3.402823e38f.xxx;
    if (_VisibilityBoundsSupported == 0u)
    {
        minimum = -3.402823e38f.xxx; maximum = 3.402823e38f.xxx;
    }
    else if (leaf < _VisibilityPrimitiveCount)
    {
        const PrimitiveData primitive = _VisibilityPrimitives[leaf];
        if (primitive._submesh_triangle_count > 0u)
        {
            if (!valid_bindless_handle(primitive._index_bindless_idx) || !valid_bindless_handle(primitive._position_bindless_idx))
            {
                minimum = -3.402823e38f.xxx; maximum = 3.402823e38f.xxx;
            }
            else
            {
                ByteAddressBuffer indices = g_bindless_index_buffer[NonUniformResourceIndex(primitive._index_bindless_idx)];
                ByteAddressBuffer positions = g_bindless_vertex_buffer[NonUniformResourceIndex(primitive._position_bindless_idx)];
                for (uint i = lane; i < primitive._submesh_triangle_count * 3u; i += 64u)
                {
                    const uint index = indices.Load((primitive._submesh_triangle_offset * 3u + i) * 4u);
                    const float3 local_position = asfloat(positions.Load3(index * 12u));
                    const float3 position = mul(primitive._local_to_world, float4(local_position, 1)).xyz;
                    if (!all(isfinite(position))) { minimum = -3.402823e38f.xxx; maximum = 3.402823e38f.xxx; break; }
                    // Include the absolute dot-product magnitude so large cancelling transforms remain conservative.
                    const float3 magnitude = mul(abs(primitive._local_to_world), float4(abs(local_position), 1)).xyz;
                    const float3 margin = 1e-5f.xxx + magnitude * 2e-6f;
                    minimum = min(minimum, position - margin); maximum = max(maximum, position + margin);
                }
            }
        }
    }
    s_minimum[lane] = minimum; s_maximum[lane] = maximum;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 32u; stride > 0u; stride >>= 1u)
    {
        if (lane < stride)
        {
            s_minimum[lane] = min(s_minimum[lane], s_minimum[lane + stride]);
            s_maximum[lane] = max(s_maximum[lane], s_maximum[lane + stride]);
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0u)
    {
        const uint node = _VisibilityLeafCount + leaf;
        _VisibilityBoundsWrite[node * 2u] = float4(s_minimum[0], 0);
        _VisibilityBoundsWrite[node * 2u + 1u] = float4(s_maximum[0], 0);
    }
}

[numthreads(64, 1, 1)]
void SurfelVisibilityReduceCS(uint3 id : SV_DispatchThreadID)
{
    const uint index = id.x + id.y * (65535u * 64u);
    if (index >= _VisibilityBuildCount) return;
    const uint node = _VisibilityBuildOffset + index;
    _VisibilityBoundsWrite[node * 2u] = min(_VisibilityBoundsWrite[node * 4u], _VisibilityBoundsWrite[node * 4u + 2u]);
    _VisibilityBoundsWrite[node * 2u + 1u] = max(_VisibilityBoundsWrite[node * 4u + 1u], _VisibilityBoundsWrite[node * 4u + 3u]);
}
