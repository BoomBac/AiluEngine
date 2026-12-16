#include <thread>
#include <algorithm>
#include "Framework/Common/StringConversion.h"
#include "Framework/Common/ThreadName.h"
#include "Framework/Common/LogAppender.h"
#include "Render/RenderingStates.h"
#include "Framework/Common/Application.h"
#include "Scene/Scene.h"
#include "Framework/Events/LayerStack.h"
#include "Framework/Events/WindowEvent.h"
#include "Framework/Events/KeyEvent.h"
#include "Framework/Events/MouseEvent.h"
#include "Input/InputSystem.h"
#include "Audio/Audio.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/EngineRuntime.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include <chrono>
#include <mutex>
#include <stdexcept>
#include "Framework/Script/ScriptSystem.h"
#include "Framework/Common/TimeMgr.h"
#ifdef DEAR_IMGUI
#include "Framework/ImGui/ImGuiLayer.h"
#include "Render/ImGuiRenderer.h"
#endif
#include "Platform/WinWindow.h"
#include "UI/UIRenderer.h"
#include "UI/UIFramework.h"
#include "UI/UILayer.h"
#include "UI/GameUI.h"
#include "pch.h"
#include <Render/Gizmo.h>
#ifdef AL_PLATFORM_WINDOWS
//WINDOWS marco CSIDL_PROFILE
#include <Shlobj.h>
#endif

#include "Framework/Common/Input.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/StackTrace.h"
#include "Framework/Common/ThreadPool.h"
#include "Objects/Type.h"
#include "Objects/JsonArchive.h"
#include "Render/Features/VolumetricClouds.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/FrameResource.h"
#include "Render/GpuResource.h"
#include "Render/Texture.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#endif
#include "Project/ProjectManager.h"
#include <cmath>

#if defined(TRACY_ENABLE)
#include "tracy/Tracy.hpp"
#endif

//#define SEPARATE_LOGIC_THREAD 1

using namespace Ailu::Render;

namespace Ailu
{
    namespace
    {
        constexpr u64 kUiOnlyCaptureWarmupFrames = 60u;
    }

    Application::Application() = default;
    Application::~Application() = default;
    Render::RenderDefaults *Application::GetRenderDefaults() const
    {
        return _runtime ? _runtime->GetRenderDefaults() : nullptr;
    }

    Physics3DRuntime *Application::GetPhysics3DRuntime() const { return _runtime ? _runtime->GetPhysics3DRuntime() : nullptr; }

    namespace
    {
        const char *ApplicationStateToString(EApplicationState state)
        {
            switch (state)
            {
                case EApplicationState::EApplicationState_None:
                    return "EApplicationState_None";
                case EApplicationState::EApplicationState_Running:
                    return "EApplicationState_Running";
                case EApplicationState::EApplicationState_Pause:
                    return "EApplicationState_Pause";
                case EApplicationState::EApplicationState_Exit:
                    return "EApplicationState_Exit";
                case EApplicationState::kShuttingDown:
                    return "kShuttingDown";
                default:
                    return "EApplicationState_None";
            }
        }
    }

#define BIND_EVENT_HANDLER(f) std::bind(&Application::f, this, std::placeholders::_1)

    void Application::LoadEngineConfig()
    {
        JsonArchive ar;
        g_engine_config._enable_inter_frame_streaming = false; // Missing legacy fields retain the opt-in default on reload too.
        const WString runtime_config_path = (std::filesystem::path(GetWorkingPath()) / L"EngineConfig.json").wstring();
        const WString &load_path = std::filesystem::is_regular_file(runtime_config_path)
                                       ? runtime_config_path
                                       : std::filesystem::is_regular_file(s_engine_config_path) || s_engine_config_fallback_path.empty()
                                             ? s_engine_config_path
                                             : s_engine_config_fallback_path;
        LOG_INFO(L"Loading EngineConfig from {}", load_path);
        ar.Load(load_path);
        const Type *type = EngineConfig::StaticType();
        for (auto &it: type->GetProperties())
            it.Deserialize(&g_engine_config, ar);
    }

    void Application::QueueRenderConfigUpdate(std::function<void()> update)
    {
        if (!IsMainThread())
            throw std::logic_error("Render configuration updates require the application Main owner");
        if (!update)
            throw std::invalid_argument("Render configuration update requires a callback");
        _render_config_updates.push_back(std::move(update));
    }

    void Application::ReloadEngineConfig()
    {
        QueueRenderConfigUpdate([this]
        {
            LoadEngineConfig();
            _pending_render_mode = g_engine_config.isMultiThreadRender ? 1 : 0;
            LOG_INFO(L"Reloaded engine config");
        });
    }

    void Application::RequestMultiThreadRendering(bool enabled)
    {
        if (g_pGfxContext != nullptr && g_pGfxContext->HasProducingFrame())
        {
            _pending_render_mode = enabled ? 1 : 0;
            return;
        }
        SetMultiThreadRendering(enabled);
    }

