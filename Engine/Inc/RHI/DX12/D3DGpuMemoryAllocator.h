#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include <array>
#include <atomic>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <memory>
#include <span>
#include <vector>
#include <wrl/client.h>

namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;

    enum class EGpuHeapClass : u8 { kBuffer, kTexture, kRTDS };
    enum class EGpuAllocationKind : u8 { kPlaced, kCommitted };
    enum class EGpuFallbackReason : u8
    {
        kNone,
        kLarge,
        kBudget,
        kUnsupported,
        kDisabled,
        kRTDS,
        kMSAA,
        kAccelerationStructure,
        kNonDefaultHeap,
        kUpload,
        kReadback,
        kExternal,
        kCount,
    };
    inline constexpr size_t kGpuFallbackReasonCount = static_cast<size_t>(EGpuFallbackReason::kCount);

    struct D3DGpuResourceRequest
    {
        D3D12_RESOURCE_DESC _desc{};
        EGpuHeapClass _heap_class = EGpuHeapClass::kBuffer;
        D3D12_RESOURCE_STATES _initial_state = D3D12_RESOURCE_STATE_COMMON;
        const D3D12_CLEAR_VALUE *_optimized_clear = nullptr;
        ObjectId _resource_object_id = kInvalidObjectId;
        ObjectId _owner_object_id = kInvalidObjectId;
    };

    struct GpuResourceIdentity
    {
        ObjectId _resource_object_id = kInvalidObjectId;
        ObjectId _owner_object_id = kInvalidObjectId;
    };

    struct GpuAllocationInfo
    {
        // Opaque process-wide monotonic identity; never reused across allocator shutdown/reinit within this process.
        u64 _allocation_id = 0u;
        u64 _heap_id = 0u;
        u64 _offset = 0u;
        u64 _size = 0u;
        u64 _alignment = 0u;
        u64 _heap_capacity = 0u;
        ObjectId _resource_object_id = kInvalidObjectId;
        ObjectId _owner_object_id = kInvalidObjectId;
        EGpuHeapClass _heap_class = EGpuHeapClass::kBuffer;
        bool _managed = false;
        EGpuAllocationKind _kind = EGpuAllocationKind::kCommitted;
        EGpuFallbackReason _fallback_reason = EGpuFallbackReason::kNone;
        bool _activated = false;
    };

    struct GpuActivationUse
    {
        u32 _list_index = 0u;
        ID3D12Resource *_resource = nullptr;
    };

    struct GpuActivationEntry
    {
        GpuAllocationInfo _allocation;
        u32 _list_index = 0u;
        ID3D12Resource *_resource = nullptr;
    };

    class GpuActivationPlan final
    {
    public:
        GpuActivationPlan() = default;
        GpuActivationPlan(const GpuActivationPlan &) = delete;
        GpuActivationPlan &operator=(const GpuActivationPlan &) = delete;
        GpuActivationPlan(GpuActivationPlan &&) noexcept = default;
        GpuActivationPlan &operator=(GpuActivationPlan &&) noexcept = default;
        std::span<const GpuActivationEntry> Entries() const noexcept { return _entries; }

    private:
        friend class D3DGpuMemoryAllocator;
        std::vector<GpuActivationEntry> _entries;
        u64 _owner_cookie = 0u;
        bool _committed = false;
    };

    struct D3DGpuResourceResult
    {
        const char *_error = nullptr;
        HRESULT _native_result = S_OK;
        ComPtr<ID3D12Resource> _resource;
        GpuAllocationInfo _allocation;
        explicit operator bool() const { return _error == nullptr && SUCCEEDED(_native_result) && _resource != nullptr; }
    };

    struct D3DGpuMemoryAllocatorConfig
    {
        u64 _heap_size = 64ull * 1024ull * 1024ull;
        u64 _large_resource_threshold = 32ull * 1024ull * 1024ull;
        u32 _cached_empty_blocks_per_class = 1u;
        bool _enabled = true;
    };

    using D3DGpuMemoryClassStats = GpuMemoryClassStats;

    struct D3DGpuMemoryAllocatorStats
    {
        std::array<D3DGpuMemoryClassStats, 3> _classes{};
        u64 _pending_event_count = 0u;
        bool _budget_available = false;
        u64 _local_budget_bytes = 0u;
        u64 _local_current_usage_bytes = 0u;
        u64 _local_available_bytes = 0u;
        bool _submission_failed = false;
        u64 _activation_commit_count = 0u;
        u64 _activation_barrier_count = 0u;
        std::array<u64, kGpuFallbackReasonCount> _fallback_allocation_counts{};
        std::array<u64, kGpuFallbackReasonCount> _fallback_bytes{};
    };

