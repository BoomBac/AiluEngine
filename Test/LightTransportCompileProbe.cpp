#include "Framework/Common/StringConversion.h"
#include "BuildPipeline/ShaderCook.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/ShaderArtifactCache.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <wrl/client.h>

#include "LightTransportProbe/lt_shared.hlsli"

namespace fs = std::filesystem;
using namespace Ailu;
using Microsoft::WRL::ComPtr;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void WriteText(const fs::path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        Require(static_cast<bool>(file << text), "write probe fixture");
    }

    String ReadText(const fs::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        Require(static_cast<bool>(file), "read packaged metadata");
        return String(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    fs::path ResolveOutputRoot(int argc, char **argv)
    {
        if (argc > 1) return fs::path(argv[1]);
        if (const char *environment_path = std::getenv("AILU_LIGHT_TRANSPORT_PROBE_ROOT");
            environment_path != nullptr && environment_path[0] != '\0') return fs::path(environment_path);
        return fs::path("F:/AiluEngine/TestArtifacts/LightTransport_M1_20261126/probe");
    }

    void WriteGpuCapabilities(const fs::path &path)
    {
        ComPtr<IDXGIFactory7> factory;
        Require(SUCCEEDED(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory))), "create DXGI factory");
        std::ofstream report(path, std::ios::out | std::ios::trunc);
        Require(static_cast<bool>(report), "create GPU capability report");
        report << "[\n";
        bool first = true;
        for (u32 index = 0u;; ++index)
        {
            ComPtr<IDXGIAdapter4> adapter;
            if (factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                    IID_PPV_ARGS(&adapter)) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC3 adapter_desc{};
            if (FAILED(adapter->GetDesc3(&adapter_desc))) continue;
            LARGE_INTEGER driver_version{};
            const HRESULT driver_result = adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver_version);
            ComPtr<ID3D12Device> device;
            const HRESULT device_result = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device));
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
            D3D12_FEATURE_DATA_SHADER_MODEL shader_model{D3D_SHADER_MODEL_6_6};
            const HRESULT raytracing_result = device ? device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5,
                                                                                    sizeof(options5)) : E_FAIL;
            const HRESULT shader_model_result = device ? device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL,
                                                                                     &shader_model, sizeof(shader_model)) : E_FAIL;
            if (!first) report << ",\n";
            first = false;
            report << "  {\"name\": \"" << ToChar(adapter_desc.Description) << "\", \"vendor_id\": " << adapter_desc.VendorId
                   << ", \"device_id\": " << adapter_desc.DeviceId << ", \"software\": "
                   << ((adapter_desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) != 0u ? "true" : "false")
                   << ", \"driver_version\": ";
            if (SUCCEEDED(driver_result))
            {
                report << '"' << HIWORD(driver_version.HighPart) << '.' << LOWORD(driver_version.HighPart) << '.'
                       << HIWORD(driver_version.LowPart) << '.' << LOWORD(driver_version.LowPart) << '"';
            }
            else report << "null";
            report << ", \"d3d12_device\": " << (SUCCEEDED(device_result) ? "true" : "false")
                   << ", \"dxr_tier\": ";
            if (SUCCEEDED(raytracing_result)) report << static_cast<u32>(options5.RaytracingTier);
            else report << "null";
            report << ", \"shader_model\": ";
            if (SUCCEEDED(shader_model_result)) report << static_cast<u32>(shader_model.HighestShaderModel);
            else report << "null";
            report << "}";
        }
        report << "\n]\n";
        Require(report.good(), "write GPU capability report");
    }

    void WriteShaderFixture(const fs::path &engine_root, const fs::path &shared_header)
    {
        const fs::path shader_dir = engine_root / "Shaders";
        fs::create_directories(shader_dir);
        fs::copy_file(shared_header, shader_dir / "lt_shared.hlsli", fs::copy_options::overwrite_existing);
        WriteText(shader_dir / "lt_probe.hlsl",
                  "#pragma kernel CS\n#include \"lt_shared.hlsli\"\n"
                  "RWStructuredBuffer<float> g_output : register(u0);\n"
                  "[numthreads(1, 1, 1)] void CS(uint3 id : SV_DispatchThreadID)\n"
                  "{ ProbeValue input; input._value = float3(0.25f, 0.5f, 1.0f); input._scale = 2.0f; input._bias = 0.5f; "
                  "input = ScaleBias(input); g_output[id.x] = input._value.x + input._value.y + input._value.z; }\n");
    }

    void CookProductionMathProbe(const fs::path &output_root)
    {
        const fs::path engine_root = output_root / "ProductionSource";
        const fs::path data_root = output_root / "ProductionData";
        const fs::path shader_root = engine_root / "Shaders";
        const fs::path shared_source = AILU_LIGHT_TRANSPORT_SHARED_SOURCE_DIR;
        fs::create_directories(shader_root / "hlsl");
        fs::copy(shared_source, shader_root / "hlsl" / "light_transport",
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        fs::copy_file(fs::path(AILU_LIGHT_TRANSPORT_PROBE_SOURCE_DIR) / "../LightTransportMathProbe.hlsl",
                      shader_root / "LightTransportMathProbe.hlsl", fs::copy_options::overwrite_existing);

        Build::BuildGraphResult graph;
        Vector<Build::PackageShaderRecord> shaders;
        String error;
        const bool cook_success = Build::CookPackageShaders(engine_root.wstring(), engine_root.wstring(), graph,
                                                           data_root.wstring(), shaders, error);
        Require(cook_success, error.c_str());
        Require(shaders.size() == 1u && shaders[0]._variants.size() == 1u, "production shared math kernel cooked into one package variant");

        const auto &variant = shaders[0]._variants[0];
        const fs::path artifact_path = data_root / variant._file._path;
        Require(fs::file_size(artifact_path) == variant._file._size, "production math package payload matches manifest size");
        Build::PackageManifest manifest;
        manifest._strict_shaders = true;
        manifest._shaders = shaders;
        auto &artifact_cache = Render::ShaderArtifactCache::Get();
        artifact_cache.ConfigurePackage(manifest, data_root.wstring());
        const WString logical_shader_path = (data_root / L"Engine/Shaders/LightTransportMathProbe.hlsl").wstring();
        Render::ComputeShaderVariantArtifact artifact;
        Render::ShaderArtifactKey key;
        key._source_path = ToChar(logical_shader_path);
        key._type = Render::EShaderArtifactType::kCompute;
        key._pass_or_kernel_name = "LightTransportMathProbe";
        Require(artifact_cache.Load(key, artifact), "strict production math shader artifact loads without source fallback");
        Require(!artifact._compute_shader._byte_code.empty() && !artifact._root_signature_blob.empty(),
                "production math package contains DXIL and reflected root signature");
        fs::copy_file(artifact_path, output_root / "light_transport_math_probe.ashader", fs::copy_options::overwrite_existing);
        artifact_cache.ConfigurePackage({}, {});
    }

    void CookProductionPathProbe(const fs::path &output_root)
    {
        const fs::path engine_root = output_root / "PathSource";
        const fs::path data_root = output_root / "PathData";
        const fs::path shader_root = engine_root / "Shaders";
        const fs::path shared_source = AILU_LIGHT_TRANSPORT_SHARED_SOURCE_DIR;
        fs::create_directories(shader_root / "hlsl");
        fs::copy(shared_source, shader_root / "hlsl" / "light_transport",
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        fs::copy_file(fs::path(AILU_LIGHT_TRANSPORT_PROBE_SOURCE_DIR) / "../LightTransportPathProbe.hlsl",
                      shader_root / "LightTransportPathProbe.hlsl", fs::copy_options::overwrite_existing);

        Build::BuildGraphResult graph;
        Vector<Build::PackageShaderRecord> shaders;
        String error;
        const bool cook_success = Build::CookPackageShaders(engine_root.wstring(), engine_root.wstring(), graph,
                                                           data_root.wstring(), shaders, error);
        Require(cook_success, error.c_str());
        Require(shaders.size() == 1u && shaders[0]._variants.size() == 1u,
                "shared path integrator probe cooks into one compute variant");

        const auto &variant = shaders[0]._variants[0];
        const fs::path artifact_path = data_root / variant._file._path;
        Require(fs::file_size(artifact_path) == variant._file._size,
                "shared path integrator package payload matches manifest size");
        Build::PackageManifest manifest;
        manifest._strict_shaders = true;
        manifest._shaders = shaders;
        auto &artifact_cache = Render::ShaderArtifactCache::Get();
        artifact_cache.ConfigurePackage(manifest, data_root.wstring());
        const WString logical_shader_path = (data_root / L"Engine/Shaders/LightTransportPathProbe.hlsl").wstring();
        Render::ComputeShaderVariantArtifact artifact;
        Render::ShaderArtifactKey key;
        key._source_path = ToChar(logical_shader_path);
        key._type = Render::EShaderArtifactType::kCompute;
        key._pass_or_kernel_name = "LightTransportPathProbe";
        Require(artifact_cache.Load(key, artifact), "strict shared path probe artifact loads without source fallback");
        Require(!artifact._compute_shader._byte_code.empty() && !artifact._root_signature_blob.empty(),
                "shared path probe package contains DXIL and reflected root signature");
        fs::copy_file(artifact_path, output_root / "light_transport_path_probe.ashader",
                      fs::copy_options::overwrite_existing);
        artifact_cache.ConfigurePackage({}, {});
    }
}

int main(int argc, char **argv)
{
    LogMgr::Init();
    LogMgr::Get().Initialize();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    try
    {
        LightTransport::Probe::ProbeValue cpu_input{Math::Vector3f(0.25f, 0.5f, 1.0f), 2.0f, 0.5f};
        const auto cpu_value = LightTransport::Probe::ScaleBias(cpu_input);
        Require(cpu_value._value.x == 1.0f && cpu_value._value.y == 1.5f && cpu_value._value.z == 2.5f,
                "shared typed function matches the ALMath vector fixture");

        const fs::path output_root = ResolveOutputRoot(argc, argv);
        const fs::path engine_root = output_root / "Source";
        const fs::path data_root = output_root / "Data";
        fs::create_directories(output_root);
        WriteGpuCapabilities(output_root / "gpu-capabilities.json");
        WriteShaderFixture(engine_root, fs::path(AILU_LIGHT_TRANSPORT_PROBE_SOURCE_DIR) / "lt_shared.hlsli");

        Build::BuildGraphResult graph;
        Vector<Build::PackageShaderRecord> shaders;
        String error;
        const bool cook_success = Build::CookPackageShaders(engine_root.wstring(), engine_root.wstring(), graph,
                                                           data_root.wstring(), shaders, error);
        Require(cook_success, error.c_str());
        Require(shaders.size() == 1u && shaders[0]._variants.size() == 1u, "probe compute shader cooked as one package variant");
        const auto &variant = shaders[0]._variants[0];
        const fs::path artifact_path = data_root / variant._file._path;
        const String metadata = ReadText(data_root / shaders[0]._metadata._path);
        Require(metadata.find("#include \"lt_shared.hlsli\"") == String::npos,
                "runtime metadata excludes source-only include directives");
        Require(fs::file_size(artifact_path) == variant._file._size, "serialized shader artifact matches package manifest size");

        Build::PackageManifest manifest;
        manifest._strict_shaders = true;
        manifest._shaders = shaders;
        auto &artifact_cache = Render::ShaderArtifactCache::Get();
        artifact_cache.ConfigurePackage(manifest, data_root.wstring());
        const WString logical_shader_path = (data_root / L"Engine/Shaders/lt_probe.hlsl").wstring();
        Render::ComputeShaderVariantArtifact artifact;
        Render::ShaderArtifactKey key;
        key._source_path = ToChar(logical_shader_path);
        key._type = Render::EShaderArtifactType::kCompute;
        key._pass_or_kernel_name = "CS";
        Require(artifact_cache.Load(key, artifact), "packaged compute artifact loads without source shader");
        Require(!artifact._compute_shader._byte_code.empty() && !artifact._root_signature_blob.empty(),
                "package artifact contains DXIL and root signature");
        artifact_cache.ConfigurePackage({}, {});

        CookProductionMathProbe(output_root);
        CookProductionPathProbe(output_root);

        std::cout << "LightTransportCompileProbe PASS cpu=ALMath dxc_package=1 synthetic_variants=" << shaders[0]._variants.size()
                  << " production_math_package=1"
                  << " production_path_package=1"
                  << " output=" << output_root.string() << '\n';
    }
    catch (const std::exception &exception)
    {
        std::cerr << "LightTransportCompileProbe FAIL: " << exception.what() << '\n';
        TimeMgr::Shutdown();
        LogMgr::Shutdown();
        return 1;
    }
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    return 0;
}
