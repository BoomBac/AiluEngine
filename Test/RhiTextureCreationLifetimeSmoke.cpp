#include "Render/Texture.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;

namespace
{
    struct CpuServices
    {
        CpuServices()
        {
            TimeMgr::Init();
            TimeMgr::Get().Initialize();
            LogMgr::Init();
        }
        ~CpuServices()
        {
            LogMgr::Shutdown();
            TimeMgr::Shutdown();
        }
    };
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 3 || std::wstring(argv[1]) != L"--output") return 2;
    const auto output = std::filesystem::absolute(argv[2]).lexically_normal();
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    std::ofstream csv(output / "constructor-accounting.csv");
    csv << "dimension,format,before,after,rejected,native_absent,expected_delta,result,rt_before,rt_after\n";
    unsigned checks = 0, failures = 0;
    bool runtime_failed = false;
    try
    {
        CpuServices services;
        // Only invalid formats are constructed. No App, ResourceMgr, device, upload or legal-unuploaded lifetime enters this oracle.
        for (const unsigned dimension : {0u, 1u, 2u})
            for (const auto format : {EALGFormat::kALGFormatUNKOWN, EALGFormat::kALGFormatR8G8B8A8_TYPELESS})
            {
                Render::TextureDesc desc;
                desc._width = desc._height = desc._depth = 4;
                desc._format = format;
                const u64 before = Render::GpuResource::TotalMemSize();
                const u64 rt_before = Render::RenderTexture::TotalGPUMemerySize();
                bool rejected = false;
                Ref<Render::Texture> texture;
                try
                {
                    // DX12 constructors are not exported by the existing DLL. These exported factories call the same new-expression before adoption.
                    if (dimension == 1) texture = Render::Texture3D::Create(desc);
                    else if (dimension == 2) texture = Render::RenderTexture::Create(desc, "Invalid-format CPU oracle");
                    else texture = Render::Texture2D::Create(desc);
                }
                catch (const std::invalid_argument &) { rejected = true; }
                const bool native_absent = !texture || texture->NativeResource()._res == nullptr;
                texture.reset();
                const u64 after = Render::GpuResource::TotalMemSize();
                const u64 rt_after = Render::RenderTexture::TotalGPUMemerySize();
                const bool passed = rejected && native_absent && before == after && rt_before == rt_after;
                ++checks;
                if (!passed) ++failures;
                csv << (dimension == 1 ? "3D" : dimension == 2 ? "RT" : "2D") << ',' << static_cast<unsigned>(format) << ',' << before << ',' << after
                    << ',' << (rejected ? 1 : 0) << ',' << (native_absent ? 1 : 0) << ",0," << (passed ? "PASS" : "FAIL")
                    << ',' << rt_before << ',' << rt_after << '\n';
                csv.flush();
            }
        for (const auto format : {Render::ETextureFormat::kUnknown, static_cast<Render::ETextureFormat>(65535)})
        {
            const u64 before = Render::GpuResource::TotalMemSize();
            const u64 rt_before = Render::RenderTexture::TotalGPUMemerySize();
            bool rejected = false;
            try { auto texture = Render::CubeMap::Create(4, false, format, true, false); }
            catch (const std::invalid_argument &) { rejected = true; }
            const u64 after = Render::GpuResource::TotalMemSize();
            const u64 rt_after = Render::RenderTexture::TotalGPUMemerySize();
            const bool passed = rejected && before == after && rt_before == rt_after;
            ++checks;
            if (!passed) ++failures;
            csv << "Cube," << static_cast<unsigned>(format) << ',' << before << ',' << after << ',' << (rejected ? 1 : 0)
                << ",1,0," << (passed ? "PASS" : "FAIL") << ',' << rt_before << ',' << rt_after << '\n';
            csv.flush();
        }
    }
    catch (const std::exception &error)
    {
        runtime_failed = true;
        std::ofstream(output / "exception.txt") << error.what() << '\n';
    }
    const bool failed = runtime_failed || failures != 0 || checks != 8 || !csv.good();
    std::ofstream(output / "result.json") << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"checks\":" << checks
        << ",\"failures\":" << failures << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false") << ",\"gpu_created\":false}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " constructor-accounting checks=" << checks << " failures=" << failures << '\n';
    return failed ? 1 : 0;
}
