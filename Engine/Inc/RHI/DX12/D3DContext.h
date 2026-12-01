#pragma once
#ifndef __D3D_CONTEXT_H__
#define __D3D_CONTEXT_H__

#include <d3dx12.h>
#include <dxgi1_6.h>
#include <atomic>
#include <condition_variable>
#include <mutex>

// Tracy GPU profiling (D3D12). This header is lightweight when TRACY_ENABLE is not defined.
#include "tracy/TracyD3D12.hpp"


#ifdef _DIRECT_WRITE
#include <dwrite.h>
#include <d2d1_3.h>
#include <d3d11on12.h>
#endif



#include "Render/RenderConstants.h"
#include "Render/GraphicsContext.h"
#include "RHI/Device.h"
#include "RHI/Queue.h"
#include "RHI/Swapchain.h"
#include "Render/GraphicsServices.h"
#include "Render/GfxCommand.h"
#include "D3DResource.h"
#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
#include "RHI/DX12/FsrRuntime.h"
#include "RHI/DX12/StreamlineRuntime.h"
#include "RHI/DX12/D3DPipelineCache.h"
#include "Render/PsoCompiler.h"
#include "D3DQueueResourceStateTracker.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "Platform/WinWindow.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/Container.hpp"
#include "DescriptorManager.h"
#include "UploadBuffer.h"
#include "Render/RenderingStates.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Render/RayTracing/RayTracingShader.h"

#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureTypes.h"
#endif

using Microsoft::WRL::ComPtr;
using Ailu::Render::GpuResource;
using Ailu::Render::GfxCommand;
using Ailu::Render::Shader;
using Ailu::Render::ComputeShader;
using Ailu::Render::RayTracingShader;
using Ailu::Render::CommandBuffer;
using Ailu::Render::RHICommandBuffer;
using Ailu::Render::UploadParams;
using Ailu::Render::BuildParams;

namespace Ailu::RHI::DX12
{
    struct SubmitParams
    {
        String _name;
        bool _is_end_frame = false;
        bool _is_render_graph_pass = false;
        Ref<DescriptorRecording> _descriptor_preparation;
        Vector<Render::RTHandle> _released_temp_rts;
        Render::CommandRenderingStatesData _rendering_states_data;
#if AILU_ENABLE_FRAME_DEBUGGER
        Render::FrameDebugger::CapturePassMetadata _capture_pass_metadata;
#endif
    };
    class GpuCommandWorker
    {
    public:
        GpuCommandWorker(Render::GraphicsContext* context);
        ~GpuCommandWorker();
        void Push(Vector<GfxCommand *>&& cmds, SubmitParams&& params);
        void RunSync();
        //async scope
        void Start();
        void Stop();
        void SubmitUpdateShader(Object* obj)
        {
            LOG_INFO("Submit shader update for {}", obj->Name());
            _pending_update_shaders.Push(obj);
        }
    private:
        struct CommandGroup
        {
            Vector<GfxCommand *> _cmds;
            SubmitParams _params;
            u32 _submission_index = 0u;
            CommandGroup() = default;
            CommandGroup(Vector<GfxCommand *>&& cmds, SubmitParams&& params, u32 submission_index)
                : _cmds(std::move(cmds)), _params(std::move(params)), _submission_index(submission_index){}
            ~CommandGroup()
            {
                CancelDescriptorPreparation();
                for(auto& c : _cmds)
                    Render::CommandPool::Get().DeAlloc(c);
                _cmds.clear();
                for (auto handle: _params._released_temp_rts) Render::RenderTexture::ReleaseTempRT(handle);
            }
            CommandGroup& operator=(CommandGroup&& other) noexcept
            {
                if (this == &other) return *this;
                CancelDescriptorPreparation();
                for(auto& c : _cmds)
                    Render::CommandPool::Get().DeAlloc(c);
                _cmds.clear();
                for (auto handle: _params._released_temp_rts) Render::RenderTexture::ReleaseTempRT(handle);
                _params = std::move(other._params);
                _submission_index = other._submission_index;
                _cmds = std::move(other._cmds);
                other._params = SubmitParams{};
                other._submission_index = 0u;
                other._cmds.clear();
                return *this;
            }
            void CancelDescriptorPreparation()
            {
                if (_params._descriptor_preparation)
                    D3DDescriptorMgr::Get().GpuAllocator().CancelRecording(_params._descriptor_preparation);
            }
            CommandGroup(CommandGroup&& other) noexcept
            {
                for(auto& c : _cmds)
                    Render::CommandPool::Get().DeAlloc(c);
                _cmds.clear();
                _params = std::move(other._params);
                _submission_index = other._submission_index;
                _cmds = std::move(other._cmds);
                other._params = SubmitParams{};
                other._submission_index = 0u;
                other._cmds.clear();
            }
        };
        void RecordCommandGroup(CommandGroup& group,Ref<RHICommandBuffer>& cmd);
        u32 EstimateRecordCost(const CommandGroup& group) const;
        bool HasResourceUpload(const CommandGroup& group) const;
        void SubmitRecordedCommandBuffers(Vector<Ref<RHICommandBuffer>>& cmds);
        void RunAsync();
        void EndFrame();
    private:
        Core::LockFreeQueue<Object*,64> _pending_update_shaders;
        Core::ParallelQueue<CommandGroup> _cmd_queue;
        std::thread* _worker_thread;
        Render::GraphicsContext* _ctx;
        std::atomic<bool> _is_stop;
        std::atomic<u32> _next_submission_index = 0u;
        std::mutex _cmd_wait_mutex;
        std::condition_variable _cmd_wait_cv;
    };

