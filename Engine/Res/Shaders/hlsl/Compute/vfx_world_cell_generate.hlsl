#pragma kernel VfxWorldCellGenerate
#pragma kernel VfxSnowWorldCellTumblingGenerate
#include "cs_common.hlsli"
#include "vfx_gpu_interop.hlsli"
#include "snow_world_cell_orientation.hlsli"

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
Texture2D<float> _WorldCellExposure;

CBUFFER_START(VfxWorldCellCB)
    uint4 _WorldCellInfo; // total, slots/cell, reduced fixed tick, period
    uint4 _WorldCellSeed;
    float4 _WorldCellCamera;
    float4 _WorldCellRadius; // inner, outer, cell edge, flutter amp
    float4 _WorldCellVelocity; // integrated translation derivative xyz, base size
    float4 _WorldCellColor;
    float4 _WorldCellControls; // density (or snow layers), size variation, mode (0/1/2), exposure valid
    float4 _WorldCellExposureBounds; // min XZ, extent XZ
    float4 _WorldCellWorldAnchor;
    // Private producer CB append; old entry retains original field offsets.
    float4 _SnowMotion; // periodic fixed+fractional time, flutter derivative m/s, wind blend, blend derivative /s
    float4 _SnowWind; // continuous shared gust phase radians, angular phase rate rad/s, angular amplitude rad, paused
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

float3 SnowRandomAxis(uint seed)
{
    float y=WorldCellUnit(seed^0xa3842f9u)*2.f-1.f;
    float s,c;sincos(6.28318530718f*WorldCellUnit(seed^0x8f42731u),s,c);
    float radius=sqrt(max(1.f-y*y,0.f));
    return float3(radius*c,y,radius*s);
}
float4 SnowInitialOrientation(uint seed)
{
    // Shoemake: uniform SO(3), stable per world-cell slot.
    float u=WorldCellUnit(seed^0x5a02131u);
    float s0,c0,s1,c1;
    sincos(6.28318530718f*WorldCellUnit(seed^0x354362u),s0,c0);
    sincos(6.28318530718f*WorldCellUnit(seed^0x7f34a91u),s1,c1);
    return float4(sqrt(1.f-u)*s0,sqrt(1.f-u)*c0,sqrt(u)*s1,sqrt(u)*c1);
}
float SnowGustSpatialPhase(VfxWorldCell cell,float3 jitter)
{
    // Periodic, coherent fixed spatial field in source-lattice coordinates;
    // modulo 32 cells is exact even across signed64 IDs / anchor changes.
    // It is a stylized local perturbation, not EvaluateGlobalWind fluid advection.
    float3 xyz=float3(cell.id_lo.xyz&31u)+jitter;
    return 6.28318530718f*frac(dot(xyz,float3(1.f,0.f,2.f))/32.f);
}

