#pragma once

#include "RHI/Types/Format.h"
#include <cstddef>
#include <cstdint>

namespace Ailu::RHI
{
    struct Extent3D
    {
        std::uint32_t _width = 1;
        std::uint32_t _height = 1;
        std::uint32_t _depth = 1;
    };

    // Physical allocation identity only. Cube resources are 2D arrays; their face interpretation belongs to views.
    // Names, CPU staging/readability, relative extents and attachment clear/load/store policy belong to callers.
    struct TextureDesc
    {
        ETextureDimension _dimension = ETextureDimension::k2D;
        EPixelFormat _format = EPixelFormat::kRGBA8Unorm;
        Extent3D _extent{};
        std::uint32_t _array_layers = 1;
        std::uint32_t _mip_levels = 1;
        std::uint32_t _sample_count = 1;
        ETextureUsage _usage = ETextureUsage::kSampled;
        bool _cube_compatible = false;
        // Authorizes only FormatInfo's explicit linear/sRGB pair, not arbitrary same-family reinterpretation.
        bool _allow_view_reinterpretation = false;
    };

    struct TextureLimits
    {
        std::uint32_t _max_1d = 16384;
        std::uint32_t _max_2d = 16384;
        std::uint32_t _max_3d = 2048;
        std::uint32_t _max_array_layers = 2048;
    };

    // Explicit legacy/authoring helper. Zero extents have no mip chain; the physical descriptor never uses mip=0.
    inline std::uint32_t FullTextureMipCount(Extent3D extent) noexcept
    {
        if (extent._width == 0 || extent._height == 0 || extent._depth == 0) return 0;
        auto largest = extent._width > extent._height ? extent._width : extent._height;
        if (extent._depth > largest) largest = extent._depth;
        std::uint32_t mip_levels = 0;
        do
        {
            ++mip_levels;
            largest >>= 1;
        } while (largest != 0);
        return mip_levels;
    }

    // No sentinels or dormant fields exist in a physical description. Keep normalization explicit at adapter boundaries.
    inline TextureDesc NormalizeTextureDesc(TextureDesc desc) noexcept { return desc; }

    inline const char *ValidateTextureDesc(const TextureDesc &desc) noexcept
    {
        if (desc._dimension != ETextureDimension::k1D && desc._dimension != ETextureDimension::k2D && desc._dimension != ETextureDimension::k3D)
            return "Invalid texture resource dimension; cube requires a 2D array";
        const auto &extent = desc._extent;
        if (extent._width == 0 || extent._height == 0 || extent._depth == 0) return "Texture extents must be nonzero";
        if (desc._dimension == ETextureDimension::k1D && (extent._height != 1 || extent._depth != 1))
            return "1D texture height and depth must be one";
        if (desc._dimension == ETextureDimension::k2D && extent._depth != 1) return "2D texture depth must be one";
        if (desc._array_layers == 0) return "Texture array layers must be nonzero";
        if (desc._dimension == ETextureDimension::k3D && desc._array_layers != 1) return "3D textures cannot have array layers";
        if (desc._mip_levels == 0 || desc._mip_levels > FullTextureMipCount(extent)) return "Texture mip count exceeds its explicit full chain";
        if (desc._sample_count == 0 || desc._sample_count > 32 || (desc._sample_count & (desc._sample_count - 1)) != 0)
            return "Texture sample count must be a power of two from one through 32";
        constexpr auto kValidUsage = ETextureUsage::kSampled | ETextureUsage::kStorage | ETextureUsage::kColorAttachment |
                                     ETextureUsage::kDepthStencilAttachment | ETextureUsage::kCopySource | ETextureUsage::kCopyDestination;
        if (desc._usage == ETextureUsage::kNone || (static_cast<std::uint16_t>(desc._usage) & ~static_cast<std::uint16_t>(kValidUsage)) != 0)
            return "Texture usage must contain known creation permissions";
        const auto &info = GetFormatInfo(desc._format);
        if (info._format_class == EFormatClass::kUnknown) return "Invalid texture pixel format";
        const bool depth = HasAnyFlags(info._aspects, EFormatAspect::kDepth);
        const bool storage = HasAnyFlags(desc._usage, ETextureUsage::kStorage);
        const bool color_attachment = HasAnyFlags(desc._usage, ETextureUsage::kColorAttachment);
        const bool depth_attachment = HasAnyFlags(desc._usage, ETextureUsage::kDepthStencilAttachment);
        if (color_attachment && (depth || info._is_compressed)) return "Color attachment format must be an uncompressed color format";
        if (depth_attachment && !depth) return "Depth/stencil attachment requires a depth format";
        if (storage && (depth || info._is_srgb || info._is_compressed)) return "Storage textures cannot use depth, sRGB or compressed formats";
        if (depth && desc._dimension == ETextureDimension::k3D) return "3D depth textures are unsupported";
        if (info._is_compressed && desc._dimension != ETextureDimension::k2D) return "Compressed textures require 2D resources";
        if (desc._cube_compatible && (desc._dimension != ETextureDimension::k2D || extent._width != extent._height || desc._array_layers % 6 != 0))
            return "Cube-compatible textures require square 2D resources and complete six-layer groups";
        if (desc._sample_count > 1 && (desc._dimension != ETextureDimension::k2D || desc._mip_levels != 1 || storage ||
                                       info._is_compressed || desc._cube_compatible))
            return "Multisampled textures require 2D, one mip and no storage/cube/compression";
        if (desc._allow_view_reinterpretation && (depth || info._srgb_pair == EPixelFormat::kUnknown || info._linear_pair == EPixelFormat::kUnknown))
            return "Mutable texture format requires an explicit linear/sRGB view pair";
        return nullptr;
    }

