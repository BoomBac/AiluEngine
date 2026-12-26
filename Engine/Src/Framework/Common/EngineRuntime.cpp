#include "Framework/Common/EngineRuntime.h"
#include "Framework/Common/MemoryDebugService.h"

#include "Audio/Audio.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Project/ProjectManager.h"
#include "Framework/Script/ScriptSystem.h"
#include "Platform/WinWindow.h"
#include "Physics/3D/Physics3DRuntime.h"
#include "Render/GraphicsContext.h"
#include "Render/Gizmo.h"
#include "Render/RenderDefaults.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Framework/Common/RenderDebugConfig.h"
#include "Render/RenderPipeline.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "UI/GameUI.h"
#include "UI/UIFramework.h"

#include <limits>

namespace Ailu
{
    EngineRuntime::EngineRuntime() = default;
    EngineRuntime::~EngineRuntime() = default;

    bool EngineRuntime::ResizeOffscreenTarget(u32 width, u32 height)
    {
        if (!_is_initialized || _window != nullptr || _graphics == nullptr || width == 0u || height == 0u ||
            width > std::numeric_limits<u16>::max() || height > std::numeric_limits<u16>::max())
            return false;

        _graphics->WaitForGpu();
        auto new_target = Render::RenderTexture::Create(static_cast<u16>(width), static_cast<u16>(height),
                                                        "OffscreenOutput", Render::ERenderTargetFormat::kDefault,
                                                        false, true);
        if (new_target == nullptr)
            return false;
        _offscreen_target = std::move(new_target);
        return true;
    }

    bool EngineRuntime::Initialize(const ApplicationInitContext &context, Window *window, const ApplicationDesc &desc)
    {
        if (!_is_initialized)
        {
            AssetSystemInitConfig resource_config;
            resource_config._engine_root = context._runtime_engine_root.empty() ? Path(Application::GetAiluRoot()) / "Engine/Res" : Path(context._runtime_engine_root);
            resource_config._editor_root = context._runtime_mode == EApplicationRuntimeMode::kPackagedPlayer ? Path{} : Path(Application::GetAiluRoot()) / "Editor/Res";
            resource_config._cpu_only = context._graphics_mode == EApplicationGraphicsMode::kNone;
            if (ProjectManager::Get().HasOpenedProject())
            {
                if (context._runtime_mode == EApplicationRuntimeMode::kPackagedPlayer && context._require_project)
                {
                    resource_config._runtime_manifest_path = context._runtime_manifest_path;
                    resource_config._runtime_manifest = context._runtime_manifest;
                    resource_config._runtime_manifest_data_root = Path(context._runtime_manifest_data_root);
                }
                const Project &project = ProjectManager::Get().CurrentProject();
                resource_config._project_root = project.RootDirectory();
                resource_config._project_asset_root = project.AssetDirectory();
                resource_config._project_library_root = project.LibraryDirectory();
                resource_config._project_database_path = Path(project.LibraryDirectory()) / "AssetDatabase.json";
                resource_config._cache_root = project.LibraryDirectory();
                resource_config._mount_project = true;
                resource_config._mount_editor = !project.IsReadOnly();
                resource_config._read_only = project.IsReadOnly();
            }

            // Preserve the established full-runtime initialization order for existing Editor/Player callers.
            _physics3d = MakeScope<Physics3DRuntime>();
            const auto physics_result = _physics3d->Initialize();
            if (!physics_result)
            {
                LOG_ERROR("EngineRuntime: Physics3D initialization failed: {}", physics_result._message);
                _physics3d.reset();
                return false;
            }
            if (!InitializeBase(context, window, desc, resource_config))
            {
                _physics3d.reset();
                return false;
            }
        }
        return InitializeProjectServices(context);
    }

