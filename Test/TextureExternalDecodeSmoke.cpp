#include "Render/Texture.h"
#include "Assets/TextureImporter.h"
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include <DirectXTex.h>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using Ailu::Render::Texture2D;

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;

    void Require(bool valid, const char *message)
    {
        ++s_checks;
        if (!valid) throw std::runtime_error(message);
    }

    void SaveDds(const DirectX::ScratchImage &image, const fs::path &path, DirectX::DDS_FLAGS flags = DirectX::DDS_FLAGS_NONE)
    {
        Require(SUCCEEDED(DirectX::SaveToDDSFile(image.GetImages(), image.GetImageCount(), image.GetMetadata(),
                                               flags, path.c_str())), "write DDS fixture");
    }

    void RequireExactBytes(const TextureArtifact &artifact, const DirectX::ScratchImage &source)
    {
        Require(artifact._subresources.size() == source.GetImageCount(), "authored mip count is retained");
        for (size_t mip = 0u; mip < source.GetImageCount(); ++mip)
        {
            const auto &image = source.GetImages()[mip];
            const auto &subresource = artifact._subresources[mip];
            Require(subresource._size == image.slicePitch &&
                    std::memcmp(artifact._pixel_data.data() + subresource._offset, image.pixels, image.slicePitch) == 0,
                    "authored DDS subresource bytes are retained exactly");
        }
    }

    template<typename T>
    void AppendValue(Vector<u8> &bytes, const T &value)
    {
        const auto *data = reinterpret_cast<const u8 *>(&value);
        bytes.insert(bytes.end(), data, data + sizeof(value));
    }

    void AppendText(Vector<u8> &bytes, const char *text)
    {
        const auto length = std::strlen(text) + 1u;
        bytes.insert(bytes.end(), text, text + length);
    }

    void SaveExrFixture(const fs::path &path)
    {
        // Independently encoded one-pixel, uncompressed scanline EXR. Channel order is A/B/G/R, values 1/.5/2/4.
        Vector<u8> bytes;
        AppendValue(bytes, u32{20000630u});
        AppendValue(bytes, u32{2u});
        const auto attribute = [&](const char *name, const char *type, const Vector<u8> &data)
        {
            AppendText(bytes, name);
            AppendText(bytes, type);
            AppendValue(bytes, static_cast<u32>(data.size()));
            bytes.insert(bytes.end(), data.begin(), data.end());
        };
        Vector<u8> channels;
        for (const auto *name : {"A", "B", "G", "R"})
        {
            AppendText(channels, name);
            AppendValue(channels, u32{2u});
            AppendValue(channels, u32{0u});
            AppendValue(channels, u32{1u});
            AppendValue(channels, u32{1u});
        }
        channels.push_back(0u);
        attribute("channels", "chlist", channels);
        attribute("compression", "compression", {0u});
        attribute("dataWindow", "box2i", Vector<u8>(16u, 0u));
        attribute("displayWindow", "box2i", Vector<u8>(16u, 0u));
        attribute("lineOrder", "lineOrder", {0u});
        Vector<u8> one;
        AppendValue(one, 1.0f);
        attribute("pixelAspectRatio", "float", one);
        attribute("screenWindowCenter", "v2f", Vector<u8>(8u, 0u));
        attribute("screenWindowWidth", "float", one);
        bytes.push_back(0u);
        AppendValue(bytes, static_cast<u64>(bytes.size() + sizeof(u64)));
        AppendValue(bytes, u32{0u});
        AppendValue(bytes, u32{16u});
        for (const float value : {1.0f, 0.5f, 2.0f, 4.0f}) AppendValue(bytes, value);
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(output.good(), "write independent EXR fixture");
    }

    void CheckFloatDds(const fs::path &root)
    {
        DirectX::ScratchImage source;
        Require(SUCCEEDED(source.Initialize2D(DXGI_FORMAT_R32G32_FLOAT, 64u, 32u, 1u, 2u)), "create partial mip float DDS");
        for (size_t mip = 0u; mip < source.GetImageCount(); ++mip)
        {
            const auto &image = source.GetImages()[mip];
            for (size_t y = 0u; y < image.height; ++y)
                for (size_t x = 0u; x < image.width; ++x)
                {
                    const std::array<float, 2> value{-3.5f - static_cast<float>(mip), 42.25f + static_cast<float>(x)};
                    std::memcpy(image.pixels + y * image.rowPitch + x * sizeof(value), value.data(), sizeof(value));
                }
        }
        const auto path = root / L"浮点_Unicode_😀.DdS";
        SaveDds(source, path);
        TextureImportSetting settings;
        settings._max_size = ETextureMaxSize::k32x32;
        settings._is_srgb = true;
        settings._is_readable = true;
        TextureArtifact decoded;
        Require(TextureImporter::DecodeExternal(path.wstring(), settings, decoded), "decode external float DDS");
        Require(decoded._desc._width == 64u && decoded._desc._height == 32u && decoded._desc._mip_count == 2u &&
                decoded._desc._format == EALGFormat::kALGFormatR32G32_FLOAT && decoded._desc._is_linear && decoded._desc._is_readable,
                "external float DDS bypasses default BC7 compression and max-size scaling, and remains linear");
        RequireExactBytes(decoded, source);
        settings._generate_mipmap = false;
        Require(TextureImporter::DecodeExternal(path.wstring(), settings, decoded), "decode authored DDS mips with generation disabled");
        RequireExactBytes(decoded, source);
        AssetArtifactKey key;
        key._artifact_version = kTextureArtifactVersion;
        Vector<u8> bytes;
        TextureArtifact restored;
        Require(SerializeTextureArtifact(decoded, key, bytes) && DeserializeTextureArtifact(bytes, key, restored), "external data uses the existing artifact layout");
        RequireExactBytes(restored, source);
    }

    void CheckHdrAndSrgbMips(const fs::path &root)
    {
        DirectX::ScratchImage source;
        Require(SUCCEEDED(source.Initialize2D(DXGI_FORMAT_R32G32B32A32_FLOAT, 8u, 4u, 1u, 1u)), "create HDR source");
        const std::array<float, 4> hdr_value{4.0f, 2.0f, 0.5f, 1.0f};
        const auto *hdr = source.GetImage(0u, 0u, 0u);
        for (size_t y = 0u; y < hdr->height; ++y)
            for (size_t x = 0u; x < hdr->width; ++x)
                std::memcpy(hdr->pixels + y * hdr->rowPitch + x * sizeof(hdr_value), hdr_value.data(), sizeof(hdr_value));
        const auto hdr_path = root / L"高动态.HDR";
        Require(SUCCEEDED(DirectX::SaveToHDRFile(*hdr, hdr_path.c_str())), "save HDR fixture");
        TextureImportSetting settings;
        TextureArtifact decoded;
        Require(TextureImporter::DecodeExternal(hdr_path.wstring(), settings, decoded), "decode HDR with default color settings");
        Require(decoded._desc._is_linear && decoded._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT &&
                decoded._desc._mip_count == 4u, "HDR remains float and generates complete rectangular mip chain");
        // RGBE stores this fixture as {128,64,16,131}. DirectXTex reconstructs the bin center (channel + .5) * 2^-5.
        // The source float image is not a lossless oracle for the encoded Radiance file; alpha remains one.
        constexpr std::array<float, 4> kDecodedHdrValue{4.015625f, 2.015625f, 0.515625f, 1.0f};
        for (const auto &subresource : decoded._subresources)
        {
            std::array<float, 4> actual{};
            std::memcpy(actual.data(), decoded._pixel_data.data() + subresource._offset, sizeof(actual));
            for (size_t channel = 0u; channel < actual.size(); ++channel)
                Require(std::abs(actual[channel] - kDecodedHdrValue[channel]) < 1e-5f, "HDR mip preserves decoded scene-linear values above one");
        }
        const auto exr_path = root / L"独立编码.EXR";
        SaveExrFixture(exr_path);
        Require(TextureImporter::DecodeExternal(exr_path.wstring(), settings, decoded) && decoded._desc._is_linear &&
                decoded._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && decoded._pixel_data.size() == sizeof(hdr_value),
                "EXR decoder remains available after legacy HDR parser retirement");
        std::array<float, 4> exr_value{};
        std::memcpy(exr_value.data(), decoded._pixel_data.data(), sizeof(exr_value));
        Require(exr_value == hdr_value, "independent EXR fixture preserves channel ordering and HDR values");

        // New-import defaults must keep HDR radiance in the imported, persisted artifact, not just DecodeExternal.
        for (const auto *extension : {".hdr", ".HDR", ".HdR", ".exr", ".EXR", ".eXr"})
        {
            const auto inferred = TextureImportSetting::DefaultForSourceExtension(extension);
            Require(inferred._content == ETextureContent::kHdr && !inferred._is_srgb,
                    "HDR and EXR default imports are linear HDR regardless of extension case");
        }
        const auto ldr = TextureImportSetting::DefaultForSourceExtension(".png");
        Require(ldr._content == TextureImportSetting::Default()._content &&
                ldr._is_srgb == TextureImportSetting::Default()._is_srgb,
                "ordinary color texture defaults stay unchanged");

        TextureImporter importer;
        TextureArtifact imported;
        auto inferred = TextureImportSetting::DefaultForSourceExtension(".HdR");
        inferred._compression = ETextureCompression::kNone;
        Require(importer.Import(hdr_path.wstring(), inferred, imported) &&
                imported._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT,
                "uncompressed imported Radiance artifact must remain RGBA32F");
        // The independently encoded EXR is 1x1; no mip chain is required for its one texel.
        auto inferred_exr = inferred;
        inferred_exr._generate_mipmap = false;
        Require(importer.Import(exr_path.wstring(), inferred_exr, imported) &&
                imported._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT,
                "uncompressed imported EXR artifact must remain RGBA32F");
        auto explicit_color = inferred;
        explicit_color._content = ETextureContent::kColor;
        Require(importer.Import(hdr_path.wstring(), explicit_color, imported) &&
                imported._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM,
                "explicit color override deliberately retains existing UNORM contract");

        // A night sky can be much darker than one UNORM8 step.
        const std::array<float, 4> low_sky{7.0e-5f, 7.0e-5f, 7.0e-5f, 1.0f};
        for (size_t y = 0u; y < hdr->height; ++y)
            for (size_t x = 0u; x < hdr->width; ++x)
                std::memcpy(hdr->pixels + y * hdr->rowPitch + x * sizeof(low_sky), low_sky.data(), sizeof(low_sky));
        const auto sky_path = root / "night-sky.HdR";
        Require(SUCCEEDED(DirectX::SaveToHDRFile(*hdr, sky_path.c_str())), "save low radiance HDR fixture");
        Require(importer.Import(sky_path.wstring(), inferred, imported), "import low radiance as HDR");
        float low_actual = 0.0f;
        std::memcpy(&low_actual, imported._pixel_data.data(), sizeof(low_actual));
        Require(low_actual > 6.9e-5f && low_actual < 7.1e-5f, "low HDR sky radiance survives RGBA32F artifact");
        Require(importer.Import(sky_path.wstring(), explicit_color, imported) && imported._pixel_data[0] == 0u,
                "explicit UNORM demonstrates previous low sky quantization to zero");
        // The default Auto compression path must preserve the near-black signal and values above one.
        const auto automatic = TextureImportSetting::DefaultForSourceExtension(".hdr");
        const auto decode_auto_first = [](TextureArtifact &artifact) {
            float value = 0.0f;
            if (artifact._desc._format == EALGFormat::kALGFormatBC6H_UF16)
            {
                DirectX::Image compressed{};
                compressed.width = artifact._desc._width;
                compressed.height = artifact._desc._height;
                compressed.format = DXGI_FORMAT_BC6H_UF16;
                Require(SUCCEEDED(DirectX::ComputePitch(compressed.format, compressed.width, compressed.height,
                                                        compressed.rowPitch, compressed.slicePitch)), "BC6H source pitch");
                compressed.pixels = artifact._pixel_data.data() + artifact._subresources[0]._offset;
                DirectX::ScratchImage decoded_auto;
                Require(SUCCEEDED(DirectX::Decompress(compressed, DXGI_FORMAT_R32G32B32A32_FLOAT, decoded_auto)),
                        "decompress actual default HDR BC6H artifact");
                std::memcpy(&value, decoded_auto.GetImage(0u, 0u, 0u)->pixels, sizeof(value));
            }
            else
            {
                Require(artifact._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT,
                        "default HDR import uses floating-point format");
                std::memcpy(&value, artifact._pixel_data.data(), sizeof(value));
            }
            return value;
        };
        Require(importer.Import(sky_path.wstring(), automatic, imported), "default Auto import low HDR sky");
        const auto compressed_low = decode_auto_first(imported);
        std::cout << "HDR Auto format=" << static_cast<u32>(imported._desc._format)
                  << " low=" << compressed_low << " uncompressed=" << low_actual << '\n';
        Require(compressed_low > 0.0f && std::abs(compressed_low / low_actual - 1.0f) < 0.10f,
                "default Auto preserves low HDR signal within 10 percent");
        Require(importer.Import(hdr_path.wstring(), automatic, imported), "default Auto import bright HDR");
        const auto compressed_high = decode_auto_first(imported);
        std::cout << "HDR Auto high=" << compressed_high << " uncompressed=" << kDecodedHdrValue[0] << '\n';
        Require(compressed_high > 1.0f && std::abs(compressed_high / kDecodedHdrValue[0] - 1.0f) < 0.10f,
                "default Auto retains values above one within 10 percent");
        DirectX::ScratchImage checker;
        Require(SUCCEEDED(checker.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 2u, 2u, 1u, 1u)), "create sRGB checker");
        const auto *checker_image = checker.GetImage(0u, 0u, 0u);
        for (size_t y = 0u; y < 2u; ++y)
            for (size_t x = 0u; x < 2u; ++x)
            {
                const u8 value = (x + y) % 2u == 0u ? 0u : 255u;
                const std::array<u8, 4> pixel{value, value, value, 255u};
                std::memcpy(checker_image->pixels + y * checker_image->rowPitch + x * 4u, pixel.data(), 4u);
            }
        const auto png_path = root / "checker.png";
        Require(SUCCEEDED(DirectX::SaveToWICFile(*checker_image, DirectX::WIC_FLAGS_NONE, DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG),
                                               png_path.c_str())), "save checker PNG");
        const auto tga_path = root / "checker.TGA";
        Require(SUCCEEDED(DirectX::SaveToTGAFile(*checker_image, tga_path.c_str())), "save TGA fixture");
        settings._generate_mipmap = false;
        Require(TextureImporter::DecodeExternal(tga_path.wstring(), settings, decoded) && decoded._desc._width == 2u &&
                decoded._desc._height == 2u && decoded._desc._mip_count == 1u, "TGA uses the shared source decoder");
        DirectX::ScratchImage jpeg;
        Require(SUCCEEDED(jpeg.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 16u, 16u, 1u, 1u)), "create JPEG fixture");
        const auto *jpeg_image = jpeg.GetImage(0u, 0u, 0u);
        const std::array<u8, 4> jpeg_color{64u, 128u, 192u, 255u};
        for (size_t y = 0u; y < 16u; ++y)
            for (size_t x = 0u; x < 16u; ++x)
                std::memcpy(jpeg_image->pixels + y * jpeg_image->rowPitch + x * 4u, jpeg_color.data(), 4u);
        const auto jpeg_path = root / "uniform.JpEg";
        Require(SUCCEEDED(DirectX::SaveToWICFile(*jpeg_image, DirectX::WIC_FLAGS_NONE, DirectX::GetWICCodec(DirectX::WIC_CODEC_JPEG),
                                               jpeg_path.c_str())), "save JPEG fixture");
        Require(TextureImporter::DecodeExternal(jpeg_path.wstring(), settings, decoded) && decoded._desc._width == 16u &&
                decoded._desc._height == 16u && decoded._pixel_data[3] == 255u, "JPEG decode preserves dimensions and opaque alpha");
        for (size_t channel = 0u; channel < 3u; ++channel)
            Require(std::abs(static_cast<int>(decoded._pixel_data[channel]) - jpeg_color[channel]) <= 3, "JPEG preserves encoded color within codec tolerance");
        settings._generate_mipmap = true;
        for (const bool srgb : {true, false})
        {
            settings._is_srgb = srgb;
            Require(TextureImporter::DecodeExternal(png_path.wstring(), settings, decoded), "decode checker mip chain");
            Require(decoded._desc._mip_count == 2u && decoded._desc._is_linear == !srgb, "external color-space metadata follows settings");
            Require(std::memcmp(decoded._pixel_data.data(), checker_image->pixels, 16u) == 0, "base RGBA8 source bytes do not undergo gamma conversion");
            const u8 average = decoded._pixel_data[decoded._subresources[1]._offset];
            Require(srgb ? average >= 187u && average <= 188u : average >= 127u && average <= 128u,
                    "mip average is computed in linear light for sRGB, raw linear space otherwise");
        }
    }

    void CheckCompressedAndInvalid(const fs::path &root)
    {
        DirectX::ScratchImage source;
        Require(SUCCEEDED(source.Initialize2D(DXGI_FORMAT_BC1_UNORM, 8u, 8u, 1u, 2u)), "create authored BC1 mip chain");
        for (size_t mip = 0u; mip < source.GetImageCount(); ++mip)
            std::memset(source.GetImages()[mip].pixels, static_cast<int>(mip * 37u), source.GetImages()[mip].slicePitch);
        const auto path = root / "compressed.dds";
        SaveDds(source, path);
        TextureImportSetting settings;
        settings._is_srgb = false;
        TextureArtifact decoded;
        Require(TextureImporter::DecodeExternal(path.wstring(), settings, decoded), "decode compressed DDS mips");
        Require(decoded._desc._format == EALGFormat::kALGFormatBC1_UNORM, "compressed DDS format is preserved");
        RequireExactBytes(decoded, source);
        DirectX::ScratchImage one_mip;
        Require(SUCCEEDED(one_mip.Initialize2D(DXGI_FORMAT_BC1_UNORM, 8u, 8u, 1u, 1u)), "create single-mip BC1 source");
        std::memset(one_mip.GetImage(0u, 0u, 0u)->pixels, 0, one_mip.GetImage(0u, 0u, 0u)->slicePitch);
        SaveDds(one_mip, root / "compressed-base.dds");
        Require(TextureImporter::DecodeExternal((root / "compressed-base.dds").wstring(), settings, decoded) && decoded._desc._mip_count == 4u,
                "compressed single-level source can generate missing mip chain");
        Require(decoded._subresources[0]._size == one_mip.GetImage(0u, 0u, 0u)->slicePitch &&
                std::memcmp(decoded._pixel_data.data(), one_mip.GetImage(0u, 0u, 0u)->pixels, decoded._subresources[0]._size) == 0,
                "compressed mip generation preserves authored base block bytes");
        for (const int shape : {0, 1, 2, 3})
        {
            DirectX::ScratchImage unsupported;
            const HRESULT created = shape == 0 ? unsupported.InitializeCube(DXGI_FORMAT_R8G8B8A8_UNORM, 4u, 4u, 1u, 1u) :
                shape == 1 ? unsupported.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 4u, 4u, 2u, 1u) :
                shape == 2 ? unsupported.Initialize3D(DXGI_FORMAT_R8G8B8A8_UNORM, 4u, 4u, 4u, 1u) :
                             unsupported.Initialize1D(DXGI_FORMAT_R8G8B8A8_UNORM, 4u, 1u, 1u);
            Require(SUCCEEDED(created), "create non-2D source shape");
            const auto unsupported_path = root / ("unsupported-" + std::to_string(shape) + ".dds");
            // Legacy DDS headers cannot distinguish a 1D texture from a one-row 2D texture.
            SaveDds(unsupported, unsupported_path, DirectX::DDS_FLAGS_FORCE_DX10_EXT);
            DirectX::TexMetadata authored_metadata{};
            Require(SUCCEEDED(DirectX::GetMetadataFromDDSFile(unsupported_path.c_str(), DirectX::DDS_FLAGS_NONE, authored_metadata)) &&
                    authored_metadata.dimension == unsupported.GetMetadata().dimension &&
                    authored_metadata.arraySize == unsupported.GetMetadata().arraySize && authored_metadata.depth == unsupported.GetMetadata().depth,
                    "non-2D fixture retains its authored dimension, array size and depth on disk");
            decoded._pixel_data = {42u};
            Require(!TextureImporter::DecodeExternal(unsupported_path.wstring(), settings, decoded) && decoded._pixel_data.empty() &&
                    decoded._subresources.empty() && decoded._desc._width == 0u, "non-2D source rejects without flattening faces, layers or depth");
        }
        { std::ofstream corrupt(root / "corrupt.dds", std::ios::binary); corrupt << "DDS truncated"; }
        Require(!TextureImporter::DecodeExternal((root / "corrupt.dds").wstring(), settings, decoded), "malformed DDS rejects");
        Require(!TextureImporter::DecodeExternal((root / "missing.png").wstring(), settings, decoded), "missing file rejects");
        TextureArtifact invalid;
        invalid._desc._dimension = Render::ETextureDimension::kCube;
        invalid._desc._mip_count = 1u;
        invalid._subresources.push_back({0u, 4u});
        Require(!CreateTextureFromArtifact(invalid), "Texture2D factory rejects cube metadata before any GPU allocation");
    }

    void CheckCanonicalImportedPng(const fs::path &root)
    {
        Render::TextureDesc desc;
        desc._width = 2u;
        desc._height = 1u;
        desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        desc._is_readable = false;
        Render::Texture2D texture(desc);
        HeapVector<u8, EMemoryTag::kResource> expected{255u, 0u, 0u, 255u, 0u, 255u, 0u, 128u};
        texture.SetImportedPixelData(expected, {{0u, expected.size()}});
        const auto path = root / "canonical-imported.png";
        texture.EncodeToPng(path);
        TextureImportSetting setting;
        setting._is_srgb = false;
        setting._generate_mipmap = false;
        setting._compression = ETextureCompression::kNone;
        TextureArtifact decoded;
        Require(TextureImporter::DecodeExternal(path.wstring(), setting, decoded), "independently decode PNG encoded from imported texture backing");
        Require(decoded._pixel_data.size() == expected.size() && std::memcmp(decoded._pixel_data.data(), expected.data(), expected.size()) == 0,
                "PNG encoding reads canonical imported pixels instead of a redundant zero-filled shadow");
        const auto reject_unsupported = [&](Render::Texture2D &unsupported, const char *name)
        {
            const auto output = root / name;
            bool rejected = false;
            try
            {
                unsupported.EncodeToPng(output);
            }
            catch (const std::invalid_argument &error)
            {
                rejected = String(error.what()).find("RGBA8") != String::npos;
            }
            Require(rejected && !fs::exists(output), "PNG encoder rejects unsupported channel/byte layouts before writing a file");
        };
        desc._format = EALGFormat::kALGFormatR8_UNORM;
        Render::Texture2D single_channel(desc);
        single_channel.SetImportedPixelData({255u, 128u}, {{0u, 2u}});
        reject_unsupported(single_channel, "unsupported-r8.png");
        desc._format = EALGFormat::kALGFormatR32_FLOAT;
        Render::Texture2D floating(desc);
        const std::array<f32, 2u> float_values{1.0f, 2.0f};
        HeapVector<u8, EMemoryTag::kResource> float_bytes(sizeof(float_values));
        std::memcpy(float_bytes.data(), float_values.data(), sizeof(float_values));
        floating.SetImportedPixelData(std::move(float_bytes), {{0u, sizeof(float_values)}});
        reject_unsupported(floating, "unsupported-r32f.png");
        desc._format = EALGFormat::kALGFormatB8G8R8A8_UNORM;
        Render::Texture2D bgra(desc);
        bgra.SetImportedPixelData(expected, {{0u, expected.size()}});
        reject_unsupported(bgra, "unsupported-bgra.png");
    }

    void CheckIesProfile(const fs::path &root)
    {
        const auto path = root / "synthetic-isotropic.ies";
        { std::ofstream f(path); f << "IESNA:LM-63-2002\n[TEST] synthetic\nTILT=NONE\n"
            "1 -1 2 3 1 1 2 0.1 0.1 0.1\n1 1 10\n0 90 180\n0\n10 10 10\n"; }
        const auto settings = TextureImportSetting::DefaultForSourceExtension(".IES");
        Require(settings._content == ETextureContent::kLightProfile && !settings._is_srgb && !settings._generate_mipmap &&
                settings._compression == ETextureCompression::kNone, "IES defaults exact float linear no mip/BC");
        TextureArtifact artifact;
        TextureImporter importer;
        Require(importer.Import(path.wstring(), settings, artifact), "LM63 absolute photometric import");
        Require(artifact._desc._width == 361u && artifact._desc._height == 722u && artifact._desc._mip_count == 1u &&
                artifact._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT, "exact photometric atlas format and dimensions");
        const auto read = [&artifact](u32 x,u32 y)
        {
            std::array<float,4> v{};
            std::memcpy(v.data(), artifact._pixel_data.data()+artifact._subresources[0]._offset+(y*361u+x)*sizeof(v), sizeof(v));
            return v;
        };
        const auto header=read(0,0);
        Require(header[0]==731249.f && std::abs(header[1]-20.f*4.f*3.14159265358979323846f)<.01f && header[2]==20.f && header[3]==180.f,
                "header magic, exact integrated lumens, multiplied peak cd and support");
        for (const auto x : {0u,90u,360u}) for (const auto y : {1u,360u,721u})
            Require(read(x,y)[0]==20.f, "isotropic table is periodic and multiplier applied exactly once");
        const auto bad=root/"unsupported-tilt.ies";
        { std::ofstream f(bad); f << "IESNA:LM-63-2002\nTILT=INCLUDE\n1 1 1 3 1 1 2 0 0 0\n"; }
        Require(!importer.Import(bad.wstring(),settings,artifact), "unimplemented tilt rejects");
    }

    void CheckLtc(const fs::path &source_root)
    {
        TextureImportSetting settings;
        settings._generate_mipmap = false;
        settings._is_srgb = false;
        for (const auto *name : {"ltc_1.dds", "ltc_2.dds"})
        {
            const auto path = source_root / "Engine/Res/Textures" / name;
            DirectX::ScratchImage source;
            Require(SUCCEEDED(DirectX::LoadFromDDSFile(path.c_str(), DirectX::DDS_FLAGS_NONE, nullptr, source)), "read actual LTC source");
            TextureArtifact decoded;
            Require(TextureImporter::DecodeExternal(path.wstring(), settings, decoded), "decode actual engine LTC table");
            Require(decoded._desc._is_linear && decoded._desc._width == source.GetMetadata().width, "LTC linear dimensions retained");
            RequireExactBytes(decoded, source);
        }
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 3) return 2;
    const fs::path root(argv[1]), source_root(argv[2]);
    if (!root.is_absolute() || !source_root.is_absolute() || fs::exists(root)) return 2;
    fs::create_directories(root);
    fs::current_path(root);
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com_result)) return 2;
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        CheckFloatDds(root);
        CheckHdrAndSrgbMips(root);
        CheckCompressedAndInvalid(root);
        CheckCanonicalImportedPng(root);
        CheckIesProfile(root);
        CheckLtc(source_root);
        std::cout << "TextureExternalDecodeSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "TextureExternalDecodeSmoke FAIL: " << error.what() << '\n';
        result = 1;
    }
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Get().Finalize();
    LogMgr::Shutdown();
    CoUninitialize();
    return result;
}
