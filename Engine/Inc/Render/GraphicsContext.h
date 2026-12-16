#pragma once
#include "Assets/AssetRef.h"
#ifndef __GFX_CONTEXT_H__
#define __GFX_CONTEXT_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "RHI/Types/Sampler.h"
#include "Render/RenderFrameContext.h"
#include <functional>
#include <optional>

namespace Ailu::RHI { class RHIDevice; class RHIQueue; class RHISwapchain; }

namespace Ailu
{
    class IGPUTimer;
    class Object;
    class Window;
    namespace Render
    {
        class CommandBuffer;
        class GpuCommandWorker;
        class GpuResource;
        class RenderPipeline;
        class Shader;
        class ComputeShader;
        class RayTracingShader;
        class RHICommandBuffer;
        class GraphicsServices;
        struct SamplerDesc;
        struct GfxCommand;
        struct ImGuiFramePayload;
        struct SubmitParams;
        struct SubmissionProtocolSnapshot;
        struct UploadParams;
        enum class ESubmissionSerializationReason : u8 { kNone, kSingleThread, kFrameDebugger, kBackendCapture };
        struct SubmissionModeState
        {
            u32 _requested_capacity = 1u;
            u32 _effective_capacity = 1u;
            ESubmissionSerializationReason _serialization_reason = ESubmissionSerializationReason::kNone;
            u64 _transition_count = 0u;
            u64 _drain_ns = 0u; // Cumulative CPU transition drain time; no GPU-idle wait is implied.
            u64 _special_drain_count = 0u, _special_drain_ns = 0u; // Diagnostic finite drains and pause acquisition waits.
        };
        class AILU_API GraphicsContext
        {
            friend class GpuCommandWorker;

