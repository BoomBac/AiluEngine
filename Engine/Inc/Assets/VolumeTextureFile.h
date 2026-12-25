#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace Ailu::VolumeTextureFile
{
    // Single-mip dense linear R16_FLOAT, X fastest, followed by Y, then Z.
    inline constexpr std::array<char, 8> kMagic{'A','I','L','U','V','O','L',1};
    inline constexpr std::uint32_t kMaxDimension = 256;
    inline constexpr std::uint64_t kHeaderSize = 8 + 6 * 4 + 12 * 8;
    static_assert(std::endian::native == std::endian::little);
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

    struct Metadata
    {
        std::array<std::uint32_t, 3> _size{};
        std::array<std::int32_t, 3> _source_index_min{};
        // Row-major three rows: source-world XYZ from local voxel-center index XYZ + offset.
        // Source units and orientation are unchanged. (0,0,0) is the first texel center.
        std::array<double, 12> _source_world_from_local_index{};
    };

    inline std::uint64_t VoxelCount(const Metadata &meta)
    {
        std::uint64_t count = 1;
        for (auto size : meta._size)
        {
            if (size == 0 || size > kMaxDimension)
                return 0;
            count *= size;
        }
        return count;
    }

    inline bool Valid(const Metadata &meta)
    {
        if (VoxelCount(meta) == 0)
            return false;
        for (std::size_t axis = 0; axis != 3; ++axis)
            if (static_cast<std::int64_t>(meta._source_index_min[axis]) + meta._size[axis] - 1 > INT32_MAX)
                return false;
        const auto &m = meta._source_world_from_local_index;
        for (double v : m)
            if (!std::isfinite(v))
                return false;
        const double determinant = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) +
                                   m[2] * (m[4] * m[9] - m[5] * m[8]);
        return std::isfinite(determinant) && determinant != 0.0;
    }

    inline bool IsDensity(std::uint16_t half)
    {
        return (half & 0x8000u) == 0 && (half & 0x7c00u) != 0x7c00u;
    }

    inline bool Read(const std::filesystem::path &path, Metadata &meta, std::vector<std::uint16_t> *pixels, std::string &error)
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in)
        {
            error = "could not open volume texture payload";
            return false;
        }
        const auto size = in.tellg();
        in.seekg(0);
        std::array<char, 8> magic{};
        Metadata next;
        in.read(magic.data(), magic.size());
        in.read(reinterpret_cast<char *>(next._size.data()), 3 * 4);
        in.read(reinterpret_cast<char *>(next._source_index_min.data()), 3 * 4);
        in.read(reinterpret_cast<char *>(next._source_world_from_local_index.data()), 12 * 8);
        const auto count = VoxelCount(next);
        if (!in || magic != kMagic || !Valid(next) || size != static_cast<std::streamoff>(kHeaderSize + count * 2))
        {
            error = "invalid volume texture header, dimensions, affine transform or payload length";
            return false;
        }
        if (pixels)
        {
            std::vector<std::uint16_t> data(static_cast<std::size_t>(count));
            in.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(count * 2));
            if (!in)
            {
                error = "volume texture payload read failed";
                return false;
            }
            for (auto value : data)
                if (!IsDensity(value))
                {
                    error = "volume texture contains a negative or non-finite density";
                    return false;
                }
            *pixels = std::move(data);
        }
        meta = next;
        return true;
    }

    inline bool Write(const std::filesystem::path &path, const Metadata &meta, std::span<const std::uint16_t> data)
    {
        if (!Valid(meta) || data.size() != VoxelCount(meta))
            return false;
        for (auto value : data)
            if (!IsDensity(value))
                return false;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(kMagic.data(), kMagic.size());
        out.write(reinterpret_cast<const char *>(meta._size.data()), 3 * 4);
        out.write(reinterpret_cast<const char *>(meta._source_index_min.data()), 3 * 4);
        out.write(reinterpret_cast<const char *>(meta._source_world_from_local_index.data()), 12 * 8);
        out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size_bytes()));
        out.close();
        return out.good();
    }
}
