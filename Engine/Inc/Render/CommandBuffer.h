#pragma once
#ifndef __COMMAND_BUFFER__
#define __COMMAND_BUFFER__

#include "Framework/Math/ALMath.hpp"
#include "Render/CommandRecordingContext.h"
#include "Objects/Object.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Render/TextureTypes.h"
#include "Render/CoreType.h"
#include "RHI/Types/CommandTypes.h"
#include "ImageCapture/ImageCaptureTypes.h"
#include <mutex>
#include <tuple>
#include <functional>
#include <utility>
#include "Render/RenderGraph/RenderGraphFwd.h"

#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/CapturePassMetadata.h"
#endif

namespace Ailu::Render::FrameDebugger { class FrameCaptureWriter; }

namespace Ailu
{
    namespace RHI::DX12
    {
        class D3DContext;
    }

    namespace Render
    {
    enum class ECommandBufferType
    {
        kCommandBufTypeDirect = 0,
        kCommandBufTypeBundle = 1,
        kCommandBufTypeCompute = 2,
        kCommandBufTypeCopy = 3
        // D3D12_COMMAND_LIST_TYPE_DIRECT	= 0,
        // D3D12_COMMAND_LIST_TYPE_BUNDLE	= 1,
        // D3D12_COMMAND_LIST_TYPE_COMPUTE	= 2,
        // D3D12_COMMAND_LIST_TYPE_COPY	= 3,
        // D3D12_COMMAND_LIST_TYPE_VIDEO_DECODE	= 4,
        // D3D12_COMMAND_LIST_TYPE_VIDEO_PROCESS	= 5,
        // D3D12_COMMAND_LIST_TYPE_VIDEO_ENCODE	= 6
    };

    class Texture;
    class RenderTexture;
    class ComputeShader;
    class GpuResource;
    class RayTracingScene;
    class RayTracingGeometry;
    class RayTracingShader;

    class Render::RDG::RenderGraph;

    class RHICommandBuffer : public Object
    {
    public:
        explicit RHICommandBuffer(String name, ECommandBufferType type = ECommandBufferType::kCommandBufTypeDirect) : _cmd_type(type)
        {
            _name = std::move(name);
        };
        virtual ~RHICommandBuffer() {};
        virtual void Clear() {};
        /// @brief 释放录制期间登记的 GPU 资源强引用（仅在 GPU 完成该命令缓冲后调用）
        virtual void ReleaseTrackedResources() {};
        // Explicitly abandon an unsubmitted recording when returning it to the pool.
        virtual void CancelRecording() {};
        virtual bool IsReady() const { return true; }
        // Actual submitted fence required before reuse, or zero when no GPU completion is pending.
        virtual u64 GetCompletionFenceValue() const { return 0u; }
        virtual void UavBarrier() {}
        [[nodiscard]] ECommandBufferType GetCommandBufferType() const { return _cmd_type; }
        [[nodiscard]] bool IsExecuted() const { return _is_executed; }
        CommandRecordingContext &RecordingContext() { return _recording_context; }
        const CommandRecordingContext &RecordingContext() const { return _recording_context; }

#if AILU_ENABLE_FRAME_DEBUGGER
        void SetCaptureWriter(Render::FrameDebugger::FrameCaptureWriter *writer) { _capture_writer = writer; }
        Render::FrameDebugger::FrameCaptureWriter *CaptureWriter() const { return _capture_writer; }
#endif

    protected:
        bool _is_executed = false;
        CommandRecordingContext _recording_context;
#if AILU_ENABLE_FRAME_DEBUGGER
        Render::FrameDebugger::FrameCaptureWriter *_capture_writer = nullptr;
#endif

    private:
        ECommandBufferType _cmd_type;
    };
    class AILU_API RHICommandBufferPool
    {
    public:
        static void Init();
        static void Shutdown();
        static Ref<RHICommandBuffer> Get(const String &name = "", ECommandBufferType type = ECommandBufferType::kCommandBufTypeDirect);
        static void Release(Ref<RHICommandBuffer> &cmd);
        static void ReleaseCompletedTrackedResources();

    private:
        inline static const u16 kInitialPoolSize = 10u;
        inline static const u16 kMaximumPoolSize = 128u;
        Vector<std::tuple<bool, Ref<RHICommandBuffer>>> _cmd_buffers{};
        std::mutex _mutex;
    };

    class VertexBuffer;
    class GraphicsContext;
    class IndexBuffer;
    class ConstantBuffer;
    class Material;
    class Mesh;
    class GPUBuffer;
    struct GfxCommand;
    struct RenderFrameContext;
    class FrameAllocator;
    struct CBufferPrimitiveDrawData;
    struct CBufferPerObjectData;
    using ReadbackCallback = std::function<void(const u8*,u32)>;//also define in GfxCommand.h

    class AILU_API CommandBuffer : public Object
    {
        friend class ImageCaptureService;
        friend class RHI::DX12::D3DContext;

