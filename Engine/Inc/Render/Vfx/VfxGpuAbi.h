#pragma once

#include <cstdint>

namespace Ailu::Render
{
    // StructuredBuffer ABI: five 16-byte lanes, no native pointers/bools or implicit float3 padding.
    // Units: simulation-space position/velocity, seconds, radians; base size is billboard X/Y.
    // Contract only: M0 neither allocates this buffer nor enables a shader path.
    struct alignas(16) GpuParticleState
    {
        float _position[3], _age;
        float _velocity[3], _lifetime;
        float _base_color[4];
        float _base_size[2], _rotation, _angular_velocity;
        std::uint32_t _seed, _serial_lo, _serial_hi, _reserved;
    };
}
