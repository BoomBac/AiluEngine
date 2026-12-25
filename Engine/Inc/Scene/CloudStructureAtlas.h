#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace Ailu::ECS::CloudStructureAtlas
{
    inline constexpr std::size_t kSide = 64u;
    inline constexpr std::size_t kTiles = 8u;
    inline constexpr std::size_t kAtlasSide = kSide * kTiles;
    inline constexpr std::size_t kVoxelBytes = kSide * kSide * kSide * 2u;

    // Validate all binary16 words before mutating the caller's cache. Only [0,1] is legal.
    inline bool Decode(std::span<const std::uint8_t> rgba, std::span<std::uint8_t> volume)
    {
        if (rgba.size() != kAtlasSide * kAtlasSide * 4u || volume.size() != kVoxelBytes)
            return false;
        for (std::size_t i = 0; i < rgba.size(); i += 4u)
        {
            const auto bits = static_cast<unsigned>(rgba[i]) | (static_cast<unsigned>(rgba[i + 1u]) << 8u);
            if (bits > 0x3c00u)
                return false;
        }
        for (std::size_t z = 0; z < kSide; ++z)
            for (std::size_t y = 0; y < kSide; ++y)
                for (std::size_t x = 0; x < kSide; ++x)
                {
                    const auto src = 4u * (((z / kTiles) * kSide + y) * kAtlasSide + (z % kTiles) * kSide + x);
                    const auto dst = 2u * ((z * kSide + y) * kSide + x);
                    volume[dst] = rgba[src];
                    volume[dst + 1u] = rgba[src + 1u];
                }
        return true;
    }
}
