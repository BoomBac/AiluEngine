#include "Framework/Common/Application.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/Buffer.h"
#include "Render/FrameAllocator.h"
#include "Render/FrameResource.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Texture.h"
#include "RHI/Types/Format.h"
#include "Scene/Scene.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    u32 g_checks = 0u;
    u32 g_failures = 0u;

    void Check(bool condition, const char *message)
    {
        ++g_checks;
        if (condition)
            return;
        ++g_failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    String JsonEscape(StringView s)
    {
        String out;
        out.reserve(s.size() + 8u);
        for (char c : s)
        {
            switch (c)
            {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
            }
        }
        return out;
    }

    String OptU64ToJson(const std::optional<u64> &val, const String &reason)
    {
        if (val.has_value())
            return std::format("{{\"available\": true, \"value\": {}, \"reason\": null}}", *val);
        return std::format("{{\"available\": false, \"value\": null, \"reason\": \"{}\"}}", JsonEscape(reason));
    }

    u64 ExpectedTextureLogicalBytes(const RHI::TextureDesc &desc)
    {
        u64 per_layer = 0u;
        for (u32 mip = 0u; mip < desc._mip_levels; ++mip)
        {
            const u32 mw = std::max<u32>(1u, desc._extent._width >> mip);
            const u32 mh = std::max<u32>(1u, desc._extent._height >> mip);
            const u32 md = desc._dimension == RHI::ETextureDimension::k3D ? std::max<u32>(1u, desc._extent._depth >> mip) : 1u;
            RHI::FormatFootprint fp{};
            if (RHI::CalculateFormatFootprint(desc._format, mw, mh, md, fp) != RHI::EFormatStatus::kSuccess)
                return 0u;
            per_layer += fp._total_bytes;
        }
        return per_layer * std::max<u64>(1u, desc._array_layers) * std::max<u64>(1u, desc._sample_count);
    }

    void WriteReportJson(const std::filesystem::path &path, const EngineMemoryStatsSnapshot &stats,
                         const EngineMemoryInventorySnapshot &inv, bool bounded_ok, bool buffer_ok, bool texture_ok,
                         bool pool_fence_ok)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "{\n";
        out << "  \"build_config\": \"" << JsonEscape(stats._build_config) << "\",\n";
        out << "  \"frame\": " << stats._frame << ",\n";
        out << "  \"checks\": " << g_checks << ",\n";
        out << "  \"failures\": " << g_failures << ",\n";
        out << "  \"bounded_telemetry_ok\": " << (bounded_ok ? "true" : "false") << ",\n";
        out << "  \"buffer_generation_and_size_ok\": " << (buffer_ok ? "true" : "false") << ",\n";
        out << "  \"texture_mip_cube_size_ok\": " << (texture_ok ? "true" : "false") << ",\n";
        out << "  \"pool_fence_state_ok\": " << (pool_fence_ok ? "true" : "false") << ",\n";
        out << "  \"process\": {\n";
        out << "    \"working_set_bytes\": " << OptU64ToJson(stats._process._working_set_bytes, stats._process._unavailable_reason) << ",\n";
        out << "    \"private_usage_bytes\": " << OptU64ToJson(stats._process._private_usage_bytes, stats._process._unavailable_reason) << "\n";
        out << "  },\n";
        out << "  \"allocator\": {\n";
        out << "    \"available\": " << (stats._allocator._available ? "true" : "false") << ",\n";
        out << "    \"detailed_tracking_available\": " << (stats._allocator._detailed_tracking_available ? "true" : "false") << ",\n";
        out << "    \"detailed_unavailable_reason\": "
            << (stats._allocator._detailed_tracking_available ? "null"
                                                             : ("\"" + JsonEscape(stats._allocator._detailed_unavailable_reason) + "\""))
            << ",\n";
        out << "    \"requested_bytes\": " << OptU64ToJson(stats._allocator._requested_bytes, "Unavailable") << ",\n";
        out << "    \"reserved_bytes\": " << OptU64ToJson(stats._allocator._reserved_bytes, "Unavailable") << ",\n";
        out << "    \"saved_snapshot_count\": " << stats._allocator._saved_snapshot_count << ",\n";
        out << "    \"saved_snapshot_capacity\": " << stats._allocator._saved_snapshot_capacity << "\n";
        out << "  },\n";
        out << "  \"dxgi\": {\n";
        out << "    \"available\": " << (stats._dxgi._available ? "true" : "false") << ",\n";
        out << "    \"adapter_name\": \"" << JsonEscape(stats._dxgi._adapter_name) << "\",\n";
        out << "    \"local_budget_bytes\": " << stats._dxgi._local_budget_bytes << ",\n";
        out << "    \"local_current_usage_bytes\": " << stats._dxgi._local_current_usage_bytes << ",\n";
        out << "    \"non_local_current_usage_bytes\": " << stats._dxgi._non_local_current_usage_bytes << "\n";
        out << "  },\n";
        out << "  \"cpu_assets\": {\n";
        out << "    \"available\": " << (stats._cpu_assets._available ? "true" : "false") << ",\n";
        out << "    \"mesh_count\": " << stats._cpu_assets._mesh_count << ",\n";
        out << "    \"texture_count\": " << stats._cpu_assets._texture_count << ",\n";
        out << "    \"total_tracked_cpu_bytes\": " << stats._cpu_assets._total_tracked_cpu_bytes << ",\n";
        out << "    \"coverage_note\": \"" << JsonEscape(stats._cpu_assets._coverage_note) << "\"\n";
        out << "  },\n";
        out << "  \"gpu_summary\": {\n";
        out << "    \"alive_count\": " << inv._stats._gpu_summary._alive_count << ",\n";
        out << "    \"retiring_count\": " << inv._stats._gpu_summary._retiring_count << ",\n";
        out << "    \"total_logical_bytes\": " << inv._stats._gpu_summary._total_logical_bytes << ",\n";
        out << "    \"unique_native_backing_bytes\": " << inv._stats._gpu_summary._unique_native_backing_bytes << "\n";
        out << "  },\n";
        out << "  \"pools_count\": " << stats._pools.size() << ",\n";
        out << "  \"markers_count\": " << stats._recent_markers.size() << "\n";
        out << "}\n";
    }
}// namespace