    void Application::RequestInterFrameStreaming(bool enabled)
    {
        QueueRenderConfigUpdate([this, enabled]
        {
            g_engine_config._enable_inter_frame_streaming = enabled;
            _pending_render_mode = _is_multi_thread_rendering.load(std::memory_order_acquire) ? 1 : 0;
        });
    }
    void Application::SetInterFrameStreaming(bool enabled)
    {
        if (!IsMainThread())
            throw std::logic_error("Inter-frame mode changes require the Main owner");
        if (g_pGfxContext != nullptr && g_pGfxContext->HasProducingFrame())
        {
            RequestInterFrameStreaming(enabled);
            return;
        }
        const bool previous = g_engine_config._enable_inter_frame_streaming;
        g_engine_config._enable_inter_frame_streaming = enabled;
        try
        {
            SetMultiThreadRendering(_is_multi_thread_rendering.load(std::memory_order_acquire));
        }
        catch (...)
        {
            g_engine_config._enable_inter_frame_streaming = previous;
            throw;
        }
    }
    void Application::SetMultiThreadRendering(bool enabled)
    {
        if (!IsMainThread())
            throw std::logic_error("Render mode changes require the Main owner");
        enabled = enabled && !IsCpuOnly();
        const bool old_enabled = _is_multi_thread_rendering.load(std::memory_order_acquire);
        const bool has_producer = g_pGfxContext != nullptr && g_pGfxContext->HasProducingFrame();
        const bool has_outstanding = g_pGfxContext != nullptr && g_pGfxContext->HasOutstandingSubmissionFrames();
        const u32 requested_capacity = enabled && g_engine_config._enable_inter_frame_streaming ? 2u : 1u;
        const bool capacity_matches = g_pGfxContext == nullptr || g_pGfxContext->RequestedSubmissionFrameCapacity() == requested_capacity;
        if (old_enabled == enabled && capacity_matches && (enabled || (!has_producer && !has_outstanding)))
        {
            _pending_render_mode = -1;
            return;
        }
        if (has_producer && enabled)
            throw std::logic_error("Cannot start/change the render worker during frontend production; request a frame-boundary mode change");
        if (g_pGfxContext != nullptr && !has_producer)
        {
            try
            {
                g_pGfxContext->DrainSubmissionFrames();
                g_pGfxContext->FlushPendingCommands();
            }
            catch (...)
            {
                _pending_render_mode = -1;
                _is_multi_thread_rendering.store(false, std::memory_order_release);
                g_pGfxContext->SetMultiThreadRendering(false);
                throw;
            }
        }
        _pending_render_mode = -1;
        if (g_pGfxContext == nullptr)
        {
            _is_multi_thread_rendering.store(enabled, std::memory_order_release);
            return;
        }
        if (enabled)
        {
            try
            {
                g_pGfxContext->SetMultiThreadRendering(true);
                g_pGfxContext->SetSubmissionFrameCapacity(requested_capacity);
            }
            catch (...)
            {
                _is_multi_thread_rendering.store(false, std::memory_order_release);
                g_pGfxContext->SetMultiThreadRendering(false);
                throw;
            }
        }
        _is_multi_thread_rendering.store(enabled, std::memory_order_release);
        if (!enabled)
            g_pGfxContext->SetMultiThreadRendering(false);
    }

    WString Application::GetWorkingPath()
    {
#ifdef AL_PLATFORM_WINDOWS
        TCHAR path[MAX_PATH];
        GetModuleFileName(NULL, path, MAX_PATH);
        return PathUtils::ExtarctDirectory(WString(path));
#else
        AL_ASSERT(AL_PLATFORM_WINDOWS == 1)
#endif// WINDOWS
    }
    WString Application::GetAppCachePath()
    {
        if (s_app_cache_path.empty())
            s_app_cache_path = GetWorkingPath() + L"cache/";
        return s_app_cache_path;
    }
    void Application::SetAppCachePath(const WString &app_cache_path)
    {
        s_app_cache_path = PathUtils::NormalizeDirectoryPath(app_cache_path);
    }
    void Application::SetEngineConfigPath(const WString &engine_config_path, const WString &fallback_path)
    {
        s_engine_config_path = PathUtils::FormatFilePath(engine_config_path);
        s_engine_config_fallback_path = fallback_path.empty() ? WString{} : PathUtils::FormatFilePath(fallback_path);
    }
    const WString& Application::GetProjectRootPath()
    {
        return ProjectManager::Get().CurrentProject().RootDirectory();
    }

    void Application::SetProjectRootPath(const WString &project_root_path)
    {
        s_project_root_path = PathUtils::NormalizeDirectoryPath(project_root_path);
    }