#if defined(_DEBUG)
    enum class EGpuAllocatorFailurePoint : u8 { kNone, kCreateHeap, kCreatePlacedResource, kRegisterNotifier, kMetadata, kCollectFree };
#endif

    // Device-scoped physical heap allocator. The owner stops creation callers before shutdown and keeps it alive until resource retirement is collected.
    // After failure, ShutdownAfterQueueStopped requires a quiescent/removed queue and released native refs; it releases backing on the owner thread.
    class AILU_API D3DGpuMemoryAllocator final
    {
    public:
        D3DGpuMemoryAllocator(ID3D12Device *device, D3DGpuMemoryAllocatorConfig config = {});
        D3DGpuMemoryAllocator(const D3DGpuMemoryAllocator &) = delete;
        D3DGpuMemoryAllocator &operator=(const D3DGpuMemoryAllocator &) = delete;
        D3DGpuMemoryAllocator(D3DGpuMemoryAllocator &&) = delete;
        D3DGpuMemoryAllocator &operator=(D3DGpuMemoryAllocator &&) = delete;
        ~D3DGpuMemoryAllocator();

        // DXGI budget is a growth hint only; native CreateCommittedResource reports actual allocation/OOM validity.
        D3DGpuResourceResult CreateResource(const D3DGpuResourceRequest &request, const DxgiVideoMemoryStats *budget = nullptr);
        // Registers a caller-created committed native in the ledger with a destruction notifier; does not own the native.
        HRESULT TagCommittedResource(ID3D12Resource *resource, EGpuFallbackReason reason, u64 allocation_size = 0u, u64 alignment = 0u);
        HRESULT TagCommittedResource(ID3D12Resource *resource, EGpuFallbackReason reason, GpuResourceIdentity identity,
                                     u64 allocation_size = 0u, u64 alignment = 0u);
        // Uses private native identity and then one record lookup; returns false for foreign, untagged or retired resources.
        bool TryGetAllocationInfo(ID3D12Resource *resource, GpuAllocationInfo &out) const;
        // Uses are ordered by native-list submission order. Prepare/commit are serialized with queue submission.
        // Caller retains resources through plan commit/discard; only touched, unactivated placed natives are returned.
        void PrepareActivationPlan(std::span<const GpuActivationUse> uses, GpuActivationPlan &out) const;
        // Lock-free fast path for callers that can skip native-use collection when no placed resources remain pending.
        bool HasPendingActivations() const noexcept;
        // Call exactly once after successful queue Signal; this method allocates nothing and cannot throw.
        void CommitActivationPlan(GpuActivationPlan &plan) noexcept;
        void Collect(u64 completed_fence, u64 submitted_fence);
        void MarkSubmissionFailed() noexcept;
        void ShutdownAfterQueueStopped();
        u32 Trim(bool trim_all = false);
        GpuMemorySnapshot CaptureSnapshot(bool include_details = false) const;
        D3DGpuMemoryAllocatorStats GetStats(const DxgiVideoMemoryStats *budget = nullptr) const;
#if defined(_DEBUG)
        void SetFailureInjection(EGpuAllocatorFailurePoint point) noexcept;
#endif

    private:
        struct State;
        ID3D12Device *_device = nullptr;
        D3DGpuMemoryAllocatorConfig _config;
        std::shared_ptr<State> _state;
#if defined(_DEBUG)
        std::atomic<EGpuAllocatorFailurePoint> _failure_point{EGpuAllocatorFailurePoint::kNone};
#endif
    };
}
