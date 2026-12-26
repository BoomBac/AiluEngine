#include "Render/Features/RenderFeature.h"
#include "Framework/Common/Log.h"
#include <algorithm>
#include <unordered_set>
#include "Render/RenderingData.h"
#include "Render/RenderFrameContext.h"
#include "Render/RenderingStates.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Vfx/VfxGpuRuntime.h"
#include "Scene/Scene.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/GraphicsContext.h"
#include "Render/StreamlineSR.h"
#include "Render/Material.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Profiler.h"
#include "Render/CommandBuffer.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#endif
#include "UI/GameUI.h"
#include "UI/UIRenderer.h"
#include "Render/FrameAllocator.h"
#include "pch.h"

//#ifdef _PIX_DEBUG
//#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
//#endif// _PIX_DEBUG

namespace Ailu::Render
{
    using SceneManagement::SceneMgr;

    RenderPipeline &RenderPipeline::Get()
    {
        if (s_instance == nullptr)
            throw std::logic_error("RenderPipeline::Get: no pipeline registered; construct and Register a RenderPipeline before scene play/update");
        return *s_instance;
    }

    RenderViewRequest MakeRenderViewRequest(const Scene &scene, const Camera &camera, const RenderRequest &settings)
    {
        RenderViewRequest request;
        request._camera = camera.CreateRenderSnapshot();
        request._settings = settings;
        request._scene_identity = scene.ID();
        request._source_camera_id = camera.RuntimeId();
        request._view_id = MakeRenderViewId(scene.ID(), camera.RuntimeId(), settings._purpose);
        if (auto *output = camera.TargetTexture(); output != nullptr)
        {
            request._output = std::dynamic_pointer_cast<RenderTexture>(output->SharedFromThis());
            AL_ASSERT_MSG(request._output != nullptr, "View output must have shared ownership.");
        }
        return request;
    }

    u64 RenderPipeline::SubmitCapture(const Scene &scene, const Camera &camera, const RenderRequest &settings,
                                     CaptureGraphCompletion completion, std::function<bool()> is_current, std::function<void(bool)> on_recorded)
    {
        AL_ASSERT(Application::IsMainThread());
        auto request = MakeRenderViewRequest(scene, camera, settings);
        if (request._output == nullptr)
        {
            if (on_recorded)
                on_recorded(false);
            return 0u;
        }
        // Capture owners commonly construct a temporary Camera each update. The output is their stable view identity.
        request._camera = camera.CreateRenderSnapshot(MakeRenderViewId(scene.ID(), request._output->ID(), ERenderPurpose::kCamera));
        const u64 sequence = ++_next_request_sequence;
        _capture_jobs.push_back({std::move(request._camera), std::move(request._output), settings, scene.ID(), sequence,
                                 std::move(is_current), std::move(completion), std::move(on_recorded)});
        return sequence;
    }

    u64 RenderPipeline::SubmitCapture(Ref<const Scene> scene, const Camera &camera, const RenderRequest &settings,
                                     CaptureGraphCompletion completion, std::function<bool()> is_current, std::function<void(bool)> on_recorded)
    {
        AL_ASSERT(Application::IsMainThread());
        if (scene == nullptr)
        {
            if (on_recorded)
                on_recorded(false);
            return 0u;
        }
        const u64 sequence = SubmitCapture(*scene, camera, settings, std::move(completion), std::move(is_current), std::move(on_recorded));
        if (sequence != 0u)
            _capture_jobs.back()._scene_owner = std::move(scene);
        return sequence;
    }

    bool RenderPipeline::AddOutputPass(const Ref<RenderPass> &pass)
    {
        AL_ASSERT(Application::IsMainThread());
        if (pass == nullptr || std::find(_output_passes.begin(), _output_passes.end(), pass) != _output_passes.end())
            return false;
        _output_passes.push_back(pass);
        return true;
    }

    bool RenderPipeline::RemoveOutputPass(const RenderPass *pass)
    {
        AL_ASSERT(Application::IsMainThread());
        return std::erase_if(_output_passes, [pass](const auto &entry) { return entry.get() == pass; }) != 0u;
    }
    
#pragma region RenderPipeline
    RenderPipeline::RenderPipeline()
    {
        Initialize();
    }
    RenderPipeline::~RenderPipeline()
    {
        if (s_instance == this)
            s_instance = nullptr;
    }

