#pragma once

#include <cstdint>

namespace Ailu::RHI::Hash
{
    inline constexpr std::uint64_t kFnv1a64OffsetBasis = 14695981039346656037ull;
    inline constexpr std::uint64_t kFnv1a64Prime = 1099511628211ull;

    constexpr std::uint64_t Fnv1a64Byte(std::uint64_t hash, std::uint8_t byte) noexcept { return (hash ^ byte) * kFnv1a64Prime; }
    constexpr std::uint64_t Fnv1a64Value(std::uint64_t hash, std::uint64_t value) noexcept
    {
        for (unsigned shift = 0; shift < 64; shift += 8) hash = Fnv1a64Byte(hash, static_cast<std::uint8_t>(value >> shift));
        return hash;
    }
    constexpr std::uint64_t Fnv1a64Value(std::uint64_t hash, std::uint32_t value) noexcept
    {
        for (unsigned shift = 0; shift < 32; shift += 8) hash = Fnv1a64Byte(hash, static_cast<std::uint8_t>(value >> shift));
        return hash;
    }
    // Historical view/cache keys mix full words in one step; do not reinterpret them as byte streams.
    constexpr std::uint64_t MixWord(std::uint64_t hash, std::uint64_t value) noexcept { return (hash ^ value) * kFnv1a64Prime; }
}
