#pragma once

#include "Framework/Platform/Api.h"
#include "RHI/Types/CoreTypes.h"
#include <cstdint>

namespace Ailu::RHI
{
    // Logical identities only; these values are neither a native API enum nor a serialized asset representation.
    enum class EPixelFormat : std::uint16_t
    {
        kUnknown,
        kR8Unorm,
        kR8Snorm,
        kR8Uint,
        kR8Sint,
        kRG8Unorm,
        kRG8Snorm,
        kRG8Uint,
        kRG8Sint,
        kRGBA8Unorm,
        kRGBA8Snorm,
        kRGBA8Uint,
        kRGBA8Sint,
        kRGBA8UnormSrgb,
        kR16Float,
        kR16Unorm,
        kR16Snorm,
        kR16Uint,
        kR16Sint,
        kRG16Float,
        kRG16Unorm,
        kRG16Snorm,
        kRG16Uint,
        kRG16Sint,
        kRGBA16Float,
        kRGBA16Unorm,
        kRGBA16Snorm,
        kRGBA16Uint,
        kRGBA16Sint,
        kR32Float,
        kR32Uint,
        kR32Sint,
        kRG32Float,
        kRG32Uint,
        kRG32Sint,
        kRGB32Float,
        kRGB32Uint,
        kRGB32Sint,
        kRGBA32Float,
        kRGBA32Uint,
        kRGBA32Sint,
        kBGRA8Unorm,
        kBGRA8UnormSrgb,
        kBGRX8Unorm,
        kBGRX8UnormSrgb,
        kRGB10A2Unorm,
        kRGB10A2Uint,
        kR11G11B10Float,
        kRGB9E5Float,
        kA8Unorm,
        kB5G6R5Unorm,
        kB5G5R5A1Unorm,
        kD16Unorm,
        kD24UnormS8Uint,
        kD32Float,
        kD32FloatS8Uint,
        kBC1Unorm,
        kBC1UnormSrgb,
        kBC2Unorm,
        kBC2UnormSrgb,
        kBC3Unorm,
        kBC3UnormSrgb,
        kBC4Unorm,
        kBC4Snorm,
        kBC5Unorm,
        kBC5Snorm,
        kBC6HUfloat,
        kBC6HSfloat,
        kBC7Unorm,
        kBC7UnormSrgb,
        kCount
    };

    enum class EFormatAspect : std::uint8_t
    {
        kNone = 0,
        kColor = 1 << 0,
        kDepth = 1 << 1,
        kStencil = 1 << 2
    };
    template<>
    inline constexpr bool kEnableEnumFlags<EFormatAspect> = true;

    enum class EFormatClass : std::uint8_t
    {
        kUnknown,
        kUnorm,
        kSnorm,
        kUint,
        kSint,
        kFloat,
        kDepth,
        kDepthStencil,
        kCompressed
    };
    enum class EFormatFamily : std::uint8_t
    {
        kUnknown,
        kR8,
        kRG8,
        kRGBA8,
        kR16,
        kRG16,
        kRGBA16,
        kR32,
        kRG32,
        kRGB32,
        kRGBA32,
        kBGRA8,
        kBGRX8,
        kRGB10A2,
        kR11G11B10,
        kRGB9E5,
        kA8,
        kB5G6R5,
        kB5G5R5A1,
        kD16Unorm,
        kD24UnormS8Uint,
        kD32Float,
        kD32FloatS8Uint,
        kBC1,
        kBC2,
        kBC3,
        kBC4,
        kBC5,
        kBC6H,
        kBC7,
    };

    enum class EFormatComponentKind : std::uint8_t
    {
        kUnknown,
        kUnorm,
        kSnorm,
        kUint,
        kSint,
        kFloat,
        kUfloat,
        kDepthStencil
    };

    enum class EFormatViewKind : std::uint8_t
    {
        kShaderResource,
        kRenderTarget,
        kDepthStencil,
        kStorage
    };
    enum class EFormatStatus : std::uint8_t
    {
        kSuccess,
        kInvalidFormat,
        kUnsupported,
        kIncompatibleView,
        kInvalidArgument,
        kOverflow,
        kDeviceError
    };

    struct FormatInfo
    {
        const char *_name = "Unknown";
        EFormatClass _format_class = EFormatClass::kUnknown;
        EFormatAspect _aspects = EFormatAspect::kNone;
        std::uint8_t _block_width = 1;
        std::uint8_t _block_height = 1;
        std::uint8_t _block_depth = 1;
        std::uint8_t _bytes_per_block = 0;
        std::uint8_t _channel_count = 0;
        bool _is_srgb = false;
        bool _is_compressed = false;
        EPixelFormat _linear_pair = EPixelFormat::kUnknown;
        EPixelFormat _srgb_pair = EPixelFormat::kUnknown;
        EFormatFamily _format_family = EFormatFamily::kUnknown;
        EFormatComponentKind _component_kind = EFormatComponentKind::kUnknown;
    };

    // Device facts only. A false bit also covers an unsupported dimension/aspect in the query.
    struct FormatCapabilities
    {
        bool _sampled = false;
        bool _shader_load = false;
        bool _filterable = false;
        bool _storage_read = false;
        bool _storage_write = false;
        bool _color_attachment = false;
        bool _blendable = false;
        bool _depth_attachment = false;
        bool _copy_src = false;
        bool _copy_dst = false;
        bool _typed_buffer = false;
        bool _texture_1d = false;
        bool _texture_2d = false;
        bool _texture_3d = false;
        bool _texture_cube = false;
        // OR of supported power-of-two sample counts: 1 | 2 | 4 | 8 | 16 | 32.
        std::uint32_t _msaa_sample_counts = 0;
    };

    struct FormatFootprint
    {
        std::uint64_t _row_pitch = 0;
        std::uint64_t _slice_pitch = 0;
        std::uint64_t _total_bytes = 0;
    };

    AILU_API const FormatInfo &GetFormatInfo(EPixelFormat format);
    AILU_API const char *GetFormatStatusName(EFormatStatus status);
    AILU_API bool AreViewFormatsCompatible(EPixelFormat resource_format, EPixelFormat view_format, EFormatAspect aspect, bool mutable_format = false);
    // Tightly packed logical bytes, without backend row alignment. Zero extents and overflow are rejected.
    AILU_API EFormatStatus CalculateFormatFootprint(EPixelFormat format, std::uint64_t width, std::uint64_t height, std::uint64_t depth,
                                                    FormatFootprint &footprint);
}// namespace Ailu::RHI
