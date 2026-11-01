#include "Render/LegacyFormat.h"

namespace Ailu
{
    i8 GetFormatChannel(const EALGFormat &format)
    {
        RHI::EPixelFormat pixel_format;
        if (RHI::ToPixelFormat(format, pixel_format) != RHI::EFormatStatus::kSuccess) return -1;
        return static_cast<i8>(RHI::GetFormatInfo(pixel_format)._channel_count);
    }

    u16 GetPixelByteSize(const EALGFormat &format)
    {
        // Native-only compatibility: this was the sole typeless value with a nonzero legacy pixel size.
        if (format == EALGFormat::kALGFormatR10G10B10A2_TYPELESS) return 4;
        RHI::EPixelFormat pixel_format;
        if (RHI::ToPixelFormat(format, pixel_format) != RHI::EFormatStatus::kSuccess) return 0;
        const auto &info = RHI::GetFormatInfo(pixel_format);
        return info._is_compressed ? 0 : info._bytes_per_block;
    }
}

namespace Ailu::RHI
{
    EFormatStatus ToPixelFormat(EALGFormat legacy_format, EPixelFormat &format)
    {
        format = EPixelFormat::kUnknown;
        switch (legacy_format)
        {
            case EALGFormat::kALGFormatR8_UNORM: format = EPixelFormat::kR8Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8_SNORM: format = EPixelFormat::kR8Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8_UINT: format = EPixelFormat::kR8Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8_SINT: format = EPixelFormat::kR8Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8_UNORM: format = EPixelFormat::kRG8Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8_SNORM: format = EPixelFormat::kRG8Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8_UINT: format = EPixelFormat::kRG8Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8_SINT: format = EPixelFormat::kRG8Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8B8A8_UNORM: format = EPixelFormat::kRGBA8Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8B8A8_SNORM: format = EPixelFormat::kRGBA8Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8B8A8_UINT: format = EPixelFormat::kRGBA8Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8B8A8_SINT: format = EPixelFormat::kRGBA8Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB: format = EPixelFormat::kRGBA8UnormSrgb; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB8G8R8A8_UNORM: format = EPixelFormat::kBGRA8Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB: format = EPixelFormat::kBGRA8UnormSrgb; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB8G8R8X8_UNORM: format = EPixelFormat::kBGRX8Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB8G8R8X8_UNORM_SRGB: format = EPixelFormat::kBGRX8UnormSrgb; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16_FLOAT: format = EPixelFormat::kR16Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16_UNORM: format = EPixelFormat::kR16Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16_SNORM: format = EPixelFormat::kR16Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16_UINT: format = EPixelFormat::kR16Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16_SINT: format = EPixelFormat::kR16Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16_FLOAT: format = EPixelFormat::kRG16Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16_UNORM: format = EPixelFormat::kRG16Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16_SNORM: format = EPixelFormat::kRG16Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16_UINT: format = EPixelFormat::kRG16Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16_SINT: format = EPixelFormat::kRG16Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16B16A16_FLOAT: format = EPixelFormat::kRGBA16Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16B16A16_UNORM: format = EPixelFormat::kRGBA16Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16B16A16_SNORM: format = EPixelFormat::kRGBA16Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16B16A16_UINT: format = EPixelFormat::kRGBA16Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16B16A16_SINT: format = EPixelFormat::kRGBA16Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32_FLOAT: format = EPixelFormat::kR32Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32_UINT: format = EPixelFormat::kR32Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32_SINT: format = EPixelFormat::kR32Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32_FLOAT: format = EPixelFormat::kRG32Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32_UINT: format = EPixelFormat::kRG32Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32_SINT: format = EPixelFormat::kRG32Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32B32_FLOAT: format = EPixelFormat::kRGB32Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32B32_UINT: format = EPixelFormat::kRGB32Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32B32_SINT: format = EPixelFormat::kRGB32Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32B32A32_FLOAT: format = EPixelFormat::kRGBA32Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32B32A32_UINT: format = EPixelFormat::kRGBA32Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32B32A32_SINT: format = EPixelFormat::kRGBA32Sint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR10G10B10A2_UNORM: format = EPixelFormat::kRGB10A2Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR10G10B10A2_UINT: format = EPixelFormat::kRGB10A2Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR11G11B10_FLOAT: format = EPixelFormat::kR11G11B10Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR9G9B9E5_SHAREDEXP: format = EPixelFormat::kRGB9E5Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatA8_UNORM: format = EPixelFormat::kA8Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB5G6R5_UNORM: format = EPixelFormat::kB5G6R5Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB5G5R5A1_UNORM: format = EPixelFormat::kB5G5R5A1Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatD16_UNORM: format = EPixelFormat::kD16Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatD24S8_UINT: format = EPixelFormat::kD24UnormS8Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatD32_FLOAT: format = EPixelFormat::kD32Float; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT: format = EPixelFormat::kD32FloatS8Uint; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC1_UNORM: format = EPixelFormat::kBC1Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC1_UNORM_SRGB: format = EPixelFormat::kBC1UnormSrgb; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC2_UNORM: format = EPixelFormat::kBC2Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC2_UNORM_SRGB: format = EPixelFormat::kBC2UnormSrgb; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC3_UNORM: format = EPixelFormat::kBC3Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC3_UNORM_SRGB: format = EPixelFormat::kBC3UnormSrgb; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC7_UNORM: format = EPixelFormat::kBC7Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC7_UNORM_SRGB: format = EPixelFormat::kBC7UnormSrgb; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC4_UNORM: format = EPixelFormat::kBC4Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC4_SNORM: format = EPixelFormat::kBC4Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC5_UNORM: format = EPixelFormat::kBC5Unorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC5_SNORM: format = EPixelFormat::kBC5Snorm; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC6H_UF16: format = EPixelFormat::kBC6HUfloat; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC6H_SF16: format = EPixelFormat::kBC6HSfloat; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatUNKOWN: return EFormatStatus::kInvalidFormat;
            default:
                return static_cast<std::uint16_t>(legacy_format) <= static_cast<std::uint16_t>(EALGFormat::kALGFormatBC7_UNORM_SRGB)
                    ? EFormatStatus::kUnsupported : EFormatStatus::kInvalidFormat;
        }
    }

