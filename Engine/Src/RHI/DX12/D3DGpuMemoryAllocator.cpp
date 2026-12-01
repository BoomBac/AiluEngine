#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "Framework/Common/FreeRangeAllocator.h"
#include <d3dcommon.h>
#include <algorithm>
#include <bit>
#include <exception>
#include <limits>
#include <mutex>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace Ailu::RHI::DX12
{
    namespace
    {
        constexpr u64 kDefaultHeapAlignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        constexpr u64 kInvalidFence = std::numeric_limits<u64>::max();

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
            u64 _heap_id = 0u;
            u64 _offset = 0u;
            u64 _size = 0u;
            u64 _alignment = 0u;
            EGpuHeapClass _class = EGpuHeapClass::kBuffer;
            EGpuAllocationKind _kind = EGpuAllocationKind::kCommitted;
            bool _retiring = false;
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
        std::atomic<bool> _submission_failed{false};
        std::atomic<bool> _shutdown{false};
        u64 _next_id = 1u;

        ~State()
        {
            if (!_allocations.empty()) std::terminate();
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
        : _device(device), _config(config), _state(std::make_shared<State>())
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
            fallback_reason = EGpuFallbackReason::kUnsupported;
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

                std::unique_ptr<State::HeapBlock> block;
                try
                {
                    std::lock_guard lock(_state->_mutex);
                    if (_state->_next_id == 0u || _state->_next_id == kInvalidFence)
                        return {"GPU allocation identity space is exhausted", E_FAIL};
                    const u64 block_id = _state->_next_id++;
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
        try
        {
#if defined(_DEBUG)
            if (consume_failure(EGpuAllocatorFailurePoint::kMetadata)) throw std::bad_alloc();
#endif
            event = new State::RetireEvent();
            event->_inbox = _state->_inbox;
            std::lock_guard lock(_state->_mutex);
            if (_state->_next_id == 0u || _state->_next_id == kInvalidFence) throw std::overflow_error("GPU allocation identity space is exhausted");
            allocation_id = _state->_next_id++;
            if (use_committed) heap_id = allocation_id;
            State::AllocationRecord record;
            record._id = allocation_id;
            record._heap_id = heap_id;
            record._offset = offset;
            record._size = requirements._size;
            record._alignment = requirements._alignment;
            record._class = request._heap_class;
            record._kind = allocation_kind;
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

        result._native_result = S_OK;
        result._resource = std::move(native_resource);
        result._allocation._allocation_id = allocation_id;
        result._allocation._heap_id = heap_id;
        result._allocation._offset = offset;
        result._allocation._size = requirements._size;
        result._allocation._alignment = requirements._alignment;
        result._allocation._kind = allocation_kind;
        result._allocation._fallback_reason = fallback_reason;
        return result;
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
                _state->_allocations.erase(allocation);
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
        stats._submission_failed = _state->_submission_failed.load(std::memory_order_acquire);
        std::lock_guard inbox_lock(_state->_inbox->_mutex);
        std::lock_guard state_lock(_state->_mutex);
        for (const auto &block : _state->_blocks)
        {
            auto &class_stats = stats._classes[static_cast<size_t>(block->_class)];
            ++class_stats._heap_count;
            class_stats._reserved_bytes += block->_capacity;
            class_stats._free_bytes += block->_ranges.AvailableSize();
            if (block->_ranges.AllocationCount() == 0u) ++class_stats._empty_heap_count;
        }
        for (const auto &[id, allocation] : _state->_allocations)
        {
            auto &class_stats = stats._classes[static_cast<size_t>(allocation._class)];
            if (allocation._kind == EGpuAllocationKind::kCommitted)
            {
                ++class_stats._dedicated_allocation_count;
                class_stats._dedicated_bytes += allocation._size;
            }
            else
            {
                bool retiring = allocation._retiring;
                for (auto *event = _state->_inbox->_events; !retiring && event != nullptr; event = event->_next)
                    retiring = event->_allocation_id == id;
                if (retiring)
                {
                    ++class_stats._retiring_allocation_count;
                    class_stats._retiring_bytes += allocation._size;
                }
                else
                {
                    ++class_stats._live_allocation_count;
                    class_stats._live_bytes += allocation._size;
                }
            }
        }
        for (auto *event = _state->_inbox->_events; event != nullptr; event = event->_next) ++stats._pending_event_count;
        return stats;
    }
}