    WString Application::GetUserHomePath()
    {
        wchar_t userProfile[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPath(NULL, CSIDL_PROFILE, NULL, 0, userProfile)))
        {
            return PathUtils::FormatFilePath(WString(userProfile)) + L"/";
        }
        else
        {
            LOG_ERROR("Application::GetUseHomePath: Get User Profile Path Failed");
            return L"";
        }
    }

    WString Application::GetAiluRoot()
    {
        static WString root;
        if (root.empty())
        {
#ifdef AILU_SOURCE_ROOT
            root = PathUtils::NormalizeDirectoryPath(ToWChar(AILU_SOURCE_ROOT));
#else
            root = PathUtils::NormalizeDirectoryPath(GetWorkingPath());
#endif
        }
        return root;
    }

    int Application::Initialize()
    {
        ApplicationDesc desc;
        desc._window_width = 1600;
        desc._window_height = 900;
        desc._gameview_width = 1600;
        desc._gameview_height = 900;
        return Initialize(desc,ApplicationInitContext{});
    }

    int Application::Initialize(ApplicationDesc desc,const ApplicationInitContext& init_ctx)
    {
        AL_ASSERT_MSG(sp_instance == nullptr, "Application already init!");
        TimeMgr initialize_stage_timer;
        initialize_stage_timer.MarkLocal();
        auto log_initialize_stage = [&](const char *stage)
        {
            LOG_INFO("[StartupTiming] Application stage={} ms={}", stage,
                     initialize_stage_timer.GetElapsedSinceLastLocalMark());
            initialize_stage_timer.MarkLocal();
        };
        _is_batch_mode = init_ctx._batch;
        _ui_only_mode = init_ctx._ui_only;
        _can_persist_engine_config = !_ui_only_mode && !_is_batch_mode;
        _ui_only_capture_warmup_frames = kUiOnlyCaptureWarmupFrames;
        _graphics_mode = init_ctx._graphics_mode;
        _fixed_delta_seconds = init_ctx._fixed_delta_seconds;
        if (init_ctx._graphics_mode == EApplicationGraphicsMode::kHiddenCompat)
            desc._window_flags |= EWindowFlags::kWindow_Hidden;
        Enum::InitTypeInfo();
        Allocator::Init();
        _raw_event_queue = MakeScope<Core::RawEventQueue>();
        TimeMgr::Init();
        TimeMgr::Get().Initialize();
        TimeMgr::Get().Mark();
        sp_instance = this;
        s_main_thread_id = std::this_thread::get_id();
        LogMgr::Get().AddAppender(new FileAppender);
        //Load ini
        {
            ProjectManager::Init();
            auto& proj_mgr = ProjectManager::Get();
            const bool is_packaged_player = init_ctx._runtime_mode == EApplicationRuntimeMode::kPackagedPlayer;
            const bool project_opened = !init_ctx._require_project ||
                                        (is_packaged_player
                                             ? proj_mgr.OpenRuntimeProject(init_ctx._runtime_project_root,
                                                                           init_ctx._runtime_asset_root,
                                                                           init_ctx._runtime_user_data_root,
                                                                           init_ctx._runtime_startup_scene)
                                             : proj_mgr.OpenProject(init_ctx._project_file_path));
            if (!project_opened)
            {
                LOG_ERROR(L"Open {} project failed!", is_packaged_player ? L"runtime" : L"editor");
                return -1;
            }
            if (init_ctx._require_project)
            {
                Project& project = proj_mgr.CurrentProject();
                s_project_root_path = GetProjectRootPath();
                LOG_INFO(L"ProjectRoot: {}", s_project_root_path);
                LoadEngineConfig();
            }
            else
            {
                s_project_root_path.clear();
                if (!s_engine_config_path.empty() || !s_engine_config_fallback_path.empty())
                    LoadEngineConfig();
            }
            _is_multi_thread_rendering.store(g_engine_config.isMultiThreadRender);
            if (_graphics_mode == EApplicationGraphicsMode::kNone)
                _is_multi_thread_rendering.store(false);
        }
        log_initialize_stage("project_and_config");
        const Path engine_root = init_ctx._runtime_engine_root.empty() ? Path(GetAiluRoot()) / "Engine/Res" : Path(init_ctx._runtime_engine_root);
        //LogMgr::Get().AddAppender(new ConsoleAppender());
        if (_graphics_mode != EApplicationGraphicsMode::kOffscreen && _graphics_mode != EApplicationGraphicsMode::kNone)
        {
            const String window_title = g_engine_config.isMultiThreadRender && !_ui_only_mode ? "AiluEngine -mt" : "AiluEngine";
            _p_window = std::move(WindowFactory::Create(window_title, desc._window_width, desc._window_height,
                                                        desc._window_flags, engine_root / "Icons"));
            _p_window->SetEventHandler(BIND_EVENT_HANDLER(OnEvent));
            s_focus_window = _p_window.get();
        }
        log_initialize_stage("window");
        if (_graphics_mode != EApplicationGraphicsMode::kNone)
        {
            _input_system = MakeScope<InputSystem>();
            _win_input_backend.Initialize(*_input_system, _p_window.get());
        }
        log_initialize_stage("input");
        _layer_stack = AL_NEW_TAG(EMemoryTag::kCore, LayerStack);
        //PushLayer(new UI::UILayer());
#ifdef DEAR_IMGUI
        //初始化imgui gfx时要求imgui window已经初始化
        if (_p_window != nullptr && init_ctx._runtime_mode != EApplicationRuntimeMode::kPackagedPlayer && !_ui_only_mode)
            _p_imgui_layer = AL_NEW_TAG(EMemoryTag::kUi, ImGUILayer, engine_root);
#endif// DEAR_IMGUI
        _runtime = MakeScope<EngineRuntime>();
        bool runtime_initialized = false;
        if (init_ctx._require_project)
            runtime_initialized = _runtime->Initialize(init_ctx, _p_window.get(), desc);
        else
        {
            AssetSystemInitConfig resource_config;
            resource_config._engine_root = engine_root;
            resource_config._editor_root = Path(GetAiluRoot()) / "Editor/Res";
            resource_config._cache_root = GetAppCachePath();
            resource_config._cpu_only = init_ctx._graphics_mode == EApplicationGraphicsMode::kNone;
            runtime_initialized = _runtime->InitializeBase(init_ctx, _p_window.get(), desc, resource_config);
        }
        if (!runtime_initialized)
            return -1;
        if (init_ctx._ui_only && !_runtime->InitializeUIOnly())
            return -1;
        if (init_ctx._ui_only && !init_ctx._ui_only_capture_directory.empty())
        {
            Render::ImageCaptureSequenceDesc capture;
            capture._frame_count = 1u;
            capture._output_format = Render::EImageCaptureOutputFormat::kPng;
            capture._output_directory = init_ctx._ui_only_capture_directory;
            capture._file_prefix = "LauncherShell";
            capture._tone_map_hdr = false;
            _ui_only_capture_session = Render::ImageCaptureService::BeginSequence(capture);
            if (_ui_only_capture_session == 0u)
                return -1;
        }
        if (g_pGfxContext != nullptr)
        {
            try
            {
                g_pGfxContext->SetSubmissionFrameCapacity(_is_multi_thread_rendering.load(std::memory_order_acquire) &&
                                                         g_engine_config._enable_inter_frame_streaming ? 2u : 1u);
            }
            catch (...)
            {
                _is_multi_thread_rendering.store(false, std::memory_order_release);
                g_pGfxContext->SetMultiThreadRendering(false);
                throw;
            }
        }
        log_initialize_stage("engine_runtime");
#ifdef DEAR_IMGUI
        if (_p_imgui_layer != nullptr)
            PushLayer(_p_imgui_layer);
#endif// DEAR_IMGUI
        SetThreadName("MainThread");
    #if defined(TRACY_ENABLE)
        tracy::SetThreadName("MainThread");
    #endif
        _state.store(EApplicationState::EApplicationState_Running);
        _render_lag = s_target_lag;
        _update_lag = s_target_lag;
        _is_handling_event.store(true);
        LOG_INFO("Application Initialize Success with {} s", 0.001f * TimeMgr::Get().GetElapsedSinceLastMark());
        _before_update += []()
        {
            if constexpr (Profiler::IsEngineProfilerEnabled())
                Profiler::Get().BeginFrame();
        };
        _after_update += [this]()
        {
            if constexpr (Profiler::IsEngineProfilerEnabled())
                Profiler::Get().EndFrame();
            Core::ThreadPool::Get().ClearRecords();
            _frame_count.fetch_add(1u, std::memory_order_relaxed);
        };
        return 0;
    }

    bool Application::InitializeProjectServicesForHandoff(const ApplicationInitContext &context)
    {
        return _runtime != nullptr && _runtime->InitializeProjectServices(context);
    }

    void Application::ShutdownProjectServicesForHandoff()
    {
        if (_runtime != nullptr)
            _runtime->ShutdownProjectServices();
    }

    bool Application::CreateAndPushImGuiLayerForHandoff()
    {
#ifdef DEAR_IMGUI
        if (_p_window != nullptr && !IsOffscreen() && !IsCpuOnly() && _p_imgui_layer == nullptr)
        {
            _p_imgui_layer = AL_NEW_TAG(EMemoryTag::kUi, ImGUILayer, AssetSystem::EngineResRootPath());
            Render::ImGuiRenderer::Init();
            PushLayer(_p_imgui_layer);
        }
#endif
        return true;
    }

    void Application::DestroyImGuiLayerForRollback()
    {
#ifdef DEAR_IMGUI
        if (_p_imgui_layer != nullptr)
        {
            if (_layer_stack != nullptr)
                _layer_stack->PopLayer(_p_imgui_layer);
            AL_DELETE(_p_imgui_layer);
            _p_imgui_layer = nullptr;
        }
        if (!IsOffscreen())
            Render::ImGuiRenderer::Shutdown();
#endif
    }

    Render::RenderTexture *Application::GetOffscreenTarget() const
    {
        return _runtime != nullptr ? _runtime->GetOffscreenTarget() : nullptr;
    }

    bool Application::ResizeOffscreenTarget(u32 width, u32 height)
    {
        if (!IsOffscreen() || _runtime == nullptr || !_runtime->ResizeOffscreenTarget(width, height))
            return false;
        if (Camera::sCurrent != nullptr)
        {
            Camera::sCurrent->OutputSize(static_cast<u16>(width), static_cast<u16>(height));
            Camera::sCurrent->TargetTexture(GetOffscreenTarget());
        }
        return true;
    }

    void Application::Finalize()
    {
        std::exception_ptr boundary_failure;
        bool can_save_engine_config = _can_persist_engine_config && !_is_batch_mode && !_ui_only_mode && !s_engine_config_path.empty();
        if (can_save_engine_config && ProjectManager::Get().HasOpenedProject())
            can_save_engine_config = !ProjectManager::Get().CurrentProject().IsReadOnly();
        if (can_save_engine_config)
        {
            const WString runtime_config_path = (std::filesystem::path(GetWorkingPath()) / L"EngineConfig.json").wstring();
            const WString &save_path = std::filesystem::is_regular_file(runtime_config_path)
                                           ? runtime_config_path
                                           : std::filesystem::is_regular_file(s_engine_config_path) || s_engine_config_fallback_path.empty()
                                                 ? s_engine_config_path
                                                 : s_engine_config_fallback_path;
            LOG_INFO(L"Saving EngineConfig to {}", save_path);
            JsonArchive ar;
            const Type *type = EngineConfig::StaticType();
            for (auto &it: type->GetProperties())
                it.Serialize(&g_engine_config, ar);
            ar.Save(save_path);
        }
        _state.store(EApplicationState::kShuttingDown);
        if (_p_window != nullptr) _p_window->SetRelativeMouseMode(false);
        _is_handling_event.store(false);
        if (g_pGfxContext != nullptr)
        {
            if (!g_pGfxContext->HasProducingFrame())
            {
                try
                {
                    g_pGfxContext->DrainSubmissionFrames();
                    g_pGfxContext->FlushPendingCommands();
                }
                catch (...)
                {
                    boundary_failure = std::current_exception();
                    LOG_ERROR("Render teardown boundary failed; stopping the worker before propagating the failure");
                }
            }
            // A still-producing frame has no legal full drain; Stop explicitly aborts it and joins all recording owners.
            g_pGfxContext->SetMultiThreadRendering(false);
            _is_multi_thread_rendering.store(false);
        }
        if (_runtime)
            _runtime->WaitForGpu();
        AL_DELETE(_layer_stack);
        _p_imgui_layer = nullptr;
        if (_runtime)
        {
            _runtime->BeginShutdown();
            _runtime->Drain();
            _runtime->Shutdown();
            _runtime.reset();
        }
        if (_input_system != nullptr)
            _win_input_backend.Shutdown(*_input_system);
        _input_system.reset();
        Input::SetupPlatformInput(nullptr);
        _p_window.reset();
        _raw_event_queue.reset();
        TimeMgr::Get().Finalize();
        TimeMgr::Shutdown();
        ProjectManager::Shutdown();
        Allocator::Shutdown();
        s_focus_window = nullptr;
        sp_instance = nullptr;
        if (boundary_failure)
            std::rethrow_exception(boundary_failure);
    }

    void Application::Tick(f32 delta_time)
    {
        TimeMgr::Get().Reset();
#if defined(SEPARATE_LOGIC_THREAD)
        if (_is_batch_mode)
        {
            while (State() != EApplicationState::EApplicationState_Exit)
            {
                InputRouteState::Get().BeginFrame();
                if (_p_window != nullptr)
                    _p_window->OnUpdate();
                LogicLoop();
                _dispatcher.PumpTasks();
            }
            LOG_INFO("Exit");
            return;
        }
        std::thread logic_thread = std::thread([&]()
                                               {
            SetThreadName("LogicThread");
#if defined(TRACY_ENABLE)
            tracy::SetThreadName("LogicThread");
#endif
            while (State() == EApplicationState::EApplicationState_Running || State() == EApplicationState::EApplicationState_Pause)
            {
                LogicLoop();
            }
            LOG_INFO("Exit Logic Thread"); });
        while (State() != EApplicationState::EApplicationState_Exit)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            InputRouteState::Get().BeginFrame();
            {
                PROFILE_BLOCK_CPU("Application::WindowUpdate")
                if (_p_window != nullptr)
                    _p_window->OnUpdate();
            }
            {
                PROFILE_BLOCK_CPU("Application::PumpTasks")
                _dispatcher.PumpTasks();
            }
            if (State() == EApplicationState::EApplicationState_Pause)
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }

        if (logic_thread.joinable())
            logic_thread.join();