    class D3DSwapchainTexture;
    class D3DContext : public Render::GraphicsContext
    {
        friend class D3DCommandBuffer;
        friend class D3DRenderTexture;
        friend class RHI::RHIDevice;
        friend class RHI::RHIQueue;
        friend class RHI::RHISwapchain;
        friend class Render::GraphicsServices;
    public:
        D3DContext();
        ~D3DContext();
        void Init() final;
        RHIDevice &Device() final { return _device_service; }
        RHIQueue &Queue() final { return _queue_service; }
        RHISwapchain &Swapchains() final { return _swapchain_service; }
        Render::GraphicsServices &Services() final { return _graphics_services; }
            u32 GetSamplerIndex(const Render::SamplerDesc &desc) override { return D3DDescriptorMgr::Get().GetSamplerIndex(desc); }
            SamplerHandle GetOrCreateSampler(const RHI::SamplerDesc &desc) override { return D3DDescriptorMgr::Get().GetOrCreateSampler(desc); }
            const SamplerCapabilities &GetSamplerCapabilities() const override { return D3DDescriptorMgr::Get().GetSamplerCapabilities(); }
            u32 GetSamplerIndex(SamplerHandle handle) const override { return D3DDescriptorMgr::Get().ResolveSamplerIndex(handle); }
        void Present() final;
        void EndFrame() final;
        u64 GetPresentCount() const final { return _present_count; }
        u32 GetSwapchainCount() const final;
        void SetMultiThreadRendering(bool enabled) final;
        u64 GetFenceValueGPU() final;
        u64 GetFenceValueCPU() const final;
        void RegisterWindow(Window *window);
        void UnRegisterWindow(Window *window);
        void TakeCapture() final;
        void TakePixCapture(bool open_ui = true) final;
        void TakeRenderDocCapture() final;
        void ResizeSwapChain(void *window_handle, const u32 width, const u32 height) final;
        /// @brief 在帧边界（无命令缓冲在录制）应用待处理的交换链 resize 请求
        void ApplyPendingSwapChainResizes() final;
        virtual u64 GetFrameCount() const final { return _frame_count.load(std::memory_order_acquire); };
        IGPUTimer* GetTimer() final { return _graphics_services.Timer(); }
        void TryReleaseUnusedResources() final;

