#include "pch.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/RenderDebugConfig.h"
#include "Framework/Common/TimeMgr.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/GPUResourceManager.h"
#include "Render/GpuCommandWorker.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Texture.h"
#include "Render/Shader.h"
#include "Render/FrameResource.h"
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#endif
#ifdef DEAR_IMGUI
#include "Render/ImGuiRenderer.h"
#include "Ext/imgui/imgui.h"
#endif
#include <Render/CommandBuffer.h>
#include <algorithm>

namespace Ailu::Render
{
    FrameSubmissionCompletion::~FrameSubmissionCompletion()
    {
        if (_cpu_completed.load(std::memory_order_acquire))
            return;
        if (g_pRenderTexturePool != nullptr)
        {
            g_pRenderTexturePool->FailStandaloneRTs(_standalone_rts);
            if (_ticket.IsValid())
                g_pRenderTexturePool->FailFrameRTs(_ticket);
        }
        if (_ticket.IsValid())
        {
            if (auto *manager = FrameResourceManager::TryGet())
                manager->FailFrameResources(_ticket);
        }
    }

    Ref<ComputeShader> GraphicsContext::MipmapShader() const
    {
        return _mipmap_shader.ResolveMutableSnapshot();
    }
	GraphicsContext* g_pGfxContext;
	RenderTexturePool* g_pRenderTexturePool;
	void GraphicsContext::InitGlobalContext(const Path &pso_library_root, bool pso_cache_writable)
	{
        TimerBlock b("----------------------------------------------------------- GraphicsContext::InitGlobalContext");
		TimeMgr initialize_stage_timer;
		initialize_stage_timer.MarkLocal();
		auto log_initialize_stage = [&](const char *stage)
		{
			LOG_INFO("[StartupTiming] GraphicsContext stage={} ms={}", stage,
					 initialize_stage_timer.GetElapsedSinceLastLocalMark());
			initialize_stage_timer.MarkLocal();
		};
        // Fix the normal collection/destruction owner before any backend thread can first access the singleton.
        (void) GpuResourceRegistry::Get();
		g_pRenderTexturePool = AL_NEW_TAG(EMemoryTag::kRenderer, RenderTexturePool);//在ctx之前，使得backbuffer可以被注册到池中
		log_initialize_stage("render_texture_pool");
		g_pGfxContext = AL_NEW_TAG(EMemoryTag::kRenderer, RHI::DX12::D3DContext);
		log_initialize_stage("d3d_context_construct");
		g_pGfxContext->Init();
		log_initialize_stage("d3d_context_init");
		CommandPool::Init();
        RHI::DX12::GpuResourceManager::Init();
        CommandBufferPool::Init();
        RHICommandBufferPool::Init();
		log_initialize_stage("command_pools");
		GraphicsPipelineStateMgr::Init(pso_library_root, pso_cache_writable);
		log_initialize_stage("pso_manager");
        ConstBufferPool::Init();
        FrameResourceManager::Init();
		log_initialize_stage("frame_resources");
#ifdef DEAR_IMGUI
        if (!Application::Get().IsOffscreen() && ImGui::GetCurrentContext() != nullptr)
            ImGuiRenderer::Init();
#endif
	}
    void GraphicsContext::FinalizeGlobalContext()
    {
        if (g_pGfxContext != nullptr)
        {
            // 先停掉命令 worker 线程（join），之后才允许回收命令 payload，
            // 否则 worker 仍可能在 Alloc/DeAlloc 上访问已释放的池。
            g_pGfxContext->SetMultiThreadRendering(false);
            g_pGfxContext->WaitForGpu();
        }
        CommandBufferPool::ReleaseAll();
#ifdef DEAR_IMGUI
        if (!Application::Get().IsOffscreen())
            ImGuiRenderer::Shutdown();
#endif
        ConstBufferPool::ShutDown();
		GraphicsPipelineStateMgr::Shutdown();
        RHICommandBufferPool::Shutdown();
        CommandBufferPool::Shutdown();
        FrameResourceManager::Shutdown();
                CommandPool::Shutdown();
                AL_DELETE(g_pRenderTexturePool);
                AL_DELETE(g_pGfxContext);
                g_pGfxContext = nullptr;
        RHI::DX12::GpuResourceManager::Shutdown();
        RHI::DX12::D3DContext::ReportLiveObjects();
        }
    GraphicsContext &GraphicsContext::Get()
    {
        return *g_pGfxContext;
    }

