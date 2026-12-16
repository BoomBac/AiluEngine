#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "Framework/Common/FreeRangeAllocator.h"
#include <d3dcommon.h>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <exception>
#include <limits>
#include <mutex>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Ailu::RHI::DX12
{
    namespace
    {
        constexpr u64 kDefaultHeapAlignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        constexpr u64 kInvalidFence = std::numeric_limits<u64>::max();
        inline constexpr GUID kGpuAllocationPrivateDataGuid{0xC5E55E0D, 0x56B3, 0x47E6, {0x95, 0x92, 0x79, 0xAD, 0x15, 0x34, 0x52, 0xC1}};

        struct NativeAllocationTag
        {
            u64 _owner_cookie = 0u;
            u64 _allocation_id = 0u;
            u64 _heap_id = 0u;
            u64 _offset = 0u;
            u64 _size = 0u;
            u64 _alignment = 0u;
            u64 _heap_capacity = 0u;
            ObjectId _resource_object_id = kInvalidObjectId;
            ObjectId _owner_object_id = kInvalidObjectId;
            u32 _heap_class = 0u;
            u64 _native_address = 0u;
            u32 _kind = static_cast<u32>(EGpuAllocationKind::kCommitted);
            u32 _fallback_reason = static_cast<u32>(EGpuFallbackReason::kNone);
            u32 _managed = 0u;
            u32 _reserved = 0u;
        };

        const char *HeapClassName(EGpuHeapClass value)
        {
            switch (value) { case EGpuHeapClass::kBuffer: return "buffer"; case EGpuHeapClass::kTexture: return "texture"; default: return "rtds"; }
        }
        const char *FallbackName(EGpuFallbackReason value)
        {
            static constexpr const char *kNames[] = {"none", "large", "budget", "unsupported", "disabled", "rtds", "msaa",
                "acceleration_structure", "non_default_heap", "upload", "readback", "external"};
            return static_cast<size_t>(value) < kGpuFallbackReasonCount ? kNames[static_cast<size_t>(value)] : "unknown";
        }
        std::atomic<u64> s_next_allocator_cookie{1u};
        std::atomic<u64> s_next_gpu_allocation_id{1u};

        bool TryGetNextGpuAllocationId(u64 &out_id) noexcept
        {
            u64 id = s_next_gpu_allocation_id.load(std::memory_order_relaxed);
            while (id != 0u && id != kInvalidFence)
            {
                if (s_next_gpu_allocation_id.compare_exchange_weak(id, id + 1u, std::memory_order_relaxed))
                {
                    out_id = id;
                    return true;
                }
            }
            out_id = 0u;
            return false;
        }

        u64 NextAllocatorCookie()
        {
            u64 cookie = s_next_allocator_cookie.load(std::memory_order_relaxed);
            while (cookie != 0u && cookie != kInvalidFence)
            {
                if (s_next_allocator_cookie.compare_exchange_weak(cookie, cookie + 1u, std::memory_order_relaxed)) return cookie;
            }
            throw std::overflow_error("GPU allocator cookie space is exhausted");
        }

        struct NativeAllocationRequirements
        {
            u64 _size = 0u;
            u64 _alignment = 0u;
        };

        bool TryGetHeapClass(const D3D12_RESOURCE_DESC &desc, EGpuHeapClass &heap_class)
        {
            if (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
            {
                heap_class = EGpuHeapClass::kBuffer;
                return true;
            }
            if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE1D && desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
                desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D)
                return false;
            heap_class = (desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0
                ? EGpuHeapClass::kRTDS : EGpuHeapClass::kTexture;
            return true;
        }

        D3D12_HEAP_FLAGS GetHeapFlags(EGpuHeapClass heap_class)
        {
            switch (heap_class)
            {
            case EGpuHeapClass::kBuffer: return D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
            case EGpuHeapClass::kTexture: return D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
            case EGpuHeapClass::kRTDS: return D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES;
            default: return D3D12_HEAP_FLAG_NONE;
            }
        }

        bool TryGetRequirements(ID3D12Device *device, const D3D12_RESOURCE_DESC &desc, NativeAllocationRequirements &out)
        {
            const auto info = device->GetResourceAllocationInfo(0u, 1u, &desc);
            if (info.SizeInBytes == 0u || info.SizeInBytes == kInvalidFence || info.Alignment == 0u || info.Alignment == kInvalidFence ||
                !std::has_single_bit(info.Alignment))
                return false;
            out._size = info.SizeInBytes;
            out._alignment = info.Alignment;
            return true;
        }
    }

    struct D3DGpuMemoryAllocator::State
    {
        struct RetireEvent;
        struct Inbox
        {
            std::mutex _mutex;
            RetireEvent *_events = nullptr;
            ~Inbox();
        };

        struct HeapBlock
        {
            HeapBlock(u64 id, EGpuHeapClass heap_class, u64 size) : _id(id), _class(heap_class), _capacity(size), _ranges(size) {}
            u64 _id;
            EGpuHeapClass _class;
            u64 _capacity;
            ComPtr<ID3D12Heap> _heap;
            FreeRangeAllocator _ranges;
        };

        struct AllocationRecord
        {
            u64 _id = 0u;
            ID3D12Resource *_native_identity = nullptr;
            u64 _heap_id = 0u;
            u64 _offset = 0u;
            u64 _size = 0u;
            u64 _alignment = 0u;
            ObjectId _resource_object_id = kInvalidObjectId;
            ObjectId _owner_object_id = kInvalidObjectId;
            EGpuHeapClass _class = EGpuHeapClass::kBuffer;
            EGpuAllocationKind _kind = EGpuAllocationKind::kCommitted;
            EGpuFallbackReason _fallback_reason = EGpuFallbackReason::kNone;
            bool _published = false;
            bool _retiring = false;
            bool _activated = false;
        };

        struct RetireEvent
        {
            u64 _allocation_id = 0u;
            u64 _safe_fence = kInvalidFence;
            RetireEvent *_next = nullptr;
            std::shared_ptr<Inbox> _inbox;
        };

        static void CALLBACK OnNativeDestroyed(void *data) noexcept
        {
            auto *event = static_cast<RetireEvent *>(data);
            auto inbox = std::move(event->_inbox);
            try
            {
                std::lock_guard lock(inbox->_mutex);
                event->_next = inbox->_events;
                inbox->_events = event;
            }
            catch (...)
            {
                // Keep the inbox alive and the allocation range reserved if publication fails.
                event->_inbox = std::move(inbox);
            }
        }

        std::mutex _mutex;
        std::vector<std::unique_ptr<HeapBlock>> _blocks;
        std::unordered_map<u64, AllocationRecord> _allocations;
        std::shared_ptr<Inbox> _inbox = std::make_shared<Inbox>();
        u64 _owner_cookie = 0u;
        std::atomic<u64> _create_attempt_count{0u}, _create_success_count{0u}, _create_failure_count{0u};
        u64 _retirement_count = 0u, _trimmed_heap_count = 0u;
        u64 _reserved_bytes = 0u, _allocated_bytes = 0u, _peak_reserved_bytes = 0u, _peak_allocated_bytes = 0u;
        void ReserveBytes(u64 size) noexcept { _allocated_bytes += size; _peak_allocated_bytes = std::max(_peak_allocated_bytes, _allocated_bytes); }
        u64 _activation_commit_count = 0u;
        u64 _activation_barrier_count = 0u;
        std::array<u64, kGpuFallbackReasonCount> _fallback_allocation_counts{};
        std::array<u64, kGpuFallbackReasonCount> _fallback_bytes{};
        std::atomic<u64> _pending_activation_count{0u};
        std::atomic<bool> _submission_failed{false};
        std::atomic<bool> _shutdown{false};
        explicit State(u64 owner_cookie) : _owner_cookie(owner_cookie) {}

        void AddPendingActivation() noexcept
        {
            if (_pending_activation_count.fetch_add(1u, std::memory_order_acq_rel) == kInvalidFence) std::terminate();
        }

        void RemovePendingActivation() noexcept
        {
            if (_pending_activation_count.fetch_sub(1u, std::memory_order_acq_rel) == 0u) std::terminate();
        }

        ~State()
        {
            if (!_allocations.empty() || _pending_activation_count.load(std::memory_order_acquire) != 0u) std::terminate();
        }
    };

    D3DGpuMemoryAllocator::State::Inbox::~Inbox()
    {
        while (_events != nullptr)
        {
            auto *event = _events;
            _events = event->_next;
            delete event;
        }
    }

    D3DGpuMemoryAllocator::D3DGpuMemoryAllocator(ID3D12Device *device, D3DGpuMemoryAllocatorConfig config)
        : _device(device), _config(config), _state(std::make_shared<State>(NextAllocatorCookie()))
    {
        if (_device == nullptr) throw std::invalid_argument("GPU memory allocator requires a DX12 device");
        if (_config._heap_size < kDefaultHeapAlignment || _config._large_resource_threshold == 0u ||
            _config._large_resource_threshold > _config._heap_size)
            throw std::invalid_argument("GPU memory allocator heap configuration is invalid");
        const u64 remainder = _config._heap_size % kDefaultHeapAlignment;
        if (remainder != 0u)
        {
            const u64 padding = kDefaultHeapAlignment - remainder;
            if (_config._heap_size > kInvalidFence - padding) throw std::invalid_argument("GPU heap size overflows alignment");
            _config._heap_size += padding;
        }
    }

    D3DGpuMemoryAllocator::~D3DGpuMemoryAllocator() = default;

    void D3DGpuMemoryAllocator::MarkSubmissionFailed() noexcept
    {
        _state->_submission_failed.store(true, std::memory_order_release);
    }

    void D3DGpuMemoryAllocator::ShutdownAfterQueueStopped()
    {
        std::vector<std::unique_ptr<State::HeapBlock>> released_blocks;
        {
            std::lock_guard inbox_lock(_state->_inbox->_mutex);
            std::lock_guard state_lock(_state->_mutex);
            for (const auto &[allocation_id, allocation] : _state->_allocations)
            {
                (void)allocation;
                auto *event = _state->_inbox->_events;
                while (event != nullptr && event->_allocation_id != allocation_id) event = event->_next;
                if (event == nullptr) throw std::logic_error("Cannot shut down GPU allocator while native resources remain alive");
            }
            _state->_allocations.clear();
            _state->_pending_activation_count.store(0u, std::memory_order_release);
            while (_state->_inbox->_events != nullptr)
            {
                auto *event = _state->_inbox->_events;
                _state->_inbox->_events = event->_next;
                delete event;
            }
            _state->_shutdown.store(true, std::memory_order_release);
            released_blocks.swap(_state->_blocks);
        }
        released_blocks.clear();
    }

#if defined(_DEBUG)
    void D3DGpuMemoryAllocator::SetFailureInjection(EGpuAllocatorFailurePoint point) noexcept
    {
        _failure_point.store(point, std::memory_order_release);
    }
#endif

    D3DGpuResourceResult D3DGpuMemoryAllocator::CreateResource(const D3DGpuResourceRequest &request,
                                                               const DxgiVideoMemoryStats *budget)
    {
        _state->_create_attempt_count.fetch_add(1u, std::memory_order_relaxed);
        bool succeeded = false;
        struct AttemptGuard
        {
            State &_state;
            bool &_succeeded;
            ~AttemptGuard() { (_succeeded ? _state._create_success_count : _state._create_failure_count).fetch_add(1u, std::memory_order_relaxed); }
        } attempt_guard{*_state, succeeded};
        D3DGpuResourceResult result;
        if (_state->_shutdown.load(std::memory_order_acquire)) return {"GPU allocator has been shut down", E_FAIL};
        if (_state->_submission_failed.load(std::memory_order_acquire))
            return {"GPU allocator stopped after a queue submission failure", E_FAIL};
        if (_device == nullptr) return {"GPU resource creation requires a device", E_INVALIDARG};
        EGpuHeapClass actual_class{};
        if (!TryGetHeapClass(request._desc, actual_class) || actual_class != request._heap_class)
            return {"GPU resource description does not match its heap class", E_INVALIDARG};

        NativeAllocationRequirements requirements;
        if (!TryGetRequirements(_device, request._desc, requirements))
            return {"DX12 resource allocation requirements are invalid or unsupported", E_INVALIDARG};

        const bool multisampled = request._desc.SampleDesc.Count > 1u;
        EGpuFallbackReason fallback_reason = EGpuFallbackReason::kNone;
        bool use_committed = false;
        if (!_config._enabled)
        {
            use_committed = true;
            fallback_reason = EGpuFallbackReason::kDisabled;
        }
        else if (multisampled)
        {
            use_committed = true;
            fallback_reason = EGpuFallbackReason::kMSAA;
        }
        else if (requirements._size >= _config._large_resource_threshold || requirements._size > _config._heap_size / 2u)
        {
            use_committed = true;
            fallback_reason = EGpuFallbackReason::kLarge;
        }

#if defined(_DEBUG)
        const auto consume_failure = [this](EGpuAllocatorFailurePoint point)
        {
            auto expected = point;
            return _failure_point.compare_exchange_strong(expected, EGpuAllocatorFailurePoint::kNone, std::memory_order_acq_rel);
        };
#else
        const auto consume_failure = [](int) { return false; };
#endif

        State::HeapBlock *reserved_block = nullptr;
        ComPtr<ID3D12Heap> reserved_heap;
        AllocationRange reserved_range;
        auto rollback_range = [&]
        {
            if (reserved_block == nullptr) return;
            {
                std::lock_guard lock(_state->_mutex);
                try
                {
                    if (!reserved_block->_ranges.Free(reserved_range._offset, reserved_range._size))
                        _state->_submission_failed.store(true, std::memory_order_release);
                    else _state->_allocated_bytes -= reserved_range._size;
                }
                catch (...)
                {
                    _state->_submission_failed.store(true, std::memory_order_release);
                }
            }
            reserved_block = nullptr;
            reserved_heap.Reset();
            Trim(false);
        };

        if (!use_committed)
        {
            try
            {
                std::lock_guard lock(_state->_mutex);
                for (const auto &block : _state->_blocks)
                {
                    if (block->_class != request._heap_class || !block->_ranges.CanAllocate(requirements._size, requirements._alignment)) continue;
                    if (!block->_ranges.Allocate(requirements._size, requirements._alignment, reserved_range)) continue;
                    reserved_block = block.get();
                    reserved_heap = block->_heap;
                    _state->ReserveBytes(reserved_range._size);
                    break;
                }
            }
            catch (const std::exception &)
            {
                return {"GPU heap range reservation failed", E_OUTOFMEMORY};
            }

            if (reserved_block == nullptr)
            {
                if (budget != nullptr && budget->_available)
                {
                    const u64 budget_remaining = budget->_local_current_usage_bytes >= budget->_local_budget_bytes
                        ? 0u : budget->_local_budget_bytes - budget->_local_current_usage_bytes;
                    if (budget_remaining < _config._heap_size)
                    {
                        Trim(true);
                        use_committed = true;
                        fallback_reason = EGpuFallbackReason::kBudget;
                    }
                }
            }

            if (reserved_block == nullptr && !use_committed)
            {
                D3D12_HEAP_DESC heap_desc{};
                heap_desc.SizeInBytes = _config._heap_size;
                heap_desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
                heap_desc.Properties.CreationNodeMask = 1u;
                heap_desc.Properties.VisibleNodeMask = 1u;
                heap_desc.Alignment = 0u;
                heap_desc.Flags = GetHeapFlags(request._heap_class);
                ComPtr<ID3D12Heap> heap;
                HRESULT native_result = E_FAIL;
#if defined(_DEBUG)
                if (!consume_failure(EGpuAllocatorFailurePoint::kCreateHeap))
#endif
                    native_result = _device->CreateHeap(&heap_desc, IID_PPV_ARGS(heap.GetAddressOf()));
                if (FAILED(native_result)) return {"DX12 compatible heap creation failed", native_result};

                u64 block_id = 0u;
                if (!TryGetNextGpuAllocationId(block_id)) return {"GPU allocation identity space is exhausted", E_FAIL};
                std::unique_ptr<State::HeapBlock> block;
                try
                {
                    std::lock_guard lock(_state->_mutex);
                    block = std::make_unique<State::HeapBlock>(block_id, request._heap_class, _config._heap_size);
                    block->_heap = std::move(heap);
                    if (!block->_ranges.Allocate(requirements._size, requirements._alignment, reserved_range))
                        return {"New GPU heap cannot satisfy resource alignment", E_INVALIDARG};
                    if (reserved_range._offset % requirements._alignment != 0u || reserved_range._offset > block->_capacity ||
                        reserved_range._size > block->_capacity - reserved_range._offset)
                        return {"New GPU heap returned an invalid resource range", E_INVALIDARG};
                    reserved_block = block.get();
                    reserved_heap = block->_heap;
                    _state->_blocks.emplace_back(std::move(block));
                    _state->_reserved_bytes += _config._heap_size;
                    _state->_peak_reserved_bytes = std::max(_state->_peak_reserved_bytes, _state->_reserved_bytes);
                    _state->ReserveBytes(reserved_range._size);
                }
                catch (const std::exception &)
                {
                    return {"GPU heap metadata allocation failed", E_OUTOFMEMORY};
                }
            }
        }

        ComPtr<ID3D12Resource> native_resource;
        HRESULT native_result = E_FAIL;
        u64 allocation_id = 0u;
        u64 heap_id = 0u;
        u64 offset = 0u;
        EGpuAllocationKind allocation_kind = EGpuAllocationKind::kCommitted;
        if (use_committed)
        {
            D3D12_HEAP_PROPERTIES heap_properties{};
            heap_properties.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap_properties.CreationNodeMask = 1u;
            heap_properties.VisibleNodeMask = 1u;
            native_result = _device->CreateCommittedResource(&heap_properties, D3D12_HEAP_FLAG_NONE, &request._desc,
                request._initial_state, request._optimized_clear, IID_PPV_ARGS(native_resource.GetAddressOf()));
            if (FAILED(native_result)) return {"DX12 committed resource creation failed", native_result};
        }
        else
        {
            allocation_kind = EGpuAllocationKind::kPlaced;
#if defined(_DEBUG)
            if (!consume_failure(EGpuAllocatorFailurePoint::kCreatePlacedResource))
#endif
                native_result = _device->CreatePlacedResource(reserved_heap.Get(), reserved_range._offset, &request._desc,
                    request._initial_state, request._optimized_clear, IID_PPV_ARGS(native_resource.GetAddressOf()));
            if (FAILED(native_result))
            {
                rollback_range();
                return {"DX12 placed resource creation failed", native_result};
            }
            heap_id = reserved_block->_id;
            offset = reserved_range._offset;
            if (offset % requirements._alignment != 0u || offset > reserved_block->_capacity ||
                requirements._size > reserved_block->_capacity - offset)
            {
                native_resource.Reset();
                rollback_range();
                return {"DX12 placed resource range violates allocation requirements", E_INVALIDARG};
            }
        }

        State::RetireEvent *event = nullptr;
        if (!TryGetNextGpuAllocationId(allocation_id))
        {
            native_resource.Reset();
            if (!use_committed) rollback_range();
            return {"GPU allocation identity space is exhausted", E_FAIL};
        }
        try
        {
#if defined(_DEBUG)
            if (consume_failure(EGpuAllocatorFailurePoint::kMetadata)) throw std::bad_alloc();
#endif
            event = new State::RetireEvent();
            event->_inbox = _state->_inbox;
            std::lock_guard lock(_state->_mutex);
            if (use_committed) heap_id = allocation_id;
            State::AllocationRecord record;
            record._id = allocation_id;
            record._native_identity = native_resource.Get();
            record._heap_id = heap_id;
            record._offset = offset;
            record._size = requirements._size;
            record._alignment = requirements._alignment;
            record._resource_object_id = request._resource_object_id;
            record._owner_object_id = request._owner_object_id;
            record._class = request._heap_class;
            record._kind = allocation_kind;
            record._fallback_reason = fallback_reason;
            record._activated = allocation_kind == EGpuAllocationKind::kCommitted;
            _state->_allocations.emplace(allocation_id, record);
            event->_allocation_id = allocation_id;
        }
        catch (const std::exception &)
        {
            delete event;
            native_resource.Reset();
            if (!use_committed) rollback_range();
            return {"GPU allocation metadata creation failed", E_OUTOFMEMORY};
        }

        NativeAllocationTag native_tag;
        native_tag._owner_cookie = _state->_owner_cookie;
        native_tag._allocation_id = allocation_id;
        native_tag._heap_id = heap_id;
        native_tag._offset = offset;
        native_tag._size = requirements._size;
        native_tag._alignment = requirements._alignment;
        native_tag._heap_capacity = reserved_block ? reserved_block->_capacity : requirements._size;
        native_tag._resource_object_id = request._resource_object_id;
        native_tag._owner_object_id = request._owner_object_id;
        native_tag._heap_class = static_cast<u32>(actual_class);
        native_tag._native_address = static_cast<u64>(reinterpret_cast<std::uintptr_t>(native_resource.Get()));
        native_tag._kind = static_cast<u32>(allocation_kind);
        native_tag._fallback_reason = static_cast<u32>(fallback_reason);
        native_tag._managed = 1u;
        native_result = native_resource->SetPrivateData(kGpuAllocationPrivateDataGuid, static_cast<UINT>(sizeof(native_tag)), &native_tag);
        if (FAILED(native_result))
        {
            native_resource.Reset();
            {
                std::lock_guard lock(_state->_mutex);
                _state->_allocations.erase(allocation_id);
            }
            delete event;
            if (!use_committed) rollback_range();
            return {"DX12 native allocation identity tagging failed", native_result};
        }

        ComPtr<ID3DDestructionNotifier> notifier;
        native_result = native_resource.As(&notifier);
        if (FAILED(native_result))
        {
            notifier.Reset();
            native_resource.Reset();
            {
                std::lock_guard lock(_state->_mutex);
                _state->_allocations.erase(allocation_id);
            }
            delete event;
            if (!use_committed) rollback_range();
            return {"DX12 resource does not support destruction notifications", native_result};
        }
#if defined(_DEBUG)
        if (consume_failure(EGpuAllocatorFailurePoint::kRegisterNotifier))
            native_result = E_FAIL;
        else
#endif
        {
            UINT callback_id = 0u;
            native_result = notifier->RegisterDestructionCallback(State::OnNativeDestroyed, event, &callback_id);
        }
        if (FAILED(native_result))
        {
            notifier.Reset();
            native_resource.Reset();
            {
                std::lock_guard lock(_state->_mutex);
                _state->_allocations.erase(allocation_id);
            }
            delete event;
            if (!use_committed) rollback_range();
            return {"DX12 destruction notification registration failed", native_result};
        }

        {
            std::lock_guard lock(_state->_mutex);
            const auto allocation = _state->_allocations.find(allocation_id);
            if (allocation == _state->_allocations.end() || allocation->second._native_identity != native_resource.Get()) std::terminate();
            allocation->second._published = true;
            if (allocation_kind == EGpuAllocationKind::kPlaced) _state->AddPendingActivation();
        }

        if (fallback_reason != EGpuFallbackReason::kNone)
        {
            std::lock_guard lock(_state->_mutex);
            const auto reason_index = static_cast<size_t>(fallback_reason);
            if (reason_index >= kGpuFallbackReasonCount) std::terminate();
            if (_state->_fallback_allocation_counts[reason_index] != kInvalidFence) ++_state->_fallback_allocation_counts[reason_index];
            if (_state->_fallback_bytes[reason_index] <= kInvalidFence - requirements._size)
                _state->_fallback_bytes[reason_index] += requirements._size;
        }

        succeeded = true;
        result._native_result = S_OK;
        result._resource = std::move(native_resource);
        result._allocation._allocation_id = allocation_id;
        result._allocation._heap_id = heap_id;
        result._allocation._offset = offset;
        result._allocation._size = requirements._size;
        result._allocation._alignment = requirements._alignment;
        result._allocation._heap_capacity = native_tag._heap_capacity;
        result._allocation._resource_object_id = request._resource_object_id;
        result._allocation._owner_object_id = request._owner_object_id;
        result._allocation._heap_class = actual_class;
        result._allocation._managed = true;
        result._allocation._kind = allocation_kind;
        result._allocation._fallback_reason = fallback_reason;
        result._allocation._activated = allocation_kind == EGpuAllocationKind::kCommitted;
        return result;
    }

    HRESULT D3DGpuMemoryAllocator::TagCommittedResource(ID3D12Resource *resource, EGpuFallbackReason reason,
                                                         u64 allocation_size, u64 alignment)
    {
        return TagCommittedResource(resource, reason, GpuResourceIdentity{}, allocation_size, alignment);
    }

    HRESULT D3DGpuMemoryAllocator::TagCommittedResource(ID3D12Resource *resource, EGpuFallbackReason reason,
                                                         GpuResourceIdentity identity, u64 allocation_size, u64 alignment)
    {
        _state->_create_attempt_count.fetch_add(1u, std::memory_order_relaxed);
        bool registered = false;
        struct RegistrationGuard
        {
            State &_state;
            bool &_registered;
            ~RegistrationGuard()
            {
                (_registered ? _state._create_success_count : _state._create_failure_count).fetch_add(1u, std::memory_order_relaxed);
            }
        } registration_guard{*_state, registered};
        if (resource == nullptr || reason == EGpuFallbackReason::kNone || static_cast<size_t>(reason) >= kGpuFallbackReasonCount)
            return E_INVALIDARG;
        if (_state->_shutdown.load(std::memory_order_acquire) || _state->_submission_failed.load(std::memory_order_acquire)) return E_FAIL;

        NativeAllocationTag existing_tag{};
        UINT existing_size = static_cast<UINT>(sizeof(existing_tag));
        const HRESULT existing_result = resource->GetPrivateData(kGpuAllocationPrivateDataGuid, &existing_size, &existing_tag);
        if (SUCCEEDED(existing_result) || existing_result == DXGI_ERROR_MORE_DATA)
        {
            if (FAILED(existing_result) || existing_size != sizeof(existing_tag) || existing_tag._managed != 1u ||
                existing_tag._owner_cookie != _state->_owner_cookie || existing_tag._native_address !=
                    static_cast<u64>(reinterpret_cast<std::uintptr_t>(resource)) ||
                existing_tag._kind != static_cast<u32>(EGpuAllocationKind::kCommitted) ||
                existing_tag._fallback_reason != static_cast<u32>(reason) ||
                (allocation_size != 0u && existing_tag._size != allocation_size) ||
                (alignment != 0u && existing_tag._alignment != alignment) ||
                existing_tag._resource_object_id != identity._resource_object_id ||
                existing_tag._owner_object_id != identity._owner_object_id)
                return E_INVALIDARG;
            std::lock_guard lock(_state->_mutex);
            const auto allocation = _state->_allocations.find(existing_tag._allocation_id);
            if (allocation == _state->_allocations.end() || !allocation->second._published ||
                allocation->second._native_identity != resource ||
                allocation->second._resource_object_id != identity._resource_object_id ||
                allocation->second._owner_object_id != identity._owner_object_id)
                return E_INVALIDARG;
            registered = true;
            return S_OK;
        }

        NativeAllocationRequirements requirements;
        if (!TryGetRequirements(_device, resource->GetDesc(), requirements)) return E_INVALIDARG;
        if ((allocation_size != 0u && allocation_size != requirements._size) ||
            (alignment != 0u && alignment != requirements._alignment)) return E_INVALIDARG;
        allocation_size = requirements._size;
        alignment = requirements._alignment;

        u64 allocation_id = 0u;
        if (!TryGetNextGpuAllocationId(allocation_id)) return E_FAIL;

        NativeAllocationTag tag;
        tag._owner_cookie = _state->_owner_cookie;
        tag._allocation_id = allocation_id;
        tag._heap_id = allocation_id;
        tag._size = allocation_size;
        tag._alignment = alignment;
        tag._native_address = static_cast<u64>(reinterpret_cast<std::uintptr_t>(resource));
        tag._kind = static_cast<u32>(EGpuAllocationKind::kCommitted);
        tag._fallback_reason = static_cast<u32>(reason);
        EGpuHeapClass heap_class{};
        if (!TryGetHeapClass(resource->GetDesc(), heap_class)) return E_INVALIDARG;
        tag._heap_capacity = allocation_size;
        tag._resource_object_id = identity._resource_object_id;
        tag._owner_object_id = identity._owner_object_id;
        tag._heap_class = static_cast<u32>(heap_class);
        tag._managed = 1u;
        std::unique_ptr<State::RetireEvent> event;
        State::AllocationRecord record;
        record._id = allocation_id;
        record._native_identity = resource;
        record._heap_id = allocation_id;
        record._size = allocation_size;
        record._alignment = alignment;
        record._resource_object_id = identity._resource_object_id;
        record._owner_object_id = identity._owner_object_id;
        record._class = heap_class;
        record._fallback_reason = reason;
        record._activated = true;
        try
        {
#if defined(_DEBUG)
            auto expected = EGpuAllocatorFailurePoint::kMetadata;
            if (_failure_point.compare_exchange_strong(expected, EGpuAllocatorFailurePoint::kNone, std::memory_order_acq_rel))
                return E_OUTOFMEMORY;
#endif
            event = std::make_unique<State::RetireEvent>();
            event->_allocation_id = allocation_id;
            event->_inbox = _state->_inbox;
            std::lock_guard lock(_state->_mutex);
            _state->_allocations.emplace(allocation_id, record);
        }
        catch (const std::bad_alloc &) { return E_OUTOFMEMORY; }
        HRESULT tag_result = resource->SetPrivateData(kGpuAllocationPrivateDataGuid, static_cast<UINT>(sizeof(tag)), &tag);
        ComPtr<ID3DDestructionNotifier> notifier;
        if (SUCCEEDED(tag_result)) tag_result = resource->QueryInterface(IID_PPV_ARGS(&notifier));
        if (SUCCEEDED(tag_result))
        {
            UINT callback_id = 0u;
#if defined(_DEBUG)
            auto expected = EGpuAllocatorFailurePoint::kRegisterNotifier;
            if (_failure_point.compare_exchange_strong(expected, EGpuAllocatorFailurePoint::kNone, std::memory_order_acq_rel))
                tag_result = E_FAIL;
            else
#endif
                tag_result = notifier->RegisterDestructionCallback(State::OnNativeDestroyed, event.get(), &callback_id);
        }
        if (FAILED(tag_result))
        {
            resource->SetPrivateData(kGpuAllocationPrivateDataGuid, 0u, nullptr);
            std::lock_guard lock(_state->_mutex);
            _state->_allocations.erase(allocation_id);
            return tag_result;
        }
        event.release();
        {
            std::lock_guard lock(_state->_mutex);
            _state->_allocations.at(allocation_id)._published = true;
            const size_t reason_index = static_cast<size_t>(reason);
            if (_state->_fallback_allocation_counts[reason_index] != kInvalidFence) ++_state->_fallback_allocation_counts[reason_index];
            if (_state->_fallback_bytes[reason_index] <= kInvalidFence - allocation_size)
                _state->_fallback_bytes[reason_index] += allocation_size;
        }
        registered = true;
        return S_OK;
    }

    bool D3DGpuMemoryAllocator::TryGetAllocationInfo(ID3D12Resource *resource, GpuAllocationInfo &out) const
    {
        out = {};
        if (resource == nullptr) return false;
        NativeAllocationTag tag{};
        UINT tag_size = static_cast<UINT>(sizeof(tag));
        if (FAILED(resource->GetPrivateData(kGpuAllocationPrivateDataGuid, &tag_size, &tag)) || tag_size != sizeof(tag) ||
            tag._owner_cookie != _state->_owner_cookie || tag._allocation_id == 0u ||
            tag._native_address != static_cast<u64>(reinterpret_cast<std::uintptr_t>(resource)) ||
            tag._kind > static_cast<u32>(EGpuAllocationKind::kCommitted) || tag._fallback_reason >= kGpuFallbackReasonCount ||
            tag._managed > 1u || tag._heap_class > 2u)
            return false;

        out._allocation_id = tag._allocation_id;
        out._heap_id = tag._heap_id;
        out._offset = tag._offset;
        out._size = tag._size;
        out._alignment = tag._alignment;
        out._heap_capacity = tag._heap_capacity;
        out._resource_object_id = tag._resource_object_id;
        out._owner_object_id = tag._owner_object_id;
        out._heap_class = static_cast<EGpuHeapClass>(tag._heap_class);
        out._managed = tag._managed != 0u;
        out._kind = static_cast<EGpuAllocationKind>(tag._kind);
        out._fallback_reason = static_cast<EGpuFallbackReason>(tag._fallback_reason);
        out._activated = out._kind == EGpuAllocationKind::kCommitted;

        std::lock_guard lock(_state->_mutex);
        const auto allocation = _state->_allocations.find(tag._allocation_id);
        if (allocation == _state->_allocations.end()) return tag._managed == 0u && out._kind == EGpuAllocationKind::kCommitted;
        if (!allocation->second._published || allocation->second._native_identity != resource ||
            allocation->second._resource_object_id != tag._resource_object_id ||
            allocation->second._owner_object_id != tag._owner_object_id)
            return false;
        out._kind = allocation->second._kind;
        out._heap_id = allocation->second._heap_id;
        out._offset = allocation->second._offset;
        out._size = allocation->second._size;
        out._alignment = allocation->second._alignment;
        out._resource_object_id = allocation->second._resource_object_id;
        out._owner_object_id = allocation->second._owner_object_id;
        out._fallback_reason = allocation->second._fallback_reason;
        out._activated = allocation->second._activated;
        return true;
    }

    void D3DGpuMemoryAllocator::PrepareActivationPlan(std::span<const GpuActivationUse> uses, GpuActivationPlan &out) const
    {
        struct Candidate
        {
            u32 _list_index = 0u;
            ID3D12Resource *_resource = nullptr;
            NativeAllocationTag _tag;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(uses.size());
        for (const auto &use : uses)
        {
            if (use._resource == nullptr) continue;
            Candidate candidate;
            candidate._list_index = use._list_index;
            candidate._resource = use._resource;
            UINT tag_size = static_cast<UINT>(sizeof(candidate._tag));
            if (SUCCEEDED(use._resource->GetPrivateData(kGpuAllocationPrivateDataGuid, &tag_size, &candidate._tag)) &&
                tag_size == sizeof(candidate._tag) && candidate._tag._owner_cookie == _state->_owner_cookie &&
                candidate._tag._native_address == static_cast<u64>(reinterpret_cast<std::uintptr_t>(use._resource)) &&
                candidate._tag._managed != 0u && candidate._tag._allocation_id != 0u &&
                candidate._tag._kind == static_cast<u32>(EGpuAllocationKind::kPlaced))
                candidates.emplace_back(candidate);
        }

        out._entries.clear();
        out._owner_cookie = _state->_owner_cookie;
        out._committed = false;
        if (candidates.empty()) return;
        out._entries.reserve(candidates.size());
        std::unordered_set<u64> seen_ids;
        seen_ids.reserve(candidates.size());
        std::lock_guard lock(_state->_mutex);
        for (const auto &candidate : candidates)
        {
            const auto allocation = _state->_allocations.find(candidate._tag._allocation_id);
            if (allocation == _state->_allocations.end() || !allocation->second._published ||
                allocation->second._native_identity != candidate._resource ||
                allocation->second._kind != EGpuAllocationKind::kPlaced)
                throw std::logic_error("GPU activation tag does not match a live placed allocation");
            if (allocation->second._activated || !seen_ids.emplace(candidate._tag._allocation_id).second)
                continue;
            GpuActivationEntry entry;
            entry._allocation._allocation_id = allocation->second._id;
            entry._allocation._resource_object_id = allocation->second._resource_object_id;
            entry._allocation._owner_object_id = allocation->second._owner_object_id;
            entry._allocation._heap_id = allocation->second._heap_id;
            entry._allocation._offset = allocation->second._offset;
            entry._allocation._size = allocation->second._size;
            entry._allocation._alignment = allocation->second._alignment;
            entry._allocation._kind = allocation->second._kind;
            entry._allocation._fallback_reason = allocation->second._fallback_reason;
            entry._allocation._activated = false;
            entry._list_index = candidate._list_index;
            entry._resource = candidate._resource;
            out._entries.emplace_back(entry);
        }
    }

    bool D3DGpuMemoryAllocator::HasPendingActivations() const noexcept
    {
        return _state->_pending_activation_count.load(std::memory_order_acquire) != 0u;
    }

    void D3DGpuMemoryAllocator::CommitActivationPlan(GpuActivationPlan &plan) noexcept
    {
        if (plan._owner_cookie != _state->_owner_cookie || plan._committed ||
            _state->_submission_failed.load(std::memory_order_acquire)) std::terminate();
        if (plan._entries.empty())
        {
            plan._committed = true;
            return;
        }
        std::lock_guard lock(_state->_mutex);
        for (const auto &entry : plan._entries)
        {
            const auto allocation = _state->_allocations.find(entry._allocation._allocation_id);
            if (allocation == _state->_allocations.end() || !allocation->second._published ||
                allocation->second._native_identity != entry._resource ||
                allocation->second._kind != EGpuAllocationKind::kPlaced || allocation->second._activated)
                std::terminate();
            allocation->second._activated = true;
            _state->RemovePendingActivation();
            if (_state->_activation_commit_count != kInvalidFence) ++_state->_activation_commit_count;
            if (_state->_activation_barrier_count != kInvalidFence) ++_state->_activation_barrier_count;
        }
        plan._committed = true;
    }

    void D3DGpuMemoryAllocator::Collect(u64 completed_fence, u64 submitted_fence)
    {
        if (completed_fence == kInvalidFence || submitted_fence == kInvalidFence)
        {
            MarkSubmissionFailed();
            throw std::runtime_error("Invalid GPU fence; allocator retirement entered fail-stop");
        }
        if (_state->_submission_failed.load(std::memory_order_acquire))
            throw std::runtime_error("GPU allocator retirement stopped after queue submission failure");
        {
            std::lock_guard inbox_lock(_state->_inbox->_mutex);
            std::lock_guard state_lock(_state->_mutex);
            auto **link = &_state->_inbox->_events;
            while (*link != nullptr)
            {
                auto *event = *link;
                if (event->_safe_fence == kInvalidFence) event->_safe_fence = submitted_fence;
                auto allocation = _state->_allocations.find(event->_allocation_id);
                if (allocation == _state->_allocations.end()) throw std::logic_error("Retired GPU allocation record is missing");
                if (completed_fence < event->_safe_fence)
                {
                    allocation->second._retiring = true;
                    link = &event->_next;
                    continue;
                }
                if (allocation->second._kind == EGpuAllocationKind::kPlaced)
                {
#if defined(_DEBUG)
                    auto expected = EGpuAllocatorFailurePoint::kCollectFree;
                    if (_failure_point.compare_exchange_strong(expected, EGpuAllocatorFailurePoint::kNone, std::memory_order_acq_rel))
                        throw std::bad_alloc();
#endif
                    auto block = std::find_if(_state->_blocks.begin(), _state->_blocks.end(), [&](const auto &candidate)
                    {
                        return candidate->_id == allocation->second._heap_id;
                    });
                    if (block == _state->_blocks.end() || !(*block)->_ranges.Free(allocation->second._offset, allocation->second._size))
                        throw std::logic_error("Retired GPU allocation range could not be returned");
                }
                if (allocation->second._kind == EGpuAllocationKind::kPlaced) _state->_allocated_bytes -= allocation->second._size;
                ++_state->_retirement_count;
                const bool was_pending_activation = allocation->second._kind == EGpuAllocationKind::kPlaced &&
                    allocation->second._published && !allocation->second._activated;
                _state->_allocations.erase(allocation);
                if (was_pending_activation) _state->RemovePendingActivation();
                *link = event->_next;
                delete event;
            }
        }
        Trim(false);
    }

    u32 D3DGpuMemoryAllocator::Trim(bool trim_all)
    {
        if (_state->_submission_failed.load(std::memory_order_acquire) || _state->_shutdown.load(std::memory_order_acquire)) return 0u;
        u32 removed = 0u;
        while (true)
        {
            std::unique_ptr<State::HeapBlock> retired_block;
            {
                std::lock_guard lock(_state->_mutex);
                for (u32 class_index = 0u; class_index < 3u; ++class_index)
                {
                    const auto heap_class = static_cast<EGpuHeapClass>(class_index);
                    u32 empty_count = 0u;
                    for (const auto &block : _state->_blocks)
                        if (block->_class == heap_class && block->_ranges.AllocationCount() == 0u) ++empty_count;
                    const u32 keep_count = trim_all ? 0u : _config._cached_empty_blocks_per_class;
                    if (empty_count <= keep_count) continue;
                    const auto it = std::find_if(_state->_blocks.begin(), _state->_blocks.end(), [&](const auto &block)
                    {
                        return block->_class == heap_class && block->_ranges.AllocationCount() == 0u;
                    });
                    if (it == _state->_blocks.end()) continue;
                    _state->_reserved_bytes -= (*it)->_capacity;
                    ++_state->_trimmed_heap_count;
                    retired_block = std::move(*it);
                    _state->_blocks.erase(it);
                    break;
                }
            }
            if (retired_block == nullptr) break;
            retired_block.reset();
            ++removed;
        }
        return removed;
    }

    D3DGpuMemoryAllocatorStats D3DGpuMemoryAllocator::GetStats(const DxgiVideoMemoryStats *budget) const
    {
        D3DGpuMemoryAllocatorStats stats;
        if (budget != nullptr && budget->_available)
        {
            stats._budget_available = true;
            stats._local_budget_bytes = budget->_local_budget_bytes;
            stats._local_current_usage_bytes = budget->_local_current_usage_bytes;
            stats._local_available_bytes = budget->_local_current_usage_bytes >= budget->_local_budget_bytes
                ? 0u : budget->_local_budget_bytes - budget->_local_current_usage_bytes;
        }
        const auto ledger = CaptureSnapshot(false);
        stats._classes = ledger._classes;
        stats._pending_event_count = ledger._pending_event_count;
        stats._submission_failed = ledger._submission_failed;
        stats._activation_commit_count = ledger._activation_barrier_count;
        stats._activation_barrier_count = ledger._activation_barrier_count;
        for (size_t i = 0u; i < ledger._fallbacks.size(); ++i)
        {
            stats._fallback_allocation_counts[i] = ledger._fallbacks[i]._count;
            stats._fallback_bytes[i] = ledger._fallbacks[i]._bytes;
        }
        return stats;
    }
    GpuMemorySnapshot D3DGpuMemoryAllocator::CaptureSnapshot(bool include_details) const
    {
        GpuMemorySnapshot snapshot;
        snapshot._available = true;
        snapshot._details_included = include_details;
        snapshot._coverage_note = "Managed dispatcher natives, standalone allocations and tagged 2D initial-upload staging; "
            "unregistered staging/upload/readback, swapchain and external natives excluded. "
            "Creating reservations are included in held/live. DXGI residency is separate. Owner tags unavailable for unregistered native versions. "
            "Create counters cover allocator creation and committed-registration requests; direct native calls/failures before registration are excluded.";
        std::lock_guard inbox_lock(_state->_inbox->_mutex);
        std::lock_guard state_lock(_state->_mutex);
        snapshot._submission_failed = _state->_submission_failed.load(std::memory_order_acquire);
        snapshot._create_attempt_count = _state->_create_attempt_count.load(std::memory_order_relaxed);
        snapshot._create_success_count = _state->_create_success_count.load(std::memory_order_relaxed);
        snapshot._create_failure_count = _state->_create_failure_count.load(std::memory_order_relaxed);
        snapshot._activation_barrier_count = _state->_activation_barrier_count;
        snapshot._retirement_count = _state->_retirement_count;
        snapshot._trimmed_heap_count = _state->_trimmed_heap_count;
        snapshot._peak_reserved_bytes = _state->_peak_reserved_bytes;
        snapshot._peak_allocated_bytes = _state->_peak_allocated_bytes;
        for (size_t i = 0; i < kGpuFallbackReasonCount; ++i)
            snapshot._fallbacks.push_back({FallbackName(static_cast<EGpuFallbackReason>(i)),
                _state->_fallback_allocation_counts[i], _state->_fallback_bytes[i]});
        std::unordered_map<u64, u64> retired_fences;
        for (auto *event = _state->_inbox->_events; event != nullptr; event = event->_next)
            retired_fences.emplace(event->_allocation_id, event->_safe_fence);
        snapshot._pending_event_count = retired_fences.size();
        std::unordered_map<u64, size_t> heap_indices;
        for (const auto &block : _state->_blocks)
        {
            auto &c = snapshot._classes[static_cast<size_t>(block->_class)];
            ++c._heap_count;
            c._reserved_bytes += block->_capacity;
            c._free_bytes += block->_ranges.AvailableSize();
            c._live_bytes += block->_capacity - block->_ranges.AvailableSize();
            c._live_allocation_count += block->_ranges.AllocationCount();
            c._largest_free_range = std::max(c._largest_free_range, block->_ranges.LargestFreeRange());
            c._free_range_count += block->_ranges.FreeRangeCount();
            if (block->_ranges.AllocationCount() == 0u) ++c._empty_heap_count;
            if (!include_details) continue;
            GpuMemoryHeapInfo heap;
            heap._heap_id = block->_id;
            heap._heap_class = HeapClassName(block->_class);
            heap._capacity = block->_capacity;
            heap._free_bytes = block->_ranges.AvailableSize();
            heap._live_bytes = heap._capacity - heap._free_bytes;
            heap._largest_free_range = block->_ranges.LargestFreeRange();
            heap._free_range_count = block->_ranges.FreeRangeCount();
            if (heap._free_bytes != 0u) heap._fragmentation = 1.0 - static_cast<f64>(heap._largest_free_range) / heap._free_bytes;
            std::vector<AllocationRange> ranges;
            block->_ranges.CaptureFreeRanges(ranges);
            for (const auto &range : ranges) heap._free_ranges.push_back({range._offset, range._size});
            heap_indices.emplace(heap._heap_id, snapshot._heaps.size());
            snapshot._heaps.push_back(std::move(heap));
        }
        std::array<u64, 3> published_bytes{}, published_counts{};
        std::unordered_map<u64, u64> heap_published_bytes;
        for (const auto &[id, record] : _state->_allocations)
        {
            const auto event = retired_fences.find(id);
            const bool retiring = record._retiring || event != retired_fences.end();
            auto &c = snapshot._classes[static_cast<size_t>(record._class)];
            if (record._kind == EGpuAllocationKind::kCommitted)
            {
                ++c._dedicated_allocation_count;
                c._dedicated_bytes += record._size;
            }
            else
            {
                if (record._published)
                {
                    published_bytes[static_cast<size_t>(record._class)] += record._size;
                    ++published_counts[static_cast<size_t>(record._class)];
                    if (include_details) heap_published_bytes[record._heap_id] += record._size;
                }
                if (retiring)
                {
                    ++c._retiring_allocation_count;
                    c._retiring_bytes += record._size;
                    --c._live_allocation_count;
                    c._live_bytes -= record._size;
                    if (include_details)
                    {
                        auto &heap = snapshot._heaps[heap_indices.at(record._heap_id)];
                        heap._retiring_bytes += record._size;
                        heap._live_bytes -= record._size;
                    }
                }
            }
            if (!include_details) continue;
            GpuNativeAllocationInfo allocation;
            allocation._allocation_id = id;
            allocation._resource_object_id = record._resource_object_id;
            allocation._owner_object_id = record._owner_object_id;
            allocation._heap_id = record._heap_id;
            allocation._heap_offset = record._offset;
            allocation._allocation_size = record._size;
            allocation._alignment = record._alignment;
            allocation._placed = record._kind == EGpuAllocationKind::kPlaced;
            allocation._managed = true;
            allocation._activated = record._activated;
            allocation._retiring = retiring;
            allocation._heap_class = HeapClassName(record._class);
            allocation._fallback_reason = FallbackName(record._fallback_reason);
            allocation._heap_capacity = allocation._placed ? snapshot._heaps[heap_indices.at(record._heap_id)]._capacity : record._size;
            if (event != retired_fences.end() && event->second != kInvalidFence) allocation._retire_fence = event->second;
            snapshot._allocations.push_back(std::move(allocation));
        }
        for (size_t i = 0; i < 3u; ++i)
        {
            auto &c = snapshot._classes[i];
            c._creating_bytes = c._reserved_bytes - c._free_bytes - published_bytes[i];
            c._creating_allocation_count = c._live_allocation_count + c._retiring_allocation_count - published_counts[i];
        }
        if (include_details)
            for (auto &heap : snapshot._heaps) heap._creating_bytes = heap._capacity - heap._free_bytes - heap_published_bytes[heap._heap_id];
        return snapshot;
    }
}
