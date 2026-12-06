#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/SmartPtr.h"

namespace Ailu
{
    struct ApplicationDesc;
    struct ApplicationInitContext;
    class Window;
    class ResourceMgr;
    struct ResourceMgrInitConfig;
    using ResourceSystem = ResourceMgr;
    class ScriptSystem;
    class JobSystem;
    class Physics3DRuntime;

    namespace Core
    {
        class ThreadPool;
    }

    namespace Render
    {
        class GraphicsContext;
        class RenderDefaults;
        class RenderTexture;
    }

    namespace SceneManagement
    {
        class SceneMgr;
    }

    class AILU_API EngineRuntime final
    {
    public:
        EngineRuntime();
        EngineRuntime(const EngineRuntime &) = delete;
        EngineRuntime &operator=(const EngineRuntime &) = delete;
        ~EngineRuntime();

        bool Initialize(const ApplicationInitContext &context, Window *window, const ApplicationDesc &desc);
        bool InitializeBase(const ApplicationInitContext &context, Window *window, const ApplicationDesc &desc,
                            const ResourceMgrInitConfig &resource_config);
        bool InitializeProjectServices(const ApplicationInitContext &context);
        void ShutdownProjectServices();
        bool InitializeUIOnly();
        Render::RenderDefaults *GetRenderDefaults() const { return _render_defaults.get(); }
        Physics3DRuntime *GetPhysics3DRuntime() const { return _physics3d.get(); }
        Render::RenderTexture *GetOffscreenTarget() const { return _offscreen_target.get(); }
        bool ResizeOffscreenTarget(u32 width, u32 height);
        void BeginShutdown();
        void WaitForGpu();
        void Drain();
        void Shutdown();

    private:
        Scope<Core::ThreadPool> _thread_pool;
        Scope<JobSystem> _job_system;
        Scope<ResourceSystem> _resources;
        Scope<Render::RenderDefaults> _render_defaults;
        Scope<ScriptSystem> _scripts;
        Scope<Physics3DRuntime> _physics3d;
        Scope<SceneManagement::SceneMgr> _scenes;
        Render::GraphicsContext *_graphics = nullptr;
        Window *_window = nullptr;
        Ref<Render::RenderTexture> _offscreen_target;
        bool _audio_initialized = false;
        bool _gizmo_initialized = false;
        bool _ui_initialized = false;
        bool _ui_only_manager_owned = false;
        bool _game_ui_initialized = false;
        bool _is_initialized = false;
        bool _project_services_initialized = false;
        bool _is_shutting_down = false;
    };
}
