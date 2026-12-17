// CPU-only EXR regression. Link Engine and OpenEXR::OpenEXR; no Application, asset publication or GPU initialization.
// --output <fresh F:/.../TestArtifacts/...> [--engine-log <log> | --paths <UTF-8 one-path-per-line>] [--expected-count 84]
#include "Assets/TextureImporter.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include <ImfChannelList.h>
#include <ImfDeepFrameBuffer.h>
#include <ImfDeepScanLineOutputFile.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfInputFile.h>
#include <ImfMultiPartOutputFile.h>
#include <ImfOutputFile.h>
#include <ImfOutputPart.h>
#include <ImfPartType.h>
#include <ImfStdIO.h>
#include <ImfTileDescription.h>
#include <ImfTiledOutputFile.h>
#include <half.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <objbase.h>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    namespace exr = OPENEXR_IMF_NAMESPACE;
    namespace math = IMATH_NAMESPACE;
    using Pixel = std::array<float, 4>;
    std::atomic<u64> s_checks{0};

    void Require(bool value, const char *message)
    {
        ++s_checks;
        if (!value)
            throw std::runtime_error(message);
    }

    std::string Utf8(const fs::path &path)
    {
        const auto text = path.u8string();
        return {reinterpret_cast<const char *>(text.data()), text.size()};
    }

    std::string Json(const std::string &text)
    {
        std::string result = "\"";
        for (const unsigned char c : text)
        {
            if (c == '\\' || c == '"')
                result += '\\';
            if (c == '\n')
                result += "\\n";
            else if (c == '\r')
                result += "\\r";
            else if (c == '\t')
                result += "\\t";
            else if (c < 32u)
                result += '?';
            else
                result += static_cast<char>(c);
        }
        return result + '"';
    }

    struct Oracle
    {
        u32 _width = 0, _height = 0;
        std::vector<Pixel> _pixels;
    };

    Oracle ReadOracle(const fs::path &path)
    {
        exr::InputFile input(Utf8(path).c_str(), 0);
        const auto box = input.header().dataWindow();
        Oracle result;
        result._width = static_cast<u32>(box.max.x - box.min.x + 1);
        result._height = static_cast<u32>(box.max.y - box.min.y + 1);
        Require(result._width && result._height && result._width <= 16384 && result._height <= 16384, "oracle dimensions");
        result._pixels.resize(static_cast<size_t>(result._width) * result._height);
        exr::FrameBuffer buffer;
        const auto &channels = input.header().channels();
        size_t count = 0;
        for (auto it = channels.begin(); it != channels.end(); ++it)
            ++count;
        const bool single = count == 1;
        const std::array<const char *, 4> names{"R", "G", "B", "A"};
        for (size_t channel = 0; channel < (single ? 1u : 4u); ++channel)
        {
            const char *name = single ? channels.begin().name() : names[channel];
            buffer.insert(name, exr::Slice::Make(exr::FLOAT, result._pixels[0].data() + channel, box,
                sizeof(Pixel), result._width * sizeof(Pixel), 1, 1, channel == 3 ? 1.0 : 0.0));
        }
        input.setFrameBuffer(buffer);
        input.readPixels(box.min.y, box.max.y);
        if (single)
        {
            for (auto &pixel : result._pixels)
                pixel.fill(pixel[0]);
        }
        return result;
    }

    // OutputFile requires matching Slice/channel types. Do not rely on writer-side FLOAT->HALF conversion.
    void WriteFixture(const fs::path &path, exr::Compression compression, exr::PixelType type,
                      const std::vector<std::string> &names, bool tiled = false, int origin = 0, int sampling = 1,
                      int width = 1024, int height = 512, bool gradient = false)
    {
        const math::Box2i box(math::V2i(origin, -origin), math::V2i(origin + width - 1, -origin + height - 1));
        exr::Header header(width, height);
        header.dataWindow() = box;
        header.compression() = compression;
        std::vector<std::vector<unsigned char>> planes(names.size());
        const std::array<float, 5> values{-.25f, 16.0f, .5f, .375f, 5.0f};
        const std::array<unsigned int, 5> integers{1, 4097, 16, 3, 5};
        exr::FrameBuffer buffer;
        for (size_t channel = 0; channel < names.size(); ++channel)
        {
            header.channels().insert(names[channel], exr::Channel(type, sampling, sampling));
            const size_t stride = type == exr::HALF ? sizeof(math::half) : sizeof(float);
            auto &plane = planes[channel];
            plane.resize(static_cast<size_t>(width) * height * stride);
            for (size_t offset = 0; offset < plane.size(); offset += stride)
            {
                const size_t pixel_index = offset / stride;
                const float sample = gradient ? values[channel] + static_cast<float>(pixel_index % width) / width
                    + static_cast<float>(pixel_index / width) / height : values[channel];
                if (type == exr::HALF)
                {
                    const math::half value(sample);
                    std::memcpy(plane.data() + offset, &value, stride);
                }
                else if (type == exr::UINT)
                    std::memcpy(plane.data() + offset, &integers[channel], stride);
                else
                    std::memcpy(plane.data() + offset, &sample, stride);
            }
            buffer.insert(names[channel], exr::Slice::Make(type, plane.data(), box, stride, width * stride, sampling, sampling));
        }
        if (tiled)
        {
            header.setTileDescription(exr::TileDescription(32, 16, exr::ONE_LEVEL));
            exr::TiledOutputFile output(Utf8(path).c_str(), header, 0);
            output.setFrameBuffer(buffer);
            output.writeTiles(0, output.numXTiles() - 1, 0, output.numYTiles() - 1);
        }
        else
        {
            exr::OutputFile output(Utf8(path).c_str(), header, 0);
            output.setFrameBuffer(buffer);
            output.writePixels(height);
        }
    }

    void CheckLayout(const TextureArtifact &artifact, u32 width, u32 height, bool mips)
    {
        Require(artifact._desc._width == width && artifact._desc._height == height && artifact._desc._is_linear &&
            artifact._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && artifact._desc._array_size == 1 &&
            artifact._desc._dimension == Render::ETextureDimension::kTex2D, "linear float RGBA artifact layout");
        u16 expected_mips = 1;
        if (mips)
        {
            for (u32 size = std::max(width, height); size > 1; size >>= 1)
                ++expected_mips;
        }
        Require(artifact._desc._mip_count == expected_mips && artifact._subresources.size() == expected_mips, "exact mip count");
        for (const auto &sub : artifact._subresources)
        {
            Require(sub._offset <= artifact._pixel_data.size() && sub._size <= artifact._pixel_data.size() - sub._offset &&
                sub._size % sizeof(float) == 0, "valid float subresource extent");
            bool finite = true;
            for (u64 offset = sub._offset; offset < sub._offset + sub._size; offset += sizeof(float))
            {
                float value;
                std::memcpy(&value, artifact._pixel_data.data() + offset, sizeof(value));
                finite = finite && std::isfinite(value);
            }
            Require(finite, "finite decoded HDR values including mips");
        }
        Require(artifact._subresources[0]._size == static_cast<u64>(width) * height * sizeof(Pixel), "packed RGBA base extent");
    }

    void CheckPixels(const TextureArtifact &artifact, const std::vector<Pixel> &expected, float tolerance)
    {
        const auto offset = artifact._subresources[0]._offset;
        bool matches = true;
        for (size_t index = 0; index < expected.size(); ++index)
        {
            Pixel actual;
            std::memcpy(actual.data(), artifact._pixel_data.data() + offset + index * sizeof(Pixel), sizeof(Pixel));
            for (size_t channel = 0; channel < 4; ++channel)
                matches = matches && std::isfinite(expected[index][channel]) &&
                    std::abs(actual[channel] - expected[index][channel]) <= tolerance * (1.0f + std::abs(expected[index][channel]));
        }
        Require(matches, "decoded sample differs from independent OpenEXR oracle/known constant");
    }

    void CheckDecode(const fs::path &path, const Pixel *constant = nullptr, bool generate_mips = true)
    {
        TextureImportSetting settings;
        settings._is_srgb = true; // HDR must stay linear even when requested as a color material input.
        settings._is_readable = true;
        settings._generate_mipmap = generate_mips;
        for (const u32 limit : {0u, 512u})
        {
            u64 estimate = 0;
            Require(TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, limit, estimate) && estimate > 0,
                "supported EXR admission estimate");
        }
        const auto oracle = ReadOracle(path);
        if (constant)
        {
            bool matches = true;
            for (const auto &pixel : oracle._pixels)
            {
                for (size_t channel = 0; channel < 4; ++channel)
                    matches = matches && std::abs(pixel[channel] - (*constant)[channel]) <= .02f * (1.0f + std::abs((*constant)[channel]));
            }
            Require(matches, "OpenEXR fixture preserves known negative/HDR/alpha values (lossy codec tolerance)");
        }
        {
            TextureArtifact full;
            Require(TextureImporter::DecodeExternal(path.wstring(), settings, full), "full EXR decode");
            CheckLayout(full, oracle._width, oracle._height, generate_mips);
            CheckPixels(full, oracle._pixels, 1e-5f);
        }
        TextureArtifact preview;
        Require(TextureImporter::DecodeExternalPreview(path.wstring(), settings, 512, preview), "512 EXR preview decode");
        const u32 longest = std::max(oracle._width, oracle._height);
        const u32 width = longest <= 512 ? oracle._width : std::max(1u, static_cast<u32>(static_cast<u64>(oracle._width) * 512 / longest));
        const u32 height = longest <= 512 ? oracle._height : std::max(1u, static_cast<u32>(static_cast<u64>(oracle._height) * 512 / longest));
        CheckLayout(preview, width, height, generate_mips);
        if (constant)
        {
            // Constant planes are an independent filtering oracle; arbitrary real-image preview pixels are not compared.
            CheckPixels(preview, std::vector<Pixel>(static_cast<size_t>(width) * height, oracle._pixels[0]), 1e-4f);
        }
        else if (longest <= 512)
            CheckPixels(preview, oracle._pixels, 1e-5f);
    }

    void CheckAdmissionModels(const fs::path &root)
    {
        const auto path = root / "admission-header.exr";
        const auto write_header = [&](int width, int height, exr::PixelType type, exr::Compression compression, bool tiled = false)
        {
            exr::Header header(width, height);
            header.compression() = compression;
            for (const auto *name : {"R", "G", "B", "A"})
            {
                header.channels().insert(name, exr::Channel(type));
            }
            if (tiled)
            {
                header.setTileDescription(exr::TileDescription(32, 32));
                header.setType(exr::TILEDIMAGE);
            }
            std::ofstream output(path, std::ios::binary);
            exr::StdOFStream stream(output, "header-only admission fixture");
            const char prefix[]{0x76, 0x2f, 0x31, 0x01, 0x02, static_cast<char>(tiled ? 0x02 : 0x00), 0x00, 0x00};
            stream.write(prefix, sizeof(prefix));
            header.writeTo(stream, tiled);
        };
        TextureImportSetting settings;
        for (const auto compression : {exr::ZIP_COMPRESSION, exr::DWAA_COMPRESSION})
        {
            for (const u32 extent : {1024u, 2048u, 4096u})
            {
                write_header(extent, extent, exr::HALF, compression);
                u64 preview = 0u, full = 0u, other_preview = 0u;
                Require(TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, 512u, preview), "measured EXR header-only estimate");
                Require(TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, 0u, full) &&
                    TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, 256u, other_preview), "EXR fallback estimates remain available");
                Require(preview >= static_cast<u64>(extent) * extent * 16u + 32u * 1024u * 1024u,
                    "EXR allowance covers direct RGBA32F plus fixed margin");
                Require(full >= static_cast<u64>(extent) * extent * 64u && other_preview >= full,
                    "original and unmeasured preview size retain conservative source workspace");
                if (extent >= 2048u)
                {
                    Require(preview < full, "large measured preview releases obsolete full-image workspace headroom");
                }
                if (extent == 4096u)
                {
                    Require(preview > 256ull * 1024u * 1024u && preview * 2u < 768ull * 1024u * 1024u,
                        "two measured 4K previews fit the existing 768 MiB pool without dropping below one source image");
                }
            }
        }
        const auto fallback = [&](int width, int height, exr::PixelType type, exr::Compression compression, bool tiled = false)
        {
            write_header(width, height, type, compression, tiled);
            u64 preview = 0u;
            Require(TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, 512u, preview) &&
                preview >= static_cast<u64>(width) * height * 64u, "unmeasured EXR layout retains legacy workspace");
        };
        fallback(4096, 4096, exr::FLOAT, exr::ZIP_COMPRESSION);
        fallback(4096, 4096, exr::UINT, exr::ZIP_COMPRESSION);
        fallback(4096, 4096, exr::HALF, exr::PIZ_COMPRESSION);
        fallback(4096, 4096, exr::HALF, exr::DWAB_COMPRESSION);
        fallback(4096, 4096, exr::HALF, exr::ZIP_COMPRESSION, true);
        fallback(4096, 2048, exr::HALF, exr::ZIP_COMPRESSION);
        fallback(3072, 3072, exr::HALF, exr::ZIP_COMPRESSION);
        fallback(8192, 8192, exr::HALF, exr::ZIP_COMPRESSION);
    }

    void CheckRejected(const fs::path &path, bool header_must_reject = true)
    {
        TextureImportSetting settings;
        for (const u32 limit : {0u, 512u})
        {
            u64 estimate = 123;
            const bool admitted = TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, limit, estimate);
            if (header_must_reject)
                Require(!admitted && estimate == 0, "unsupported/corrupt EXR header rejected");
            TextureArtifact artifact;
            artifact._pixel_data.push_back(7);
            const bool decoded = limit ? TextureImporter::DecodeExternalPreview(path.wstring(), settings, limit, artifact)
                                       : TextureImporter::DecodeExternal(path.wstring(), settings, artifact);
            Require(!decoded && artifact._pixel_data.empty() && artifact._subresources.empty(), "failed decode clears output");
        }
    }

    void WriteDeep(const fs::path &path)
    {
        exr::Header header(1, 1);
        header.setType(exr::DEEPSCANLINE);
        header.compression() = exr::ZIPS_COMPRESSION;
        header.channels().insert("R", exr::Channel(exr::FLOAT));
        unsigned int count = 1;
        float value = 2, *pointer = &value;
        exr::DeepFrameBuffer buffer;
        buffer.insertSampleCountSlice(exr::Slice(exr::UINT, reinterpret_cast<char *>(&count), sizeof(count), sizeof(count)));
        buffer.insert("R", exr::DeepSlice(exr::FLOAT, reinterpret_cast<char *>(&pointer), sizeof(pointer), sizeof(pointer), sizeof(value)));
        exr::DeepScanLineOutputFile output(Utf8(path).c_str(), header, 0);
        output.setFrameBuffer(buffer);
        output.writePixels(1);
    }

    void WriteMultipart(const fs::path &path)
    {
        std::array<exr::Header, 2> headers{exr::Header(1, 1), exr::Header(1, 1)};
        for (size_t index = 0; index < headers.size(); ++index)
        {
            headers[index].setName("part" + std::to_string(index));
            headers[index].setType(exr::SCANLINEIMAGE);
            headers[index].channels().insert("Y", exr::Channel(exr::FLOAT));
        }
        exr::MultiPartOutputFile output(Utf8(path).c_str(), headers.data(), 2, false, 0);
        float value = 1;
        exr::FrameBuffer buffer;
        buffer.insert("Y", exr::Slice(exr::FLOAT, reinterpret_cast<char *>(&value), sizeof(value), sizeof(value)));
        for (int index = 0; index < 2; ++index)
        {
            exr::OutputPart part(output, index);
            part.setFrameBuffer(buffer);
            part.writePixels(1);
        }
    }
}

