#include "Common/EditorTheme.h"
#include <limits>
#include "EditorApp.h"
#include "Widgets/GraphicsAnalyzerPreviewState.h"
#include "Automation/AgentDockService.h"
#include "Automation/AutomationEditorService.h"
#include "Automation/AutomationGameplayService.h"
#include "Automation/AutomationPipeServer.h"
#include "Automation/AutomationService.h"
#include "Automation/PluginAutomationHost.h"
#include "Automation/ViewCaptureService.h"
#include "Automation/AutomationVfxPreviewService.h"
#include "Automation/AutomationAnimationPreviewService.h"
#include "Automation/AutomationUIPreviewService.h"
#include "Common/Undo.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Plugin/PluginManager.h"
#include "Framework/Common/ResourceMgr.h"
#include "Objects/Type.h"
#include "Render/Camera.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"

#include "Objects/JsonArchive.h"

#include "Common/CameraControllers.h"
#include "Gameplay/GameplayRunSession.h"
#include "Common/EditorStyle.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "UI/Widget.h"
#include "UI/Basic.h"
#include "Project/ProjectManager.h"

#include <cstdlib>
#include <format>
#include <stdexcept>

using namespace Ailu;

namespace Ailu
{
    using namespace Render;
    namespace Editor
    {
        namespace fs = std::filesystem;



        CommandManager *g_pCommandMgr = nullptr;

        EditorStyle g_editor_style = {};
        UI::UITheme g_editor_ui_theme = {};


        Ref<GraphicsAnalyzerPreviewState> EditorApp::GetGraphicsAnalyzerPreviewState()
        {
            if (!_graphics_analyzer_preview_state)
                _graphics_analyzer_preview_state = MakeRef<GraphicsAnalyzerPreviewState>();
            return _graphics_analyzer_preview_state;
        }

        EditorApp::EditorApp()
        {
        }

        int EditorApp::Initialize()
        {
            return Initialize(ApplicationInitContext{});
        }