    GraphicsContext::GraphicsContext()
    {
        _cmd_worker = MakeScope<GpuCommandWorker>(this);
    }

    GraphicsContext::~GraphicsContext()
    {
        ShutdownCommandWorker();
    }

    void GraphicsContext::StartCommandWorker()
    {
        if (_cmd_worker)
            _cmd_worker->Start();
    }

    void GraphicsContext::StopCommandWorker()
    {
        if (_cmd_worker)
            _cmd_worker->Stop();
        if (_cmd_worker && _cmd_worker->IsOwnerThread())
        {
            if (_has_producing_frame)
            {
                if (auto *manager = FrameResourceManager::TryGet())
                {
                    const auto ticket = manager->TryCaptureActiveProducingTicket();
                    if (ticket.IsValid() && ticket._frame_id == _producing_frame._frame_index)
                        manager->FailFrameResources(ticket);
                }
            }
            _has_producing_frame = false;
            _producing_frame = {};
            RenderingStates::DiscardFrontendData();
            if (FrameResourceManager::IsFrontendUploadPhaseOpen())
                FrameResourceManager::Get().CloseFrontendUploadPhase();
        }
    }

    void GraphicsContext::ShutdownCommandWorker()
    {
        if (_cmd_worker)
        {
            _cmd_worker->Stop();
            _cmd_worker.reset();
        }
    }

    u64 GraphicsContext::SubmitWorkerCommands(Vector<GfxCommand *> &&cmds, SubmitParams &&params)
    {
        if (params._is_end_frame)
            params._rendering_states_data.Accumulate(RenderingStates::TakeFrontendData(HasProducingFrame() ? GetProducingFrameId() : GetFrameCount()));
        return _cmd_worker->Push(std::move(cmds), std::move(params));
    }

    void GraphicsContext::FlushPendingCommands()
    {
        if (auto *app = Application::Instance())
        {
            if (!Application::IsMainThread())
                throw std::logic_error("Ordered immediate recording requires the application main thread");
        }
        _cmd_worker->FlushPending();
    }

    bool GraphicsContext::IsFrontendOwnerThread() const
    {
        return _cmd_worker && _cmd_worker->IsOwnerThread();
    }

    bool GraphicsContext::HasProducingFrame() const
    {
        if (!IsFrontendOwnerThread())
            throw std::logic_error("Producing frame access requires the frontend owner");
        return _has_producing_frame;
    }

    u64 GraphicsContext::GetProducingFrameId() const
    {
        return GetProducingFrameContext()._frame_index;
    }

    const RenderFrameContext &GraphicsContext::GetProducingFrameContext() const
    {
        if (!HasProducingFrame())
            throw std::logic_error("No render frame is currently being produced");
        return _producing_frame;
    }

    u64 GraphicsContext::LastSubmissionFrameId() const
    {
        (void) HasProducingFrame();
        return _last_submission_frame_id;
    }

    u64 GraphicsContext::ReserveSubmissionFrame()
    {
        if (HasProducingFrame())
            throw std::logic_error("A render frame is already being produced");
        // Standalone allocation epochs share this identity domain, but CPU credit is acquired before any new slot/setup work.
        if (auto *manager = FrameResourceManager::TryGet())
        {
            const u64 allocation_frame_id = manager->GetActiveFrameId();
            if (allocation_frame_id != kInvalidRenderingFrameId && allocation_frame_id >= _next_submission_frame_id)
                _next_submission_frame_id = allocation_frame_id + 1u;
        }
        if (_next_submission_frame_id == kInvalidRenderingFrameId)
            throw std::overflow_error("Render frame identity exhausted");
        const u64 frame_id = _next_submission_frame_id;
        _cmd_worker->ReserveFrame(frame_id);
        _next_submission_frame_id = frame_id + 1u;
        _producing_frame = {};
        _producing_frame._frame_index = frame_id;
        _has_producing_frame = true;
        return frame_id;
    }

