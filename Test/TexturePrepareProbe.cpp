#include "Assets/TextureImporter.h"
#include <DirectXTex.h>
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/StringConversion.h"
#include "Src/Assets/AssetBatchPersistence.h"
#include <Windows.h>
#include <objbase.h>
#include "Ext/rapidjson/inc/document.h"
#include "Ext/rapidjson/inc/stringbuffer.h"
#include "Ext/rapidjson/inc/writer.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    struct WorkerScope
    {
        HRESULT _com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~WorkerScope()
        {
            if (SUCCEEDED(_com))
                CoUninitialize();
        }
    };

    struct CollectorScope
    {
        CpuDiagnosticCollector *_previous;
        explicit CollectorScope(CpuDiagnosticCollector *collector) : _previous(CpuDiagnosticCollector::Activate(collector)) {}
        ~CollectorScope() { CpuDiagnosticCollector::Activate(_previous); }
    };

    struct ReadLease
    {
        HANDLE _file;
        explicit ReadLease(const Path &path)
            : _file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
        ~ReadLease()
        {
            if (_file != INVALID_HANDLE_VALUE)
                CloseHandle(_file);
        }
    };

    String Identify(const Path &path, const char *phase)
    {
        CpuDiagnosticScope scope(phase);
        AssetBatchInternal::CryptoProvider provider;
        AssetBatchInternal::FileHashProofCache cache;
        AssetBatchInternal::ContentIdentity identity;
        Require(AssetBatchInternal::IdentifyFile(provider, cache, path, identity, false) && identity._exists, "Source proof failed");
        return identity._hash;
    }

    String Run(const String &manifest_text)
    {
        WorkerScope worker;
        Require(SUCCEEDED(worker._com), "Worker COM initialization failed");
        rapidjson::Document manifest;
        manifest.Parse(manifest_text.data(), manifest_text.size());
        Require(!manifest.HasParseError() && manifest.IsObject() && manifest.HasMember("cases") && manifest["cases"].IsArray(), "Invalid manifest");
        const auto repeats = manifest["repeats"].GetUint();
        Require(repeats > 0u && repeats <= 5u && manifest["cases"].Size() <= 8u, "Probe must be bounded");
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("configuration"); writer.String("Debug CPU diagnostic, one owned worker, no GPU or loader queue");
        writer.Key("cache_state"); writer.String("uncontrolled OS cache; source hash precedes decode; first sample retained; preview/full alternate");
        writer.Key("scope"); writer.String("Production Importer on worker-local collector; common asset SHA256/file-stamp helper under read lease; not loader scheduling");
        writer.Key("samples"); writer.StartArray();
        for (const auto &item : manifest["cases"].GetArray())
        {
            const auto path = fs::path(ToWChar(item["path"].GetString()));
            TextureImportSetting settings;
            settings._is_srgb = item["srgb"].GetBool();
            settings._compression = ETextureCompression::kNone;
            settings._content = settings._is_srgb ? ETextureContent::kColor : ETextureContent::kData;
            for (u32 repeat = 0u; repeat < repeats; ++repeat)
                for (const u32 max_dimension : {512u, 0u})
                {
                    CpuDiagnosticCollector collector;
                    CollectorScope activation(&collector);
                    TextureArtifact artifact;
                    ReadLease lease(path);
                    Require(lease._file != INVALID_HANDLE_VALUE, "Cannot acquire source lease");
                    AssetBatchInternal::FileStamp before{}, after{};
                    Require(AssetBatchInternal::FileStamp::Read(lease._file, before), "Cannot read source stamp");
                    const auto started = std::chrono::steady_clock::now();
                    const auto source_hash = Identify(path, "probe.source_hash_before");
                    Require(source_hash == item["sha256"].GetString(), "Source differs from selected fixture");
                    u64 estimate = 0u;
                    CpuDiagnosticScope estimate_scope("probe.header_estimate");
                    const bool estimated = TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, max_dimension, estimate);
                    estimate_scope.Finish();
                    Require(!estimated || estimate <= 2ull * 1024u * 1024u * 1024u, "Probe exceeds single-image preparation limit");
                    const bool decoded = max_dimension == 0u ? TextureImporter::DecodeExternal(path.wstring(), settings, artifact)
                        : TextureImporter::DecodeExternalPreview(path.wstring(), settings, max_dimension, artifact);
                    Require(Identify(path, "probe.source_hash_after") == source_hash, "Source content changed during probe");
                    Require(AssetBatchInternal::FileStamp::Read(lease._file, after) && before == after, "Source identity changed during probe");
                    const auto wall_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count();
                    Require(decoded == item["expect_decode"].GetBool(), "Decode outcome differs from fixture expectation");
                    if (decoded)
                    {
                        const u32 width = item["width"].GetUint(), height = item["height"].GetUint();
                        const u32 longest = std::max(width, height);
                        const u32 expected_width = max_dimension && longest > max_dimension ? std::max(1u, width * max_dimension / longest) : width;
                        const u32 expected_height = max_dimension && longest > max_dimension ? std::max(1u, height * max_dimension / longest) : height;
                        Require(artifact._desc._width == expected_width && artifact._desc._height == expected_height, "Unexpected output dimensions");
                        Require(artifact._desc._mip_count > 1u && !artifact._pixel_data.empty(), "Missing CPU mip artifact");
                    }
                    i64 reference_resize_us = 0;
                    bool has_reference = false;
                    if (decoded && max_dimension != 0u && (artifact._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM
                        || artifact._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB))
                    {
                        CollectorScope reference_diagnostics(nullptr);
                        // Reconstruct the old filter using the same decoded bytes, within this worker/process.
                        // Reference source decode is deliberately outside both measured kernel intervals.
                        TextureArtifact reference_source;
                        auto reference_settings = settings;
                        reference_settings._generate_mipmap = false;
                        Require(TextureImporter::DecodeExternal(path.wstring(), reference_settings, reference_source), "Reference source decode failed");
                        if (reference_source._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM
                            || reference_source._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB)
                        {
                            const size_t width = reference_source._desc._width, height = reference_source._desc._height;
                            Require(reference_source._pixel_data.size() == width * height * 4u, "Reference source must be packed RGBA8");
                            const auto format = reference_source._desc._is_linear ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                            const DirectX::Image image{width, height, format, width * 4u, width * height * 4u, reference_source._pixel_data.data()};
                            const auto filter = static_cast<DirectX::TEX_FILTER_FLAGS>(((artifact._desc._width * 2u == width
                                && artifact._desc._height * 2u == height) ? DirectX::TEX_FILTER_BOX : DirectX::TEX_FILTER_TRIANGLE)
                                | DirectX::TEX_FILTER_FORCE_NON_WIC);
                            DirectX::ScratchImage reference;
                            const auto reference_start = std::chrono::steady_clock::now();
                            const auto result = DirectX::Resize(image, artifact._desc._width, artifact._desc._height, filter, reference);
                            reference_resize_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now() - reference_start).count();
                            Require(SUCCEEDED(result), "Reference resize failed");
                            has_reference = true;
                        }
                    }
                    writer.StartObject();
                    writer.Key("case"); writer.String(item["name"].GetString());
                    writer.Key("path"); writer.String(item["path"].GetString());
                    writer.Key("source_sha256"); writer.String(source_hash.c_str());
                    writer.Key("source_bytes"); writer.Uint64(before._size);
                    writer.Key("repeat"); writer.Uint(repeat);
                    writer.Key("max_dimension"); writer.Uint(max_dimension);
                    writer.Key("srgb"); writer.Bool(settings._is_srgb);
                    writer.Key("estimated"); writer.Bool(estimated);
                    writer.Key("estimate_bytes"); writer.Uint64(estimate);
                    writer.Key("decoded"); writer.Bool(decoded);
                    writer.Key("wall_us"); writer.Int64(wall_us);
                    writer.Key("has_reference_resize"); writer.Bool(has_reference);
                    writer.Key("reference_resize_us"); writer.Int64(reference_resize_us);
                    writer.Key("width"); writer.Uint(artifact._desc._width);
                    writer.Key("height"); writer.Uint(artifact._desc._height);
                    writer.Key("mips"); writer.Uint(artifact._desc._mip_count);
                    writer.Key("artifact_bytes"); writer.Uint64(artifact._pixel_data.size());
                    writer.Key("phases"); writer.StartObject();
                    for (const auto &[name, phase] : collector.Phases())
                    {
                        writer.Key(name.c_str()); writer.StartObject();
                        writer.Key("count"); writer.Uint64(phase._count);
                        writer.Key("total_us"); writer.Uint64(phase._total_us);
                        writer.EndObject();
                    }
                    writer.EndObject();
                    writer.EndObject();
                }
        }
        writer.EndArray();
        writer.Key("status"); writer.String("PASS");
        writer.EndObject();
        return {buffer.GetString(), buffer.GetSize()};
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 3)
        return 2;
    const fs::path manifest_path = fs::absolute(argv[1]);
    const fs::path output = fs::absolute(argv[2]).lexically_normal();
    if (!output.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(output))
        return 2;
    std::ifstream stream(manifest_path, std::ios::binary);
    const String manifest_text{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    fs::create_directories(output);
    fs::current_path(output);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        // Serialize process-owned work; the collector is installed and destroyed entirely on this worker.
        const auto report = std::async(std::launch::async, Run, manifest_text).get();
        std::ofstream(output / "samples.json") << report;
        std::cout << "TexturePrepareProbe PASS\n";
    }
    catch (const std::exception &error)
    {
        std::ofstream(output / "failure.txt") << error.what();
        std::cerr << "TexturePrepareProbe FAIL: " << error.what() << '\n';
        result = 1;
    }
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
