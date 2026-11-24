#include "Render/RenderPipeline.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Framework/Common/JobSystem.h"
#include "Render/GraphicsContext.h"
#include "Render/StreamlineSR.h"
#include "Render/Material.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Profiler.h"
#include "Render/CommandBuffer.h"
#include "Render/ImageCapture/ImageCaptureService.h"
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
    
#pragma region RenderPipeline
    RenderPipeline::RenderPipeline()
    {
        Initialize();
    }
    void RenderPipeline::Initialize()
    {
        TIMER_BLOCK("RenderPipeline::Initialize()");
        _renderers.push_back(MakeScope<Renderer>());
        _renderers.back()->_p_cur_pipeline = this;
        Camera *current_camera = Camera::sCurrent != nullptr ? Camera::sCurrent : Camera::GetDefaultCamera();
        _cameras.emplace_back(current_camera);
        for (u32 frame_slot = 0u; frame_slot < _frame_res.size(); ++frame_slot)
            _frame_res[frame_slot].SetFrameSlot(frame_slot);
        _frame_res_manager = &FrameResourceManager::Get();
        _cur_frame_res = nullptr;
    }
    void RenderPipeline::Destory()
    {
    }

    void RenderPipeline::Setup()
    {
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
        if (_preview_camera != nullptr && _preview_target != nullptr)
        {
            const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene != nullptr && (_is_preview_dirty || scene->ID() != _preview_scene_id ||
                                     scene->EditRevision() != _preview_edit_revision))
            {
                _preview_camera->TargetTexture(_preview_target);
                _cameras.emplace_back(_preview_camera);
            }
        }
        for (auto &r: _renderers)
            r->SetupFrameResource(&_frame_res[prev_slot], _cur_frame_res);
    }

    void RenderPipeline::SetPreviewCamera(Camera *camera, RenderTexture *target)
    {
        if (_preview_camera != camera || _preview_target != target)
            _is_preview_dirty = true;
        if (_preview_camera != nullptr && _preview_camera != camera)
            _preview_camera->TargetTexture(nullptr);
        _preview_camera = camera;
        _preview_target = target;
        if (_preview_camera != nullptr)
            _preview_camera->TargetTexture(_preview_target);
    }

    void RenderPipeline::Render()
    {
        if (Application::Get()._is_multi_thread_rendering.load() && NeedWaitForRenderThread() && Application::Get().GetFrameCount() > 0u)
        {
            Application::Get().WaitForRender();
            SetRenderThreadFramePending(false);
            SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();
        }
        else if (!Application::Get()._is_multi_thread_rendering.load() || !NeedWaitForRenderThread())
            SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();
        GraphicsPipelineStateMgr::Get().TickRecipePrewarm();
        GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
        _frame_res_manager->NewFrame();
        Setup();
        for (auto *camera : _cameras)
            if (camera != nullptr)
            {
                SuperResolution::ResolveCamera(*camera);
                camera->PrepareRenderFrame(GraphicsContext::Get().GetFrameCount(), _renderers[0]->GetTextureMipBias());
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
            _renderers[0]->PrepareFrameViews(scene, _cameras);

        const bool render_ui = !Application::Get().IsOffscreen();
        const bool has_game_ui = render_ui && UI::GameUIService::Get() != nullptr && UI::GameUIService::Get()->HasWidgets();
        auto ui_cmd = render_ui ? CommandBufferPool::Get("UI") : nullptr;
        if (render_ui)
            UI::UIRenderer::Get()->Prepare();
        auto record_ui = [this, ui_cmd]() mutable
        {
            PROFILE_BLOCK_CPU("UIRender")
            // The window backbuffer is composited over the game output so the packaged Player and the
            // editor GameView show the same scene + HUD layer.
            auto *scene_color = _present_to_window
                                    ? (_game_view_output != nullptr ? _game_view_output.get()
                                                                    : (_targets.empty() ? nullptr : _targets.front()))
                                    : nullptr;
            auto *scene_target = _present_to_window
                ? RenderTexture::WindowBackBuffer(&Application::Get().GetWindow()) : nullptr;
            // Initialize windows while preserving the standalone scene beneath native UI.
            for (auto *backbuffer: RenderTexture::WindowBackBuffersSnapshot())
            {
                if (backbuffer == scene_target && scene_color != nullptr)
                    ui_cmd->Blit(scene_color, backbuffer);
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
        JobGroup ui_group;
        // The game HUD pass writes the game output target that the editor overlay samples in the same
        // frame, so both passes stay on the main recording thread whenever game UI is present.
        const bool is_parallel_ui_record = render_ui && !_present_to_window && !has_game_ui;
        if (is_parallel_ui_record)
            JobSystem::Get().Dispatch(ui_group, [record_ui]() mutable { record_ui(); });

        for (auto cam: _cameras)
        {
            cam->SetRenderer(_renderers[0].get());
//#ifdef _PIX_DEBUG
//            PIXBeginEvent(cam->HashCode(), L"DeferedRenderer");
//            RenderSingleCamera(*cam, *_renderers[0].get());
//            PIXEndEvent();
//#else
//            RenderSingleCamera(*cam, *_renderers[0].get());
//#endif
            RenderSingleCamera(*cam, *_renderers[0].get(), scene);
            if (cam == _preview_camera)
            {
                _preview_scene_id = scene.ID();
                _preview_edit_revision = scene.EditRevision();
                _is_preview_dirty = false;
            }
            _targets.push_back(_renderers[0]->TargetTexture());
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
                game_ui_cmd->Blit(scene_target, game_output);
                // The game surface carries the scene image; UI drawing must load instead of clearing it.
                game_ui_cmd->SetRenderTargetLoadAction(game_output, ELoadStoreAction::kLoad);
                UI::GameUIService::Get()->RecordGameUI(game_ui_cmd.get());
                GraphicsContext::Get().ExecuteCommandBuffer(game_ui_cmd);
                CommandBufferPool::Release(game_ui_cmd);
            }
        }
        if (is_parallel_ui_record)
            JobSystem::Get().Wait(ui_group);
        else if (render_ui)
            record_ui();
        if (render_ui)
        {
            GraphicsContext::Get().ExecuteCommandBuffer(ui_cmd);
            CommandBufferPool::Release(ui_cmd);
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
        if (_game_view_output != nullptr && _game_view_output->Width() == width &&
            _game_view_output->Height() == height)
            return _game_view_output.get();
        for (auto &texture: _game_view_output_cache)
        {
            if (texture->Width() == width && texture->Height() == height)
            {
                _game_view_output = texture;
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
        _game_view_output_cache.emplace_back(texture);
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
    void RenderPipeline::RenderSingleCamera(const Camera &cam, Renderer &renderer, const Scene &scene)
    {
        renderer.Render(cam, scene);
    }
    void RenderPipeline::FrameCleanup()
    {
        g_pRenderTexturePool->RelesaeUnusedRT();
        for (auto &r: _renderers)
            r->FrameCleanup();
        SetRenderThreadFramePending(true);
        _frame_res_manager->FrameCleanup();
    }
#pragma endregion

}// namespace Ailu
