#pragma once

#include <cstdint>
#include <limits>

namespace Ailu::RHI
{
    enum class EViewType : std::uint8_t
    {
        kSampled,
        kStorage,
        kColorAttachment,
        kDepthStencil,
        kConstantBuffer
    };

    // Borrowed cache identity. The resource owns its views; recorded commands retain native resources and descriptor leases.
    // Resource generation comes from GpuResourceRegistry. Native version additionally distinguishes recreation of the same wrapper.
    struct ViewHandle
    {
        std::uint64_t _device_id = 0u;
        std::uint32_t _resource_index = std::numeric_limits<std::uint32_t>::max();
        std::uint32_t _resource_generation = 0u;
        std::uint64_t _resource_version = 0u;
        std::uint32_t _view_index = std::numeric_limits<std::uint32_t>::max();
        std::uint64_t _view_generation = 1u;

        [[nodiscard]] constexpr bool IsValid() const
        {
            return _device_id != 0u && _resource_index != std::numeric_limits<std::uint32_t>::max() && _resource_generation != 0u &&
                   _resource_version != 0u && _view_index != std::numeric_limits<std::uint32_t>::max() && _view_generation != 0u;
        }
        constexpr bool operator==(const ViewHandle &) const = default;
    };
}