#else
        while (State() != EApplicationState::EApplicationState_Exit)
        {
            InputRouteState::Get().BeginFrame();
            {
                PROFILE_BLOCK_CPU("Application::WindowUpdate")
            if (_p_window != nullptr)
                _p_window->OnUpdate();
            }
            {
                PROFILE_BLOCK_CPU("Application::LogicLoop")
                LogicLoop();
            }
            {
                PROFILE_BLOCK_CPU("Application::PumpTasks")
                _dispatcher.PumpTasks();
            }
            if (State() == EApplicationState::EApplicationState_Pause)
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
#endif
        LOG_INFO("Exit");

    }
    void Application::PushLayer(Layer *layer)
    {
        _layer_stack->PushLayer(layer);
    }
    void Application::PushOverLayer(Layer *layer)
    {
        _layer_stack->PushOverLayer(layer);
    }
    void Application::WaitForRender()
    {
        CpuDiagnosticScope diagnostic_scope("application.wait_for_render");
        PROFILE_BLOCK_CPU("Application::WaitForRender")
        // Compatibility entrypoint only; ordinary production uses frame credit or explicit-ID/finite drain operations.
        // The facade selects a pending legacy lifecycle before a prior normal frame's already-completed identity.
        if (g_pGfxContext != nullptr)
            g_pGfxContext->WaitForSubmissionFrame();
    }

    void Application::WaitForPendingRenderFrame()
    {
        CpuDiagnosticScope diagnostic_scope("application.wait_pending_render");
        PROFILE_BLOCK_CPU("application.wait_pending_render");
        auto *context = g_pGfxContext;
        if (context == nullptr || context->HasProducingFrame())
            return;
        // An unsealed producer keeps its immutable authoring/prefix contract; waiting here must never wait for Main's own Seal.
        context->DrainSubmissionFrames();
        context->FlushPendingCommands();
    }

    void Application::CleanupSubmittedRenderFrame()
    {
        if (_ui_only_mode)
        {
            Render::FrameResourceManager::Get().FrameCleanup();
        }
        else if (auto *pipeline = Render::RenderPipeline::Instance())
            pipeline->FrameCleanup();
    }

    void Application::NotifyRender()
    {
        if (g_pGfxContext != nullptr)
            g_pGfxContext->NotifyLegacyWorkerFrame();
    }

    void Application::NotifyRenderFailure(const char *reason)
    {
        // Worker owns exact failure outcomes and wakes its own waiters; Application only requests the lifecycle exit.
        (void) reason;
        RequestExit();
    }

    void Application::SetCursor(ECursorType type, ECursorPriority priority)
    {
        if ((u8) priority < (u8) _cursor_priority)
            return;
        _cursor_type = type;
        _cursor_priority = priority;
        SetCursorInternal(_cursor_type);
    }

    Application &Application::Get()
    {
        return *sp_instance;
    }
    bool Application::IsMainThread()
    {
        return std::this_thread::get_id() == s_main_thread_id;
    }
    bool Application::OnWindowClose(WindowCloseEvent &e)
    {
        if (auto *manager = UI::UIManager::Get()) manager->ClosePopups(e._window);
        if (e._window == s_focus_window)
            s_focus_window = nullptr;
        if (e._window == _p_window.get())
        {
            _state.store(EApplicationState::EApplicationState_Exit);
            _is_handling_event.store(false);
            NotifyRender();
        }
        return false;
    }
    const ObjectLayer &Application::NameToLayer(const String &name)
    {
        auto it = std::find_if(_object_layers.begin(), _object_layers.end(), [&](const ObjectLayer &cur_layer) -> bool
                               { return name == cur_layer._name; });
        return it == _object_layers.end() ? _object_layers[1] : *it;
    }
    bool Application::OnLostFocus(WindowLostFocusEvent &e)
    {
        if (e._window == s_focus_window)
            s_focus_window = nullptr;
        if (auto *ui_manager = UI::UIManager::Get())
            ui_manager->OnWindowLostFocus(e._window);
        if (auto *game_ui = UI::GameUIService::Get())
            game_ui->OnWindowLostFocus(e._window);
        //s_target_lag = 1000.0f / 5.0f;
        return true;
    }
    bool Application::OnGetFocus(WindowFocusEvent &e)
    {
        s_focus_window = e._window;
        s_target_lag = kMsPerRender;
        _state.store(EApplicationState::EApplicationState_Running);
        return true;
    }
    bool Application::OnWindowMinimize(WindowMinimizeEvent &e)
    {
        if (e._window != _p_window.get())
            return false;
        _state.store(EApplicationState::EApplicationState_Pause);
        TimeMgr::Get().Reset();
        LOG_WARNING("Application state: {}", ApplicationStateToString(State()))
        return false;
    }
    bool Application::OnWindowResize(WindowResizeEvent &e)
    {
        if (_p_window != nullptr && e._window == _p_window.get() && e.GetWidth() > 0.0f && e.GetHeight() > 0.0f)
        {
            // Native restore may deliberately avoid activation, so resize must resume a minimized Main window without a focus event.
            auto expected_state = EApplicationState::EApplicationState_Pause;
            if (_state.compare_exchange_strong(expected_state, EApplicationState::EApplicationState_Running))
                TimeMgr::Get().Reset();
        }
        GraphicsContext::Get().ResizeSwapChain(e._handle,(u32)e.GetWidth(), (u32)e.GetHeight());
        LOG_INFO("Window resize: {}x{}", e.GetWidth(), e.GetHeight());
        _on_window_resize_delegate.Invoke(e._window,Vector2f{e.GetWidth(), e.GetHeight()});
        return false;
    }
    bool Application::OnWindowMove(WindowMovedEvent &e)
    {
        if (e._window != _p_window.get())
            return true;
        // Native move/size now drives frames; keep simulation time advancing.
        return true;
    }
    bool Application::OnDragFile(DragFileEvent &e)
    {
        if (e.GetDragedFilesPath().empty())
            return false;
        std::lock_guard lock(_drop_files_mtx);
        _drop_files = e.GetDragedFilesPath();
        _drop_mouse_pos = e.HasPosition() ? Vector2f(e.GetX(), e.GetY()) : Input::GetMousePos(e._window);
        _has_drop_mouse_pos = true;
        _has_drop_files = true;
        return false;
    }

    void Application::UpdatePlatformEventState(Event &e)
    {
        switch (e.GetEventType())
        {
        case EEventType::kWindowClose:
            Input::NotifyWindowClosed(e._window);
            break;
        case EEventType::kWindowLostFocus:
            Input::NotifyFocusLost();
            break;
        case EEventType::kMouseModeChanged:
            if (e._window == _p_window.get() && _input_system != nullptr) _input_system->InvalidateMouseDelta();
            break;
        case EEventType::kKeyPressed:
            Input::NotifyKeyPressed(static_cast<EKey>(static_cast<KeyPressedEvent &>(e).GetKeyCode()));
            break;
        case EEventType::kKeyReleased:
            Input::NotifyKeyReleased(static_cast<EKey>(static_cast<KeyReleasedEvent &>(e).GetKeyCode()));
            break;
        case EEventType::kMouseButtonPressed:
            Input::NotifyKeyPressed(static_cast<EKey>(static_cast<MouseButtonPressedEvent &>(e).GetButton()));
            break;
        case EEventType::kMouseButtonReleased:
            Input::NotifyKeyReleased(static_cast<EKey>(static_cast<MouseButtonReleasedEvent &>(e).GetButton()));
            break;
        case EEventType::kMouseMoved:
        {
            auto &mouse_event = static_cast<MouseMovedEvent &>(e);
            Input::NotifyMouseMove(e._window, Vector2f(mouse_event.GetX(), mouse_event.GetY()));
            break;
        }
        default:
            break;
        }

        if (e.GetEventType() == EEventType::kWindowModalTick)
        {
            TickModalFrame();
            e.SetHandled();
            return;
        }
        EventDispather dispather(e);
        dispather.Dispatch<WindowCloseEvent>(BIND_EVENT_HANDLER(OnWindowClose));
        dispather.Dispatch<WindowFocusEvent>(BIND_EVENT_HANDLER(OnGetFocus));
        dispather.Dispatch<WindowLostFocusEvent>(BIND_EVENT_HANDLER(OnLostFocus));
        dispather.Dispatch<DragFileEvent>(BIND_EVENT_HANDLER(OnDragFile));
        dispather.Dispatch<WindowMinimizeEvent>(BIND_EVENT_HANDLER(OnWindowMinimize));
        dispather.Dispatch<WindowResizeEvent>(BIND_EVENT_HANDLER(OnWindowResize));
        dispather.Dispatch<WindowMovedEvent>(BIND_EVENT_HANDLER(OnWindowMove));
        dispather.Dispatch<MouseSetCursorEvent>(BIND_EVENT_HANDLER(OnSetCursor));
    }

    void Application::OnEvent(Event &e)
    {
        if (!_is_handling_event.load())
            return;
        if (_ui_only_mode && e.GetEventType() == EEventType::kKeyPressed &&
            static_cast<KeyPressedEvent &>(e).GetKeyCode() == kESCAPE)
        {
            if (_p_window != nullptr)
                _p_window->RequestClose();
            e.SetHandled();
            return;
        }
        UpdatePlatformEventState(e);
        if (e.GetEventType() == EEventType::kWindowModalTick || e.GetEventType() == EEventType::kMouseModeChanged)
            return;
#if defined(SEPARATE_LOGIC_THREAD)
        EventDispather dispather(e);
        dispather.Dispatch<MouseButtonReleasedEvent>(BIND_EVENT_HANDLER(OnMouseUp));
        dispather.Dispatch<MouseButtonPressedEvent>(BIND_EVENT_HANDLER(OnMouseDown));
        dispather.Dispatch<MouseMovedEvent>(BIND_EVENT_HANDLER(OnMouseMove));
        dispather.Dispatch<MouseScrollEvent>(BIND_EVENT_HANDLER(OnMouseScroll));
        dispather.Dispatch<KeyPressedEvent>(BIND_EVENT_HANDLER(OnKeyDown));
        dispather.Dispatch<KeyReleasedEvent>(BIND_EVENT_HANDLER(OnKeyUp));
        dispather.Dispatch<TextInputEvent>(BIND_EVENT_HANDLER(OnTextInput));
#else
#ifdef DEAR_IMGUI
        if (_p_imgui_layer != nullptr && _p_imgui_layer->ShouldBlockEngineInputEvent(e))
        {
            e.SetHandled();
            return;
        }
#endif
        for (auto it = _layer_stack->end(); it != _layer_stack->begin();)
        {
            (*--it)->OnEvent(e);
            if (e.Handled()) break;
        }
#endif
    }

    bool Application::OnMouseDown(MouseButtonPressedEvent &e)
    {
        _raw_event_queue->Push<MouseButtonPressedEvent>(e);
        return true;
    }

    bool Application::OnMouseUp(MouseButtonReleasedEvent &e)
    {
        _raw_event_queue->Push<MouseButtonReleasedEvent>(e);
        return true;
    }

    bool Application::OnMouseMove(MouseMovedEvent &e)
    {
        _raw_event_queue->Push<MouseMovedEvent>(e);
        return true;
    }

    bool Application::OnMouseScroll(MouseScrollEvent &e)
    {
        _raw_event_queue->Push<MouseScrollEvent>(e);
        return true;
    }

    bool Application::OnKeyDown(KeyPressedEvent &e)
    {
        _raw_event_queue->Push<KeyPressedEvent>(e);
        return true;
    }

    bool Application::OnKeyUp(KeyReleasedEvent &e)
    {
        _raw_event_queue->Push<KeyReleasedEvent>(e);
        return true;
    }

    bool Application::OnTextInput(TextInputEvent &e)
    {
        _raw_event_queue->Push<TextInputEvent>(e);
        return true;
    }

    bool Application::OnSetCursor(MouseSetCursorEvent &e)
    {
        _is_client_cursor_context = e.IsClientArea();
        if (_is_client_cursor_context)
        {
            SetCursorInternal(_cursor_type);
            return true;
        }
        if (e.GetCursorType() != MouseSetCursorEvent::kUseCurrentCursor)
            SetCursorInternal(static_cast<ECursorType>(e.GetCursorType()));
        return true;
    }

    void Application::TickModalFrame()
    {
#if !defined(SEPARATE_LOGIC_THREAD)
        if (!IsMainThread() || !_is_handling_event.load() || _is_batch_mode ||
            State() != EApplicationState::EApplicationState_Running || _is_executing_frame ||
            _is_executing_modal_frame)
            return;
        _is_executing_modal_frame = true;
        struct ModalFrameGuard
        {
            bool &_active;
            ~ModalFrameGuard() { _active = false; }
        } guard{_is_executing_modal_frame};
        InputRouteState::Get().BeginFrame();
        LogicLoop();
        _dispatcher.PumpTasks();
#endif
    }

    void Application::LogicLoop()
    {
        if (_is_executing_frame || State() == EApplicationState::EApplicationState_Exit)
            return;
        _is_executing_frame = true;
        struct FrameGuard
        {
            bool &_active;
            ~FrameGuard() { _active = false; }
        } guard{_is_executing_frame};
#if defined(TRACY_ENABLE)
        ZoneScopedN("Application::LogicLoop");
#endif
        const f32 delta_time = _fixed_delta_seconds > 0.0f ? _fixed_delta_seconds : TimeMgr::s_delta_time;
        if (State() == EApplicationState::EApplicationState_Pause)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            return;
        }
        BeginFrame();
        UpdateInputAndEvents(delta_time);
        // 处理窗口信息之后，才会进入暂停状态，也就是说暂停状态后的第一帧还是会执行，
        // 这样会导致计时器会留下最后一个时间戳，再次回到渲染时，会有一个非常大的 lag 使得 update 错误。
        if (State() == EApplicationState::EApplicationState_Pause || State() == EApplicationState::EApplicationState_Exit)
            return;

        UpdateResources(delta_time);
        UpdateLayers(delta_time);
        if (_ui_only_mode)
        {
            RenderUIOnly();
        }
        else
        {
            UpdateScenes(delta_time);
            PrepareRender();
            RenderFrame();
            _after_render_delegate.Invoke();
        }
        RenderEditor();
        PresentFrame();
        EndFrame();
    }

    void Application::RenderUIOnly()
    {
        if (_p_window == nullptr || _p_window->GetWidth() == 0u || _p_window->GetHeight() == 0u)
            return;
        Render::GraphicsContext::Get().ApplyPendingSwapChainResizes();
        const auto backbuffers = Render::RenderTexture::WindowBackBuffersSnapshot();
        if (backbuffers.empty())
            return;
        Render::GraphicsContext::Get().CollectDeferredGpuResources();
        auto &context = Render::GraphicsContext::Get();
        const u64 frame_id = context.ReserveSubmissionFrame();
        struct FrameReservationGuard
        {
            Render::GraphicsContext &_context;
            u64 _frame_id;
            bool _begun = false;
            ~FrameReservationGuard()
            {
                if (!_begun)
                    _context.CancelSubmissionFrameReservation(_frame_id);
            }
        } reservation_guard{context, frame_id};
#if AILU_ENABLE_FRAME_DEBUGGER
        Render::FrameDebugger::FrameCaptureService::BeginFrame(frame_id);
#endif
        Render::SubmissionTraceScope ui_trace(frame_id, Render::ESubmissionTracePhase::kUI);
        Render::FrameResourceManager::Get().NewFrame(frame_id);
        context.BindSubmissionFrameResource(nullptr);
        context.BeginSubmissionFrame(frame_id);
        reservation_guard._begun = true;
        UI::UIRenderer::Get()->Prepare();
        auto command_buffer = Render::CommandBufferPool::Get("UIOnly");
        for (auto *backbuffer : backbuffers)
        {
            command_buffer->SetRenderTarget(backbuffer);
            command_buffer->ClearRenderTarget(Color(0.075f, 0.078f, 0.09f, 1.0f));
        }
        UI::UIRenderer::Get()->Record(command_buffer.get(), nullptr, nullptr);
        if (_ui_only_capture_session != 0u && _frame_count.load(std::memory_order_relaxed) >= _ui_only_capture_warmup_frames)
        {
            const auto status = Render::ImageCaptureService::GetStatus(_ui_only_capture_session);
            if (status._state == Render::EImageCaptureState::kPending ||
                status._state == Render::EImageCaptureState::kCapturing)
            {
                Render::ImageCaptureTextureDesc source;
                source._debug_name = "LauncherShellBackbuffer";
                source._has_explicit_restore_state = true;
                source._restore_state = Render::EResourceState::kRenderTarget;
                Render::ImageCaptureService::TryCapture(_ui_only_capture_session, *command_buffer,
                                                        Render::RenderTexture::WindowBackBuffer(_p_window.get()), source);
            }
        }
        Render::GraphicsContext::Get().ExecuteCommandBuffer(command_buffer);
        Render::CommandBufferPool::Release(command_buffer);
        Render::RenderTexture::s_backbuffer = Render::RenderTexture::WindowBackBuffer(_p_window.get());
    }

    void Application::BeginFrame()
    {
        PROFILE_BLOCK_CPU("Application::BeginFrame")
        _logic_frame_begin_ns = Render::RenderingStates::IsSubmissionCaptureEnabled() ? Render::RenderingStates::SubmissionClockNs() : 0;
        _before_update_delegate.Invoke();
        const auto last_mark = TimeMgr::Get().GetElapsedSinceLastMark();
        TimeMgr::Get().Tick(last_mark);
        _render_lag += last_mark;
        _update_lag += last_mark;
        Input::BeginFrame();
        BeginCursorFrame();
        TimeMgr::Get().Mark();
    }

    void Application::UpdateInputAndEvents(f32 delta_time)
    {
        PROFILE_BLOCK_CPU("Application::Input")
#if defined(TRACY_ENABLE)
        ZoneScopedN("UI::Update + Events");
#endif
        if (_input_system == nullptr)
            return;
        if (!IsCpuOnly())
        {
            if (auto *game_ui = UI::GameUIService::Get())
                game_ui->SyncInputRouting();
        }
        _input_system->Update(delta_time);
        if (!IsCpuOnly())
        {
            if (auto *game_ui = UI::GameUIService::Get())
                game_ui->TickNavigation(delta_time);
        }
        UI::UIManager::Get()->Update(delta_time);
#if defined(SEPARATE_LOGIC_THREAD)
        PROFILE_BLOCK_CPU(Application_OnEvent)
        static u8 event_mem[Core::RawEventQueue::MAX_EVENT_SIZE];
        while (auto e = _raw_event_queue->Pop(event_mem))
        {
            if (e == nullptr)
                continue;
#ifdef DEAR_IMGUI
            if (_p_imgui_layer != nullptr && _p_imgui_layer->ShouldBlockEngineInputEvent(*e))
            {
                e->SetHandled();
                continue;
            }
#endif
            for (auto it = _layer_stack->end(); it != _layer_stack->begin();)
            {
                (*--it)->OnEvent(*e);
                if (e->Handled())
                    break;
            }
        }
        if (_has_drop_files)
        {
            std::lock_guard lock(_drop_files_mtx);
            DragFileEvent e = _has_drop_mouse_pos ? DragFileEvent(_drop_files, _drop_mouse_pos.x, _drop_mouse_pos.y) :
                                                    DragFileEvent(_drop_files);
            e._window = _p_window.get();
            for (auto it = _layer_stack->end(); it != _layer_stack->begin();)
            {
                (*--it)->OnEvent(e);
                if (e.Handled())
                    break;
            }
            _drop_files.clear();
            _has_drop_mouse_pos = false;
            _has_drop_files = false;
        }
#else
        (void) delta_time;
#endif
    }

    void Application::UpdateResources(f32 delta_time)
    {
        CpuDiagnosticScope diagnostic_scope("application.update_resources");
        PROFILE_BLOCK_CPU("Application::Resources")
        AssetSystem::Get().Tick(delta_time);
    }

    void Application::UpdateLayers(f32 delta_time)
    {
        CpuDiagnosticScope diagnostic_scope("application.update_layers");
        PROFILE_BLOCK_CPU("Application::Layers")
#if defined(TRACY_ENABLE)
        ZoneScopedN("LayerUpdate");
#endif
        for (Layer *layer: *_layer_stack)
        {
            layer->OnUpdate(delta_time);
        }
    }

    void Application::UpdateScenes(f32 delta_time)
    {
        CpuDiagnosticScope diagnostic_scope("application.update_scenes");
        PROFILE_BLOCK_CPU("Application::Scenes")
#if defined(TRACY_ENABLE)
        ZoneScopedN("SceneTick");
#endif
        // Deterministic gameplay harness owners disable automatic frame stepping and drive
        // InputSystem/SceneMgr explicitly with fixed steps.
        if (!_automatic_scene_update.load())
            return;
        if (!IsCpuOnly())
            ScriptSystem::Get().Tick(delta_time);
        _fixed_accumulator += delta_time;

        u32 fixed_step_count = 0u;
        while (_fixed_accumulator >= kFixedDeltaTime && fixed_step_count < kMaxFixedStepsPerFrame)
        {
            SceneManagement::SceneMgr::Get().FixedUpdate(kFixedDeltaTime);
            _fixed_accumulator -= kFixedDeltaTime;
            ++fixed_step_count;
        }

        if (fixed_step_count == kMaxFixedStepsPerFrame && _fixed_accumulator >= kFixedDeltaTime)
            _fixed_accumulator = std::fmod(_fixed_accumulator, kFixedDeltaTime);

        SceneManagement::SceneMgr::Get().Update(delta_time);
        const f32 render_alpha = _fixed_accumulator / kFixedDeltaTime;
        SceneManagement::SceneMgr::Get().LateUpdate(delta_time, render_alpha);
    }

    void Application::PrepareRender()
    {
        CpuDiagnosticScope diagnostic_scope("application.prepare_render");
        PROFILE_BLOCK_CPU("Application::PreRender")
        _before_render_delegate.Invoke();
        // Game UI follows any pre-render camera/view changes (for example automation captures).
        if (!IsCpuOnly())
        {
            if (auto *game_ui = UI::GameUIService::Get())
                game_ui->Tick();
        }
    }

    void Application::RenderFrame()
    {
        CpuDiagnosticScope diagnostic_scope("application.render_frame");
        PROFILE_BLOCK_CPU("Application::Render")
#if defined(TRACY_ENABLE)
        ZoneScopedN("RenderScene");
#endif
        if (!IsCpuOnly())
            Render::RenderPipeline::Get().Render();
    }

    void Application::RenderEditor()
    {
        CpuDiagnosticScope diagnostic_scope("application.render_editor");
        PROFILE_BLOCK_CPU("application.render_editor");
#ifdef DEAR_IMGUI
        PROFILE_BLOCK_CPU("Application::EditorRender")
#if defined(TRACY_ENABLE)
        ZoneScopedN("RenderImGui");
#endif
        if (_ui_only_mode || _p_imgui_layer == nullptr)
            return;
        Render::SubmissionTraceScope ui_trace(g_pGfxContext->HasProducingFrame() ? g_pGfxContext->GetProducingFrameId() :
                                                  Render::kInvalidRenderingFrameId, Render::ESubmissionTracePhase::kUI);
        _p_imgui_layer->Begin();
        for (Layer *layer: *_layer_stack)
            layer->OnImguiRender();
        _p_imgui_layer->End();
#endif// DEAR_IMGUI
    }

    void Application::PresentFrame()
    {
        CpuDiagnosticScope diagnostic_scope("application.present_frame");
        PROFILE_BLOCK_CPU("Application::Present")
        if (IsCpuOnly())
            return;
        if (!g_pGfxContext->HasProducingFrame())
            return;
        if (IsOffscreen())
            g_pGfxContext->EndFrame();
        else
            g_pGfxContext->Present();
        _render_lag -= s_target_lag;
    }

    void Application::EndFrame()
    {
        CpuDiagnosticScope diagnostic_scope("application.end_frame");
        PROFILE_BLOCK_CPU("Application::EndFrame")
        _after_update_delegate.Invoke();

        if (g_pGfxContext != nullptr && g_pGfxContext->HasProducingFrame())
            g_pGfxContext->SealSubmissionFrame();

        if (!_render_config_updates.empty() &&
            (g_pGfxContext == nullptr || g_pGfxContext->TryWaitForDestructiveRenderBoundary("render configuration update")))
        {
            const auto apply_updates = [this]
            {
                auto updates = std::exchange(_render_config_updates, {});
                for (auto &update : updates)
                    update();
            };
            if (g_pGfxContext != nullptr)
            {
                auto pause = g_pGfxContext->PauseSubmission();
                apply_updates();
            }
            else
                apply_updates();
        }

        if (_pending_render_mode >= 0)
        {
            const bool requested_mode = _pending_render_mode != 0;
            _pending_render_mode = -1;
            SetMultiThreadRendering(requested_mode);
        }

    #if defined(TRACY_ENABLE)
        FrameMark;
    #endif
    }

    void Application::BeginCursorFrame()
    {
        _cursor_type = ECursorType::kArrow;
        _cursor_priority = ECursorPriority::kFallback;
    }
    
    void Application::SetCursorInternal(ECursorType type)
    {
#if AL_PLATFORM_WINDOWS
        if (_p_window != nullptr && _p_window->IsRelativeMouseMode())
        {
            ::SetCursor(nullptr);
            return;
        }
        static bool s_init = false;
        static HashMap<ECursorType,HCURSOR> s_cursor_map{};
        if (!s_init)
        {
            s_init = true;
            s_cursor_map[ECursorType::kArrow] = LoadCursor(NULL, IDC_ARROW);
            s_cursor_map[ECursorType::kSizeNS] = LoadCursor(NULL, IDC_SIZENS);
            s_cursor_map[ECursorType::kSizeEW] = LoadCursor(NULL, IDC_SIZEWE);
            s_cursor_map[ECursorType::kSizeNWSE] = LoadCursor(NULL, IDC_SIZENWSE);
            s_cursor_map[ECursorType::kSizeNESW] = LoadCursor(NULL, IDC_SIZENESW);
            s_cursor_map[ECursorType::kSizeAll] = LoadCursor(NULL, IDC_SIZEALL);
            s_cursor_map[ECursorType::kHand] = LoadCursor(NULL, IDC_HAND);
        }
        ::SetCursor(s_cursor_map[type]);
#endif// AL_PLATFORM_WINDOWS
    }
}// namespace Ailu
