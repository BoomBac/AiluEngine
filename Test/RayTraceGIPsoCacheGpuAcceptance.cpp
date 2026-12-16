#include "Framework/Common/StringConversion.h"
#include "Framework/Common/Log.h"
#include "Render/ShaderArtifact.h"
#include "RHI/DX12/D3DPipelineCache.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::RHI::DX12;

namespace
{
    const char *Environment(const char *name)
    {
        const char *value = std::getenv(name);
        return value != nullptr ? value : "";
    }

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    struct AdapterContext
    {
        ComPtr<IDXGIAdapter4> _adapter;
        ComPtr<ID3D12Device5> _device;
    };

    AdapterContext CreateAdapter()
    {
        ComPtr<IDXGIFactory7> factory;
        Require(SUCCEEDED(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory))), "CreateDXGIFactory2 failed");
        for (u32 index = 0u;; ++index)
        {
            ComPtr<IDXGIAdapter4> adapter;
            if (factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                    IID_PPV_ARGS(&adapter)) == DXGI_ERROR_NOT_FOUND)
                break;
            DXGI_ADAPTER_DESC3 desc{};
            if (adapter == nullptr || FAILED(adapter->GetDesc3(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) != 0u)
                continue;
            ComPtr<ID3D12Device5> device;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
                return {std::move(adapter), std::move(device)};
        }
        throw std::runtime_error("No D3D12 hardware adapter available");
    }

    Vector<u8> ReadFile(const std::filesystem::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        Require(file.good(), "Shader artifact could not be opened");
        file.seekg(0, std::ios::end);
        const auto length = file.tellg();
        Require(length > 0, "Shader artifact is empty");
        Vector<u8> bytes(static_cast<size_t>(length));
        file.seekg(0, std::ios::beg);
        file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(file.good() || file.eof(), "Shader artifact could not be read");
        return bytes;
    }

    void WriteReport(const std::filesystem::path &path, const char *mode, double create_ms, bool cache_available,
                     bool cache_hit, const D3DPipelineCache::Stats &stats,
                     size_t bytecode_size)
    {
        std::ofstream report(path, std::ios::out | std::ios::trunc);
        Require(report.good(), "PSO report could not be opened");
        report << std::fixed << std::setprecision(4)
               << "{\n"
               << "  \"mode\": \"" << mode << "\",\n"
               << "  \"artifact\": \"raytrace_gi.hlsl/PrimaryRay\",\n"
               << "  \"kernel\": \"PrimaryRay\",\n"
               << "  \"bytecode_bytes\": " << bytecode_size << ",\n"
               << "  \"pso_create_or_load_ms\": " << create_ms << ",\n"
               << "  \"pipeline_cache_available\": " << (cache_available ? "true" : "false") << ",\n"
               << "  \"pipeline_cache_hit\": " << (cache_hit ? "true" : "false") << ",\n"
               << "  \"pipeline_cache_load_hit\": " << stats._load_hit << ",\n"
               << "  \"pipeline_cache_load_miss\": " << stats._load_miss << ",\n"
               << "  \"pipeline_cache_store_ok\": " << stats._store_ok << ",\n"
               << "  \"pipeline_cache_store_error\": " << stats._store_error << "\n"
               << "}\n";
    }
}

int main()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    LogMgr::Init();
    try
    {
        const char *mode = Environment("AILU_RAYTRACE_GI_PSO_MODE");
        const char *artifact_path = Environment("AILU_RAYTRACE_GI_ARTIFACT");
        const char *cache_root = Environment("AILU_RAYTRACE_GI_PSO_CACHE_ROOT");
        const char *report_path = Environment("AILU_RAYTRACE_GI_PSO_REPORT");
        Require(std::string(mode) == "no-cache" || std::string(mode) == "cache", "PSO mode must be no-cache or cache");
        Require(artifact_path[0] != '\0' && report_path[0] != '\0', "Artifact and report paths are required");
        if (std::string(mode) == "cache")
            Require(cache_root[0] != '\0', "Cache root is required in cache mode");

        const Vector<u8> bytes = ReadFile(artifact_path);
        ComputeShaderVariantArtifact artifact;
        EShaderArtifactInvalidReason reason = EShaderArtifactInvalidReason::kNone;
        Require(ShaderArtifactSerializer::Deserialize(bytes, artifact, &reason), "Compute shader artifact is invalid");
        Require(artifact._compute_shader._byte_code.size() > 0u && artifact._root_signature_blob.size() > 0u,
                "Compute shader artifact has no bytecode or root signature");

        const auto adapter_context = CreateAdapter();
        ComPtr<ID3D12RootSignature> root_signature;
        Require(SUCCEEDED(adapter_context._device->CreateRootSignature(0u, artifact._root_signature_blob.data(),
                                                                       artifact._root_signature_blob.size(),
                                                                       IID_PPV_ARGS(&root_signature))),
                "CreateRootSignature failed");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root_signature.Get();
        desc.CS = {artifact._compute_shader._byte_code.data(), artifact._compute_shader._byte_code.size()};

        D3DPipelineCache pipeline_cache;
        const bool use_cache = std::string(mode) == "cache";
        const bool cache_available = use_cache && pipeline_cache.Initialize(adapter_context._device.Get(),
                                                                            adapter_context._adapter.Get(),
                                                                            ToWChar(String(cache_root)), true);
        const auto key = D3DPipelineCache::MakeComputeKey(artifact._root_signature_blob,
                                                            artifact._compute_shader._byte_code, desc.NodeMask, desc.Flags);
        ComPtr<ID3D12PipelineState> pipeline_state;
        const auto create_begin = std::chrono::steady_clock::now();
        const bool cache_hit = cache_available && pipeline_cache.TryLoadCompute(key, desc, pipeline_state.GetAddressOf());
        bool native_create = false;
        if (!cache_hit)
        {
            Require(SUCCEEDED(adapter_context._device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline_state))),
                    "CreateComputePipelineState failed");
            native_create = true;
            if (cache_available)
                pipeline_cache.StoreCompute(key, pipeline_state.Get());
        }
        const double create_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - create_begin).count();
        const auto stats = cache_available ? pipeline_cache.GetStats() : D3DPipelineCache::Stats{};
        WriteReport(report_path, mode, create_ms, cache_available, cache_hit, stats,
                    artifact._compute_shader._byte_code.size());
        pipeline_state.Reset();
        pipeline_cache.Shutdown();
        LogMgr::Shutdown();
        std::cout << "RayTraceGIPsoCacheGpuAcceptance PASS native_create=" << native_create
                  << " cache_hit=" << cache_hit << " ms=" << create_ms << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        LogMgr::Shutdown();
        return 1;
    }
}
