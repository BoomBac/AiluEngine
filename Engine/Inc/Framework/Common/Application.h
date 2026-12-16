#pragma once
#ifndef __APPLICATION_H__
#define __APPLICATION_H__
#include "Framework/Core/Delegate.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/String.h"
#include "Framework/Math/Vector.hpp"
#include <thread>
#include <atomic>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <type_traits>
#include <utility>
#include "Framework/Common/Container.hpp"
#include "Framework/Common/RawEventQueue.h"
#include "Platform/WinInputBackend.h"
#include "generated/Application.gen.h"

namespace Ailu
{
    using Math::Vector2f;
    class Window;
    class Event;
    class Layer;
    class LayerStack;
    class InputSystem;
    class WindowCloseEvent;
    class WindowFocusEvent;
    class WindowLostFocusEvent;
    class WindowMinimizeEvent;
    class WindowResizeEvent;
    class WindowMovedEvent;
    class DragFileEvent;
    class MouseButtonPressedEvent;
    class MouseButtonReleasedEvent;
    class MouseMovedEvent;
    class MouseScrollEvent;
    class MouseSetCursorEvent;
    class KeyPressedEvent;
    class KeyReleasedEvent;
    class TextInputEvent;
    namespace Render
    {
        class RenderPipeline;
    }

    namespace Build
    {
        struct PackageManifest;
    }
    class ImGUILayer;
    class EngineRuntime;
    class Physics3DRuntime;
    namespace Render
    {
        class RenderTexture;
        class RenderDefaults;
    }
    using Render::RenderPipeline;

    AENUM()
    enum class EApplicationState
    {
        EApplicationState_None,
        EApplicationState_Running,
        EApplicationState_Pause,
        EApplicationState_Exit,
        kShuttingDown
    };
    struct AILU_API ApplicationDesc
    {
        u32 _window_width = 1600u, _window_height = 900u;
        u32 _gameview_width = 1600u, _gameview_height = 900u;
        u32 _window_flags = 0u;
    };

    enum class EApplicationGraphicsMode
    {
        kWindowed,
        kHiddenCompat,
        kOffscreen,
        kNone,
    };

    enum class EApplicationRuntimeMode
    {
        kEditor,
        kPackagedPlayer,
    };

    struct AILU_API ApplicationInitContext
    {
        WString _project_file_path;
        Vector<WString> _arguments;

        bool _require_project = true;
        bool _ui_only = false;
        WString _launcher_recent_file_path;
        WString _launcher_config_dir;
        WString _ui_only_capture_directory;
        bool _ui_only_template_close_smoke = false;
        WString _ui_only_template_create_parent;
        WString _ui_only_template_root;
        String _ui_only_theme_preset = "Dark";
        bool _enable_audio = true;
        String _audio_device_name;
        u32 _audio_sample_rate = 48000u;
        u32 _audio_max_voices = 128u;
        u32 _audio_max_streaming_voices = 8u;
        bool _batch = false;
        EApplicationRuntimeMode _runtime_mode = EApplicationRuntimeMode::kEditor;
        EApplicationGraphicsMode _graphics_mode = EApplicationGraphicsMode::kWindowed;
        WString _runtime_project_root;
        WString _runtime_engine_root;
        WString _runtime_asset_root;
        WString _runtime_user_data_root;
        WString _runtime_startup_scene;
        WString _runtime_manifest_path;
        String _scene_path;
        f32 _fixed_delta_seconds = 0.0f;
        u32 _render_width = 0u;
        u32 _render_height = 0u;
        // Borrowed for the synchronous Initialize call; the caller owns the parsed manifest.
        const Build::PackageManifest *_runtime_manifest = nullptr;
        WString _runtime_manifest_data_root;
    };

    enum class ECursorType
    {
        kArrow,
        kSizeNS,  // 上下
        kSizeEW,  // 左右
        kSizeNESW,// ↘↖ 对角
        kSizeNWSE,// ↗↙ 对角
        kSizeAll, // 四向
        kHand
    };
    enum class ECursorPriority : u8
    {
        kFallback = 0,
        kNormal,
        kHigh
    };