        public:
            static void InitGlobalContext(const Path &pso_library_root, bool pso_cache_writable);
            static void FinalizeGlobalContext();
            static GraphicsContext &Get();
            void SetMipmapShader(AssetRef<ComputeShader> shader) { _mipmap_shader = std::move(shader); }
            AssetHandle<ComputeShader> MipmapShaderHandle() const { return _mipmap_shader.Handle(); }
            AssetRef<ComputeShader> MipmapShaderReference() const { return _mipmap_shader; }
            Ref<ComputeShader> MipmapShader() const;
            GraphicsContext();
            virtual ~GraphicsContext();
            virtual RHI::RHIDevice &Device() = 0;
            virtual RHI::RHIQueue &Queue() = 0;
            virtual RHI::RHISwapchain &Swapchains() = 0;
            virtual GraphicsServices &Services() = 0;
            virtual u32 GetSamplerIndex(const SamplerDesc &desc) = 0;
            virtual RHI::SamplerHandle GetOrCreateSampler(const RHI::SamplerDesc &desc) = 0;
            virtual const RHI::SamplerCapabilities &GetSamplerCapabilities() const = 0;
            // Compatibility binding bridge until M10 migrates shader indices to sampler bindings.
            virtual u32 GetSamplerIndex(RHI::SamplerHandle handle) const = 0;
            virtual void Init() = 0;
            virtual void Present() = 0;
            virtual void EndFrame() = 0;
            virtual u64 GetPresentCount() const = 0;
            virtual u32 GetSwapchainCount() const = 0;
            virtual void SetMultiThreadRendering(bool enabled);
            virtual void RegisterWindow(Window* window) = 0;
            virtual void UnRegisterWindow(Window* window) = 0;
            virtual u64 GetFenceValueGPU() = 0;
            virtual u64 GetFenceValueCPU() const = 0;
            // Diagnostic only; callers release pool/descriptor locks before invoking backend device-removal reporting.
            virtual void ReportDeviceRemoval(const char *operation);
            virtual void SetSubmissionGpuTimingEnabled(bool enabled);
            virtual void CollectSubmissionGpuTimings(bool wait_for_pending = false);
            /// @brief 帧内异步提交；主线程帧外的独立非上传命令即时录制并提交，不等待 GPU 完成。
            /// @param cmd
            virtual void ExecuteCommandBuffer(Ref<CommandBuffer> &cmd);
            /// @brief 在主线程执行立即命令
            /// @param cmd
            virtual void ExecuteCommandBufferSync(Ref<CommandBuffer> &cmd) = 0;
            virtual void WaitForGpu() = 0;
            virtual void WaitForFence(u64 fence_value) = 0;
            virtual u64 GetFrameCount() const = 0;
            virtual void CreateResource(GpuResource *res) = 0;
            virtual void CreateResource(GpuResource *res, UploadParams *params) = 0;
            virtual void CreateResourceSync(GpuResource *res) = 0;
            virtual void CreateResourceSync(GpuResource *res, UploadParams *params) = 0;
            virtual void ReadBack(GpuResource *res, u8 *data, u32 size) = 0;
            virtual void ReadBackAsync(GpuResource *res, std::function<void(u8 *)> callback) = 0;
            virtual void ProcessGpuCommand(GfxCommand *cmd, RHICommandBuffer *cmd_buffer) = 0;
            /// 在主线程提交一个立即执行的 gfx command
            virtual void SubmitGpuCommandSync(GfxCommand *cmd) = 0;
            /// @brief 提交一个shader异步编译任务
            /// @param obj
            virtual void CompileShaderAsync(Shader *shader) = 0;
            /// @brief 提交一个compute shader异步编译任务
            /// @param obj
            virtual void CompileShaderAsync(ComputeShader *shader) = 0;
            /// @brief 提交一个ray tracing shader异步编译任务
            /// @param obj
            virtual void CompileShaderAsync(RayTracingShader *shader) = 0;
            void SubmitShaderUpdate(Object *obj);
            // Owner-thread ordered CPU drain; preserves the open frame and does not wait for GPU idle.
            void FlushPendingCommands();
            // Main owner reserves the identity before setup; Begin retains the existing streaming admission boundary.
            u64 ReserveSubmissionFrame();
            void CancelSubmissionFrameReservation(u64 frame_id) noexcept;
            void SetSubmissionFrameCapacity(u32 capacity);
            u32 SubmissionFrameCapacity() const;
            u32 RequestedSubmissionFrameCapacity() const;
            SubmissionModeState CaptureSubmissionModeState() const;
            SubmissionProtocolSnapshot CaptureSubmissionProtocolSnapshot() const;
            void BindSubmissionFrameResource(FrameResource *frame_resource);
            bool IsFrontendOwnerThread() const;
            bool HasProducingFrame() const;
            u64 GetProducingFrameId() const;
            const RenderFrameContext &GetProducingFrameContext() const;
            u64 LastSubmissionFrameId() const;
            void BeginSubmissionFrame(u64 frame_id);
            void SealSubmissionFrame();
            void WaitForSubmissionFrame(u64 frame_id);
            void DrainSubmissionFrames(u32 diagnostic_reason = 4u);
            bool HasOutstandingSubmissionFrames() const;
            bool IsSubmissionFrameAdmitted(u64 frame_id) const;
            bool IsSubmissionFrameSealed(u64 frame_id) const;
            void NotifyLegacyWorkerFrame();
            // Compatibility only: captures the last admitted ID or pending legacy lifecycle at call entry.
            void WaitForSubmissionFrame();
            // Destructive Main mutations reject open frontend frames; sealed consumers drain on CPU only.
            bool TryWaitForDestructiveRenderBoundary(const char *reason);
            void CollectDeferredGpuResources();
            // Compatibility queries for old diagnostics; normal callers use producer/outstanding/exact-ID semantics.
            bool IsSubmissionFrameOpen() const;
            bool HasSubmissionFrameProtocol() const;
            bool IsSubmissionFrameSealed() const;
            bool IsSubmissionFrameWaitingForSeal() const;
            class AILU_API ScopedSubmissionPause
            {
            public:
                explicit ScopedSubmissionPause(GraphicsContext &context, u32 diagnostic_reason = 6u);
                ~ScopedSubmissionPause();
                ScopedSubmissionPause(const ScopedSubmissionPause &) = delete;
                ScopedSubmissionPause &operator=(const ScopedSubmissionPause &) = delete;
            private:
                GraphicsContext &_context;
            };
            [[nodiscard]] ScopedSubmissionPause PauseSubmission(u32 diagnostic_reason = 6u) { return ScopedSubmissionPause(*this, diagnostic_reason); }
            void ProcessPendingShaderUpdates();

