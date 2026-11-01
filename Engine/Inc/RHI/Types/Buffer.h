#pragma once

#include "RHI/Types/CoreTypes.h"
#include <cstddef>
#include <cstdint>
#include <limits>

namespace Ailu::RHI
{
    enum class EMemoryUsage : std::uint8_t
    {
        kGpuOnly,
        kCpuUpload,
        kCpuReadback
    };

    // Physical resource identity. Typed/raw/structured interpretation and counters belong to views or their owners.
    struct BufferDesc
    {
        std::uint64_t _size = 0;
        EBufferUsage _usage = EBufferUsage::kNone;
        EMemoryUsage _memory = EMemoryUsage::kGpuOnly;
    };

    // Supply actual backend limits at allocation. No public descriptor alignment assumes a particular graphics API.
    struct BufferLimits
    {
        std::uint64_t _max_size = std::numeric_limits<std::uint64_t>::max();
        std::uint64_t _uniform_alignment = 1;
        bool _supports_acceleration_structure = true;
    };

    inline BufferDesc NormalizeBufferDesc(BufferDesc desc) noexcept { return desc; }

    inline const char *ValidateBufferDesc(const BufferDesc &desc) noexcept
    {
        if (desc._size == 0) return "Buffer size must be nonzero";
        constexpr auto kValidUsage = EBufferUsage::kVertex | EBufferUsage::kIndex | EBufferUsage::kUniform | EBufferUsage::kShaderResource |
                                     EBufferUsage::kStorage | EBufferUsage::kIndirect | EBufferUsage::kCopySource |
                                     EBufferUsage::kCopyDestination | EBufferUsage::kAccelerationStructure;
        if (desc._usage == EBufferUsage::kNone || (static_cast<std::uint16_t>(desc._usage) & ~static_cast<std::uint16_t>(kValidUsage)) != 0)
            return "Buffer usage must contain known creation permissions";
        if (desc._memory != EMemoryUsage::kGpuOnly && desc._memory != EMemoryUsage::kCpuUpload && desc._memory != EMemoryUsage::kCpuReadback)
            return "Invalid buffer memory usage";
        if (desc._memory == EMemoryUsage::kCpuUpload &&
            HasAnyFlags(desc._usage, EBufferUsage::kStorage | EBufferUsage::kCopyDestination | EBufferUsage::kAccelerationStructure))
            return "CPU upload buffers cannot be GPU write destinations";
        if (desc._memory == EMemoryUsage::kCpuReadback && desc._usage != EBufferUsage::kCopyDestination)
            return "CPU readback buffers require copy destination usage only";
        return nullptr;
    }

    inline const char *ValidateBufferDesc(const BufferDesc &desc, const BufferLimits &limits) noexcept
    {
        if (const char *error = ValidateBufferDesc(desc)) return error;
        if (limits._max_size == 0 || limits._uniform_alignment == 0) return "Invalid buffer device limits";
        if (desc._size > limits._max_size) return "Buffer size exceeds device limits";
        if (!limits._supports_acceleration_structure && HasAnyFlags(desc._usage, EBufferUsage::kAccelerationStructure))
            return "Acceleration structure buffers are unsupported by the device";
        if (HasAnyFlags(desc._usage, EBufferUsage::kUniform))
        {
            const auto remainder = desc._size % limits._uniform_alignment;
            const auto padding = remainder == 0 ? 0 : limits._uniform_alignment - remainder;
            if (padding > limits._max_size - desc._size) return "Aligned buffer allocation exceeds device limits";
        }
        return nullptr;
    }

    // Requested bytes stay in BufferDesc; this helper returns only the physical allocation's padded byte count.
    inline bool TryGetBufferAllocationSize(const BufferDesc &desc, const BufferLimits &limits, std::uint64_t &allocated_size) noexcept
    {
        allocated_size = 0;
        if (ValidateBufferDesc(desc, limits) != nullptr) return false;
        allocated_size = desc._size;
        if (HasAnyFlags(desc._usage, EBufferUsage::kUniform))
        {
            const auto remainder = allocated_size % limits._uniform_alignment;
            if (remainder != 0) allocated_size += limits._uniform_alignment - remainder;
        }
        return true;
    }

    // Checks logical requested bytes, never padding. Copy callers separately check source/destination permissions and Fence completion.
    inline const char *ValidateBufferRange(const BufferDesc &desc, std::uint64_t offset, std::uint64_t size) noexcept
    {
        if (size == 0) return "Buffer range size must be nonzero";
        if (offset > desc._size || size > desc._size - offset) return "Buffer range exceeds requested bytes";
        return nullptr;
    }

    inline bool CanonicalBufferEqual(const BufferDesc &left, const BufferDesc &right) noexcept
    {
        const auto a = NormalizeBufferDesc(left);
        const auto b = NormalizeBufferDesc(right);
        return a._size == b._size && a._usage == b._usage && a._memory == b._memory;
    }

    inline std::size_t CanonicalBufferHash(const BufferDesc &input) noexcept
    {
        const auto desc = NormalizeBufferDesc(input);
        std::uint64_t hash = 14695981039346656037ull;
        const auto combine = [&hash](std::uint64_t value)
        {
            for (std::uint32_t byte_index = 0; byte_index < 8; ++byte_index)
            {
                hash ^= (value >> (byte_index * 8)) & 255u;
                hash *= 1099511628211ull;
            }
        };
        combine(desc._size);
        combine(static_cast<std::uint16_t>(desc._usage));
        combine(static_cast<std::uint8_t>(desc._memory));
        return static_cast<std::size_t>(hash);
    }

    struct BufferDescHash
    {
        std::size_t operator()(const BufferDesc &desc) const noexcept { return CanonicalBufferHash(desc); }
    };

    struct BufferDescEqual
    {
        bool operator()(const BufferDesc &left, const BufferDesc &right) const noexcept { return CanonicalBufferEqual(left, right); }
    };
}// namespace Ailu::RHI
