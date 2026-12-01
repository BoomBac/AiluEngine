#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/ResourceMgr.h"
#include "Render/FrameResource.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsContext.h"
#include "pch.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

#include <algorithm>

namespace Ailu
{
    MemoryDebugService &MemoryDebugService::Get()
    {
        static MemoryDebugService s_service;
        return s_service;
    }

    void MemoryDebugService::NotifyDebugPanelVisible(u64 current_frame)
    {
        _last_panel_visible_frame = current_frame;
        _has_panel_visible_frame = true;
    }

    void MemoryDebugService::Tick(f32 delta_time)
    {
        _time_sec += delta_time;
        bool panel_visible = false;
        if (_has_panel_visible_frame && Render::g_pGfxContext != nullptr)
        {
            const u64 cur_frame = Render::GraphicsContext::Get().GetFrameCount();
            panel_visible = cur_frame >= _last_panel_visible_frame && (cur_frame - _last_panel_visible_frame) <= 4u;
        }
        Capture(delta_time, false, _detailed_capture_enabled || panel_visible);
    }

    u64 MemoryDebugService::CreateSnapshot(bool include_active_allocations)
    {
        const bool previous_track = _track_leaks;
        if (include_active_allocations)
            _track_leaks = true;
        Capture(0.0f, true, true);
        _track_leaks = previous_track;

        _current_snapshot._snapshot_id = _next_snapshot_id++;
        if (_saved_snapshots.size() >= kMemoryDebugSavedSnapshotCapacity)
            _saved_snapshots.erase(_saved_snapshots.begin());
        _saved_snapshots.push_back(_current_snapshot);
        return _current_snapshot._snapshot_id;
    }

    void MemoryDebugService::ClearSavedSnapshots()
    {
        _saved_snapshots.clear();
    }

    void MemoryDebugService::ClearEvents()
    {
        Allocator::Get().ClearMemoryDebugEvents();
        _recent_events.clear();
    }

    void MemoryDebugService::RecordLifecycleMarker(StringView category, StringView detail, u64 frame)
    {
        std::lock_guard lock(_marker_mutex);
        MemoryLifecycleMarker marker;
        marker._sequence = _next_marker_sequence++;
        marker._frame = frame != 0u ? frame : (Render::g_pGfxContext != nullptr ? Render::GraphicsContext::Get().GetFrameCount() : 0u);
        marker._time_sec = _time_sec;
        marker._category = String(category);
        marker._detail = String(detail);
        if (_lifecycle_markers.size() >= kMemoryDebugLifecycleMarkerCapacity)
            _lifecycle_markers.erase(_lifecycle_markers.begin());
        _lifecycle_markers.push_back(std::move(marker));
    }

    Vector<MemoryLifecycleMarker> MemoryDebugService::RecentMarkers(u32 max_count) const
    {
        std::lock_guard lock(_marker_mutex);
        const u32 count = std::min<u32>(max_count, static_cast<u32>(_lifecycle_markers.size()));
        Vector<MemoryLifecycleMarker> out;
        out.reserve(count);
        const size_t start = _lifecycle_markers.size() - count;
        for (size_t i = start; i < _lifecycle_markers.size(); ++i)
            out.push_back(_lifecycle_markers[i]);
        return out;
    }

    void MemoryDebugService::ClearLifecycleMarkers()
    {
        std::lock_guard lock(_marker_mutex);
        _lifecycle_markers.clear();
    }

    ProcessMemoryStats MemoryDebugService::QueryProcessMemoryStats()
    {
        ProcessMemoryStats stats;
#if defined(_WIN32)
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc), sizeof(pmc)))
        {
            stats._working_set_bytes = static_cast<u64>(pmc.WorkingSetSize);
            stats._private_usage_bytes = static_cast<u64>(pmc.PrivateUsage);
            stats._peak_working_set_bytes = static_cast<u64>(pmc.PeakWorkingSetSize);
        }
        else
        {
            stats._unavailable_reason = "GetProcessMemoryInfo failed";
        }
#else
        stats._unavailable_reason = "Process memory counters require Windows";
