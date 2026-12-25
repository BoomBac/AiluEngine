#ifndef AL_VFX_GPU_INTEROP_H
#define AL_VFX_GPU_INTEROP_H

// Match Render/Vfx/VfxGpuAbi.h byte for byte (80 bytes, five 16-byte lanes).
struct GpuParticleState
{
    float3 _position;
    float _age;
    float3 _velocity;
    float _lifetime;
    float4 _base_color;
    float2 _base_size;
    float _rotation;
    float _angular_velocity;
    uint _seed;
    uint _serial_lo;
    uint _serial_hi;
    uint _reserved;
};

// Compact CPU f64 planner output. Range is an accepted-order half-open interval;
// per-particle CPU expansion is neither required nor performed.
struct VfxSpawnRange
{
    uint _first;
    uint _count;
    float _birth_offset;
    float _birth_interval;
};

// A 32-byte gradient key for the extended draw path, not part of particle ABI.
struct VfxGpuGradientKey
{
    float4 _time_padding;
    float4 _color;
};

// One per view-visible slot, padded with slot=UINT_MAX to a power of two.
// Depth primary, 64-bit stable serial secondary. Exactly 16B.
struct VfxGpuSortRecord
{
    float _depth;
    uint _serial_hi;
    uint _serial_lo;
    uint _slot;
};

#endif
