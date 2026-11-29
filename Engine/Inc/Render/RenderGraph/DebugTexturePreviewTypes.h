#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "RHI/Types/Format.h"
#include "Framework/Math/Vector.hpp"
#include "Render/VolumeTexturePreviewTypes.h"
#include <array>
#include <cmath>

namespace Ailu::Render
{
    class RenderTexture;

    inline constexpr u64 kDebugTexturePreviewBudgetBytes = 64ull * 1024ull * 1024ull;

    enum class EDebugTextureVolumeMode : u8 { kPlaneX, kPlaneY, kPlaneZ, kOrbitSlices, kVolume };
    struct DebugTextureVolumeView
    {
        EDebugTextureVolumeMode _mode = EDebugTextureVolumeMode::kPlaneZ;
        u32 _slice_x = 0u, _slice_y = 0u, _slice_z = 0u;
        Math::Vector3f _camera_position{-5.0f, 3.38f, 7.48f};
        u32 _view_width = 400u, _view_height = 400u;
        // Display-only multiplier for density integration. Raw texels, XYZ/Orbit slices and retained picks are unchanged.
        f32 _density_scale = 1.0f;
    };
    inline bool IsDebugTextureVolumePlane(EDebugTextureVolumeMode mode)
    {
        return mode == EDebugTextureVolumeMode::kPlaneX || mode == EDebugTextureVolumeMode::kPlaneY || mode == EDebugTextureVolumeMode::kPlaneZ;
    }

    enum class EDebugTextureSampleKind : u8 { kFloat, kUint, kSint };

    inline EDebugTextureSampleKind GetDebugTextureSampleKind(RHI::EPixelFormat format)
    {
        const auto kind = RHI::GetFormatInfo(format)._format_class;
        return kind == RHI::EFormatClass::kUint ? EDebugTextureSampleKind::kUint :
            kind == RHI::EFormatClass::kSint ? EDebugTextureSampleKind::kSint : EDebugTextureSampleKind::kFloat;
    }

    struct DebugTextureIntegerMapping
    {
        std::array<f32, 4> _scale{1.0f, 1.0f, 1.0f, 1.0f};
        std::array<f32, 4> _bias{};
        std::array<u8, 4> _bits{};
    };

    // Display mapping only. Exact integer picking must use the retained integer payload, never invert these float values.
    inline bool GetDebugTextureIntegerMapping(RHI::EPixelFormat format, DebugTextureIntegerMapping &mapping)
    {
        mapping = {};
        const auto kind = GetDebugTextureSampleKind(format);
        if (kind == EDebugTextureSampleKind::kFloat) return false;
        const auto &info = RHI::GetFormatInfo(format);
        if (info._channel_count == 0u) return false;
        const bool packed = format == RHI::EPixelFormat::kRGB10A2Uint;
        for (u32 channel = 0u; channel < 4u; ++channel)
        {
            const auto bits = packed ? (channel == 3u ? 2u : 10u) : static_cast<u32>(info._bytes_per_block) * 8u / info._channel_count;
            if (bits == 0u || bits > 32u) return false;
            const f64 span = std::ldexp(1.0, bits) - 1.0;
            mapping._bits[channel] = static_cast<u8>(bits);
            mapping._scale[channel] = static_cast<f32>(1.0 / span);
            mapping._bias[channel] = kind == EDebugTextureSampleKind::kSint ? static_cast<f32>(std::ldexp(1.0, bits - 1u) / span) : 0.0f;
        }
        return true;
    }

    inline const char *DebugTextureDisplayMappingLabel(RHI::EPixelFormat format)
    {
        switch (GetDebugTextureSampleKind(format))
        {
        case EDebugTextureSampleKind::kUint: return "Uint display: raw / type max; pick retains exact integers";
        case EDebugTextureSampleKind::kSint: return "Sint display: type min..max mapped to 0..1; pick retains exact integers";
        default: return RHI::GetFormatInfo(format)._is_compressed ? "BC hardware-decoded linear color" : "Linear color";
        }
    }

    inline u16 DebugTexturePreviewPassIndex(RHI::EPixelFormat format, bool array)
    {
        const auto kind = GetDebugTextureSampleKind(format);
        return static_cast<u16>((kind == EDebugTextureSampleKind::kUint ? 4u : kind == EDebugTextureSampleKind::kSint ? 6u : 2u) + (array ? 1u : 0u));
    }

    inline const char *DebugTexturePreviewBinding(RHI::EPixelFormat format, bool array)
    {
        switch (GetDebugTextureSampleKind(format))
        {
        case EDebugTextureSampleKind::kUint: return array ? "_BlitSourceUintTexArray" : "_BlitSourceUintTex";
        case EDebugTextureSampleKind::kSint: return array ? "_BlitSourceSintTexArray" : "_BlitSourceSintTex";
        default: return array ? "_BlitSourceTexArray" : "_BlitSourceTex";
        }
    }

    // Match each typed SRV to a float/uint/sint shader. BC formats are hardware-decoded by the float shader; MSAA/3D remain separate contracts.
    inline bool IsDebugTextureColorFormatSupported(RHI::EPixelFormat format)
    {
        using enum RHI::EPixelFormat;
        switch (format)
        {
        case kR8Unorm: case kR8Snorm: case kRG8Unorm: case kRG8Snorm: case kRGBA8Unorm: case kRGBA8Snorm: case kRGBA8UnormSrgb:
        case kBGRA8Unorm: case kBGRA8UnormSrgb: case kBGRX8Unorm: case kBGRX8UnormSrgb:
        case kR16Unorm: case kR16Snorm: case kR16Float: case kRG16Unorm: case kRG16Snorm: case kRG16Float:
        case kRGBA16Unorm: case kRGBA16Snorm: case kRGBA16Float:
        case kR32Float: case kRG32Float: case kRGB32Float: case kRGBA32Float: case kR11G11B10Float: case kRGB10A2Unorm:
        case kR8Uint: case kRG8Uint: case kRGBA8Uint: case kR16Uint: case kRG16Uint: case kRGBA16Uint:
        case kR32Uint: case kRG32Uint: case kRGB32Uint: case kRGBA32Uint: case kRGB10A2Uint:
        case kR8Sint: case kRG8Sint: case kRGBA8Sint: case kR16Sint: case kRG16Sint: case kRGBA16Sint:
        case kR32Sint: case kRG32Sint: case kRGB32Sint: case kRGBA32Sint:
        case kBC1Unorm: case kBC1UnormSrgb: case kBC2Unorm: case kBC2UnormSrgb: case kBC3Unorm: case kBC3UnormSrgb:
        case kBC4Unorm: case kBC4Snorm: case kBC5Unorm: case kBC5Snorm: case kBC6HUfloat: case kBC6HSfloat: case kBC7Unorm: case kBC7UnormSrgb:
            return true;
        default:
            return false;
        }
    }

    struct DebugTexturePreviewSelection
    {
        String _resource_name;
        u32 _pass_record_index = ~0u;
        String _pass_name;
        u32 _access_index = 0u;
        bool _is_output = false;
    };

    struct DebugTexturePreviewResult
    {
        String _resource_name;
        Ref<RenderTexture> _texture;
        u64 _source_frame = 0u;
        u64 _request_generation = 0u;
    };
}