    bool EngineRuntime::InitializeBase(const ApplicationInitContext &context, Window *window,
                                       const ApplicationDesc &desc, const AssetSystemInitConfig &resource_config)
    {
        if (_is_initialized)
            return _resources != nullptr;

        TimeMgr initialize_stage_timer;
        initialize_stage_timer.MarkLocal();
        auto log_initialize_stage = [&](const char *stage)
        {
            LOG_INFO("[StartupTiming] EngineRuntime stage={} ms={}", stage,
                     initialize_stage_timer.GetElapsedSinceLastLocalMark());
            initialize_stage_timer.MarkLocal();
        };

        _job_system = JobSystem::AcquireForRuntime(6u);
        if (!_job_system)
        {
            LOG_ERROR("EngineRuntime: another runtime already owns the process JobSystem");
            return false;
        }
        _window = window;
        _is_shutting_down = false;
        _is_initialized = true;
        _thread_pool = MakeScope<Core::ThreadPool>(6u, "GlobalThreadPool");
        log_initialize_stage("job_systems");

        const bool cpu_only = context._graphics_mode == EApplicationGraphicsMode::kNone;
        if (!cpu_only)
        {
            const Path pso_library_root = resource_config._mount_project ? resource_config._project_library_root : Path{};
            const bool pso_cache_writable = !resource_config._read_only && resource_config._runtime_manifest_path.empty();
            Render::GraphicsContext::InitGlobalContext(pso_library_root, pso_cache_writable);
            _graphics = Render::g_pGfxContext;
            if (_window != nullptr)
            {
                _graphics->RegisterWindow(_window);
                Render::RenderTexture::s_backbuffer = Render::RenderTexture::WindowBackBuffer(_window);
                _graphics->ResizeSwapChain(_window->GetNativeWindowPtr(), desc._window_width, desc._window_height);
            }
            else
            {
                Render::RenderTexture::s_backbuffer = nullptr;
                const u32 offscreen_width = desc._gameview_width != 0u ? desc._gameview_width : desc._window_width;
                const u32 offscreen_height = desc._gameview_height != 0u ? desc._gameview_height : desc._window_height;
                _offscreen_target = Render::RenderTexture::Create(static_cast<u16>(offscreen_width),
                                                                  static_cast<u16>(offscreen_height),
                                                                  "OffscreenOutput", Render::ERenderTargetFormat::kDefault,
                                                                  false, true);
                if (_offscreen_target == nullptr)
                {
                    LOG_ERROR("EngineRuntime: failed to create offscreen output texture.");
                    Shutdown();
                    return false;
                }
            }
        }
        log_initialize_stage("graphics_context");

        _resources = MakeScope<AssetSystem>();
        AssetSystemInitConfig configured_resources = resource_config;
        configured_resources._cpu_only = cpu_only;
        if (_resources->Initialize(configured_resources) != 0)
        {
            Shutdown();
            return false;
        }
        if (!cpu_only)
        {
            _render_defaults = MakeScope<Render::RenderDefaults>();
            if (!_render_defaults->Initialize(*_resources))
            {
                Shutdown();
                return false;
            }
            // RenderDefaults can publish hundreds of shader variants before project services.
            // Drain at the completed owner-thread bootstrap boundary, before Gizmo/UI load their shaders.
            _graphics->ProcessPendingShaderUpdates();
        }
        log_initialize_stage("resource_system");
        MemoryDebugService::Get().RecordLifecycleMarker("engine_ready", cpu_only ? "base_cpu_only" : "base");
        return true;
    }

    bool EngineRuntime::InitializeProjectServices(const ApplicationInitContext &context)
    {
        if (!_is_initialized || _resources == nullptr)
            return false;
        if (_project_services_initialized)
            return true;
        const bool cpu_only = context._graphics_mode == EApplicationGraphicsMode::kNone;

        TimeMgr initialize_stage_timer;
        initialize_stage_timer.MarkLocal();
        auto log_initialize_stage = [&](const char *stage)
        {
            LOG_INFO("[StartupTiming] EngineRuntime stage={} ms={}", stage,
                     initialize_stage_timer.GetElapsedSinceLastLocalMark());
            initialize_stage_timer.MarkLocal();
        };

        if (!_physics3d)
        {
            _physics3d = MakeScope<Physics3DRuntime>();
            const auto physics_result = _physics3d->Initialize();
            if (!physics_result)
            {
                LOG_ERROR("EngineRuntime: Physics3D initialization failed: {}", physics_result._message);
                ShutdownProjectServices();
                return false;
            }
        }
        log_initialize_stage("physics3d_runtime");

        if (!cpu_only)
        {
            _scripts = MakeScope<ScriptSystem>();
            if (_scripts->Initialize() != 0)
            {
                ShutdownProjectServices();
                return false;
            }
            log_initialize_stage("script_system");
        }

        if (!cpu_only)
        {
            AudioDeviceConfig audio_config;
            audio_config._enabled = context._enable_audio;
            audio_config._device_name = context._audio_device_name;
            audio_config._sample_rate = context._audio_sample_rate;
            audio_config._max_voices = context._audio_max_voices;
            audio_config._max_streaming_voices = context._audio_max_streaming_voices;
            Audio::Initialize(audio_config);
            _audio_initialized = true;

            Render::Gizmo::Initialize();
            _gizmo_initialized = true;
            if (!_ui_initialized)
            {
                UI::UIManager::Init();
                UI::UIManager::Get()->SetDefaultFont(_render_defaults->DefaultFont());
                _ui_initialized = true;
            }
            UI::GameUIService::Init();
            _game_ui_initialized = true;
            log_initialize_stage("audio_gizmo_ui");
        }
        _scenes = MakeScope<SceneManagement::SceneMgr>(_physics3d.get());
        log_initialize_stage("scene_manager");
        _project_services_initialized = true;
        MemoryDebugService::Get().RecordLifecycleMarker("engine_ready", cpu_only ? "cpu_only" : "project_services");
        return true;
    }

