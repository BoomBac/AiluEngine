#pragma kernel VfxWorldCellGenerate
#include "cs_common.hlsli"
#include "vfx_gpu_interop.hlsli"

struct VfxWorldCell
{
    float4 origin;
    uint4 id_lo;
    uint4 id_hi;
};
StructuredBuffer<VfxWorldCell> _WorldCells;
RWStructuredBuffer<GpuParticleState> _WorldCellState;
RWStructuredBuffer<uint> _WorldCellVisible;
RWStructuredBuffer<uint> _WorldCellArgs;

CBUFFER_START(VfxWorldCellCB)
    uint4 _WorldCellInfo; // total, slots/cell, reduced fixed tick, period
    uint4 _WorldCellSeed;
    float4 _WorldCellCamera;
    float4 _WorldCellRadius; // inner, outer, cell edge, flutter amp
    float4 _WorldCellVelocity; // integrated translation derivative xyz, base size
    float4 _WorldCellColor;
CBUFFER_END

uint WorldCellHash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    return x ^ (x >> 16);
}

uint WorldCellSlotHash(VfxWorldCell cell, uint slot, uint seed)
{
    uint h = WorldCellHash(seed ^ cell.id_lo.x);
    h = WorldCellHash(h ^ cell.id_hi.x);
    h = WorldCellHash(h ^ cell.id_lo.y);
    h = WorldCellHash(h ^ cell.id_hi.y);
    h = WorldCellHash(h ^ cell.id_lo.z);
    h = WorldCellHash(h ^ cell.id_hi.z);
    return WorldCellHash(h ^ WorldCellHash(slot));
}

float WorldCellUnit(uint key)
{
    return (float)(WorldCellHash(key) >> 8u) * (1.0 / 16777216.0);
}

[numthreads(128,1,1)]
void VfxWorldCellGenerate(CSInput input)
{
    uint i=input.DispatchThreadID.x;
    if (i==0)
    {
        _WorldCellArgs[0]=6;
        _WorldCellArgs[1]=_WorldCellInfo.x;
        _WorldCellArgs[2]=0;
        _WorldCellArgs[3]=0;
        _WorldCellArgs[4]=0;
    }
    if (i>=_WorldCellInfo.x)
        return;
    const uint slots=_WorldCellInfo.y;
    const uint slot=i%slots;
    const VfxWorldCell cell=_WorldCells[i/slots];
    const uint h0=WorldCellSlotHash(cell,slot,_WorldCellSeed.x ^ WorldCellHash(_WorldCellSeed.y));
    const uint h1=WorldCellSlotHash(cell,slot,_WorldCellSeed.y ^ WorldCellHash(_WorldCellSeed.x ^ 0x9e3779b9u));
    const float3 jitter=float3(WorldCellUnit(h0^0x1234567u),WorldCellUnit(h0^0xef123u),WorldCellUnit(h0^0x7654321u));
    const float phase=WorldCellUnit(h1) + (float)_WorldCellInfo.z / (float)_WorldCellInfo.w;
    const float theta=6.28318530718 * frac(phase);
    float s,c;
    sincos(theta,s,c);
    const float amp=_WorldCellRadius.w;
    const float3 position=cell.origin.xyz+jitter*_WorldCellRadius.z+float3(s,0,c)*amp;
    const float speed=6.28318530718 * 60.0 / (float)_WorldCellInfo.w;
    const float3 velocity=_WorldCellVelocity.xyz+float3(c,0,-s)*(amp*speed);
    const float d=length(position-_WorldCellCamera.xyz);
    const float fade=1.0-smoothstep(_WorldCellRadius.x,_WorldCellRadius.y,d);
    GpuParticleState p=(GpuParticleState)0;
    p._position=position;
    p._velocity=velocity;
    p._age=frac(phase);
    p._lifetime=1.0;
    p._base_color=_WorldCellColor;
    p._base_color.a*=fade;
    p._base_size=float2(_WorldCellVelocity.w,_WorldCellVelocity.w);
    p._rotation=theta;
    p._angular_velocity=speed;
    p._seed=h0;
    p._serial_lo=h0;
    p._serial_hi=h1;
    p._reserved=slot;
    _WorldCellState[i]=p;
    _WorldCellVisible[i]=i;
}
