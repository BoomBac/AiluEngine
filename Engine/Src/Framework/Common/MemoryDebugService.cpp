#include "Render/GpuResourceRegistry.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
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
#include <chrono>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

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

    void MemoryDebugService::RefreshAllocatorSnapshot()
    {
        Capture(0.0f, true, true);
    }

    bool MemoryDebugService::CaptureAllocatorPage(u64 page_address, AllocatorPageSnapshot &out) const
    {
        return Allocator::Get().CapturePageSnapshot(page_address, out);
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
        marker._frame = frame != ~u64(0) ? frame : (Render::g_pGfxContext != nullptr ? Render::GraphicsContext::Get().GetFrameCount() : 0u);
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

    EngineMemoryStatsSnapshot MemoryDebugService::CaptureEngineStats(bool include_gpu, u32 cpu_asset_limit) const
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

        if (auto *resource_mgr = AssetSystem::TryGet())
        {
            resource_mgr->CaptureCpuAssetPayloadStats(snapshot._cpu_assets, cpu_asset_limit);
        }
        else
        {
            snapshot._cpu_assets._unavailable_reason = "ResourceMgr is not initialized";
        }

        snapshot._recent_markers = RecentMarkers(32u);
        return snapshot;
    }

    GpuOwnerAllocationSnapshot MemoryDebugService::AggregateGpuAllocations(const GpuMemorySnapshot &snapshot, u32 max_owners)
    {
        GpuOwnerAllocationSnapshot result;
        if (!snapshot._available || !snapshot._details_included)
        {
            result._coverage_note = "GPU physical owner data requires an available detailed allocator ledger";
            return result;
        }
        result._available = true;
        result._partial = snapshot._submission_failed;
        result._coverage_note = "Managed native AllocationId only; excludes unregistered external/staging/swapchain resources and shared pool pages. "
                                "Heap capacity, logical resource bytes and residency are independent domains. Conflicting identities are excluded; "
                                "missing resource identities are Partial.";
        if (snapshot._submission_failed)
            result._coverage_note += " Queue submission failure may prevent normal retirement/collection; ledger is partial.";
        struct UniqueAllocation
        {
            const GpuNativeAllocationInfo *_record = nullptr;
            bool _conflicting = false;
        };
        HashMap<u64, UniqueAllocation> unique_allocations;
        for (const auto &allocation : snapshot._allocations)
        {
            if (allocation._allocation_id == 0u)
            {
                result._partial = true;
                ++result._truncated_allocation_count;
                continue;
            }
            const auto [it, inserted] = unique_allocations.try_emplace(allocation._allocation_id, UniqueAllocation{&allocation});
            if (inserted)
            {
                if (!allocation._managed || (allocation._owner_object_id != kInvalidObjectId &&
                    allocation._resource_object_id == kInvalidObjectId))
                    result._partial = true;
                continue;
            }
            ++result._duplicate_allocation_count;
            auto &unique = it->second;
            const auto &first = *unique._record;
            if (!first._managed || !allocation._managed ||
                first._owner_object_id != allocation._owner_object_id || first._resource_object_id != allocation._resource_object_id ||
                first._allocation_size != allocation._allocation_size || first._placed != allocation._placed ||
                first._retiring != allocation._retiring || first._retire_fence != allocation._retire_fence ||
                first._heap_id != allocation._heap_id || first._heap_offset != allocation._heap_offset || first._alignment != allocation._alignment ||
                first._heap_capacity != allocation._heap_capacity || first._heap_class != allocation._heap_class ||
                first._fallback_reason != allocation._fallback_reason || first._activated != allocation._activated)
            {
                if (!unique._conflicting) ++result._conflicting_allocation_count;
                unique._conflicting = true;
                result._partial = true;
            }
        }
        result._source_allocation_count = static_cast<u64>(snapshot._allocations.size()) -
            std::min<u64>(result._duplicate_allocation_count, static_cast<u64>(snapshot._allocations.size()));
        HashMap<ObjectId, size_t> owner_indices;
        for (const auto &[id, unique] : unique_allocations)
        {
            if (unique._conflicting || !unique._record->_managed)
            {
                ++result._truncated_allocation_count;
                continue;
            }
            const auto &allocation = *unique._record;
            if (allocation._owner_object_id == kInvalidObjectId)
            {
                result._unowned_bytes += allocation._allocation_size;
                ++result._unowned_allocation_count;
                if (allocation._retiring) result._unowned_retiring_bytes += allocation._allocation_size;
                ++result._included_allocation_count;
                continue;
            }
            const auto [it, inserted] = owner_indices.try_emplace(allocation._owner_object_id, result._owners.size());
            if (inserted)
            {
                result._owners.emplace_back();
                result._owners.back()._owner_id = allocation._owner_object_id;
            }
            auto &owner = result._owners[it->second];
            (allocation._retiring ? owner._retiring_bytes : owner._live_bytes) += allocation._allocation_size;
            (allocation._placed ? owner._placed_bytes : owner._committed_bytes) += allocation._allocation_size;
            ++owner._allocation_count;
            if (allocation._retiring) ++owner._retiring_allocation_count;
            ++result._included_allocation_count;
        }
        std::sort(result._owners.begin(), result._owners.end(), [](const auto &a, const auto &b) { return a._owner_id < b._owner_id; });
        const u32 owner_limit = std::min<u32>(max_owners, kMemoryInventoryMaxExportLimit);
        if (result._owners.size() > owner_limit)
        {
            for (size_t i = owner_limit; i < result._owners.size(); ++i)
            {
                const u64 omitted = result._owners[i]._allocation_count;
                result._truncated_allocation_count += omitted;
                result._included_allocation_count -= omitted;
            }
            result._owners.resize(owner_limit);
            result._partial = true;
        }
        return result;
    }

    u64 MemoryDebugService::ProcessMemorySessionId() noexcept
    {
        static const u64 s_session_id = []
        {
            u64 value = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
            static const u8 s_session_marker = 0u;
#if defined(_WIN32)
            value ^= static_cast<u64>(::GetCurrentProcessId()) << 32u;
#endif
            value ^= static_cast<u64>(reinterpret_cast<std::uintptr_t>(&s_session_marker));
            return value == 0u ? 1u : value;
        }();
        return s_session_id;
    }

    ObjectMemoryCoverageSummary MemoryDebugService::BuildObjectMemoryRows(
        const CpuAssetPayloadStats &payload, const AllocatorOwnerCaptureSnapshot &cpu_owner_capture,
        const Vector<GpuResourceInventoryEntry> &gpu_resources, const GpuResourceInventorySummary &gpu_summary,
        const GpuOwnerAllocationSnapshot &gpu_physical, u32 max_objects, u64 session_id,
        Vector<ObjectMemorySnapshot> &out_objects)
    {
        ObjectMemoryCoverageSummary coverage;
        out_objects.clear();
        const u32 object_limit = std::min<u32>(max_objects, kMemoryInventoryMaxExportLimit);
        std::map<ObjectId, ObjectMemorySnapshot> joined;
        std::unordered_set<ObjectId> payload_ids;
        std::unordered_set<ObjectId> payload_conflicts;
        std::unordered_set<ObjectId> logical_conflicts;

        auto ensure_object = [&](ObjectId object_id) -> ObjectMemorySnapshot *
        {
            if (object_id == kInvalidObjectId) return nullptr;
            auto [it, inserted] = joined.try_emplace(object_id);
            if (inserted) it->second._object_id = object_id;
            return &it->second;
        };
        auto set_partial = [](MemoryDomainCoverage &domain, StringView note)
        {
            domain._status = EMemoryCoverageStatus::kPartial;
            if (!domain._note.empty()) domain._note += "; ";
            domain._note += note;
        };

        coverage._cpu_payload._source_count = payload._available ? payload._object_count : 0u;
        coverage._cpu_payload._included_count = payload._available && payload._objects_included ? payload._objects.size() : 0u;
        coverage._cpu_payload._truncated_count = payload._available && payload._objects_included && payload._object_count > payload._objects.size()
            ? payload._object_count - static_cast<u64>(payload._objects.size()) : 0u;
        if (!payload._available || !payload._objects_included)
        {
            coverage._cpu_payload._status = EMemoryCoverageStatus::kUnavailable;
            coverage._cpu_payload._note = !payload._available ? payload._unavailable_reason :
                "Payload object rows were not included in this capture";
        }
        else
        {
            coverage._cpu_payload._status = payload._objects_truncated || coverage._cpu_payload._truncated_count != 0u
                ? EMemoryCoverageStatus::kPartial : EMemoryCoverageStatus::kAvailable;
            coverage._cpu_payload._note = payload._coverage_note +
                " Object/control-block overhead and standard-library metadata allocations are not part of this payload value.";
        }
        if (payload._available && payload._objects_included)
        {
        for (const auto &source : payload._objects)
        {
            if (source._object_id == kInvalidObjectId) continue;
            auto *target = ensure_object(source._object_id);
            if (target == nullptr) continue;
            if (!payload_ids.emplace(source._object_id).second)
            {
                const auto existing_used = target->_cpu_payload_used_bytes;
                const auto existing_capacity = target->_cpu_payload_capacity_bytes;
                if (existing_used != source._payload_bytes || existing_capacity != source._capacity_bytes ||
                    target->_name != source._name || target->_type != source._type)
                {
                    payload_conflicts.emplace(source._object_id);
                    set_partial(coverage._cpu_payload, "conflicting duplicate ObjectId payload rows were excluded");
                }
                continue;
            }
            target->_cpu_payload_used_bytes = source._payload_bytes;
            target->_cpu_payload_capacity_bytes = source._capacity_bytes;
            if (!source._name.empty()) target->_name = source._name;
            if (!source._type.empty()) target->_type = source._type;
            target->_cpu_payload_coverage._status = source._payload_bytes.has_value() && source._capacity_bytes.has_value()
                ? EMemoryCoverageStatus::kAvailable : EMemoryCoverageStatus::kUnavailable;
            target->_cpu_payload_coverage._source_count = 1u;
            target->_cpu_payload_coverage._included_count = target->_cpu_payload_coverage._status == EMemoryCoverageStatus::kAvailable ? 1u : 0u;
            target->_cpu_payload_coverage._note = source._coverage_note.empty() ? source._unavailable_reason : source._coverage_note;
        }
        }
        if (!payload_conflicts.empty())
        {
            for (const ObjectId owner_id : payload_conflicts)
            {
                auto found = joined.find(owner_id);
                if (found == joined.end()) continue;
                found->second._cpu_payload_used_bytes.reset();
                found->second._cpu_payload_capacity_bytes.reset();
                set_partial(found->second._cpu_payload_coverage, "conflicting payload rows for this ObjectId");
                found->second._partial = true;
            }
        }

        coverage._cpu_allocation._source_count = cpu_owner_capture._available ? cpu_owner_capture._source_allocation_count : 0u;
        coverage._cpu_allocation._included_count = cpu_owner_capture._available ? cpu_owner_capture._included_allocation_count : 0u;
        coverage._cpu_allocation._truncated_count = cpu_owner_capture._available ? cpu_owner_capture._truncated_allocation_count : 0u;
        if (!cpu_owner_capture._available)
        {
            coverage._cpu_allocation._status = EMemoryCoverageStatus::kUnavailable;
            coverage._cpu_allocation._note = cpu_owner_capture._unavailable_reason;
        }
        else
        {
            coverage._unowned_cpu_requested_bytes = cpu_owner_capture._unowned_requested_bytes;
            coverage._unowned_cpu_allocator_charge_bytes = cpu_owner_capture._unowned_allocator_charge_bytes;
            coverage._unowned_cpu_allocation_count = cpu_owner_capture._unowned_allocation_count;
            coverage._cpu_allocation._status = cpu_owner_capture._truncated_allocation_count != 0u
                ? EMemoryCoverageStatus::kPartial : EMemoryCoverageStatus::kAvailable;
            coverage._cpu_allocation._note = cpu_owner_capture._truncated_allocation_count != 0u
                ? "Debug owner allocation capture reached its bounded owner limit" :
                  "Only active Owner-aware Allocator requests are included; std::allocator/CRT and unowned allocations are separate. "
                  "Object/control-block overhead is excluded; Debug STL proxy metadata may be included in Requested. Absence does not prove zero CPU memory.";
            if (coverage._cpu_allocation._status == EMemoryCoverageStatus::kPartial)
                coverage._cpu_allocation._note += std::format(" ({} active allocations omitted)", cpu_owner_capture._truncated_allocation_count);
        }
        std::map<ObjectId, size_t> cpu_tag_counts;
        if (cpu_owner_capture._available)
        {
        for (const auto &tag : cpu_owner_capture._rows)
        {
            if (tag._owner_id == kInvalidObjectId) continue;
            auto *target = ensure_object(tag._owner_id);
            if (target == nullptr) continue;
            target->_cpu_allocation_requested_bytes = target->_cpu_allocation_requested_bytes.value_or(0u) + tag._requested_bytes;
            target->_cpu_allocator_charge_bytes = target->_cpu_allocator_charge_bytes.value_or(0u) + tag._allocator_charge_bytes;
            target->_cpu_allocation_count = target->_cpu_allocation_count.value_or(0u) + tag._allocation_count;
            target->_cpu_tags.push_back(tag);
            ++cpu_tag_counts[tag._owner_id];
        }
        }
        for (auto &[owner_id, row] : joined)
        {
            if (cpu_tag_counts.contains(owner_id))
            {
                row._cpu_allocation_coverage._status = EMemoryCoverageStatus::kAvailable;
                row._cpu_allocation_coverage._source_count = row._cpu_allocation_count.value_or(0u);
                row._cpu_allocation_coverage._included_count = row._cpu_allocation_count.value_or(0u);
                row._cpu_allocation_coverage._note =
                    "Active Owner-aware Allocator allocations by OwnerId + Tag; excludes std::allocator/CRT, "
                    "Object/control-block overhead, and any unowned allocation. "
                    "Debug STL proxy metadata may be included in Requested.";
                if (cpu_owner_capture._truncated_allocation_count != 0u)
                {
                    row._cpu_allocation_coverage._status = EMemoryCoverageStatus::kPartial;
                    row._cpu_allocation_coverage._truncated_count = cpu_owner_capture._truncated_allocation_count;
                    row._cpu_allocation_coverage._note += "; bounded capture omitted active owner allocations elsewhere";
                }
            }
            else
            {
                row._cpu_allocation_coverage._status = cpu_owner_capture._available && cpu_owner_capture._truncated_allocation_count != 0u
                    ? EMemoryCoverageStatus::kPartial : EMemoryCoverageStatus::kUnavailable;
                row._cpu_allocation_coverage._note = !cpu_owner_capture._available
                    ? cpu_owner_capture._unavailable_reason
                    : (row._cpu_allocation_coverage._status == EMemoryCoverageStatus::kPartial
                        ? "Owner allocation data may have been omitted by capture limit" :
                          "No active Owner-aware allocation row; this does not imply zero CPU allocation");
            }
        }

        coverage._gpu_logical._source_count = gpu_summary._available
            ? gpu_summary._alive_count + gpu_summary._retiring_count + gpu_summary._pending_add_count : 0u;
        coverage._gpu_logical._included_count = 0u;
        coverage._gpu_logical._truncated_count = 0u;
        if (!gpu_summary._available)
        {
            coverage._gpu_logical._status = EMemoryCoverageStatus::kUnavailable;
            coverage._gpu_logical._note = gpu_summary._unavailable_reason.empty()
                ? "GPU logical inventory is unavailable" : gpu_summary._unavailable_reason;
        }
        else
        {
            coverage._gpu_logical._status = gpu_summary._truncated || gpu_summary._pending_add_count != 0u ||
                    coverage._gpu_logical._truncated_count != 0u
                ? EMemoryCoverageStatus::kPartial : EMemoryCoverageStatus::kAvailable;
            coverage._unowned_gpu_logical_bytes = 0u;
            coverage._unowned_gpu_resource_count = 0u;
            coverage._gpu_logical._note = gpu_summary._truncated || gpu_summary._pending_add_count != 0u
                ? "GPU logical inventory rows are truncated or pending publication" :
                  "Logical resource bytes are grouped by unique Resource ObjectId and Allocation OwnerId";
        }
        struct LogicalResourceRecord
        {
            const GpuResourceInventoryEntry *_entry = nullptr;
            bool _conflicting = false;
        };
        std::map<ObjectId, LogicalResourceRecord> logical_resources;
        u64 invalid_logical_resource_count = 0u;
        if (gpu_summary._available)
        {
        for (const auto &entry : gpu_resources)
        {
            if (entry._object_id == kInvalidObjectId)
            {
                ++invalid_logical_resource_count;
                set_partial(coverage._gpu_logical, "resource entry has no ObjectId and was excluded");
                continue;
            }
            const auto [it, inserted] = logical_resources.try_emplace(entry._object_id, LogicalResourceRecord{&entry});
            if (inserted) continue;
            const auto &first = *it->second._entry;
            if (first._allocation_owner_id != entry._allocation_owner_id || first._logical_bytes != entry._logical_bytes ||
                first._kind != entry._kind || first._name != entry._name || first._owner_tag != entry._owner_tag)
            {
                it->second._conflicting = true;
                if (first._allocation_owner_id != kInvalidObjectId) logical_conflicts.emplace(first._allocation_owner_id);
                if (entry._allocation_owner_id != kInvalidObjectId) logical_conflicts.emplace(entry._allocation_owner_id);
                set_partial(coverage._gpu_logical, "conflicting duplicate Resource ObjectId entries were excluded");
            }
        }
        }
        std::map<ObjectId, size_t> logical_counts;
        u64 included_logical_resource_count = 0u;
        for (const auto &[resource_id, unique] : logical_resources)
        {
            if (unique._conflicting) continue;
            const auto &entry = *unique._entry;
            ++included_logical_resource_count;
            if (entry._allocation_owner_id == kInvalidObjectId)
            {
                coverage._unowned_gpu_logical_bytes = coverage._unowned_gpu_logical_bytes.value_or(0u) + entry._logical_bytes;
                coverage._unowned_gpu_resource_count = coverage._unowned_gpu_resource_count.value_or(0u) + 1u;
                continue;
            }
            auto *target = ensure_object(entry._allocation_owner_id);
            if (target == nullptr) continue;
            target->_gpu_logical_bytes = target->_gpu_logical_bytes.value_or(0u) + entry._logical_bytes;
            target->_gpu_resource_count = target->_gpu_resource_count.value_or(0u) + 1u;
            ++logical_counts[entry._allocation_owner_id];
            if (entry._allocation_owner_id == resource_id)
            {
                if (target->_name.empty() && !entry._name.empty()) target->_name = entry._name;
                if ((target->_type.empty() || target->_type == "Object metadata unavailable") && !entry._owner_tag.empty())
                    target->_type = entry._owner_tag;
            }
        }
        if (gpu_summary._available)
        {
            const u64 omitted_inventory_rows = gpu_summary._total_count > gpu_resources.size()
                ? gpu_summary._total_count - static_cast<u64>(gpu_resources.size()) : 0u;
            coverage._gpu_logical._source_count = static_cast<u64>(logical_resources.size()) + invalid_logical_resource_count +
                omitted_inventory_rows;
            coverage._gpu_logical._included_count = included_logical_resource_count;
            coverage._gpu_logical._truncated_count = coverage._gpu_logical._source_count > included_logical_resource_count
                ? coverage._gpu_logical._source_count - included_logical_resource_count : 0u;
            if (coverage._gpu_logical._truncated_count != 0u || gpu_summary._truncated || gpu_summary._pending_add_count != 0u)
                coverage._gpu_logical._status = EMemoryCoverageStatus::kPartial;
        }
        for (auto &[owner_id, row] : joined)
        {
            if (logical_counts.contains(owner_id))
            {
                row._gpu_logical_coverage = coverage._gpu_logical;
                row._gpu_logical_coverage._source_count = logical_counts[owner_id];
                row._gpu_logical_coverage._included_count = logical_counts[owner_id];
            }
            else
            {
                row._gpu_logical_coverage._status = gpu_summary._available && coverage._gpu_logical._status != EMemoryCoverageStatus::kPartial
                    ? EMemoryCoverageStatus::kUnavailable : coverage._gpu_logical._status;
                row._gpu_logical_coverage._note = "No logical GPU resource row is known for this OwnerId";
            }
        }
        for (const ObjectId owner_id : logical_conflicts)
        {
            auto *row = ensure_object(owner_id);
            if (row == nullptr) continue;
            row->_gpu_logical_bytes.reset();
            row->_gpu_resource_count.reset();
            row->_gpu_logical_coverage._status = EMemoryCoverageStatus::kPartial;
            row->_gpu_logical_coverage._note = "Conflicting duplicate Resource ObjectId records affect this OwnerId";
            row->_partial = true;
        }

        coverage._gpu_physical._source_count = gpu_physical._available ? gpu_physical._source_allocation_count : 0u;
        coverage._gpu_physical._included_count = gpu_physical._available ? gpu_physical._included_allocation_count : 0u;
        coverage._gpu_physical._truncated_count = gpu_physical._available ? gpu_physical._truncated_allocation_count : 0u;
        if (!gpu_physical._available)
        {
            coverage._gpu_physical._status = EMemoryCoverageStatus::kUnavailable;
            coverage._gpu_physical._note = gpu_physical._coverage_note.empty()
                ? "Detailed GPU physical allocation ledger is unavailable" : gpu_physical._coverage_note;
        }
        else
        {
            coverage._unowned_gpu_physical_bytes = gpu_physical._unowned_bytes;
            coverage._unowned_gpu_retiring_bytes = gpu_physical._unowned_retiring_bytes;
            coverage._unowned_gpu_allocation_count = gpu_physical._unowned_allocation_count;
            coverage._gpu_physical._status = gpu_physical._partial ? EMemoryCoverageStatus::kPartial : EMemoryCoverageStatus::kAvailable;
            coverage._gpu_physical._note = gpu_physical._coverage_note;
        }
        if (gpu_physical._available)
        {
        for (const auto &physical : gpu_physical._owners)
        {
            if (physical._owner_id == kInvalidObjectId) continue;
            auto *target = ensure_object(physical._owner_id);
            if (target == nullptr) continue;
            target->_gpu_live_bytes = physical._live_bytes;
            target->_gpu_retiring_bytes = physical._retiring_bytes;
            target->_gpu_physical_bytes = physical._live_bytes + physical._retiring_bytes;
            target->_gpu_placed_bytes = physical._placed_bytes;
            target->_gpu_committed_bytes = physical._committed_bytes;
            target->_gpu_allocation_count = physical._allocation_count;
            target->_gpu_retiring_allocation_count = physical._retiring_allocation_count;
            target->_gpu_physical_coverage._status = coverage._gpu_physical._status;
            target->_gpu_physical_coverage._source_count = physical._allocation_count;
            target->_gpu_physical_coverage._included_count = physical._allocation_count;
            target->_gpu_physical_coverage._truncated_count = coverage._gpu_physical._status == EMemoryCoverageStatus::kPartial
                ? coverage._gpu_physical._truncated_count : 0u;
            target->_gpu_physical_coverage._note = coverage._gpu_physical._note;
        }
        }

        for (auto &[object_id, row] : joined)
        {
            (void)object_id;
            if (row._cpu_payload_coverage._note.empty())
                row._cpu_payload_coverage._note = coverage._cpu_payload._status == EMemoryCoverageStatus::kUnavailable
                    ? coverage._cpu_payload._note : "No CPU Payload provider row is known for this ObjectId";
            if (row._cpu_allocation_coverage._note.empty())
                row._cpu_allocation_coverage._note = "No active Owner-aware CPU allocation row; absence does not imply zero";
            if (row._gpu_logical_coverage._note.empty())
                row._gpu_logical_coverage._note = coverage._gpu_logical._status == EMemoryCoverageStatus::kUnavailable
                    ? coverage._gpu_logical._note : "No logical GPU resource row is known for this OwnerId";
            if (row._gpu_physical_coverage._note.empty())
                row._gpu_physical_coverage._note = coverage._gpu_physical._status == EMemoryCoverageStatus::kUnavailable
                    ? coverage._gpu_physical._note : "No managed physical GPU allocation row is known for this OwnerId";
            if (coverage._gpu_physical._status == EMemoryCoverageStatus::kPartial &&
                row._gpu_physical_coverage._status == EMemoryCoverageStatus::kUnavailable)
            {
                row._gpu_physical_coverage._status = EMemoryCoverageStatus::kPartial;
                row._gpu_physical_coverage._truncated_count = coverage._gpu_physical._truncated_count;
                row._gpu_physical_coverage._note =
                    "Owner physical allocation rows may have been omitted or conflicted in the bounded ledger summary";
            }
            auto propagate_partial = [&](MemoryDomainCoverage &row_domain, const MemoryDomainCoverage &source_domain)
            {
                if (source_domain._status == EMemoryCoverageStatus::kPartial)
                {
                    row_domain._status = EMemoryCoverageStatus::kPartial;
                    row_domain._truncated_count = std::max(row_domain._truncated_count, source_domain._truncated_count);
                    if (row_domain._note.find(source_domain._note) == String::npos)
                    {
                        if (!row_domain._note.empty()) row_domain._note += "; ";
                        row_domain._note += source_domain._note;
                    }
                }
            };
            propagate_partial(row._cpu_payload_coverage, coverage._cpu_payload);
            propagate_partial(row._cpu_allocation_coverage, coverage._cpu_allocation);
            propagate_partial(row._gpu_logical_coverage, coverage._gpu_logical);
            propagate_partial(row._gpu_physical_coverage, coverage._gpu_physical);
        }

        coverage._object_count = static_cast<u64>(joined.size());
        coverage._captured_object_count = std::min<u64>(coverage._object_count, object_limit);
        coverage._truncated_object_count = coverage._object_count - coverage._captured_object_count;
        out_objects.reserve(static_cast<size_t>(coverage._captured_object_count));
        for (auto &[object_id, row] : joined)
        {
            if (out_objects.size() >= object_limit) break;
            if (row._name.empty()) row._name = std::format("Owner<{}>", object_id);
            if (row._type.empty()) row._type = "Object metadata unavailable";
            row._partial = coverage._truncated_object_count != 0u ||
                row._cpu_payload_coverage._status == EMemoryCoverageStatus::kPartial ||
                row._cpu_allocation_coverage._status == EMemoryCoverageStatus::kPartial ||
                row._gpu_logical_coverage._status == EMemoryCoverageStatus::kPartial ||
                row._gpu_physical_coverage._status == EMemoryCoverageStatus::kPartial;
            out_objects.push_back(std::move(row));
        }
        coverage._available = coverage._cpu_payload._status != EMemoryCoverageStatus::kUnavailable ||
            coverage._cpu_allocation._status != EMemoryCoverageStatus::kUnavailable ||
            coverage._gpu_logical._status != EMemoryCoverageStatus::kUnavailable ||
            coverage._gpu_physical._status != EMemoryCoverageStatus::kUnavailable;
        coverage._partial = coverage._truncated_object_count != 0u ||
            coverage._cpu_payload._status == EMemoryCoverageStatus::kPartial ||
            coverage._cpu_allocation._status == EMemoryCoverageStatus::kPartial ||
            coverage._gpu_logical._status == EMemoryCoverageStatus::kPartial ||
            coverage._gpu_physical._status == EMemoryCoverageStatus::kPartial;
        coverage._coverage_note = session_id == 0u
            ? "Process session identity is unavailable; cross-snapshot ObjectId comparison is disabled. "
            : std::format("ObjectId is process-session scoped (session {}). ", session_id);
        coverage._coverage_note +=
            "Object count is the observed union of captured domain rows, not an estimate of owners omitted by a truncated source. "
            "CPU Payload and CPU Allocator are separate domains; GPU Logical and Managed GPU Physical are separate domains. "
            "Heap capacity, shared pages, external/staging/swapchain resources, Object overhead and shared_ptr control blocks "
            "are not per-object totals. Asset GUID cross-session identity is not implemented.";
        if (coverage._truncated_object_count != 0u)
        {
            coverage._partial = true;
            coverage._coverage_note += std::format(" {} object rows were omitted by the output limit.", coverage._truncated_object_count);
        }
        return coverage;
    }

    EngineMemoryInventorySnapshot MemoryDebugService::CaptureObjectMemoryInventory(u32 max_objects) const
    {
        const u32 object_limit = std::min<u32>(max_objects, kMemoryInventoryMaxExportLimit);
        EngineMemoryInventorySnapshot inventory;
        inventory._session_id = ProcessMemorySessionId();
        inventory._stats = CaptureEngineStats(false, object_limit);
        AllocatorOwnerCaptureSnapshot cpu_owner_capture;
        Allocator::Get().CaptureOwnerStats(cpu_owner_capture, object_limit);
        GpuResourceInventorySummary gpu_summary;
        gpu_summary._unavailable_reason = "GPU inventory was not sampled by CPU-only object capture";
        GpuOwnerAllocationSnapshot gpu_physical;
        gpu_physical._coverage_note = "GPU physical ledger was not sampled by CPU-only object capture";
        inventory._object_coverage = BuildObjectMemoryRows(inventory._stats._cpu_assets, cpu_owner_capture, {}, gpu_summary,
                                                            gpu_physical, object_limit, inventory._session_id, inventory._objects);
        return inventory;
    }

    EngineMemoryInventorySnapshot MemoryDebugService::CaptureEngineInventory(u32 max_entries, u32 offset, bool include_retiring,
                                                                              u32 cpu_asset_limit, bool include_objects,
                                                                              u32 object_limit) const
    {
        object_limit = std::min<u32>(object_limit, kMemoryInventoryMaxExportLimit);
        const u32 effective_cpu_limit = include_objects
            ? (cpu_asset_limit == 0u ? object_limit : std::min<u32>(cpu_asset_limit, kMemoryInventoryMaxExportLimit))
            : cpu_asset_limit;
        EngineMemoryInventorySnapshot inventory;
        inventory._session_id = ProcessMemorySessionId();
        inventory._stats = CaptureEngineStats(true, effective_cpu_limit);
        if (Render::g_pGfxContext == nullptr)
        {
            if (include_objects)
            {
                AllocatorOwnerCaptureSnapshot cpu_owner_capture;
                Allocator::Get().CaptureOwnerStats(cpu_owner_capture, object_limit);
                GpuResourceInventorySummary gpu_summary;
                gpu_summary._unavailable_reason = "GraphicsContext is not initialized";
                GpuOwnerAllocationSnapshot gpu_physical;
                gpu_physical._coverage_note = "GraphicsContext is not initialized";
                inventory._object_coverage = BuildObjectMemoryRows(inventory._stats._cpu_assets, cpu_owner_capture, {}, gpu_summary,
                                                                    gpu_physical, object_limit, inventory._session_id, inventory._objects);
            }
            return inventory;
        }

        auto &graphics = Render::GraphicsContext::Get();
        inventory._stats._gpu_memory = graphics.QueryGpuMemorySnapshot(true);
        auto &registry = Render::GpuResourceRegistry::Get();
        if (!include_objects)
        {
            registry.CaptureInventory(inventory._stats._gpu_summary, inventory._gpu_resources, max_entries, offset, include_retiring);
            return inventory;
        }

        GpuResourceInventorySummary object_gpu_summary;
        Vector<GpuResourceInventoryEntry> object_gpu_resources;
        if (object_limit != 0u)
            registry.CaptureInventory(object_gpu_summary, object_gpu_resources, object_limit, 0u, include_retiring);
        else
        {
            registry.CaptureQuickSummary(object_gpu_summary);
            object_gpu_summary._truncated = object_gpu_summary._total_count != 0u;
        }
        inventory._stats._gpu_summary = object_gpu_summary;

        const bool page_fits_joined = offset <= object_gpu_resources.size() &&
            (!object_gpu_summary._truncated || (max_entries != 0u &&
                static_cast<u64>(offset) + max_entries <= object_gpu_resources.size()));
        if ((max_entries == 0u && offset == 0u && !object_gpu_summary._truncated) ||
            (max_entries != 0u && page_fits_joined))
        {
            const size_t page_end = max_entries == 0u ? object_gpu_resources.size() :
                std::min<size_t>(object_gpu_resources.size(), static_cast<size_t>(offset) + max_entries);
            const auto begin = object_gpu_resources.begin() + std::min<size_t>(offset, object_gpu_resources.size());
            const auto end = object_gpu_resources.begin() + page_end;
            inventory._gpu_resources.assign(begin, end);
            inventory._stats._gpu_summary._returned_count = static_cast<u64>(inventory._gpu_resources.size());
            inventory._stats._gpu_summary._truncated = object_gpu_summary._truncated ||
                page_end < object_gpu_summary._alive_count + object_gpu_summary._retiring_count;
        }
        else
        {
            GpuResourceInventorySummary page_summary;
            registry.CaptureInventory(page_summary, inventory._gpu_resources, max_entries, offset, include_retiring);
            inventory._stats._gpu_summary = page_summary;
        }

        AllocatorOwnerCaptureSnapshot cpu_owner_capture;
        Allocator::Get().CaptureOwnerStats(cpu_owner_capture, object_limit);
        const auto gpu_physical = AggregateGpuAllocations(inventory._stats._gpu_memory, object_limit);
        inventory._object_coverage = BuildObjectMemoryRows(inventory._stats._cpu_assets, cpu_owner_capture, object_gpu_resources,
            object_gpu_summary, gpu_physical, object_limit, inventory._session_id, inventory._objects);
        return inventory;
    }

    EngineTelemetrySnapshotRecord MemoryDebugService::CreateTelemetrySnapshot(bool include_gpu, f64 ttl_sec) const
    {
        const f64 clamped_ttl = std::clamp(ttl_sec, 0.01, 3600.0);
        const u64 start_frame = Render::g_pGfxContext != nullptr ? Render::GraphicsContext::Get().GetFrameCount() : 0u;
        const f64 start_time = _time_sec;

        EngineMemoryInventorySnapshot inv;
        if (include_gpu)
        {
            inv = CaptureEngineInventory(kMemoryInventoryMaxExportLimit, 0u, true, kMemoryInventoryMaxExportLimit,
                                         true, kMemoryInventoryMaxExportLimit);
            // User snapshots keep bounded owner summaries, never the detailed live allocation or free-range tables.
            Vector<GpuNativeAllocationInfo>().swap(inv._stats._gpu_memory._allocations);
            Vector<GpuMemoryHeapInfo>().swap(inv._stats._gpu_memory._heaps);
            inv._stats._gpu_memory._details_included = false;
            inv._stats._gpu_memory._coverage_note += " User snapshot stores bounded ObjectId aggregates, not raw allocation/free-range rows.";
        }
        else
            inv = CaptureObjectMemoryInventory(kMemoryInventoryMaxExportLimit);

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