    // Format capabilities must be queried for this exact format and dimension (cube when cube-compatible), then checked here.
    // Defaults describe DX12 FL12_0 limits; a backend with different limits supplies its own values.
    inline const char *ValidateTextureDesc(const TextureDesc &desc, const FormatCapabilities &caps, const TextureLimits &limits = {}) noexcept
    {
        if (const char *error = ValidateTextureDesc(desc)) return error;
        if (limits._max_1d == 0 || limits._max_2d == 0 || limits._max_3d == 0 || limits._max_array_layers == 0)
            return "Invalid texture device limits";
        const auto &extent = desc._extent;
        const auto max_extent = desc._dimension == ETextureDimension::k1D ? limits._max_1d :
                                desc._dimension == ETextureDimension::k2D ? limits._max_2d : limits._max_3d;
        if (extent._width > max_extent || extent._height > max_extent || extent._depth > max_extent || desc._array_layers > limits._max_array_layers)
            return "Texture extents or array layers exceed device limits";
        if ((desc._dimension == ETextureDimension::k1D && !caps._texture_1d) ||
            (desc._dimension == ETextureDimension::k2D && !caps._texture_2d) ||
            (desc._dimension == ETextureDimension::k3D && !caps._texture_3d) || (desc._cube_compatible && !caps._texture_cube))
            return "Texture format does not support the resource dimension";
        if (HasAnyFlags(desc._usage, ETextureUsage::kSampled) && !caps._sampled && !caps._shader_load)
            return "Texture format does not support shader sampling or loads";
        if (HasAnyFlags(desc._usage, ETextureUsage::kStorage) && !caps._storage_write) return "Texture format does not support storage writes";
        if (HasAnyFlags(desc._usage, ETextureUsage::kColorAttachment) && !caps._color_attachment) return "Texture format does not support color attachments";
        if (HasAnyFlags(desc._usage, ETextureUsage::kDepthStencilAttachment) && !caps._depth_attachment)
            return "Texture format does not support depth/stencil attachments";
        if (HasAnyFlags(desc._usage, ETextureUsage::kCopySource) && !caps._copy_src) return "Texture format does not support copy source usage";
        if (HasAnyFlags(desc._usage, ETextureUsage::kCopyDestination) && !caps._copy_dst) return "Texture format does not support copy destination usage";
        if ((caps._msaa_sample_counts & desc._sample_count) == 0) return "Texture sample count is unsupported by the format and device";
        return nullptr;
    }

    inline bool CanonicalTextureEqual(const TextureDesc &left, const TextureDesc &right) noexcept
    {
        const auto a = NormalizeTextureDesc(left);
        const auto b = NormalizeTextureDesc(right);
        return a._dimension == b._dimension && a._format == b._format && a._extent._width == b._extent._width &&
               a._extent._height == b._extent._height && a._extent._depth == b._extent._depth && a._array_layers == b._array_layers &&
               a._mip_levels == b._mip_levels && a._sample_count == b._sample_count && a._usage == b._usage &&
               a._cube_compatible == b._cube_compatible && a._allow_view_reinterpretation == b._allow_view_reinterpretation;
    }

    inline std::size_t CanonicalTextureHash(const TextureDesc &input) noexcept
    {
        const auto desc = NormalizeTextureDesc(input);
        std::uint64_t hash = 14695981039346656037ull;
        const auto combine = [&hash](std::uint32_t value)
        {
            for (std::uint32_t byte_index = 0; byte_index < 4; ++byte_index)
            {
                hash ^= (value >> (byte_index * 8)) & 255u;
                hash *= 1099511628211ull;
            }
        };
        combine(static_cast<std::uint32_t>(desc._dimension));
        combine(static_cast<std::uint32_t>(desc._format));
        combine(desc._extent._width);
        combine(desc._extent._height);
        combine(desc._extent._depth);
        combine(desc._array_layers);
        combine(desc._mip_levels);
        combine(desc._sample_count);
        combine(static_cast<std::uint32_t>(desc._usage));
        combine(desc._cube_compatible ? 1u : 0u);
        combine(desc._allow_view_reinterpretation ? 1u : 0u);
        return static_cast<std::size_t>(hash);
    }

    struct TextureDescHash
    {
        std::size_t operator()(const TextureDesc &desc) const noexcept { return CanonicalTextureHash(desc); }
    };

    struct TextureDescEqual
    {
        bool operator()(const TextureDesc &left, const TextureDesc &right) const noexcept { return CanonicalTextureEqual(left, right); }
    };
}// namespace Ailu::RHI
