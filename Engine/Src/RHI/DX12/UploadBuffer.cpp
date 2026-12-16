#include "Framework/Common/Log.h"
#include "RHI/DX12/UploadBuffer.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/dxhelper.h"
#include "pch.h"
#include <limits>
#include <cstdlib>
#include <string_view>
#include <stdexcept>
using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    namespace
    {
        bool TryAlignUpload(size_t value, size_t alignment, size_t &aligned)
        {
            if (alignment == 0u || (alignment & (alignment - 1u)) != 0u || value > std::numeric_limits<size_t>::max() - (alignment - 1u))
                return false;
            aligned = (value + alignment - 1u) & ~(alignment - 1u);
            return true;
        }


    }

#pragma region UploadBuffer
    UploadBuffer::UploadBuffer(const String &name, u64 page_size) : m_PageSize(page_size)
    {
        if (page_size == 0u || page_size > std::numeric_limits<size_t>::max()) throw std::invalid_argument("Invalid upload page size");
        _name = name;
        SetCreatedFence(0u);
    }

    UploadBuffer::Allocation UploadBuffer::Allocate(size_t sizeInBytes, size_t alignment)
    {
        size_t aligned_size = 0u;
        if (sizeInBytes == 0u || !TryAlignUpload(sizeInBytes, alignment, aligned_size))
            throw std::invalid_argument("Invalid or overflowing upload size/alignment");
        if (aligned_size > m_PageSize)
        {
            auto large_page = CreateLargePage(sizeInBytes, alignment);
            Allocation allocation{};
            const bool allocated = large_page->Allocate(sizeInBytes, alignment, allocation);
            AL_ASSERT(allocated);
            return allocation;
        }

        for (;;)
        {
            auto current_page = m_CurrentPage.load(std::memory_order_acquire);
            if (!current_page || !current_page->HasSpace(sizeInBytes, alignment))
            {
                current_page = RequestPage();
                m_CurrentPage.store(current_page, std::memory_order_release);
            }

            Allocation allocation{};
            if (current_page->Allocate(sizeInBytes, alignment, allocation))
                return allocation;

            std::shared_ptr<Page> expected_page = current_page;
            m_CurrentPage.compare_exchange_strong(expected_page, std::shared_ptr<Page>{},
                                                  std::memory_order_acq_rel, std::memory_order_acquire);
        }
    }
    std::shared_ptr<UploadBuffer::Page> UploadBuffer::RequestPage()
    {
        std::lock_guard lock(m_PagePoolMutex);
        std::shared_ptr<Page> page;

        if (!m_AvailablePages.empty())
        {
            page = m_AvailablePages.front();
            m_AvailablePages.pop_front();
        }
        else
        {
            page = std::make_shared<Page>(_name, m_PageSize);
            m_PagePool.push_back(page);
        }

        return page;
    }
    std::shared_ptr<UploadBuffer::Page> UploadBuffer::CreateLargePage(size_t sizeInBytes, size_t alignment)
    {
        std::lock_guard lock(m_PagePoolMutex);
        size_t page_size = 0u;
        if (!TryAlignUpload(sizeInBytes, alignment, page_size)) throw std::invalid_argument("Upload page alignment overflows");
        auto page = std::make_shared<Page>(std::format("{}_Large_{}", _name, m_LargePagePool.size()), page_size);
        m_LargePagePool.push_back(page);
        return page;
    }
    void UploadBuffer::Reset()
    {
        std::lock_guard lock(m_PagePoolMutex);
        m_CurrentPage.store(std::shared_ptr<Page>{}, std::memory_order_release);
        // Reset all available pages.
        m_AvailablePages = m_PagePool;
        // 大页的GPU资源只能延迟一个周期释放：Reset() 虽然在该槽位fence等待之后调用，
        // 但调用后当前帧立刻会重新提交引用新大页的命令，直接析构会让仍在执行中的
        // ID3D12Resource 被 final-release（D3D12 OBJECT_DELETED_WHILE_STILL_IN_USE）。
        m_RetirePages.clear();
        m_RetirePages.swap(m_LargePagePool);

        for (auto page: m_AvailablePages)
        {
            // Reset the page for new allocations.
            page->Reset();
        }
    }

    void UploadBuffer::ReleaseCompletedPages()
    {
        std::lock_guard lock(m_PagePoolMutex);
        m_CurrentPage.store(std::shared_ptr<Page>{}, std::memory_order_release);
        m_LargePagePool.clear();
        m_RetirePages.clear();
        // Preserve the existing small-page high-water reuse policy; only completed large allocations stop carrying history.
        m_AvailablePages = m_PagePool;
        for (const auto &page : m_AvailablePages)
        {
            page->Reset();
        }
    }

    UploadBuffer::Stats UploadBuffer::CaptureStats() const
    {
        std::lock_guard lock(m_PagePoolMutex);
        Stats stats;
        stats._page_pool_count = static_cast<u64>(m_PagePool.size());
        stats._available_page_count = std::min<u64>(stats._page_pool_count, static_cast<u64>(m_AvailablePages.size()));
        stats._in_use_page_count = stats._page_pool_count - stats._available_page_count;
        // Iterate m_PagePool only; m_AvailablePages holds aliases into the same Page instances.
        for (const auto &page : m_PagePool)
        {
            if (!page)
                continue;
            stats._page_pool_capacity_bytes += static_cast<u64>(page->PageSize());
            stats._page_pool_used_bytes += static_cast<u64>(page->UsedBytes());
        }
        stats._large_page_count = static_cast<u64>(m_LargePagePool.size());
        for (const auto &page : m_LargePagePool)
        {
            if (!page)
                continue;
            stats._large_page_capacity_bytes += static_cast<u64>(page->PageSize());
            stats._large_page_used_bytes += static_cast<u64>(page->UsedBytes());
        }
        stats._retire_page_count = static_cast<u64>(m_RetirePages.size());
        for (const auto &page : m_RetirePages)
        {
            if (page)
                stats._retire_page_bytes += static_cast<u64>(page->PageSize());
        }
        return stats;
    }
    void UploadBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams& params)
    {
        if (rhi_cmd == nullptr)
            return;
        GpuResource::BindImpl(rhi_cmd, params);
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        if (d3dcmd == nullptr)
            return;
        auto dxcmd = d3dcmd->NativeCmdList();
        const D3D12_GPU_VIRTUAL_ADDRESS gpu_address = params._params._ub_binder._gpu_ptr;
        // GPU地址由绑定方通过 _addi_info 传入：为0或调试填充值时说明绑定信息没送到，
        // 直接下发会被调试层判为 SET_ROOT_CONSTANT_BUFFER_VIEW_INVALID 并中断。
        if (!D3DCommandBuffer::IsRootViewAddressValid(gpu_address))
        {
            LOG_ERROR("[DX12] UploadBuffer::BindImpl rejected {} slot {} address {:#x} (compute={})",
                      Name(), params._slot, static_cast<u64>(gpu_address), params._is_compute_pipeline);
            return;
        }
        if (params._is_compute_pipeline)
            dxcmd->SetComputeRootConstantBufferView(params._slot, gpu_address);
        else
            d3dcmd->SetGraphicsRootConstantBufferView(params._slot, gpu_address);
    }
    UploadBuffer::Page::Page(const String &name, size_t sizeInBytes)
        : m_PageSize(sizeInBytes), m_Offset(0), m_CPUPtr(nullptr), m_GPUPtr(D3D12_GPU_VIRTUAL_ADDRESS(0))
    {

        auto device = static_cast<D3DContext *>(g_pGfxContext)->GetDevice();
        const ::Ailu::RHI::BufferDesc desc{m_PageSize, EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload};
        const char *diagnostics = std::getenv("AILU_DX12_UPLOAD_DIAGNOSTICS");
        if (diagnostics != nullptr && std::string_view(diagnostics) == "1")
        {
            const auto budget = static_cast<D3DContext *>(g_pGfxContext)->QueryDxgiVideoMemoryStats();
            LOG_INFO("[DX12UploadPageCreate] owner='{}' requested_bytes={} dxgi_available={} local_usage={} local_budget={} "
                     "nonlocal_usage={} nonlocal_budget={}", name, m_PageSize, budget._available,
                     budget._local_current_usage_bytes, budget._local_budget_bytes, budget._non_local_current_usage_bytes,
                     budget._non_local_budget_bytes);
        }
        const auto result = CreateCommittedBuffer(device, desc, m_d3d12Resource.GetAddressOf());
        if (!result)
        {
            static_cast<D3DContext *>(g_pGfxContext)->ReportDeviceRemoved(
                result._native_result, "ID3D12Device::CreateCommittedResource(UploadBuffer::Page)");
            throw std::runtime_error(result._error != nullptr ? result._error : "Upload page allocation failed");
        }

        m_GPUPtr = m_d3d12Resource->GetGPUVirtualAddress();
        const D3D12_RANGE no_read{0u, 0u};
        ThrowIfFailed(m_d3d12Resource->Map(0, &no_read, &m_CPUPtr));
        SetDebugResourceName(m_d3d12Resource.Get(), name);
    }
    UploadBuffer::Page::~Page()
    {
        m_d3d12Resource->Unmap(0, nullptr);
        m_CPUPtr = nullptr;
        m_GPUPtr = D3D12_GPU_VIRTUAL_ADDRESS(0);
    }
    bool UploadBuffer::Page::HasSpace(size_t sizeInBytes, size_t alignment) const
    {
        size_t aligned_size = 0u, aligned_offset = 0u;
        return TryAlignUpload(sizeInBytes, alignment, aligned_size) &&
               TryAlignUpload(m_Offset.load(std::memory_order_acquire), alignment, aligned_offset) && aligned_offset <= UINT32_MAX &&
               aligned_offset <= m_PageSize && aligned_size <= m_PageSize - aligned_offset;
    }
    bool UploadBuffer::Page::Allocate(size_t size_in_bytes, size_t alignment, Allocation &allocation)
    {
        if (!HasSpace(size_in_bytes, alignment))
        {
            return false;
        }

        size_t alignedSize = AlignTo(size_in_bytes, alignment);
        size_t alignedOffset = m_Offset.load(std::memory_order_relaxed);
        constexpr u32 kMaxCompareExchangeRetries = 64u;
        bool allocated = false;
        for (u32 retry = 0u; retry < kMaxCompareExchangeRetries; ++retry)
        {
            if (!TryAlignUpload(alignedOffset, alignment, alignedOffset) || alignedOffset > UINT32_MAX ||
                alignedOffset > m_PageSize || alignedSize > m_PageSize - alignedOffset)
                return false;
            if (m_Offset.compare_exchange_strong(alignedOffset, alignedOffset + alignedSize,
                                                 std::memory_order_acq_rel, std::memory_order_relaxed))
            {
                allocated = true;
                break;
            }
        }

        if (!allocated)
            return false;

        allocation.CPU = static_cast<u8 *>(m_CPUPtr) + alignedOffset;
        allocation.GPU = m_GPUPtr + alignedOffset;
        allocation._size = alignedSize;
        allocation._offset = static_cast<u32>(alignedOffset);
        allocation._page_res = m_d3d12Resource.Get();
        return true;
    }
    void UploadBuffer::Page::Reset()
    {
        m_Offset.store(0u, std::memory_order_release);
    }
