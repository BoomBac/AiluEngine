#pragma once

#include "RHI/Types/Buffer.h"
#include "RHI/Types/Format.h"
#include "RHI/Types/ResourceView.h"

namespace Ailu::RHI
{
    enum class EBufferViewType : std::uint8_t { kShaderResource, kStorage, kConstant };
    enum class EBufferViewMode : std::uint8_t { kRaw, kStructured, kTyped, kAccelerationStructure };

    struct BufferCounterBinding
    {
        std::uint32_t _resource_index = UINT32_MAX;
        std::uint32_t _resource_generation = 0;
        std::uint64_t _offset = 0;
        bool IsValid() const noexcept { return _resource_index != UINT32_MAX; }
        bool operator==(const BufferCounterBinding &) const = default;
    };

    struct BufferViewDesc
    {
        EBufferViewType _type = EBufferViewType::kShaderResource;
        EBufferViewMode _mode = EBufferViewMode::kRaw;
        std::uint64_t _offset = 0;
        std::uint64_t _size = 0;
        EPixelFormat _format = EPixelFormat::kUnknown;
        std::uint32_t _stride = 0;
        BufferCounterBinding _counter;
    };

    struct BufferViewLimits
    {
        std::uint64_t _uniform_alignment = 1;
        std::uint64_t _max_uniform_size = UINT64_MAX;
        std::uint64_t _counter_alignment = 1;
        std::uint32_t _max_structured_stride = UINT32_MAX;
    };

    inline BufferViewDesc DefaultBufferViewDesc(const BufferDesc &resource, EBufferViewType type = EBufferViewType::kShaderResource,
                                              EBufferViewMode mode = EBufferViewMode::kRaw) noexcept
    {
        BufferViewDesc desc;
        desc._type = type;
        desc._mode = mode;
        desc._size = resource._size;
        return desc;
    }

    inline BufferViewDesc NormalizeBufferViewDesc(BufferViewDesc desc) noexcept { return desc; }

