#include "Render/FrameDebugger/CapturedTextureImage.h"
#include "Render/RenderGraph/DebugTexturePreviewTypes.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <type_traits>

using namespace Ailu;
using namespace Ailu::Render::FrameDebugger;
using RHI::EPixelFormat;

namespace
{
    u32 s_check_count = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_check_count;
        if (!condition) throw std::runtime_error(message);
    }

    bool Near(f32 left, f32 right, f32 tolerance = 0.00001f) { return std::abs(left - right) <= tolerance; }

    Ref<const CapturedTexturePixels> Convert(EPixelFormat format, const void *data, u64 size, u32 width, u32 height, u32 row_pitch,
        u32 max_width = 0u, u32 max_height = 0u)
    {
        Ref<const CapturedTexturePixels> pixels;
        String error;
        CapturedTextureRawImage source{format, static_cast<const u8 *>(data), size, width, height, row_pitch};
        Require(CapturedTextureImage::Convert(source, max_width, max_height, pixels, error), "Known raw image conversion failed");
        Require(error.empty() && pixels != nullptr, "Successful conversion retained an error or no owned result");
        return pixels;
    }

    void CheckColorAndRows()
    {
        // Independent frame/slice/mip encoding: each source is owned by this fixture and intentionally reused after capture.
        Vector<u8> source(40u, 0xffu);
        for (u32 frame : {7u, 23u})
            for (u32 mip : {0u, 2u})
                for (u32 slice : {0u, 3u})
                {
                    for (u32 y = 0u; y < 2u; ++y)
                        for (u32 x = 0u; x < 4u; ++x)
                        {
                            const size_t offset = y * 20u + x * 4u;
                            source[offset] = static_cast<u8>(frame);
                            source[offset + 1u] = static_cast<u8>(mip * 31u);
                            source[offset + 2u] = static_cast<u8>(slice * 41u + x + y * 4u);
                            source[offset + 3u] = 127u;
                        }
                    const auto pixels = Convert(EPixelFormat::kRGBA8Unorm, source.data(), 36u, 4u, 2u, 20u);
                    for (u32 pixel = 0u; pixel < 8u; ++pixel)
                    {
                        Require(Near(pixels->_rgba[pixel * 4u], frame / 255.0f), "Frame-coded channel changed or read padded rows");
                        Require(Near(pixels->_rgba[pixel * 4u + 1u], mip * 31u / 255.0f), "Mip-coded channel changed");
                        Require(Near(pixels->_rgba[pixel * 4u + 2u], (slice * 41u + pixel) / 255.0f), "Slice/pixel-coded channel changed");
                        Require(Near(pixels->_rgba[pixel * 4u + 3u], 127.0f / 255.0f), "Alpha changed");
                    }
                    std::fill(source.begin(), source.end(), 0u);
                    Require(Near(pixels->_rgba[0], frame / 255.0f), "Captured pixels alias reused source storage");
                }

        const std::array<u8, 4> bgra{64u, 32u, 255u, 128u};
        auto pixels = Convert(EPixelFormat::kBGRA8Unorm, bgra.data(), bgra.size(), 1u, 1u, 4u);
        Require(pixels->_rgba[0] == 1.0f && Near(pixels->_rgba[1], 32.0f / 255.0f) && Near(pixels->_rgba[2], 64.0f / 255.0f),
            "BGRA swizzle is incorrect");
        pixels = Convert(EPixelFormat::kBGRX8Unorm, bgra.data(), bgra.size(), 1u, 1u, 4u);
        Require(pixels->_rgba[3] == 1.0f, "BGRX unused component became alpha");
        const std::array<u8, 4> srgb{128u, 255u, 0u, 128u};
        pixels = Convert(EPixelFormat::kRGBA8UnormSrgb, srgb.data(), srgb.size(), 1u, 1u, 4u);
        Require(Near(pixels->_rgba[0], 0.2158605f) && pixels->_rgba[1] == 1.0f && pixels->_rgba[2] == 0.0f,
            "sRGB did not decode into the stored linear representation");
        Require(Near(pixels->_rgba[3], 128.0f / 255.0f), "sRGB alpha was gamma decoded");
    }

    void CheckHdrAndDepth()
    {
        const std::array<f32, 4> hdr{32.0f, -2.0f, 0.25f, 0.5f};
        auto pixels = Convert(EPixelFormat::kRGBA32Float, hdr.data(), sizeof(hdr), 1u, 1u, 16u);
        Require(std::equal(hdr.begin(), hdr.end(), pixels->_rgba.begin()), "Float HDR was clipped or tone mapped");
        const std::array<u16, 4> half{0x3c00u, 0xc000u, 0x3800u, 0x4000u};
        pixels = Convert(EPixelFormat::kRGBA16Float, half.data(), sizeof(half), 1u, 1u, 8u);
        Require(pixels->_rgba == Vector<f32>{1.0f, -2.0f, 0.5f, 2.0f}, "Half float channels were interpreted incorrectly");
        const std::array<u16, 4> special_half{0x0001u, 0x8000u, 0x7c00u, 0x7e00u};
        pixels = Convert(EPixelFormat::kRGBA16Float, special_half.data(), sizeof(special_half), 1u, 1u, 8u);
        Require(Near(pixels->_rgba[0], 5.9604644775390625e-8f, 1.0e-12f), "Half subnormal is incorrect");
        Require(std::signbit(pixels->_rgba[1]) && std::isinf(pixels->_rgba[2]) && std::isnan(pixels->_rgba[3]),
            "Half diagnostic sign/Inf/NaN was lost");
        const std::array<u16, 2> rg_half{0x4000u, 0x3800u};
        pixels = Convert(EPixelFormat::kRG16Float, rg_half.data(), sizeof(rg_half), 1u, 1u, 4u);
        Require(pixels->_rgba == Vector<f32>{2.0f, 0.5f, 0.0f, 1.0f}, "RG half default channels are incorrect");
        const f32 depth = 0.375f;
        pixels = Convert(EPixelFormat::kD32Float, &depth, sizeof(depth), 1u, 1u, 4u);
        Require(pixels->_rgba == Vector<f32>{depth, depth, depth, 1.0f}, "D32 did not become grayscale linear depth");
        const u32 packed_depth = 0xabffffffu;
        pixels = Convert(EPixelFormat::kD24UnormS8Uint, &packed_depth, sizeof(packed_depth), 1u, 1u, 4u);
        Require(pixels->_rgba == Vector<f32>{1.0f, 1.0f, 1.0f, 1.0f}, "D24 included stencil bits in depth");
        const u16 depth16 = 32768u;
        pixels = Convert(EPixelFormat::kD16Unorm, &depth16, sizeof(depth16), 1u, 1u, 2u);
        Require(Near(pixels->_rgba[0], 32768.0f / 65535.0f) && pixels->_rgba[0] == pixels->_rgba[2], "D16 normalization is incorrect");
        const std::array<u32, 2> depth_stencil{std::bit_cast<u32>(depth), 0xffffffffu};
        pixels = Convert(EPixelFormat::kD32FloatS8Uint, depth_stencil.data(), sizeof(depth_stencil), 1u, 1u, 8u);
        Require(pixels->_rgba == Vector<f32>{depth, depth, depth, 1.0f}, "D32S8 included stencil/padding bytes");
    }

    template<typename T, size_t kCount>
    void CheckPixel(EPixelFormat format, const std::array<T, kCount> &encoded, const std::array<f32, 4> &expected)
    {
        const auto pixels = Convert(format, encoded.data(), sizeof(encoded), 1u, 1u, static_cast<u32>(sizeof(encoded)));
        for (u32 channel = 0u; channel < 4u; ++channel)
            Require(Near(pixels->_rgba[channel], expected[channel]), "Independent normalized/float channel oracle differs");
    }

    void CheckNormalizedFormats()
    {
        CheckPixel(EPixelFormat::kR8Unorm, std::array<u8, 1>{128u}, {128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1.0f});
        CheckPixel(EPixelFormat::kRG8Unorm, std::array<u8, 2>{64u, 255u}, {64.0f / 255.0f, 1.0f, 0.0f, 1.0f});
        CheckPixel(EPixelFormat::kR16Unorm, std::array<u16, 1>{32768u}, {32768.0f / 65535.0f, 32768.0f / 65535.0f, 32768.0f / 65535.0f, 1.0f});
        CheckPixel(EPixelFormat::kRG16Unorm, std::array<u16, 2>{32768u, 65535u}, {32768.0f / 65535.0f, 1.0f, 0.0f, 1.0f});
        CheckPixel(EPixelFormat::kRGBA16Unorm, std::array<u16, 4>{0u, 32768u, 65535u, 16384u},
            {0.0f, 32768.0f / 65535.0f, 1.0f, 16384.0f / 65535.0f});

        // Literal byte/word patterns exercise both negative endpoints; -128/-32768 must saturate to -1, not exceed the SNORM range.
        CheckPixel(EPixelFormat::kR8Snorm, std::array<u8, 1>{0x80u}, {-1.0f, -1.0f, -1.0f, 1.0f});
        CheckPixel(EPixelFormat::kRG8Snorm, std::array<u8, 2>{0x81u, 0x7fu}, {-1.0f, 1.0f, 0.0f, 1.0f});
        CheckPixel(EPixelFormat::kRGBA8Snorm, std::array<u8, 4>{0x80u, 0x81u, 0x7fu, 0x40u}, {-1.0f, -1.0f, 1.0f, 64.0f / 127.0f});
        CheckPixel(EPixelFormat::kR16Snorm, std::array<u16, 1>{0x8000u}, {-1.0f, -1.0f, -1.0f, 1.0f});
        CheckPixel(EPixelFormat::kRG16Snorm, std::array<u16, 2>{0x8001u, 0x7fffu}, {-1.0f, 1.0f, 0.0f, 1.0f});
        CheckPixel(EPixelFormat::kRGBA16Snorm, std::array<u16, 4>{0x8000u, 0x8001u, 0x7fffu, 0x4000u},
            {-1.0f, -1.0f, 1.0f, 16384.0f / 32767.0f});
        CheckPixel(EPixelFormat::kR16Float, std::array<u16, 1>{0xc000u}, {-2.0f, -2.0f, -2.0f, 1.0f});
        CheckPixel(EPixelFormat::kR32Float, std::array<f32, 1>{8.0f}, {8.0f, 8.0f, 8.0f, 1.0f});
        CheckPixel(EPixelFormat::kRG32Float, std::array<f32, 2>{-4.0f, 16.0f}, {-4.0f, 16.0f, 0.0f, 1.0f});
        CheckPixel(EPixelFormat::kRGB32Float, std::array<f32, 3>{-4.0f, 16.0f, 0.25f}, {-4.0f, 16.0f, 0.25f, 1.0f});
        CheckPixel(EPixelFormat::kBGRA8UnormSrgb, std::array<u8, 4>{0u, 255u, 128u, 64u},
            {0.2158605f, 1.0f, 0.0f, 64.0f / 255.0f});
        CheckPixel(EPixelFormat::kBGRX8UnormSrgb, std::array<u8, 4>{128u, 0u, 255u, 0u}, {1.0f, 0.0f, 0.2158605f, 1.0f});
    }

    void CheckPackedFormats()
    {
        // Encodings are independent constants, not round trips through an encoder shared with the production decoder.
        CheckPixel(EPixelFormat::kRGB10A2Unorm, std::array<u32, 1>{0x955003ffu}, {1.0f, 0.0f, 1.0f / 3.0f, 2.0f / 3.0f});
        CheckPixel(EPixelFormat::kRGB10A2Unorm, std::array<u32, 1>{0x6aaffc00u}, {0.0f, 1.0f, 2.0f / 3.0f, 1.0f / 3.0f});
        CheckPixel(EPixelFormat::kRGB10A2Unorm, std::array<u32, 1>{0xffffffffu}, {1.0f, 1.0f, 1.0f, 1.0f});
        CheckPixel(EPixelFormat::kRGB10A2Unorm, std::array<u32, 1>{0u}, {0.0f, 0.0f, 0.0f, 0.0f});
        CheckPixel(EPixelFormat::kR11G11B10Float, std::array<u32, 1>{0x801c03c0u}, {1.0f, 0.5f, 2.0f, 1.0f});
        CheckPixel(EPixelFormat::kR11G11B10Float, std::array<u32, 1>{0x08020040u}, {0.00006103515625f, 0.00006103515625f, 0.00006103515625f, 1.0f});
        CheckPixel(EPixelFormat::kR11G11B10Float, std::array<u32, 1>{0xf7fdffbfu}, {65024.0f, 65024.0f, 64512.0f, 1.0f});
        const u32 smallest_subnormal = 0x00400801u;
        auto pixels = Convert(EPixelFormat::kR11G11B10Float, &smallest_subnormal, sizeof(u32), 1u, 1u, 4u);
        Require(pixels->_rgba == Vector<f32>{0.00000095367431640625f, 0.00000095367431640625f, 0.0000019073486328125f, 1.0f},
            "R11/G11/B10 smallest subnormal exponent or mantissa differs");
        const u32 largest_subnormal = 0x07c1f83fu;
        pixels = Convert(EPixelFormat::kR11G11B10Float, &largest_subnormal, sizeof(u32), 1u, 1u, 4u);
        Require(pixels->_rgba == Vector<f32>{0.00006008148193359375f, 0.00006008148193359375f, 0.0000591278076171875f, 1.0f},
            "R11/G11/B10 largest subnormal was normalized incorrectly");
        const u32 infinity = 0xf83e07c0u;
        pixels = Convert(EPixelFormat::kR11G11B10Float, &infinity, sizeof(u32), 1u, 1u, 4u);
        Require(std::isinf(pixels->_rgba[0]) && std::isinf(pixels->_rgba[1]) && std::isinf(pixels->_rgba[2]) && pixels->_rgba[3] == 1.0f,
            "R11/G11/B10 infinity was clipped or consumed as alpha");
        const u32 nan = 0xf87f07c1u;
        pixels = Convert(EPixelFormat::kR11G11B10Float, &nan, sizeof(u32), 1u, 1u, 4u);
        Require(std::isnan(pixels->_rgba[0]) && std::isnan(pixels->_rgba[1]) && std::isnan(pixels->_rgba[2]), "Packed float NaNs were lost");
    }

    void CheckFormatCapabilitiesAndPadding()
    {
        const std::array supported{
            EPixelFormat::kR8Unorm, EPixelFormat::kR8Snorm, EPixelFormat::kRG8Unorm, EPixelFormat::kRG8Snorm,
            EPixelFormat::kRGBA8Unorm, EPixelFormat::kRGBA8Snorm, EPixelFormat::kRGBA8UnormSrgb,
            EPixelFormat::kBGRA8Unorm, EPixelFormat::kBGRA8UnormSrgb, EPixelFormat::kBGRX8Unorm, EPixelFormat::kBGRX8UnormSrgb,
            EPixelFormat::kR16Unorm, EPixelFormat::kR16Snorm, EPixelFormat::kR16Float,
            EPixelFormat::kRG16Unorm, EPixelFormat::kRG16Snorm, EPixelFormat::kRG16Float,
            EPixelFormat::kRGBA16Unorm, EPixelFormat::kRGBA16Snorm, EPixelFormat::kRGBA16Float,
            EPixelFormat::kR32Float, EPixelFormat::kRG32Float, EPixelFormat::kRGB32Float, EPixelFormat::kRGBA32Float,
            EPixelFormat::kR11G11B10Float, EPixelFormat::kRGB10A2Unorm};
        for (const auto format : supported)
            Require(Render::IsDebugTextureColorFormatSupported(format) && CapturedTextureImage::SupportsFormat(format),
                "Live/Captured advertised color capability differs");
        for (const auto format : {EPixelFormat::kUnknown, EPixelFormat::kA8Unorm, EPixelFormat::kRGB9E5Float,
            EPixelFormat::kB5G6R5Unorm, EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD32FloatS8Uint})
            Require(!Render::IsDebugTextureColorFormatSupported(format) && !CapturedTextureImage::SupportsFormat(format),
                "Unsupported actual transport format was advertised");
        Require(CapturedTextureImage::SupportsFormat(EPixelFormat::kD16Unorm) && CapturedTextureImage::SupportsFormat(EPixelFormat::kD32Float),
            "Single-plane depth capture capability regressed");

        // A packed image with nonzero row padding; bounded output must reserve RGBA32F bytes, not packed source bytes.
        Vector<u8> padded(3u * 272u, 0xa5u);
        for (u32 y = 0u; y < 3u; ++y)
            for (u32 x = 0u; x < 65u; ++x)
            {
                const u32 word = (y * 65u + x) | 0xc0000000u;
                std::memcpy(padded.data() + y * 272u + x * 4u, &word, sizeof(word));
            }
        const auto thumbnail = Convert(EPixelFormat::kRGB10A2Unorm, padded.data(), padded.size(), 65u, 3u, 272u, 5u, 2u);
        Require(thumbnail->_width == 5u && thumbnail->_height == 1u && thumbnail->_rgba.size() * sizeof(f32) == 80u,
            "Packed thumbnail actual RGBA32F allocation differs from dimensions");
        const std::array<u32, 5> expected_codes{71u, 84u, 97u, 110u, 123u};
        for (u32 pixel = 0u; pixel < expected_codes.size(); ++pixel)
            Require(Near(thumbnail->_rgba[pixel * 4u], expected_codes[pixel] / 1023.0f) && thumbnail->_rgba[pixel * 4u + 3u] == 1.0f,
                "Packed thumbnail sampled padding or wrong row/center");
        CapturedTextureByteEstimate estimate;
        String error;
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kRGB10A2Unorm, 65u, 3u, 5u, 2u, estimate, error) &&
            estimate._readback_bytes == 1536u && estimate._cpu_image_bytes == 80u && estimate._gpu_preview_bytes == 80u,
            "Packed readback alignment or actual thumbnail CPU/upload budget differs");
        Require(Render::kDebugTexturePreviewBudgetBytes == 64ull * 1024ull * 1024ull &&
            CapturedTextureImage::CalculateBytes(EPixelFormat::kR11G11B10Float, 2048u, 2048u, 0u, 0u, estimate, error) &&
            estimate._gpu_preview_bytes == Render::kDebugTexturePreviewBudgetBytes && estimate._readback_bytes == 16ull * 1024ull * 1024ull,
            "RGBA32F preview budget still counts packed source bytes");
    }

    void CheckThumbnailsAndEstimates()
    {
        Vector<u8> image(4u * 4u * 4u, 255u);
        for (u32 pixel = 0u; pixel < 16u; ++pixel) image[pixel * 4u] = static_cast<u8>(pixel);
        const auto thumbnail = Convert(EPixelFormat::kRGBA8Unorm, image.data(), image.size(), 4u, 4u, 16u, 2u, 2u);
        Require(thumbnail->_width == 2u && thumbnail->_height == 2u, "Thumbnail dimensions exceed the frozen bounds");
        const std::array<u8, 4> centers{5u, 7u, 13u, 15u};
        for (u32 pixel = 0u; pixel < centers.size(); ++pixel)
            Require(Near(thumbnail->_rgba[pixel * 4u], centers[pixel] / 255.0f), "Thumbnail did not sample selected source pixel centers");
        CapturedTextureByteEstimate estimate;
        String error;
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kRGBA8Unorm, 3u, 2u, 0u, 0u, estimate, error), "Known estimate failed");
        Require(estimate._readback_bytes == 512u && estimate._cpu_image_bytes == 96u && estimate._gpu_preview_bytes == 96u,
            "Readback alignment and independent logical image/upload estimates are incorrect");
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kRGBA32Float, 17u, 3u, 0u, 0u, estimate, error) &&
            estimate._readback_bytes == 1536u && estimate._cpu_image_bytes == 816u, "256-row/512-placement conservative estimate changed");
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kRGBA8Unorm, 4u, 4u, 32u, 32u, estimate, error) &&
            estimate._output_width == 4u && estimate._output_height == 4u, "Thumbnail unexpectedly upscaled source");
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kRGBA8Unorm, 8u, 4u, 2u, 0u, estimate, error) &&
            estimate._output_width == 2u && estimate._output_height == 1u, "Single-axis thumbnail bound changed aspect");
        for (u32 extent : {0u, 16385u, std::numeric_limits<u32>::max()})
            Require(!CapturedTextureImage::CalculateBytes(EPixelFormat::kRGBA32Float, extent, 1u, 0u, 0u, estimate, error) &&
                estimate._readback_bytes == 0u && !error.empty(), "Zero/oversized/overflow-prone dimensions accepted");
        Require(!CapturedTextureImage::CalculateBytes(EPixelFormat::kBC1Unorm, 0u, 4u, 0u, 0u, estimate, error), "Zero compressed extent accepted");
        Require(!CapturedTextureImage::CalculateBytes(EPixelFormat::kUnknown, 1u, 1u, 0u, 0u, estimate, error), "Unknown preview format accepted");
        Ref<const CapturedTexturePixels> pixels = thumbnail;
        CapturedTextureRawImage source{EPixelFormat::kRGBA8Unorm, image.data(), 15u, 4u, 4u, 16u};
        Require(!CapturedTextureImage::Convert(source, 0u, 0u, pixels, error) && !pixels, "Truncated source retained a stale successful result");
        source._data_size = image.size(); source._row_pitch = 3u;
        Require(!CapturedTextureImage::Convert(source, 0u, 0u, pixels, error), "Short row pitch accepted");
        source._row_pitch = 16u; source._data = nullptr;
        Require(!CapturedTextureImage::Convert(source, 0u, 0u, pixels, error), "Null readback storage accepted");
    }

    template<typename T>
    void CheckIntegerPixel(EPixelFormat format, const std::array<T, 4> &encoded, u32 count)
    {
        const u32 row_bytes = count * sizeof(T);
        const auto pixels = Convert(format, encoded.data(), row_bytes, 1u, 1u, row_bytes);
        CapturedTexturePixelValue pick;
        String error;
        Require(CapturedTextureImage::SupportsFormat(format) && Render::IsDebugTextureColorFormatSupported(format), "Integer capability differs");
        Require(CapturedTextureImage::PickPixel(*pixels, 0u, 0u, pick, error) && error.empty(), "Integer pick failed");
        Require(pick._component_count == count && pick._source_format == format && !pick._is_resampled, "Integer pick source metadata differs");
        Require(pick._kind == (std::is_signed_v<T> ? ECapturedTextureValueKind::kSint : ECapturedTextureValueKind::kUint), "Integer kind differs");
        for (u32 channel = 0u; channel < count; ++channel)
        {
            if constexpr (std::is_signed_v<T>) Require(pick._sint[channel] == static_cast<i32>(encoded[channel]), "Exact signed value was rounded");
            else Require(pick._uint[channel] == static_cast<u32>(encoded[channel]), "Exact unsigned value was rounded");
        }
        Require(pick._float == std::array<f64, 4>{}, "Integer pick mislabeled presentation floats as raw values");
        Require(pixels->_rgba.size() == 4u && pixels->_integer_rgba.size() == 4u, "Integer sidecar allocation differs");
        if (count < 4u) Require(pixels->_rgba[3] == 1.0f, "Absent integer alpha was range mapped");
        if (count == 1u) Require(pixels->_rgba[0] == pixels->_rgba[1] && pixels->_rgba[0] == pixels->_rgba[2], "Scalar integer is not grayscale");
        if (count == 2u) Require(pixels->_rgba[2] == 0.0f, "Absent integer blue was signed biased");
    }

    void CheckIntegersAndExactPicks()
    {
        const std::array<u8, 4> uint8{0u, 255u, 17u, 254u};
        const std::array<i8, 4> sint8{-128, 127, -1, 17};
        const std::array<u16, 4> uint16{0u, 65535u, 257u, 65534u};
        const std::array<i16, 4> sint16{-32768, 32767, -1, 257};
        const std::array<u32, 4> uint32{16777217u, 4294967295u, 2147483649u, 0u};
        const std::array<i32, 4> sint32{-16777217, 2147483647, -2147483647 - 1, 16777217};
        CheckIntegerPixel(EPixelFormat::kR8Uint, uint8, 1u); CheckIntegerPixel(EPixelFormat::kRG8Uint, uint8, 2u);
        CheckIntegerPixel(EPixelFormat::kRGBA8Uint, uint8, 4u); CheckIntegerPixel(EPixelFormat::kR8Sint, sint8, 1u);
        CheckIntegerPixel(EPixelFormat::kRG8Sint, sint8, 2u); CheckIntegerPixel(EPixelFormat::kRGBA8Sint, sint8, 4u);
        CheckIntegerPixel(EPixelFormat::kR16Uint, uint16, 1u); CheckIntegerPixel(EPixelFormat::kRG16Uint, uint16, 2u);
        CheckIntegerPixel(EPixelFormat::kRGBA16Uint, uint16, 4u); CheckIntegerPixel(EPixelFormat::kR16Sint, sint16, 1u);
        CheckIntegerPixel(EPixelFormat::kRG16Sint, sint16, 2u); CheckIntegerPixel(EPixelFormat::kRGBA16Sint, sint16, 4u);
        CheckIntegerPixel(EPixelFormat::kR32Uint, uint32, 1u); CheckIntegerPixel(EPixelFormat::kRG32Uint, uint32, 2u);
        CheckIntegerPixel(EPixelFormat::kRGB32Uint, uint32, 3u); CheckIntegerPixel(EPixelFormat::kRGBA32Uint, uint32, 4u);
        CheckIntegerPixel(EPixelFormat::kR32Sint, sint32, 1u); CheckIntegerPixel(EPixelFormat::kRG32Sint, sint32, 2u);
        CheckIntegerPixel(EPixelFormat::kRGB32Sint, sint32, 3u); CheckIntegerPixel(EPixelFormat::kRGBA32Sint, sint32, 4u);
        const u32 packed = 0x955003ffu;
        const auto packed_pixels = Convert(EPixelFormat::kRGB10A2Uint, &packed, sizeof(packed), 1u, 1u, 4u);
        CapturedTexturePixelValue pick;
        String error;
        Require(CapturedTextureImage::PickPixel(*packed_pixels, 0u, 0u, pick, error) &&
            pick._uint == std::array<u32, 4>{1023u, 0u, 341u, 2u}, "Packed integer RGB10/A2 precision differs");
        Require(Near(packed_pixels->_rgba[0], 1.0f) && Near(packed_pixels->_rgba[2], 1.0f / 3.0f) &&
            Near(packed_pixels->_rgba[3], 2.0f / 3.0f), "Packed integer display did not use separate alpha range");
        const auto endpoints = Convert(EPixelFormat::kRGBA8Sint, sint8.data(), sizeof(sint8), 1u, 1u, 4u);
        Require(endpoints->_rgba == Vector<f32>{0.0f, 1.0f, 127.0f / 255.0f, 145.0f / 255.0f}, "Signed integer display endpoint mapping differs");
        auto source = uint32;
        const auto pixels = Convert(EPixelFormat::kR32Uint, source.data(), sizeof(source), 4u, 1u, sizeof(source), 2u, 1u);
        source.fill(0u);
        Require(CapturedTextureImage::PickPixel(*pixels, 0u, 0u, pick, error) && pick._uint[0] == 4294967295u &&
            pick._source_x == 1u && pick._source_y == 0u && pick._is_resampled, "Resampled exact pick lost original coordinate/value ownership");
        Require(CapturedTextureImage::PickPixel(*pixels, 1u, 0u, pick, error) && pick._uint[0] == 0u && pick._source_x == 3u,
            "Integer thumbnail source center differs");
        Require(!CapturedTextureImage::PickPixel(*pixels, 2u, 0u, pick, error) && !error.empty() && pick._component_count == 0u,
            "Outside pick returned a stale value");
        auto malformed = *pixels;
        malformed._integer_rgba.clear();
        Require(!CapturedTextureImage::PickPixel(malformed, 0u, 0u, pick, error), "Integer pick reconstructed raw values from rounded display floats");
        Require(!MakeRef<CapturedTextureImageSlot>(CapturedTextureIdentity{})->Complete(MakeRef<CapturedTexturePixels>(malformed)),
            "Integer publication accepted a missing exact sidecar");
        CapturedTextureByteEstimate estimate;
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kRGBA32Uint, 4u, 4u, 2u, 2u, estimate, error) &&
            estimate._cpu_image_bytes == 128u && estimate._gpu_preview_bytes == 64u && estimate._readback_bytes == 1024u,
            "Integer CPU budget omitted exact sidecar or inflated GPU display payload");
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kR32Uint, 4u, 1u, 2u, 1u, estimate, error) &&
            estimate._cpu_image_bytes == pixels->_rgba.size() * sizeof(f32) + pixels->_integer_rgba.size() * sizeof(u32),
            "Integer budget does not match actual retained vectors");
    }

    template<size_t kCount>
    void CheckConstantBlock(EPixelFormat format, const std::array<u8, kCount> &block, const std::array<f32, 4> &expected)
    {
        const auto pixels = Convert(format, block.data(), block.size(), 4u, 4u, static_cast<u32>(block.size()));
        Require(CapturedTextureImage::SupportsFormat(format) && Render::IsDebugTextureColorFormatSupported(format), "BC capability differs");
        for (u32 pixel = 0u; pixel < 16u; ++pixel)
            for (u32 channel = 0u; channel < 4u; ++channel)
                Require(Near(pixels->_rgba[pixel * 4u + channel], expected[channel]), "Independent constant BC block oracle differs");
        CapturedTexturePixelValue pick;
        String error;
        Require(CapturedTextureImage::PickPixel(*pixels, 3u, 2u, pick, error) && pick._kind == ECapturedTextureValueKind::kFloat &&
            pick._source_format == format && pick._source_x == 3u && pick._source_y == 2u && !pick._is_resampled,
            "BC decoded pick identity/coordinate differs");
        Require(pixels->_integer_rgba.empty(), "BC allocated an integer precision sidecar");
    }

    void CheckCompressedBlocksAndBudgets()
    {
        // Independent literal blocks. No test encoder or production decoder creates expected source bits.
        const std::array<u8, 8> red{0x00u, 0xf8u, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 8> transparent{0u, 0u, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu};
        const std::array<u8, 16> bc2{0x88u, 0x88u, 0x88u, 0x88u, 0x88u, 0x88u, 0x88u, 0x88u, 0xe0u, 0x07u, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 16> bc3{64u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0xf8u, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 8> bc4u{128u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 8> bc4s{0x80u, 0x7fu, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 16> bc5u{64u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 128u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 16> bc5s{0x80u, 0x7fu, 0u, 0u, 0u, 0u, 0u, 0u, 64u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        // BC6H mode 11: both 10-bit endpoints are max positive unsigned, or the most negative signed code; indices all zero.
        const std::array<u8, 16> bc6u{0xe3u, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 16> bc6s{3u, 0x40u, 0u, 1u, 4u, 0x10u, 0x40u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        // BC7 mode 6, endpoints (128,64,32,254), p-bits zero, all indices zero.
        const std::array<u8, 16> bc7{0x40u, 0x20u, 0x10u, 4u, 0x82u, 0x40u, 0xfeu, 0x7fu, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        for (const auto format : {EPixelFormat::kBC1Unorm, EPixelFormat::kBC1UnormSrgb})
        {
            CheckConstantBlock(format, red, {1.0f, 0.0f, 0.0f, 1.0f});
            CheckConstantBlock(format, transparent, {0.0f, 0.0f, 0.0f, 0.0f});
        }
        for (const auto format : {EPixelFormat::kBC2Unorm, EPixelFormat::kBC2UnormSrgb})
            CheckConstantBlock(format, bc2, {0.0f, 1.0f, 0.0f, 8.0f / 15.0f});
        for (const auto format : {EPixelFormat::kBC3Unorm, EPixelFormat::kBC3UnormSrgb})
            CheckConstantBlock(format, bc3, {1.0f, 0.0f, 0.0f, 64.0f / 255.0f});
        CheckConstantBlock(EPixelFormat::kBC4Unorm, bc4u, {128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1.0f});
        CheckConstantBlock(EPixelFormat::kBC4Snorm, bc4s, {-1.0f, -1.0f, -1.0f, 1.0f});
        CheckConstantBlock(EPixelFormat::kBC5Unorm, bc5u, {64.0f / 255.0f, 128.0f / 255.0f, 0.0f, 1.0f});
        CheckConstantBlock(EPixelFormat::kBC5Snorm, bc5s, {-1.0f, 64.0f / 127.0f, 0.0f, 1.0f});
        CheckConstantBlock(EPixelFormat::kBC6HUfloat, bc6u, {65504.0f, 65504.0f, 65504.0f, 1.0f});
        CheckConstantBlock(EPixelFormat::kBC6HSfloat, bc6s, {-65504.0f, -65504.0f, -65504.0f, 1.0f});
        CheckConstantBlock(EPixelFormat::kBC7Unorm, bc7, {128.0f / 255.0f, 64.0f / 255.0f, 32.0f / 255.0f, 254.0f / 255.0f});
        CheckConstantBlock(EPixelFormat::kBC7UnormSrgb, bc7, {0.2158605f, 0.05126946f, 0.014443844f, 254.0f / 255.0f});

        const std::array<u8, 8> green{0xe0u, 0x07u, 0u, 0u, 0u, 0u, 0u, 0u};
        const std::array<u8, 8> blue{0x1fu, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        Vector<u8> padded(64u, 0xa5u);
        for (u32 row = 0u; row < 2u; ++row)
            for (u32 column = 0u; column < 3u; ++column)
            {
                const auto &block = row == 0u ? (column == 0u ? red : green) : blue;
                std::memcpy(padded.data() + row * 32u + column * 8u, block.data(), block.size());
            }
        const auto full = Convert(EPixelFormat::kBC1Unorm, padded.data(), 56u, 9u, 7u, 32u);
        const auto thumb = Convert(EPixelFormat::kBC1Unorm, padded.data(), 56u, 9u, 7u, 32u, 3u, 2u);
        std::fill(padded.begin(), padded.end(), 0u);
        CapturedTexturePixelValue pick;
        String error;
        Require(CapturedTextureImage::PickPixel(*full, 8u, 6u, pick, error) && pick._float == std::array<f64, 4>{0.0, 0.0, 1.0, 1.0},
            "BC partial last block/padded row or immutable ownership differs");
        Require(thumb->_width == 2u && thumb->_height == 2u && CapturedTextureImage::PickPixel(*thumb, 1u, 1u, pick, error) &&
            pick._source_x == 6u && pick._source_y == 5u && pick._is_resampled && pick._float[2] == 1.0,
            "BC thumbnail block-row/source-center pick differs");
        CapturedTextureByteEstimate estimate;
        Require(CapturedTextureImage::CalculateBytes(EPixelFormat::kBC1Unorm, 9u, 7u, 3u, 2u, estimate, error) &&
            estimate._readback_bytes == 512u && estimate._cpu_image_bytes == 64u && estimate._gpu_preview_bytes == 64u &&
            estimate._cpu_image_bytes == thumb->_rgba.size() * sizeof(f32), "BC block-row or retained thumbnail budgets differ");
        const auto small = Convert(EPixelFormat::kBC7UnormSrgb, bc7.data(), bc7.size(), 1u, 1u, 16u);
        Require(small->_rgba.size() == 4u && CapturedTextureImage::PickPixel(*small, 0u, 0u, pick, error) &&
            pick._source_x == 0u && pick._source_y == 0u && Near(static_cast<f32>(pick._float[0]), 0.2158605f), "BC mip smaller than block failed");
        CapturedTextureRawImage truncated{EPixelFormat::kBC1Unorm, red.data(), 7u, 1u, 1u, 8u};
        Ref<const CapturedTexturePixels> result = small;
        Require(!CapturedTextureImage::Convert(truncated, 0u, 0u, result, error) && !result, "Truncated BC block retained stale output");
        truncated = {EPixelFormat::kBC1Unorm, red.data(), 8u, 5u, 1u, 8u};
        Require(!CapturedTextureImage::Convert(truncated, 0u, 0u, result, error), "BC row missing second block accepted");
        Require(!CapturedTextureImage::CalculateBytes(EPixelFormat::kBC7Unorm, std::numeric_limits<u32>::max(), 4u, 0u, 0u, estimate, error),
            "Overflow-prone BC block geometry accepted");
    }

    void CheckDecodedFloatPicks()
    {
        const std::array<f32, 4> hdr{32.0f, -2.0f, 0.25f, 0.5f};
        const auto float_pixels = Convert(EPixelFormat::kRGBA32Float, hdr.data(), sizeof(hdr), 1u, 1u, 16u);
        CapturedTexturePixelValue pick;
        String error;
        Require(CapturedTextureImage::PickPixel(*float_pixels, 0u, 0u, pick, error) && pick._kind == ECapturedTextureValueKind::kFloat &&
            pick._component_count == 4u && pick._float == std::array<f64, 4>{32.0, -2.0, 0.25, 0.5}, "Float pick clipped or range mapped HDR values");
        const i8 signed_normalized = -128;
        const auto snorm_pixels = Convert(EPixelFormat::kR8Snorm, &signed_normalized, 1u, 1u, 1u, 1u);
        Require(CapturedTextureImage::PickPixel(*snorm_pixels, 0u, 0u, pick, error) && pick._kind == ECapturedTextureValueKind::kFloat &&
            pick._component_count == 1u && pick._float[0] == -1.0, "SNORM pick was labeled/mapped as an integer");
        const u32 depth_stencil = 0xabffffffu;
        const auto depth_pixels = Convert(EPixelFormat::kD24UnormS8Uint, &depth_stencil, 4u, 1u, 1u, 4u);
        Require(CapturedTextureImage::PickPixel(*depth_pixels, 0u, 0u, pick, error) && pick._component_count == 1u && pick._float[0] == 1.0 &&
            !CapturedTextureImage::SupportsFormat(EPixelFormat::kD24UnormS8Uint), "Offline packed depth pick regressed or advertised unsupported transport");
        Require(!CapturedTextureImage::PickPixel(*float_pixels, std::numeric_limits<u32>::max(), 0u, pick, error), "Overflowing pick coordinate accepted");
    }

    Ref<const CapturedTexturePixels> ConvertVolume(EPixelFormat format, const void *data, u64 size, u32 width, u32 height, u32 depth,
        u32 row_pitch, u64 slice_pitch, u32 max_width = 0u, u32 max_height = 0u)
    {
        CapturedTextureRawImage raw{format, static_cast<const u8 *>(data), size, width, height, row_pitch, depth, slice_pitch, true};
        Ref<const CapturedTexturePixels> pixels;
        String error;
        Require(CapturedTextureImage::Convert(raw, max_width, max_height, pixels, error) && error.empty() && pixels,
            "Independent volume fixture did not convert");
        return pixels;
    }

    void CheckVolumeStridesAndPlanes()
    {
        // Logical 3x2x3 RGBA32F, with independent 16-byte row padding and 32-byte gaps between slices.
        Vector<u8> source(480u, 0xa5u);
        for (u32 z = 0u; z < 3u; ++z)
            for (u32 y = 0u; y < 2u; ++y)
                for (u32 x = 0u; x < 3u; ++x)
                {
                    const std::array<f32, 4> rgba{1.0f + x, 10.0f + y, 100.0f + z, (1.0f + x + 3u * y + 6u * z) * 0.125f};
                    std::memcpy(source.data() + z * 160u + y * 64u + x * 16u, rgba.data(), sizeof(rgba));
                }
        auto volume = ConvertVolume(EPixelFormat::kRGBA32Float, source.data(), 432u, 3u, 2u, 3u, 64u, 160u);
        Require(volume->_is_volume && !volume->_is_plane && volume->_depth == 3u && volume->_source_depth == 3u && volume->_rgba.size() == 72u,
            "Volume depth or complete retained component count differs");
        CapturedTexturePixelValue value;
        String error;
        Require(CapturedTextureImage::PickVoxel(*volume, 2u, 1u, 2u, value, error) &&
            value._float == std::array<f64, 4>{3.0, 11.0, 102.0, 2.25} && value._source_x == 2u && value._source_y == 1u && value._source_z == 2u,
            "Volume stride/original XYZ/raw alpha differs");
        Require(!CapturedTextureImage::PickPixel(*volume, 0u, 0u, value, error), "2D picker silently selected volume Z=0");
        Ref<const CapturedTexturePixels> x_plane, y_plane, z_plane;
        Require(CapturedTextureImage::ExtractPlane(*volume, ECapturedTexturePlaneAxis::kX, 1u, x_plane, error) &&
            x_plane->_width == 2u && x_plane->_height == 3u && x_plane->_depth == 1u && x_plane->_is_plane && !x_plane->_is_volume,
            "X plane does not map horizontal Y and vertical Z");
        Require(CapturedTextureImage::PickPixel(*x_plane, 1u, 2u, value, error) && value._source_x == 1u && value._source_y == 1u &&
            value._source_z == 2u && value._float == std::array<f64, 4>{2.0, 11.0, 102.0, 2.125}, "X plane source XYZ/value mapping differs");
        Require(CapturedTextureImage::ExtractPlane(*volume, ECapturedTexturePlaneAxis::kY, 1u, y_plane, error) &&
            y_plane->_width == 3u && y_plane->_height == 3u, "Y plane does not map horizontal X and vertical Z");
        Require(CapturedTextureImage::PickPixel(*y_plane, 2u, 2u, value, error) && value._source_x == 2u && value._source_y == 1u &&
            value._source_z == 2u && value._float == std::array<f64, 4>{3.0, 11.0, 102.0, 2.25}, "Y plane source XYZ/value mapping differs");
        Require(CapturedTextureImage::ExtractPlane(*volume, ECapturedTexturePlaneAxis::kZ, 2u, z_plane, error) &&
            z_plane->_width == 3u && z_plane->_height == 2u, "Z plane does not map horizontal X and vertical Y");
        Require(CapturedTextureImage::PickPixel(*z_plane, 2u, 1u, value, error) && value._source_z == 2u && value._float[3] == 2.25,
            "Z plane lost raw alpha or selected W");
        const Weak<const CapturedTexturePixels> weak = volume;
        std::fill(source.begin(), source.end(), 0u);
        volume.reset();
        Require(weak.expired() && CapturedTextureImage::PickPixel(*x_plane, 1u, 2u, value, error) && value._float[3] == 2.125,
            "Plane depends on source/volume lifetime or creates a reference cycle");
        auto malformed = *x_plane;
        malformed._plane_index = 3u;
        Require(!CapturedTextureImage::PickPixel(malformed, 0u, 0u, value, error), "Plane accepted invalid retained-axis metadata");
        Require(!CapturedTextureImage::PickVoxel(*x_plane, 0u, 0u, 0u, value, error), "Extracted plane masqueraded as a full volume");
    }

    void CheckVolumeThumbnailsIntegersAndBudgets()
    {
        Vector<u32> encoded(8u * 4u * 3u);
        for (u32 z = 0u; z < 3u; ++z)
            for (u32 y = 0u; y < 4u; ++y)
                for (u32 x = 0u; x < 8u; ++x) encoded[(z * 4u + y) * 8u + x] = 16777217u + x + y * 16u + z * 256u;
        const auto volume = ConvertVolume(EPixelFormat::kR32Uint, encoded.data(), encoded.size() * sizeof(u32), 8u, 4u, 3u, 32u, 128u, 2u, 2u);
        Require(volume->_width == 2u && volume->_height == 1u && volume->_depth == 3u && volume->_source_width == 8u &&
            volume->_source_height == 4u && volume->_source_depth == 3u, "Volume thumbnail dropped/resampled Z or forgot original XYZ shape");
        CapturedTexturePixelValue value;
        String error;
        for (u32 z = 0u; z < 3u; ++z)
            Require(CapturedTextureImage::PickVoxel(*volume, 1u, 0u, z, value, error) && value._kind == ECapturedTextureValueKind::kUint &&
                value._uint[0] == 16777255u + z * 256u && value._source_x == 6u && value._source_y == 2u && value._source_z == z && value._is_resampled,
                "Volume thumbnail exact uint32 or nearest-center source mapping differs");
        Ref<const CapturedTexturePixels> plane;
        for (const auto axis : {ECapturedTexturePlaneAxis::kX, ECapturedTexturePlaneAxis::kY, ECapturedTexturePlaneAxis::kZ})
        {
            const u32 index = axis == ECapturedTexturePlaneAxis::kX ? 1u : axis == ECapturedTexturePlaneAxis::kY ? 0u : 2u;
            Require(CapturedTextureImage::ExtractPlane(*volume, axis, index, plane, error), "Integer thumbnail plane extraction failed");
            const u32 x = axis == ECapturedTexturePlaneAxis::kX ? 0u : 1u;
            const u32 y = axis == ECapturedTexturePlaneAxis::kZ ? 0u : 2u;
            Require(CapturedTextureImage::PickPixel(*plane, x, y, value, error) && value._uint[0] == 16777767u &&
                value._source_x == 6u && value._source_y == 2u && value._source_z == 2u && value._is_resampled,
                "Extracted thumbnail plane lost exact value or full source XYZ mapping");
        }
        CapturedTextureByteEstimate estimate;
        Require(CapturedTextureImage::CalculateVolumeBytes(EPixelFormat::kR32Uint, 8u, 4u, 3u, 2u, 2u, estimate, error) &&
            estimate._output_depth == 3u && estimate._readback_bytes == 3072u && estimate._gpu_preview_bytes == 96u &&
            estimate._cpu_plane_bytes == 288u && estimate._cpu_image_bytes == 480u,
            "Volume budget omitted Z, exact sidecar, maximum XYZ plane or retained upload backing");
        Require(estimate._cpu_image_bytes - estimate._cpu_plane_bytes ==
            volume->_rgba.size() * sizeof(f32) + volume->_integer_rgba.size() * sizeof(u32), "Volume budget differs from retained immutable payload");
        Require(CapturedTextureImage::CalculateVolumeBytes(EPixelFormat::kRGBA32Float, 3u, 2u, 3u, 0u, 0u, estimate, error) &&
            estimate._readback_bytes == 1536u && estimate._gpu_preview_bytes == 144u && estimate._cpu_plane_bytes == 288u &&
            estimate._cpu_image_bytes == 576u, "Volume max-plane budget omitted retained upload backing or counted a 3D GPU upload");
        const std::array<i32, 4> signed_values{-2147483647 - 1, -16777217, 16777217, 2147483647};
        const auto signed_volume = ConvertVolume(EPixelFormat::kR32Sint, signed_values.data(), sizeof(signed_values), 1u, 1u, 4u, 4u, 4u);
        Require(CapturedTextureImage::ExtractPlane(*signed_volume, ECapturedTexturePlaneAxis::kX, 0u, plane, error), "Signed X plane failed");
        for (u32 z = 0u; z < 4u; ++z)
            Require(CapturedTextureImage::PickPixel(*plane, 0u, z, value, error) && value._kind == ECapturedTextureValueKind::kSint &&
                value._sint[0] == signed_values[z] && value._source_z == z, "Signed plane pick reconstructed a rounded float instead of exact int32");
        const std::array<u32, 4> rgba{16777217u, 2147483649u, 4294967295u, 100001u};
        const auto rgba_volume = ConvertVolume(EPixelFormat::kRGBA32Uint, rgba.data(), sizeof(rgba), 1u, 1u, 1u, 16u, 16u);
        Require(rgba_volume->_is_volume && rgba_volume->_depth == 1u && CapturedTextureImage::ExtractPlane(*rgba_volume,
            ECapturedTexturePlaneAxis::kZ, 0u, plane, error) && CapturedTextureImage::PickPixel(*plane, 0u, 0u, value, error) && value._uint == rgba,
            "1-cube volume lost volume identity or exact raw alpha");
        Require(!CapturedTextureImage::ExtractPlane(*rgba_volume, ECapturedTexturePlaneAxis::kZ, 1u, plane, error) && !plane,
            "Outside plane request retained a stale successful plane");
        Require(!CapturedTextureImage::ExtractPlane(*rgba_volume, static_cast<ECapturedTexturePlaneAxis>(3u), 0u, plane, error), "Invalid plane axis accepted");
        auto aliased = rgba_volume;
        Require(CapturedTextureImage::ExtractPlane(*aliased, ECapturedTexturePlaneAxis::kZ, 0u, aliased, error) &&
            CapturedTextureImage::PickPixel(*aliased, 0u, 0u, value, error) && value._uint == rgba,
            "In-place volume Ref replacement invalidated the borrowed plane input");
        Require(!CapturedTextureImage::PickVoxel(*signed_volume, 0u, 0u, 4u, value, error) && value._component_count == 0u,
            "Outside voxel retained stale values");
    }

    void CheckVolumeTailsAndInvalidStrides()
    {
        // Each mip is an independently encoded raw input. Even a tail with depth=1 remains a complete 3D mip, not a 2D array layer.
        const std::array<std::array<u32, 3>, 4> extents{{{8u, 4u, 2u}, {4u, 2u, 1u}, {2u, 1u, 1u}, {1u, 1u, 1u}}};
        for (u32 mip = 0u; mip < extents.size(); ++mip)
        {
            const auto extent = extents[mip];
            Vector<f32> encoded(extent[0] * extent[1] * extent[2]);
            for (u32 z = 0u; z < extent[2]; ++z)
                for (u32 y = 0u; y < extent[1]; ++y)
                    for (u32 x = 0u; x < extent[0]; ++x) encoded[(z * extent[1] + y) * extent[0] + x] = 7.0f + mip * 20u + z * 4u + x;
            const auto volume = ConvertVolume(EPixelFormat::kR32Float, encoded.data(), encoded.size() * sizeof(f32),
                extent[0], extent[1], extent[2], extent[0] * 4u, extent[0] * extent[1] * 4u);
            CapturedTexturePixelValue value;
            String error;
            Require(volume->_is_volume && volume->_depth == extent[2] && CapturedTextureImage::PickVoxel(*volume,
                extent[0] - 1u, extent[1] - 1u, extent[2] - 1u, value, error) &&
                value._float[0] == 7.0 + mip * 20u + (extent[2] - 1u) * 4u + extent[0] - 1u,
                "Mip-coded volume tail differs or lost 3D identity");
            auto slot = MakeRef<CapturedTextureImageSlot>(CapturedTextureIdentity{});
            Require(slot->Complete(volume), "Complete rejected an immutable whole-volume mip");
        }
        const std::array<u16, 2> normalized{0x8000u, 0x7fffu};
        const auto snorm = ConvertVolume(EPixelFormat::kRG16Snorm, normalized.data(), sizeof(normalized), 1u, 1u, 1u, 4u, 4u);
        CapturedTexturePixelValue value;
        String error;
        Require(CapturedTextureImage::PickVoxel(*snorm, 0u, 0u, 0u, value, error) && value._float == std::array<f64, 4>{-1.0, 1.0, 0.0, 1.0},
            "Normalized 3D color changed into integer mapping");
        CapturedTextureByteEstimate estimate;
        for (const auto format : {EPixelFormat::kBC1Unorm, EPixelFormat::kD16Unorm, EPixelFormat::kD32Float, EPixelFormat::kD24UnormS8Uint})
            Require(!CapturedTextureImage::SupportsVolumeFormat(format) &&
                !CapturedTextureImage::CalculateVolumeBytes(format, 1u, 1u, 1u, 0u, 0u, estimate, error), "Volume advertised depth/BC transport");
        for (u32 depth : {0u, 2049u, std::numeric_limits<u32>::max()})
            Require(!CapturedTextureImage::CalculateVolumeBytes(EPixelFormat::kR32Float, 1u, 1u, depth, 0u, 0u, estimate, error) &&
                estimate._readback_bytes == 0u, "Zero/oversized/overflow-prone volume depth accepted");
        Require(CapturedTextureImage::CalculateVolumeBytes(EPixelFormat::kRGBA32Uint, 2048u, 2048u, 2048u, 0u, 0u, estimate, error) &&
            estimate._readback_bytes == 137438953472ull && estimate._gpu_preview_bytes == 67108864ull &&
            estimate._cpu_plane_bytes == 201326592ull && estimate._cpu_image_bytes == 275079233536ull,
            "Large volume budget overflowed 32-bit arithmetic or omitted max-plane immutable/upload storage");
        Vector<u8> bytes(64u, 0u);
        CapturedTextureRawImage raw{EPixelFormat::kR32Float, bytes.data(), bytes.size(), 2u, 2u, 2u, 2u, 16u, true};
        Ref<const CapturedTexturePixels> result = snorm;
        Require(!CapturedTextureImage::Convert(raw, 0u, 0u, result, error) && !result, "Short volume row pitch retained stale output");
        raw._row_pitch = 8u; raw._slice_pitch = 8u;
        Require(!CapturedTextureImage::Convert(raw, 0u, 0u, result, error), "Overlapping volume slice stride accepted");
        raw._slice_pitch = 32u; raw._data_size = 47u;
        Require(!CapturedTextureImage::Convert(raw, 0u, 0u, result, error), "Truncated final volume slice accepted");
        raw._data_size = bytes.size(); raw._row_pitch = static_cast<u32>(-1); raw._slice_pitch = 32u;
        Require(!CapturedTextureImage::Convert(raw, 0u, 0u, result, error), "Negative/wrapped row stride accepted");
        raw._row_pitch = 8u; raw._slice_pitch = static_cast<u64>(-1);
        Require(!CapturedTextureImage::Convert(raw, 0u, 0u, result, error), "Negative/overflowing slice stride accepted");
        raw._slice_pitch = 16u; raw._data = nullptr;
        Require(!CapturedTextureImage::Convert(raw, 0u, 0u, result, error), "Null volume data accepted");
    }

    void CheckReadOnlyAliases()
    {
        const std::array<u8, 4> raw{21u, 43u, 65u, 255u};
        const auto pixels = Convert(EPixelFormat::kRGBA8Unorm, raw.data(), raw.size(), 1u, 1u, 4u);
        CapturedTextureIdentity producer_id, consumer_id;
        producer_id._graph_execution_id = consumer_id._graph_execution_id = 73u;
        producer_id._pass_record_index = 2u; producer_id._is_output = true;
        consumer_id._pass_record_index = 9u;
        auto producer = MakeRef<CapturedTextureImageSlot>(producer_id);
        auto consumer = MakeRef<CapturedTextureImageSlot>(consumer_id);
        Require(!consumer->AliasFrom(consumer) && !consumer->AliasFrom(nullptr), "Read alias accepted a self-cycle or null source");
        Require(consumer->AliasFrom(producer) && consumer->IsAlias() && !producer->IsAlias(), "Read alias did not retain an original copy slot");
        Require(!producer->AliasFrom(consumer), "Read alias allowed a source cycle or recursive alias source");
        Require(consumer->Snapshot()._status == ECapturedTextureStatus::kPending, "Read alias fabricated readiness before source completion");
        Require(producer->Complete(pixels), "Read alias blocked original source completion");
        const auto result = consumer->Snapshot();
        Require(result._status == ECapturedTextureStatus::kReady && result._pixels == producer->Snapshot()._pixels &&
            result._identity._pass_record_index == 9u && !result._identity._is_output && producer->Snapshot()._identity._pass_record_index == 2u,
            "Read alias copied pixels or lost its independent qualified boundary identity");
        Require(!consumer->Cancel() && consumer->Snapshot()._pixels == pixels, "Late alias cancellation replaced its immutable result");
        producer = MakeRef<CapturedTextureImageSlot>(producer_id); consumer = MakeRef<CapturedTextureImageSlot>(consumer_id);
        u32 released = 0u;
        producer->SetTransport({}, [&released]() { ++released; });
        Require(consumer->AliasFrom(producer) && consumer->Cancel() && released == 0u &&
            producer->Snapshot()._status == ECapturedTextureStatus::kPending, "Alias cancellation cancelled the original GPU transport");
        Require(producer->Complete(pixels) && released == 1u && consumer->Snapshot()._status == ECapturedTextureStatus::kCancelled &&
            !consumer->Snapshot()._pixels, "Source completion overwrote an already-cancelled alias");
        for (auto status : {ECapturedTextureStatus::kBudgetExceeded, ECapturedTextureStatus::kUnsupported, ECapturedTextureStatus::kFailed})
        {
            producer = MakeRef<CapturedTextureImageSlot>(producer_id); consumer = MakeRef<CapturedTextureImageSlot>(consumer_id);
            Require(consumer->AliasFrom(producer) && producer->Fail(status, "source-specific failure"), "Alias failure fixture setup failed");
            const auto failure = consumer->Snapshot();
            Require(failure._status == status && failure._message == "source-specific failure" && !failure._pixels,
                "Read alias lost the original source's explicit terminal failure");
        }
        producer = MakeRef<CapturedTextureImageSlot>(producer_id); consumer = MakeRef<CapturedTextureImageSlot>(consumer_id);
        const Weak<CapturedTextureImageSlot> weak_producer = producer, weak_consumer = consumer;
        Require(consumer->AliasFrom(producer), "Read alias ownership fixture setup failed");
        producer.reset();
        Require(!weak_producer.expired(), "Pending read alias did not own its original source");
        Require(consumer->Fail(ECapturedTextureStatus::kFailed, "consumer-only failure") && weak_producer.expired(),
            "Terminal read alias retained an unnecessary source or formed an ownership cycle");
        consumer.reset();
        Require(weak_consumer.expired(), "Read alias owns itself after terminal cleanup");
    }

    void CheckSlots()
    {
        const std::array<u8, 4> source{11u, 22u, 33u, 255u};
        const auto pixels = Convert(EPixelFormat::kRGBA8Unorm, source.data(), source.size(), 1u, 1u, 4u);
        CapturedTextureIdentity identity;
        identity._capture_revision = 17u; identity._frame_index = 209u; identity._view_id = 13u; identity._graph_execution_id = 31u;
        identity._pass_record_index = 7u; identity._resource_handle = {5u, 2u}; identity._access_index = 8u;
        identity._is_output = true; identity._mip_level = 2u; identity._array_slice = 3u;
        auto slot = MakeRef<CapturedTextureImageSlot>(identity);
        u32 releases = 0u, polls = 0u;
        const Weak<CapturedTextureImageSlot> weak = slot;
        slot->SetTransport([weak, &polls, pixels]() { ++polls; if (const auto current = weak.lock()) current->Complete(pixels); },
            [&releases]() { ++releases; });
        const auto ready = slot->Snapshot();
        Require(ready._status == ECapturedTextureStatus::kReady && ready._pixels == pixels && polls == 1u && releases == 1u,
            "Poll publication or terminal cleanup failed/deadlocked");
        Require(ready._identity._capture_revision == 17u && ready._identity._frame_index == 209u && ready._identity._view_id == 13u &&
            ready._identity._graph_execution_id == 31u && ready._identity._resource_handle == Render::RDG::RGHandle{5u, 2u} &&
            ready._identity._access_index == 8u && ready._identity._mip_level == 2u && ready._identity._array_slice == 3u,
            "Publication changed capture-qualified image identity");
        Require(!slot->Cancel() && !slot->Fail(ECapturedTextureStatus::kFailed, "late") && !slot->Complete(pixels), "Late terminal result replaced pixels");
        slot->Snapshot(); Require(polls == 1u, "Ready slots keep polling transport");
        slot->SetTransport({}, [&releases]() { ++releases; });
        Require(releases == 2u, "Transport arriving after completion was not released immediately");
        slot.reset(); Require(releases == 2u && weak.expired(), "Transport callback creates a result ownership cycle or releases twice");
        Require(ready._pixels->_rgba[0] == pixels->_rgba[0], "Result snapshot depends on slot lifetime");

        slot = MakeRef<CapturedTextureImageSlot>(identity);
        slot->SetTransport({}, [&releases]() { ++releases; });
        Require(!slot->Fail(ECapturedTextureStatus::kReady, "invalid") && !slot->Fail(ECapturedTextureStatus::kPending, "invalid"),
            "Fail accepted nonterminal failure status");
        Require(slot->Cancel() && slot->Snapshot()._status == ECapturedTextureStatus::kCancelled && releases == 3u,
            "Cancellation did not release pending transport");
        Require(!slot->Complete(pixels) && !slot->Snapshot()._pixels, "GPU completion after cancellation published stale pixels");
        slot.reset(); Require(releases == 3u, "Cancelled transport released twice");
        slot = MakeRef<CapturedTextureImageSlot>(identity);
        slot->SetTransport({}, [&releases]() { ++releases; });
        slot.reset(); Require(releases == 4u, "Pending slot destruction leaked transport");

        auto malformed = MakeRef<CapturedTexturePixels>(); malformed->_width = 1u; malformed->_height = 1u;
        slot = MakeRef<CapturedTextureImageSlot>(identity);
        Require(!slot->Complete(malformed) && slot->Snapshot()._status == ECapturedTextureStatus::kPending, "Malformed owned pixel count was published");
        Require(!slot->Complete(nullptr), "Null result was published");
        for (u32 iteration = 0u; iteration < 32u; ++iteration)
        {
            auto concurrent = MakeRef<CapturedTextureImageSlot>(identity);
            std::atomic<u32> count{0u};
            concurrent->SetTransport({}, [&count]() { ++count; });
            std::thread completion([concurrent, pixels]() { concurrent->Complete(pixels); });
            std::thread cancellation([concurrent]() { concurrent->Cancel(); });
            completion.join(); cancellation.join();
            const auto terminal = concurrent->Snapshot();
            Require((terminal._status == ECapturedTextureStatus::kReady || terminal._status == ECapturedTextureStatus::kCancelled) && count == 1u,
                "Concurrent publication/cancellation violated first-terminal-wins or cleanup ownership");
            Require((terminal._status == ECapturedTextureStatus::kReady) == static_cast<bool>(terminal._pixels), "Concurrent snapshot has torn pixels/status");
        }
        Require(String(CapturedTextureImage::StatusName(ECapturedTextureStatus::kPending)) != "0" &&
            String(CapturedTextureImage::StatusName(ECapturedTextureStatus::kBudgetExceeded)) == "Budget exceeded", "Unavailable/status text is misleading");
    }
}

int main()
{
    try
    {
        CheckColorAndRows();
        CheckHdrAndDepth();
        CheckNormalizedFormats();
        CheckPackedFormats();
        CheckFormatCapabilitiesAndPadding();
        CheckThumbnailsAndEstimates();
        CheckIntegersAndExactPicks();
        CheckCompressedBlocksAndBudgets();
        CheckDecodedFloatPicks();
        CheckVolumeStridesAndPlanes();
        CheckVolumeThumbnailsIntegersAndBudgets();
        CheckVolumeTailsAndInvalidStrides();
        CheckSlots();
        CheckReadOnlyAliases();
        std::cout << "CapturedTextureImageSmoke PASS checks=" << s_check_count << " (CPU immutable conversion/transport/budget estimates only)\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "CapturedTextureImageSmoke FAIL check=" << s_check_count << ": " << error.what() << '\n';
        return 1;
    }
}
