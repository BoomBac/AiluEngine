#pragma once

#include "Hash.h"

#include "RHI/Types/ResourceView.h"
#include "RHI/Types/Texture.h"

namespace Ailu::RHI
{
    enum class ETextureViewDimension : std::uint8_t
    {
        k1D, k1DArray, k2D, k2DArray, k2DMultisample, k2DMultisampleArray, kCube, kCubeArray, k3D
    };

    struct TextureSubresourceRange
    {
        EFormatAspect _aspect = EFormatAspect::kColor;
        std::uint32_t _base_mip = 0;
        std::uint32_t _mip_count = 1;
        std::uint32_t _base_layer = 0;
        std::uint32_t _layer_count = 1;
        bool operator==(const TextureSubresourceRange &) const noexcept = default;
    };

    struct TextureViewDesc
    {
        EViewType _type = EViewType::kSampled;
        ETextureViewDimension _dimension = ETextureViewDimension::k2D;
        EPixelFormat _format = EPixelFormat::kRGBA8Unorm;
        TextureSubresourceRange _range{};
        // Only 3D storage/color attachment views select W slices. These are never array subresources.
        std::uint32_t _first_w_slice = 0;
        std::uint32_t _w_slice_count = 1;
        bool _read_only_depth_stencil = false;
        bool operator==(const TextureViewDesc &) const noexcept = default;
    };

    inline TextureViewDesc DefaultTextureViewDesc(const TextureDesc &resource, EViewType type = EViewType::kSampled) noexcept
    {
        TextureViewDesc desc;
        desc._type = type;
        desc._format = resource._format;
        const bool sampled = type == EViewType::kSampled;
        desc._range._mip_count = sampled ? resource._mip_levels : 1;
        desc._range._layer_count = resource._array_layers;
        const auto aspects = GetFormatInfo(resource._format)._aspects;
        desc._range._aspect = type == EViewType::kDepthStencil ? aspects :
            HasAnyFlags(aspects, EFormatAspect::kDepth) ? EFormatAspect::kDepth : EFormatAspect::kColor;
        if (resource._dimension == ETextureDimension::k1D)
            desc._dimension = resource._array_layers > 1 ? ETextureViewDimension::k1DArray : ETextureViewDimension::k1D;
        else if (resource._dimension == ETextureDimension::k3D)
        {
            desc._dimension = ETextureViewDimension::k3D;
            if (!sampled) desc._w_slice_count = resource._extent._depth;
        }
        else if (resource._sample_count > 1)
            desc._dimension = resource._array_layers > 1 ? ETextureViewDimension::k2DMultisampleArray : ETextureViewDimension::k2DMultisample;
        else if (sampled && resource._cube_compatible)
            desc._dimension = resource._array_layers > 6 ? ETextureViewDimension::kCubeArray : ETextureViewDimension::kCube;
        else desc._dimension = resource._array_layers > 1 ? ETextureViewDimension::k2DArray : ETextureViewDimension::k2D;
        return desc;
    }

    inline TextureViewDesc NormalizeTextureViewDesc(TextureViewDesc desc) noexcept
    {
        if (desc._dimension != ETextureViewDimension::k3D || desc._type == EViewType::kSampled)
        {
            desc._first_w_slice = 0;
            desc._w_slice_count = 1;
        }
        return desc;
    }
    inline TextureViewDesc NormalizeTextureViewDesc(TextureViewDesc desc, const TextureDesc &) noexcept { return NormalizeTextureViewDesc(desc); }

