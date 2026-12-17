#include "Assets/TextureArtifact.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/StringConversion.h"
#include "Framework/Interface/ImportSettings.h"
#include "Objects/Type.h"
#include "Render/GraphicsContext.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <Windows.h>
#include <Psapi.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    using JsonWriter = rapidjson::Writer<rapidjson::StringBuffer>;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    u64 Elapsed(Clock::time_point start)
    {
        return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
    }

    PROCESS_MEMORY_COUNTERS_EX CaptureMemory()
    {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        Require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), sizeof(counters)) != 0,
                "Cannot read process memory counters");
        return counters;
    }

    void WriteMemory(JsonWriter &writer, const PROCESS_MEMORY_COUNTERS_EX &counters)
    {
        writer.StartObject();
        writer.Key("private_bytes"); writer.Uint64(counters.PrivateUsage);
        writer.Key("working_set_bytes"); writer.Uint64(counters.WorkingSetSize);
        writer.Key("peak_private_bytes"); writer.Uint64(counters.PeakPagefileUsage);
        writer.Key("peak_working_set_bytes"); writer.Uint64(counters.PeakWorkingSetSize);
        writer.EndObject();
    }

    void WaitForMemoryMonitor(const Path &root)
    {
        rapidjson::StringBuffer buffer;
        JsonWriter writer(buffer);
        WriteMemory(writer, CaptureMemory());
        std::ofstream ready(root / "memory-ready.json", std::ios::binary);
        ready << buffer.GetString();
        ready.close();
        Require(ready.good(), "Cannot write memory gate readiness");
        const auto start = Clock::now();
        while (!fs::exists(root / "memory-go"))
        {
            Require(Elapsed(start) < 30ull * 1000000ull, "Memory monitor gate timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    struct Case
    {
        String _name, _hash, _path_text;
        Path _path;
        u32 _width = 0u, _height = 0u;
        bool _srgb = false;
        Ref<const TextureArtifact> _reference;
    };

    std::vector<Case> ReadCases(const rapidjson::Document &manifest)
    {
        Require(manifest.IsObject() && manifest.HasMember("cases") && manifest["cases"].IsArray(), "Invalid cases");
        Require(manifest.HasMember("repeats") && manifest["repeats"].IsUint(), "Invalid repeats");
        Require(manifest["repeats"].GetUint() > 0u && manifest["repeats"].GetUint() <= 5u, "Repeats must be 1-5");
        Require(manifest["cases"].Size() > 0u && manifest["cases"].Size() <= 8u, "Cases must be 1-8");
        std::vector<Case> cases;
        for (const auto &item : manifest["cases"].GetArray())
        {
            Require(item.IsObject() && item.HasMember("name") && item["name"].IsString() &&
                item.HasMember("path") && item["path"].IsString() && item.HasMember("sha256") && item["sha256"].IsString() &&
                item.HasMember("width") && item["width"].IsUint() && item.HasMember("height") && item["height"].IsUint() &&
                item.HasMember("srgb") && item["srgb"].IsBool(), "Invalid case fields");
            Case entry;
            entry._name = item["name"].GetString();
            entry._path_text = item["path"].GetString();
            entry._path = fs::path(ToWChar(entry._path_text.c_str()));
            entry._hash = item["sha256"].GetString();
            entry._width = item["width"].GetUint();
            entry._height = item["height"].GetUint();
            entry._srgb = item["srgb"].GetBool();
            Require(entry._hash.size() == 64u && entry._width > 0u && entry._height > 0u, "Invalid source identity or dimensions");
            cases.push_back(std::move(entry));
        }
        return cases;
    }

    u32 ReadWorkerCount(const Path &manifest_path)
    {
        std::ifstream stream(manifest_path, std::ios::binary);
        Require(stream.good(), "Cannot open manifest");
        const String text{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
        rapidjson::Document manifest;
        manifest.Parse(text.data(), text.size());
        Require(!manifest.HasParseError() && manifest.IsObject(), "Invalid manifest JSON");
        if (!manifest.HasMember("workers"))
            return 2u;
        Require(manifest["workers"].IsUint(), "Invalid worker count");
        const u32 workers = manifest["workers"].GetUint();
        Require(workers >= 2u && workers <= 4u, "Worker count must be 2-4");
        return workers;
    }

    void ValidateArtifact(Case &entry, const ExternalTexturePrepareStatus &status)
    {
        if (status._state != EAssetRequestState::kReady)
            throw std::runtime_error(status._error.c_str());
        Require(status._state == EAssetRequestState::kReady && status._artifact, "Texture preparation failed");
        Require(status._source_hash == entry._hash, "Source hash mismatch");
        const auto &artifact = *status._artifact;
        const u32 longest = std::max(entry._width, entry._height);
        const u32 width = longest > 512u ? std::max(1u, static_cast<u32>(static_cast<u64>(entry._width) * 512u / longest)) : entry._width;
        const u32 height = longest > 512u ? std::max(1u, static_cast<u32>(static_cast<u64>(entry._height) * 512u / longest)) : entry._height;
        Require(artifact._desc._width == width && artifact._desc._height == height, "Unexpected preview dimensions");
        u32 mips = 1u;
        for (u32 extent = std::max(width, height); extent > 1u; extent >>= 1u)
            ++mips;
        Require(artifact._desc._mip_count == mips && !artifact._pixel_data.empty() && !artifact._subresources.empty(), "Invalid preview mips");
        if (artifact._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM ||
            artifact._desc._format == EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB)
            Require(artifact._desc._is_linear == !entry._srgb, "Unexpected RGBA8 color space");
        if (!entry._reference)
            entry._reference = status._artifact;
        else
        {
            const auto &reference = *entry._reference;
            Require(reference._desc._format == artifact._desc._format && reference._desc._is_linear == artifact._desc._is_linear &&
                reference._subresources.size() == artifact._subresources.size() && reference._pixel_data.size() == artifact._pixel_data.size(),
                "Preview descriptor differs between runs");
            Require(std::equal(reference._pixel_data.begin(), reference._pixel_data.end(), artifact._pixel_data.begin()),
                "Preview pixels differ between runs");
            for (size_t index = 0u; index < reference._subresources.size(); ++index)
                Require(reference._subresources[index]._offset == artifact._subresources[index]._offset &&
                    reference._subresources[index]._size == artifact._subresources[index]._size, "Preview subresources differ");
        }
    }

    void WriteTimings(JsonWriter &writer, const ExternalTexturePrepareStatus &status)
    {
        const auto &t = status._timings;
        const u64 lifecycle = t._request_setup_us + t._admission_wait_us + t._pool_wait_us + t._worker_us + t._completion_wait_us;
        Require(std::max(lifecycle, t._total_us) - std::min(lifecycle, t._total_us) <= 20u, "Lifecycle timing partition differs");
        const u64 worker_phases = t._hash_before_us + t._hash_after_us + t._header_estimate_us + t._source_decode_us +
            t._decompress_us + t._resize_us + t._mips_us + t._pack_us;
        Require(worker_phases <= t._worker_us + 10u, "Worker timing phases exceed worker wall time");
        writer.Key("timings_us");
        writer.StartObject();
        writer.Key("request_setup"); writer.Uint64(t._request_setup_us);
        writer.Key("admission_wait"); writer.Uint64(t._admission_wait_us);
        writer.Key("pool_wait"); writer.Uint64(t._pool_wait_us);
        writer.Key("worker"); writer.Uint64(t._worker_us);
        writer.Key("hash_before"); writer.Uint64(t._hash_before_us);
        writer.Key("hash_after"); writer.Uint64(t._hash_after_us);
        writer.Key("header_estimate"); writer.Uint64(t._header_estimate_us);
        writer.Key("source_decode"); writer.Uint64(t._source_decode_us);
        writer.Key("decompress"); writer.Uint64(t._decompress_us);
        writer.Key("resize"); writer.Uint64(t._resize_us);
        writer.Key("mips"); writer.Uint64(t._mips_us);
        writer.Key("pack"); writer.Uint64(t._pack_us);
        writer.Key("completion_wait"); writer.Uint64(t._completion_wait_us);
        writer.Key("total"); writer.Uint64(t._total_us);
        writer.Key("worker_started"); writer.Bool(t._worker_started);
        writer.Key("worker_finished"); writer.Bool(t._worker_finished);
        writer.EndObject();
    }

    struct Pending
    {
        size_t _index = 0u;
        ExternalTexturePrepareTicket _ticket;
        bool _done = false, _released = false;
    };

    void RunBatch(AssetSystem &system, std::vector<Case> &cases, const std::vector<size_t> &indices, const char *mode, u32 repeat,
                  bool retain, JsonWriter &writer)
    {
        const auto memory_before = CaptureMemory();
        const auto start = Clock::now();
        std::vector<Pending> pending;
        u64 peak_reserved = 0u;
        u32 peak_queued = 0u, peak_running = 0u, forced_releases = 0u;
        for (const auto index : indices)
        {
            const auto &entry = cases[index];
            TextureImportSetting settings;
            settings._is_srgb = entry._srgb;
            settings._content = entry._srgb ? ETextureContent::kColor : ETextureContent::kData;
            settings._compression = ETextureCompression::kNone;
            settings._generate_mipmap = true;
            const auto ticket = system.RequestExternalTexturePrepare(entry._path, settings, entry._hash, 512u);
            Require(static_cast<bool>(ticket), "Texture ticket rejected");
            pending.push_back({index, ticket});
        }
        writer.StartObject();
        writer.Key("mode"); writer.String(mode);
        writer.Key("repeat"); writer.Uint(repeat);
        writer.Key("tickets"); writer.StartArray();
        size_t remaining = pending.size();
        while (remaining != 0u)
        {
            Require(Elapsed(start) < 300ull * 1000000ull, "Texture batch timed out");
            system.Tick(0.0f);
            const auto diagnostics = system.ExternalTexturePreparationDiagnostics();
            peak_reserved = std::max(peak_reserved, diagnostics._reserved_bytes);
            peak_queued = std::max(peak_queued, diagnostics._queued);
            peak_running = std::max(peak_running, diagnostics._running);
            for (auto &item : pending)
            {
                if (item._done)
                    continue;
                const auto status = system.QueryExternalTexturePrepare(item._ticket);
                if (!status.IsTerminal())
                    continue;
                ValidateArtifact(cases[item._index], status);
                Require(status._timings._worker_started && status._timings._worker_finished, "Worker timing unavailable");
                Require(status._timings._total_us <= Elapsed(start) + 100000u, "Ticket duration exceeds batch wall time");
                writer.StartObject();
                writer.Key("case"); writer.String(cases[item._index]._name.c_str());
                writer.Key("path"); writer.String(cases[item._index]._path_text.c_str());
                writer.Key("source_sha256"); writer.String(status._source_hash.c_str());
                writer.Key("source_width"); writer.Uint(cases[item._index]._width);
                writer.Key("source_height"); writer.Uint(cases[item._index]._height);
                writer.Key("srgb"); writer.Bool(cases[item._index]._srgb);
                writer.Key("width"); writer.Uint(status._artifact->_desc._width);
                writer.Key("height"); writer.Uint(status._artifact->_desc._height);
                writer.Key("mips"); writer.Uint(status._artifact->_desc._mip_count);
                writer.Key("artifact_bytes"); writer.Uint64(status._artifact->_pixel_data.size());
                writer.Key("reserved_bytes"); writer.Uint64(status._reserved_bytes);
                writer.Key("estimated_peak_bytes"); writer.Uint64(status._estimated_peak_bytes);
                WriteTimings(writer, status);
                writer.EndObject();
                item._done = true;
                --remaining;
                if (!retain)
                {
                    system.ReleaseExternalTexturePrepare(item._ticket);
                    item._released = true;
                }
            }
            // Ready artifacts retain reservations. Release one if they prevent any queued task from starting.
            if (retain && remaining != 0u && diagnostics._running == 0u && diagnostics._queued != 0u)
            {
                for (auto &item : pending)
                {
                    if (item._done && !item._released)
                    {
                        system.ReleaseExternalTexturePrepare(item._ticket);
                        item._released = true;
                        ++forced_releases;
                        break;
                    }
                }
            }
            if (remaining != 0u)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        writer.EndArray();
        writer.Key("wall_us"); writer.Uint64(Elapsed(start));
        writer.Key("peak_reserved_bytes"); writer.Uint64(peak_reserved);
        writer.Key("peak_queued"); writer.Uint(peak_queued);
        writer.Key("peak_running"); writer.Uint(peak_running);
        writer.Key("pressure_releases"); writer.Uint(forced_releases);
        writer.Key("retained_reserved_bytes"); writer.Uint64(system.ExternalTexturePreparationDiagnostics()._reserved_bytes);
        writer.Key("memory_before"); WriteMemory(writer, memory_before);
        writer.Key("memory_after"); WriteMemory(writer, CaptureMemory());
        writer.EndObject();
        for (const auto &item : pending)
            if (!item._released)
                system.ReleaseExternalTexturePrepare(item._ticket);
    }

    String Run(const Path &manifest_path, const Path &root, u32 workers)
    {
        std::ifstream stream(manifest_path, std::ios::binary);
        Require(stream.good(), "Cannot open manifest");
        const String manifest_text{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
        rapidjson::Document manifest;
        manifest.Parse(manifest_text.data(), manifest_text.size());
        Require(!manifest.HasParseError(), "Invalid manifest JSON");
        auto cases = ReadCases(manifest);
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        const String empty_database = "{\"assets\":[]}";
        fs::create_directories(config._engine_root);
        std::ofstream(config._engine_root / "assetdb.alasset", std::ios::binary) << empty_database;
        AssetSystem system;
        Require(system.Initialize(config) == 0 && Render::g_pGfxContext == nullptr, "CPU-only asset system initialization failed");
        if (manifest.HasMember("memory_gate"))
        {
            Require(manifest["memory_gate"].IsBool(), "Invalid memory gate");
            if (manifest["memory_gate"].GetBool())
                WaitForMemoryMonitor(root);
        }
        bool sequential = true, batch_release = true, batch_retain = true;
        if (manifest.HasMember("modes"))
        {
            Require(manifest["modes"].IsArray() && !manifest["modes"].Empty(), "Invalid modes");
            sequential = batch_release = batch_retain = false;
            for (const auto &mode : manifest["modes"].GetArray())
            {
                Require(mode.IsString(), "Invalid mode");
                const std::string_view name(mode.GetString(), mode.GetStringLength());
                if (name == "sequential")
                    sequential = true;
                else if (name == "batch_release")
                    batch_release = true;
                else if (name == "batch_retain")
                    batch_retain = true;
                else
                    throw std::runtime_error("Unknown mode");
            }
        }
        rapidjson::StringBuffer buffer;
        JsonWriter writer(buffer);
        writer.StartObject();
        writer.Key("configuration"); writer.String("CPU-only production loader, 512px preview");
        writer.Key("worker_count"); writer.Uint(workers);
        writer.Key("scope"); writer.String("Sequential, batch with immediate release, and batch retaining ready reservations until pressure");
        writer.Key("reference_memory"); writer.String("One preview per case is retained outside loader reservations for byte comparison");
        writer.Key("batches"); writer.StartArray();
        std::vector<size_t> indices;
        for (size_t index = 0u; index < cases.size(); ++index)
            indices.push_back(index);
        for (u32 repeat = 0u; repeat < manifest["repeats"].GetUint(); ++repeat)
        {
            if (sequential)
            {
                for (const auto index : indices)
                    RunBatch(system, cases, {index}, "sequential", repeat, false, writer);
            }
            if (batch_release)
                RunBatch(system, cases, indices, "batch_release", repeat, false, writer);
            if (batch_retain)
                RunBatch(system, cases, indices, "batch_retain", repeat, true, writer);
        }
        writer.EndArray();
        const auto final_diagnostics = system.ExternalTexturePreparationDiagnostics();
        Require(final_diagnostics._reserved_bytes == 0u && final_diagnostics._running == 0u && final_diagnostics._queued == 0u,
                "Batch release retained texture preparation resources");
        writer.Key("final_reserved_bytes"); writer.Uint64(final_diagnostics._reserved_bytes);
        writer.Key("status"); writer.String("PASS");
        writer.EndObject();
        system.BeginShutdown();
        system.Drain();
        system.ReleaseRuntimeResources();
        return {buffer.GetString(), buffer.GetSize()};
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 3)
        return 2;
    const auto manifest = fs::absolute(argv[1]);
    const auto root = fs::absolute(argv[2]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    u32 workers = 0u;
    try
    {
        workers = ReadWorkerCount(manifest);
    }
    catch (const std::exception &error)
    {
        std::ofstream(root / "failure.txt") << error.what();
        std::cerr << "ExternalTexturePrepareProbe FAIL: " << error.what() << '\n';
        TimeMgr::Shutdown();
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return 1;
    }
    Core::ThreadPool::Init(workers, "ExternalTexturePrepareProbe");
    int result = 0;
    try
    {
        const auto report = Run(manifest, root, workers);
        std::ofstream(root / "samples.json", std::ios::binary) << report;
        std::cout << "ExternalTexturePrepareProbe PASS\n";
    }
    catch (const std::exception &error)
    {
        std::ofstream(root / "failure.txt") << error.what();
        std::cerr << "ExternalTexturePrepareProbe FAIL: " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
