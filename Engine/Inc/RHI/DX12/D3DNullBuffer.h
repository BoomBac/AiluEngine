#pragma once

#include <cstdint>

namespace Ailu::RHI::DX12
{
    enum class ENullBufferType : std::uint8_t
    {
        kStructured,
        kRaw,
        kFloat,
        kSint,
        kUint,
        kCount,
        kUnsupported = 255u
    };
}
