#pragma kernel CSMain
#include "cs_common.hlsli"

TEXTURE2D(_DepthInput)

RWTEXTURE2D(_HZ_Buffer_Mip1, float2)
RWTEXTURE2D(_HZ_Buffer_Mip2, float2)
RWTEXTURE2D(_HZ_Buffer_Mip3, float2)
RWTEXTURE2D(_HZ_Buffer_Mip4, float2)

CBUFFER_START(CB_HZB)
    uint NumMipLevels;	// Number of OutMips to write: [1-4]
    float4 HZInputParams; // xy: _DepthInput dimensions, z: >0.5 when _DepthInput is already 2-channel min-max HZB
CBUFFER_END

static const uint2 kOffset[4] = {
    uint2(0,0),
    uint2(1,0),
    uint2(0,1),
    uint2(1,1),
};
float2 CalculateHZ(float2 value0, float2 value1, float2 value2, float2 value3)
{
#if defined(_REVERSED_Z)
    return float2(max(max(value0.x, value1.x), max(value2.x, value3.x)),
                  min(min(value0.y, value1.y), min(value2.y, value3.y)));
#else
    return float2(min(min(value0.x, value1.x), min(value2.x, value3.x)),
                  max(max(value0.y, value1.y), max(value2.y, value3.y)));
#endif
}

groupshared float2 hiz_buffer[64];
[numthreads(8,8,1)]
void CSMain(CSInput input)
{
    const uint2 index = input.DispatchThreadID.xy * 2;
    const uint2 input_size = uint2((uint)max(HZInputParams.x, 1.0f), (uint)max(HZInputParams.y, 1.0f));
    const bool is_minmax_input = HZInputParams.z > 0.5f;
    float2 quad_depth[4];
    for(int i = 0; i < 4; i++)
    {
        uint2 pos = index + kOffset[i];
        if (pos.x < input_size.x && pos.y < input_size.y)
        {
            if (is_minmax_input)
                quad_depth[i] = LOAD_TEXTURE2D_LOD(_DepthInput, pos, 0).rg;
            else
            {
                const float d = LOAD_TEXTURE2D_LOD(_DepthInput, pos, 0).r;
                quad_depth[i] = float2(d, d);
            }
        }
        else
            quad_depth[i] = float2(kZFar, kZNear);
    }
    float2 hz = CalculateHZ(quad_depth[0], quad_depth[1], quad_depth[2], quad_depth[3]);
    _HZ_Buffer_Mip1[input.DispatchThreadID.xy] = hz;
    if (NumMipLevels == 1)
        return;
    hiz_buffer[input.GroupIndex] = hz;
    GroupMemoryBarrierWithGroupSync();
    // With low three bits for X and high three bits for Y, this bit mask
    // (binary: 001001) checks that X and Y are even. 偶数索引线程执行
    if ((input.GroupIndex & 0x9 ) == 0)
    {
        quad_depth[0] = hz;
        quad_depth[1] = hiz_buffer[input.GroupIndex + 0x01];
        quad_depth[2] = hiz_buffer[input.GroupIndex + 0x08];
        quad_depth[3] = hiz_buffer[input.GroupIndex + 0x09];
        hz = CalculateHZ(quad_depth[0], quad_depth[1], quad_depth[2], quad_depth[3]);
        _HZ_Buffer_Mip2[input.DispatchThreadID.xy / 2] = hz;
    }
    if (NumMipLevels == 2)
        return;
    hiz_buffer[input.GroupIndex] = hz;
    GroupMemoryBarrierWithGroupSync();
    // This bit mask (binary: 011011) checks that X and Y are multiples of four.
    if ((input.GroupIndex & 0x1B ) == 0)
    {
        quad_depth[0] = hz;
        quad_depth[1] = hiz_buffer[input.GroupIndex + 0x02];
        quad_depth[2] = hiz_buffer[input.GroupIndex + 0x10];
        quad_depth[3] = hiz_buffer[input.GroupIndex + 0x12];
        hz = CalculateHZ(quad_depth[0], quad_depth[1], quad_depth[2], quad_depth[3]);
        _HZ_Buffer_Mip3[input.DispatchThreadID.xy / 4] = hz;
    }
    if ( NumMipLevels == 3 )
        return;
    hiz_buffer[input.GroupIndex] = hz;
    GroupMemoryBarrierWithGroupSync();
    if (input.GroupIndex == 0)
    {
        quad_depth[0] = hz;
        quad_depth[1] = hiz_buffer[input.GroupIndex + 0x04];
        quad_depth[2] = hiz_buffer[input.GroupIndex + 0x20];
        quad_depth[3] = hiz_buffer[input.GroupIndex + 0x24];
        hz = CalculateHZ(quad_depth[0], quad_depth[1], quad_depth[2], quad_depth[3]);
        _HZ_Buffer_Mip4[input.DispatchThreadID.xy / 8] = hz;
    }
}