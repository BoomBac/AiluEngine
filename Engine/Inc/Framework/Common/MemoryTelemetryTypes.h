#pragma once

#include "Framework/Common/MemoryTag.h"
#include "Framework/Common/MemoryDebugTypes.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include <optional>
#include <array>

namespace Ailu
{
    enum class EMemoryCoverageStatus : u8
    {
        kUnavailable,
        kAvailable,
        kPartial,
    };

    inline const char *MemoryCoverageStatusToCString(EMemoryCoverageStatus status)
    {
        switch (status)
        {
        case EMemoryCoverageStatus::kAvailable: return "available";
        case EMemoryCoverageStatus::kPartial: return "partial";
        default: return "unavailable";
        }
    }

    struct MemoryDomainCoverage
    {
        EMemoryCoverageStatus _status = EMemoryCoverageStatus::kUnavailable;
        u64 _source_count = 0u;
        u64 _included_count = 0u;
        u64 _truncated_count = 0u;
        String _note;
    };

    struct ObjectMemorySnapshot
    {
        ObjectId _object_id = kInvalidObjectId;
        String _name;
        String _type;
        std::optional<String> _asset_guid;
        std::optional<u64> _cpu_payload_used_bytes;
        std::optional<u64> _cpu_payload_capacity_bytes;
        std::optional<u64> _cpu_allocation_requested_bytes;
        std::optional<u64> _cpu_allocator_charge_bytes;
        std::optional<u64> _cpu_allocation_count;
        Vector<AllocatorOwnerTagStats> _cpu_tags;
        std::optional<u64> _gpu_logical_bytes;
        std::optional<u64> _gpu_resource_count;
        // Total managed physical allocation requirements; live + retiring, with retiring as a subset.
        std::optional<u64> _gpu_physical_bytes;
        std::optional<u64> _gpu_live_bytes;
        std::optional<u64> _gpu_retiring_bytes;
        std::optional<u64> _gpu_placed_bytes;
        std::optional<u64> _gpu_committed_bytes;
        std::optional<u64> _gpu_allocation_count;
        std::optional<u64> _gpu_retiring_allocation_count;
        MemoryDomainCoverage _cpu_payload_coverage;
        MemoryDomainCoverage _cpu_allocation_coverage;
        MemoryDomainCoverage _gpu_logical_coverage;
        MemoryDomainCoverage _gpu_physical_coverage;
        bool _partial = false;
    };

    struct ObjectMemoryCoverageSummary
    {
        bool _available = false;
        bool _partial = false;
        u64 _object_count = 0u;
        u64 _captured_object_count = 0u;
        u64 _truncated_object_count = 0u;
        MemoryDomainCoverage _cpu_payload;
        MemoryDomainCoverage _cpu_allocation;
        MemoryDomainCoverage _gpu_logical;
        MemoryDomainCoverage _gpu_physical;
        std::optional<u64> _unowned_cpu_requested_bytes;
        std::optional<u64> _unowned_cpu_allocator_charge_bytes;
        std::optional<u64> _unowned_cpu_allocation_count;
        std::optional<u64> _unowned_gpu_logical_bytes;
        std::optional<u64> _unowned_gpu_resource_count;
        std::optional<u64> _unowned_gpu_physical_bytes;
        std::optional<u64> _unowned_gpu_retiring_bytes;
        std::optional<u64> _unowned_gpu_allocation_count;
        String _coverage_note;
    };

    struct AllocatorTagTelemetryStats
    {
        u64 _active_requested_bytes = 0u;
        u64 _active_allocator_charge_bytes = 0u;
        u64 _active_allocation_count = 0u;
        u64 _total_allocation_count = 0u;
        u64 _total_free_count = 0u;
        u64 _peak_requested_bytes = 0u;
    };

    inline constexpr u32 kMemoryDebugSavedSnapshotCapacity = 32u;
    inline constexpr u32 kMemoryDebugLifecycleMarkerCapacity = 256u;
    inline constexpr u32 kMemoryInventoryDefaultLimit = 256u;
    inline constexpr u32 kMemoryInventoryMaxPageLimit = 1024u;
    inline constexpr u32 kMemoryInventoryMaxExportLimit = 8192u;
    inline constexpr u32 kMemoryTelemetrySnapshotCacheCapacity = 8u;
    inline constexpr f64 kMemoryTelemetrySnapshotDefaultTtlSec = 120.0;

    struct ProcessMemoryStats
    {
        std::optional<u64> _working_set_bytes;
        std::optional<u64> _private_usage_bytes;
        std::optional<u64> _peak_working_set_bytes;
        String _unavailable_reason;
    };