    inline const char *ValidateTextureViewDesc(const TextureViewDesc &desc, const TextureDesc &resource) noexcept
    {
        if (const char *error = ValidateTextureDesc(resource)) return error;
        if (desc._type != EViewType::kSampled && desc._type != EViewType::kStorage && desc._type != EViewType::kColorAttachment &&
            desc._type != EViewType::kDepthStencil) return "Invalid texture view type";
        if (desc._read_only_depth_stencil && desc._type != EViewType::kDepthStencil) return "Read-only depth/stencil flag requires DSV";
        const auto &range = desc._range;
        if (range._mip_count == 0 || range._base_mip >= resource._mip_levels || range._mip_count > resource._mip_levels - range._base_mip)
            return "Texture view mip range exceeds resource";
        if (range._layer_count == 0 || range._base_layer >= resource._array_layers || range._layer_count > resource._array_layers - range._base_layer)
            return "Texture view layer range exceeds resource";
        const bool sampled = desc._type == EViewType::kSampled;
        if (!sampled && range._mip_count != 1) return "Writable texture views require one mip";
        const auto usage = desc._type == EViewType::kSampled ? ETextureUsage::kSampled : desc._type == EViewType::kStorage ? ETextureUsage::kStorage :
            desc._type == EViewType::kColorAttachment ? ETextureUsage::kColorAttachment : ETextureUsage::kDepthStencilAttachment;
        if (!HasAnyFlags(resource._usage, usage)) return "Texture creation usage does not authorize view";
        if (!AreViewFormatsCompatible(resource._format, desc._format, range._aspect, resource._allow_view_reinterpretation))
            return "Incompatible texture view format/aspect";
        const auto &info = GetFormatInfo(desc._format);
        if (sampled && range._aspect != EFormatAspect::kColor && range._aspect != EFormatAspect::kDepth && range._aspect != EFormatAspect::kStencil)
            return "Sampled view requires one aspect";
        if (desc._type == EViewType::kDepthStencil && range._aspect != info._aspects) return "Depth/stencil attachment requires complete aspects";
        if ((desc._type == EViewType::kStorage || desc._type == EViewType::kColorAttachment) &&
            (range._aspect != EFormatAspect::kColor || info._is_compressed)) return "Storage/color views require uncompressed color";
        if (desc._type == EViewType::kStorage && info._is_srgb) return "sRGB storage views are unsupported";
        const bool array = desc._dimension == ETextureViewDimension::k1DArray || desc._dimension == ETextureViewDimension::k2DArray ||
            desc._dimension == ETextureViewDimension::k2DMultisampleArray;
        const bool multisample = desc._dimension == ETextureViewDimension::k2DMultisample || desc._dimension == ETextureViewDimension::k2DMultisampleArray;
        const bool cube = desc._dimension == ETextureViewDimension::kCube || desc._dimension == ETextureViewDimension::kCubeArray;
        if (multisample != (resource._sample_count > 1)) return "Texture view MSAA dimension mismatch";
        switch (desc._dimension)
        {
        case ETextureViewDimension::k1D: case ETextureViewDimension::k1DArray:
            if (resource._dimension != ETextureDimension::k1D) return "1D view requires 1D resource";
            break;
        case ETextureViewDimension::k2D: case ETextureViewDimension::k2DArray:
        case ETextureViewDimension::k2DMultisample: case ETextureViewDimension::k2DMultisampleArray:
        case ETextureViewDimension::kCube: case ETextureViewDimension::kCubeArray:
            if (resource._dimension != ETextureDimension::k2D) return "2D/cube view requires 2D resource";
            break;
        case ETextureViewDimension::k3D:
            if (resource._dimension != ETextureDimension::k3D || desc._type == EViewType::kDepthStencil) return "Invalid 3D view";
            if (!sampled)
            {
                const auto depth = resource._extent._depth >> range._base_mip;
                const auto mip_depth = depth == 0 ? 1u : depth;
                if (desc._w_slice_count == 0 || desc._first_w_slice >= mip_depth || desc._w_slice_count > mip_depth - desc._first_w_slice)
                    return "3D W-slice range exceeds mip depth";
            }
            break;
        default: return "Invalid texture view dimension";
        }
        if (!array && !cube && (range._base_layer != 0 || range._layer_count != 1 || resource._array_layers != 1))
            return "Non-array texture view requires a non-array resource";
        if (cube && (!sampled || !resource._cube_compatible || range._base_layer % 6 != 0 || range._layer_count % 6 != 0 ||
            (desc._dimension == ETextureViewDimension::kCube && (range._base_layer != 0 || range._layer_count != 6))))
            return "Cube views require sampled complete six-layer groups";
        return nullptr;
    }

    inline const char *ValidateTextureViewDesc(const TextureViewDesc &desc, const TextureDesc &resource, const FormatCapabilities &caps) noexcept
    {
        if (const char *error = ValidateTextureViewDesc(desc, resource)) return error;
        if ((resource._dimension == ETextureDimension::k1D && !caps._texture_1d) ||
            (resource._dimension == ETextureDimension::k2D && !caps._texture_2d) ||
            (resource._dimension == ETextureDimension::k3D && !caps._texture_3d) ||
            ((desc._dimension == ETextureViewDimension::kCube || desc._dimension == ETextureViewDimension::kCubeArray) && !caps._texture_cube))
            return "View format does not support requested dimension";
        if (desc._type == EViewType::kSampled && !caps._sampled && !caps._shader_load) return "View format cannot be shader read";
        if (desc._type == EViewType::kStorage && !caps._storage_write) return "View format cannot be storage written";
        if (desc._type == EViewType::kColorAttachment && !caps._color_attachment) return "View format cannot be a color attachment";
        if (desc._type == EViewType::kDepthStencil && !caps._depth_attachment) return "View format cannot be a depth attachment";
        if ((caps._msaa_sample_counts & resource._sample_count) == 0) return "View format sample count unsupported";
        return nullptr;
    }

    inline bool CanonicalTextureViewEqual(const TextureViewDesc &a, const TextureViewDesc &b) noexcept
    {
        return NormalizeTextureViewDesc(a) == NormalizeTextureViewDesc(b);
    }
    inline std::size_t CanonicalTextureViewHash(const TextureViewDesc &input) noexcept
    {
        const auto desc = NormalizeTextureViewDesc(input);
        std::uint64_t hash = Hash::kFnv1a64OffsetBasis;
        const auto combine = [&hash](std::uint32_t value) { hash = Hash::MixWord(hash, value); };
        combine(static_cast<std::uint32_t>(desc._type)); combine(static_cast<std::uint32_t>(desc._dimension));
        combine(static_cast<std::uint32_t>(desc._format)); combine(static_cast<std::uint32_t>(desc._range._aspect));
        combine(desc._range._base_mip); combine(desc._range._mip_count); combine(desc._range._base_layer); combine(desc._range._layer_count);
        combine(desc._first_w_slice); combine(desc._w_slice_count); combine(desc._read_only_depth_stencil ? 1u : 0u);
        return static_cast<std::size_t>(hash);
    }
}
