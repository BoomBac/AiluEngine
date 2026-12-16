#include "RHI/DX12/D3DFormat.h"
#include "Render/LegacyFormat.h"
#include <d3d12.h>
#include <stdexcept>
#include <string>

namespace Ailu::RHI::DX12
{
    EFormatStatus ToDxgiFormat(EPixelFormat format, DXGI_FORMAT &native_format)
    {
        native_format = DXGI_FORMAT_UNKNOWN;
        switch (format)
        {
            case EPixelFormat::kR8Unorm: native_format = DXGI_FORMAT_R8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR8Snorm: native_format = DXGI_FORMAT_R8_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR8Uint: native_format = DXGI_FORMAT_R8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR8Sint: native_format = DXGI_FORMAT_R8_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Unorm: native_format = DXGI_FORMAT_R8G8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Snorm: native_format = DXGI_FORMAT_R8G8_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Uint: native_format = DXGI_FORMAT_R8G8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG8Sint: native_format = DXGI_FORMAT_R8G8_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Unorm: native_format = DXGI_FORMAT_R8G8B8A8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Snorm: native_format = DXGI_FORMAT_R8G8B8A8_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Uint: native_format = DXGI_FORMAT_R8G8B8A8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8Sint: native_format = DXGI_FORMAT_R8G8B8A8_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA8UnormSrgb: native_format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRA8Unorm: native_format = DXGI_FORMAT_B8G8R8A8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRA8UnormSrgb: native_format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRX8Unorm: native_format = DXGI_FORMAT_B8G8R8X8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBGRX8UnormSrgb: native_format = DXGI_FORMAT_B8G8R8X8_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Float: native_format = DXGI_FORMAT_R16_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Unorm: native_format = DXGI_FORMAT_R16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Snorm: native_format = DXGI_FORMAT_R16_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Uint: native_format = DXGI_FORMAT_R16_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR16Sint: native_format = DXGI_FORMAT_R16_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Float: native_format = DXGI_FORMAT_R16G16_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Unorm: native_format = DXGI_FORMAT_R16G16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Snorm: native_format = DXGI_FORMAT_R16G16_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Uint: native_format = DXGI_FORMAT_R16G16_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG16Sint: native_format = DXGI_FORMAT_R16G16_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Float: native_format = DXGI_FORMAT_R16G16B16A16_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Unorm: native_format = DXGI_FORMAT_R16G16B16A16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Snorm: native_format = DXGI_FORMAT_R16G16B16A16_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Uint: native_format = DXGI_FORMAT_R16G16B16A16_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA16Sint: native_format = DXGI_FORMAT_R16G16B16A16_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR32Float: native_format = DXGI_FORMAT_R32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR32Uint: native_format = DXGI_FORMAT_R32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR32Sint: native_format = DXGI_FORMAT_R32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG32Float: native_format = DXGI_FORMAT_R32G32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG32Uint: native_format = DXGI_FORMAT_R32G32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRG32Sint: native_format = DXGI_FORMAT_R32G32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB32Float: native_format = DXGI_FORMAT_R32G32B32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB32Uint: native_format = DXGI_FORMAT_R32G32B32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB32Sint: native_format = DXGI_FORMAT_R32G32B32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA32Float: native_format = DXGI_FORMAT_R32G32B32A32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA32Uint: native_format = DXGI_FORMAT_R32G32B32A32_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGBA32Sint: native_format = DXGI_FORMAT_R32G32B32A32_SINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB10A2Unorm: native_format = DXGI_FORMAT_R10G10B10A2_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB10A2Uint: native_format = DXGI_FORMAT_R10G10B10A2_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kR11G11B10Float: native_format = DXGI_FORMAT_R11G11B10_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kRGB9E5Float: native_format = DXGI_FORMAT_R9G9B9E5_SHAREDEXP; return EFormatStatus::kSuccess;
            case EPixelFormat::kA8Unorm: native_format = DXGI_FORMAT_A8_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kB5G6R5Unorm: native_format = DXGI_FORMAT_B5G6R5_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kB5G5R5A1Unorm: native_format = DXGI_FORMAT_B5G5R5A1_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kD16Unorm: native_format = DXGI_FORMAT_D16_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kD24UnormS8Uint: native_format = DXGI_FORMAT_D24_UNORM_S8_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kD32Float: native_format = DXGI_FORMAT_D32_FLOAT; return EFormatStatus::kSuccess;
            case EPixelFormat::kD32FloatS8Uint: native_format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC1Unorm: native_format = DXGI_FORMAT_BC1_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC1UnormSrgb: native_format = DXGI_FORMAT_BC1_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC2Unorm: native_format = DXGI_FORMAT_BC2_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC2UnormSrgb: native_format = DXGI_FORMAT_BC2_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC3Unorm: native_format = DXGI_FORMAT_BC3_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC3UnormSrgb: native_format = DXGI_FORMAT_BC3_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC7Unorm: native_format = DXGI_FORMAT_BC7_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC7UnormSrgb: native_format = DXGI_FORMAT_BC7_UNORM_SRGB; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC4Unorm: native_format = DXGI_FORMAT_BC4_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC4Snorm: native_format = DXGI_FORMAT_BC4_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC5Unorm: native_format = DXGI_FORMAT_BC5_UNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC5Snorm: native_format = DXGI_FORMAT_BC5_SNORM; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC6HUfloat: native_format = DXGI_FORMAT_BC6H_UF16; return EFormatStatus::kSuccess;
            case EPixelFormat::kBC6HSfloat: native_format = DXGI_FORMAT_BC6H_SF16; return EFormatStatus::kSuccess;
            default: return EFormatStatus::kInvalidFormat;
        }
    }

