#ifndef __UOLOAD_BUFFER__
#define __UOLOAD_BUFFER_
#pragma once
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include <deque>
#include <memory>
#include <mutex>
#include <atomic>
#include <stdexcept>
#include <wrl.h>

#include "Ext/d3dx12.h"
#include "Render/GpuResource.h"

namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;

#define _2MB 2097152u
    class AILU_API UploadBuffer : public Render::GpuResource
    {
    public:
        // Use to upload data to the GPU
        struct Allocation
        {
            void *CPU;
            D3D12_GPU_VIRTUAL_ADDRESS GPU;
            u64 _size;
            u32 _offset;
            ID3D12Resource *_page_res;
            void SetData(const void *data, u64 data_size)
            {
                if (data_size > _size || (data_size != 0u && (data == nullptr || CPU == nullptr)))
                    throw std::invalid_argument("Upload data exceeds allocation or has a null source/destination");
                if (data_size != 0u) memcpy(CPU, data, data_size);
            }
        };
        struct Stats
        {
            u64 _page_pool_count = 0u;
            u64 _available_page_count = 0u;
            u64 _in_use_page_count = 0u;
            u64 _page_pool_used_bytes = 0u;
            u64 _page_pool_capacity_bytes = 0u;
            u64 _large_page_count = 0u;
            u64 _large_page_used_bytes = 0u;
            u64 _large_page_capacity_bytes = 0u;
            u64 _retire_page_count = 0u;
            u64 _retire_page_bytes = 0u;
        };

        explicit UploadBuffer(const String &name, u64 page_size = _2MB);
        u64 GetPageSize() const { return m_PageSize; }
        Allocation Allocate(size_t sizeInBytes, size_t alignment);
        void Reset();
        // Owner must prove completion or explicit abandonment of every consumer; this is not a fence wait.
        void ReleaseCompletedPages();
        Stats CaptureStats() const;
        Render::NativeHandle NativeResource() final
        {
            auto current_page = m_CurrentPage.load(std::memory_order_acquire);
            return {Render::RendererAPI::ERenderAPI::kDirectX12, current_page ? current_page->NativeResource() : nullptr};
        }
        void BindImpl(Render::RHICommandBuffer *rhi_cmd, const Render::BindParams& params) final;

    private:
        struct Page
        {
        public:
            Page(const String &name, u64 byte_size);
            ~Page();
            bool HasSpace(u64 byte_size, u64 alignment) const;
            bool Allocate(size_t size_in_bytes, size_t alignment, Allocation &allocation);
            void Reset();
            ID3D12Resource *NativeResource() const { return m_d3d12Resource.Get(); }
            size_t PageSize() const { return m_PageSize; }
            size_t UsedBytes() const { return m_Offset.load(std::memory_order_acquire); }

        private:
            ComPtr<ID3D12Resource> m_d3d12Resource;
            void *m_CPUPtr;
            D3D12_GPU_VIRTUAL_ADDRESS m_GPUPtr;
            size_t m_PageSize;
            std::atomic<size_t> m_Offset;
        };
        using PagePool = std::deque<std::shared_ptr<Page>>;
        // Request a page from the pool of available pages
        // or create a new page if there are no available pages.
        std::shared_ptr<Page> RequestPage();
        std::shared_ptr<Page> CreateLargePage(size_t sizeInBytes, size_t alignment);
        PagePool m_PagePool;
        PagePool m_AvailablePages;
        PagePool m_LargePagePool;
        // 大页在上一个使用周期提交的GPU工作可能仍在执行：Reset() 时先移入待回收队列，
        // 下一次 Reset()（此时该槽位fence已等待完成）再析构，保证不会在GPU使用中释放资源
        PagePool m_RetirePages;
        std::atomic<std::shared_ptr<Page>> m_CurrentPage;
        mutable std::mutex m_PagePoolMutex;
        // The size of each page of memory.
        size_t m_PageSize;
    };

    class AILU_API ReadbackBufferPool
    {
    public:
        struct Lease
        {
            ComPtr<ID3D12Resource> _resource;
            std::shared_ptr<void> _owner;
            ID3D12Resource *Get() const { return _resource.Get(); }
            ID3D12Resource *operator->() const { return _resource.Get(); }
        };

        struct Stats
        {
            u64 _total_count = 0u;
            u64 _in_use_count = 0u;
            u64 _cached_count = 0u;
            u64 _used_bytes = 0u;
            u64 _capacity_bytes = 0u;
        };

        ReadbackBufferPool(ID3D12Device *device);
        Lease Acquire(u64 size, u64 current_frame);
        void Tick(u64 current_frame);
        Stats CaptureStats() const;

    private:
        //16 mb
        static constexpr u64 kMaxStaleBufferSize = 1024 * 1024 * 16;
        static constexpr u16 kMaxStaleFrameCount = 2u;
        struct Buffer
        {
            ComPtr<ID3D12Resource> _resource;
            u64 _size;
            u64 _last_used_frame;
            std::weak_ptr<void> _lease;
        };
        ID3D12Device *_device;
        Vector<Buffer> _buffers;
        u64 _total_used;
        mutable std::mutex _mutex;
    };
}// namespace Ailu::RHI::DX12
#endif