    struct ObjectLayer
    {
        String _name;
        u32    _value;
        u32    _bit_pos;
    };

    class MainThreadDispatcher
    {
    public:
        template<typename Func>
        auto Enqueue(Func &&func) -> std::future<typename std::invoke_result_t<Func>>
        {
            using R = typename std::invoke_result_t<Func>;

            auto task = std::make_shared<std::packaged_task<R()>>(std::forward<Func>(func));
            std::future<R> fut = task->get_future();

            {
                std::lock_guard<std::mutex> lock(_mutex);
                _tasks.push([task]()
                            { (*task)(); });
            }

            return fut;
        }

        void PumpTasks()
        {
            std::queue<std::function<void()>> localQueue;
            {
                std::lock_guard<std::mutex> lock(_mutex);
                std::swap(localQueue, _tasks);
            }

            while (!localQueue.empty())
            {
                localQueue.front()();
                localQueue.pop();
            }
        }

    private:
        std::mutex _mutex;
        std::queue<std::function<void()>> _tasks;
    };

    class AILU_API Application
    {
        DECLARE_DELEGATE(before_update);
        DECLARE_DELEGATE(after_update);
        DECLARE_DELEGATE(before_render);
        // Main-thread boundary after frame commands are recorded, before Present/end-frame submission.
        DECLARE_DELEGATE(after_render);
        DECLARE_DELEGATE(on_window_resize,Window*,Vector2f);
    public:
        Application();
        static Window *FocusedWindow() { return s_focus_window; };
    public:
#ifdef COMPANY_ENV
        static constexpr double kTargetFrameRate = 60;
#else
        static constexpr double kTargetFrameRate = 60;
#endif// COMPLY
        static constexpr double kMsPerUpdate = 16.66;
        static constexpr double kMsPerRender = 1000.0 / kTargetFrameRate;
        static constexpr f32 kFixedDeltaTime = 1.0f / 60.0f;
        static constexpr u32 kMaxFixedStepsPerFrame = 4u;
        inline static double s_target_framecount;
        inline static double s_target_lag = kMsPerRender;
        /// @brief 返回当前exe所在目录
        /// @return 目录 c:/xxx/xxx/
        static WString GetWorkingPath();
        /// @brief 返回当前应用程序缓存目录
        /// @return 目录 working_path/cache/
        static WString GetAppCachePath();
        static void SetAppCachePath(const WString &app_cache_path);
        static const WString &GetProjectRootPath();
        static const WString &GetStoredProjectRootPath() { return s_project_root_path; }
        static void SetProjectRootPath(const WString &project_root_path);
        static void SetEngineConfigPath(const WString &engine_config_path, const WString &fallback_path = {});
        static const WString &GetEngineConfigPath() { return s_engine_config_path; }
        static const WString &GetEngineConfigFallbackPath() { return s_engine_config_fallback_path; }
        /// @brief 获取用户目录，c:/UserName/
        /// @return 用户目录
        static WString GetUserHomePath();
        static WString GetAiluRoot();
        static Application& Get();
        static Application *Instance() { return sp_instance; }
        static bool IsMainThread();
        virtual ~Application();
        void UpdatePlatformEventState(Event &e);
        virtual int Initialize();
        int Initialize(ApplicationDesc desc) { return Initialize(desc, ApplicationInitContext{}); }
        int Initialize(ApplicationDesc desc,const ApplicationInitContext& init_ctx);
        virtual void Finalize();
        virtual void Tick(f32 delta_time);
        void ReloadEngineConfig();
        // Main-only writes run after Seal at a CPU-quiescent boundary; an empty queue never drains rendering.
        void QueueRenderConfigUpdate(std::function<void()> update);
        // Configuration changes defer until Seal; explicit disabling drains/cancels and joins before returning.
        void RequestMultiThreadRendering(bool enabled);
        void SetMultiThreadRendering(bool enabled);
        void RequestInterFrameStreaming(bool enabled);
        void SetInterFrameStreaming(bool enabled);

