#pragma once
#ifndef __RENDER_PIPELINE__
#define __RENDER_PIPELINE__
#include <atomic>

#include "Framework/Common/NonCopyable.h"
#include "FrameResource.h"
#include "Render/RenderViewRequest.h"

namespace Ailu::SceneManagement
{
    class Scene;
}

namespace Ailu::Render
{
    using SceneManagement::Scene;
    class Camera;
    class Renderer;
    class VfxGpuRuntime;
    class RenderPass;
    class RenderTexture;
    class AILU_API RenderPipeline : public NonCopyable
    {
    public:
        static RenderPipeline &Get();
        static RenderPipeline *Instance() { return s_instance; }
        static void Register(RenderPipeline *pipe) { s_instance = pipe; }

        RenderPipeline();
        virtual ~RenderPipeline();
        void Render();
        // Collect on the main thread during Scene update; execute after this frame's resource slot is established.
        u64 SubmitCapture(const Scene &scene, const Camera &camera, const RenderRequest &settings,
                          CaptureGraphCompletion completion = {}, std::function<bool()> is_current = {}, std::function<void(bool)> on_recorded = {});
        // Independent preview owner; uses the same renderer without changing SceneMgr's active Scene or cameras.
        u64 SubmitCapture(Ref<const Scene> scene, const Camera &camera, const RenderRequest &settings,
                          CaptureGraphCompletion completion = {}, std::function<bool()> is_current = {}, std::function<void(bool)> on_recorded = {});
        // Configure before rendering starts; Editor keeps texture presentation by default.
        void SetWindowPresentation(bool enabled) { _present_to_window = enabled; }
        bool IsPresentingToWindow() const { return _present_to_window; }
        void RequestWindowCapture(u64 session_id) { _window_capture_session.store(session_id); }
        bool AddOutputPass(const Ref<RenderPass> &pass);
        bool RemoveOutputPass(const RenderPass *pass);
        virtual void Setup();
        // Retains an independent snapshot and target; never changes or retains the source camera.
        void SetPreviewCamera(const Camera *camera, RenderTexture *target);
        bool HasPreviewCamera() const { return _preview_camera != nullptr && _preview_target != nullptr; }
        Renderer *GetRenderer() { return _renderer.get(); }
        VfxGpuRuntime *GetVfxGpuRuntime() { return _gpu_vfx.get(); }
        RenderTexture *GetTarget(u16 index = 0);
        struct ProducedGameViewOutput
        {
            Ref<RenderTexture> _texture;
            Math::Vector2UInt _extent = Math::Vector2UInt::kZero;
            ObjectId _scene_identity = kInvalidObjectId;
            u64 _camera_identity = 0u;
            u64 _frame_sequence = 0u;
            bool _has_game_ui = false;
        };
        // LDR sRGB surface that receives the final scene image plus game HUD widgets. Both the editor
        // GameView and the packaged Player consume this surface so layering and color encoding match.
        RenderTexture *EnsureGameViewOutput(u16 width, u16 height);
        RenderTexture *GetGameViewOutput() const { return _game_view_output.get(); };
        // The image a view should display: HUD-composited when game UI is active, otherwise camera 0.
        RenderTexture *GetGameViewTarget();
        const ProducedGameViewOutput &GetProducedGameViewOutput() const { return _produced_game_view_output; }
        size_t GameViewOutputCacheSize() const { return _game_view_output_cache.size(); }
        void FrameCleanup();
        // Compatibility diagnostics only; production admission/completion is tracked by explicit submission records.
        bool NeedWaitForRenderThread() const { return _is_need_wait_for_render_thread.load(); }
        void SetRenderThreadFramePending(bool is_pending) { _is_need_wait_for_render_thread.store(is_pending); }
    private:
        std::atomic<bool> _is_need_wait_for_render_thread = false;
        void Initialize();
        RenderTexture *RenderCameraViews(const Camera &camera, const Scene &scene, const RenderRequest &settings,
                                        u64 sequence, const CaptureGraphCompletion &completion = {});
    protected:
        inline static RenderPipeline *s_instance;
        Array<FrameResource, RenderConstants::kFrameCount + 1> _frame_res;
        Vector<Camera *> _cameras;
        Ref<Camera> _preview_camera;
        Ref<RenderTexture> _preview_target;
        u64 _preview_source_id = 0u;
        ObjectId _preview_source_scene_id = kInvalidObjectId;
        u64 _preview_source_reset_revision = 0u;
        ObjectId _preview_scene_id = kInvalidObjectId;
        u64 _preview_edit_revision = 0u;
        bool _is_preview_dirty = true;
        Scope<Renderer> _renderer;
        Scope<VfxGpuRuntime> _gpu_vfx;
        Vector<CaptureJob> _capture_jobs;
        u64 _next_request_sequence = 0u;
        Vector<Ref<RenderPass>> _output_passes;
        Scope<RDG::RenderGraph> _output_graph;
        Vector<RenderTexture *> _targets;
        Ref<RenderTexture> _game_view_output;
        ProducedGameViewOutput _produced_game_view_output;
        struct OutputCacheEntry
        {
            Ref<RenderTexture> _texture;
            u64 _last_used_logic_frame = 0u;
        };
        Vector<OutputCacheEntry> _game_view_output_cache;
        bool _present_to_window = false;
        std::atomic<u64> _window_capture_session = 0u;
        FrameResource *_cur_frame_res;
        FrameResourceManager *_frame_res_manager = nullptr;
    };
}// namespace Ailu

#endif// !RENDER_PIPELINE__