#pragma endregion

#pragma region ReadbackBufferPool
    ReadbackBufferPool::ReadbackBufferPool(ID3D12Device *device) : _device(device) ,_total_used(0u){}

    ReadbackBufferPool::Lease ReadbackBufferPool::Acquire(u64 size, u64 current_frame)
    {
        if (size == 0u)
            throw std::invalid_argument("Readback buffer size must be nonzero");
        std::unique_lock lock(_mutex);
        auto lease = std::make_shared<char>();
        for (auto &buf: _buffers)
        {
            if (buf._size >= size && buf._lease.expired())
            {
                buf._last_used_frame = current_frame;
                buf._lease = lease;
                return {buf._resource, std::move(lease)};
            }
        }
        ComPtr<ID3D12Resource> resource;
        const ::Ailu::RHI::BufferDesc desc{size, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback};
        const auto result = CreateCommittedBuffer(_device, desc, resource.GetAddressOf());
        if (!result) throw std::runtime_error(result._error != nullptr ? result._error : "Readback buffer allocation failed");
        SetDebugResourceName(resource.Get(), std::format("ReadbackBuffer_{}", _buffers.size()));
        _total_used += size;
        _buffers.push_back({resource, size, current_frame, lease});
        return {resource, std::move(lease)};
    }

    void ReadbackBufferPool::Tick(u64 current_frame)
    {
        std::lock_guard lock(_mutex);
        if (_total_used > kMaxStaleBufferSize)
        {
            u64 old_size = _buffers.size(),old_data_size = _total_used;
            std::erase_if(_buffers, [this,current_frame](const Buffer &buf) {
                bool should_release = buf._lease.expired() && current_frame >= buf._last_used_frame &&
                                      (current_frame - buf._last_used_frame) > kMaxStaleFrameCount;
                if (should_release)
                    _total_used -= buf._size;
                return should_release;
            });
            LOG_WARNING("ReadbackBufferPool::Tick: Release {} readback buffer with {} byte.", old_size - _buffers.size(),old_data_size - _total_used);
        }
    }

    ReadbackBufferPool::Stats ReadbackBufferPool::CaptureStats() const
    {
        std::lock_guard lock(_mutex);
        Stats stats;
        stats._total_count = static_cast<u64>(_buffers.size());
        stats._capacity_bytes = _total_used;
        for (const auto &buf : _buffers)
        {
            if (!buf._lease.expired())
            {
                ++stats._in_use_count;
                stats._used_bytes += buf._size;
            }
            else
            {
                ++stats._cached_count;
            }
        }
        return stats;
    }
#pragma endregion
}// namespace Ailu