        void PushLayer(Layer *layer);
        void PushOverLayer(Layer *layer);

        // Compatibility only: the facade captures pending legacy completion or the last admitted exact ID.
        void WaitForRender();
        // Do not wait for Main's own unsealed producer; immutable authoring callers keep their ordered-prefix contract.
        void WaitForPendingRenderFrame();
        void CleanupSubmittedRenderFrame();
        void NotifyRender();
        void NotifyRenderFailure(const char *reason);

        void SetCursor(ECursorType type, ECursorPriority priority = ECursorPriority::kNormal);

        [[nodiscard]] Window &GetWindow() { return *_p_window; }
        Window *GetWindowPtr() { return _p_window.get(); }
        Physics3DRuntime *GetPhysics3DRuntime() const;
        Render::RenderDefaults *GetRenderDefaults() const;
        Render::RenderTexture *GetOffscreenTarget() const;
        bool ResizeOffscreenTarget(u32 width, u32 height);
        EApplicationGraphicsMode GetGraphicsMode() const { return _graphics_mode; }
        bool IsBatchMode() const { return _is_batch_mode; }
        bool IsUIOnlyMode() const { return _ui_only_mode; }
        u64 UIOnlyCaptureSession() const { return _ui_only_capture_session; }
        bool IsOffscreen() const { return _graphics_mode == EApplicationGraphicsMode::kOffscreen; }
        bool IsCpuOnly() const { return _graphics_mode == EApplicationGraphicsMode::kNone; }
        void RequestExit() { _state.store(EApplicationState::EApplicationState_Exit); }
        InputSystem &GetInputSystem() { return *_input_system; }
        InputSystem *GetInputSystemPtr() { return _input_system.get(); }

        // Deterministic gameplay harness owners disable automatic frame stepping
        // and drive InputSystem/SceneMgr explicitly with fixed steps.
        void SetAutomaticInputUpdateEnabled(bool enabled) { _automatic_input_update.store(enabled); }
        bool IsAutomaticInputUpdateEnabled() const { return _automatic_input_update.load(); }
        void SetAutomaticSceneUpdateEnabled(bool enabled) { _automatic_scene_update.store(enabled); }
        bool IsAutomaticSceneUpdateEnabled() const { return _automatic_scene_update.load(); }
        /// @brief 返回逻辑帧
        /// @return 
        u64 GetFrameCount() const { return _frame_count.load(std::memory_order_relaxed); }
        i64 GetLogicFrameBeginNs() const { return _logic_frame_begin_ns; }
        const Array<ObjectLayer,32>& GetObjectLayers() const {return _object_layers;}
        const ObjectLayer& NameToLayer(const String& name);
        const EApplicationState State() const {return _state.load();}
        LayerStack &GetLayerStack() { return *_layer_stack; }
        bool _is_playing_mode = false;
        bool _is_simulate_mode = false;
        std::atomic<bool> _automatic_input_update = true;
        std::atomic<bool> _automatic_scene_update = true;
        std::atomic<bool> _is_multi_thread_rendering = false;
        MainThreadDispatcher _dispatcher;
    protected:
        virtual bool OnWindowClose(WindowCloseEvent &e);
        virtual bool OnGetFocus(WindowFocusEvent &e);
        virtual bool OnLostFocus(WindowLostFocusEvent &e);
        virtual bool OnWindowMinimize(WindowMinimizeEvent &e);
        virtual bool OnWindowResize(WindowResizeEvent &e);
        virtual bool OnWindowMove(WindowMovedEvent &e);
        virtual bool OnDragFile(DragFileEvent &e);
        virtual bool OnMouseDown(MouseButtonPressedEvent& e);
        virtual bool OnMouseUp(MouseButtonReleasedEvent& e);
        virtual bool OnMouseMove(MouseMovedEvent& e);
        virtual bool OnMouseScroll(MouseScrollEvent& e);
        virtual bool OnKeyDown(KeyPressedEvent& e);
        virtual bool OnKeyUp(KeyReleasedEvent& e);
        virtual bool OnTextInput(TextInputEvent &e);
        virtual bool OnSetCursor(MouseSetCursorEvent &e);