    EFormatStatus FromDxgiFormat(DXGI_FORMAT native_format, EPixelFormat &format)
    {
        format = EPixelFormat::kUnknown;
        switch (native_format)
        {
            case DXGI_FORMAT_R8_UNORM: format = EPixelFormat::kR8Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8_SNORM: format = EPixelFormat::kR8Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8_UINT: format = EPixelFormat::kR8Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8_SINT: format = EPixelFormat::kR8Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8_UNORM: format = EPixelFormat::kRG8Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8_SNORM: format = EPixelFormat::kRG8Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8_UINT: format = EPixelFormat::kRG8Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8_SINT: format = EPixelFormat::kRG8Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8B8A8_UNORM: format = EPixelFormat::kRGBA8Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8B8A8_SNORM: format = EPixelFormat::kRGBA8Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8B8A8_UINT: format = EPixelFormat::kRGBA8Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8B8A8_SINT: format = EPixelFormat::kRGBA8Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: format = EPixelFormat::kRGBA8UnormSrgb; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_B8G8R8A8_UNORM: format = EPixelFormat::kBGRA8Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: format = EPixelFormat::kBGRA8UnormSrgb; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_B8G8R8X8_UNORM: format = EPixelFormat::kBGRX8Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: format = EPixelFormat::kBGRX8UnormSrgb; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16_FLOAT: format = EPixelFormat::kR16Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16_UNORM: format = EPixelFormat::kR16Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16_SNORM: format = EPixelFormat::kR16Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16_UINT: format = EPixelFormat::kR16Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16_SINT: format = EPixelFormat::kR16Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16_FLOAT: format = EPixelFormat::kRG16Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16_UNORM: format = EPixelFormat::kRG16Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16_SNORM: format = EPixelFormat::kRG16Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16_UINT: format = EPixelFormat::kRG16Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16_SINT: format = EPixelFormat::kRG16Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16B16A16_FLOAT: format = EPixelFormat::kRGBA16Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16B16A16_UNORM: format = EPixelFormat::kRGBA16Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16B16A16_SNORM: format = EPixelFormat::kRGBA16Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16B16A16_UINT: format = EPixelFormat::kRGBA16Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R16G16B16A16_SINT: format = EPixelFormat::kRGBA16Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32_FLOAT: format = EPixelFormat::kR32Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32_UINT: format = EPixelFormat::kR32Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32_SINT: format = EPixelFormat::kR32Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32_FLOAT: format = EPixelFormat::kRG32Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32_UINT: format = EPixelFormat::kRG32Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32_SINT: format = EPixelFormat::kRG32Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32B32_FLOAT: format = EPixelFormat::kRGB32Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32B32_UINT: format = EPixelFormat::kRGB32Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32B32_SINT: format = EPixelFormat::kRGB32Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32B32A32_FLOAT: format = EPixelFormat::kRGBA32Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32B32A32_UINT: format = EPixelFormat::kRGBA32Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R32G32B32A32_SINT: format = EPixelFormat::kRGBA32Sint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R10G10B10A2_UNORM: format = EPixelFormat::kRGB10A2Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R10G10B10A2_UINT: format = EPixelFormat::kRGB10A2Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R11G11B10_FLOAT: format = EPixelFormat::kR11G11B10Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_R9G9B9E5_SHAREDEXP: format = EPixelFormat::kRGB9E5Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_A8_UNORM: format = EPixelFormat::kA8Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_B5G6R5_UNORM: format = EPixelFormat::kB5G6R5Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_B5G5R5A1_UNORM: format = EPixelFormat::kB5G5R5A1Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_D16_UNORM: format = EPixelFormat::kD16Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_D24_UNORM_S8_UINT: format = EPixelFormat::kD24UnormS8Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_D32_FLOAT: format = EPixelFormat::kD32Float; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: format = EPixelFormat::kD32FloatS8Uint; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC1_UNORM: format = EPixelFormat::kBC1Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC1_UNORM_SRGB: format = EPixelFormat::kBC1UnormSrgb; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC2_UNORM: format = EPixelFormat::kBC2Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC2_UNORM_SRGB: format = EPixelFormat::kBC2UnormSrgb; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC3_UNORM: format = EPixelFormat::kBC3Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC3_UNORM_SRGB: format = EPixelFormat::kBC3UnormSrgb; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC7_UNORM: format = EPixelFormat::kBC7Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC7_UNORM_SRGB: format = EPixelFormat::kBC7UnormSrgb; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC4_UNORM: format = EPixelFormat::kBC4Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC4_SNORM: format = EPixelFormat::kBC4Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC5_UNORM: format = EPixelFormat::kBC5Unorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC5_SNORM: format = EPixelFormat::kBC5Snorm; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC6H_UF16: format = EPixelFormat::kBC6HUfloat; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_BC6H_SF16: format = EPixelFormat::kBC6HSfloat; return EFormatStatus::kSuccess;
            case DXGI_FORMAT_UNKNOWN: return EFormatStatus::kInvalidFormat;
            default: return EFormatStatus::kUnsupported;
        }
    }