    void RenderPipeline::Initialize()
    {
        TIMER_BLOCK("RenderPipeline::Initialize()");
        _renderer = MakeScope<Renderer>();
        _gpu_vfx = MakeScope<VfxGpuRuntime>();
        _output_graph = MakeScope<RDG::RenderGraph>();
        Camera *current_camera = Camera::sCurrent != nullptr ? Camera::sCurrent : Camera::GetDefaultCamera();
        _cameras.emplace_back(current_camera);
        for (u32 frame_slot = 0u; frame_slot < _frame_res.size(); ++frame_slot)
            _frame_res[frame_slot].SetFrameSlot(frame_slot);
        _frame_res_manager = &FrameResourceManager::Get();
        _cur_frame_res = nullptr;
    }
    void RenderPipeline::Setup()
    {
        SubmissionTraceScope setup_trace(GraphicsContext::Get().GetProducingFrameId(), ESubmissionTracePhase::kFrontendSetup);
        const u32 cur_slot = _frame_res_manager->GetActiveFrameSlot();
        const u32 prev_slot = _frame_res_manager->GetPreviousFrameSlot();
        _cur_frame_res = &_frame_res[cur_slot];
        _targets.clear();
        _cameras.clear();
        if (Application::Get().IsOffscreen() && Camera::sCurrent != nullptr)
        {
            if (auto *target = Application::Get().GetOffscreenTarget(); target != nullptr)
            {
                Camera::sCurrent->OutputSize(target->Width(), target->Height());
                Camera::sCurrent->TargetTexture(target);
            }
        }
        Camera *current_camera = Camera::sCurrent != nullptr ? Camera::sCurrent : Camera::GetDefaultCamera();
        _cameras.emplace_back(current_camera);
        if (_preview_camera != nullptr && _preview_camera.get() != current_camera && _preview_target != nullptr)
        {
            const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene != nullptr && scene->ID() == _preview_source_scene_id &&
                (SceneManagement::SceneMgr::Get().IsPlaying() || SceneManagement::SceneMgr::Get().IsSimulating() || _is_preview_dirty ||
                 scene->ID() != _preview_scene_id || scene->EditRevision() != _preview_edit_revision))
            {
                _preview_camera->TargetTexture(_preview_target.get());
                _cameras.emplace_back(_preview_camera.get());
            }
        }
        auto &context = GraphicsContext::Get();
        context.BindSubmissionFrameResource(_cur_frame_res);
        _renderer->SetupFrameResource(&_frame_res[prev_slot], context.GetProducingFrameContext());
    }

    void RenderPipeline::SetPreviewCamera(const Camera *camera, RenderTexture *target)
    {
        AL_ASSERT(Application::IsMainThread());
        const auto *scene = SceneMgr::Get().ActiveScene();
        if (camera == nullptr || target == nullptr || scene == nullptr)
        {
            _preview_camera.reset();
            _preview_target.reset();
            _preview_source_id = 0u;
            _preview_source_scene_id = kInvalidObjectId;
            _preview_source_reset_revision = 0u;
            _preview_scene_id = kInvalidObjectId;
            _preview_edit_revision = 0u;
            _is_preview_dirty = true;
            return;
        }
        auto retained_target = std::dynamic_pointer_cast<RenderTexture>(target->SharedFromThis());
        AL_ASSERT_MSG(retained_target != nullptr, "Preview output must have shared ownership.");
        const bool source_changed = _preview_camera == nullptr || _preview_source_id != camera->RuntimeId() ||
                                    _preview_source_scene_id != scene->ID();
        const bool target_changed = _preview_target.get() != target ||
                                    (_preview_camera != nullptr &&
                                     (_preview_camera->OutputSize().x != target->Width() || _preview_camera->OutputSize().y != target->Height()));
        const bool history_changed = source_changed || target_changed ||
                                     _preview_source_reset_revision != camera->GetTemporalHistoryResetRevision();
        if (source_changed)
        {
            // An authoring copy allocates an independent identity once per selected source, never once per frame.
            _preview_camera = MakeRef<Camera>(*camera);
        }
        else
            _preview_camera->UpdateRenderSnapshot(*camera);
        _preview_target = std::move(retained_target);
        _preview_source_id = camera->RuntimeId();
        _preview_source_scene_id = scene->ID();
        _preview_source_reset_revision = camera->GetTemporalHistoryResetRevision();
        _preview_camera->OutputSize(target->Width(), target->Height());
        _preview_camera->TargetTexture(target);
        _preview_camera->RecalculateMatrix(true);
        if (history_changed)
        {
            _preview_camera->MarkTemporalHistoryReset();
            _is_preview_dirty = true;
        }
    }

    void RenderPipeline::Render()
    {
        SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();

        // Cache metadata is main-thread owned; frame cleanup runs on the render worker.
        GraphicsContext::Get().ProcessPendingShaderUpdates();
        GraphicsContext::Get().CollectDeferredGpuResources();
        auto &context = GraphicsContext::Get();
        // Apply window extents before reserving a frame; an active producer defers destructive resize boundaries.
        context.ApplyPendingSwapChainResizes();
        const u64 frame_index = context.ReserveSubmissionFrame();
        struct FrameReservationGuard
        {
            GraphicsContext &_context;
            u64 _frame_id;
            bool _begun = false;
            ~FrameReservationGuard()
            {
                if (!_begun)
                    _context.CancelSubmissionFrameReservation(_frame_id);
            }
        } reservation_guard{context, frame_index};
        const u64 logic_frame_index = Application::Get().GetFrameCount();
#if AILU_ENABLE_FRAME_DEBUGGER
        FrameDebugger::FrameCaptureService::BeginFrame(frame_index);
#endif
        std::erase_if(_game_view_output_cache, [logic_frame_index, this](const auto &entry)
        {
            return entry._texture != _game_view_output &&
                   entry._texture != _produced_game_view_output._texture &&
                   logic_frame_index > entry._last_used_logic_frame &&
                   logic_frame_index - entry._last_used_logic_frame > 120u;
        });
        constexpr size_t kMaxGameViewOutputCacheEntries = 8u;
        while (_game_view_output_cache.size() > kMaxGameViewOutputCacheEntries)
        {
            auto oldest = _game_view_output_cache.end();
            for (auto it = _game_view_output_cache.begin(); it != _game_view_output_cache.end(); ++it)
            {
                if (it->_texture == _game_view_output || it->_texture == _produced_game_view_output._texture)
                    continue;
                if (oldest == _game_view_output_cache.end() ||
                    it->_last_used_logic_frame < oldest->_last_used_logic_frame)
                {
                    oldest = it;
                }
            }
            if (oldest == _game_view_output_cache.end())
                break;
            _game_view_output_cache.erase(oldest);
        }
        GraphicsPipelineStateMgr::Get().TickRecipePrewarm();
        _frame_res_manager->NewFrame(frame_index);
        GraphicsContext::Get().BindSubmissionFrameResource(nullptr);
        Setup();
        context.BeginSubmissionFrame(frame_index);
        reservation_guard._begun = true;
        if (auto *ui_renderer = UI::UIRenderer::Get())
            ui_renderer->PrepareFrontend();
        for (auto *camera : _cameras)
            if (camera != nullptr)
            {
                SuperResolution::ResolveCamera(*camera);
                camera->PrepareRenderFrame(GraphicsContext::Get().GetProducingFrameId(), _renderer->GetTextureMipBias());
            }
        const Scene &scene = *SceneManagement::SceneMgr::Get().ActiveScene();
        bool has_cubemap_camera = false;
        for (auto *camera : _cameras)
        {
            if (camera != nullptr && camera->TargetTexture() != nullptr &&
                camera->TargetTexture()->Dimension() == ETextureDimension::kCube)
            {
                has_cubemap_camera = true;
                break;
            }
        }
        if (!has_cubemap_camera)
            _renderer->PrepareFrameViews(scene, _cameras);

        // Preview producers publish their targets before UI Prepare refreshes texture references.
        RenderPassContext output_context{};
        output_context._frame = GraphicsContext::Get().GetProducingFrameContext();
        for (const auto &pass : _output_passes)
            if (pass->IsActive())
                pass->OnRecordRenderGraph(*_output_graph, output_context);
        if (!_output_passes.empty())
        {
            _output_graph->Execute(GraphicsContext::Get(), output_context);
            _output_graph->EndFrame();
        }
        const bool render_ui = !Application::Get().IsOffscreen();
        const bool has_game_ui = render_ui && UI::GameUIService::Get() != nullptr && UI::GameUIService::Get()->HasWidgets();
        auto ui_cmd = render_ui ? CommandBufferPool::Get("UI") : nullptr;
        WaitHandle ui_job{nullptr};
        bool ui_submitted = false;
        struct UiCommandCleanup
        {
            Ref<CommandBuffer> &_commands;
            WaitHandle &_job;
            bool &_submitted;
            ~UiCommandCleanup()
            {
                if (_job.IsValid())
                    JobSystem::Get().Wait(_job);
                if (_commands)
                {
                    if (!_submitted)
                        _commands->Clear();
                    CommandBufferPool::Release(_commands);
                }
            }
        } ui_cleanup{ui_cmd, ui_job, ui_submitted};
        if (render_ui)
            UI::UIRenderer::Get()->Prepare();
        // Scene GPU simulation records once before any view, including independent previews.
        _gpu_vfx->BeginFrame();
        Vector<Camera *> active_cameras=_cameras;
        for (const auto &job:_capture_jobs)
            if (job._scene_identity==scene.ID() && job._camera && (!job._is_current || job._is_current()))
                active_cameras.push_back(job._camera.get());
        _gpu_vfx->PrepareScene(scene,active_cameras);
        std::unordered_set<ObjectId> prepared_gpu_scenes{scene.ID()};
        for (const auto &job : _capture_jobs)
        {
            if (job._scene_owner && job._scene_identity == job._scene_owner->ID() &&
                (!job._is_current || job._is_current()) && prepared_gpu_scenes.insert(job._scene_identity).second)
            {
                Vector<Camera *> preview_cameras;
                for (const auto &other:_capture_jobs)
                    if (other._scene_identity==job._scene_identity && other._camera && (!other._is_current || other._is_current()))
                        preview_cameras.push_back(other._camera.get());
                _gpu_vfx->PrepareScene(*job._scene_owner,preview_cameras);
            }
        }
        auto record_ui = [this, ui_cmd, frame_index]() mutable
        {
            SubmissionTraceScope ui_trace(frame_index, ESubmissionTracePhase::kUI);
            PROFILE_BLOCK_CPU("UIRender")
            // The window backbuffer is composited over the game output so the packaged Player and the
            // editor GameView show the same scene + HUD layer.
            auto *scene_color = _present_to_window
                ? (_produced_game_view_output._texture != nullptr ? _produced_game_view_output._texture.get() : GetGameViewTarget())
                : nullptr;
            auto *scene_target = _present_to_window
                ? RenderTexture::WindowBackBuffer(&Application::Get().GetWindow()) : nullptr;
            // Initialize windows while preserving the standalone scene beneath native UI.
            for (auto *backbuffer: RenderTexture::WindowBackBuffersSnapshot())
            {
                if (backbuffer == scene_target && scene_color != nullptr)
                {
                    ui_cmd->RequireState(scene_color, EResourceState::kAllShaderResource);
                    ui_cmd->Blit(scene_color, backbuffer);
                }
                else
                {
                    ui_cmd->SetRenderTarget(backbuffer);
                    ui_cmd->ClearRenderTarget(Colors::kBlack);
                }
            }
            UI::UIRenderer::Get()->Record(ui_cmd.get(), scene_color, scene_target);
            const u64 capture_session = _window_capture_session.load();
            if (capture_session != 0u)
            {
                const auto status = ImageCaptureService::GetStatus(capture_session);
                if (status._state == EImageCaptureState::kPending || status._state == EImageCaptureState::kCapturing)
                {
                    auto *backbuffer = RenderTexture::WindowBackBuffer(&Application::Get().GetWindow());
                    ImageCaptureTextureDesc source;
                    source._debug_name = "MainWindowUI";
                    source._has_explicit_restore_state = true;
                    source._restore_state = EResourceState::kRenderTarget;
                    ImageCaptureService::TryCapture(capture_session, *ui_cmd, backbuffer, source);
                }
                else
                {
                    u64 expected_session = capture_session;
                    _window_capture_session.compare_exchange_strong(expected_session, 0u);
                }
            }
        };
        // UI owns its slot's mapped geometry; the game-output producer must finish before its HUD/UI consumer.
        const bool is_parallel_ui_record = render_ui && !_present_to_window && !has_game_ui;
        if (is_parallel_ui_record)
            ui_job = JobSystem::Get().Dispatch([record_ui]() mutable { record_ui(); });
        auto capture_jobs = std::move(_capture_jobs);
        _capture_jobs.clear();
        for (const auto &job : capture_jobs)
        {
            const Scene &capture_scene = job._scene_owner != nullptr ? *job._scene_owner : scene;
            if (job._scene_identity != capture_scene.ID() || (job._is_current && !job._is_current()))
            {
                if (job._on_recorded)
                    job._on_recorded(false);
                continue;
            }
            auto *output = RenderCameraViews(*job._camera, capture_scene, job._settings, job._sequence, job._record_completion);
            if (job._on_recorded)
                job._on_recorded(output != nullptr);
        }
        const Camera *game_camera = _cameras.empty() ? nullptr : _cameras.front();
        for (auto cam: _cameras)
        {
            cam->SetRenderer(_renderer.get());
            auto *output = RenderCameraViews(*cam, scene, MakeCameraRenderRequest(), ++_next_request_sequence);
            if (cam == _preview_camera.get() && output != nullptr)
            {
                _preview_scene_id = scene.ID();
                _preview_edit_revision = scene.EditRevision();
                _is_preview_dirty = false;
            }
            _targets.push_back(output);
        }
        // Composite the display-linear scene into the LDR sRGB game surface, then draw game HUD widgets
        // on top. This pass must run after camera rendering and before the editor overlay pass samples it.
        if (has_game_ui)
        {
            auto *scene_target = _targets.empty() ? nullptr : _targets.front();
            auto *game_output = _game_view_output.get();
            if (scene_target != nullptr && game_output != nullptr &&
                game_output->Width() == scene_target->Width() && game_output->Height() == scene_target->Height())
            {
                PROFILE_BLOCK_CPU("GameUIComposite")
                auto game_ui_cmd = CommandBufferPool::Get("GameUI");
                const auto scene_handle = _output_graph->Import(scene_target);
                const auto game_handle = _output_graph->Import(game_output);
                _output_graph->AddPass("GameOutputScene", RDG::PassDesc{}, [scene_handle, game_handle](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(scene_handle);
                    (void)builder.Write(game_handle);
                }, [scene_handle, game_handle](RDG::RenderGraph &graph, CommandBuffer *commands, const RenderPassContext &)
                {
                    commands->Blit(graph.Resolve<Texture>(scene_handle), graph.Resolve<RenderTexture>(game_handle));
                });
                output_context._view._view_id = MakeRenderViewId(scene.ID(), game_output->ID(), ERenderPurpose::kCamera);
                output_context._view._scene_identity = scene.ID();
                _output_graph->Execute(GraphicsContext::Get(), output_context);
                _output_graph->EndFrame();
                // Native widget drawing retains its own resource protocol, after the scene-output Graph on DIRECT FIFO.
                game_ui_cmd->RequireState(game_output, EResourceState::kRenderTarget);
                // The game surface carries the scene image; UI drawing must load instead of clearing it.
                game_ui_cmd->SetRenderTargetLoadAction(game_output, ELoadStoreAction::kLoad);
                UI::GameUIService::Get()->RecordGameUI(game_ui_cmd.get());
                game_ui_cmd->RequireState(game_output, EResourceState::kAllShaderResource);
                GraphicsContext::Get().ExecuteCommandBuffer(game_ui_cmd);
                CommandBufferPool::Release(game_ui_cmd);
                _produced_game_view_output._texture = _game_view_output;
                _produced_game_view_output._extent = {game_output->Width(), game_output->Height()};
                _produced_game_view_output._scene_identity = scene.ID();
                _produced_game_view_output._camera_identity = game_camera != nullptr ? game_camera->RuntimeId() : 0u;
                _produced_game_view_output._frame_sequence = frame_index;
                _produced_game_view_output._has_game_ui = true;
            }
        }
        else if (auto *scene_target = _targets.empty() ? nullptr : _targets.front(); scene_target != nullptr)
        {
            if (auto retained_scene = std::dynamic_pointer_cast<RenderTexture>(scene_target->SharedFromThis()))
            {
                _produced_game_view_output._texture = std::move(retained_scene);
                _produced_game_view_output._extent = {scene_target->Width(), scene_target->Height()};
                _produced_game_view_output._scene_identity = scene.ID();
                _produced_game_view_output._camera_identity = game_camera != nullptr ? game_camera->RuntimeId() : 0u;
                _produced_game_view_output._frame_sequence = frame_index;
                _produced_game_view_output._has_game_ui = false;
            }
        }
        if (render_ui)
        {
            if (is_parallel_ui_record)
            {
                JobSystem::Get().Wait(ui_job);
                ui_job.Get();
            }
            else
                record_ui();
            GraphicsContext::Get().ExecuteCommandBuffer(ui_cmd);
            ui_submitted = true;
        }
    }
    RenderTexture *RenderPipeline::GetTarget(u16 index)
    {
        if (index < _targets.size())
            return _targets[index];
        return nullptr;
    }

    RenderTexture *RenderPipeline::EnsureGameViewOutput(u16 width, u16 height)
    {
        if (width == 0u || height == 0u)
            return nullptr;
        const u64 logic_frame_index = Application::Get().GetFrameCount();
        for (auto &entry : _game_view_output_cache)
        {
            if (entry._texture->Width() == width && entry._texture->Height() == height)
            {
                entry._last_used_logic_frame = logic_frame_index;
                _game_view_output = entry._texture;
                return _game_view_output.get();
            }
        }
        // kDefault without the linear flag is an sRGB surface: hardware encodes UI colors on write,
        // matching the swapchain composite path used by the packaged Player.
        auto texture = RenderTexture::Create(width, height, "GameViewOutput", ERenderTargetFormat::kDefault);
        if (texture == nullptr)
        {
            LOG_ERROR("RenderPipeline: failed to create the game view output surface {}x{}", width, height);
            return nullptr;
        }
        // The editor GameView keeps a raw texture pointer until its next Update; cached surfaces stay
        // alive so a resize cannot leave one frame referencing a destroyed texture.
        _game_view_output_cache.push_back({texture, logic_frame_index});
        _game_view_output = std::move(texture);
        return _game_view_output.get();
    }

    RenderTexture *RenderPipeline::GetGameViewTarget()
    {
        auto *service = UI::GameUIService::Get();
        if (service != nullptr && service->HasWidgets() && _game_view_output != nullptr)
            return _game_view_output.get();
        return GetTarget(0);
    }
    RenderTexture *RenderPipeline::RenderCameraViews(const Camera &camera, const Scene &scene, const RenderRequest &settings,
                                                    u64 sequence, const CaptureGraphCompletion &completion)
    {
        SubmissionTraceScope views_trace(GraphicsContext::Get().GetProducingFrameId(), ESubmissionTracePhase::kViews);
        auto request = MakeRenderViewRequest(scene, camera, settings);
        request._sequence = sequence;
        request._camera->PrepareRenderFrame(GraphicsContext::Get().GetProducingFrameId(), _renderer->GetTextureMipBias());
        if (request._output == nullptr || request._output->Dimension() != ETextureDimension::kCube)
            return _renderer->RenderView(request, scene, nullptr, true, completion);

        ShadowSet shadows;
        if (settings._enable_shadows)
            _renderer->PrepareShadowSet(*request._camera, scene, settings, shadows);
        RenderTexture *output = nullptr;
        for (u32 face_index = 0u; face_index < 6u; ++face_index)
        {
            request._camera = camera.CreateCubemapRenderSnapshot(static_cast<ECubemapFace>(face_index + 1u));
            request._camera->OutputSize(request._output->Width(), request._output->Height());
            request._camera->PrepareRenderFrame(GraphicsContext::Get().GetProducingFrameId(), _renderer->GetTextureMipBias());
            request._array_slice = face_index;
            request._is_cubemap = true;
            request._view_id = MakeRenderViewId(scene.ID(), camera.RuntimeId(), settings._purpose, face_index + 1u);
            output = _renderer->RenderView(request, scene, settings._enable_shadows ? &shadows : nullptr,
                                           face_index == 0u && settings._enable_shadows,
                                           face_index == 5u ? completion : CaptureGraphCompletion{});
            if (output == nullptr)
                break;
        }
        return output;
    }
    void RenderPipeline::FrameCleanup()
    {
        _renderer->FrameCleanup();
        _frame_res_manager->FrameCleanup();
    }
#pragma endregion

}// namespace Ailu