    public:
        CommandBuffer(String name);
        ~CommandBuffer() override;
        void SetRenderGraph(RDG::RenderGraph *render_graph);
        bool IsRenderGraphCommandBuffer() const;
        // Resource-only packets without standalone snapshot/temporary-RT sidecars may enter the upload Prelude.
        bool IsResourceUploadOnly() const;
        // Immutable recording metadata; a standalone recording has no submission frame.
        u64 SubmissionFrameId() const;
        const RenderFrameContext &FrameContext() const;
        /// @brief Record a callback for the active RHI command buffer on the backend recording thread.
        /// The callback is value-owned by the command packet and must not capture stack references.
        void RecordNativeCallback(std::function<void(RHICommandBuffer *)> callback);
#if AILU_ENABLE_FRAME_DEBUGGER
        void SetCapturePassMetadata(const Render::FrameDebugger::CapturePassMetadata &metadata);
        const Render::FrameDebugger::CapturePassMetadata &CapturePassMetadata() const { return _capture_pass_metadata; }
#endif
        void Clear();
        void ClearRenderTarget(Color color, f32 depth, u8 stencil);
        void ClearRenderTarget(Color c);
        void ClearRenderTarget(f32 depth, u8 stencil);
        void ClearRenderTarget(Color *colors, u16 num, f32 depth, u8 stencil);
        void ClearRenderTarget(Color *colors, u16 num);

        void SetRenderTarget(RenderTexture *color, RenderTexture *depth);
        /// <summary>
        /// 设置rendertarget，index用于cubemap或者texture array
        /// </summary>
        /// <param name="color"></param>
        /// <param name="index"></param>
        void SetRenderTarget(RenderTexture *color, u16 index = 0u);
        void SetRenderTarget(RenderTexture *color, RenderTexture *depth, u16 color_index, u16 depth_index);
        void SetRenderTargets(const Vector<RenderTexture *> &colors, RenderTexture* depth);
        void SetRenderTarget(RTHandle color, RTHandle depth);
        void SetRenderTarget(RTHandle color, u16 index = 0u);
        void SetRenderTargets(const Vector<RTHandle> &colors, RTHandle depth);
        void SetRenderTarget(RDG::RGHandle color, RDG::RGHandle depth);
        void SetRenderTargetReadOnlyDepth(RDG::RGHandle color, RDG::RGHandle depth);
        void SetRenderTarget(RDG::RGHandle color, u16 index = 0u);
        void SetRenderTargets(const Vector<RDG::RGHandle> &colors, RDG::RGHandle depth);
        /// @brief 立即生效
        /// @param tex
        /// @param action
        void SetRenderTargetLoadAction(RenderTexture *tex, ELoadStoreAction action);
        /// @brief 立即生效
        /// @param tex
        /// @param action
        void SetRenderTargetLoadAction(RTHandle handle, ELoadStoreAction action);
        void SetRenderTargetLoadAction(RDG::RGHandle handle, ELoadStoreAction action);

        void DrawIndexed(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat, u16 pass_index = 0u, u32 index_start = 0u, u32 index_num = 0u);
        void DrawInstanced(VertexBuffer *vb, ConstantBuffer *per_obj_cb, Material *mat, u16 pass_index, u16 instance_count);
        void DrawIndexedInstanced(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat,
                                  u16 pass_index, u32 instance_count, u32 start_instance = 0u, u32 index_start = 0u,
                                  u32 index_num = 0u);
        // Executes up to `max_command_count` D3D12_DRAW_INDEXED_ARGUMENTS entries from `arg_buffer`.
        // `count_buffer` optionally holds a GPU-written command count at `count_offset`; when null the fixed
        // `max_command_count` is executed without counter-buffer dependency.
        void DrawIndexedIndirect(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat,
                                 u16 pass_index, GPUBuffer *arg_buffer, u32 arg_offset = 0u,
                                 u32 max_command_count = 1u, GPUBuffer *count_buffer = nullptr,
                                 u32 count_offset = 0u);
        void DrawSceneMesh(VertexBuffer *vb, IndexBuffer *ib, Material *material, u16 submesh_index, u16 pass_index,
                           const CBufferPrimitiveDrawData &draw_data, u32 instance_count = 1u,
                           u32 variant_override_hash = UINT32_MAX);

        void SetViewport(Rect iewport);
        void SetScissorRect(Rect rect,u16 index = 0u);
        void SetStencilReference(u8 reference);

        RTHandle GetTempRT(u16 width, u16 height, String name, ERenderTargetFormat format, bool mipmap_chain, bool linear, bool random_access);
        void ReleaseTempRT(RTHandle handle);

