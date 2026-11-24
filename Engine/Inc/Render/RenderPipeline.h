#pragma once
#ifndef __RENDER_PIPELINE__
#define __RENDER_PIPELINE__
#include <atomic>

#include "Framework/Common/NonCopyable.h"
#include "Camera.h"
#include "FrameResource.h"
#include "Renderer.h"

namespace Ailu::Render
{
    using SceneManagement::Scene;
    class AILU_API RenderPipeline : public NonCopyable
    {
    public:
        static RenderPipeline &Get() { return *s_instance; };
        static RenderPipeline *Instance() { return s_instance; }
        static void Register(RenderPipeline *pipe) { s_instance = pipe; }

        using RenderEvent = std::function<void>();
        RenderPipeline();
        virtual ~RenderPipeline() = default;
        void Initialize();
        void Destory();
        void Render();
        // Configure before rendering starts; Editor keeps texture presentation by default.
        void SetWindowPresentation(bool enabled) { _present_to_window = enabled; }
        bool IsPresentingToWindow() const { return _present_to_window; }
        void RequestWindowCapture(u64 session_id) { _window_capture_session.store(session_id); }
        virtual void Setup();
        void SetPreviewCamera(Camera *camera, RenderTexture *target);
        bool HasPreviewCamera() const { return _preview_camera != nullptr && _preview_target != nullptr; }
        Renderer *GetRenderer(u16 index = 0) { return index < _renderers.size() ? _renderers[index].get() : nullptr; };
        RenderTexture *GetTarget(u16 index = 0);
        // LDR sRGB surface that receives the final scene image plus game HUD widgets. Both the editor
        // GameView and the packaged Player consume this surface so layering and color encoding match.
        RenderTexture *EnsureGameViewOutput(u16 width, u16 height);
        RenderTexture *GetGameViewOutput() const { return _game_view_output.get(); };
        // The image a view should display: HUD-composited when game UI is active, otherwise camera 0.
        RenderTexture *GetGameViewTarget();
        void FrameCleanup();
        FrameResource *CurFrameResource() { return _cur_frame_res; }
        bool NeedWaitForRenderThread() const { return _is_need_wait_for_render_thread.load(); }
        void SetRenderThreadFramePending(bool is_pending) { _is_need_wait_for_render_thread.store(is_pending); }
    public:
        std::atomic<bool> _is_need_wait_for_render_thread = true;
    private:
        void RenderSingleCamera(const Camera &cam, Renderer &renderer, const Scene &scene);
    protected:
        virtual void BeforeReslove() {};
    protected:
        inline static RenderPipeline *s_instance;
        Array<FrameResource, RenderConstants::kFrameCount + 1> _frame_res;
        Vector<Camera *> _cameras;
        Camera *_preview_camera = nullptr;
        RenderTexture *_preview_target = nullptr;
        u32 _preview_scene_id = 0u;
        u64 _preview_edit_revision = 0u;
        bool _is_preview_dirty = true;
        Vector<Scope<Renderer>> _renderers;
        Vector<RenderTexture *> _targets;
        Ref<RenderTexture> _game_view_output;
        Vector<Ref<RenderTexture>> _game_view_output_cache;
        bool _present_to_window = false;
        std::atomic<u64> _window_capture_session = 0u;
        FrameResource *_cur_frame_res;
        FrameResourceManager *_frame_res_manager = nullptr;
    };
}// namespace Ailu

#endif// !RENDER_PIPELINE__
