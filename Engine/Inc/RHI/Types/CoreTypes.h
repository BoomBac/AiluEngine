#pragma once

#include "RHI/Types/Flags.h"
#include <cstdint>

namespace Ailu::RHI
{
    enum class ETextureDimension : std::uint8_t
    {
        k1D,
        k2D,
        k3D,
        kCube
    };

    // Creation permissions, independent of command accesses and Render::ETextureUsage material semantics.
    enum class ETextureUsage : std::uint16_t
    {
        kNone = 0,
        kSampled = 1 << 0,
        kStorage = 1 << 1,
        kColorAttachment = 1 << 2,
        kDepthStencilAttachment = 1 << 3,
        kCopySource = 1 << 4,
        kCopyDestination = 1 << 5
    };

    enum class EBufferUsage : std::uint16_t
    {
        kNone = 0,
        kVertex = 1 << 0,
        kIndex = 1 << 1,
        kUniform = 1 << 2,
        kShaderResource = 1 << 3,
        kStorage = 1 << 4,
        kIndirect = 1 << 5,
        kCopySource = 1 << 6,
        kCopyDestination = 1 << 7,
        kAccelerationStructure = 1 << 8
    };

    template<>
    inline constexpr bool kEnableEnumFlags<ETextureUsage> = true;
    template<>
    inline constexpr bool kEnableEnumFlags<EBufferUsage> = true;
}// namespace Ailu::RHI
