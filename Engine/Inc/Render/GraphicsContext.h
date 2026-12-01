#pragma once
#ifndef __GFX_CONTEXT_H__
#define __GFX_CONTEXT_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "RHI/Types/Sampler.h"
#include <functional>

namespace Ailu::RHI { class RHIDevice; class RHIQueue; class RHISwapchain; }

namespace Ailu
{
    class IGPUTimer;
    class Window;
    namespace Render
    {
        class CommandBuffer;
        class GpuResource;
        class RenderPipeline;
        class Shader;
        class ComputeShader;
        class RayTracingShader;
        class RHICommandBuffer;
        class GraphicsServices;
        struct SamplerDesc;
        struct GfxCommand;
        struct UploadParams;
        class AILU_API GraphicsContext
        {
            friend class GpuCommandWorker;

        public:
            static void InitGlobalContext();
            static void FinalizeGlobalContext();
            static GraphicsContext &Get();
            virtual ~GraphicsContext() = default;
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
            virtual void SetMultiThreadRendering(bool enabled) = 0;
            virtual void RegisterWindow(Window* window) = 0;
            virtual void UnRegisterWindow(Window* window) = 0;
            virtual u64 GetFenceValueGPU() = 0;
            virtual u64 GetFenceValueCPU() const = 0;
            /// @brief 提交命令，帧结束时执行或者渲染线程异步执行
            /// @param cmd
            virtual void ExecuteCommandBuffer(Ref<CommandBuffer> &cmd) = 0;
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

            virtual void TakeCapture() = 0;
            virtual void TakePixCapture(bool open_ui = true) = 0;
            virtual void TakeRenderDocCapture() = 0;
            virtual void ResizeSwapChain(void* window_handle,const u32 width, const u32 height) = 0;
            /// @brief 在帧边界应用待处理的交换链 resize（此时没有命令缓冲在录制）
            virtual void ApplyPendingSwapChainResizes() {};
            virtual IGPUTimer *GetTimer() = 0;
            //主窗口的后缓index
            virtual const u32 CurBackbufIndex() const = 0;
            virtual void TryReleaseUnusedResources() = 0;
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
        };
        extern AILU_API GraphicsContext *g_pGfxContext;
    }// namespace Render
}// namespace Ailu

#endif// !GFX_CONTEXT_H__