    struct AllocatorTelemetryStats
    {
        bool _available = false;
        bool _detailed_tracking_available = false;
        String _detailed_unavailable_reason;
        std::optional<u64> _requested_bytes;
        std::optional<u64> _reserved_bytes;
        std::optional<u64> _peak_requested_bytes;
        std::optional<u64> _peak_reserved_bytes;
        std::optional<u64> _active_allocation_count;
        std::optional<u64> _total_allocation_count;
        std::optional<u64> _total_free_count;
        std::optional<u64> _page_count;
        std::optional<u64> _cached_empty_page_count;
        std::optional<u64> _system_allocation_count;
        std::optional<u64> _system_reserved_bytes;
        std::array<AllocatorTagTelemetryStats, static_cast<size_t>(EMemoryTag::kCount)> _per_tag{};
        u64 _saved_snapshot_count = 0u;
        u64 _saved_snapshot_capacity = kMemoryDebugSavedSnapshotCapacity;
    };

    struct DxgiVideoMemoryStats
    {
        bool _available = false;
        String _unavailable_reason;
        String _adapter_name;
        u64 _adapter_luid_low = 0u;
        i32 _adapter_luid_high = 0;
        u32 _node_index = 0u;
        u64 _local_budget_bytes = 0u;
        u64 _local_current_usage_bytes = 0u;
        u64 _local_available_for_reservation_bytes = 0u;
        u64 _local_current_reservation_bytes = 0u;
        u64 _non_local_budget_bytes = 0u;
        u64 _non_local_current_usage_bytes = 0u;
        u64 _non_local_available_for_reservation_bytes = 0u;
        u64 _non_local_current_reservation_bytes = 0u;
    };

    enum class EMemoryPoolDomain : u8
    {
        kCpuFrameAllocator,
        kGpuUpload,
        kGpuReadback,
        kGpuTransientPool,
        kGpuRenderTargetPool,
        kGpuConstantPool,
        kGpuDescriptor,
        kGpuPhysicalHeap,
    };

    inline const char *MemoryPoolDomainToCString(EMemoryPoolDomain domain)
    {
        switch (domain)
        {
        case EMemoryPoolDomain::kCpuFrameAllocator: return "cpu_frame_allocator";
        case EMemoryPoolDomain::kGpuUpload: return "gpu_upload";
        case EMemoryPoolDomain::kGpuReadback: return "gpu_readback";
        case EMemoryPoolDomain::kGpuTransientPool: return "gpu_transient_pool";
        case EMemoryPoolDomain::kGpuRenderTargetPool: return "gpu_render_target_pool";
        case EMemoryPoolDomain::kGpuConstantPool: return "gpu_constant_pool";
        case EMemoryPoolDomain::kGpuDescriptor: return "gpu_descriptor";
        case EMemoryPoolDomain::kGpuPhysicalHeap: return "gpu_physical_heap";
        default: return "unknown";
        }
    }

    struct MemoryPoolStats
    {
        String _name;
        EMemoryPoolDomain _domain = EMemoryPoolDomain::kCpuFrameAllocator;
        u32 _slot_index = 0u;
        u64 _in_use_count = 0u;
        u64 _pending_fence_count = 0u;
        u64 _cached_count = 0u;
        u64 _total_count = 0u;
        u64 _used_bytes = 0u;
        u64 _capacity_bytes = 0u;
        u64 _retired_bytes = 0u;
        u64 _pending_fence_value = 0u;
        u64 _completed_fence_value = 0u;
        bool _fence_pending = false;
        // True when this entry represents a sub-view over a shared backing pool (never sum twice).
        bool _shares_backing = false;
        String _backing_group;
        String _notes;
    };

    struct CpuAssetPayloadObject
    {
        ObjectId _object_id = kInvalidObjectId;
        // Object::ID (or an explicit non-Object owner key), for locating captured values; never a cross-snapshot allocation identity.
        String _identity, _name, _type;
        std::optional<u64> _payload_bytes;
        std::optional<u64> _capacity_bytes;
        String _coverage_note;
        String _unavailable_reason;
    };

    struct CpuAssetPayloadTypeStats
    {
        String _type;
        u64 _object_count = 0u;
        u64 _measured_count = 0u;
        u64 _unavailable_count = 0u;
        u64 _used_bytes = 0u;
        u64 _capacity_bytes = 0u;
    };