        ID3D12Device5* GetDevice() { return m_device.Get(); };
        D3DGpuMemoryAllocator &GpuMemoryAllocator() { return *_gpu_memory_allocator; }
        const D3DGpuMemoryAllocator &GpuMemoryAllocator() const { return *_gpu_memory_allocator; }
        D3DGpuMemoryAllocator *GpuMemoryAllocatorForCreation() { return _gpu_memory_placed_enabled ? _gpu_memory_allocator.get() : nullptr; }
        D3DDebugMessagePreservation DebugMessagePreservation() const { return _debug_message_preservation; }
        D3DFormatCapabilitiesCache &FormatCapabilities() { return _format_capabilities; }
        // Borrowed native tooling seam: timestamp frequency/markers in exclusive serialized benchmark processes.
        // Tool markers own their query/list/fence lifetime; ordinary submissions still use the context.
        // Exclusive Debug fixtures may also gate this queue.
        ID3D12CommandQueue *GetValidationQueue() const { return m_commandQueue.Get(); }
#if defined(_DEBUG)
        struct GpuActivationTraceEntry
        {
            u64 _allocation_id = 0u;
            u64 _native_resource = 0u;
            u64 _before_native_resource = 0u;
            u64 _submitted_fence = 0u;
            u32 _list_index = 0u;
            u32 _barrier_index = 0u;
            u32 _barrier_type = 0u;
            u32 _state_before = 0u;
            u32 _state_after = 0u;
            bool _is_activation = false;
        };
        AILU_API void EnableGpuActivationTrace(bool enabled);
        AILU_API Vector<GpuActivationTraceEntry> ReadGpuActivationTrace();
        AILU_API GPUVisibleDescriptorAllocator *ValidationDescriptorAllocator();
        struct ValidationStatistics
        {
            u64 _submits = 0u, _submitted_lists = 0u, _resource_list_touches = 0u;
            u64 _state_entries = 0u, _peak_state_entries = 0u;
            u64 _retired_state_count = 0u, _pending_retire_count = 0u;
            u64 _touched_states = 0u, _new_state_entries = 0u;
            u64 _transition_count = 0u, _uav_count = 0u, _aliasing_count = 0u;
            u64 _gpu_memory_unique_native_uses = 0u, _gpu_memory_activations = 0u;
            double _resolve_cpu_ms = 0.0, _submit_cpu_ms = 0.0;
        };
        void EnableValidationStatistics(bool enabled)
        {
            std::lock_guard lock(_command_submit_mtx);
            _validation_statistics = {};
            _validation_statistics._peak_state_entries = _queue_state_tracker.States().size();
            _validation_statistics_enabled.store(enabled, std::memory_order_relaxed);
        }
        bool ValidationStatisticsEnabled() const { return _validation_statistics_enabled.load(std::memory_order_relaxed); }
        AILU_API ValidationStatistics ReadValidationStatistics();
        bool ValidationHasResourceState(ResourceStateId id)
        {
            std::lock_guard lock(_command_submit_mtx);
            return _queue_state_tracker.States().contains(id);
        }
        enum class EValidationSubmissionFault { kNone, kBeforeExecute, kAfterExecute };
        void SetValidationSubmissionFault(EValidationSubmissionFault fault)
        {
            std::lock_guard lock(_command_submit_mtx);
            _validation_submission_fault = fault;
        }
        bool ValidationSubmissionStopped()
        {
            std::lock_guard lock(_command_submit_mtx);
            return _submission_failed;
        }
#endif
        void CollectRetiredResourceStates()
        {
            std::lock_guard lock(_command_submit_mtx);
            const u64 completed_fence = _p_cmd_buffer_fence->GetCompletedValue();
            if (completed_fence == UINT64_MAX)
            {
                _submission_failed = true;
                if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
                throw std::runtime_error("GPU device removal is not allocation completion");
            }
            if (_submission_failed) return;
            _queue_state_tracker.CollectRetiredStates(completed_fence, _fence_value);
            if (_gpu_memory_allocator) _gpu_memory_allocator->Collect(completed_fence, _fence_value);
        }
        D3DPipelineCache *GetPipelineCache() { return _pipeline_cache.get(); }
        Render::PsoCompiler &GetPsoCompiler() { return *_pso_compiler; }
        bool IsAsyncPsoCompilationEnabled();
        ID3D12Fence *SubmissionFence() const { return _p_cmd_buffer_fence.Get(); }
        // Owner-thread registration/collection. Callbacks must retain COM objects, not the context pointer.
        void RegisterExternalGpuLifetime(std::function<void()> stop, std::function<bool()> retired);
        void CollectExternalGpuLifetimes(bool drain = false);
        FsrRuntime& GetFsrRuntime() { return _fsr_runtime; }
        StreamlineRuntime& GetStreamlineRuntime() { return _streamline_runtime; }
        void TrackResource(ComPtr<ID3D12Resource> resource);
        void SetExternalState(const D3DResource &resource, Render::EResourceState state,
                              u32 sub_res = Render::kTotalSubRes)
        {
            std::lock_guard submit_lock(_command_submit_mtx);
            _queue_state_tracker.SetExternalState(resource, state, sub_res);
        }

        void ReadBack(GpuResource* res,u8* data,u32 size);