void GenerateWorldCell(CSInput input,bool snowTumbling)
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
    const float phase=WorldCellUnit(h1) + (snowTumbling?_SnowMotion.x:(float)_WorldCellInfo.z/(float)_WorldCellInfo.w);
    const float theta=6.28318530718 * frac(phase);
    float s,c;
    sincos(theta,s,c);
    const float amp=_WorldCellRadius.w;
    float3 displacement=float3(s,0,c)*amp;
    const float speed=6.28318530718 * 60.0 / (float)_WorldCellInfo.w;
    float3 fluctuationVelocity=float3(c,0,-s)*(amp*speed);
    float gustPhase=0.f;
    if(snowTumbling)
    {
        // Blend bounded intrinsic flutter with a coherent gust/turbulence
        // perturbation. Both basis vectors are <=1, so existing CPU culling
        // amplitude bound stays valid. Mean wind velocity is not spin rate.
        gustPhase=_SnowWind.x+SnowGustSpatialPhase(cell,jitter);
        float gs,gc,ls,lc;
        sincos(gustPhase,gs,gc);
        sincos(gustPhase+0.7853981634f,ls,lc);
        const float3 base=float3(s,0,c), baseRate=float3(c,0,-s)*speed*(1.f-_SnowWind.w);
        const float3 gust=float3(.7f*gs,.3f*ls,.7f*gc);
        const float3 gustRate=float3(.7f*gc,.3f*lc,-.7f*gs)*_SnowWind.y;
        const float weight=.5f*saturate(_SnowMotion.z), rate=.5f*_SnowMotion.w;
        const float3 shape=lerp(base,gust,weight);
        displacement=amp*shape;
        fluctuationVelocity=_SnowMotion.y*shape+amp*(lerp(baseRate,gustRate,weight)+rate*(gust-base));
    }
    const float3 position=cell.origin.xyz+jitter*_WorldCellRadius.z+displacement;
    const float3 velocity=(snowTumbling?_WorldCellVelocity.xyz*(1.f-_SnowWind.w):_WorldCellVelocity.xyz)+fluctuationVelocity;
    const float d=length(position-_WorldCellCamera.xyz);
    float fade= _WorldCellControls.z>0.5 ? 1.0 : 1.0-smoothstep(_WorldCellRadius.x,_WorldCellRadius.y,d);
    const float occupancy=WorldCellUnit(h1^0x285ab7u);
    if (_WorldCellControls.z>1.5)
    {
        // Mirrors Weather/SnowfallLattice.h: fixed 32-slot layers. No global
        // normalization when the dispatched slot count changes.
        const float fraction=saturate(_WorldCellControls.x-(float)(slot/32u));
        const float width=min(1.0/32.0,max(1.0-occupancy,1e-6));
        fade*=fraction>=1.0?1.0:saturate((fraction-occupancy)/width);
    }
    else
    {
        // Legacy generic world-cell opacity unchanged.
        fade*=(_WorldCellControls.x>=1.0)?1.0:saturate((_WorldCellControls.x-occupancy)*32.0);
    }
    if (_WorldCellControls.w>0.5)
    {
        const float3 world=position+_WorldCellWorldAnchor.xyz;
        const float2 uv=(world.xz-_WorldCellExposureBounds.xy)/_WorldCellExposureBounds.zw;
        [branch] if(all(uv>=0.0) && all(uv<1.0))
        {
            uint w,h;
            _WorldCellExposure.GetDimensions(w,h);
            const float height=_WorldCellExposure.Load(int3(min(uint2(uv*float2(w,h)),uint2(w-1,h-1)),0));
            // Vertical precipitation exposure, not trajectory collision; empty texels are open.
            // Fade just above roof contact to avoid an abrupt particle pop.
            if(height>-1.0e10)
                fade*=saturate((world.y-height)/max(_WorldCellVelocity.w*2.0,0.04));
        }
    }
    GpuParticleState p=(GpuParticleState)0;
    p._position=position;
    p._velocity=velocity;
    p._age=frac(phase);
    p._lifetime=1.0;
    p._base_color=_WorldCellColor;
    p._base_color.a*=fade;
    const float size=_WorldCellVelocity.w*lerp(1.0,lerp(0.45,1.65,WorldCellUnit(h0^0x10203u)),_WorldCellControls.y);
    p._base_size=float2(size,size);
    p._rotation=theta;
    p._angular_velocity=speed;
    p._seed=h0;
    p._serial_lo=h0;
    p._serial_hi=h1;
    p._reserved=slot;
    if(snowTumbling)
    {
        const float3 axis=SnowRandomAxis(h0);
        const float4 q0=SnowInitialOrientation(h1);
        // Integer cycles in the scene clock period: no phase-wrap jump, stable
        // 0.23-0.94 revolutions/s independent of uniform wind speed.
        const uint cycles=2u+(WorldCellHash(h0^0xbb4c9u)%7u);
        const float4 qSpin=SnowAxisAngle(axis,6.28318530718f*frac(_SnowMotion.x*(float)cycles));
        const float3 gustAxis=SnowRandomAxis(h1^0x734235u);
        const float4 qGust=SnowAxisAngle(gustAxis,_SnowWind.z*sin(gustPhase+6.28318530718f*WorldCellUnit(h0^0x47d225u)));
        EncodeSnowOrientation(p,SnowQuaternionMul(qGust,SnowQuaternionMul(qSpin,q0)));
    }
    _WorldCellState[i]=p;
    _WorldCellVisible[i]=i;
}

[numthreads(128,1,1)]
void VfxWorldCellGenerate(CSInput input)
{
    GenerateWorldCell(input,false);
}
[numthreads(128,1,1)]
void VfxSnowWorldCellTumblingGenerate(CSInput input)
{
    GenerateWorldCell(input,true);
}
