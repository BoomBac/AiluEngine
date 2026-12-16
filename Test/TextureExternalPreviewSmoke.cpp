#include "Assets/TextureImporter.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include <DirectXTex.h>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>
#include <iostream>
#include <stdexcept>
#include <objbase.h>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;

    void Require(bool valid, const char *message)
    {
        ++s_checks;
        if (!valid)
            throw std::runtime_error(message);
    }

    void SaveDds(const DirectX::ScratchImage &image, const fs::path &path)
    {
        Require(SUCCEEDED(DirectX::SaveToDDSFile(image.GetImages(), image.GetImageCount(), image.GetMetadata(),
                                               DirectX::DDS_FLAGS_NONE, path.c_str())), "write DDS fixture");
    }

    void Run(const fs::path &root)
    {
        TextureImportSetting setting;
        setting._is_readable = true;
        DirectX::ScratchImage checker;
        Require(SUCCEEDED(checker.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 1024u, 256u, 1u, 1u)), "allocate checker");
        const auto *base = checker.GetImage(0u, 0u, 0u);
        for (size_t y = 0u; y < base->height; ++y)
        {
            for (size_t x = 0u; x < base->width; ++x)
            {
                const u8 value = ((x + y) & 1u) ? 255u : 0u;
                const std::array<u8, 4u> pixel{value, value, value, 255u};
                std::memcpy(base->pixels + y * base->rowPitch + x * 4u, pixel.data(), pixel.size());
            }
        }
        const auto png_path = root / L"预览_checker.png";
        Require(SUCCEEDED(DirectX::SaveToWICFile(*base, DirectX::WIC_FLAGS_NONE, DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG),
                                               png_path.c_str())), "write PNG");
        TextureArtifact preview, full;
        Require(TextureImporter::DecodeExternalPreview(png_path.wstring(), setting, 512u, preview), "decode 512 preview");
        Require(preview._desc._width == 512u && preview._desc._height == 128u && preview._desc._mip_count == 10u &&
                !preview._desc._is_linear && preview._desc._is_readable && preview._subresources.size() == 10u,
                "aspect ratio, complete preview mips, color/readable flags");
        Require(preview._pixel_data.size() < 512u * 128u * 4u * 2u, "preview payload bounded by resized mips");
        Require(TextureImporter::DecodeExternal(png_path.wstring(), setting, full) && full._desc._width == 1024u &&
                full._desc._height == 256u, "full decode remains full resolution");
        setting._generate_mipmap = false;
        Require(TextureImporter::DecodeExternalPreview(png_path.wstring(), setting, 1u, preview), "sRGB average preview");
        Require(preview._desc._width == 1u && preview._desc._height == 1u && preview._desc._mip_count == 1u &&
                preview._pixel_data[0] >= 186u && preview._pixel_data[0] <= 190u && preview._pixel_data[3] == 255u,
                "sRGB averaging occurs in linear light, alpha unaffected");
        setting._is_srgb = false;
        setting._content = ETextureContent::kData;
        Require(TextureImporter::DecodeExternalPreview(png_path.wstring(), setting, 1u, preview) && preview._desc._is_linear &&
                preview._pixel_data[0] >= 126u && preview._pixel_data[0] <= 129u, "data averages encoded numeric channels");
        setting._content = ETextureContent::kNormal;
        TextureArtifact normal;
        Require(TextureImporter::DecodeExternalPreview(png_path.wstring(), setting, 1u, normal) && normal._pixel_data == preview._pixel_data,
                "normal retains existing numeric channel filtering without new renormalization/swizzle");
        Require(TextureImporter::DecodeExternalPreview(png_path.wstring(), setting, 2048u, preview) && preview._desc._width == 1024u &&
                preview._desc._height == 256u && preview._desc._mip_count == 1u, "never upscale, no generated mips when disabled");
        DirectX::ScratchImage non_power;
        Require(SUCCEEDED(non_power.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 1001u, 333u, 1u, 1u)), "allocate NPOT reduction fixture");
        std::memset(non_power.GetPixels(), 128, non_power.GetPixelsSize());
        const auto non_power_path = root / "non-power.dds";
        SaveDds(non_power, non_power_path);
        setting._generate_mipmap = true;
        Require(TextureImporter::DecodeExternalPreview(non_power_path.wstring(), setting, 512u, preview) && preview._desc._width == 512u &&
                preview._desc._height == 170u && preview._desc._mip_count == 10u, "arbitrary aspect reduction and NPOT mip generation");
        Require(preview._pixel_data[0] == 128u, "NPOT triangle reduction preserves constant numeric samples");
        DirectX::ScratchImage thin;
        Require(SUCCEEDED(thin.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 1024u, 1u, 1u, 1u)), "allocate thin texture fixture");
        std::memset(thin.GetPixels(), 128, thin.GetPixelsSize());
        const auto thin_path = root / "thin.dds";
        SaveDds(thin, thin_path);
        Require(TextureImporter::DecodeExternalPreview(thin_path.wstring(), setting, 512u, preview) && preview._desc._width == 512u &&
                preview._desc._height == 1u && preview._desc._mip_count == 10u, "one-pixel axis reduction and mip generation");

        DirectX::ScratchImage floating;
        Require(SUCCEEDED(floating.Initialize2D(DXGI_FORMAT_R32G32B32A32_FLOAT, 1024u, 512u, 1u, 1u)), "allocate float DDS");
        const auto *float_base = floating.GetImage(0u, 0u, 0u);
        const std::array<float, 4u> float_pixel{4.0f, .5f, -2.0f, 1.0f};
        for (size_t y = 0u; y < float_base->height; ++y)
        {
            for (size_t x = 0u; x < float_base->width; ++x)
                std::memcpy(float_base->pixels + y * float_base->rowPitch + x * sizeof(float_pixel), float_pixel.data(), sizeof(float_pixel));
        }
        const auto float_path = root / "float.dds";
        SaveDds(floating, float_path);
        setting._is_srgb = true;
        setting._generate_mipmap = true;
        Require(TextureImporter::DecodeExternalPreview(float_path.wstring(), setting, 512u, preview) && preview._desc._is_linear &&
                preview._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && preview._desc._width == 512u &&
                preview._desc._height == 256u, "float preview remains linear and floating despite sRGB setting");
        std::array<float, 4u> actual{};
        std::memcpy(actual.data(), preview._pixel_data.data(), sizeof(actual));
        Require(std::abs(actual[0] - 4.0f) < 1e-5f && std::abs(actual[2] + 2.0f) < 1e-5f, "float HDR range and negative data survive");
        const auto hdr_path = root / "linear.hdr";
        Require(SUCCEEDED(DirectX::SaveToHDRFile(*float_base, hdr_path.c_str())), "write RGBE HDR fixture");
        Require(TextureImporter::DecodeExternalPreview(hdr_path.wstring(), setting, 512u, preview) && preview._desc._is_linear &&
                preview._desc._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT, "RGBE HDR preview remains float/linear");
        std::memcpy(actual.data(), preview._pixel_data.data(), sizeof(actual));
        Require(std::abs(actual[0] - 4.0f) < .05f, "RGBE HDR preview retains values above one");
        DirectX::ScratchImage compressed;
        Require(SUCCEEDED(DirectX::Compress(*base, DXGI_FORMAT_BC3_UNORM, DirectX::TEX_COMPRESS_DEFAULT,
                                            DirectX::TEX_THRESHOLD_DEFAULT, compressed)), "compress DDS base");
        const auto bc_path = root / "compressed.dds";
        SaveDds(compressed, bc_path);
        Require(TextureImporter::DecodeExternalPreview(bc_path.wstring(), setting, 32u, preview) && preview._desc._width == 32u &&
                preview._desc._height == 8u && preview._desc._mip_count == 6u &&
                preview._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB, "compressed DDS decompresses before resize/mips");

        u64 full_budget = 0u, preview_budget = 0u;
        Require(TextureImporter::EstimateExternalDecodeMemory(float_path.wstring(), setting, 0u, full_budget) &&
                TextureImporter::EstimateExternalDecodeMemory(float_path.wstring(), setting, 512u, preview_budget), "header-only float budget");
        const u64 source_pixels = 1024u * 512u;
        Require(full_budget >= source_pixels * 64u && preview_budget >= source_pixels * 64u &&
                preview_budget - full_budget == 512u * 256u * 64u, "preview budget includes full-source scratch plus bounded output headroom");
        Require(TextureImporter::EstimateExternalDecodeMemory(png_path.wstring(), setting, 512u, preview_budget) &&
                preview_budget >= 1024u * 256u * 32u, "WIC header budget keeps full-source scratch");
        std::array<std::future<bool>, 2u> workers;
        for (auto &worker : workers)
        {
            worker = std::async(std::launch::async, [&]
            {
                TextureArtifact independent;
                return TextureImporter::DecodeExternalPreview(png_path.wstring(), setting, 64u, independent) &&
                       independent._desc._width == 64u && independent._desc._height == 16u;
            });
        }
        for (auto &worker : workers)
            Require(worker.get(), "worker owns independent WIC/COM decode and output");
        Require(!TextureImporter::DecodeExternalPreview(png_path.wstring(), setting, 0u, preview) && preview._pixel_data.empty() &&
                preview._desc._width == 0u, "invalid preview size clears prior output");
        Require(!TextureImporter::DecodeExternalPreview((root / "missing.png").wstring(), setting, 512u, preview) &&
                preview._pixel_data.empty(), "missing source rejects without stale payload");
        Require(!TextureImporter::EstimateExternalDecodeMemory((root / "missing.png").wstring(), setting, 512u, preview_budget) &&
                preview_budget == 0u, "unknown estimate rejects and resets budget");
        DirectX::ScratchImage cube;
        Require(SUCCEEDED(cube.InitializeCube(DXGI_FORMAT_R8G8B8A8_UNORM, 4u, 4u, 1u, 1u)), "allocate unsupported cube");
        const auto cube_path = root / "cube.dds";
        SaveDds(cube, cube_path);
        Require(!TextureImporter::DecodeExternalPreview(cube_path.wstring(), setting, 512u, preview) &&
                !TextureImporter::EstimateExternalDecodeMemory(cube_path.wstring(), setting, 512u, preview_budget), "cube rejects decode and estimate");
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
        return 2;
    const fs::path root(argv[1]);
    if (!root.is_absolute() || root.wstring().find(L"F:\\AiluEngine\\TestArtifacts\\") != 0u || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com_result))
        return 2;
    Ailu::Allocator::Init();
    Ailu::LogMgr::Init();
    Ailu::TimeMgr::Init();
    Ailu::TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        Run(root);
        std::cout << "TextureExternalPreviewSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "TextureExternalPreviewSmoke FAIL: " << error.what() << '\n';
        result = 1;
    }
    Ailu::TimeMgr::Get().Finalize();
    Ailu::TimeMgr::Shutdown();
    Ailu::Allocator::Shutdown();
    Ailu::LogMgr::Get().Finalize();
    Ailu::LogMgr::Shutdown();
    CoUninitialize();
    return result;
}