        AILU_API void ReadBack(const D3DResource &resource, u8 *data, u32 size);
        void ReadBackAsync(const D3DResource &resource, u32 size, std::function<void(const u8*)> callback);
        void ReadBackAsync(GpuResource* res,std::function<void(u8*)> callback);
        void ReadBackAsync(GpuResource *res, u64 size, std::function<void(u8 *)> callback);
        void CreateResource(GpuResource* res) final;
        void CreateResource(GpuResource* res,UploadParams* params) final;
        void ProcessGpuCommand(GfxCommand * cmd,RHICommandBuffer* cmd_buffer) final;
        void SubmitGpuCommandSync(GfxCommand * cmd) final;
        void CompileShaderAsync(Shader *shader) final { _graphics_services.CompileShaderAsync(*shader); }
        void CompileShaderAsync(Render::ComputeShader *shader) final { _graphics_services.CompileShaderAsync(*shader); }
        void CompileShaderAsync(Render::RayTracingShader *shader) final { _graphics_services.CompileShaderAsync(*shader); }
        const u32 CurBackbufIndex() const;
        void ExecuteCommandBuffer(Ref<CommandBuffer>& cmd) final;
        void ExecuteCommandBufferSync(Ref<CommandBuffer> &cmd) final;
        void ExecuteRHICommandBuffer(RHICommandBuffer* cmd) final;
        u64 ExecuteRHICommandBuffers(const Vector<RHICommandBuffer *> &cmds) final;
        void WaitForGpu() final;
        void CreateResourceSync(GpuResource* res) final;
        void CreateResourceSync(GpuResource* res,UploadParams* params) final;
        void WaitForFence(u64 fence_value) final;

        bool IsHardwareRayTracingSupported() const final;
        bool IsInlineRayTracingSupported() const final;
        DxgiVideoMemoryStats QueryDxgiVideoMemoryStats() const final;
        GpuMemorySnapshot QueryGpuMemorySnapshot(bool include_details = false) const final;
        void QueryBackendPoolStats(Vector<MemoryPoolStats> &out) const final;
        void QueryNativeResourceBackingInfo(const void *native_resource, std::optional<u64> &out_allocation_bytes,
                                            u64 &out_backing_id, bool &out_is_dedicated, GpuNativeAllocationInfo *out_info = nullptr) const final;
        void ReportDeviceRemoved(HRESULT operation_hr, const char *operation);
        static void ReportLiveObjects();
    private:
        u64 SubmitCommandBuffersImpl(std::span<RHICommandBuffer *const> cmds);
        void WaitForGpuImpl();
        void WaitForFenceImpl(u64 fence_value);
        void RegisterWindowImpl(Window *window);
        void UnregisterWindowImpl(Window *window);
        void RequestResizeImpl(void *window_handle, u32 width, u32 height);
        void ApplyPendingResizesImpl();
        void PresentFrameImpl();
        void RequestCaptureImpl();
        void RequestPixCaptureImpl(bool open_ui);
        void RequestRenderDocCaptureImpl();
        void RequireActiveDevice() const;
        Ref<Render::Texture> BackbufferImpl(Window &window) const;
        void Destroy();
        void SyncGpuResourcesForImmediateRecording();
        void LoadPipeline();
        void LoadAssets();
        bool BeginPixCapture();
        void EndPixCapture();
        void TryOpenRenderDocCapture();
        void ResizeSwapChainImpl(const u32 width, const u32 height);
        void PresentImpl(D3DCommandBuffer* cmd);
        void EndFrameImpl(D3DCommandBuffer* cmd);
#ifdef _DIRECT_WRITE
        void InitDirectWriteContext();
#endif

    private:
        struct RenderWindowCtx;
    private:
        RHIDevice _device_service{*this};
        RHIQueue _queue_service{*this};
        RHISwapchain _swapchain_service{*this};
        Render::GraphicsServices _graphics_services{*this};
        DeviceCaps _device_capabilities;
        inline static const u32 kResourceCleanupIntervalTick = 8000u;
        //1600 * 900 * 4 * 20
        inline static constexpr u64 kMaxRenderTextureMemorySize = 115200000u;
        inline static constexpr u32 kMaxIndirectDispatchCount = 2048u;
        inline static constexpr u32 kMaxIndirectDrawCount     = 2048u;
        Vector<Scope<RenderWindowCtx>> _render_windows;
        mutable std::mutex _render_windows_mtx;
        u32 _cur_ctx_index = 0u;
        //u32 _cbv_desc_num = 0u;
        // Pipeline objects.
        ComPtr<ID3D12Device5> m_device;
        Scope<D3DGpuMemoryAllocator> _gpu_memory_allocator;
        bool _gpu_memory_placed_enabled = false;
        D3DFormatCapabilitiesCache _format_capabilities;
        D3DDebugMessagePreservation _debug_message_preservation = std::make_shared<std::atomic_bool>(false);
        struct NativeValidation;
        Scope<NativeValidation> _native_validation;
        Scope<D3DPipelineCache> _pipeline_cache;
        Scope<Render::PsoCompiler> _pso_compiler;
        ComPtr<ID3D12CommandQueue> m_commandQueue;
        ComPtr<ID3D12Device> _streamline_device_proxy;
        FsrRuntime _fsr_runtime;
        StreamlineRuntime _streamline_runtime;
        bool _streamline_hooks_ready = false;