        void Blit(RTHandle src, RTHandle dst, Material *mat = nullptr, u16 pass_index = 0u);
        void Blit(Texture *src, RenderTexture *dst, Material *mat = nullptr, u16 pass_index = 0u);
        void Blit(Texture *src, RenderTexture *dst, u16 src_view_index, u16 dst_view_index, Material *mat = nullptr, u16 pass_index = 0u);
        void Blit(RTHandle src, RenderTexture *dst, Material *mat = nullptr, u16 pass_index = 0u);
        void Blit(Texture *src, RTHandle dst, Material *mat = nullptr, u16 pass_index = 0u);
        void Blit(const RDG::RGHandle& src, const RDG::RGHandle& dst, Material *mat = nullptr, u16 pass_index = 0u);

        void DrawFullScreenQuad(Material *mat, u16 pass_index = 0u);

        void SetGlobalBuffer(const String &name, void *data, u64 data_size);
        void SetGlobalBuffer(const String &name, ConstantBuffer *buffer);
        void SetGlobalBuffer(const String &name, GPUBuffer *buffer);

        void SetGlobalTexture(const String &name, Texture *tex);
        void SetGlobalTexture(const String &name, Texture *tex, u16 view_index);
        void SetGlobalTexture(const String &name, RTHandle handle);

        void DrawMesh(Mesh *mesh, Material *material, const Matrix4x4f &world_matrix, u16 sub_mesh = 0u, u32 instance_count = 1u);
        void DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u32 instance_count = 1u);
        void DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u16 sub_mesh, u32 instance_count = 1u);
        void DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u16 sub_mesh, u16 pass_index, u32 instance_count);
        void DrawMesh(Mesh *mesh, Material *material, const Matrix4x4f &world_mat, u16 sub_mesh, u16 pass_index, u32 instance_count);
        void DrawMesh(Mesh *mesh, Material *material, const CBufferPerObjectData &per_obj_data, u16 sub_mesh, u16 pass_index, u32 instance_count);
        void DrawProcedural(Material *material, u16 pass_index, u32 vertex_count, u32 instance_count = 1u);
        void DrawProceduralIndirect(Material *material, u16 pass_index, GPUBuffer *arg_buffer, u32 arg_offset = 0u);

        void Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, u16 thread_group_x, u16 thread_group_y);
        void Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, u16 thread_group_x, u16 thread_group_y, u16 thread_group_z);
        void Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, GPUBuffer *arg_buffer, u16 arg_offset);
        void DispatchRays(RayTracingShader *shader, RayTracingScene *scene, u16 width, u16 height, u16 depth = 1u);

        void BuildAS(RayTracingScene* scene,bool is_update = false);
        void BuildAS(RayTracingGeometry* geometry,bool is_update = false);

        void BeginProfiler(const String &name);
        void EndProfiler();
        /// @brief 拷贝src的counter value到dst的目标位置，dst无需counter buffer
        /// @param src
        /// @param dst
        /// @param dst_offset
        void CopyCounterValue(GPUBuffer *src, GPUBuffer *dst, u32 dst_offset);

        void RequireState(GpuResource *res, EResourceState state, u32 sub_res = kTotalSubRes);
        void RequireAccess(GpuResource *res, const RHI::ResourceAccessDesc &access);
        void UavBarrier(GpuResource *res = nullptr);

        void ReadbackBuffer(GPUBuffer* buffer,bool is_counter,u32 size,ReadbackCallback callback);
        void DestroyGpuResource(GpuResource *resource);

        // Move out packet ownership for submission. The frontend can record new packets afterwards;
        // concurrent recording/submission of the same frontend is unsupported.
        Vector<GfxCommand *> TakeCommands();
        Ref<FrameAllocator> TakeSnapshotAllocator();
        Vector<Ref<GpuResource>> TakeResourceOwners();
        // Move-out temporary RTs whose pool leases can be released after GPU submission.
        Vector<RTHandle> TakeReleasedTempRTs();
        CommandRenderingStatesData TakeRenderingStatesData();
        void AddDrawSubmissionStats(const CommandRenderingStatesData &stats);
        // Read-only access to internal commands (for synchronous processing).
        const Vector<GfxCommand *> &GetCommands() const;

    private:
        void ProcessCommandsForImmediateRecording(GraphicsContext &context, RHICommandBuffer *recording);
        bool ReadbackTextureInternal(Texture *texture, const ImageCaptureTextureDesc &texture_desc,
                                     ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id,
                                     u32 capture_index, u64 engine_frame_index, ImageCaptureReadbackCallback callback);

        struct Impl;
        Impl *_impl;
#if AILU_ENABLE_FRAME_DEBUGGER
        Render::FrameDebugger::CapturePassMetadata _capture_pass_metadata;
#endif
    };

    class AILU_API CommandBufferPool
    {
    public:
        static void Init();
        static void Shutdown();
        static Ref<CommandBuffer> Get(const String &name = "");
        static void Release(Ref<CommandBuffer> &cmd);
        static void ReleaseAll();

    private:
        inline static const u16 kInitialPoolSize = 10u;
        u16 _cur_pool_size = kInitialPoolSize;
        std::vector<std::tuple<bool, Ref<CommandBuffer>>> _cmd_buffers{};
        std::mutex _mutex;
    };
}
}// namespace Ailu


#endif// !COMMAND_BUFFER__
