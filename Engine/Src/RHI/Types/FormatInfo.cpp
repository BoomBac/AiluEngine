#include "RHI/Types/Format.h"
#include <array>
#include <limits>

namespace Ailu::RHI
{
    namespace
    {
        constexpr EFormatComponentKind ComponentKind(EFormatClass format_class)
        {
            switch (format_class)
            {
                case EFormatClass::kUnorm:
                    return EFormatComponentKind::kUnorm;
                case EFormatClass::kSnorm:
                    return EFormatComponentKind::kSnorm;
                case EFormatClass::kUint:
                    return EFormatComponentKind::kUint;
                case EFormatClass::kSint:
                    return EFormatComponentKind::kSint;
                case EFormatClass::kFloat:
                    return EFormatComponentKind::kFloat;
                case EFormatClass::kDepthStencil:
                    return EFormatComponentKind::kDepthStencil;
                default:
                    return EFormatComponentKind::kUnknown;
            }
        }

        constexpr FormatInfo MakeFormat(const char *name, EFormatClass format_class, EFormatAspect aspects, std::uint8_t block_width, std::uint8_t block_height,
                                        std::uint8_t bytes_per_block, std::uint8_t channel_count, bool is_srgb, bool is_compressed, EPixelFormat linear_pair,
                                        EPixelFormat srgb_pair, EFormatFamily format_family,
                                        EFormatComponentKind component_kind = EFormatComponentKind::kUnknown)
        {
            return {name,
                    format_class,
                    aspects,
                    block_width,
                    block_height,
                    1,
                    bytes_per_block,
                    channel_count,
                    is_srgb,
                    is_compressed,
                    linear_pair,
                    srgb_pair,
                    format_family,
                    component_kind == EFormatComponentKind::kUnknown ? ComponentKind(format_class) : component_kind};
        }