        int EditorApp::Initialize(ApplicationInitContext init_ctx)
        {
            TimeMgr timer;
            timer.Mark();
            _init_ctx = init_ctx;
            _is_batch_mode = init_ctx._batch;
            const bool is_offscreen = init_ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = init_ctx._graphics_mode == EApplicationGraphicsMode::kNone;
            LogMgr::Init();
            _log_service = MakeScope<EditorLogService>();
            if (!_log_service->Initialize())
            {
                _log_service.reset();
                LogMgr::Shutdown();
                return 1;
            }
            LOG_INFO("[BuildIdentity] {}", DescribeBuildIdentity(GetEditorBuildIdentity(), true));
            LOG_INFO("[LoadedEngine] {}", DescribeBuildIdentity(GetEngineBuildIdentity(), true));
            g_pCommandMgr = AL_NEW_TAG(EMemoryTag::kEditor, CommandManager);
            _console_registry = MakeScope<ConsoleCommandRegistry>();
            _task_service = MakeScope<EditorTaskService>();
            Enum::InitTypeInfo();

            const WString ailu_root = Application::GetAiluRoot();
            const bool default_profile = init_ctx._launcher_config_dir.empty();
            const fs::path state_dir = default_profile ? RecentProjectStore::DefaultPath().parent_path() / L"Editor" : fs::path(init_ctx._launcher_config_dir);
            std::error_code state_error;
            fs::create_directories(state_dir, state_error);
            if (state_error)
            {
                LOG_ERROR("Cannot create Editor state directory {}: {}", state_dir.string(), state_error.message());
                return -1;
            }
            const auto seed = [&](const wchar_t *name)
            {
                const fs::path legacy = fs::path(Application::GetWorkingPath()) / name;
                return default_profile && fs::is_regular_file(legacy) ? legacy.wstring() : (fs::path(ailu_root) / L"Editor" / name).wstring();
            };
            Application::SetEngineConfigPath((state_dir / L"EngineConfig.json").wstring(), seed(L"EngineConfig.json"));
            s_editor_root_path = ailu_root + L"Editor/";
            s_editor_config_path = (state_dir / L"EditorConfig.json").wstring();
            s_editor_config_seed = seed(L"EditorConfig.json");
            ApplicationDesc desc;
            desc._window_width = init_ctx._ui_only ? 1040u : 1600u;
            desc._window_height = init_ctx._ui_only ? 680u : 900u;
            desc._gameview_width = desc._window_width;
            desc._gameview_height = desc._window_height;
            desc._window_flags = EWindowFlags::kWindow_NoTitleBar;
            _desc = desc;
            if (!init_ctx._ui_only)
            {
                _camera_controller = MakeScope<FirstPersonCameraController>();
                LoadEditorConfig(desc, false);
            }
            if (init_ctx._render_width != 0u && init_ctx._render_height != 0u)
            {
                desc._gameview_width = init_ctx._render_width;
                desc._gameview_height = init_ctx._render_height;
            }
            if (!init_ctx._scene_path.empty())
                _opened_scene_path = init_ctx._scene_path;
            if (init_ctx._ui_only)
            {
                _previous_app_cache_path = Application::GetAppCachePath();
                Application::SetAppCachePath(default_profile ? Application::GetUserHomePath() + L"AppData/Local/AiluEngine/Cache/Launcher/"
                    : PathUtils::NormalizeDirectoryPath((state_dir / L"Cache/Launcher").wstring()));
            }
            auto ret = Application::Initialize(desc,init_ctx);
            if (ret != 0)
            {
                Finalize();
                return ret;
            }
            if (init_ctx._ui_only)
                return InitializeLauncherShell(desc, init_ctx);


            _stage_project_opened = true;
            _stage_assets_mounted = true;
            _stage_runtime_services = true;
            _stage_imgui_attached = !is_offscreen && !is_cpu_only;

            String stage_error_code;
            String stage_error_message;
            if (!RunStageRuntimeServices(false, _init_ctx, stage_error_code, stage_error_message) ||
                !RunStageLoadScene(false, _init_ctx, stage_error_code, stage_error_message) ||
                !RunStageEditorServices(false, _init_ctx, stage_error_code, stage_error_message) ||
                !RunStageCommitWorkspace(false, desc, stage_error_code, stage_error_message))
            {
                _initialization_error_code = std::move(stage_error_code);
                _initialization_error_message = std::move(stage_error_message);
                if (!_initialization_error_message.empty())
                    LOG_ERROR("{}", _initialization_error_message);
                Finalize();
                return 1;
            }

            _workspace_committed = !_is_batch_mode;
            _launcher_state = EEditorLauncherState::kWorkspaceReady;
            SaveAutomationSessionIfActive();
            LOG_INFO("EditorApp::Initialize {} cost {}ms", ret, timer.GetElapsedSinceLastMark());
            return ret;
        }