    void GraphicsContext::CancelSubmissionFrameReservation(u64 frame_id) noexcept
    {
        if (!IsFrontendOwnerThread() || !_has_producing_frame || _producing_frame._frame_index != frame_id ||
            _cmd_worker->IsFrameAdmitted(frame_id))
            return;
        _cmd_worker->CancelFrameReservation(frame_id);
        // Preparation might already have submitted standalone native work; retain uncertain slot resources instead of inventing a safe zero fence.
        if (auto *manager = FrameResourceManager::TryGet())
        {
            const auto ticket = manager->TryCaptureActiveProducingTicket();
            if (ticket.IsValid() && ticket._frame_id == frame_id)
            {
                manager->FailFrameResources(ticket);
                if (g_pRenderTexturePool != nullptr)
                    g_pRenderTexturePool->FailFrameRTs(ticket);
            }
        }
        _has_producing_frame = false;
        _producing_frame = {};
        RenderingStates::DiscardFrontendData();
    }

    void GraphicsContext::SetSubmissionFrameCapacity(u32 capacity)
    {
        if (HasProducingFrame())
            throw std::logic_error("Frame capacity can change only outside frontend production");
        _cmd_worker->SetFrameCapacity(capacity);
    }

    u32 GraphicsContext::SubmissionFrameCapacity() const
    {
        return _cmd_worker->FrameCapacity();
    }

    SubmissionProtocolSnapshot GraphicsContext::CaptureSubmissionProtocolSnapshot() const
    {
        return _cmd_worker->CaptureProtocolSnapshot();
    }

    void GraphicsContext::BindSubmissionFrameResource(FrameResource *frame_resource)
    {
        const u64 frame_id = GetProducingFrameId();
        auto &manager = FrameResourceManager::Get();
        const auto ticket = manager.TryCaptureActiveProducingTicket();
        auto *allocator = manager.GetActiveFrameAllocator();
        if (!ticket.IsValid() || ticket._frame_id != frame_id || allocator == nullptr || !manager.IsFrameUploadPhaseOpen(ticket))
            throw std::logic_error("Render frame resources must have an open ticket matching the reserved identity");
        _producing_frame._frame_resource = frame_resource;
        _producing_frame._frame_slot = ticket._slot_index;
        _producing_frame._slot_epoch = ticket._slot_epoch;
        _producing_frame._frame_allocator = allocator;
    }

    void GraphicsContext::BeginSubmissionFrame(u64 frame_id)
    {
        if (HasProducingFrame())
        {
            if (_producing_frame._frame_index != frame_id)
                throw std::logic_error("Submission Begin does not match the reserved render frame");
        }
        else
        {
            // CPU/standalone callers may supply a source ID; they still reserve bounded credit before Begin.
            if (frame_id == kInvalidRenderingFrameId || frame_id < _next_submission_frame_id)
                throw std::invalid_argument("Submission frame IDs must be valid and strictly increasing");
            _cmd_worker->ReserveFrame(frame_id);
            _producing_frame = {};
            _producing_frame._frame_index = frame_id;
            _next_submission_frame_id = frame_id + 1u;
            _has_producing_frame = true;
        }
        try
        {
            FrameTicket ticket;
            if (auto *manager = FrameResourceManager::TryGet())
            {
                ticket = manager->TryCaptureActiveProducingTicket();
                if (ticket._frame_id != frame_id)
                    ticket = {};
            }
            _cmd_worker->BeginFrame(frame_id, ticket);
        }
        catch (...)
        {
            CancelSubmissionFrameReservation(frame_id);
            throw;
        }
    }

    void GraphicsContext::SealSubmissionFrame()
    {
        const u64 frame_id = GetProducingFrameId();
        const auto protocol = _cmd_worker->CaptureProtocolSnapshot();
        const auto frame = std::find_if(protocol._frames.begin(), protocol._frames.end(), [frame_id](const auto &candidate)
        {
            return candidate._frame_id == frame_id && candidate._begun;
        });
        if (frame == protocol._frames.end() || frame->_sealed || frame->_terminal_sequence == 0u)
            throw std::logic_error("Frame Seal requires its admitted producer and exactly one queued terminal");
        if (auto *manager = FrameResourceManager::TryGet())
        {
            const auto ticket = manager->TryCaptureActiveProducingTicket();
            if (ticket.IsValid() && ticket._frame_id == frame_id)
                manager->SealFrameResources(ticket);
        }
        try
        {
            _cmd_worker->SealFrame(frame_id);
            _last_submission_frame_id = frame_id;
        }
        catch (...)
        {
            // A validation failure must not erase a live Main producer. Stop/failure teardown owns admitted-frame cancellation.
            if (!_cmd_worker->HasProducingFrame())
            {
                _has_producing_frame = false;
                _producing_frame = {};
            }
            throw;
        }
        _has_producing_frame = false;
        _producing_frame = {};
    }

