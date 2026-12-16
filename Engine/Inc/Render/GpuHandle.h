#pragma once

#include "Framework/Core/Types.h"
#include <cstdint>
#include <type_traits>

namespace Ailu::Render
{
    inline constexpr u32 kInvalidGpuHandleIndex = UINT32_MAX;

    struct GpuResourceTag {};
    struct BufferTag {};
    struct TextureTag {};
    struct ShaderTag {};

    template<typename tag_t>
    struct GpuHandle
    {
        u32 _index = kInvalidGpuHandleIndex;
        u32 _generation = 0u;

        constexpr bool IsValid() const { return _index != kInvalidGpuHandleIndex; }
        constexpr bool operator==(const GpuHandle &) const = default;
    };

    using GpuResourceHandle = GpuHandle<GpuResourceTag>;
    using BufferHandle = GpuHandle<BufferTag>;
    using GpuTextureHandle = GpuHandle<TextureTag>;
    using ShaderHandle = GpuHandle<ShaderTag>;

    static_assert(std::is_trivially_copyable_v<GpuResourceHandle>);

}