    EFormatStatus TryConvertToDXGIFormat(EALGFormat format, DXGI_FORMAT &native_format)
    {
        native_format = DXGI_FORMAT_UNKNOWN;
        EPixelFormat pixel_format;
        if (ToPixelFormat(format, pixel_format) == EFormatStatus::kSuccess) return ToDxgiFormat(pixel_format, native_format);
        // Native-only compatibility values are never promoted to typed public formats.
        switch (format)
        {
            case EALGFormat::kALGFormatR32G32B32A32_TYPELESS: native_format = DXGI_FORMAT_R32G32B32A32_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32B32_TYPELESS: native_format = DXGI_FORMAT_R32G32B32_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16B16A16_TYPELESS: native_format = DXGI_FORMAT_R16G16B16A16_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G32_TYPELESS: native_format = DXGI_FORMAT_R32G32_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32G8X24_TYPELESS: native_format = DXGI_FORMAT_R32G8X24_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32_FLOAT_X8X24_TYPELESS: native_format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatX32_TYPELESS_G8X24_UINT: native_format = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR10G10B10A2_TYPELESS: native_format = DXGI_FORMAT_R10G10B10A2_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8B8A8_TYPELESS: native_format = DXGI_FORMAT_R8G8B8A8_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16G16_TYPELESS: native_format = DXGI_FORMAT_R16G16_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR32_TYPELESS: native_format = DXGI_FORMAT_R32_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR24G8_TYPELESS: native_format = DXGI_FORMAT_R24G8_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR24_UNORM_X8_TYPELESS: native_format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatX24_TYPELESS_G8_UINT: native_format = DXGI_FORMAT_X24_TYPELESS_G8_UINT; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8_TYPELESS: native_format = DXGI_FORMAT_R8G8_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR16_TYPELESS: native_format = DXGI_FORMAT_R16_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8_TYPELESS: native_format = DXGI_FORMAT_R8_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR1_UNORM: native_format = DXGI_FORMAT_R1_UNORM; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR8G8_B8G8_UNORM: native_format = DXGI_FORMAT_R8G8_B8G8_UNORM; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatG8R8_G8B8_UNORM: native_format = DXGI_FORMAT_G8R8_G8B8_UNORM; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC1_TYPELESS: native_format = DXGI_FORMAT_BC1_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC2_TYPELESS: native_format = DXGI_FORMAT_BC2_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC3_TYPELESS: native_format = DXGI_FORMAT_BC3_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC4_TYPELESS: native_format = DXGI_FORMAT_BC4_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC5_TYPELESS: native_format = DXGI_FORMAT_BC5_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatR10G10B10_XR_BIAS_A2_UNORM: native_format = DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB8G8R8A8_TYPELESS: native_format = DXGI_FORMAT_B8G8R8A8_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatB8G8R8X8_TYPELESS: native_format = DXGI_FORMAT_B8G8R8X8_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC6H_TYPELESS: native_format = DXGI_FORMAT_BC6H_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatBC7_TYPELESS: native_format = DXGI_FORMAT_BC7_TYPELESS; return EFormatStatus::kSuccess;
            case EALGFormat::kALGFormatUNKOWN: return EFormatStatus::kInvalidFormat;
            default: return EFormatStatus::kInvalidFormat;
        }
    }