    void GraphicsContext::WaitForSubmissionFrame(u64 frame_id)
    {
        _cmd_worker->WaitForFrame(frame_id);
    }

    void GraphicsContext::DrainSubmissionFrames()
    {
        _cmd_worker->DrainFrames();
    }

    bool GraphicsContext::HasOutstandingSubmissionFrames() const
    {
        return _cmd_worker && _cmd_worker->HasOutstandingFrames();
    }

    bool GraphicsContext::IsSubmissionFrameAdmitted(u64 frame_id) const
    {
        return _cmd_worker && _cmd_worker->IsFrameAdmitted(frame_id);
    }

    bool GraphicsContext::IsSubmissionFrameSealed(u64 frame_id) const
    {
        return _cmd_worker && _cmd_worker->IsFrameSealed(frame_id);
    }

    void GraphicsContext::NotifyLegacyWorkerFrame()
    {
        if (_cmd_worker)
            _cmd_worker->NotifyLegacyFrame();
    }

    void GraphicsContext::WaitForSubmissionFrame()
    {
        _cmd_worker->WaitForFrame();
    }

    bool GraphicsContext::TryWaitForDestructiveRenderBoundary(const char *reason)
    {
        if (!IsFrontendOwnerThread())
            throw std::logic_error("Destructive render boundaries require the Main owner");
        (void) reason;
        if (HasProducingFrame())
            return false;
        DrainSubmissionFrames();
        // No producer can extend this finite drain while Main mutates. Native owners remain independently retained to their actual fence.
        auto pause = PauseSubmission();
        return true;
    }

    void GraphicsContext::CollectDeferredGpuResources()
    {
        if (!IsFrontendOwnerThread())
            throw std::logic_error("Deferred GPU maintenance requires the Main owner");
        auto &registry = GpuResourceRegistry::Get();
        if (!registry.TryRetireAndCollect(GetFenceValueGPU()))
        {
            const auto stats = registry.GetCollectionStats();
            constexpr u64 kMaintenanceSkipLimit = 120u;
            if (stats._consecutive_skip_count >= kMaintenanceSkipLimit &&
                (stats._pending_retire_count != 0u || stats._retired_resource_count != 0u))
            {
                LOG_WARNING("[GpuResourceMaintenance] CPU drain after {} skipped collections; pending={} retired={} age={}",
                            stats._consecutive_skip_count, stats._pending_retire_count, stats._retired_resource_count,
                            stats._oldest_pending_collect_age);
                auto pause = PauseSubmission();
                if (!registry.TryRetireAndCollect(GetFenceValueGPU()))
                    throw std::runtime_error("GPU registry readers did not quiesce after bounded CPU maintenance drain");
            }
        }
        if (++_gpu_maintenance_tick % 120u == 0u && g_pRenderTexturePool != nullptr)
            g_pRenderTexturePool->TryCleanUp();
    }

    bool GraphicsContext::IsSubmissionFrameOpen() const
    {
        return _cmd_worker && _cmd_worker->IsFrameOpen();
    }

    bool GraphicsContext::HasSubmissionFrameProtocol() const
    {
        return _cmd_worker && _cmd_worker->HasFrameProtocol();
    }

    bool GraphicsContext::IsSubmissionFrameSealed() const
    {
        return _cmd_worker && _cmd_worker->IsFrameSealed();
    }

    bool GraphicsContext::IsSubmissionFrameWaitingForSeal() const
    {
        return _cmd_worker && _cmd_worker->IsWaitingForSeal();
    }

    GraphicsContext::ScopedSubmissionPause::ScopedSubmissionPause(GraphicsContext &context) : _context(context)
    {
        _context._cmd_worker->Pause();
    }

    GraphicsContext::ScopedSubmissionPause::~ScopedSubmissionPause()
    {
        _context._cmd_worker->Resume();
    }