    EFormatStatus FromPixelFormat(EPixelFormat format, EALGFormat &legacy_format)
    {
        legacy_format = EALGFormat::kALGFormatUNKOWN;
        switch (format)
        {
            case EPixelFormat::kR8Unorm: legacy_format = EALGFormat::kALGFormatR8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR8Snorm: legacy_format = EALGFormat::kALGFormatR8_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR8Uint: legacy_format = EALGFormat::kALGFormatR8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR8Sint: legacy_format = EALGFormat::kALGFormatR8_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Unorm: legacy_format = EALGFormat::kALGFormatR8G8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Snorm: legacy_format = EALGFormat::kALGFormatR8G8_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Uint: legacy_format = EALGFormat::kALGFormatR8G8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Sint: legacy_format = EALGFormat::kALGFormatR8G8_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Unorm: legacy_format = EALGFormat::kALGFormatR8G8B8A8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Snorm: legacy_format = EALGFormat::kALGFormatR8G8B8A8_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Uint: legacy_format = EALGFormat::kALGFormatR8G8B8A8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Sint: legacy_format = EALGFormat::kALGFormatR8G8B8A8_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8UnormSrgb: legacy_format = EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRA8Unorm: legacy_format = EALGFormat::kALGFormatB8G8R8A8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRA8UnormSrgb: legacy_format = EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRX8Unorm: legacy_format = EALGFormat::kALGFormatB8G8R8X8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRX8UnormSrgb: legacy_format = EALGFormat::kALGFormatB8G8R8X8_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Float: legacy_format = EALGFormat::kALGFormatR16_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Unorm: legacy_format = EALGFormat::kALGFormatR16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Snorm: legacy_format = EALGFormat::kALGFormatR16_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Uint: legacy_format = EALGFormat::kALGFormatR16_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Sint: legacy_format = EALGFormat::kALGFormatR16_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Float: legacy_format = EALGFormat::kALGFormatR16G16_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Unorm: legacy_format = EALGFormat::kALGFormatR16G16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Snorm: legacy_format = EALGFormat::kALGFormatR16G16_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Uint: legacy_format = EALGFormat::kALGFormatR16G16_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Sint: legacy_format = EALGFormat::kALGFormatR16G16_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Float: legacy_format = EALGFormat::kALGFormatR16G16B16A16_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Unorm: legacy_format = EALGFormat::kALGFormatR16G16B16A16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Snorm: legacy_format = EALGFormat::kALGFormatR16G16B16A16_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Uint: legacy_format = EALGFormat::kALGFormatR16G16B16A16_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Sint: legacy_format = EALGFormat::kALGFormatR16G16B16A16_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR32Float: legacy_format = EALGFormat::kALGFormatR32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR32Uint: legacy_format = EALGFormat::kALGFormatR32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR32Sint: legacy_format = EALGFormat::kALGFormatR32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG32Float: legacy_format = EALGFormat::kALGFormatR32G32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG32Uint: legacy_format = EALGFormat::kALGFormatR32G32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG32Sint: legacy_format = EALGFormat::kALGFormatR32G32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB32Float: legacy_format = EALGFormat::kALGFormatR32G32B32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB32Uint: legacy_format = EALGFormat::kALGFormatR32G32B32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB32Sint: legacy_format = EALGFormat::kALGFormatR32G32B32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA32Float: legacy_format = EALGFormat::kALGFormatR32G32B32A32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA32Uint: legacy_format = EALGFormat::kALGFormatR32G32B32A32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA32Sint: legacy_format = EALGFormat::kALGFormatR32G32B32A32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB10A2Unorm: legacy_format = EALGFormat::kALGFormatR10G10B10A2_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB10A2Uint: legacy_format = EALGFormat::kALGFormatR10G10B10A2_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR11G11B10Float: legacy_format = EALGFormat::kALGFormatR11G11B10_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB9E5Float: legacy_format = EALGFormat::kALGFormatR9G9B9E5_SHAREDEXP; return EFormatStatus::kSuccess;
            case EPixelFormat::kA8Unorm: legacy_format = EALGFormat::kALGFormatA8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kB5G6R5Unorm: legacy_format = EALGFormat::kALGFormatB5G6R5_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kB5G5R5A1Unorm: legacy_format = EALGFormat::kALGFormatB5G5R5A1_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kD16Unorm: legacy_format = EALGFormat::kALGFormatD16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kD24UnormS8Uint: legacy_format = EALGFormat::kALGFormatD24S8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kD32Float: legacy_format = EALGFormat::kALGFormatD32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kD32FloatS8Uint: legacy_format = EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC1Unorm: legacy_format = EALGFormat::kALGFormatBC1_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC1UnormSrgb: legacy_format = EALGFormat::kALGFormatBC1_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC2Unorm: legacy_format = EALGFormat::kALGFormatBC2_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC2UnormSrgb: legacy_format = EALGFormat::kALGFormatBC2_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC3Unorm: legacy_format = EALGFormat::kALGFormatBC3_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC3UnormSrgb: legacy_format = EALGFormat::kALGFormatBC3_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC7Unorm: legacy_format = EALGFormat::kALGFormatBC7_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC7UnormSrgb: legacy_format = EALGFormat::kALGFormatBC7_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC4Unorm: legacy_format = EALGFormat::kALGFormatBC4_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC4Snorm: legacy_format = EALGFormat::kALGFormatBC4_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC5Unorm: legacy_format = EALGFormat::kALGFormatBC5_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC5Snorm: legacy_format = EALGFormat::kALGFormatBC5_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC6HUfloat: legacy_format = EALGFormat::kALGFormatBC6H_UF16; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC6HSfloat: legacy_format = EALGFormat::kALGFormatBC6H_SF16; return EFormatStatus::kSuccess;
            default: return EFormatStatus::kInvalidFormat;
        }
    }
}