    EFormatStatus ToDxgiResourceFormat(EPixelFormat format, bool mutable_format, DXGI_FORMAT &native_format)
    {
        native_format = DXGI_FORMAT_UNKNOWN;
        if (format <= EPixelFormat::kUnknown || format >= EPixelFormat::kCount) return EFormatStatus::kInvalidFormat;
        switch (format)
        {
            case EPixelFormat::kD16Unorm: native_format = DXGI_FORMAT_R16_TYPELESS; return EFormatStatus::kSuccess;
            case EPixelFormat::kD24UnormS8Uint: native_format = DXGI_FORMAT_R24G8_TYPELESS; return EFormatStatus::kSuccess;
            case EPixelFormat::kD32Float: native_format = DXGI_FORMAT_R32_TYPELESS; return EFormatStatus::kSuccess;
            case EPixelFormat::kD32FloatS8Uint: native_format = DXGI_FORMAT_R32G8X24_TYPELESS; return EFormatStatus::kSuccess;
            default: break;
        }
        if (!mutable_format) return ToDxgiFormat(format, native_format);
        switch (GetFormatInfo(format)._linear_pair)
        {
            case EPixelFormat::kRGBA8Unorm: native_format = DXGI_FORMAT_R8G8B8A8_TYPELESS; break;
            case EPixelFormat::kBGRA8Unorm: native_format = DXGI_FORMAT_B8G8R8A8_TYPELESS; break;
            case EPixelFormat::kBGRX8Unorm: native_format = DXGI_FORMAT_B8G8R8X8_TYPELESS; break;
            case EPixelFormat::kBC1Unorm: native_format = DXGI_FORMAT_BC1_TYPELESS; break;
            case EPixelFormat::kBC2Unorm: native_format = DXGI_FORMAT_BC2_TYPELESS; break;
            case EPixelFormat::kBC3Unorm: native_format = DXGI_FORMAT_BC3_TYPELESS; break;
            case EPixelFormat::kBC7Unorm: native_format = DXGI_FORMAT_BC7_TYPELESS; break;
            default: return format == EPixelFormat::kUnknown ? EFormatStatus::kInvalidFormat : EFormatStatus::kUnsupported;
        }
        return EFormatStatus::kSuccess;
    }

