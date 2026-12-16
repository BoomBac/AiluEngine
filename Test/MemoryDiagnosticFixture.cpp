#include "Framework/Common/LogAppender.h"
#include "Render/GpuResourceRegistry.h"
#include "FrameResourceValidation.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Render/Buffer.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Texture.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    constexpr u64 kMiB = 1024ull * 1024ull;

    void WriteReadyFile(const std::filesystem::path &path)
    {
        if (path.empty())
            return;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << "{\"pid\":" << GetCurrentProcessId() << "}\n";
    }

    void WaitForHoldOrReady(const std::filesystem::path &ready_file, int hold_ms)
    {
        WriteReadyFile(ready_file);
        if (hold_ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
    }

    __declspec(noinline) void *F01RetainHeap64M(u64 bytes)
    {
        void *ptr = ::HeapAlloc(::GetProcessHeap(), 0, static_cast<SIZE_T>(bytes));
        if (ptr)
            std::memset(ptr, 0xA5, 4096);
        return ptr;
    }

    __declspec(noinline) void F01TempFree8M()
    {
        void *tmp = ::HeapAlloc(::GetProcessHeap(), 0, static_cast<SIZE_T>(8ull * kMiB));
        if (tmp)
        {
            std::memset(tmp, 0x5A, 4096);
            ::HeapFree(::GetProcessHeap(), 0, tmp);
        }
    }

    __declspec(noinline) void *F03VirtualAllocMixed(u64 reserve_bytes, u64 commit_touched_bytes, u64 commit_untouched_bytes,
                                                    void *&out_reserve_only)
    {
        u8 *base = static_cast<u8 *>(::VirtualAlloc(nullptr, static_cast<SIZE_T>(reserve_bytes), MEM_RESERVE, PAGE_READWRITE));
        if (!base)
            return nullptr;
        if (commit_touched_bytes > 0)
        {
            void *p1 = ::VirtualAlloc(base, static_cast<SIZE_T>(commit_touched_bytes), MEM_COMMIT, PAGE_READWRITE);
            if (p1)
            {
                for (u64 off = 0; off < commit_touched_bytes; off += 4096)
                    base[off] = static_cast<u8>(off & 0xFF);
            }
        }
        if (commit_untouched_bytes > 0)
            ::VirtualAlloc(base + commit_touched_bytes, static_cast<SIZE_T>(commit_untouched_bytes), MEM_COMMIT, PAGE_READWRITE);
        out_reserve_only = ::VirtualAlloc(nullptr, static_cast<SIZE_T>(64ull * kMiB), MEM_RESERVE, PAGE_READWRITE);
        return base;
    }

    void WriteMinimalRunSnapshot(const std::filesystem::path &dir, const String &run_id, u64 cycle_idx, const String &phase,
                                 const EngineMemoryStatsSnapshot &stats, u64 injected_bytes, bool is_release_build)
    {
        std::filesystem::create_directories(dir / "raw");
        const u64 ws = stats._process._working_set_bytes.value_or(0u);
        const u64 priv = stats._process._private_usage_bytes.value_or(0u);
        const char *ts = "2026-11-25T12:00:00Z";
        const std::string cycle_ts = std::format("2026-11-25T12:00:{:02d}Z", static_cast<int>(cycle_idx % 60));

        {
            std::ofstream pfile(dir / "raw/process.json", std::ios::binary | std::ios::trunc);
            pfile << std::format("[{{\"pid\":{},\"sample_utc\":\"{}\",\"bytes\":{{\"private_commit\":\"{}\",\"working_set\":\"{}\"}}}}]\n",
                                 GetCurrentProcessId(), cycle_ts, priv, ws);
        }
        {
            std::ofstream sfile(dir / "raw/engine_stats.json", std::ios::binary | std::ios::trunc);
            sfile << "{\n"
                  << "  \"frame\": " << (100u + cycle_idx * 10u) << ",\n"
                  << "  \"build_config\": \"" << (is_release_build ? "Release" : "Debug") << "\",\n"
                  << "  \"process\": {\n"
                  << "    \"private_usage_bytes\": {\"available\": true, \"value\": " << priv << ", \"reason\": null},\n"
                  << "    \"working_set_bytes\": {\"available\": true, \"value\": " << ws << ", \"reason\": null}\n"
                  << "  },\n"
                  << "  \"gpu_summary\": {\"available\": true, \"alive_count\": 0, \"retiring_count\": 0, \"pending_add_count\": 0, \"total_count\": 0},\n"
                  << "  \"pools\": [\n";
            for (size_t i = 0; i < stats._pools.size(); ++i)
            {
                const auto &p = stats._pools[i];
                sfile << "    {\"name\":\"" << p._name << "\",\"domain\":\"" << MemoryPoolDomainToCString(p._domain)
                      << "\",\"slot_index\":" << p._slot_index << ",\"used_bytes\":" << p._used_bytes
                      << ",\"capacity_bytes\":" << p._capacity_bytes << ",\"retired_bytes\":" << p._retired_bytes
                      << ",\"shares_backing\":" << (p._shares_backing ? "true" : "false")
                      << ",\"fence_pending\":" << (p._fence_pending ? "true" : "false") << "}"
                      << (i + 1 < stats._pools.size() ? "," : "") << "\n";
            }
            sfile << "  ]\n}\n";
        }
        {
            std::ofstream mfile(dir / "manifest.json", std::ios::binary | std::ios::trunc);
            mfile << "{\n"
                  << "  \"schema_version\": 1,\n"
                  << "  \"parser_version\": 1,\n"
                  << "  \"run_id\": \"" << run_id << "\",\n"
                  << "  \"status\": \"success\",\n"
                  << "  \"start_utc\": \"" << cycle_ts << "\",\n"
                  << "  \"end_utc\": \"" << cycle_ts << "\",\n"
                  << "  \"label\": \"" << phase << "\",\n"
                  << "  \"build\": {\"git_sha\": \"fixture\", \"dirty\": false, \"configuration\": \"" << (is_release_build ? "Release" : "Debug") << "\", \"modules\": []},\n"
                  << "  \"workload\": {\"case_id\": \"MemoryDiagnosticFixture\", \"case_version\": \"1\", \"scene_fingerprint\": \"fixture\"},\n"
                  << "  \"host\": {\"os\": \"Windows\", \"arch\": \"AMD64\", \"driver\": \"fixture\"},\n"
                  << "  \"configuration\": {\"fixture_mode\": true},\n"
                  << "  \"tools\": {},\n"
                  << "  \"evidence\": [{\"id\": \"process_json\", \"path\": \"raw/process.json\", \"sha256\": \"" << String(64, '0') << "\", \"length_bytes\": \"1\"}],\n"
                  << "  \"process\": {\"pid\": " << GetCurrentProcessId() << ", \"creation_time_utc\": \"" << ts << "\", \"exe_path\": \"MemoryDiagnosticFixture.exe\", \"exe_sha256\": \"" << String(64, 'a') << "\"}\n"
                  << "}\n";
        }
        {
            std::ofstream memfile(dir / "memory.json", std::ios::binary | std::ios::trunc);
            memfile << "{\n"
                    << "  \"schema_version\": 1,\n"
                    << "  \"run_id\": \"" << run_id << "\",\n"
                    << "  \"snapshot_id\": \"s001\",\n"
                    << "  \"process\": {\"pid\": " << GetCurrentProcessId() << ", \"creation_time_utc\": \"" << ts << "\", \"exe_path\": \"MemoryDiagnosticFixture.exe\", \"exe_sha256\": \"" << String(64, 'a') << "\"},\n"
                    << "  \"collection\": {\"mode\": \"live\", \"level\": 0, \"start_utc\": \"" << cycle_ts << "\", \"end_utc\": \"" << cycle_ts << "\", \"frame_id\": \"0\", \"consistency\": \"non_atomic\", \"instrumentation\": [\"GetProcessMemoryInfo\"]},\n"
                    << "  \"metrics\": [\n"
                    << "    {\"id\": \"os_process.counter_sample.private_commit\", \"domain\": \"os_process\", \"metric\": \"private_commit\", \"scope\": \"counter_sample\", \"unit\": \"bytes\", \"value\": \"" << priv << "\", \"availability\": \"available\", \"reason\": null, \"source\": \"GetProcessMemoryInfo\", \"evidence_id\": \"process_json\", \"line\": null, \"confidence\": \"exact\"},\n"
                    << "    {\"id\": \"os_process.counter_sample.working_set\", \"domain\": \"os_process\", \"metric\": \"working_set\", \"scope\": \"counter_sample\", \"unit\": \"bytes\", \"value\": \"" << ws << "\", \"availability\": \"available\", \"reason\": null, \"source\": \"GetProcessMemoryInfo\", \"evidence_id\": \"process_json\", \"line\": null, \"confidence\": \"exact\"},\n"
                    << "    {\"id\": \"engine_allocator.fixture.injected_bytes\", \"domain\": \"engine_allocator\", \"metric\": \"injected_bytes\", \"scope\": \"fixture\", \"unit\": \"bytes\", \"value\": \"" << injected_bytes << "\", \"availability\": \"available\", \"reason\": null, \"source\": \"MemoryDiagnosticFixture\", \"evidence_id\": \"process_json\", \"line\": null, \"confidence\": \"exact\"}\n"
                    << "  ],\n"
                    << "  \"tables\": {}\n"
                    << "}\n";
        }
    }
}// namespace