        TracyD3D12Ctx _tracy_d3d12_ctx = nullptr;
        ComPtr<IDXGIAdapter4> _p_adapter;
        DXGI_QUERY_VIDEO_MEMORY_INFO _local_video_memory_info;
        DXGI_QUERY_VIDEO_MEMORY_INFO _non_local_video_memory_info;
        Scope<IGPUTimer> _p_gpu_timer;
#ifdef _DIRECT_WRITE
        IDWriteFactory * _dw_factory;
        IDWriteTextFormat * _dw_textformat;
        ComPtr<ID3D11DeviceContext> m_d3d11DeviceContext;
        ComPtr<ID3D11On12Device> m_d3d11On12Device;
        ComPtr<IDWriteFactory> m_dWriteFactory;
        ComPtr<ID2D1Factory3> m_d2dFactory;
        ComPtr<ID2D1Device2> m_d2dDevice;
        ComPtr<ID2D1DeviceContext2> m_d2dDeviceContext;
        ComPtr<ID3D11Resource> m_wrappedBackBuffers[RenderConstants::kFrameCount];
        ComPtr<ID2D1Bitmap1> m_d2dRenderTargets[RenderConstants::kFrameCount];

        ComPtr<ID2D1SolidColorBrush> m_textBrush;
        ComPtr<IDWriteTextFormat> m_textFormat;
#endif

        std::atomic<u64> _frame_count{0u};
        u64 _present_count = 0u;
        //CPUVisibleDescriptorAllocation _rtv_allocation;
        // Synchronization objects.
        //u8 m_frameIndex = 0u;
        std::atomic<u64> _fence_value{0u};
        //HANDLE m_fenceEvent;
        //std::atomic<u64> _fence_value[Render::RenderConstants::kFrameCount];
        ComPtr<ID3D12Fence> _p_cmd_buffer_fence;
        HANDLE _p_cmd_buffer_fence_event = nullptr;
        std::mutex _command_submit_mtx;
#if defined(_DEBUG)
        bool _gpu_activation_trace_enabled = false;
        Vector<GpuActivationTraceEntry> _gpu_activation_trace;
#endif
        std::atomic<bool> _submission_failed{false}; // Submit or wait failure latches fail-stop; an unfenced execution cannot be rolled back.
        mutable std::mutex _cmd_fence_mtx;
        std::multimap<u64, ComPtr<ID3D12Resource>> _global_tracked_resource;
        std::mutex _resource_task_lock;
        float m_aspectRatio;
        std::atomic<bool> _is_pix_capture_pending = false;
        std::atomic<bool> _pix_capture_open_ui = true;
        std::atomic<bool> _is_pix_frame_capturing = false;
        std::atomic<bool> _is_renderdoc_capture_pending = false;
        std::atomic<u32> _renderdoc_capture_count_before = 0u;
        WString _pix_capture_name;
        Scope<GpuCommandWorker> _cmd_worker;
        // Covers integer bindless indices captured before native command-list recording starts.
        Ref<DescriptorRecording> _descriptor_preparation;
        D3DQueueResourceStateTracker _queue_state_tracker;
#if defined(_DEBUG)
        std::atomic<bool> _validation_statistics_enabled{false};
        ValidationStatistics _validation_statistics;
        EValidationSubmissionFault _validation_submission_fault = EValidationSubmissionFault::kNone;
#endif
        struct ExternalGpuLifetime
        {
            std::function<void()> _stop;
            std::function<bool()> _retired;
        };
        Vector<ExternalGpuLifetime> _external_gpu_lifetimes;
        std::mutex _external_gpu_lifetime_mutex;
        //command signature
        ComPtr<ID3D12CommandSignature> _dispatch_cmd_sig;
        ComPtr<ID3D12CommandSignature> _draw_cmd_sig;
        ComPtr<ID3D12CommandSignature> _draw_indexed_cmd_sig;
        Scope<ReadbackBufferPool> _readback_pool;
        bool _is_hardware_ray_tracing_supported = false;
        bool _is_inline_ray_tracing_supported = false;
        std::atomic<bool> _has_reported_device_removed = false;
    };


}

#endif // !__D3D_CONTEXT_H__