    struct CpuAssetPayloadStats
    {
        bool _available = false;
        String _unavailable_reason;
        u64 _asset_count = 0u;
        u64 _sub_asset_count = 0u;
        u64 _runtime_cooked_payload_count = 0u;
        u64 _total_tracked_cpu_bytes = 0u;
        u64 _total_tracked_cpu_capacity_bytes = 0u;
        u64 _measured_object_count = 0u;
        u64 _unavailable_object_count = 0u;
        Vector<CpuAssetPayloadTypeStats> _types;
        String _coverage_note;
        Vector<CpuAssetPayloadObject> _objects;
        bool _objects_included = false;
        bool _objects_truncated = false;
        u64 _object_count = 0u;
    };

    enum class EGpuInventoryKind : u8
    {
        kUnknown,
        kBuffer,
        kTexture,
        kUploadBuffer,
        kShader,
        kAccelerationStructure,
    };

    inline const char *GpuInventoryKindToCString(EGpuInventoryKind kind)
    {
        switch (kind)
        {
        case EGpuInventoryKind::kBuffer: return "buffer";
        case EGpuInventoryKind::kTexture: return "texture";
        case EGpuInventoryKind::kUploadBuffer: return "upload_buffer";
        case EGpuInventoryKind::kShader: return "shader";
        case EGpuInventoryKind::kAccelerationStructure: return "acceleration_structure";
        default: return "unknown";
        }
    }

    enum class EGpuResourceLifecycleState : u8
    {
        kAlive,
        kPendingAdd,
        kRetiring,
    };

    inline const char *GpuResourceLifecycleStateToCString(EGpuResourceLifecycleState state)
    {
        switch (state)
        {
        case EGpuResourceLifecycleState::kAlive: return "alive";
        case EGpuResourceLifecycleState::kPendingAdd: return "pending_add";
        case EGpuResourceLifecycleState::kRetiring: return "retiring";
        default: return "unknown";
        }
    }

    enum class EGpuBackingOwnership : u8
    {
        kDedicated,
        kPlaced,
        kShared,
        kAliased,
        kExternal,
        kImported,
        kSwapChain,
        kNone,
    };

    inline const char *GpuBackingOwnershipToCString(EGpuBackingOwnership ownership)
    {
        switch (ownership)
        {
        case EGpuBackingOwnership::kDedicated: return "dedicated";
        case EGpuBackingOwnership::kPlaced: return "placed";
        case EGpuBackingOwnership::kShared: return "shared";
        case EGpuBackingOwnership::kAliased: return "aliased";
        case EGpuBackingOwnership::kExternal: return "external";
        case EGpuBackingOwnership::kImported: return "imported";
        case EGpuBackingOwnership::kSwapChain: return "swapchain";
        case EGpuBackingOwnership::kNone: return "none";
        default: return "unknown";
        }
    }

    // Physical allocator ledger; independent of logical wrappers and DXGI residency observations.
    struct GpuMemoryClassStats
    {
        u64 _heap_count = 0u, _empty_heap_count = 0u;
        u64 _reserved_bytes = 0u, _free_bytes = 0u;
        u64 _live_allocation_count = 0u, _live_bytes = 0u;
        u64 _retiring_allocation_count = 0u, _retiring_bytes = 0u;
        u64 _dedicated_allocation_count = 0u, _dedicated_bytes = 0u;
        u64 _largest_free_range = 0u, _free_range_count = 0u;
        // Included in live bytes/count: a range reserved by a creator before native publication.
        u64 _creating_bytes = 0u, _creating_allocation_count = 0u;
    };

    struct GpuNativeAllocationInfo
    {
        u64 _allocation_id = 0u, _heap_id = 0u, _heap_offset = 0u, _allocation_size = 0u, _heap_capacity = 0u;
        ObjectId _resource_object_id = kInvalidObjectId, _owner_object_id = kInvalidObjectId;
        u64 _alignment = 0u;
        bool _placed = false, _managed = false, _activated = false, _retiring = false;
        std::optional<u64> _retire_fence;
        String _heap_class, _fallback_reason;
    };