    EFormatStatus ToDxgiViewFormat(EPixelFormat resource_format, EPixelFormat view_format, EFormatViewKind kind,
                                  EFormatAspect aspect, bool mutable_format, DXGI_FORMAT &native_format)
    {
        native_format = DXGI_FORMAT_UNKNOWN;
        if (resource_format == EPixelFormat::kUnknown || view_format == EPixelFormat::kUnknown ||
            resource_format >= EPixelFormat::kCount || view_format >= EPixelFormat::kCount)
            return EFormatStatus::kInvalidFormat;
        if (!AreViewFormatsCompatible(resource_format, view_format, aspect, mutable_format)) return EFormatStatus::kIncompatibleView;
        const auto &info = GetFormatInfo(view_format);
        if (kind == EFormatViewKind::kDepthStencil)
        {
            if (aspect != info._aspects || aspect == EFormatAspect::kColor) return EFormatStatus::kIncompatibleView;
            return ToDxgiFormat(view_format, native_format);
        }
        if (kind == EFormatViewKind::kShaderResource)
        {
            if (aspect == EFormatAspect::kColor) return ToDxgiFormat(view_format, native_format);
            if (aspect != EFormatAspect::kDepth && aspect != EFormatAspect::kStencil) return EFormatStatus::kIncompatibleView;
            switch (view_format)
            {
                case EPixelFormat::kD16Unorm:
                    if (aspect == EFormatAspect::kDepth) native_format = DXGI_FORMAT_R16_UNORM;
                    break;
                case EPixelFormat::kD24UnormS8Uint:
                    native_format = aspect == EFormatAspect::kDepth ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_X24_TYPELESS_G8_UINT;
                    break;
                case EPixelFormat::kD32Float:
                    if (aspect == EFormatAspect::kDepth) native_format = DXGI_FORMAT_R32_FLOAT;
                    break;
                case EPixelFormat::kD32FloatS8Uint:
                    native_format = aspect == EFormatAspect::kDepth ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
                    break;
                default: break;
            }
            return native_format == DXGI_FORMAT_UNKNOWN ? EFormatStatus::kIncompatibleView : EFormatStatus::kSuccess;
        }
        if (aspect != EFormatAspect::kColor || info._is_compressed) return EFormatStatus::kUnsupported;
        if (kind == EFormatViewKind::kStorage)
        {
            if (info._is_srgb) return EFormatStatus::kUnsupported;
            return ToDxgiFormat(view_format, native_format);
        }
        if (kind == EFormatViewKind::kRenderTarget) return ToDxgiFormat(view_format, native_format);
        return EFormatStatus::kInvalidArgument;
    }

