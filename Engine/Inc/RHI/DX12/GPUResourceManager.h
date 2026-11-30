#pragma once

#include "Framework/Common/FreeRangeAllocator.h"
#include <d3d12.h>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include <wrl/client.h>

namespace Ailu::RHI::DX12
{
    class GPUResourcePage;

    class AILU_API GpuResourceManager final
    {
        struct Token;

    public:
        struct AILU_API Allocation
        {
            Allocation() = default;
            Allocation(const Allocation &) = delete;
            Allocation &operator=(const Allocation &) = delete;
            Allocation(Allocation &&other) noexcept;
            Allocation &operator=(Allocation &&other) noexcept;
            void Reset() noexcept;
            std::shared_ptr<void> Lease() const noexcept { return _token; }
            bool IsExclusivelyOwned() const noexcept { return _token && _token.use_count() == 1; }
            ID3D12Resource *NativeResource() const noexcept;

            u64 _page_id = 0u, _allocation_id = 0u;
            u64 _offset = 0u, _size = 0u;
            void *_cpu_ptr = nullptr;
            D3D12_GPU_VIRTUAL_ADDRESS _gpu_ptr = 0u;

        private:
            friend class GpuResourceManager;
            std::shared_ptr<Token> _token;
        };
        struct Stats
        {
            u64 _page_count = 0u, _capacity_bytes = 0u, _available_bytes = 0u;
            // Allocation count includes pending ranges; pending means expired token, not yet collected.
            u64 _allocation_count = 0u, _pending_count = 0u;
        };
        static constexpr u64 kPerPageSize = 2097152u;

        explicit GpuResourceManager(ID3D12Device *device);
        ~GpuResourceManager();
        GpuResourceManager(const GpuResourceManager &) = delete;
        GpuResourceManager &operator=(const GpuResourceManager &) = delete;
        static void Init();
        static void Shutdown();
        static GpuResourceManager *Get();
        Allocation Allocate(u64 size = 1024u, D3D12_HEAP_TYPE type = D3D12_HEAP_TYPE_UPLOAD, u64 alignment = 256u);
        void Free(Allocation &&handle) noexcept;
        ID3D12Resource *NativeResource(const Allocation &handle) const noexcept;
        u64 ReleaseSpace();
        Stats CaptureStats() const;
#if defined(_DEBUG)
        enum class EValidationAllocationFault : u32
        {
            kNone,
            kBeforeNativeCreate,
            kBeforeMap,
            kBeforeRecord
        };
        // One-shot rollback injection for a local test manager; not a real device-OOM observation.
        void SetValidationAllocationFault(EValidationAllocationFault fault);
#endif

    private:
        struct Record
        {
            std::weak_ptr<Token> _token;
            std::shared_ptr<GPUResourcePage> _page;
            AllocationRange _range;
        };
        u64 CollectExpiredLocked();

        Microsoft::WRL::ComPtr<ID3D12Device> _device;
        mutable std::mutex _mutex;
        std::vector<std::shared_ptr<GPUResourcePage>> _pages;
        std::map<u64, Record> _records;
        u64 _next_page_id = 1u, _next_allocation_id = 1u;
#if defined(_DEBUG)
        EValidationAllocationFault _validation_allocation_fault = EValidationAllocationFault::kNone;
#endif
    };
}// namespace Ailu::RHI::DX12
