#pragma kernel Main
#include "../Engine/Res/Shaders/hlsl/material_sampling.hlsli"
Texture2D _Input : register(t0);
RWStructuredBuffer<float4> _Output : register(u0);
cbuffer ComputeCB : register(b0)
{
    uint _Repeat;
    uint _Clamp;
    uint _Point;
    uint _Linear;
    uint _LodSampler;
};
[numthreads(1,1,1)]
void Main(uint3 id : SV_DispatchThreadID)
{
    _Output[0] = _Input.SampleLevel(g_material_samplers[_Repeat], float2(1.125, 0.125), 0);
    _Output[1] = _Input.SampleLevel(g_material_samplers[_Clamp], float2(1.125, 0.125), 0);
    _Output[2] = _Input.SampleLevel(g_material_samplers[_Point], float2(0.5, 0.125), 0);
    _Output[3] = _Input.SampleLevel(g_material_samplers[_Linear], float2(0.5, 0.125), 0);
    _Output[4] = SampleMaterialTextureLevel(_Input, _LodSampler, float2(0.125, 0.125), 0, 0);
    _Output[5] = SampleMaterialTextureLevel(_Input, _LodSampler, float2(0.125, 0.125), 1, 0);
    for (uint slot = 0u; slot < 6u; ++slot)
    {
        const float4 transform = float4(0, 0, (slot & 1u) != 0u ? 0.375 : 0.125, 0.125);
        _Output[6u + slot] = _Input.SampleLevel(g_material_samplers[_Point],
            ResolveMaterialUV(float2(0.125, 0.125), transform, 1u << slot, slot), 0);
    }
    _Output[12] = _Input.SampleLevel(g_material_samplers[_Point], ResolveMaterialUV(float2(0.125, 0.125), 0.0.xxxx, 0u, 0u), 0);
    _Output[13] = _Input.SampleLevel(g_material_samplers[_Point], ResolveMaterialUV(float2(0.375, 0.125), 0.0.xxxx, 1u, 0u), 0);
    _Output[14] = float4(ResolveMaterialUV(float2(0.25, 0.25), float4(1e-9, 1e-12, 0, 0), 1u, 0u), 0, 1);
    _Output[15] = _Input.SampleLevel(g_material_samplers[_Point],
        ResolveMaterialUV(float2(0.125, 0.125), float4(-1, 1, 0.5, 0), 1u, 0u), 0);
}
