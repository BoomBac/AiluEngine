#pragma once

#include "RhiFramePoolValidation.h"
#include "RhiFrameTicketValidation.h"
#include "Render/RenderingStates.h"
#include "Render/Buffer.h"
#include "Render/GpuCommandWorker.h"
#include "Render/Renderer.h"
#include "Render/FrameAllocator.h"
#include "Render/Features/RenderFeature.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <array>
#include <set>
#include <tuple>

namespace Ailu::Tests
{
    struct StreamingViewIdentityObservation
    {
        u64 _frame_id = Render::kInvalidRenderingFrameId;
        u64 _view_id = 0u;
        u64 _request_sequence = 0u;
        u64 _allocation_epoch = Render::kInvalidRenderingFrameId;
        u32 _slot = 0u;
        u32 _array_slice = 0u;
        bool _is_cubemap = false;
        bool operator==(const StreamingViewIdentityObservation &) const = default;
    };

    struct StreamingViewIdentityState
    {
        std::array<u64, 2u> _requests{};
        std::mutex _mutex;
        Vector<StreamingViewIdentityObservation> _frontend;
        Vector<StreamingViewIdentityObservation> _native;
    };

    class StreamingViewIdentityPass final : public Render::RenderPass
    {
    public:
        explicit StreamingViewIdentityPass(Ref<StreamingViewIdentityState> state)
            : RenderPass("M1 actual SubmitCapture view identity"), _state(std::move(state))
        {
            _event = Render::ERenderPassEvent::kAfterRender;
        }

        void OnRecordRenderGraph(Render::RDG::RenderGraph &graph, Render::RenderPassContext &data) override
        {
            using namespace Render;
            auto &manager = FrameResourceManager::Get();
            if (data._frame._frame_allocator == nullptr || data._frame._frame_resource != FrameResource::Active() ||
                data._frame._frame_allocator != manager.GetActiveFrameAllocator() || data._frame._frame_slot != manager.GetActiveFrameSlot() ||
                data._frame._frame_index != manager.GetActiveFrameId())
            {
                throw std::runtime_error(std::format(
                    "SubmitCapture identity mismatch: frame={}/{} slot={}/{} resource={}/{} allocator={}/{} view={} request={} slice={}",
                    data._frame._frame_index, manager.GetActiveFrameId(), data._frame._frame_slot, manager.GetActiveFrameSlot(),
                    static_cast<const void *>(data._frame._frame_resource), static_cast<const void *>(FrameResource::Active()),
                    static_cast<const void *>(data._frame._frame_allocator), static_cast<const void *>(manager.GetActiveFrameAllocator()),
                    data._view._view_id, data._view._request_sequence, data._view._array_slice));
            }
            u64 pages = 0u, used = 0u, capacity = 0u, allocation_epoch = kInvalidRenderingFrameId;
            data._frame._frame_allocator->CaptureStats(pages, used, capacity, allocation_epoch);
            RequirePool(allocation_epoch == data._frame._frame_index, "SubmitCapture view identity differs from the allocator's actual reset epoch");
            const StreamingViewIdentityObservation row{data._frame._frame_index, data._view._view_id, data._view._request_sequence,
                                                       allocation_epoch, data._frame._frame_slot, data._view._array_slice, data._view._is_cubemap};
            _state->_frontend.push_back(row);
            // RenderGraph retains side-effect passes without resource accesses. The callback is a real native recording consumer.
            graph.AddPass("M1SubmitCaptureIdentity", RDG::PassDesc{RDG::EPassType::kCopy}, [](RDG::RenderGraphBuilder &) {},
                [state = _state, row](RDG::RenderGraph &, CommandBuffer *commands, const RenderPassContext &record_data)
                {
                    RequirePool(record_data._frame._frame_index == row._frame_id && record_data._view._view_id == row._view_id &&
                                    commands->SubmissionFrameId() == row._frame_id && commands->FrameContext()._frame_slot == row._slot,
                                "Graph execution or command snapshot changed the captured view identity");
                    commands->RecordNativeCallback([state, row](RHICommandBuffer *recording)
                    {
                        auto *native = dynamic_cast<RHI::DX12::D3DCommandBuffer *>(recording);
                        RequirePool(native != nullptr && native->NativeCmdList() != nullptr, "View identity callback did not run on actual DX12 recording");
                        std::lock_guard lock(state->_mutex);
                        state->_native.push_back(row);
                    });
                });
        }