    void GraphicsContext::ProcessPendingShaderUpdates()
    {
        if (!_cmd_worker->HasPendingShaderUpdates() && !GraphicsPipelineStateMgr::Get().HasPendingShaderCompiles())
            return;
        // Reload can modify authoring materials; jobs joined on the backend is insufficient while Main advances logic.
        auto pause = PauseSubmission();
        _cmd_worker->ProcessPendingShaderUpdates();
        GraphicsPipelineStateMgr::Get().ProcessPendingShaderCompiles();
    }

    void GraphicsContext::RunWorkerSyncIfSingleThread()
    {
        if (!IsWorkerMultiThreadRendering() && !HasProducingFrame() && !HasOutstandingSubmissionFrames())
            _cmd_worker->RunSync();
    }

    void GraphicsContext::SetMultiThreadRendering(bool enabled)
    {
        if (enabled)
            StartCommandWorker();
        else
            StopCommandWorker();
    }

    void GraphicsContext::ExecuteCommandBuffer(Ref<CommandBuffer> &cmd)
    {
        SubmitParams params{cmd->Name()};
        params._frame_id = cmd->SubmissionFrameId();
        params._is_render_graph_pass = cmd->IsRenderGraphCommandBuffer();
        params._released_temp_rts = cmd->TakeReleasedTempRTs();
        params._resource_owners = cmd->TakeResourceOwners();
        params._snapshot_allocator = cmd->TakeSnapshotAllocator();
        params._rendering_states_data = cmd->TakeRenderingStatesData();
#if AILU_ENABLE_FRAME_DEBUGGER
        params._capture_pass_metadata = cmd->CapturePassMetadata();
#endif
        _cmd_worker->Push(cmd->TakeCommands(), std::move(params));
    }

    void GraphicsContext::SubmitShaderUpdate(Object *obj)
    {
        if (_cmd_worker && obj != nullptr)
            _cmd_worker->SubmitUpdateShader(obj);
    }

    Ref<RHICommandBuffer> GraphicsContext::AcquireWorkerCommandBuffer(const String &name)
    {
        return RHICommandBufferPool::Get(name);
    }

    void GraphicsContext::ReleaseWorkerCommandBuffer(Ref<RHICommandBuffer> &cmd)
    {
        RHICommandBufferPool::Release(cmd);
    }

    bool GraphicsContext::IsWorkerGraphicsJobsEnabled() const
    {
        return g_engine_config.enable_graphics_job;
    }

    bool GraphicsContext::IsWorkerMultiThreadRendering() const
    {
        auto *app = Application::Instance();
        return app != nullptr && app->_is_multi_thread_rendering.load();
    }

    bool GraphicsContext::IsWorkerExitRequested() const
    {
        auto *app = Application::Instance();
        return app != nullptr && app->State() == EApplicationState::EApplicationState_Exit;
    }

    void GraphicsContext::NotifyWorkerWake()
    {
        NotifyLegacyWorkerFrame();
    }

    void GraphicsContext::NotifyWorkerFrameComplete()
    {
        // Worker publishes exact outcomes and wakes its own CV; this virtual hook remains for backend/test observation only.
    }

    void GraphicsContext::OnWorkerBeginFrame(bool is_sync_mode, u64 frame_id)
    {
        RenderingStates::BeginBackendFrame(frame_id);
        if (!is_sync_mode)
        {
            // 帧边界取走本帧 Resolve 计数快照：与渲染无重叠，自动化读数稳定。
            GpuResourceRegistry::TakeResolveStats();
            ImageCaptureService::Tick();
        }
    }

    void GraphicsContext::OnWorkerEndFrame(bool is_sync_mode)
    {
        (void) is_sync_mode;
        if (auto *app = Application::Instance())
            app->CleanupSubmittedRenderFrame();
    }

    void GraphicsContext::OnWorkerAbortFrame(bool is_async_error, const char *reason)
    {
        RenderingStates::DiscardBackendData();
#if AILU_ENABLE_FRAME_DEBUGGER
        if (FrameDebugger::FrameCaptureService::ActiveSession() != nullptr ||
            FrameDebugger::FrameCaptureService::State() == FrameDebugger::EFrameCaptureState::kArmed)
            FrameDebugger::FrameCaptureService::CancelCaptureAfterRecorderRetirement();
#endif
        if (is_async_error)
        {
            if (auto *app = Application::Instance())
            {
                app->RequestExit();
                app->NotifyRenderFailure(reason);
            }
        }
    }
}
