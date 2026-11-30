#include "RHI/DX12/GPUResourceManager.h"
#include "Framework/Common/Allocator.hpp"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/dxhelper.h"
#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace Ailu::RHI::DX12
{
    class GPUResourcePage final
    {
        friend class GpuResourceManager;

    public:
        GPUResourcePage(u64 id, u64 capacity) : _id(id), _ranges(capacity) {}
        void InitializeNative(ID3D12Device *device, u32 validation_fault)
        {
            const u64 capacity = _ranges.Capacity();
            if (capacity > std::numeric_limits<size_t>::max()) throw std::invalid_argument("Upload page exceeds CPU addressable size");
            const auto name = L"UploadPage_" + std::to_wstring(_id);
            const BufferDesc desc{capacity, EBufferUsage::kUniform | EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload};
            (void) validation_fault;
#if defined(_DEBUG)
            if (validation_fault == static_cast<u32>(GpuResourceManager::EValidationAllocationFault::kBeforeNativeCreate)) throw std::bad_alloc();
#endif
            const auto created = CreateCommittedBuffer(device, desc, _res.GetAddressOf());
            if (!created && created._native_result == E_INVALIDARG) throw std::invalid_argument(created._error);
            ThrowIfFailed(created._native_result);
            if (created._allocated_size != capacity || _res->GetDesc().Width != _ranges.Capacity())
                throw std::runtime_error("Upload page native width differs from range capacity");
            ThrowIfFailed(_res->SetName(name.c_str()));
            void *mapped = nullptr;
            const D3D12_RANGE no_read{0u, 0u};
#if defined(_DEBUG)
            if (validation_fault == static_cast<u32>(GpuResourceManager::EValidationAllocationFault::kBeforeMap)) throw std::bad_alloc();
#endif
            ThrowIfFailed(_res->Map(0u, &no_read, &mapped));
            _is_mapped = true;
            _ptr_cpu = static_cast<u8 *>(mapped);
            const auto gpu = _res->GetGPUVirtualAddress();
            if (mapped == nullptr || capacity > std::numeric_limits<std::uintptr_t>::max() - reinterpret_cast<std::uintptr_t>(mapped) || gpu == 0u ||
                (gpu & 255u) != 0u || capacity > std::numeric_limits<u64>::max() - gpu)
            {
                throw std::runtime_error("Upload page mapped address range is invalid");
            }
            _ptr_gpu = gpu;
        }
        ~GPUResourcePage()
        {
            if (_is_mapped) _res->Unmap(0u, nullptr);
        }
        ID3D12Resource *NativeResource() const noexcept { return _res.Get(); }

    private:
        u64 _id;
        FreeRangeAllocator _ranges;
        Microsoft::WRL::ComPtr<ID3D12Resource> _res;
        bool _is_mapped = false;
        u8 *_ptr_cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS _ptr_gpu = 0u;
    };

    struct GpuResourceManager::Token
    {
        // Assigned before publication and immutable afterwards. No manager/context pointer or destruction callback.
        std::shared_ptr<GPUResourcePage> _page;
    };

    GpuResourceManager::Allocation::Allocation(Allocation &&other) noexcept { *this = std::move(other); }

    GpuResourceManager::Allocation &GpuResourceManager::Allocation::operator=(Allocation &&other) noexcept
    {
        if (this == &other) return *this;
        Reset();
        _page_id = std::exchange(other._page_id, 0u);
        _allocation_id = std::exchange(other._allocation_id, 0u);
        _offset = std::exchange(other._offset, 0u);
        _size = std::exchange(other._size, 0u);
        _cpu_ptr = std::exchange(other._cpu_ptr, nullptr);
        _gpu_ptr = std::exchange(other._gpu_ptr, 0u);
        _token = std::move(other._token);
        return *this;
    }

    void GpuResourceManager::Allocation::Reset() noexcept
    {
        _token.reset();
        _page_id = _allocation_id = _offset = _size = _gpu_ptr = 0u;
        _cpu_ptr = nullptr;
    }

    ID3D12Resource *GpuResourceManager::Allocation::NativeResource() const noexcept
    { return _token && _token->_page ? _token->_page->NativeResource() : nullptr; }

    static GpuResourceManager *s_gpu_resource_manager = nullptr;

    GpuResourceManager::GpuResourceManager(ID3D12Device *device) : _device(device)
    {
        if (device == nullptr) throw std::invalid_argument("Upload page manager requires a device");
    }
    GpuResourceManager::~GpuResourceManager() = default;

    void GpuResourceManager::Init()
    {
        if (s_gpu_resource_manager) throw std::logic_error("Upload page manager is already initialized");
        auto *device = static_cast<D3DContext &>(Render::GraphicsContext::Get()).GetDevice();
        s_gpu_resource_manager = AL_NEW_TAG(EMemoryTag::kRenderer, GpuResourceManager, device);
    }
    void GpuResourceManager::Shutdown()
    {
        auto *manager = std::exchange(s_gpu_resource_manager, nullptr);
        AL_DELETE(manager);
    }
    GpuResourceManager *GpuResourceManager::Get() { return s_gpu_resource_manager; }

    GpuResourceManager::Allocation GpuResourceManager::Allocate(u64 size, D3D12_HEAP_TYPE type, u64 alignment)
    {
        if (type != D3D12_HEAP_TYPE_UPLOAD || alignment != 256u || size == 0u || size > std::numeric_limits<u64>::max() - 255u)
            throw std::invalid_argument("Upload page allocation requires nonzero size, UPLOAD heap and 256-byte alignment");
        const u64 aligned_size = (size + 255u) & ~u64{255u};
        // These owners outlive the lock on all exception paths, so unpublished pages are released outside the pool mutex.
        std::shared_ptr<GPUResourcePage> page;
        std::shared_ptr<Token> token;
        Allocation allocation;
        std::lock_guard lock(_mutex);
#if defined(_DEBUG)
        const u32 validation_fault = static_cast<u32>(std::exchange(_validation_allocation_fault, EValidationAllocationFault::kNone));
#else
        constexpr u32 validation_fault = 0u;
#endif
        if (_next_allocation_id == std::numeric_limits<u64>::max()) throw std::overflow_error("Upload allocation identity exhausted");
        const auto find_page = [&]() -> std::shared_ptr<GPUResourcePage>
        {
            for (const auto &candidate: _pages)
                if (candidate->_ranges.CanAllocate(aligned_size, alignment)) return candidate;
            return {};
        };
        page = find_page();
        if (!page)
        {
            CollectExpiredLocked();
            page = find_page();
        }
        const bool new_page = !page;
        if (new_page)
        {
            if (_next_page_id == std::numeric_limits<u64>::max()) throw std::overflow_error("Upload page identity exhausted");
            if (_pages.size() == _pages.max_size()) throw std::length_error("Upload page collection exhausted");
            _pages.reserve(_pages.size() + 1u);
            page = std::make_shared<GPUResourcePage>(_next_page_id, std::max(kPerPageSize, aligned_size));
            page->InitializeNative(_device.Get(), validation_fault);
        }
        token = std::make_shared<Token>();
#if defined(_DEBUG)
        if (validation_fault == static_cast<u32>(EValidationAllocationFault::kBeforeRecord)) throw std::bad_alloc();
#endif
        const auto record = _records.emplace(_next_allocation_id, Record{token, {}, {}}).first;
        AllocationRange range;
        try
        {
            if (!page->_ranges.Allocate(aligned_size, alignment, range))
            {
                _records.erase(record);
                return {};
            }
        }
        catch (...)
        {
            _records.erase(record);
            throw;
        }

        // All remaining publication steps are scalar/shared-owner assignments or a reserved vector insertion; none can throw.
        record->second._page = page;
        record->second._range = range;
        token->_page = page;
        if (new_page)
        {
            _pages.push_back(page);
            ++_next_page_id;
        }
        allocation._page_id = page->_id;
        allocation._allocation_id = _next_allocation_id++;
        allocation._offset = range._offset;
        allocation._size = range._size;
        allocation._cpu_ptr = page->_ptr_cpu + range._offset;
        allocation._gpu_ptr = page->_ptr_gpu + range._offset;
        allocation._token = std::move(token);
        return allocation;
    }

    void GpuResourceManager::Free(Allocation &&handle) noexcept { handle.Reset(); }
    ID3D12Resource *GpuResourceManager::NativeResource(const Allocation &handle) const noexcept { return handle.NativeResource(); }

    u64 GpuResourceManager::CollectExpiredLocked()
    {
        u64 released = 0u;
        for (auto it = _records.begin(); it != _records.end();)
        {
            if (!it->second._token.expired())
            {
                ++it;
                continue;
            }
            const auto &record = it->second;
            if (!record._page->_ranges.Free(record._range._offset, record._range._size))
                throw std::logic_error("Upload allocation record differs from its live range");
            released += record._range._size;
            it = _records.erase(it);
        }
        return released;
    }

    u64 GpuResourceManager::ReleaseSpace()
    {
        std::vector<std::shared_ptr<GPUResourcePage>> discarded;
        u64 released = 0u;
        {
            std::lock_guard lock(_mutex);
            discarded.reserve(_pages.size());
            released = CollectExpiredLocked();
            u64 empty_default_pages = 0u;
            for (auto it = _pages.begin(); it != _pages.end();)
            {
                const auto &page = *it;
                if (page->_ranges.AllocationCount() != 0u)
                {
                    ++it;
                    continue;
                }
                if (page->_ranges.Capacity() > kPerPageSize || empty_default_pages >= 2u)
                {
                    discarded.push_back(std::move(*it));
                    it = _pages.erase(it);
                }
                else
                {
                    ++empty_default_pages;
                    ++it;
                }
            }
        }
        // The final shared references to discarded native pages are released after unlocking.
        return released;
    }

#if defined(_DEBUG)
    void GpuResourceManager::SetValidationAllocationFault(EValidationAllocationFault fault)
    {
        std::lock_guard lock(_mutex);
        _validation_allocation_fault = fault;
    }
#endif

    GpuResourceManager::Stats GpuResourceManager::CaptureStats() const
    {
        std::lock_guard lock(_mutex);
        Stats stats;
        stats._page_count = static_cast<u64>(_pages.size());
        stats._allocation_count = static_cast<u64>(_records.size());
        for (const auto &page: _pages)
        {
            stats._capacity_bytes += page->_ranges.Capacity();
            stats._available_bytes += page->_ranges.AvailableSize();
        }
        for (const auto &[id, record]: _records)
        {
            (void) id;
            if (record._token.expired()) ++stats._pending_count;
        }
        return stats;
    }
}// namespace Ailu::RHI::DX12
