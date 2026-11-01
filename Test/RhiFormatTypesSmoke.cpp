#include "RHI/Types/Format.h"
#include <array>
#include <iostream>
#include <limits>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI format headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    std::uint32_t s_checks = 0;
    std::uint32_t s_failures = 0;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (condition) return;
        ++s_failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    void CheckMetadata()
    {
        std::uint32_t srgb_count = 0;
        for (std::uint16_t index = 1; index < static_cast<std::uint16_t>(EPixelFormat::kCount); ++index)
        {
            const auto format = static_cast<EPixelFormat>(index);
            const auto &info = GetFormatInfo(format);
            Check(info._name != nullptr && info._name[0] != '\0', "format name");
            Check(info._format_class != EFormatClass::kUnknown && info._format_family != EFormatFamily::kUnknown, "format classification");
            Check(info._component_kind != EFormatComponentKind::kUnknown, "explicit component interpretation");
            Check(info._bytes_per_block > 0 && info._channel_count >= 1 && info._channel_count <= 4, "format byte/channel metadata");
            Check(info._block_depth == 1, "current formats have one-texel block depth");
            Check(info._block_width == (info._is_compressed ? 4 : 1) && info._block_height == (info._is_compressed ? 4 : 1), "block extent");
            Check(info._aspects != EFormatAspect::kNone, "format aspects");
            Check(AreViewFormatsCompatible(format, format, info._aspects), "same-format view");
            Check(!AreViewFormatsCompatible(format, format, EFormatAspect::kNone), "empty aspect rejected");
            Check(!AreViewFormatsCompatible(format, format, static_cast<EFormatAspect>(128)), "unknown aspect rejected");
            const auto &linear_info = GetFormatInfo(info._linear_pair);
            Check(linear_info._format_family == info._format_family && !linear_info._is_srgb, "linear pair metadata");
            if (!info._is_srgb) Check(info._linear_pair == format, "linear format pairs with itself");
            if (info._is_srgb)
            {
                ++srgb_count;
                Check(info._srgb_pair == format && linear_info._srgb_pair == format, "reciprocal sRGB pair");
                Check(!AreViewFormatsCompatible(info._linear_pair, format, EFormatAspect::kColor), "linear to sRGB requires mutable permission");
                Check(!AreViewFormatsCompatible(format, info._linear_pair, EFormatAspect::kColor), "sRGB to linear requires mutable permission");
                Check(AreViewFormatsCompatible(info._linear_pair, format, EFormatAspect::kColor, true), "mutable linear to sRGB");
                Check(AreViewFormatsCompatible(format, info._linear_pair, EFormatAspect::kColor, true), "mutable sRGB to linear");
            }
        }
        Check(srgb_count == 7, "seven explicitly supported sRGB pairs");
        Check(GetFormatInfo(EPixelFormat::kR11G11B10Float)._channel_count == 3, "packed HDR has three channels");
        Check(GetFormatInfo(EPixelFormat::kRGB32Float)._bytes_per_block == 12, "RGB32 float has twelve bytes");
        Check(GetFormatInfo(EPixelFormat::kR11G11B10Float)._component_kind == EFormatComponentKind::kUfloat, "packed HDR has unsigned float components");
        Check(GetFormatInfo(EPixelFormat::kRGB9E5Float)._component_kind == EFormatComponentKind::kUfloat, "shared exponent HDR has unsigned components");
        Check(GetFormatInfo(EPixelFormat::kD16Unorm)._component_kind == EFormatComponentKind::kUnorm, "D16 depth is normalized");
        Check(GetFormatInfo(EPixelFormat::kD32Float)._component_kind == EFormatComponentKind::kFloat, "D32 depth is floating point");
        Check(GetFormatInfo(EPixelFormat::kD24UnormS8Uint)._component_kind == EFormatComponentKind::kDepthStencil, "mixed depth/stencil components");
        Check(!AreViewFormatsCompatible(EPixelFormat::kRGBA8Unorm, EPixelFormat::kRGBA8Uint, EFormatAspect::kColor, true), "typed reinterpretation rejected");
        Check(!AreViewFormatsCompatible(EPixelFormat::kRGBA8Unorm, EPixelFormat::kBGRA8Unorm, EFormatAspect::kColor, true), "different layout rejected");
        Check(!AreViewFormatsCompatible(EPixelFormat::kD32Float, EPixelFormat::kR32Float, EFormatAspect::kDepth, true), "public depth/color alias rejected");
        Check(AreViewFormatsCompatible(EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD24UnormS8Uint, EFormatAspect::kStencil), "stencil aspect");
        Check(!AreViewFormatsCompatible(EPixelFormat::kD32Float, EPixelFormat::kD32Float, EFormatAspect::kStencil), "depth-only rejects stencil");
        std::cout << "FMT-03 metadata/sRGB/aspects complete\n";
    }

    void CheckBlockFootprints()
    {
        constexpr std::array kFormats = {EPixelFormat::kBC1Unorm, EPixelFormat::kBC1UnormSrgb, EPixelFormat::kBC2Unorm,   EPixelFormat::kBC2UnormSrgb,
                                         EPixelFormat::kBC3Unorm, EPixelFormat::kBC3UnormSrgb, EPixelFormat::kBC4Unorm,   EPixelFormat::kBC4Snorm,
                                         EPixelFormat::kBC5Unorm, EPixelFormat::kBC5Snorm,     EPixelFormat::kBC6HUfloat, EPixelFormat::kBC6HSfloat,
                                         EPixelFormat::kBC7Unorm, EPixelFormat::kBC7UnormSrgb};
        constexpr std::array<std::uint64_t, 14> kBlockBytes = {8, 8, 16, 16, 16, 16, 8, 8, 16, 16, 16, 16, 16, 16};
        constexpr std::array kComponentKinds = {EFormatComponentKind::kUnorm, EFormatComponentKind::kUnorm,  EFormatComponentKind::kUnorm,
                                                EFormatComponentKind::kUnorm, EFormatComponentKind::kUnorm,  EFormatComponentKind::kUnorm,
                                                EFormatComponentKind::kUnorm, EFormatComponentKind::kSnorm,  EFormatComponentKind::kUnorm,
                                                EFormatComponentKind::kSnorm, EFormatComponentKind::kUfloat, EFormatComponentKind::kFloat,
                                                EFormatComponentKind::kUnorm, EFormatComponentKind::kUnorm};
        constexpr std::array<std::uint64_t, 5> kExtents = {1, 3, 4, 5, 7};
        constexpr std::array<std::uint64_t, 5> kExpectedBlocks = {1, 1, 1, 2, 2};
        for (std::size_t format_index = 0; format_index < kFormats.size(); ++format_index)
        {
            Check(GetFormatInfo(kFormats[format_index])._component_kind == kComponentKinds[format_index], "compressed component kind and signedness");
            for (std::size_t width_index = 0; width_index < kExtents.size(); ++width_index)
            {
                for (std::size_t height_index = 0; height_index < kExtents.size(); ++height_index)
                {
                    FormatFootprint footprint;
                    const auto status = CalculateFormatFootprint(kFormats[format_index], kExtents[width_index], kExtents[height_index], 3, footprint);
                    const auto expected_row = kExpectedBlocks[width_index] * kBlockBytes[format_index];
                    const auto expected_slice = expected_row * kExpectedBlocks[height_index];
                    Check(status == EFormatStatus::kSuccess, "compressed footprint status");
                    Check(footprint._row_pitch == expected_row && footprint._slice_pitch == expected_slice && footprint._total_bytes == expected_slice * 3,
                          "compressed odd extent, row, slice and depth");
                }
            }
            // A 7x5 chain has 2x2, 1x1, 1x1 blocks at its three mips.
            std::uint64_t chain_bytes = 0;
            for (const auto &extent: std::array<std::array<std::uint64_t, 2>, 3>{{{7, 5}, {3, 2}, {1, 1}}})
            {
                FormatFootprint footprint;
                Check(CalculateFormatFootprint(kFormats[format_index], extent[0], extent[1], 1, footprint) == EFormatStatus::kSuccess, "mip footprint status");
                chain_bytes += footprint._total_bytes;
            }
            Check(chain_bytes == 6 * kBlockBytes[format_index], "compressed mip chain includes full tail blocks");
        }
        FormatFootprint footprint;
        Check(CalculateFormatFootprint(EPixelFormat::kRGB32Float, 3, 5, 7, footprint) == EFormatStatus::kSuccess && footprint._row_pitch == 36 &&
                      footprint._slice_pitch == 180 && footprint._total_bytes == 1260,
              "uncompressed RGB footprint");
        Check(CalculateFormatFootprint(EPixelFormat::kD24UnormS8Uint, 3, 5, 1, footprint) == EFormatStatus::kSuccess && footprint._total_bytes == 60,
              "D24S8 packed footprint");
        Check(CalculateFormatFootprint(EPixelFormat::kD32FloatS8Uint, 3, 5, 1, footprint) == EFormatStatus::kSuccess && footprint._total_bytes == 120,
              "D32S8 padded footprint");
        std::cout << "FMT-02 compressed and packed footprints complete\n";
    }

    void CheckInvalidInputs()
    {
        constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
        FormatFootprint footprint{1, 1, 1};
        Check(CalculateFormatFootprint(EPixelFormat::kUnknown, 1, 1, 1, footprint) == EFormatStatus::kInvalidFormat, "unknown rejected");
        Check(footprint._row_pitch == 0 && footprint._slice_pitch == 0 && footprint._total_bytes == 0, "error clears output");
        for (const auto format: {EPixelFormat::kCount, static_cast<EPixelFormat>(65535)})
        {
            Check(GetFormatInfo(format)._bytes_per_block == 0, "out of range metadata is unknown");
            Check(CalculateFormatFootprint(format, 1, 1, 1, footprint) == EFormatStatus::kInvalidFormat, "out of range footprint rejected");
            Check(!AreViewFormatsCompatible(format, format, EFormatAspect::kColor, true), "out of range views rejected");
        }
        Check(CalculateFormatFootprint(EPixelFormat::kRGBA8Unorm, 0, 1, 1, footprint) == EFormatStatus::kInvalidArgument, "zero width rejected");
        Check(CalculateFormatFootprint(EPixelFormat::kRGBA8Unorm, 1, 0, 1, footprint) == EFormatStatus::kInvalidArgument, "zero height rejected");
        Check(CalculateFormatFootprint(EPixelFormat::kRGBA8Unorm, 1, 1, 0, footprint) == EFormatStatus::kInvalidArgument, "zero depth rejected");
        Check(CalculateFormatFootprint(EPixelFormat::kRGBA32Float, kMax, 1, 1, footprint) == EFormatStatus::kOverflow, "row overflow rejected");
        Check(CalculateFormatFootprint(EPixelFormat::kR8Unorm, kMax, 2, 1, footprint) == EFormatStatus::kOverflow, "slice overflow rejected");
        Check(CalculateFormatFootprint(EPixelFormat::kR8Unorm, kMax, 1, 2, footprint) == EFormatStatus::kOverflow, "volume overflow rejected");
        Check(CalculateFormatFootprint(EPixelFormat::kBC1Unorm, kMax, 1, 1, footprint) == EFormatStatus::kOverflow, "compressed round-up overflow rejected");
        Check(CalculateFormatFootprint(EPixelFormat::kR8Unorm, kMax, 1, 1, footprint) == EFormatStatus::kSuccess && footprint._total_bytes == kMax,
              "maximum representable byte count");
        FormatCapabilities capabilities;
        Check(!capabilities._sampled && !capabilities._shader_load && !capabilities._copy_src && capabilities._msaa_sample_counts == 0,
              "unqueried capabilities never claim support");
        std::cout << "FMT-05 invalid/overflow cases complete\n";
    }

    void CheckFlags()
    {
        constexpr auto kUsage = ETextureUsage::kSampled | ETextureUsage::kCopyDestination;
        static_assert(HasAllFlags(kUsage, ETextureUsage::kSampled));
        static_assert(!HasAnyFlags(kUsage, ETextureUsage::kStorage));
        auto usage = EBufferUsage::kVertex;
        usage |= EBufferUsage::kCopySource;
        usage ^= EBufferUsage::kVertex;
        usage &= ~EBufferUsage::kUniform;
        Check(usage == EBufferUsage::kCopySource, "opt-in enum flag operators");
    }
}// namespace

int main()
{
    CheckMetadata();
    CheckBlockFootprints();
    CheckInvalidInputs();
    CheckFlags();
    std::cout << "RhiFormatTypesSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