    inline const char *ValidateBufferViewDesc(const BufferViewDesc &desc, const BufferDesc &resource,
                                            const BufferViewLimits &limits = {}, const BufferDesc *counter_resource = nullptr) noexcept
    {
        if (const char *error = ValidateBufferDesc(resource)) return error;
        if (const char *error = ValidateBufferRange(resource, desc._offset, desc._size)) return error;
        if (desc._type != EBufferViewType::kShaderResource && desc._type != EBufferViewType::kStorage && desc._type != EBufferViewType::kConstant)
            return "Invalid buffer view type";
        if (desc._mode != EBufferViewMode::kRaw && desc._mode != EBufferViewMode::kStructured && desc._mode != EBufferViewMode::kTyped &&
            desc._mode != EBufferViewMode::kAccelerationStructure) return "Invalid buffer view interpretation";
        if (limits._uniform_alignment == 0 || limits._counter_alignment == 0 || limits._max_structured_stride == 0)
            return "Invalid buffer view device limits";
        if (!desc._counter.IsValid() && (desc._counter._resource_generation != 0 || desc._counter._offset != 0))
            return "Absent counter cannot contain an identity or offset";
        if (desc._counter.IsValid() && (desc._type != EBufferViewType::kStorage || desc._mode != EBufferViewMode::kStructured))
            return "UAV counters require structured storage views";
        if (!desc._counter.IsValid() && counter_resource) return "Counter resource requires an explicit binding";
        if (desc._counter.IsValid())
        {
            if (desc._counter._resource_generation == 0) return "Counter binding requires a resource generation";
            if (!counter_resource || ValidateBufferDesc(*counter_resource)) return "Counter binding requires a valid resource";
            if (counter_resource->_memory != EMemoryUsage::kGpuOnly || !HasAnyFlags(counter_resource->_usage, EBufferUsage::kStorage))
                return "Counter resource requires GPU storage usage";
            if (desc._counter._offset % 4 != 0 || desc._counter._offset % limits._counter_alignment != 0 ||
                ValidateBufferRange(*counter_resource, desc._counter._offset, 4))
                return "Counter offset is misaligned or outside its resource";
        }
        if (desc._type == EBufferViewType::kConstant)
        {
            if (!HasAnyFlags(resource._usage, EBufferUsage::kUniform)) return "Constant view requires uniform creation usage";
            if (desc._mode != EBufferViewMode::kRaw || desc._format != EPixelFormat::kUnknown || desc._stride != 0)
                return "Constant views have no element interpretation";
            if (desc._offset % limits._uniform_alignment != 0 || desc._size > limits._max_uniform_size)
                return "Constant view offset or size exceeds device limits";
            const auto padding = (limits._uniform_alignment - desc._size % limits._uniform_alignment) % limits._uniform_alignment;
            if (padding > limits._max_uniform_size - desc._size) return "Aligned constant view exceeds device limits";
            // Only the complete logical tail may expose allocation padding; interior ranges must end on an aligned boundary.
            if (padding != 0 && desc._size != resource._size - desc._offset) return "Interior constant view size must be aligned";
            return nullptr;
        }
        const auto required = desc._type == EBufferViewType::kStorage ? EBufferUsage::kStorage : EBufferUsage::kShaderResource;
        if (desc._mode == EBufferViewMode::kAccelerationStructure)
        {
            if (desc._type != EBufferViewType::kShaderResource || !HasAnyFlags(resource._usage, EBufferUsage::kAccelerationStructure) ||
                desc._offset != 0 || desc._size != resource._size || desc._format != EPixelFormat::kUnknown || desc._stride != 0)
                return "Acceleration structure views require the complete acceleration resource";
            return nullptr;
        }
        if (HasAnyFlags(resource._usage, EBufferUsage::kAccelerationStructure)) return "Acceleration structure is not an ordinary buffer view";
        if (!HasAnyFlags(resource._usage, required)) return "Buffer view requires matching resource creation usage";
        std::uint64_t element_size = 4;
        if (desc._mode == EBufferViewMode::kStructured)
        {
            if (desc._format != EPixelFormat::kUnknown || desc._stride == 0 || desc._stride % 4 != 0 ||
                desc._stride > limits._max_structured_stride) return "Structured view requires a supported stride and no typed format";
            element_size = desc._stride;
        }
        else if (desc._mode == EBufferViewMode::kTyped)
        {
            const auto &info = GetFormatInfo(desc._format);
            if (desc._stride != 0 || info._bytes_per_block == 0 || info._is_compressed || info._is_srgb || info._aspects != EFormatAspect::kColor)
                return "Typed buffer view requires an uncompressed linear color format and zero stride";
            element_size = info._bytes_per_block;
        }
        else if (desc._format != EPixelFormat::kUnknown || desc._stride != 0) return "Raw view has no typed format or stride";
        if (desc._offset % element_size != 0 || desc._size % element_size != 0) return "Buffer view range must contain complete aligned elements";
        if (desc._size / element_size > UINT32_MAX) return "Buffer view element count exceeds supported range";
        return nullptr;
    }

    inline bool CanonicalBufferViewEqual(const BufferViewDesc &a, const BufferViewDesc &b) noexcept
    {
        return a._type == b._type && a._mode == b._mode && a._offset == b._offset && a._size == b._size && a._format == b._format &&
               a._stride == b._stride && a._counter == b._counter;
    }

    inline std::size_t CanonicalBufferViewHash(const BufferViewDesc &desc) noexcept
    {
        std::uint64_t hash = 14695981039346656037ull;
        const auto combine = [&hash](std::uint64_t value)
        {
            for (std::uint32_t byte_index = 0; byte_index < 8; ++byte_index) { hash ^= (value >> (byte_index * 8)) & 255u; hash *= 1099511628211ull; }
        };
        combine(static_cast<std::uint8_t>(desc._type)); combine(static_cast<std::uint8_t>(desc._mode)); combine(desc._offset); combine(desc._size);
        combine(static_cast<std::uint16_t>(desc._format)); combine(desc._stride); combine(desc._counter._resource_index);
        combine(desc._counter._resource_generation); combine(desc._counter._offset);
        return static_cast<std::size_t>(hash);
    }
}
