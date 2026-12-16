#pragma once
#ifndef __FRAME_RESOURCE_H__
#define __FRAME_RESOURCE_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Objects/Object.h"
#include "CoreType.h"
#include "Render/GpuHandle.h"
#include "RendererAPI.h"
#include <memory>
#include <mutex>
#include <atomic>
#include <stdexcept>
#include <type_traits>
#include "generated/GpuResource.gen.h"
namespace Ailu::Render
{
    class GpuResource;
    struct BufferDataVersion;
    struct NativeHandle
    {
        RendererAPI::ERenderAPI _type = RendererAPI::ERenderAPI::kNone;
        void* _res = nullptr;

        template<typename T>
        T* As() const
        {
            return reinterpret_cast<T*>(_res);
        }

        explicit operator bool() const
        {
            return _res != nullptr;
        }
    };

    class VertexBufferLayout;
    struct BindParams
    {
        u16 _slot = 0u;
        u16 _register = 0u;
        bool _is_compute_pipeline = false;
        bool _is_random_access = false;
        union
        {
            struct
            {
                u32 _view_idx;
                u32 _sub_res;
            } _texture_binder;
            struct
            {
                const VertexBufferLayout* _layout;
            } _vb_binder;
            struct
            {
                u64 _gpu_ptr;
            } _ub_binder;
            struct
            {
                u64 _is_uav;
            } _buffer_binder;
        } _params;
    };
    // 热路径上按值传递，且 _ub_binder._gpu_ptr 直接当作根CBV地址使用：
    // 一旦被意外的 pack 指令改变布局，两者都会静默出错。
    static_assert(sizeof(BindParams) == 16u, "BindParams layout must stay packed-free");
    struct UploadParams
    {
        virtual ~UploadParams() = default;
    };

    struct BuildParams
    {
        virtual ~BuildParams() = default;
        bool _is_update = false;
    };

    class RHICommandBuffer;

    class GraphicsContext;
    ACLASS()
    class AILU_API GpuResource : public Object
    {
        GENERATED_BODY()
    public:
        static u64 TotalMemSize() { return s_total_mem_size.load(std::memory_order_relaxed); }
    public:
        GpuResource();
        virtual ~GpuResource() override;
        [[nodiscard]] ObjectId AllocationOwnerId() const noexcept;
        bool SetAllocationOwnerId(ObjectId owner_id) noexcept;
        void FreezeAllocationOwner() const noexcept;
        virtual void RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res = kTotalSubRes)
        {
            AL_ASSERT(rhi_cmd != nullptr);
        }
        virtual void UavBarrier(RHICommandBuffer *rhi_cmd)
        {
            AL_ASSERT(rhi_cmd != nullptr);
        }
        virtual NativeHandle NativeResource() {AL_ASSERT(true); return {};}
        void Apply();
        void ApplySync();
        void Upload(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params);
        void Bind(RHICommandBuffer* rhi_cmd, const BindParams& params);
        u64 GetSize() const { return _mem_size.load(std::memory_order_relaxed); }
        using Object::Name;
        void Name(const String &value) override;
        [[nodiscard]] String NameSnapshot() const;
        [[nodiscard]] std::unique_lock<std::recursive_mutex> LockMetadata() const { return std::unique_lock(_resource_mutation_mutex); }
        u64 UploadRevision() const { return _upload_revision.load(std::memory_order_acquire); }
        // 热路径按绑定逐项查询物化数据版本；用虚函数替代 dynamic_cast<GPUBuffer*>。
        virtual const BufferDataVersion *CurrentBufferDataVersion() const { return nullptr; }
        GpuResourceHandle Handle() const { return _handle; }
        template<typename tag_t>
        GpuHandle<tag_t> TypedHandle() const { return {_handle._index, _handle._generation}; }
        void SetHandle(GpuResourceHandle handle) { _handle = handle; }
        void SetCreatedFence(u64 fence);
        u64 BeginCreation();
        void CompleteCreation(u64 revision, u64 fence);
        EGpuResType GetResourceType() const {return _res_type;}
        bool IsReady();
        // Zero means ready; max means not submitted. Only wait on a real submitted creation fence.
        u64 CreationFence() const { return _created_fence.load(std::memory_order_acquire); }
        u64 CreateFrame() const { return _create_frame; }
        u64 LastUsedFrame() const { return _last_used_frame.load(std::memory_order_relaxed); }
        void TouchUsageFrame(u64 frame)
        {
            if (_last_used_frame.load(std::memory_order_relaxed) != frame)
                _last_used_frame.store(frame, std::memory_order_relaxed);
        }
    public:
        //GpuResUsageTrack _usage_track;
    protected:
        virtual void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params){};
        virtual void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params);
    protected:
        inline static std::atomic<u64> s_total_mem_size{0u};
        std::atomic<u64> _mem_size{0u};
        std::atomic<u64> _accounted_mem_size{0u};
        std::atomic<u64> _created_fence{~u64(0)};
        std::mutex _creation_mutex;
        u64 _creation_revision = 0u;
        mutable std::recursive_mutex _resource_mutation_mutex;
        u64 _create_frame = 0u;
        std::atomic<u64> _last_used_frame{0u};
        GpuResourceHandle _handle;
        // 必须显式初始化：未初始化时 GetResourceType() 会返回调试填充值，
        // 依赖资源类型分派的逻辑（例如常量缓冲绑定）会随之走错分支。
        EGpuResType _res_type = EGpuResType::kBuffer;
        std::atomic<u64> _upload_revision{0u};
        mutable std::mutex _allocation_owner_mutex;
        ObjectId _allocation_owner_override = kInvalidObjectId;
        mutable bool _allocation_owner_frozen = false;
    };

    namespace Detail
    {
        AILU_API GpuResourceHandle AddGpuResource(std::unique_ptr<GpuResource> resource);
        AILU_API void ReleaseGpuResource(GpuResourceHandle handle);
        AILU_API bool PublishGpuResourceHandle(GpuResourceHandle handle);
    }

    template<typename resource_t>
    Ref<resource_t> AdoptGpuResource(resource_t *resource)
    {
        static_assert(std::is_base_of_v<GpuResource, resource_t>);
        if (resource == nullptr)
            return nullptr;

        const GpuResourceHandle handle = Detail::AddGpuResource(std::unique_ptr<GpuResource>(resource));
        return Ref<resource_t>(resource, [handle](resource_t *)
        {
            Detail::ReleaseGpuResource(handle);
        });
    }

    template<typename resource_t>
    Ref<resource_t> PublishGpuResource(Ref<resource_t> resource)
    {
        static_assert(std::is_base_of_v<GpuResource, resource_t>);
        if (resource != nullptr && !Detail::PublishGpuResourceHandle(resource->Handle()))
            throw std::logic_error("GPU resource wrapper publication failed");
        return resource;
    }
}// namespace Ailu

#endif// !FRAME_RESOURCE_H__
