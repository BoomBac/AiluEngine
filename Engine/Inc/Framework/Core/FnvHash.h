#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Ailu::Hash
{
    inline constexpr std::uint64_t kFnv1a64OffsetBasis = 14695981039346656037ull;
    inline constexpr std::uint64_t kFnv1a64Prime = 1099511628211ull;
    inline constexpr std::uint32_t kFnv1a32OffsetBasis = 2166136261u;
    inline constexpr std::uint32_t kFnv1a32Prime = 16777619u;

    constexpr std::uint64_t Fnv1a64Byte(std::uint64_t hash, std::uint8_t value) { return (hash ^ value) * kFnv1a64Prime; }
    constexpr std::uint32_t Fnv1a32Byte(std::uint32_t hash, std::uint8_t value) { return (hash ^ value) * kFnv1a32Prime; }

    inline std::uint64_t Fnv1a64(const void *data, std::size_t size, std::uint64_t seed = kFnv1a64OffsetBasis)
    {
        const auto *bytes = static_cast<const std::uint8_t *>(data);
        for (std::size_t index = 0; index < size; ++index) seed = Fnv1a64Byte(seed, bytes[index]);
        return seed;
    }

    inline std::uint32_t Fnv1a32(const void *data, std::size_t size, std::uint32_t seed = kFnv1a32OffsetBasis)
    {
        const auto *bytes = static_cast<const std::uint8_t *>(data);
        for (std::size_t index = 0; index < size; ++index) seed = Fnv1a32Byte(seed, bytes[index]);
        return seed;
    }

    constexpr std::uint64_t Fnv1a64(std::string_view text)
    {
        std::uint64_t seed = kFnv1a64OffsetBasis;
        for (unsigned char byte : text) seed = Fnv1a64Byte(seed, byte);
        return seed;
    }

    constexpr std::uint32_t Fnv1a32(std::string_view text)
    {
        std::uint32_t seed = kFnv1a32OffsetBasis;
        for (unsigned char byte : text) seed = Fnv1a32Byte(seed, byte);
        return seed;
    }
}
