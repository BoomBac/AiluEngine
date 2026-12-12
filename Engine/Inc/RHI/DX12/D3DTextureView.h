#pragma once

#include "RHI/Types/TextureView.h"
#include "RHI/DX12/D3DResource.h"
#include "RHI/DX12/DescriptorManager.h"
#include "Render/GpuResource.h"
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace Ailu::RHI::DX12
{
    struct NativeTextureViewDesc
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC _srv{};
        D3D12_UNORDERED_ACCESS_VIEW_DESC _uav{};
        D3D12_RENDER_TARGET_VIEW_DESC _rtv{};
        D3D12_DEPTH_STENCIL_VIEW_DESC _dsv{};
    };

    AILU_API const char *BuildTextureViewDesc(ID3D12Device *device, const TextureViewDesc &view, const TextureDesc &resource,
                                           NativeTextureViewDesc &native);

    struct D3DTextureViewInfo
    {
        ~D3DTextureViewInfo()
        {
            if (_cpu_alloc.DescriptorNum() != 0u) D3DDescriptorMgr::Get().Free(std::move(_cpu_alloc));
            if (_gpu_alloc.Page() != nullptr) D3DDescriptorMgr::Get().Free(std::move(_gpu_alloc));
        }
        ViewHandle _handle{};
        TextureViewDesc _desc{};
        TextureDesc _resource_desc{};
        NativeTextureViewDesc _native{};
        Microsoft::WRL::ComPtr<ID3D12Resource> _resource;
        CPUVisibleDescriptorAllocation _cpu_alloc;
        GPUVisibleDescriptorAllocation _gpu_alloc;
        D3D12_CPU_DESCRIPTOR_HANDLE _cpu_handle{};
        D3D12_GPU_DESCRIPTOR_HANDLE _gpu_handle{};
        std::uint8_t _view_type = 0;
    };

    // The resource wrapper owns its cache; entries borrow no caller memory and retain their exact physical resource.
    // Creation/hits are serialized. Resource replacement/clear happens at the existing RHI owner synchronization point.
    class AILU_API D3DTextureViewCache
    {
    public:
        explicit D3DTextureViewCache(bool force_hash_collisions = false) : _force_hash_collisions(force_hash_collisions) {}
        ~D3DTextureViewCache();
        D3DTextureViewInfo *GetOrCreate(ID3D12Device *device, const D3DResource &resource, const TextureDesc &resource_desc,
                                      Render::GpuResourceHandle owner, const TextureViewDesc &view, D3D12_CPU_DESCRIPTOR_HANDLE imported_attachment = {});
        D3DTextureViewInfo *Find(ViewHandle handle, const D3DResource &resource) const;
        bool Bind(ViewHandle handle, const D3DResource &resource, D3DCommandBuffer *cmd, std::uint16_t slot, bool compute);
        D3D12_CPU_DESCRIPTOR_HANDLE *TargetCPUHandle(ViewHandle handle, const D3DResource &resource, D3DCommandBuffer *cmd);
        void Clear();
        std::size_t Size() const;
    private:
        struct ViewIndexSlot
        {
            std::uint32_t _view_index = 0u;
            D3DTextureViewInfo *_view = nullptr;
            bool _occupied = false;
        };

        D3DTextureViewInfo *FindEntry(ViewHandle handle, const D3DResource &resource) const;
        void EnsureViewIndexCapacity(std::size_t entry_count);
        void InsertViewIndex(std::uint32_t view_index, D3DTextureViewInfo *view);
        mutable std::shared_mutex _mutex;
        std::unordered_multimap<std::size_t, std::unique_ptr<D3DTextureViewInfo>> _entries;
        std::vector<ViewIndexSlot> _views_by_index;
        std::size_t _indexed_view_count = 0u;
        bool _force_hash_collisions = false;
    };
}