    private:
        Ref<StreamingViewIdentityState> _state;
    };

    class StreamingViewIdentityFeature final : public Render::RenderFeature
    {
    public:
        explicit StreamingViewIdentityFeature(Ref<StreamingViewIdentityState> state)
            : RenderFeature("M1SubmitCaptureIdentity"), _state(std::move(state)), _pass(_state)
        {
            SetActive(true);
        }
        bool SupportsView(const Render::ResolvedRenderViewConfig &) const override { return true; }
        void AddRenderPasses(Render::Renderer &renderer, const Render::RenderPassContext &data, const Render::ResolvedRenderViewConfig &) override
        {
            if (data._view._request_sequence == _state->_requests[0] || data._view._request_sequence == _state->_requests[1])
                renderer.EnqueuePass(&_pass);
        }

    private:
        Ref<StreamingViewIdentityState> _state;
        StreamingViewIdentityPass _pass;
    };

    inline void RunStreamingViewIdentityValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        RenderPipeline *previous_pipeline = RenderPipeline::Instance();
        FrameResource *previous_active = FrameResource::Active();
        Camera *previous_current = Camera::sCurrent, *previous_main = Camera::sMain, *previous_scene = Camera::sScene;
        Scope<RenderPipeline> owned_pipeline;
        if (previous_pipeline == nullptr)
        {
            owned_pipeline = MakeScope<RenderPipeline>();
            RenderPipeline::Register(owned_pipeline.get());
        }
        auto &pipeline = RenderPipeline::Get();
        auto *renderer = pipeline.GetRenderer();
        auto &scene_manager = SceneManagement::SceneMgr::Get();
        Ref<SceneManagement::Scene> temporary_scene;
        auto state = MakeRef<StreamingViewIdentityState>();
        StreamingViewIdentityFeature feature(state);
        bool attached = false, restored = false;
        Ref<RenderTexture> normal_target, cube_target;
        Camera normal_camera(1.0f, 0.1f, 20.0f), cube_camera(1.0f, 0.1f, 20.0f);
        const auto restore = [&]
        {
            if (restored)
                return;
            StopRenderWorkerForValidation(app, context);
            context.WaitForGpu();
            if (attached)
            {
                RequirePool(renderer->RemoveFeature(&feature), "View identity feature did not detach at the joined CPU boundary");
                attached = false;
            }
            if (temporary_scene != nullptr)
            {
                scene_manager.CloseTemporaryScene();
                scene_manager.ReleaseRetiredRuntimeScene();
                temporary_scene.reset();
            }
            FrameResource::SetActive(previous_active);
            Camera::sCurrent = previous_current;
            Camera::sMain = previous_main;
            Camera::sScene = previous_scene;
            if (owned_pipeline != nullptr)
            {
                RenderPipeline::Register(previous_pipeline);
                owned_pipeline.reset();
            }
            restored = true;
        };
        try
        {
            if (scene_manager.ActiveScene() == nullptr)
            {
                temporary_scene = scene_manager.Create("M1 actual SubmitCapture identity");
                scene_manager.OpenTemporaryScene(temporary_scene);
            }
            auto *scene = scene_manager.ActiveScene();
            RequirePool(scene != nullptr && renderer != nullptr, "View identity fixture has no active Scene or Renderer");
            normal_target = RenderTexture::Create(64u, 64u, "M1 identity 2D", ERenderTargetFormat::kDefault);
            cube_target = RenderTexture::Create(64u, String("M1 identity cube"), ERenderTargetFormat::kDefault, false, true, false);
            RequirePool(normal_target != nullptr && cube_target != nullptr && cube_target->Dimension() == ETextureDimension::kCube,
                        "View identity fixture did not create a real cubemap output");
            for (Camera *camera : {&normal_camera, &cube_camera})
            {
                camera->OutputSize(64u, 64u);
                camera->Position({0.0f, 0.0f, -2.0f});
                camera->LookTo({0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
                camera->_anti_aliasing = EAntiAliasing::kNone;
                camera->_postprocess_enabled = false;
                camera->_is_render_sky_box = false;
                camera->RecalculateMatrix(true);
            }
            normal_camera.TargetTexture(normal_target.get());
            cube_camera.TargetTexture(cube_target.get());
            Camera::sCurrent = &normal_camera;
            attached = renderer->AddFeature(&feature);
            RequirePool(attached, "View identity feature could not attach");
            RenderRequest settings = MakeCameraRenderRequest();
            settings._enable_shadows = false;
            settings._feature_flags = 0u;
            settings._force_deferred_lit = true;
            std::ofstream rows(directory / "streaming-view-identities.csv");
            rows << "async,phase,frame_id,view_id,request_sequence,array_slice,cubemap,slot,allocation_epoch\n";
            for (const bool async : {false, true})
            {
                state->_frontend.clear();
                state->_native.clear();
                app.SetMultiThreadRendering(async);
                bool normal_recorded = false, cube_recorded = false;
                state->_requests[0] = pipeline.SubmitCapture(*scene, normal_camera, settings, {}, {},
                    [&normal_recorded](bool succeeded) { normal_recorded = succeeded; });
                state->_requests[1] = pipeline.SubmitCapture(*scene, cube_camera, settings, {}, {},
                    [&cube_recorded](bool succeeded) { cube_recorded = succeeded; });
                RequirePool(state->_requests[0] != 0u && state->_requests[1] != 0u, "View identity capture requests were not admitted");
                pipeline.Render();
                const u64 frame_id = context.GetProducingFrameId();
                const u32 frame_slot = context.GetProducingFrameContext()._frame_slot;
                context.EndFrame();
                context.SealSubmissionFrame();
                context.WaitForSubmissionFrame(frame_id);
                context.WaitForGpu();
                RequirePool(normal_recorded && cube_recorded && state->_frontend.size() == 7u && state->_native.size() == 7u,
                            "Real SubmitCapture did not record one normal view and all six cubemap faces on Main and native recording");
                const auto less = [](const auto &a, const auto &b)
                {
                    return std::tie(a._request_sequence, a._array_slice, a._view_id) < std::tie(b._request_sequence, b._array_slice, b._view_id);
                };
                std::sort(state->_frontend.begin(), state->_frontend.end(), less);
                std::sort(state->_native.begin(), state->_native.end(), less);
                RequirePool(state->_frontend == state->_native, "Native recording did not retain the exact source view/slot/epoch metadata");
                std::set<u64> view_ids;
                std::array<bool, 6u> cube_faces{};
                for (const auto &row : state->_frontend)
                {
                    RequirePool(row._frame_id == frame_id && row._allocation_epoch == frame_id && row._slot == frame_slot &&
                                    view_ids.insert(row._view_id).second,
                                "Views changed the admitted frame or reused a view identity");
                    if (row._request_sequence == state->_requests[1])
                    {
                        RequirePool(row._is_cubemap && row._array_slice < cube_faces.size() && !cube_faces[row._array_slice],
                                    "Cubemap capture duplicated or misidentified a native array slice");
                        cube_faces[row._array_slice] = true;
                    }
                    else
                    {
                        RequirePool(!row._is_cubemap && row._array_slice == 0u, "Normal capture was misidentified as a cubemap face");
                    }
                }
                RequirePool(std::all_of(cube_faces.begin(), cube_faces.end(), [](bool seen) { return seen; }), "Cubemap capture omitted a face");
                for (const auto phase : {0u, 1u})
                {
                    const auto &observations = phase == 0u ? state->_frontend : state->_native;
                    for (const auto &row : observations)
                    {
                        rows << async << ',' << (phase == 0u ? "frontend" : "native") << ',' << row._frame_id << ',' << row._view_id << ','
                             << row._request_sequence << ',' << row._array_slice << ',' << row._is_cubemap << ',' << row._slot << ','
                             << row._allocation_epoch << '\n';
                    }
                }
            }
            restore();
            std::ofstream(directory / "streaming-view-identities.json")
                << "{\"passed\":true,\"routes\":[\"sync\",\"async\"],\"normal_views_per_frame\":1,\"cubemap_faces_per_frame\":6,"
                   "\"distinct_view_ids_per_frame\":7,\"frontend_native_rows\":28,\"allocator_epoch_matches\":true}\n";
        }
        catch (...)
        {
            restore();
            throw;
        }
    }

    inline void RunStreamingFrameValidation(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        const bool multi_thread_was_enabled = app._is_multi_thread_rendering.load(std::memory_order_acquire);
        const bool graphics_jobs_were_enabled = g_engine_config.enable_graphics_job;
        app.SetMultiThreadRendering(false);
        context.EndFrame();
        context.WaitForGpu();

        struct RestoreSettings
        {
            Application &_app;
            bool _multi_thread;
            bool _jobs;
            ~RestoreSettings()
            {
                _app.SetMultiThreadRendering(_multi_thread);
                g_engine_config.enable_graphics_job = _jobs;
            }
        } restore{app, multi_thread_was_enabled, graphics_jobs_were_enabled};
        g_engine_config.enable_graphics_job = true;

        constexpr u32 kFirstSeed = 0x34a1u;
        constexpr u32 kSecondSeed = 0x89c2u;
        auto first_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto first_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        auto second_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto second_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        FillUpload(first_upload.Get(), kFirstSeed);
        FillUpload(second_upload.Get(), kSecondSeed);
        auto prelude_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        constexpr u32 kPreludeSeed = 0x73e5u;
        std::array<u32, 64u> prelude_words{};
        for (u32 index = 0u; index < prelude_words.size(); ++index)
            prelude_words[index] = kPreludeSeed + index;
        std::atomic<bool> prelude_recorded{false};
        std::atomic<u64> prelude_creation_fence{0u};

        QueueGate queue_gate(device, native_context.GetValidationQueue());
        const u64 frame_before = context.GetFrameCount();
        const u64 fence_before = context.GetFenceValueCPU();
        u64 first_fence = 0u;
        u64 second_fence = 0u;
        app.SetMultiThreadRendering(true);
        try
        {
            const u64 first_submission_frame = context.ReserveSubmissionFrame();
            context.BeginSubmissionFrame(first_submission_frame);
            auto first = CommandBufferPool::Get("CMD-STREAMING first admitted group");
            first->RecordNativeCallback([first_upload, first_readback](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(first_upload.Get());
                native->RetainResource(first_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(first_readback.Get(), 0u, first_upload.Get(), 0u, 256u);
            });
            context.ExecuteCommandBuffer(first);
            CommandBufferPool::Release(first);

            // Main does not admit the next group until the worker publishes a real successful queue-submit fence for A.
            const auto first_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (context.GetFenceValueCPU() == fence_before && std::chrono::steady_clock::now() < first_deadline)
                std::this_thread::yield();
            first_fence = context.GetFenceValueCPU();
            RequirePool(first_fence > fence_before, "Worker did not submit the first group before Main produced the second");
            RequirePool(context.GetFenceValueGPU() < first_fence && !queue_gate.Expired(),
                        "Streaming submission waited for GPU completion or its queue gate expired");
            RequirePool(context.IsSubmissionFrameAdmitted(first_submission_frame) && context.HasOutstandingSubmissionFrames() &&
                            context.GetFrameCount() == frame_before,
                        "First streaming submit completed the frame before terminal admission");

            auto second = CommandBufferPool::Get("CMD-STREAMING second admitted group");
            second->RecordNativeCallback([second_upload, second_readback](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(second_upload.Get());
                native->RetainResource(second_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(second_readback.Get(), 0u, second_upload.Get(), 0u, 256u);
            });
            context.ExecuteCommandBuffer(second);
            CommandBufferPool::Release(second);
            context.EndFrame();

            const auto terminal_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!context.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < terminal_deadline)
                std::this_thread::yield();
            RequirePool(context.IsSubmissionFrameWaitingForSeal(), "Worker did not reach the unsealed terminal after draining its prefix");
            second_fence = context.GetFenceValueCPU();
            RequirePool(second_fence > first_fence && context.GetFrameCount() == frame_before,
                        "The second group was not submitted before Seal or the terminal completed early");

            // This queues kResourceUpload itself. No Custom/copy callback is admitted into the unbound suffix.
            const RHI::BufferDesc prelude_desc{256u, RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                              RHI::EMemoryUsage::kGpuOnly};
            auto prelude_buffer = GPUBuffer::Create(prelude_desc, "CMD-STREAMING actual deferred resource upload");
            RequirePool(prelude_buffer != nullptr, "Prelude GPU buffer authoring owner was not created");
            prelude_buffer->SetData(reinterpret_cast<const u8 *>(prelude_words.data()), static_cast<u32>(sizeof(prelude_words)));
            RequirePool(prelude_buffer->CreationFence() == ~u64(0) && context.GetFenceValueCPU() == second_fence &&
                            context.CaptureSubmissionProtocolSnapshot()._prelude_groups != 0u && !queue_gate.Expired(),
                        "Resource Prelude was submitted before its next-frame admission or blocked on GPU completion");

            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame(first_submission_frame);
            RequirePool(!context.HasOutstandingSubmissionFrames() && !context.HasProducingFrame() && context.GetFrameCount() == frame_before + 1u &&
                            context.LastSubmissionFrameId() == first_submission_frame &&
                            RenderingStates::DisplayData()._frame_id == first_submission_frame,
                        "Sealed streaming frame did not complete exactly once with its explicit submission identity");
            const u64 terminal_fence = context.GetFenceValueCPU();
            RequirePool(terminal_fence >= second_fence, "Terminal submission fence preceded an earlier group");
            RequirePool(!prelude_recorded.load(std::memory_order_acquire) && prelude_buffer->CreationFence() == ~u64(0) &&
                            context.GetFenceValueGPU() < terminal_fence && !queue_gate.Expired(),
                        "Future resource Prelude submitted before Begin or the previous terminal waited for GPU completion");
            const u64 prelude_submission_frame = context.ReserveSubmissionFrame();
            context.BeginSubmissionFrame(prelude_submission_frame);
            // Only after Begin may this ordinary consumer record a copy/readback of the adopted resource upload.
            auto prelude_copy = CommandBufferPool::Get("CMD-STREAMING adopted resource upload readback");
            prelude_copy->RequireState(prelude_buffer.get(), EResourceState::kCopySource);
            prelude_copy->RecordNativeCallback([&prelude_recorded, &prelude_creation_fence, prelude_buffer, prelude_readback,
                                               terminal_fence](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                const u64 creation_fence = prelude_buffer->CreationFence();
                auto *source = prelude_buffer->NativeResource().As<ID3D12Resource>();
                RequirePool(source != nullptr && creation_fence != ~u64(0) && creation_fence > terminal_fence,
                            "Adopted resource did not publish its own real upload fence before the next-frame consumer");
                native->RetainResource(source);
                native->RetainResource(prelude_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(prelude_readback.Get(), 0u, source, 0u, 256u);
                prelude_creation_fence.store(creation_fence, std::memory_order_release);
                prelude_recorded.store(true, std::memory_order_release);
            });
            context.ExecuteCommandBuffer(prelude_copy);
            CommandBufferPool::Release(prelude_copy);
            context.EndFrame();
            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame(prelude_submission_frame);
            const u64 prelude_fence = context.GetFenceValueCPU();
            RequirePool(prelude_recorded.load(std::memory_order_acquire) && prelude_fence > prelude_creation_fence.load(std::memory_order_acquire) &&
                            context.GetFenceValueGPU() < prelude_fence &&
                            context.GetFrameCount() == frame_before + 2u && prelude_submission_frame > first_submission_frame &&
                            RenderingStates::DisplayData()._frame_id == prelude_submission_frame,
                        "Next frame did not admit and submit its deferred prelude exactly once with the new identity");

            queue_gate.Release();
            context.WaitForFence(prelude_fence);
            RequirePool(!queue_gate.Expired(), "Streaming validation queue gate watchdog expired");
            CheckReadback(first_readback.Get(), kFirstSeed);
            CheckReadback(second_readback.Get(), kSecondSeed);
            CheckReadback(prelude_readback.Get(), kPreludeSeed);

            auto immediate_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
            auto immediate_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            auto before_immediate_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
            auto before_immediate_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            auto after_immediate_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
            auto after_immediate_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            constexpr u32 kBeforeImmediateSeed = 0x15b3u;
            constexpr u32 kImmediateSeed = 0x47d5u;
            constexpr u32 kAfterImmediateSeed = 0xa6e7u;
            FillUpload(before_immediate_upload.Get(), kBeforeImmediateSeed);
            FillUpload(immediate_upload.Get(), kImmediateSeed);
            FillUpload(after_immediate_upload.Get(), kAfterImmediateSeed);
            QueueGate immediate_gate(device, native_context.GetValidationQueue());
            const u64 immediate_frame = context.GetFrameCount();
            const u64 immediate_fence_before = context.GetFenceValueCPU();
            std::atomic<bool> after_immediate_recorded{false};
            const u64 immediate_submission_frame = context.ReserveSubmissionFrame();
            context.BeginSubmissionFrame(immediate_submission_frame);
            auto before_immediate = CommandBufferPool::Get("CMD-STREAMING pause prefix");
            before_immediate->RecordNativeCallback([before_immediate_upload, before_immediate_readback](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(before_immediate_upload.Get());
                native->RetainResource(before_immediate_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(before_immediate_readback.Get(), 0u, before_immediate_upload.Get(), 0u, 256u);
            });
            context.ExecuteCommandBuffer(before_immediate);
            CommandBufferPool::Release(before_immediate);
            const auto immediate_prefix_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (context.GetFenceValueCPU() == immediate_fence_before && std::chrono::steady_clock::now() < immediate_prefix_deadline)
                std::this_thread::yield();
            const u64 before_immediate_fence = context.GetFenceValueCPU();
            RequirePool(before_immediate_fence > immediate_fence_before && context.GetFenceValueGPU() < before_immediate_fence &&
                        !immediate_gate.Expired(), "Pause fixture did not submit its prefix while the GPU queue was gated");

            u64 immediate_submit_fence = 0u;
            {
                auto pause = context.PauseSubmission();
                auto after_immediate = CommandBufferPool::Get("CMD-STREAMING deferred after pause");
                after_immediate->RecordNativeCallback([&after_immediate_recorded, after_immediate_upload, after_immediate_readback]
                                                      (RHICommandBuffer *recording)
                {
                    auto *native = static_cast<D3DCommandBuffer *>(recording);
                    native->RetainResource(after_immediate_upload.Get());
                    native->RetainResource(after_immediate_readback.Get());
                    native->NativeCmdList()->CopyBufferRegion(after_immediate_readback.Get(), 0u,
                                                              after_immediate_upload.Get(), 0u, 256u);
                    after_immediate_recorded.store(true, std::memory_order_release);
                });
                context.ExecuteCommandBuffer(after_immediate);
                CommandBufferPool::Release(after_immediate);

                auto immediate = CommandBufferPool::Get("CMD-STREAMING immediate during pause");
                immediate->RecordNativeCallback([immediate_upload, immediate_readback](RHICommandBuffer *recording)
                {
                    auto *native = static_cast<D3DCommandBuffer *>(recording);
                    native->RetainResource(immediate_upload.Get());
                    native->RetainResource(immediate_readback.Get());
                    native->NativeCmdList()->CopyBufferRegion(immediate_readback.Get(), 0u, immediate_upload.Get(), 0u, 256u);
                });
                context.ExecuteCommandBufferSync(immediate);
                CommandBufferPool::Release(immediate);
                immediate_submit_fence = context.GetFenceValueCPU();
                RequirePool(immediate_submit_fence > before_immediate_fence && context.GetFenceValueGPU() < immediate_submit_fence &&
                            !after_immediate_recorded.load(std::memory_order_acquire),
                            "Immediate recording during Pause consumed deferred ingress or waited for GPU completion");
            }

            context.EndFrame();
            const auto immediate_terminal_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!context.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < immediate_terminal_deadline)
                std::this_thread::yield();
            RequirePool(context.IsSubmissionFrameWaitingForSeal() && after_immediate_recorded.load(std::memory_order_acquire),
                        "Deferred ingress did not resume after the Main owner released Pause");
            const u64 after_immediate_fence = context.GetFenceValueCPU();
            RequirePool(after_immediate_fence > immediate_submit_fence && context.GetFrameCount() == immediate_frame,
                        "Deferred ingress did not submit after the immediate command or terminal completed before Seal");
            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame(immediate_submission_frame);
            const u64 immediate_terminal_fence = context.GetFenceValueCPU();
            immediate_gate.Release();
            context.WaitForFence(immediate_terminal_fence);
            RequirePool(!immediate_gate.Expired(), "Pause fixture GPU queue gate watchdog expired");
            CheckReadback(before_immediate_readback.Get(), kBeforeImmediateSeed);
            CheckReadback(immediate_readback.Get(), kImmediateSeed);
            CheckReadback(after_immediate_readback.Get(), kAfterImmediateSeed);

            std::ofstream(directory / "streaming-frame.json")
                << "{\"passed\":true,\"actual_dx12_submit_before_seal\":true,\"first_group_fence\":" << first_fence
                << ",\"first_submission_frame\":" << first_submission_frame
                << ",\"prelude_submission_frame\":" << prelude_submission_frame
                << ",\"second_group_fence\":" << second_fence << ",\"terminal_fence\":" << terminal_fence
                << ",\"prelude_fence\":" << prelude_fence << ",\"prelude_creation_fence\":" << prelude_creation_fence.load()
                << ",\"actual_resource_upload_prelude\":true,\"prelude_words_checked\":64,\"next_frame_prelude_readback\":true"
                << ",\"first_readback\":true,\"second_readback\":true,\"pause_immediate_fence\":" << immediate_submit_fence
                << ",\"deferred_after_pause_fence\":" << after_immediate_fence
                << ",\"pause_immediate_readbacks\":true,\"gpu_wait_deferred_until_after_submit_checks\":true}\n";
        }
        catch (...)
        {
            queue_gate.Release();
            StopRenderWorkerForValidation(app, context);
            context.WaitForGpu();
            throw;
        }
        app.SetMultiThreadRendering(false);
        RunStreamingViewIdentityValidation(app, directory);
#else
        (void) app;
        (void) directory;
#endif
    }
}