    struct GpuMemoryRangeInfo { u64 _offset = 0u, _size = 0u; };
    struct GpuMemoryHeapInfo
    {
        u64 _heap_id = 0u;
        String _heap_class;
        u64 _capacity = 0u, _live_bytes = 0u, _retiring_bytes = 0u, _free_bytes = 0u, _creating_bytes = 0u;
        u64 _largest_free_range = 0u, _free_range_count = 0u;
        std::optional<f64> _fragmentation;
        Vector<GpuMemoryRangeInfo> _free_ranges;
    };
    struct GpuMemoryFallbackStats { String _reason; u64 _count = 0u, _bytes = 0u; };
    struct GpuMemorySnapshot
    {
        bool _available = false, _details_included = false, _submission_failed = false;
        std::array<GpuMemoryClassStats, 3> _classes{}; // buffer, non-RTDS texture, RTDS
        Vector<GpuMemoryHeapInfo> _heaps;
        Vector<GpuNativeAllocationInfo> _allocations;
        Vector<GpuMemoryFallbackStats> _fallbacks; // cumulative successful dispatcher calls, not live bytes
        u64 _pending_event_count = 0u, _activation_barrier_count = 0u, _trimmed_heap_count = 0u;
        u64 _create_attempt_count = 0u, _create_success_count = 0u, _create_failure_count = 0u, _retirement_count = 0u;
        u64 _peak_reserved_bytes = 0u, _peak_allocated_bytes = 0u;
        String _coverage_note;
    };

    struct GpuResourceInventoryEntry
    {
        u32 _handle_index = 0u;
        u32 _handle_generation = 0u;
        ObjectId _object_id = kInvalidObjectId, _allocation_owner_id = kInvalidObjectId;
        u64 _native_resource_id = 0u;
        u64 _shared_backing_id = 0u;
        GpuNativeAllocationInfo _allocation;
        u64 _native_version = 0u;
        String _name;
        String _owner_tag;
        EGpuInventoryKind _kind = EGpuInventoryKind::kUnknown;
        EGpuResourceLifecycleState _state = EGpuResourceLifecycleState::kAlive;
        EGpuBackingOwnership _ownership = EGpuBackingOwnership::kDedicated;
        u64 _logical_bytes = 0u;
        std::optional<u64> _native_allocation_bytes;
        String _native_allocation_unavailable_reason;
        u64 _used_bytes = 0u;
        u64 _create_frame = 0u;
        u64 _last_used_frame = 0u;
        u64 _retire_fence = 0u;
        u64 _buffer_size = 0u;
        u32 _buffer_element_count = 0u;
        u32 _buffer_element_stride = 0u;
        u32 _width = 0u;
        u32 _height = 0u;
        u32 _depth = 0u;
        u16 _mip_levels = 0u;
        u16 _array_size = 0u;
        u16 _sample_count = 1u;
        String _dimension;
        String _format;
        String _usage_flags;
    };

    struct GpuResourceInventorySummary
    {
        bool _available = false;
        String _unavailable_reason;
        u64 _alive_count = 0u;
        u64 _retiring_count = 0u;
        u64 _pending_add_count = 0u;
        u64 _total_count = 0u;
        u64 _returned_count = 0u;
        u64 _total_logical_bytes = 0u;
        // Complete managed heap capacity/committed requirements plus inventory-observed unmanaged parents, each once.
        u64 _unique_native_backing_bytes = 0u;
        // Complete managed placed ranges, including held/live and retiring reservations.
        u64 _placed_allocation_bytes = 0u;
        bool _truncated = false;
    };

    struct MemoryLifecycleMarker
    {
        u64 _sequence = 0u;
        u64 _frame = 0u;
        f64 _time_sec = 0.0;
        String _category;
        String _detail;
    };

    struct EngineMemoryStatsSnapshot
    {
        u64 _frame = 0u;
        f64 _time_sec = 0.0;
        String _build_config;
        ProcessMemoryStats _process;
        AllocatorTelemetryStats _allocator;
        DxgiVideoMemoryStats _dxgi;
        GpuMemorySnapshot _gpu_memory;
        Vector<MemoryPoolStats> _pools;
        CpuAssetPayloadStats _cpu_assets;
        GpuResourceInventorySummary _gpu_summary;
        Vector<MemoryLifecycleMarker> _recent_markers;
    };

    struct EngineMemoryInventorySnapshot
    {
        EngineMemoryStatsSnapshot _stats;
        Vector<GpuResourceInventoryEntry> _gpu_resources;
        Vector<ObjectMemorySnapshot> _objects;
        ObjectMemoryCoverageSummary _object_coverage;
        u64 _session_id = 0u;
    };

    struct EngineTelemetrySnapshotRecord
    {
        String _snapshot_id;
        u64 _sequence = 0u;
        u64 _start_frame = 0u;
        u64 _end_frame = 0u;
        f64 _start_time_sec = 0.0;
        f64 _end_time_sec = 0.0;
        f64 _ttl_sec = kMemoryTelemetrySnapshotDefaultTtlSec;
        f64 _expires_in_sec = kMemoryTelemetrySnapshotDefaultTtlSec;
        bool _include_gpu = true;
        EngineMemoryInventorySnapshot _inventory;
    };
}// namespace Ailu