        void EditorApp::Finalize()
        {
            _launcher_state = EEditorLauncherState::kShuttingDown;
            if (_launcher_create_in_progress || _launcher_template_close_smoke_mode)
                _launcher_create_cancel_requested.store(true, std::memory_order_relaxed);
            if (_launcher_create_thread.joinable())
                _launcher_create_thread.join();
            _launcher_load_cancel_requested = true;
            if (_launcher_preflight_thread.joinable())
                _launcher_preflight_thread.join();
            if (_launcher_template_close_smoke_mode)
            {
                std::optional<ProjectCreationResult> create_result;
                {
                    std::lock_guard<std::mutex> lock(_launcher_create_result_mutex);
                    create_result = std::move(_launcher_create_result);
                    _launcher_create_result.reset();
                }
                bool staging_remains = false;
                std::error_code error;
                for (const auto &entry : fs::directory_iterator(_launcher_template_close_smoke_parent, error))
                    staging_remains |= entry.path().filename().wstring().starts_with(L".ailu-create-");
                const Path target = Path(_launcher_template_close_smoke_parent) / L"Close During Copy";
                _launcher_template_close_smoke_passed = _launcher_template_close_smoke_observed_copy &&
                    create_result.has_value() && !create_result->_succeeded && create_result->_error_code == "cancelled" &&
                    !fs::exists(target, error) && !staging_remains && !_launcher_create_thread.joinable();
                LOG_INFO("[LauncherShell] close_during_copy={} copy_observed={} result={} target_absent={} staging_absent={}",
                         _launcher_template_close_smoke_passed ? "PASS" : "FAIL",
                         _launcher_template_close_smoke_observed_copy ? "true" : "false",
                         create_result ? create_result->_error_code : String("no_result"),
                         !fs::exists(target), !staging_remains);
            }
            _launcher_create_in_progress = false;
            _before_update.Unsubscribe(_launcher_create_poll_handle);
            _launcher_create_poll_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_launcher_template_create_smoke_handle);
            _launcher_template_create_smoke_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_launcher_handoff_poll_handle);
            _launcher_handoff_poll_handle = Delegate<>::kInvalidHandle;
            _after_update.Unsubscribe(_launcher_after_update_handle);
            _launcher_after_update_handle = Delegate<>::kInvalidHandle;
            if (_task_service != nullptr)
            {
                _task_service->BeginShutdown();
                _task_service->Finalize();
                _task_service.reset();
            }
            _progress_service.Shutdown();
            JobSystem::Get().Wait(_progress_demo_jobs);
            if (!_workspace_committed &&
                (_stage_mt_switched || _stage_ui_mode_switched || _stage_editor_layer_pushed ||
                 _stage_imgui_attached || _stage_runtime_services ||
                 _stage_assets_mounted || _stage_project_opened))
            {
                RollbackProjectStages(false);
            }
            else
            {
                if (CanPersistWorkspace())
                    SaveEditorConfig();
                ShutdownEditorServices();
                if (_stage_runtime_services)
                {
                    ShutdownProjectServicesForHandoff();
                    _stage_runtime_services = false;
                }
                if (_stage_assets_mounted)
                {
                    ResourceMgr::Get().UnmountProject(
                        _launcher_baseline._captured ? Path(_launcher_baseline._app_cache_path) : Path{});
                    _stage_assets_mounted = false;
                }
                if (_stage_project_opened)
                {
                    ProjectManager::Get().CloseProject();
                    _stage_project_opened = false;
                }
            }
            DestroyLauncherUI();
            LOG_INFO("[Plugin] Editor tick unsubscribed and host shut down before Application teardown");
            AL_DELETE(g_pCommandMgr);
            g_pCommandMgr = nullptr;
            Application::Finalize();
            if (!_previous_app_cache_path.empty())
            {
                Application::SetAppCachePath(_previous_app_cache_path);
                _previous_app_cache_path.clear();
            }
            ShutdownLogService();
            LogMgr::Shutdown();
        }

        void EditorApp::ShutdownLogService()
        {
            if (_log_service == nullptr)
                return;
            _log_service->BeginShutdown();
            _log_service->DrainPending(std::numeric_limits<u32>::max(), {});
            _log_service->Finalize();
            _log_service.reset();
        }

        void EditorApp::StartProgressDemo()
        {
#ifdef _DEBUG
            for (u32 index = 0; index < 3; ++index)
            {
                auto handle = _progress_service.BeginTask(index == 0 ? "Progress demo: complete" :
                    (index == 1 ? "Progress demo: failure" : "Progress demo: cancel"), index == 2 ? 0 : 100, index == 2);
                if (!handle.Id()) continue;
                JobSystem::Get().Dispatch(_progress_demo_jobs, [handle, index]() mutable
                {
                    try
                    {
                        handle.SetMessage("Background work (safe cancellation points)");
                        for (u32 step = 0; step < 100; ++step)
                        {
                            if (handle.IsCancellationRequested()) { handle.Cancel(); return; }
                            std::this_thread::sleep_for(std::chrono::milliseconds(80 + index * 40));
                            handle.Advance();
                            if (index == 1 && step == 50) { handle.Fail("Simulated failure: dismiss to close"); return; }
                        }
                        handle.Complete();
                    }
                    catch (const std::exception &error) { handle.Fail(error.what()); LOG_ERROR("Progress demo: {}", error.what()); }
                    catch (...) { handle.Fail("Unknown demo exception"); LOG_ERROR("Progress demo: unknown exception"); }
                });
            }
#endif
        }
        void EditorApp::Tick(f32 delta_time)
        {
            // Application::Tick enters the main loop and does not return, so the
            // automation service is drained per frame from EditorLayer::OnUpdate.
            Application::Tick(delta_time);
        }
        void EditorApp::OnEvent(Event &event)
        {
            Application::OnEvent(event);
        }

        bool EditorApp::OnGetFocus(WindowFocusEvent &e)
        {
            Application::OnGetFocus(e);
            WatchDirectory();
            return true;
        }
        bool EditorApp::OnLostFocus(WindowLostFocusEvent &e)
        {
            Application::OnLostFocus(e);
            return true;
        }

        bool EditorApp::OnWindowResize(WindowResizeEvent &e)
        {
            const bool handled = Application::OnWindowResize(e);
            if (_launcher_widget && e.GetWidth() > 0 && e.GetHeight() > 0)
            {
                _launcher_widget->SetSize({static_cast<f32>(e.GetWidth()), static_cast<f32>(e.GetHeight())});
            }
            return handled;
        }
        void EditorApp::LoadEditorConfig(ApplicationDesc &desc, bool from_launcher_handoff)
        {
            const String launcher_theme_preset = _editor_config._theme_preset;
            JsonArchive ar;
            const WString &load_path = fs::exists(s_editor_config_path) ? s_editor_config_path : s_editor_config_seed;
            ar.Load(load_path);
            const Type *type = EditorConfig::StaticType();
            for (auto &it: type->GetProperties())
                if (ar.IsLoaded() && ar.HasField(it.Name())) it.Deserialize(&_editor_config, ar);
            if (from_launcher_handoff && _launcher_theme_overridden)
                _editor_config._theme_preset = launcher_theme_preset;
            _p_scene_camera = AL_NEW_TAG(EMemoryTag::kEditor, Camera);
            _p_scene_camera->_anti_aliasing = EAntiAliasing::kNone;
            _p_scene_camera->Name("SceneCamera");
            _p_scene_camera->Position(_editor_config._position);
            _p_scene_camera->Rotation(_editor_config._rotation);
            _p_scene_camera->FovH(_editor_config._fov);
            _p_scene_camera->Aspect(_editor_config._aspect);
            _p_scene_camera->Near(_editor_config._near);
            _p_scene_camera->Far(_editor_config._far);
            Camera::sScene = _p_scene_camera;
            Camera::sCurrent = _p_scene_camera;
            _camera_controller->_rotation = _editor_config._controller_rot;
            _camera_controller->_base_camera_move_speed = _editor_config._move_speed;
            _p_scene_camera->RecalculateMatrix(true);
            if (!from_launcher_handoff)
                _opened_scene_path = _editor_config._scene_path;
            if (_editor_config._window_size.x > 0u && _editor_config._window_size.y > 0u)
            {
                desc._window_width = _editor_config._window_size.x;
                desc._window_height = _editor_config._window_size.y;
            }
            if (_editor_config._viewport_size.x > 0u && _editor_config._viewport_size.y > 0u)
            {
                desc._gameview_width = _editor_config._viewport_size.x;
                desc._gameview_height = _editor_config._viewport_size.y;
            }
        }

        void EditorApp::SaveEditorConfig()
        {
            Camera::sCurrent = _p_scene_camera;
            _editor_config._window_size = Vector2UInt(_p_window->GetWidth(), _p_window->GetHeight());
            //_editor_config._viewport_size = Vector2UInt((u32)_p_editor_layer->_p_scene_view->Size().x, (u32)_p_editor_layer->_p_scene_view->Size().y);
            _editor_config._position = Camera::sCurrent->Position();
            _editor_config._rotation = Vector4f(Camera::sCurrent->Rotation().x, Camera::sCurrent->Rotation().y, Camera::sCurrent->Rotation().z, Camera::sCurrent->Rotation().w);
            _editor_config._fov = Camera::sCurrent->FovH();
            _editor_config._aspect = Camera::sCurrent->Aspect();
            _editor_config._near = Camera::sCurrent->Near();
            _editor_config._far = Camera::sCurrent->Far();
            _editor_config._move_speed = _camera_controller->_base_camera_move_speed;
            _editor_config._controller_rot = _camera_controller->_rotation;
            _editor_config._scene_path =
                ResourceMgr::Get().GetAssetPath(SceneManagement::SceneMgr::Get().ActiveScene());

            JsonArchive ar;
            const Type *type = EditorConfig::StaticType();
            for (auto &it: type->GetProperties())
                it.Serialize(&_editor_config, ar);
            ar.Save(s_editor_config_path);

        }
        void EditorApp::LoadEditorResource()
        {
            TimerBlock t("LoadEditorResource");
            TextureImportSetting color_tex_setting, normal_tex_setting;
            color_tex_setting._generate_mipmap = false;
            normal_tex_setting._is_srgb = false;
            auto& job_sys = JobSystem::Get();
            Vector<String> texture_sys_path = {
                    EnginePath::kEngineIconPath + "folder.alasset",
                    EnginePath::kEngineIconPath + "file.alasset",
                    EnginePath::kEngineIconPath + "3d.alasset",
                    EnginePath::kEngineIconPath + "shader.alasset",
                    EnginePath::kEngineIconPath + "image.alasset",
                    EnginePath::kEngineIconPath + "dark/material.alasset",
                    EnginePath::kEngineIconPath + "dark/scene.alasset",
                    EnginePath::kEngineIconPath + "point_light.alasset",
                    EnginePath::kEngineIconPath + "directional_light.alasset",
                    EnginePath::kEngineIconPath + "spot_light.alasset",
                    EnginePath::kEngineIconPath + "area_light.alasset",
                    EnginePath::kEngineIconPath + "camera.alasset",
                    EnginePath::kEngineIconPath + "light_probe.alasset",
                    EnginePath::kEngineIconPath + "dark/anim_clip.alasset",
                    EnginePath::kEngineIconPath + "dark/skeleton.alasset",
                    EnginePath::kEngineTexturePath + "ibl_brdf_lut.alasset",
                    EnginePath::kEngineTexturePath + "T_Default_Material_Grid_M.alasset"
                };
            for (auto &path: texture_sys_path)
            {
                job_sys.Dispatch([path, color_tex_setting]()
                                          { ResourceMgr::Get().Load<Texture2D>(path, &color_tex_setting); });
            }
            job_sys.Dispatch(
                    [normal_tex_setting]()
                    {
                        ResourceMgr::Get().Load<Texture2D>(EnginePath::kEngineTexturePath +
                                                                   "T_Default_Material_Grid_N.alasset",
                                                           &normal_tex_setting);
                    });
            job_sys.Wait();
            const auto register_billboard = [](const String &runtime_id, const String &mat_name, const String &icon_name)
            {
                auto &resources = ResourceMgr::Get();
                auto *shader = resources.Get<Shader>("Shaders/hlsl/billboard.alasset");
                if (shader == nullptr)
                    throw std::runtime_error("Editor billboard shader is unavailable");
                // A failed Editor-service stage can retry with the same runtime owner still registered.
                if (auto existing = resources.GetRef<Material>(runtime_id); existing != nullptr)
                {
                    if (existing->Name() != mat_name || existing->GetShader() != shader)
                        throw std::runtime_error(std::format("Editor billboard identity is owned by another material: {}", runtime_id));
                    existing->SetTexture("_MainTex", EnginePath::kEngineIconPath + icon_name + ".alasset");
                    return;
                }
                auto material = MakeRef<Material>(shader, mat_name);
                material->SetTexture("_MainTex", EnginePath::kEngineIconPath + icon_name + ".alasset");
                const auto result = resources.RegisterRuntimeResource(runtime_id, material);
                if (!result._success)
                {
                    LOG_ERROR("Failed to register Editor billboard {}: {} ({})", runtime_id, result._message, result._code);
                    throw std::runtime_error(std::format("Failed to register Editor billboard {}: {}", runtime_id, result._message));
                }
            };
            register_billboard("runtime://editor/billboard/point-light", "PointLightBillboard", "point_light");
            register_billboard("runtime://editor/billboard/directional-light", "DirectionalLightBillboard", "directional_light");
            register_billboard("runtime://editor/billboard/spot-light", "SpotLightBillboard", "spot_light");
            register_billboard("runtime://editor/billboard/area-light", "AreaLightBillboard", "area_light");
            register_billboard("runtime://editor/billboard/camera", "CameraBillboard", "camera");
            register_billboard("runtime://editor/billboard/light-probe", "LightProbeBillboard", "light_probe");
            Material::s_checker =
                    ResourceMgr::Get().Load<Material>(EnginePath::kEngineMaterialPath + "M_Default.alasset");
        }

        void EditorApp::WatchEditorThemeFiles()
        {
            for (const auto &text : {_editor_config._theme_style_path, _editor_config._theme_ui_path})
            {
                if (text.empty()) continue;
                const fs::path path(text);
                // The stock theme directory is already watched recursively; do not dispatch its files twice.
                if (fs::equivalent(path.parent_path(), fs::path(s_editor_root_path) / L"Res/UI")) continue;
                if (std::find(_watched_theme_paths.begin(), _watched_theme_paths.end(), path) != _watched_theme_paths.end()) continue;
                _watched_theme_paths.push_back(path);
                _file_watch_service.AddFile(path);
            }
        }

        void EditorApp::ConfigureResourceReloading()
        {
            if (_is_resource_reload_configured)
                return;

            _resource_reload_service.SetEngineConfigPath(Application::GetEngineConfigPath());
            _resource_reload_service.SetConfigReloadCallback([this]()
                                                             { ReloadEngineConfig(); });

            _file_change_dispatcher.SetReloadService(&_resource_reload_service);
            _file_change_dispatcher.RegisterExtensionHandler(L".json", [](const FileChangeEvent &event)
                                                             {
                                                                 ReloadActiveEditorTheme(fs::path(event._path));
                                                              });
            _file_change_dispatcher.AddPostDispatchHandler([this](const FileChangeEvent &event)
                                                           { _on_file_changed_delegate.Invoke(fs::path(event._path)); });

            _file_watch_service.AddDirectory(ResourceMgr::EngineResRootPath() / EnginePath::kEngineShaderPath);
            _file_watch_service.AddDirectory(ResourceMgr::EngineResRootPath() / EnginePath::kEngineTexturePath);
            _file_watch_service.AddDirectory(ResourceMgr::EngineResRootPath() / EnginePath::kEngineScriptPath);
            _file_watch_service.AddDirectory(ResourceMgr::ProjectRootPath() / "Assets");
            _file_watch_service.AddDirectory(s_editor_root_path + L"/Res/UI/");
            _file_watch_service.AddFile(Application::GetEngineConfigPath());
            _file_watch_service.Snapshot();
            ResourceMgr::SetFileWatchService(&_file_watch_service);

            _is_resource_reload_configured = true;
        }

        void EditorApp::WatchDirectory()
        {
            if (!_is_resource_reload_configured)
                ConfigureResourceReloading();

            for (const auto &event: _file_watch_service.PollChanges())
            {
                LOG_INFO(L"file {} changed", event._path);
                _file_change_dispatcher.Dispatch(event);
            }
        }

    }// namespace Editor
}// namespace Ailu