int main(int argc, char **argv)
{
    namespace fs = std::filesystem;
    fs::path out_dir = fs::path(L"F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M4_20261125");
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::string_view(argv[i]) == "--out")
            out_dir = fs::path(argv[i + 1]);
    }
    const auto run_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path run_root = out_dir / ("smoke-run-" + std::to_string(run_id));
    fs::create_directories(run_root);
    fs::current_path(run_root);
    Application::SetAppCachePath((run_root / L"Cache").wstring());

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

    {
        Application app;
        const int init_rc = app.Initialize(desc, context);
        Check(init_rc == 0, "Application::Initialize offscreen succeeded");
        if (init_rc != 0)
        {
            app.Finalize();
            LogMgr::Shutdown();
            return 1;
        }

        auto &mem_svc = MemoryDebugService::Get();

        // 1. Bounded telemetry & L0 zero-detail contract
        Check(!mem_svc.IsTrackLeaksEnabled(), "MemoryDebugService disables live allocation tracking by default");
        for (int i = 0; i < 400; ++i)
            mem_svc.Tick(0.25f);
        Check(mem_svc.Timeline().size() <= kMemoryDebugTimelineCapacity, "Timeline stays bounded at kMemoryDebugTimelineCapacity");
        Check(mem_svc.CurrentSnapshot()._allocations.empty(), "L0 Tick does not populate full _allocations");
        for (int i = 0; i < 50; ++i)
            mem_svc.CreateSnapshot(false);
        const bool bounded_ok = mem_svc.SavedSnapshots().size() == kMemoryDebugSavedSnapshotCapacity;
        Check(bounded_ok, "SavedSnapshots caps at kMemoryDebugSavedSnapshotCapacity");
        mem_svc.ClearSavedSnapshots();

        // 2. Buffer with data generation update
        BufferDesc buf_desc;
        buf_desc._target = EGPUBufferTarget::kStructured;
        buf_desc._element_size = 16u;
        buf_desc._element_num = 8u;
        buf_desc._size = 128u;
        Ref<GPUBuffer> test_buf = GPUBuffer::CreateSync(buf_desc, "M4TelemetryTestBuffer");
        const std::array<u32, 32> payload_v1{};
        test_buf->SetData(reinterpret_cast<const u8 *>(payload_v1.data()), 128u);
        const u64 gen1 = test_buf->DataGeneration();
        test_buf->SetData(reinterpret_cast<const u8 *>(payload_v1.data()), 128u);
        const u64 gen2 = test_buf->DataGeneration();
        Check(gen2 > gen1, "GPUBuffer DataGeneration increments across updates");

        // 3. Cubemap texture with full mip chain
        Ref<CubeMap> test_cube = CubeMap::Create(32u, true, ETextureFormat::kRGBA32, false, false);
        test_cube->Name("M4TelemetryTestCube");
        test_cube->ApplySync();

        // 4. Frame pool + pending fence transition + resize
        FrameResourceManager::Get().NewFrame();
        auto upload = FrameResourceManager::Get().AllocFrameUpload(1024u, 256u);
        Check(upload._cpu_ptr != nullptr && upload._size >= 1024u, "FrameResourceManager AllocFrameUpload returns valid upload");
        TextureDesc pool_rt_desc(64u, 64u, ERenderTargetFormat::kDefault, ETextureDimension::kTex2D);
        auto pooled_tex = FrameResourceManager::Get().AllocTexture(pool_rt_desc);
        Check(pooled_tex._res != nullptr, "FrameResourceManager AllocTexture returns valid handle");
        FrameResourceManager::Get().FreeTexture(pooled_tex);

        // Advance slot to put free handle into _retired_texture_frees before next NewFrame completes
        FrameResourceManager::Get().NewFrame();
        const auto mid_stats = mem_svc.CaptureEngineStats(true);
        bool saw_pool_entry = false;
        for (const auto &p : mid_stats._pools)
        {
            if (p._name == "FrameResource.TexturePool" && p._total_count >= 1u)
                saw_pool_entry = true;
        }
        Check(saw_pool_entry, "FrameResource.TexturePool stats reported");

        // 5. Sync & capture inventory (must include our live Buffer and CubeMap with exact metrics)
        GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
        const auto inv = mem_svc.CaptureEngineInventory(0u, 0u, true);

        bool found_buf = false;
        bool buffer_ok = false;
        bool found_cube = false;
        bool texture_ok = false;
        for (const auto &e : inv._gpu_resources)
        {
            if (e._name == "M4TelemetryTestBuffer")
            {
                found_buf = true;
                buffer_ok = (e._kind == EGpuInventoryKind::kBuffer && e._buffer_size == 128u &&
                             e._buffer_element_count == 8u && e._buffer_element_stride == 16u &&
                             e._logical_bytes == 128u && e._native_version >= gen2);
            }
            if (e._name == "M4TelemetryTestCube")
            {
                found_cube = true;
                const u64 expected_cube_bytes = ExpectedTextureLogicalBytes(test_cube->GetPhysicalTextureDesc());
                texture_ok = (e._kind == EGpuInventoryKind::kTexture && e._width == 32u && e._height == 32u &&
                              e._array_size == 6u && e._mip_levels > 1u &&
                              e._logical_bytes == expected_cube_bytes && expected_cube_bytes > 32u * 32u * 4u * 6u);
            }
        }
        Check(found_buf && buffer_ok, "GPU inventory matched M4TelemetryTestBuffer descriptor, generation, and logical bytes");
        Check(found_cube && texture_ok, "GPU inventory matched M4TelemetryTestCube cubemap+mip logical bytes");

        // Release local refs BEFORE GPU idle so GpuResourceRegistry retires cleanly across fence wait
        test_buf.reset();
        test_cube.reset();

        Check(app.ResizeOffscreenTarget(400u, 300u), "Offscreen resize succeeded");
        GraphicsContext::Get().WaitForGpu();
        GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
        FrameResourceManager::Get().NewFrame();

        const auto final_stats = mem_svc.CaptureEngineStats(true);
        Check(final_stats._process._working_set_bytes.value_or(0u) > 0u, "Process working set > 0");
        Check(final_stats._process._private_usage_bytes.value_or(0u) > 0u, "Process private bytes > 0");
        Check(final_stats._allocator._available, "Allocator telemetry available");
        Check(final_stats._dxgi._available && final_stats._dxgi._local_budget_bytes > 0u, "DXGI adapter telemetry available");
        Check(final_stats._cpu_assets._available && !final_stats._cpu_assets._coverage_note.empty(), "CPU asset payload coverage note present");
#ifdef _DEBUG
        Check(final_stats._allocator._detailed_tracking_available, "Debug build enables detailed allocator tracking");
#else
        Check(!final_stats._allocator._detailed_tracking_available && !final_stats._allocator._detailed_unavailable_reason.empty(),
              "Release build reports null/reason for unavailable detailed allocator tracking");
#endif

        bool found_ready_marker = false;
        bool found_idle_marker = false;
        for (const auto &m : final_stats._recent_markers)
        {
            if (m._category == "engine_ready")
                found_ready_marker = true;
            if (m._category == "gpu_idle")
                found_idle_marker = true;
        }
        Check(found_ready_marker, "Lifecycle markers contain engine_ready");
        Check(found_idle_marker, "Lifecycle markers contain gpu_idle");

        // 6. Bounded read-only telemetry snapshot cache + TTL expiration
        mem_svc.ClearTelemetrySnapshots();
        for (u32 i = 0u; i < kMemoryTelemetrySnapshotCacheCapacity + 3u; ++i)
            mem_svc.CreateTelemetrySnapshot(false, 60.0);
        Check(mem_svc.TelemetrySnapshotCacheCount() == kMemoryTelemetrySnapshotCacheCapacity,
              "Telemetry snapshot cache stays bounded at kMemoryTelemetrySnapshotCacheCapacity");

        const auto expiring_snap = mem_svc.CreateTelemetrySnapshot(false, 0.02);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        EngineTelemetrySnapshotRecord queried_snap;
        String snap_err_code;
        String snap_err_msg;
        const bool snap_ok = mem_svc.QueryTelemetrySnapshot(expiring_snap._snapshot_id, queried_snap, snap_err_code, snap_err_msg);
        Check(!snap_ok && snap_err_code == "snapshot_expired", "Expired telemetry snapshot reports snapshot_expired");
        mem_svc.ClearTelemetrySnapshots();

        WriteReportJson(out_dir / "telemetry_smoke_report.json", final_stats, inv, bounded_ok, buffer_ok, texture_ok, saw_pool_entry);
        app.Finalize();
    }

    LogMgr::Shutdown();
    std::cout << "MemoryTelemetrySmoke: checks=" << g_checks << " failures=" << g_failures << '\n';
    return g_failures == 0u ? 0 : 1;
}
