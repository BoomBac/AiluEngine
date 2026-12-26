#pragma once
#include "Render/Vfx/VfxGpuAbi.h"
#include <cstddef>
#include <cstdint>
#include <type_traits>
namespace Ailu::Render
{
    // Snow tumbling kernel and its explicitly selected snow-only draw interpret
    // their transient world-cell buffer with this layout. The standard GpuParticleState
    // remains unchanged. _billboard_roll_rad is the preexisting far roll; unit
    // world orientation stores xyz with canonical w>=0. No age/serial reuse outside
    // this dedicated mode, no persistent allocation, no hidden flag in _slot.
    struct alignas(16) SnowWorldCellGpuState
    {
        float _position[3], _orientation_x;
        float _velocity[3], _orientation_y;
        float _base_color[4];
        float _base_size[2], _billboard_roll_rad, _orientation_z;
        std::uint32_t _seed, _serial_lo, _serial_hi, _slot;
    };
    static_assert(std::is_standard_layout_v<SnowWorldCellGpuState>);
    static_assert(sizeof(SnowWorldCellGpuState)==80 && alignof(SnowWorldCellGpuState)==16);
    static_assert(sizeof(SnowWorldCellGpuState)==sizeof(GpuParticleState));
    static_assert(offsetof(SnowWorldCellGpuState,_position)==offsetof(GpuParticleState,_position));
    static_assert(offsetof(SnowWorldCellGpuState,_velocity)==offsetof(GpuParticleState,_velocity));
    static_assert(offsetof(SnowWorldCellGpuState,_orientation_x)==offsetof(GpuParticleState,_age));
    static_assert(offsetof(SnowWorldCellGpuState,_orientation_y)==offsetof(GpuParticleState,_lifetime));
    static_assert(offsetof(SnowWorldCellGpuState,_base_color)==offsetof(GpuParticleState,_base_color));
    static_assert(offsetof(SnowWorldCellGpuState,_base_size)==offsetof(GpuParticleState,_base_size));
    static_assert(offsetof(SnowWorldCellGpuState,_billboard_roll_rad)==offsetof(GpuParticleState,_rotation));
    static_assert(offsetof(SnowWorldCellGpuState,_orientation_z)==offsetof(GpuParticleState,_angular_velocity));
    static_assert(offsetof(SnowWorldCellGpuState,_seed)==offsetof(GpuParticleState,_seed));
    static_assert(offsetof(SnowWorldCellGpuState,_serial_lo)==offsetof(GpuParticleState,_serial_lo));
    static_assert(offsetof(SnowWorldCellGpuState,_serial_hi)==offsetof(GpuParticleState,_serial_hi));
    static_assert(offsetof(SnowWorldCellGpuState,_slot)==offsetof(GpuParticleState,_reserved));
}