        constexpr auto kFormatInfos = std::to_array<FormatInfo>({
                {},
                MakeFormat("R8Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 1, 1, false, false, EPixelFormat::kR8Unorm, EPixelFormat::kUnknown,
                           EFormatFamily::kR8),
                MakeFormat("R8Snorm", EFormatClass::kSnorm, EFormatAspect::kColor, 1, 1, 1, 1, false, false, EPixelFormat::kR8Snorm, EPixelFormat::kUnknown,
                           EFormatFamily::kR8),
                MakeFormat("R8Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 1, 1, false, false, EPixelFormat::kR8Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kR8),
                MakeFormat("R8Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 1, 1, false, false, EPixelFormat::kR8Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kR8),
                MakeFormat("RG8Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 2, 2, false, false, EPixelFormat::kRG8Unorm, EPixelFormat::kUnknown,
                           EFormatFamily::kRG8),
                MakeFormat("RG8Snorm", EFormatClass::kSnorm, EFormatAspect::kColor, 1, 1, 2, 2, false, false, EPixelFormat::kRG8Snorm, EPixelFormat::kUnknown,
                           EFormatFamily::kRG8),
                MakeFormat("RG8Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 2, 2, false, false, EPixelFormat::kRG8Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kRG8),
                MakeFormat("RG8Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 2, 2, false, false, EPixelFormat::kRG8Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kRG8),
                MakeFormat("RGBA8Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 4, false, false, EPixelFormat::kRGBA8Unorm,
                           EPixelFormat::kRGBA8UnormSrgb, EFormatFamily::kRGBA8),
                MakeFormat("RGBA8Snorm", EFormatClass::kSnorm, EFormatAspect::kColor, 1, 1, 4, 4, false, false, EPixelFormat::kRGBA8Snorm,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA8),
                MakeFormat("RGBA8Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 4, 4, false, false, EPixelFormat::kRGBA8Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kRGBA8),
                MakeFormat("RGBA8Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 4, 4, false, false, EPixelFormat::kRGBA8Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kRGBA8),
                MakeFormat("RGBA8UnormSrgb", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 4, true, false, EPixelFormat::kRGBA8Unorm,
                           EPixelFormat::kRGBA8UnormSrgb, EFormatFamily::kRGBA8),
                MakeFormat("R16Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 2, 1, false, false, EPixelFormat::kR16Float, EPixelFormat::kUnknown,
                           EFormatFamily::kR16),
                MakeFormat("R16Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 2, 1, false, false, EPixelFormat::kR16Unorm, EPixelFormat::kUnknown,
                           EFormatFamily::kR16),
                MakeFormat("R16Snorm", EFormatClass::kSnorm, EFormatAspect::kColor, 1, 1, 2, 1, false, false, EPixelFormat::kR16Snorm, EPixelFormat::kUnknown,
                           EFormatFamily::kR16),
                MakeFormat("R16Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 2, 1, false, false, EPixelFormat::kR16Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kR16),
                MakeFormat("R16Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 2, 1, false, false, EPixelFormat::kR16Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kR16),
                MakeFormat("RG16Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 4, 2, false, false, EPixelFormat::kRG16Float, EPixelFormat::kUnknown,
                           EFormatFamily::kRG16),
                MakeFormat("RG16Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 2, false, false, EPixelFormat::kRG16Unorm, EPixelFormat::kUnknown,
                           EFormatFamily::kRG16),
                MakeFormat("RG16Snorm", EFormatClass::kSnorm, EFormatAspect::kColor, 1, 1, 4, 2, false, false, EPixelFormat::kRG16Snorm, EPixelFormat::kUnknown,
                           EFormatFamily::kRG16),
                MakeFormat("RG16Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 4, 2, false, false, EPixelFormat::kRG16Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kRG16),
                MakeFormat("RG16Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 4, 2, false, false, EPixelFormat::kRG16Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kRG16),
                MakeFormat("RGBA16Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 8, 4, false, false, EPixelFormat::kRGBA16Float,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA16),
                MakeFormat("RGBA16Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 8, 4, false, false, EPixelFormat::kRGBA16Unorm,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA16),
                MakeFormat("RGBA16Snorm", EFormatClass::kSnorm, EFormatAspect::kColor, 1, 1, 8, 4, false, false, EPixelFormat::kRGBA16Snorm,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA16),
                MakeFormat("RGBA16Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 8, 4, false, false, EPixelFormat::kRGBA16Uint,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA16),
                MakeFormat("RGBA16Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 8, 4, false, false, EPixelFormat::kRGBA16Sint,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA16),
                MakeFormat("R32Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 4, 1, false, false, EPixelFormat::kR32Float, EPixelFormat::kUnknown,
                           EFormatFamily::kR32),
                MakeFormat("R32Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 4, 1, false, false, EPixelFormat::kR32Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kR32),
                MakeFormat("R32Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 4, 1, false, false, EPixelFormat::kR32Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kR32),
                MakeFormat("RG32Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 8, 2, false, false, EPixelFormat::kRG32Float, EPixelFormat::kUnknown,
                           EFormatFamily::kRG32),
                MakeFormat("RG32Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 8, 2, false, false, EPixelFormat::kRG32Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kRG32),
                MakeFormat("RG32Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 8, 2, false, false, EPixelFormat::kRG32Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kRG32),
                MakeFormat("RGB32Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 12, 3, false, false, EPixelFormat::kRGB32Float,
                           EPixelFormat::kUnknown, EFormatFamily::kRGB32),
                MakeFormat("RGB32Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 12, 3, false, false, EPixelFormat::kRGB32Uint, EPixelFormat::kUnknown,
                           EFormatFamily::kRGB32),
                MakeFormat("RGB32Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 12, 3, false, false, EPixelFormat::kRGB32Sint, EPixelFormat::kUnknown,
                           EFormatFamily::kRGB32),
                MakeFormat("RGBA32Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 16, 4, false, false, EPixelFormat::kRGBA32Float,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA32),
                MakeFormat("RGBA32Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 16, 4, false, false, EPixelFormat::kRGBA32Uint,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA32),
                MakeFormat("RGBA32Sint", EFormatClass::kSint, EFormatAspect::kColor, 1, 1, 16, 4, false, false, EPixelFormat::kRGBA32Sint,
                           EPixelFormat::kUnknown, EFormatFamily::kRGBA32),
                MakeFormat("BGRA8Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 4, false, false, EPixelFormat::kBGRA8Unorm,
                           EPixelFormat::kBGRA8UnormSrgb, EFormatFamily::kBGRA8),
                MakeFormat("BGRA8UnormSrgb", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 4, true, false, EPixelFormat::kBGRA8Unorm,
                           EPixelFormat::kBGRA8UnormSrgb, EFormatFamily::kBGRA8),
                MakeFormat("BGRX8Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 3, false, false, EPixelFormat::kBGRX8Unorm,
                           EPixelFormat::kBGRX8UnormSrgb, EFormatFamily::kBGRX8),
                MakeFormat("BGRX8UnormSrgb", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 3, true, false, EPixelFormat::kBGRX8Unorm,
                           EPixelFormat::kBGRX8UnormSrgb, EFormatFamily::kBGRX8),
                MakeFormat("RGB10A2Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 4, 4, false, false, EPixelFormat::kRGB10A2Unorm,
                           EPixelFormat::kUnknown, EFormatFamily::kRGB10A2),
                MakeFormat("RGB10A2Uint", EFormatClass::kUint, EFormatAspect::kColor, 1, 1, 4, 4, false, false, EPixelFormat::kRGB10A2Uint,
                           EPixelFormat::kUnknown, EFormatFamily::kRGB10A2),
                MakeFormat("R11G11B10Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 4, 3, false, false, EPixelFormat::kR11G11B10Float,
                           EPixelFormat::kUnknown, EFormatFamily::kR11G11B10, EFormatComponentKind::kUfloat),
                MakeFormat("RGB9E5Float", EFormatClass::kFloat, EFormatAspect::kColor, 1, 1, 4, 3, false, false, EPixelFormat::kRGB9E5Float,
                           EPixelFormat::kUnknown, EFormatFamily::kRGB9E5, EFormatComponentKind::kUfloat),
                MakeFormat("A8Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 1, 1, false, false, EPixelFormat::kA8Unorm, EPixelFormat::kUnknown,
                           EFormatFamily::kA8),
                MakeFormat("B5G6R5Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 2, 3, false, false, EPixelFormat::kB5G6R5Unorm,
                           EPixelFormat::kUnknown, EFormatFamily::kB5G6R5),
                MakeFormat("B5G5R5A1Unorm", EFormatClass::kUnorm, EFormatAspect::kColor, 1, 1, 2, 4, false, false, EPixelFormat::kB5G5R5A1Unorm,
                           EPixelFormat::kUnknown, EFormatFamily::kB5G5R5A1),
                MakeFormat("D16Unorm", EFormatClass::kDepth, EFormatAspect::kDepth, 1, 1, 2, 1, false, false, EPixelFormat::kD16Unorm, EPixelFormat::kUnknown,
                           EFormatFamily::kD16Unorm, EFormatComponentKind::kUnorm),
                MakeFormat("D24UnormS8Uint", EFormatClass::kDepthStencil, EFormatAspect::kDepth | EFormatAspect::kStencil, 1, 1, 4, 2, false, false,
                           EPixelFormat::kD24UnormS8Uint, EPixelFormat::kUnknown, EFormatFamily::kD24UnormS8Uint),
                MakeFormat("D32Float", EFormatClass::kDepth, EFormatAspect::kDepth, 1, 1, 4, 1, false, false, EPixelFormat::kD32Float, EPixelFormat::kUnknown,
                           EFormatFamily::kD32Float, EFormatComponentKind::kFloat),
                MakeFormat("D32FloatS8Uint", EFormatClass::kDepthStencil, EFormatAspect::kDepth | EFormatAspect::kStencil, 1, 1, 8, 2, false, false,
                           EPixelFormat::kD32FloatS8Uint, EPixelFormat::kUnknown, EFormatFamily::kD32FloatS8Uint),
                MakeFormat("BC1Unorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 8, 4, false, true, EPixelFormat::kBC1Unorm,
                           EPixelFormat::kBC1UnormSrgb, EFormatFamily::kBC1, EFormatComponentKind::kUnorm),
                MakeFormat("BC1UnormSrgb", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 8, 4, true, true, EPixelFormat::kBC1Unorm,
                           EPixelFormat::kBC1UnormSrgb, EFormatFamily::kBC1, EFormatComponentKind::kUnorm),
                MakeFormat("BC2Unorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 4, false, true, EPixelFormat::kBC2Unorm,
                           EPixelFormat::kBC2UnormSrgb, EFormatFamily::kBC2, EFormatComponentKind::kUnorm),
                MakeFormat("BC2UnormSrgb", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 4, true, true, EPixelFormat::kBC2Unorm,
                           EPixelFormat::kBC2UnormSrgb, EFormatFamily::kBC2, EFormatComponentKind::kUnorm),
                MakeFormat("BC3Unorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 4, false, true, EPixelFormat::kBC3Unorm,
                           EPixelFormat::kBC3UnormSrgb, EFormatFamily::kBC3, EFormatComponentKind::kUnorm),
                MakeFormat("BC3UnormSrgb", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 4, true, true, EPixelFormat::kBC3Unorm,
                           EPixelFormat::kBC3UnormSrgb, EFormatFamily::kBC3, EFormatComponentKind::kUnorm),
                MakeFormat("BC4Unorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 8, 1, false, true, EPixelFormat::kBC4Unorm,
                           EPixelFormat::kUnknown, EFormatFamily::kBC4, EFormatComponentKind::kUnorm),
                MakeFormat("BC4Snorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 8, 1, false, true, EPixelFormat::kBC4Snorm,
                           EPixelFormat::kUnknown, EFormatFamily::kBC4, EFormatComponentKind::kSnorm),
                MakeFormat("BC5Unorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 2, false, true, EPixelFormat::kBC5Unorm,
                           EPixelFormat::kUnknown, EFormatFamily::kBC5, EFormatComponentKind::kUnorm),
                MakeFormat("BC5Snorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 2, false, true, EPixelFormat::kBC5Snorm,
                           EPixelFormat::kUnknown, EFormatFamily::kBC5, EFormatComponentKind::kSnorm),
                MakeFormat("BC6HUfloat", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 3, false, true, EPixelFormat::kBC6HUfloat,
                           EPixelFormat::kUnknown, EFormatFamily::kBC6H, EFormatComponentKind::kUfloat),
                MakeFormat("BC6HSfloat", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 3, false, true, EPixelFormat::kBC6HSfloat,
                           EPixelFormat::kUnknown, EFormatFamily::kBC6H, EFormatComponentKind::kFloat),
                MakeFormat("BC7Unorm", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 4, false, true, EPixelFormat::kBC7Unorm,
                           EPixelFormat::kBC7UnormSrgb, EFormatFamily::kBC7, EFormatComponentKind::kUnorm),
                MakeFormat("BC7UnormSrgb", EFormatClass::kCompressed, EFormatAspect::kColor, 4, 4, 16, 4, true, true, EPixelFormat::kBC7Unorm,
                           EPixelFormat::kBC7UnormSrgb, EFormatFamily::kBC7, EFormatComponentKind::kUnorm),
        });
        static_assert(kFormatInfos.size() == static_cast<std::size_t>(EPixelFormat::kCount));

        bool CheckedMultiply(std::uint64_t lhs, std::uint64_t rhs, std::uint64_t &result)
        {
            if (rhs != 0 && lhs > std::numeric_limits<std::uint64_t>::max() / rhs) return false;
            result = lhs * rhs;
            return true;
        }
    }// namespace

    const FormatInfo &GetFormatInfo(EPixelFormat format)
    {
        const auto index = static_cast<std::size_t>(format);
        return kFormatInfos[index < kFormatInfos.size() ? index : 0];
    }

    const char *GetFormatStatusName(EFormatStatus status)
    {
        switch (status)
        {
            case EFormatStatus::kSuccess:
                return "Success";
            case EFormatStatus::kInvalidFormat:
                return "InvalidFormat";
            case EFormatStatus::kUnsupported:
                return "Unsupported";
            case EFormatStatus::kIncompatibleView:
                return "IncompatibleView";
            case EFormatStatus::kInvalidArgument:
                return "InvalidArgument";
            case EFormatStatus::kOverflow:
                return "Overflow";
            case EFormatStatus::kDeviceError:
                return "DeviceError";
        }
        return "InvalidStatus";
    }

    bool AreViewFormatsCompatible(EPixelFormat resource_format, EPixelFormat view_format, EFormatAspect aspect, bool mutable_format)
    {
        const auto &resource_info = GetFormatInfo(resource_format);
        const auto &view_info = GetFormatInfo(view_format);
        if (resource_info._bytes_per_block == 0 || view_info._bytes_per_block == 0 || aspect == EFormatAspect::kNone) return false;
        if (!HasAllFlags(resource_info._aspects, aspect) || !HasAllFlags(view_info._aspects, aspect)) return false;
        if (resource_format == view_format) return true;
        // Reinterpretation is deliberately limited to the explicit linear/sRGB pair, never arbitrary same-size formats.
        return mutable_format && aspect == EFormatAspect::kColor && resource_info._format_family == view_info._format_family &&
               resource_info._linear_pair == view_info._linear_pair && resource_info._is_srgb != view_info._is_srgb;
    }

    EFormatStatus CalculateFormatFootprint(EPixelFormat format, std::uint64_t width, std::uint64_t height, std::uint64_t depth, FormatFootprint &footprint)
    {
        footprint = {};
        const auto &info = GetFormatInfo(format);
        if (info._bytes_per_block == 0) return EFormatStatus::kInvalidFormat;
        if (width == 0 || height == 0 || depth == 0) return EFormatStatus::kInvalidArgument;
        const auto blocks_x = width / info._block_width + (width % info._block_width != 0);
        const auto blocks_y = height / info._block_height + (height % info._block_height != 0);
        const auto blocks_z = depth / info._block_depth + (depth % info._block_depth != 0);
        FormatFootprint result;
        if (!CheckedMultiply(blocks_x, info._bytes_per_block, result._row_pitch) || !CheckedMultiply(result._row_pitch, blocks_y, result._slice_pitch) ||
            !CheckedMultiply(result._slice_pitch, blocks_z, result._total_bytes))
            return EFormatStatus::kOverflow;
        footprint = result;
        return EFormatStatus::kSuccess;
    }
}// namespace Ailu::RHI
