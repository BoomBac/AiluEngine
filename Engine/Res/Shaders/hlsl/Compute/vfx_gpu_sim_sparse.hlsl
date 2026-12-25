#pragma kernel GpuInit
#pragma kernel GpuTickReset
#pragma kernel GpuUpdate
#pragma kernel GpuPrepareSpawn
#pragma kernel GpuSpawn
#pragma kernel GpuSpawnCompact
#pragma kernel GpuFinalize
#pragma kernel GpuViewPrepare
#pragma kernel GpuViewCull
#pragma kernel GpuViewCullExtended
#pragma kernel GpuSortInit
#pragma kernel GpuSortBitonic
#pragma kernel GpuRendererArgs
#pragma kernel GpuUpdateModules
#pragma kernel GpuSpawnModules

#define VFX_GPU_SPARSE 1
#ifndef VFX_GPU_THREADGROUP_WIDTH
#define VFX_GPU_THREADGROUP_WIDTH 128
#endif

// Entry ABI declarations intentionally live in each top-level file for legacy shader reflection.
// Keep the declarations byte-identical; Test/CheckVfxGpuShaderEntryAbi.py enforces the contract.
#include "cs_common.hlsli"
#include "vfx_gpu_interop.hlsli"

RWStructuredBuffer<GpuParticleState> _VfxState;
RWStructuredBuffer<uint> _VfxAliveIn;
RWStructuredBuffer<uint> _VfxAliveOut;
RWStructuredBuffer<uint> _VfxFree;
RWStructuredBuffer<uint> _VfxSpawnFlags;
RWStructuredBuffer<uint> _VfxCounters;
#ifdef VFX_GPU_SPARSE
RWStructuredBuffer<uint> _VfxDispatchArgs; // exactly three dwords, no hidden append/count buffer.
#endif
StructuredBuffer<VfxSpawnRange> _VfxBirthRanges;

// View passes import the already published pool as SRVs, with private view outputs.
StructuredBuffer<GpuParticleState> _VfxStateRead;
StructuredBuffer<uint> _VfxAliveRead;
StructuredBuffer<uint> _VfxCountersRead;
RWStructuredBuffer<uint> _VfxVisibleIndices;
RWStructuredBuffer<uint> _VfxArgs;
RWStructuredBuffer<VfxGpuSortRecord> _VfxSortRecords;
RWStructuredBuffer<uint> _VfxRendererArgs;

CBUFFER_START(VfxGpuCB)
    uint4 _VfxTickInfo;       // capacity, requested before limit, requested after limit, birth range count
    float4 _VfxStep;         // dt, drag, angular velocity (rad/s), local-space flag
    uint4 _VfxSeedShape;     // seed lo/hi, EVfxShape, EVfxDistribution
    float4x4 _VfxEmitterToWorld;
    float4 _VfxDirectionSpeed;
    float4 _VfxBoxSize;
    float4 _VfxLifetimeSpeed;
    float4 _VfxSizeRanges;
    float4 _VfxRotation;
    float4 _VfxColor;
    float4 _VfxAcceleration;
    float4x4 _VfxViewProj;
    float4 _VfxShapeParams;  // radius, cone angle (radians), reserved, reserved
    float4 _VfxBirthVelocity; // resolved additive birth velocity, reserved w
    float4 _VfxViewInfo;     // local flag, max curve * size parameter, any stretched renderer flag, max mesh unit radius
    float4 _VfxViewScale;    // x=max(abs(sx),abs(sz)), y=abs(sy), reserved z/w
    uint4 _VfxSortParams;    // padded capacity, bitonic stage length, stride, ascending flag
    float4x4 _VfxSortView;
    uint4 _VfxRendererArgInfo; // index count, start index, base vertex (bit pattern), reserved
    float4 _VfxWindDirectionSpeed;
    float4 _VfxWindGust;     // gust amplitude, spatial frequency, turbulence, current phase
    float4 _VfxWindAdvection; // xyz advected position, w response rate (0 when disabled/no world wind)
    float4 _VfxPlane;        // enabled, world Y, restitution, reserved
CBUFFER_END

#include "vfx_gpu_sim_body.hlsli"