            virtual void TakePixCapture(bool open_ui = true) = 0;
            virtual void TakeRenderDocCapture() = 0;
            virtual void ResizeSwapChain(void* window_handle,const u32 width, const u32 height) = 0;
            /// @brief 在帧边界应用待处理的交换链 resize（此时没有命令缓冲在录制）
            virtual void ApplyPendingSwapChainResizes() {};
            virtual IGPUTimer *GetTimer() = 0;
            //主窗口的后缓index
            virtual const u32 CurBackbufIndex() const = 0;
            virtual void ExecuteRHICommandBuffer(RHICommandBuffer *cmd) = 0;
            virtual u64 ExecuteRHICommandBuffers(const Vector<RHICommandBuffer *> &cmds) = 0;

            virtual bool IsHardwareRayTracingSupported() const = 0;
            virtual bool IsInlineRayTracingSupported() const = 0;
            virtual DxgiVideoMemoryStats QueryDxgiVideoMemoryStats() const
            {
                DxgiVideoMemoryStats stats;
                stats._unavailable_reason = "Backend does not expose DXGI adapter telemetry";
                return stats;
            }
            virtual GpuMemorySnapshot QueryGpuMemorySnapshot(bool include_details = false) const { return {}; }
            virtual void QueryBackendPoolStats(Vector<MemoryPoolStats> &out) const { (void) out; }
            virtual void QueryNativeResourceBackingInfo(const void *native_resource, std::optional<u64> &out_allocation_bytes,
                                                        u64 &out_backing_id, bool &out_is_dedicated, GpuNativeAllocationInfo *out_info = nullptr) const
            {
                (void) native_resource;
                if (out_info) *out_info = {};
                out_allocation_bytes.reset();
                out_backing_id = 0u;
                out_is_dedicated = true;
            }

        protected:
            AssetRef<ComputeShader> _mipmap_shader;
            void StartCommandWorker();
            void StopCommandWorker();
            void ShutdownCommandWorker();
            u64 SubmitWorkerCommands(Vector<GfxCommand *> &&cmds, SubmitParams &&params);
            void RunWorkerSyncIfSingleThread();
            void ApplyRequestedSubmissionCapacity();
            virtual bool RequiresSerializedSubmission() const { return false; }
            virtual void NotifySubmissionSerializationReady() {}

            virtual Ref<RHICommandBuffer> AcquireWorkerCommandBuffer(const String &name);
            virtual void ReleaseWorkerCommandBuffer(Ref<RHICommandBuffer> &cmd);
            virtual void BeginCommandGroupRecording(RHICommandBuffer *cmd_buffer, SubmitParams &params, u64 submission_index)
            {
                (void) cmd_buffer;
                (void) params;
                (void) submission_index;
            }
            virtual void EndCommandGroupRecording(RHICommandBuffer *cmd_buffer, const SubmitParams &params)
            {
                (void) cmd_buffer;
                (void) params;
            }
            virtual bool IsWorkerGraphicsJobsEnabled() const;
            virtual bool IsWorkerMultiThreadRendering() const;
            virtual bool IsWorkerExitRequested() const;
            virtual void NotifyWorkerWake();
            virtual void NotifyWorkerFrameComplete();
            virtual void OnWorkerBeginFrame(bool is_sync_mode, u64 frame_id);
            virtual void OnWorkerEndFrame(bool is_sync_mode);
            virtual void OnWorkerAbortFrame(bool is_async_error, const char *reason);

            u32 _requested_submission_frame_capacity = 1u;
            ESubmissionSerializationReason _submission_serialization_reason = ESubmissionSerializationReason::kNone;
            u64 _submission_capacity_transition_count = 0u;
            u64 _submission_capacity_drain_ns = 0u;
            u64 _submission_special_drain_count = 0u, _submission_special_drain_ns = 0u;
            u32 _gpu_maintenance_tick = 0u;
            u64 _next_submission_frame_id = 0u;
            u64 _last_submission_frame_id = ~u64(0);
            RenderFrameContext _producing_frame{};
            bool _has_producing_frame = false;
            Scope<GpuCommandWorker> _cmd_worker;
        };
        extern AILU_API GraphicsContext *g_pGfxContext;
    }// namespace Render
}// namespace Ailu

#endif// !GFX_CONTEXT_H__