#endif
        return stats;
    }

    EngineMemoryStatsSnapshot MemoryDebugService::CaptureEngineStats(bool include_gpu) const
    {
        EngineMemoryStatsSnapshot snapshot;
        snapshot._time_sec = _time_sec;
#if defined(_DEBUG)
        snapshot._build_config = "Debug";
#else
        snapshot._build_config = "Release";
#endif
        snapshot._process = QueryProcessMemoryStats();
        Allocator::Get().CaptureTelemetryStats(snapshot._allocator);
        snapshot._allocator._saved_snapshot_count = static_cast<u64>(_saved_snapshots.size());
        snapshot._allocator._saved_snapshot_capacity = kMemoryDebugSavedSnapshotCapacity;

        if (include_gpu && Render::g_pGfxContext != nullptr)
        {
            auto &gfx = Render::GraphicsContext::Get();
            snapshot._frame = gfx.GetFrameCount();
            snapshot._dxgi = gfx.QueryDxgiVideoMemoryStats();
            snapshot._gpu_memory = gfx.QueryGpuMemorySnapshot(false);
            Render::FrameResourceManager::Get().CapturePoolStats(snapshot._pools);
            gfx.QueryBackendPoolStats(snapshot._pools);
            Render::GpuResourceRegistry::Get().CaptureQuickSummary(snapshot._gpu_summary);
        }
        else
        {
            snapshot._dxgi._unavailable_reason = include_gpu ? "GraphicsContext is not initialized" : "GPU telemetry skipped";
            snapshot._gpu_summary._unavailable_reason = snapshot._dxgi._unavailable_reason;
        }

        if (auto *resource_mgr = ResourceMgr::TryGet())
        {
            resource_mgr->CaptureCpuAssetPayloadStats(snapshot._cpu_assets);
        }
        else
        {
            snapshot._cpu_assets._unavailable_reason = "ResourceMgr is not initialized";
        }

        snapshot._recent_markers = RecentMarkers(32u);
        return snapshot;
    }

    EngineMemoryInventorySnapshot MemoryDebugService::CaptureEngineInventory(u32 max_entries, u32 offset, bool include_retiring) const
    {
        EngineMemoryInventorySnapshot inventory;
        inventory._stats = CaptureEngineStats(true);
        if (Render::g_pGfxContext != nullptr)
        {
            inventory._stats._gpu_memory = Render::GraphicsContext::Get().QueryGpuMemorySnapshot(true);
            Render::GpuResourceRegistry::Get().CaptureInventory(inventory._stats._gpu_summary, inventory._gpu_resources, max_entries, offset,
                                                                include_retiring);
        }
        return inventory;
    }

    EngineTelemetrySnapshotRecord MemoryDebugService::CreateTelemetrySnapshot(bool include_gpu, f64 ttl_sec) const
    {
        const f64 clamped_ttl = std::clamp(ttl_sec, 0.01, 3600.0);
        const u64 start_frame = Render::g_pGfxContext != nullptr ? Render::GraphicsContext::Get().GetFrameCount() : 0u;
        const f64 start_time = _time_sec;

        EngineMemoryInventorySnapshot inv;
        if (include_gpu)
            inv = CaptureEngineInventory(0u, 0u, true);
        else
            inv._stats = CaptureEngineStats(false);

        const u64 end_frame = inv._stats._frame;
        const f64 end_time = inv._stats._time_sec;
        const auto now = std::chrono::steady_clock::now();

        std::lock_guard lock(_telemetry_snapshot_mutex);
        _telemetry_snapshots.erase(
            std::remove_if(_telemetry_snapshots.begin(), _telemetry_snapshots.end(),
                           [&now](const CachedTelemetrySnapshot &entry)
                           {
                               const f64 age = std::chrono::duration<f64>(now - entry._created_steady).count();
                               return age > entry._record._ttl_sec;
                           }),
            _telemetry_snapshots.end());

        while (_telemetry_snapshots.size() >= kMemoryTelemetrySnapshotCacheCapacity)
            _telemetry_snapshots.erase(_telemetry_snapshots.begin());

        CachedTelemetrySnapshot cached;
        cached._created_steady = now;
        cached._record._sequence = _next_telemetry_snapshot_seq++;
        cached._record._snapshot_id = std::format("mem_snap_{}", cached._record._sequence);
        cached._record._start_frame = start_frame;
        cached._record._end_frame = end_frame;
        cached._record._start_time_sec = start_time;
        cached._record._end_time_sec = end_time;
        cached._record._ttl_sec = clamped_ttl;
        cached._record._expires_in_sec = clamped_ttl;
        cached._record._include_gpu = include_gpu;
        cached._record._inventory = std::move(inv);
        _telemetry_snapshots.push_back(cached);
        return cached._record;
    }

    bool MemoryDebugService::QueryTelemetrySnapshot(StringView snapshot_id, EngineTelemetrySnapshotRecord &out,
                                                      String &error_code, String &error_message) const
    {
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(_telemetry_snapshot_mutex);

        bool found_expired = false;
        f64 expired_ttl = 0.0;
        for (auto it = _telemetry_snapshots.begin(); it != _telemetry_snapshots.end(); ++it)
        {
            const f64 age = std::chrono::duration<f64>(now - it->_created_steady).count();
            if (it->_record._snapshot_id == snapshot_id)
            {
                if (age > it->_record._ttl_sec)
                {
                    found_expired = true;
                    expired_ttl = it->_record._ttl_sec;
                    _telemetry_snapshots.erase(it);
                    break;
                }
                out = it->_record;
                out._expires_in_sec = std::max(0.0, it->_record._ttl_sec - age);
                return true;
            }
        }

        _telemetry_snapshots.erase(
            std::remove_if(_telemetry_snapshots.begin(), _telemetry_snapshots.end(),
                           [&now](const CachedTelemetrySnapshot &entry)
                           {
                               const f64 age = std::chrono::duration<f64>(now - entry._created_steady).count();
                               return age > entry._record._ttl_sec;
                           }),
            _telemetry_snapshots.end());

        if (found_expired)
        {
            error_code = "snapshot_expired";
            error_message = std::format("telemetry snapshot '{}' expired after {:.1f}s", snapshot_id, expired_ttl);
        }
        else
        {
            error_code = "snapshot_not_found";
            error_message = std::format("telemetry snapshot '{}' was not found or was evicted from bounded cache", snapshot_id);
        }
        return false;
    }

    void MemoryDebugService::ClearTelemetrySnapshots() const
    {
        std::lock_guard lock(_telemetry_snapshot_mutex);
        _telemetry_snapshots.clear();
    }

    u32 MemoryDebugService::TelemetrySnapshotCacheCount() const
    {
        std::lock_guard lock(_telemetry_snapshot_mutex);
        return static_cast<u32>(_telemetry_snapshots.size());
    }

    void MemoryDebugService::Capture(f32 delta_time, bool force, bool capture_detailed)
    {
        if (_paused && !force)
            return;

        _time_since_refresh += delta_time;
        if (!force && _time_since_refresh < _refresh_interval_sec)
            return;

        const f64 sample_period = _time_since_refresh > 0.0f ? _time_since_refresh : _refresh_interval_sec;
        _time_since_refresh = 0.0f;
        _current_snapshot._time_sec = _time_sec;

        Allocator &allocator = Allocator::Get();
        allocator.CaptureGlobalSnapshot(_current_snapshot._global);

        if (capture_detailed)
        {
            allocator.CaptureBinSnapshots(_current_snapshot._bins);
            allocator.CaptureArenaSnapshots(_current_snapshot._arenas);
            if (_track_leaks)
                allocator.CaptureActiveAllocations(_current_snapshot._allocations);
            else
                _current_snapshot._allocations.clear();
            allocator.CaptureRecentEvents(_recent_events, 1000u);
        }
        else
        {
            _current_snapshot._bins.clear();
            _current_snapshot._arenas.clear();
            _current_snapshot._allocations.clear();
            _recent_events.clear();
        }

        const u64 total_alloc_count = _current_snapshot._global._total_allocation_count;
        const u64 total_free_count = _current_snapshot._global._total_free_count;
        MemoryTimelineSample sample;
        sample._time_sec = _time_sec;
        sample._requested_bytes = _current_snapshot._global._requested_bytes;
        sample._reserved_bytes = _current_snapshot._global._reserved_bytes;
        sample._active_allocations = _current_snapshot._global._active_allocation_count;
        sample._allocation_rate = sample_period > 0.0 ? static_cast<u64>((total_alloc_count - _last_total_alloc_count) / sample_period) : 0u;
        sample._free_rate = sample_period > 0.0 ? static_cast<u64>((total_free_count - _last_total_free_count) / sample_period) : 0u;
        PushTimelineSample(sample);
        _last_total_alloc_count = total_alloc_count;
        _last_total_free_count = total_free_count;
    }

    void MemoryDebugService::PushTimelineSample(const MemoryTimelineSample &sample)
    {
        if (_timeline.size() < kMemoryDebugTimelineCapacity)
        {
            _timeline.push_back(sample);
            return;
        }
        std::move(_timeline.begin() + 1, _timeline.end(), _timeline.begin());
        _timeline.back() = sample;
    }
}