int wmain(int argc, wchar_t **argv)
{
    fs::path root, list_path, log_path;
    size_t expected_count = 0;
    for (int index = 1; index < argc; ++index)
    {
        if (index + 1 >= argc)
            return 2;
        const std::wstring option(argv[index]);
        const fs::path value(argv[++index]);
        if (option == L"--output")
            root = value;
        else if (option == L"--paths")
            list_path = value;
        else if (option == L"--engine-log")
            log_path = value;
        else if (option == L"--expected-count")
        {
            try { expected_count = std::stoull(value.wstring()); }
            catch (...) { return 2; }
        }
        else
            return 2;
    }
    bool artifact_root = false;
    for (const auto &part : root)
        artifact_root = artifact_root || _wcsicmp(part.c_str(), L"TestArtifacts") == 0;
    if (!root.is_absolute() || _wcsicmp(root.root_name().c_str(), L"F:") != 0 || !artifact_root || fs::exists(root) ||
        (!list_path.empty() && !log_path.empty()))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com_result))
        return 2;
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    size_t cases = 0, failures = 0, external_count = 0;
    std::ofstream results(root / "cases.jsonl", std::ios::binary);
    const auto run = [&](const std::string &name, const std::function<void()> &test)
    {
        ++cases;
        try
        {
            test();
            results << "{\"case\":" << Json(name) << ",\"status\":\"PASS\"}\n";
        }
        catch (const std::exception &error)
        {
            ++failures;
            results << "{\"case\":" << Json(name) << ",\"status\":\"FAIL\",\"error\":" << Json(error.what()) << "}\n";
        }
        results.flush();
    };
    run("synthetic_case_dispatch", [&]
    {
        run("measured_exr_admission_and_fallbacks", [&] { CheckAdmissionModels(root); });
        const Pixel rgba{-.25f, 16, .5f, .375f}, rgb{-.25f, 16, .5f, 1};
        for (int compression = exr::NO_COMPRESSION; compression <= exr::DWAB_COMPRESSION; ++compression)
        {
            const bool dwa = compression == exr::DWAA_COMPRESSION || compression == exr::DWAB_COMPRESSION;
            for (const auto type : {exr::HALF, exr::FLOAT})
            {
                if (!dwa && type == exr::FLOAT)
                    continue;
                for (const bool alpha : {false, true})
                {
                    if (!dwa && !alpha)
                        continue;
                    const auto name = "compression_" + std::to_string(compression) + "_type_" + std::to_string(type) + (alpha ? "_rgba" : "_rgb");
                    run(name, [&]
                    {
                        const auto file = root / (name + ".exr");
                        WriteFixture(file, static_cast<exr::Compression>(compression), type,
                            alpha ? std::vector<std::string>{"R", "G", "B", "A"} : std::vector<std::string>{"R", "G", "B"});
                        CheckDecode(file, alpha ? &rgba : &rgb, false);
                    });
                }
            }
        }
        for (const auto &name : {"Y", "A", "custom"})
        {
            run(std::string("single_") + name, [&]
            {
                const auto file = root / (std::string("single_") + name + ".exr");
                WriteFixture(file, exr::ZIP_COMPRESSION, exr::FLOAT, {name});
                const Pixel value{-.25f, -.25f, -.25f, -.25f};
                CheckDecode(file, &value);
            });
        }
        run("tiled_nonzero_window", [&]
        {
            const auto file = root / "tiled.exr";
            WriteFixture(file, exr::ZIP_COMPRESSION, exr::HALF, {"R", "G", "B", "A"}, true, 19, 1, 256, 128, true);
            CheckDecode(file);
        });
        run("scanline_negative_origin", [&]
        {
            const auto file = root / "origin.exr";
            WriteFixture(file, exr::PIZ_COMPRESSION, exr::FLOAT, {"R", "G", "B", "A"}, false, -23, 1, 256, 128, true);
            CheckDecode(file);
        });
        run("uint_numeric_conversion", [&]
        {
            const auto file = root / "uint.exr";
            WriteFixture(file, exr::ZIP_COMPRESSION, exr::UINT, {"R", "G", "B"});
            const Pixel value{1, 4097, 16, 1};
            CheckDecode(file, &value);
        });
        const std::array<std::vector<std::string>, 3> rejected_channels{{{"R", "G"}, {"R", "G", "B", "A", "Z"}, {"beauty.R", "beauty.G", "beauty.B"}}};
        for (const auto &names : rejected_channels)
        {
            run("reject_channels_" + names[0] + "_" + std::to_string(names.size()), [&]
            {
                const auto file = root / "unsupported_channels.exr";
                WriteFixture(file, exr::ZIP_COMPRESSION, exr::FLOAT, names);
                CheckRejected(file);
            });
        }
        run("reject_subsampling", [&]
        {
            const auto file = root / "subsample.exr";
            WriteFixture(file, exr::ZIP_COMPRESSION, exr::FLOAT, {"R", "G", "B"}, false, 0, 2);
            CheckRejected(file);
        });
        run("reject_deep", [&] { const auto file = root / "deep.exr"; WriteDeep(file); CheckRejected(file); });
        run("reject_multipart", [&] { const auto file = root / "multipart.exr"; WriteMultipart(file); CheckRejected(file); });
        run("reject_oversize", [&]
        {
            const auto file = root / "oversize.exr";
            WriteFixture(file, exr::ZIP_COMPRESSION, exr::FLOAT, {"Y"}, false, 0, 1, 16385, 1);
            CheckRejected(file);
        });
        run("reject_bad_header", [&]
        {
            const auto file = root / "bad.exr";
            { std::ofstream output(file, std::ios::binary); output << "not an EXR"; }
            CheckRejected(file);
        });
        run("reject_truncated_pixels", [&]
        {
            const auto file = root / "truncated.exr";
            WriteFixture(file, exr::DWAA_COMPRESSION, exr::HALF, {"R", "G", "B", "A"});
            fs::resize_file(file, fs::file_size(file) - 20);
            CheckRejected(file, false); // Header-only admission is allowed to succeed; pixel decode must fail.
        });
    });
    run("external_list", [&]
    {
        std::set<fs::path> paths;
        const auto input_path = list_path.empty() ? log_path : list_path;
        if (!input_path.empty())
        {
            std::ifstream input(input_path, std::ios::binary);
            Require(input.good(), "open external EXR list/log");
            std::string line;
            const std::string marker = "Texture unavailable; importing material without it: ";
            while (std::getline(input, line))
            {
                while (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (!log_path.empty())
                {
                    const auto position = line.find(marker);
                    if (position == std::string::npos)
                        continue;
                    line.erase(0, position + marker.size());
                }
                if (line.empty())
                    continue;
                const auto path = fs::u8path(line);
                if (path.extension() == L".exr")
                    paths.insert(path);
            }
            Require(!paths.empty(), "external source list must not silently validate zero files");
        }
        external_count = paths.size();
        Require(expected_count == 0 || expected_count == external_count, "exact expected distinct external EXR count");
        std::ofstream manifest(root / "external_paths.txt", std::ios::binary);
        for (const auto &path : paths)
        {
            manifest << Utf8(path) << '\n';
            run("external:" + Utf8(path), [&] { CheckDecode(path); });
        }
        if (paths.size() >= 4)
        {
            run("four_parallel_previews", [&]
            {
                std::vector<std::future<void>> workers;
                auto it = paths.begin();
                for (size_t index = 0; index < 4; ++index, ++it)
                {
                    const auto file = *it;
                    workers.emplace_back(std::async(std::launch::async, [file]
                    {
                        const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        Require(SUCCEEDED(initialized), "parallel worker MTA");
                        struct ComScope { ~ComScope() { CoUninitialize(); } } com_scope;
                        TextureImportSetting setting;
                        TextureArtifact artifact;
                        u64 estimate = 0;
                        Require(TextureImporter::EstimateExternalDecodeMemory(file.wstring(), setting, 512, estimate) && estimate,
                            "concurrent EXR estimate");
                        Require(TextureImporter::DecodeExternalPreview(file.wstring(), setting, 512, artifact), "concurrent EXR preview");
                        Require(artifact._desc._width <= 512 && artifact._desc._height <= 512, "concurrent preview extent");
                        CheckLayout(artifact, artifact._desc._width, artifact._desc._height, true);
                    }));
                }
                for (auto &worker : workers)
                    worker.get();
            });
        }
    });
    std::ofstream summary(root / "summary.json", std::ios::binary);
    summary << "{\"status\":\"" << (failures ? "FAIL" : "PASS") << "\",\"cases\":" << cases << ",\"failures\":" << failures
            << ",\"checks\":" << s_checks.load() << ",\"external_count\":" << external_count
            << ",\"scope\":\"CPU EXR decode/estimate/preview; full pixels vs OpenEXR oracle, constant preview oracle; no GPU or performance acceptance\"}\n";
    std::cout << "TextureExrDecodeSmoke " << (failures ? "FAIL" : "PASS") << " cases=" << cases << " external=" << external_count << '\n';
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Get().Finalize();
    LogMgr::Shutdown();
    CoUninitialize();
    return failures ? 1 : 0;
}