        virtual void OnEvent(Event &e);

        void LogicLoop();
        void TickModalFrame();
        bool _is_executing_frame = false;
        bool _is_executing_modal_frame = false;
        void BeginFrame();
        void UpdateInputAndEvents(f32 delta_time);
        void UpdateResources(f32 delta_time);
        void UpdateLayers(f32 delta_time);
        void UpdateScenes(f32 delta_time);
        void PrepareRender();
        void RenderFrame();
        void RenderEditor();
        void RenderUIOnly();
        void PresentFrame();
        void EndFrame();
        void LoadEngineConfig();
        void BeginCursorFrame();
        void SetCursorInternal(ECursorType type);
        EngineRuntime *GetEngineRuntime() const { return _runtime.get(); }
        bool InitializeProjectServicesForHandoff(const ApplicationInitContext &context);
        void ShutdownProjectServicesForHandoff();
        void SetUIOnlyMode(bool ui_only) { _ui_only_mode = ui_only; }
        void SetCanPersistEngineConfig(bool allow) { _can_persist_engine_config = allow; }
        bool CreateAndPushImGuiLayerForHandoff();
        void DestroyImGuiLayerForRollback();
    protected:
        inline static Application *sp_instance = nullptr;
        inline static Window *s_focus_window = nullptr;
        inline static WString s_project_root_path;
        inline static WString s_engine_config_path;
        inline static WString s_engine_config_fallback_path;
        inline static WString s_app_cache_path;
        inline static std::thread::id s_main_thread_id;

        LayerStack *_layer_stack = nullptr;
        ImGUILayer *_p_imgui_layer = nullptr;
        Scope<Window> _p_window = nullptr;
        Scope<InputSystem> _input_system;
        WinInputBackend _win_input_backend;
        std::atomic<bool> _is_handling_event;
        std::thread *_p_event_handle_thread;
        RenderPipeline *_pipeline = nullptr;
        std::atomic<EApplicationState> _state = EApplicationState::EApplicationState_None;
        double _render_lag = 0.0;
        double _update_lag = 0.0;
        f32 _fixed_accumulator = 0.0f;
        Array<ObjectLayer,32> _object_layers;
        ECursorType _cursor_type = ECursorType::kArrow;
        ECursorPriority _cursor_priority = ECursorPriority::kFallback;
        bool _is_client_cursor_context = true;
        bool _is_batch_mode = false;
        bool _ui_only_mode = false;
        bool _can_persist_engine_config = true;
        u64 _ui_only_capture_session = 0u;
        u64 _ui_only_capture_warmup_frames = 60u;
        EApplicationGraphicsMode _graphics_mode = EApplicationGraphicsMode::kWindowed;
        f32 _fixed_delta_seconds = 0.0f;
    private:

        i32 _pending_render_mode = -1;
        Vector<std::function<void()>> _render_config_updates;
        std::atomic<u64> _frame_count{0u};
        i64 _logic_frame_begin_ns = 0; // Main-only submission latency proxy origin, not physical input time.
        Scope<Core::RawEventQueue> _raw_event_queue;
        Scope<EngineRuntime> _runtime;
        //maybe editor
        std::atomic<bool> _has_drop_files = false;
        std::mutex _drop_files_mtx;
        Vector<WString> _drop_files;
        Vector2f _drop_mouse_pos = Vector2f::kZero;
        bool _has_drop_mouse_pos = false;
    };
}// namespace Ailu

#endif// !APPLICATION_H__