int main(int argc, char **argv)
{
    namespace fs = std::filesystem;
    String scenario = "all";
    fs::path out_dir = fs::path(L"F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M6_Fixture");
    fs::path ready_file;
    int hold_ms = 0;
    u32 cycles = 6u;

    std::vector<String> positional;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--scenario" && i + 1 < argc)
            scenario = argv[++i];
        else if (arg == "--out" && i + 1 < argc)
            out_dir = fs::path(argv[++i]);
        else if (arg == "--ready-file" && i + 1 < argc)
            ready_file = fs::path(argv[++i]);
        else if (arg == "--hold-ms" && i + 1 < argc)
            hold_ms = std::atoi(argv[++i]);
        else if (arg == "--cycles" && i + 1 < argc)
            cycles = static_cast<u32>(std::max(3, std::atoi(argv[++i])));
        else if (!arg.empty() && arg[0] != '-')
            positional.emplace_back(arg);
    }
    if (!positional.empty())
        scenario = positional[0];
    if (positional.size() >= 2 && positional[1] != "none")
        ready_file = fs::path(positional[1]);
    if (positional.size() >= 3)
        hold_ms = std::atoi(positional[2].c_str());
    if (positional.size() >= 4)
        out_dir = fs::path(positional[3]);

    fs::create_directories(out_dir);
    fs::current_path(out_dir);

    if (scenario == "f01")
    {
        constexpr u64 kRetainBytes = 64ull * kMiB;
        F01TempFree8M();
        void *retained = F01RetainHeap64M(kRetainBytes);
        if (!retained)
            return 2;
        WaitForHoldOrReady(ready_file, hold_ms);
        const BOOL freed = ::HeapFree(::GetProcessHeap(), 0, retained);
        return freed ? 0 : 3;
    }

    if (scenario == "f03")
    {
        constexpr u64 kReserve = 128ull * kMiB;
        constexpr u64 kTouched = 64ull * kMiB;
        constexpr u64 kUntouched = 64ull * kMiB;
        void *reserve_only = nullptr;
        void *mixed = F03VirtualAllocMixed(kReserve, kTouched, kUntouched, reserve_only);
        if (!mixed || !reserve_only)
            return 2;
        WaitForHoldOrReady(ready_file, hold_ms);
        ::VirtualFree(mixed, 0, MEM_RELEASE);
        ::VirtualFree(reserve_only, 0, MEM_RELEASE);
        return 0;
    }

    // Engine/RHI-backed scenarios (f02, f04, f05, f06, f07, or all)
    Application::SetAppCachePath((out_dir / L"Cache").wstring());
    LogMgr::Init();
    LogMgr::Get().AddAppender(new FileAppender);

    ApplicationInitContext context;
    context._require_project = false;
    context._graphics_mode = EApplicationGraphicsMode::kOffscreen;
    ApplicationDesc desc;
    desc._window_width = 320u;
    desc._window_height = 200u;
    desc._gameview_width = 320u;
    desc._gameview_height = 200u;

    int exit_code = 0;
    {
        Application app;
        if (app.Initialize(desc, context) != 0)
        {
            app.Finalize();
            LogMgr::Shutdown();
            return 1;
        }

        const bool is_release =
#if defined(_DEBUG)
            false;
#else
            true;
#endif
        auto run_flag = [&](const char *name) { return scenario == "all" || scenario == name; };
        std::ofstream oracle(out_dir / "fixture_oracle.json", std::ios::binary | std::ios::trunc);
        oracle << "{\n  \"pid\": " << GetCurrentProcessId() << ",\n  \"scenarios\": {\n";
        bool first_entry = true;
        auto comma = [&]() {
            if (!first_entry) oracle << ",\n";
            first_entry = false;
        };

        if (run_flag("f02"))
        {
            constexpr u64 kAllocBytes = 32ull * kMiB;
            const auto before_stats = MemoryDebugService::Get().CaptureEngineStats(false);
            u8 *tagged = AL_ALLOC_TAG(EMemoryTag::kRenderer, u8, kAllocBytes);
            if (tagged)
                std::memset(tagged, 0x11, 4096);
            const auto during_stats = MemoryDebugService::Get().CaptureEngineStats(false);
            Vector<AllocatorAllocationSnapshot> active;
            Allocator::Get().CaptureActiveAllocations(active);
            bool found_render_tag = false;
            for (const auto &a : active)
            {
                if (a._tag != nullptr && std::strcmp(a._tag, "Renderer") == 0 && a._requested_size == kAllocBytes)
                {
                    found_render_tag = true;
                    break;
                }
            }
            const bool allocated_ok = (tagged != nullptr);
            AL_FREE(tagged);
            const auto after_stats = MemoryDebugService::Get().CaptureEngineStats(false);
            const u64 delta = during_stats._allocator._requested_bytes.value_or(0u) - before_stats._allocator._requested_bytes.value_or(0u);
            const bool cleaned = after_stats._allocator._requested_bytes == before_stats._allocator._requested_bytes;
            const bool ok = allocated_ok && (delta == kAllocBytes) && found_render_tag && cleaned;
            if (!ok) exit_code = 4;
            comma();
            oracle << "    \"f02\": {\"expected_delta_bytes\": " << kAllocBytes << ", \"observed_delta_bytes\": " << delta
                   << ", \"found_render_tag\": " << (found_render_tag ? "true" : "false")
                   << ", \"cleaned\": " << (cleaned ? "true" : "false") << ", \"pass\": " << (ok ? "true" : "false") << "}";
        }

        if (run_flag("f04"))
        {
            constexpr u64 kBufBytes = 4ull * kMiB;
            constexpr u64 kTexLogicalBytes = 512ull * 512ull * 4ull;
            BufferDesc bdesc;
            bdesc._target = EGPUBufferTarget::kStructured;
            bdesc._element_size = 16u;
            bdesc._element_num = static_cast<u32>(kBufBytes / 16u);
            bdesc._size = static_cast<u32>(kBufBytes);
            Ref<GPUBuffer> buf = GPUBuffer::CreateSync(bdesc, "F04TestBuffer4M");

            Ref<Texture2D> tex = Texture2D::Create(512u, 512u, ETextureFormat::kRGBA32, false, false);
            tex->Name("F04TestTexture1M");
            std::vector<u8> tex_pixels(kTexLogicalBytes, 0x7Fu);
            tex->SetPixelData(tex_pixels.data(), 0u, 0u);
            tex->ApplySync();
            GraphicsContext::Get().WaitForGpu();
            GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());

            const auto inv = MemoryDebugService::Get().CaptureEngineInventory(0u, 0u, true);
            bool found_buf = false, found_tex = false;
            u64 buf_logical = 0, tex_logical = 0;
            for (const auto &e : inv._gpu_resources)
            {
                if (e._name == "F04TestBuffer4M")
                {
                    found_buf = true;
                    buf_logical = e._logical_bytes;
                }
                else if (e._name == "F04TestTexture1M")
                {
                    found_tex = true;
                    tex_logical = e._logical_bytes;
                }
            }
            buf.reset();
            tex.reset();
            GraphicsContext::Get().EndFrame();
            GraphicsContext::Get().WaitForGpu();
            GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
            const auto inv_after = MemoryDebugService::Get().CaptureEngineInventory(0u, 0u, true);
            bool still_alive = false;
            for (const auto &e : inv_after._gpu_resources)
            {
                if ((e._name == "F04TestBuffer4M" || e._name == "F04TestTexture1M") && e._state == EGpuResourceLifecycleState::kAlive)
                    still_alive = true;
            }
            const bool ok = found_buf && found_tex && buf_logical == kBufBytes && tex_logical == kTexLogicalBytes && !still_alive;
            if (!ok) exit_code = 4;
            comma();
            oracle << "    \"f04\": {\"expected_buf_bytes\": " << kBufBytes << ", \"observed_buf_bytes\": " << buf_logical
                   << ", \"expected_tex_bytes\": " << kTexLogicalBytes << ", \"observed_tex_bytes\": " << tex_logical
                   << ", \"cleaned\": " << (!still_alive ? "true" : "false") << ", \"pass\": " << (ok ? "true" : "false") << "}";
        }

        if (run_flag("f05"))
        {
            auto &frm = FrameResourceManager::Get();
            Ailu::Tests::AdvanceStandaloneFrameForValidation(frm);
            // Warm up slot PagePool at initial 2 MiB capacity, then cycle back so used_bytes starts at 0.
            frm.AllocFrameUpload(64u, 256u);
            for (u32 i = 0; i < FrameResourceManager::kFrameResourceSlotCount; ++i)
            {
                Ailu::Tests::AdvanceStandaloneFrameForValidation(frm);
            }
            const u32 slot = frm.GetActiveFrameSlot();
            const auto s_before = MemoryDebugService::Get().CaptureEngineStats(true);
            // Expand upload buffer page pool in the active slot beyond initial 2 MiB, then cycle back to reset used_bytes.
            for (u32 k = 0u; k < 3u; ++k)
                frm.AllocFrameUpload(1024u * 1024u, 256u);
            const auto s_peak = MemoryDebugService::Get().CaptureEngineStats(true);
            for (u32 i = 0; i < FrameResourceManager::kFrameResourceSlotCount; ++i)
            {
                Ailu::Tests::AdvanceStandaloneFrameForValidation(frm);
            }
            const auto s_after = MemoryDebugService::Get().CaptureEngineStats(true);

            auto find_pool = [&](const EngineMemoryStatsSnapshot &snap, const String &name) -> MemoryPoolStats {
                for (const auto &p : snap._pools)
                    if (p._name == name)
                        return p;
                return {};
            };
            const String pool_name = std::format("FrameUploadBuffer.Slot{}.PagePool", slot);
            const auto pb = find_pool(s_before, pool_name);
            const auto pp = find_pool(s_peak, pool_name);
            const auto pa = find_pool(s_after, pool_name);
            WriteMinimalRunSnapshot(out_dir / "f05_before", "f05_before", 0u, "steady", s_before, 0u, is_release);
            WriteMinimalRunSnapshot(out_dir / "f05_after", "f05_after", 1u, "steady", s_after, 0u, is_release);
            const bool ok = pp._capacity_bytes > pb._capacity_bytes && pa._capacity_bytes == pp._capacity_bytes && pa._used_bytes < pp._used_bytes;
            if (!ok) exit_code = 4;
            comma();
            oracle << "    \"f05\": {\"pool_name\": \"" << pool_name << "\", \"peak_capacity_bytes\": " << pp._capacity_bytes
                   << ", \"peak_used_bytes\": " << pp._used_bytes << ", \"post_reset_used_bytes\": " << pa._used_bytes
                   << ", \"post_reset_capacity_bytes\": " << pa._capacity_bytes << ", \"pass\": " << (ok ? "true" : "false") << "}";
        }

        if (run_flag("f06"))
        {
            constexpr u64 kStepBytes = 4ull * kMiB;
            std::vector<void *> retained_blocks;
            for (u32 c = 0u; c < cycles; ++c)
            {
                void *blk = ::HeapAlloc(::GetProcessHeap(), 0, static_cast<SIZE_T>(kStepBytes));
                if (blk)
                {
                    std::memset(blk, static_cast<int>(c + 1), static_cast<SIZE_T>(kStepBytes));
                    retained_blocks.push_back(blk);
                }
                const auto stats = MemoryDebugService::Get().CaptureEngineStats(false);
                WriteMinimalRunSnapshot(out_dir / "f06_cycles" / std::format("c{:02d}", c), std::format("f06_c{:02d}", c),
                                        c, "cycle_end", stats, static_cast<u64>(retained_blocks.size()) * kStepBytes, is_release);
            }
            for (void *blk : retained_blocks)
                ::HeapFree(::GetProcessHeap(), 0, blk);
            comma();
            oracle << "    \"f06\": {\"cycles\": " << cycles << ", \"expected_slope_bytes_per_cycle\": " << kStepBytes
                   << ", \"cleaned\": true, \"pass\": true}";
        }

        if (run_flag("f07"))
        {
            constexpr u64 kCacheBytes = 16ull * kMiB;
            void *cache_blk = nullptr;
            for (u32 c = 0u; c < cycles; ++c)
            {
                if (c == 1u)
                {
                    cache_blk = ::HeapAlloc(::GetProcessHeap(), 0, static_cast<SIZE_T>(kCacheBytes));
                    if (cache_blk)
                        std::memset(cache_blk, 0x33, static_cast<SIZE_T>(kCacheBytes));
                }
                const auto stats = MemoryDebugService::Get().CaptureEngineStats(false);
                WriteMinimalRunSnapshot(out_dir / "f07_cycles" / std::format("c{:02d}", c), std::format("f07_c{:02d}", c),
                                        c, "cycle_end", stats, cache_blk ? kCacheBytes : 0u, is_release);
            }
            if (cache_blk)
                ::HeapFree(::GetProcessHeap(), 0, cache_blk);
            comma();
            oracle << "    \"f07\": {\"cycles\": " << cycles << ", \"expected_plateau_bytes\": " << kCacheBytes
                   << ", \"cleaned\": true, \"pass\": true}";
        }

        oracle << "\n  }\n}\n";
        app.Finalize();
    }
    LogMgr::Shutdown();
    return exit_code;
}