    EFormatStatus QueryFormatCapabilities(ID3D12Device *device, EPixelFormat format, ETextureDimension dimension,
                                           EFormatAspect aspect, FormatCapabilities &capabilities)
    {
        capabilities = {};
        if (device == nullptr) return EFormatStatus::kInvalidArgument;
        DXGI_FORMAT typed_format;
        auto status = ToDxgiFormat(format, typed_format);
        if (status != EFormatStatus::kSuccess) return status;
        const auto &info = GetFormatInfo(format);
        if (!AreViewFormatsCompatible(format, format, aspect, false)) return EFormatStatus::kIncompatibleView;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT resource_support{typed_format};
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &resource_support, sizeof(resource_support))))
            return EFormatStatus::kDeviceError;
        const auto resource_flags = resource_support.Support1;
        capabilities._texture_1d = (resource_flags & D3D12_FORMAT_SUPPORT1_TEXTURE1D) != 0;
        capabilities._texture_2d = (resource_flags & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0;
        capabilities._texture_3d = (resource_flags & D3D12_FORMAT_SUPPORT1_TEXTURE3D) != 0;
        capabilities._texture_cube = (resource_flags & D3D12_FORMAT_SUPPORT1_TEXTURECUBE) != 0;
        bool dimension_supported = false;
        switch (dimension)
        {
            case ETextureDimension::k1D: dimension_supported = capabilities._texture_1d; break;
            case ETextureDimension::k2D: dimension_supported = capabilities._texture_2d; break;
            case ETextureDimension::k3D: dimension_supported = capabilities._texture_3d; break;
            case ETextureDimension::kCube: dimension_supported = capabilities._texture_2d && capabilities._texture_cube; break;
            default: return EFormatStatus::kInvalidArgument;
        }
        if (!dimension_supported) return EFormatStatus::kUnsupported;

        DXGI_FORMAT srv_format;
        status = ToDxgiViewFormat(format, format, EFormatViewKind::kShaderResource, aspect, false, srv_format);
        if (status != EFormatStatus::kSuccess) return status;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT view_support{srv_format};
        if (srv_format == typed_format) view_support = resource_support;
        else if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &view_support, sizeof(view_support))))
            return EFormatStatus::kDeviceError;
        capabilities._shader_load = (view_support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD) != 0;
        capabilities._sampled = (view_support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) != 0;
        capabilities._filterable = capabilities._sampled;
        const bool color = aspect == EFormatAspect::kColor;
        const bool typed_uav = color && !info._is_srgb && (view_support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0;
        capabilities._storage_read = typed_uav && (view_support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
        capabilities._storage_write = typed_uav && (view_support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
        capabilities._color_attachment = color && (resource_flags & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) != 0;
        capabilities._blendable = capabilities._color_attachment && (resource_flags & D3D12_FORMAT_SUPPORT1_BLENDABLE) != 0;
        capabilities._depth_attachment = !color && dimension != ETextureDimension::k3D &&
                                         (resource_flags & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) != 0;
        // Copy support follows successful texture dimension support; DX12 has no independent format copy feature bits.
        capabilities._copy_src = true;
        capabilities._copy_dst = true;
        capabilities._typed_buffer = color && (resource_flags & D3D12_FORMAT_SUPPORT1_BUFFER) != 0;
        capabilities._msaa_sample_counts = 1;
        if (dimension == ETextureDimension::k2D && (capabilities._color_attachment || capabilities._depth_attachment))
        {
            for (UINT count = 2; count <= D3D12_MAX_MULTISAMPLE_SAMPLE_COUNT; count *= 2)
            {
                D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS samples{typed_format, count, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
                if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &samples, sizeof(samples))))
                    return EFormatStatus::kDeviceError;
                if (samples.NumQualityLevels != 0) capabilities._msaa_sample_counts |= count;
            }
        }
        return EFormatStatus::kSuccess;
    }

    void D3DFormatCapabilitiesCache::Reset(ID3D12Device *device)
    {
        std::lock_guard lock(_mutex);
        _entries = {};
        _device = device;
    }

    EFormatStatus D3DFormatCapabilitiesCache::Query(EPixelFormat format, ETextureDimension dimension, EFormatAspect aspect,
                                                    FormatCapabilities &capabilities)
    {
        capabilities = {};
        if (format <= EPixelFormat::kUnknown || format >= EPixelFormat::kCount) return EFormatStatus::kInvalidFormat;
        const auto dimension_index = static_cast<std::size_t>(dimension);
        if (dimension_index >= kDimensionCount) return EFormatStatus::kInvalidArgument;
        std::size_t aspect_index;
        switch (aspect)
        {
            case EFormatAspect::kColor: aspect_index = 0; break;
            case EFormatAspect::kDepth: aspect_index = 1; break;
            case EFormatAspect::kStencil: aspect_index = 2; break;
            default: return EFormatStatus::kIncompatibleView;
        }
        const auto index = (static_cast<std::size_t>(format) * kDimensionCount + dimension_index) * kAspectCount + aspect_index;
        std::lock_guard lock(_mutex);
        auto &entry = _entries[index];
        if (!entry._queried)
        {
            entry._status = QueryFormatCapabilities(_device, format, dimension, aspect, entry._capabilities);
            entry._queried = true;
        }
        capabilities = entry._capabilities;
        return entry._status;
    }
}

namespace Ailu
{
    DXGI_FORMAT ConvertToDXGIFormat(const EALGFormat &format)
    {
        if (format == EALGFormat::kALGFormatUNKOWN) return DXGI_FORMAT_UNKNOWN;
        DXGI_FORMAT native_format;
        const auto status = RHI::DX12::TryConvertToDXGIFormat(format, native_format);
        if (status != RHI::EFormatStatus::kSuccess)
            throw std::invalid_argument(std::string("Unsupported legacy pixel format: ") + RHI::GetFormatStatusName(status));
        return native_format;
    }
}
