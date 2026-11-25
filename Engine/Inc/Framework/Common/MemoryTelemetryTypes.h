#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include <optional>

namespace Ailu
{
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

    struct CpuAssetPayloadStats
    {
        bool _available = false;
        String _unavailable_reason;
        u64 _asset_count = 0u;
        u64 _sub_asset_count = 0u;
        u64 _mesh_count = 0u;
        u64 _mesh_cpu_bytes = 0u;
        u64 _mesh_cpu_capacity_bytes = 0u;
        u64 _texture_count = 0u;
        u64 _texture_cpu_bytes = 0u;
        u64 _shader_count = 0u;
        u64 _material_count = 0u;
        u64 _runtime_cooked_payload_count = 0u;
        u64 _total_tracked_cpu_bytes = 0u;
        u64 _total_tracked_cpu_capacity_bytes = 0u;
        String _coverage_note;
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

    struct GpuResourceInventoryEntry
    {
        u32 _handle_index = 0u;
        u32 _handle_generation = 0u;
        u64 _native_resource_id = 0u;
        u64 _shared_backing_id = 0u;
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
        u64 _unique_native_backing_bytes = 0u;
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
        Vector<MemoryPoolStats> _pools;
        CpuAssetPayloadStats _cpu_assets;
        GpuResourceInventorySummary _gpu_summary;
        Vector<MemoryLifecycleMarker> _recent_markers;
    };

    struct EngineMemoryInventorySnapshot
    {
        EngineMemoryStatsSnapshot _stats;
        Vector<GpuResourceInventoryEntry> _gpu_resources;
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