    bool EngineRuntime::InitializeUIOnly()
    {
        if (!_is_initialized || _resources == nullptr || _ui_initialized)
            return _ui_initialized;
        UI::UIManager::Init();
        if (_render_defaults)
        {
            UI::UIManager::Get()->SetDefaultFont(_render_defaults->DefaultFont());
        }
        _ui_initialized = true;
        _ui_only_manager_owned = true;
        return true;
    }

    void EngineRuntime::ShutdownProjectServices()
    {
        if (!_is_initialized)
            return;

        WaitForGpu();

        if (_scenes)
        {
            SceneManagement::SceneShutdownContext context;
            context._scripts = _scripts.get();
            _scenes->ShutdownScenes(context);
            _scenes.reset();
        }

        if (_physics3d)
        {
            _physics3d->BeginShutdown();
            _physics3d->Drain();
            const auto result = _physics3d->Shutdown();
            if (result)
                _physics3d.reset();
            else
                LOG_ERROR("EngineRuntime: Physics3D shutdown failed: {}", result._message);
        }

        if (_scripts)
        {
            _scripts->Finalize();
            _scripts.reset();
        }

        if (_gizmo_initialized)
        {
            Render::Gizmo::Shutdown();
            _gizmo_initialized = false;
        }

        if (_game_ui_initialized)
        {
            UI::GameUIService::Shutdown();
            _game_ui_initialized = false;
        }

        if (_ui_initialized && !_ui_only_manager_owned)
        {
            UI::UIManager::Shutdown();
            _ui_initialized = false;
        }

        if (_audio_initialized)
        {
            Audio::Shutdown();
            _audio_initialized = false;
        }

        _project_services_initialized = false;
    }

    void EngineRuntime::BeginShutdown()
    {
        if (!_is_initialized || _is_shutting_down)
            return;

        _is_shutting_down = true;
        if (_physics3d)
            _physics3d->BeginShutdown();
        if (_resources)
            _resources->BeginShutdown();
    }

    void EngineRuntime::WaitForGpu()
    {
        if (!_is_initialized)
            return;

        if (_job_system)
            _job_system->Wait();
        if (_graphics)
            _graphics->WaitForGpu();
        // GPU completion callbacks may enqueue jobs while the fence is being waited on.
        if (_job_system)
            _job_system->Wait();
    }

    void EngineRuntime::Drain()
    {
        if (!_is_initialized)
            return;

        if (_physics3d)
            _physics3d->Drain();
        if (_resources)
            _resources->Drain();
        if (_job_system)
            _job_system->Wait();
        if (_graphics)
            _graphics->WaitForGpu();
        // GPU post-submit callbacks may enqueue jobs after the first JobSystem wait.
        if (_job_system)
            _job_system->Wait();
        if (_resources)
            _resources->Finalize();
    }

    void EngineRuntime::Shutdown()
    {
        if (!_is_initialized)
            return;

        BeginShutdown();
        Drain();
#if AILU_ENABLE_FRAME_DEBUGGER
        // CPU recording is joined. Detach pending capture transports before their shared readback service shuts down.
        Render::FrameDebugger::FrameCaptureService::CancelCapture();
#endif
        Render::ImageCaptureService::Shutdown();

        _ui_only_manager_owned = false;
        ShutdownProjectServices();
        if (_ui_initialized)
        {
            UI::UIManager::Shutdown();
            _ui_initialized = false;
        }

        _render_defaults.reset();
        if (_resources)
        {
            _resources->ReleaseRuntimeResources();
            _resources.reset();
        }
        _offscreen_target.reset();
        if (_graphics)
        {
            if (_window)
                _graphics->UnRegisterWindow(_window);
            Render::GraphicsContext::FinalizeGlobalContext();
            _graphics = nullptr;
        }

        _job_system.reset();
        _thread_pool.reset();
        _window = nullptr;
        _project_services_initialized = false;
        _is_initialized = false;
    }
}
