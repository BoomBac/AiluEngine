#pragma once

#include "Render/Texture.h"
#include "RHI/Types/Texture.h"
#include <stdexcept>

namespace Ailu::Render
{
    // Compatibility policy only. Dimensions are absolute even when the unused legacy _fixed_size bit is zero.
    inline const char *ToRhiTextureDesc(const TextureDesc &legacy, RHI::TextureDesc &desc)
    {
        desc = {};
        if (legacy._width > UINT16_MAX || legacy._height > UINT16_MAX)
            return "Legacy texture dimensions exceed wrapper storage";
        if (RHI::ToPixelFormat(legacy._format, desc._format) != RHI::EFormatStatus::kSuccess)
            return "Unsupported legacy texture format";
        desc._extent = {(std::max)(1u, legacy._width), (std::max)(1u, legacy._height), 1u};
        desc._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination;
        if (legacy._is_random_access) desc._usage |= RHI::ETextureUsage::kStorage;
        if (legacy._is_depth_target) desc._usage |= RHI::ETextureUsage::kDepthStencilAttachment;
        if (legacy._is_color_target) desc._usage |= RHI::ETextureUsage::kColorAttachment;
        if ((legacy._dimension == ETextureDimension::kTex2DArray || legacy._dimension == ETextureDimension::kCubeArray) && legacy._array_size == 0)
            return "Legacy array textures require a nonzero layer/cube count";
        switch (legacy._dimension)
        {
        case ETextureDimension::kUnknown: // Ordinary Texture2D creation historically ignores the DTO dimension default.
        case ETextureDimension::kTex2D: break;
        case ETextureDimension::kTex2DArray: desc._array_layers = (std::max)(1u, static_cast<u32>(legacy._array_size)); break;
        case ETextureDimension::kTex3D:
            desc._dimension = RHI::ETextureDimension::k3D;
            desc._extent._depth = (std::max)(1u, static_cast<u32>(legacy._depth));
            break;
        case ETextureDimension::kCube:
        case ETextureDimension::kCubeArray:
            desc._cube_compatible = true;
            desc._array_layers = 6u * (legacy._dimension == ETextureDimension::kCube ? 1u : (std::max)(1u, static_cast<u32>(legacy._array_size)));
            break;
        default: return "Unsupported legacy texture dimension";
        }
        const bool attachment = legacy._is_color_target || legacy._is_depth_target;
        // The old sampled wrappers interpret mip>1 as a full chain. RT mip counts are explicit; CubeArray used one mip.
        desc._mip_levels = !attachment && legacy._mip_num > 1 ? RHI::FullTextureMipCount(desc._extent) : (std::max)(1u, static_cast<u32>(legacy._mip_num));
        if (legacy._dimension == ETextureDimension::kCubeArray) desc._mip_levels = 1;
        return RHI::ValidateTextureDesc(desc);
    }

    inline RHI::TextureDesc RequireRhiTextureDesc(const TextureDesc &legacy)
    {
        RHI::TextureDesc desc;
        if (const auto *error = ToRhiTextureDesc(legacy, desc)) throw std::invalid_argument(error);
        return RHI::NormalizeTextureDesc(desc);
    }

    inline RenderPassAttachmentDesc ToAttachmentDesc(const TextureDesc &legacy)
    {
        return {legacy._load, legacy._store, legacy._clear_color, legacy._clear_depth};
    }

    struct LegacyTexturePoolHasher
    {
        u64 operator()(const TextureDesc &desc) const { return RHI::CanonicalTextureHash(RequireRhiTextureDesc(desc)); }
    };

    struct LegacyTexturePoolEqual
    {
        bool operator()(const TextureDesc &lhs, const TextureDesc &rhs) const
        {
            return RHI::CanonicalTextureEqual(RequireRhiTextureDesc(lhs), RequireRhiTextureDesc(rhs));
        }
    };
}
