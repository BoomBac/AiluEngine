#include "Render/ImageCapture/PngCaptureEncoder.h"

#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include "Ext/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "Ext/stb/stb_image_write.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    u32 s_checks = 0u;
    u32 s_failures = 0u;

    bool Check(bool condition, const std::string &case_name, const char *step)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL " << case_name << ' ' << step << '\n';
        }
        return condition;
    }

    void CheckEncoding(const std::filesystem::path &directory, const std::string &case_name, EALGFormat format, const void *source,
                       u32 width, u32 height, u32 row_pitch, bool tone_map_hdr, const std::vector<u8> &expected)
    {
        ImageCaptureCpuImage image;
        image._format = format;
        image._dimension = ETextureDimension::kTex2D;
        image._width = width;
        image._height = height;
        ImageCaptureCpuSubresource sub;
        sub._data = static_cast<const u8 *>(source);
        sub._data_size = static_cast<u64>(row_pitch) * height;
        sub._row_pitch = row_pitch;
        sub._slice_pitch = row_pitch * height;
        sub._width = width;
        sub._height = height;
        image._sub_resources.push_back(sub);

        const auto path = directory / (case_name + ".png");
        String error;
        PngCaptureEncoder encoder(tone_map_hdr);
        if (!Check(encoder.Encode(image, path.wstring(), error), case_name, "encode"))
        {
            std::cerr << error << '\n';
            return;
        }
        int actual_width = 0, actual_height = 0, channels = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(
            stbi_load(path.string().c_str(), &actual_width, &actual_height, &channels, 4), &stbi_image_free);
        if (!Check(decoded != nullptr, case_name, "decode"))
            return;
        if (!Check(actual_width == static_cast<int>(width) && actual_height == static_cast<int>(height) && channels == 4,
                   case_name, "dimensions/rgba"))
            return;
        const bool pixels_match = expected.size() == static_cast<size_t>(width) * height * 4u &&
            std::memcmp(decoded.get(), expected.data(), expected.size()) == 0;
        Check(pixels_match, case_name, "exact RGBA bytes");
        if (!pixels_match)
        {
            for (size_t index = 0u; index < expected.size(); ++index)
                if (decoded.get()[index] != expected[index])
                {
                    std::cerr << "  byte=" << index << " expected=" << static_cast<u32>(expected[index])
                              << " actual=" << static_cast<u32>(decoded.get()[index]) << '\n';
                    break;
                }
        }
    }
}

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    using namespace Ailu::Render;
    if (argc != 2)
    {
        std::cerr << "Usage: PngCaptureEncoderSmoke <test-output-directory>\n";
        return 2;
    }
    try
    {
        const auto directory = std::filesystem::absolute(argv[1]);
        std::filesystem::create_directories(directory);
        // Fixed independent byte oracles: sRGB input must survive untouched, including alpha and row padding.
        const std::vector<u8> srgb_expected{0u, 32u, 128u, 255u, 255u, 128u, 32u, 0u,
                                             32u, 255u, 0u, 128u, 128u, 0u, 255u, 32u};
        std::array<u8, 24> rgba_source{}, bgra_source{};
        rgba_source.fill(0xCDu);
        bgra_source.fill(0xCDu);
        for (u32 y = 0u; y < 2u; ++y)
            for (u32 x = 0u; x < 2u; ++x)
            {
                const size_t source_offset = y * 12u + x * 4u, expected_offset = (y * 2u + x) * 4u;
                for (u32 channel = 0u; channel < 4u; ++channel)
                {
                    rgba_source[source_offset + channel] = srgb_expected[expected_offset + channel];
                    const u32 bgra_channel = channel == 0u ? 2u : channel == 2u ? 0u : channel;
                    bgra_source[source_offset + channel] = srgb_expected[expected_offset + bgra_channel];
                }
            }

        const std::array<u8, 8> linear_unorm{0u, 64u, 128u, 255u, 255u, 64u, 0u, 32u};
        const std::vector<u8> linear_expected{0u, 137u, 188u, 255u, 255u, 137u, 0u, 32u};
        const std::array<f32, 4> float_source{1.0f, 1.0f, 1.0f, 0.5f};
        // IEEE binary16 1.0 and 0.5; no production conversion routine is used to construct the oracle.
        const std::array<u16, 4> half_source{0x3C00u, 0x3C00u, 0x3C00u, 0x3800u};
        for (const bool tone_map_hdr : {false, true})
        {
            const std::string suffix = tone_map_hdr ? "_tone_map" : "_clamp";
            CheckEncoding(directory, "rgba8_srgb" + suffix, EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB,
                          rgba_source.data(), 2u, 2u, 12u, tone_map_hdr, srgb_expected);
            CheckEncoding(directory, "bgra8_srgb" + suffix, EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB,
                          bgra_source.data(), 2u, 2u, 12u, tone_map_hdr, srgb_expected);
            CheckEncoding(directory, "rgba8_linear" + suffix, EALGFormat::kALGFormatR8G8B8A8_UNORM,
                          linear_unorm.data(), 2u, 1u, 8u, tone_map_hdr, linear_expected);
            // Reinhard(1)=0.5 -> sRGB byte 188. Without tone mapping, linear 1 clamps to byte 255.
            const u8 expected_rgb = tone_map_hdr ? 188u : 255u;
            const std::vector<u8> float_expected{expected_rgb, expected_rgb, expected_rgb, 128u};
            CheckEncoding(directory, "rgba32_float" + suffix, EALGFormat::kALGFormatR32G32B32A32_FLOAT,
                          float_source.data(), 1u, 1u, 16u, tone_map_hdr, float_expected);
            CheckEncoding(directory, "rgba16_float" + suffix, EALGFormat::kALGFormatR16G16B16A16_FLOAT,
                          half_source.data(), 1u, 1u, 8u, tone_map_hdr, float_expected);
        }
        std::cout << "PngCaptureEncoderSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
        return s_failures == 0u ? 0 : 1;
    }
    catch (const std::exception &error)
    {
        std::cerr << "PngCaptureEncoderSmoke: " << error.what() << '\n';
        return 1;
    }
}
