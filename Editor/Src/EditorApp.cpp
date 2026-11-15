#include "Widgets/StyleThemeEditor.h"
#include <map>
#include <limits>
#include "EditorApp.h"
#include "Automation/AIAssistant.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCaptureService.h"
#include "Automation/AutomationConsoleBridge.h"
#include "Automation/AutomationDestructiveService.h"
#include "Automation/AgentDockService.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationEditorService.h"
#include "Automation/AutomationGameplayService.h"
#include "Automation/AutomationPipeServer.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationReflectionService.h"
#include "Automation/AutomationSceneService.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationSession.h"
#include "Automation/AutomationWriteService.h"
#include "Automation/PluginAutomationHost.h"
#include "Automation/ViewCaptureService.h"
#include "Gameplay/GameplayRunSession.h"
#include "Common/Selection.h"
#include "Common/Undo.h"
#include "Widgets/InputLayer.h"
#include "Widgets/RenderView.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorRegistration.h"
#include "PlaceActor/PlaceActorRegistration.h"
#include "Assets/AssetTypeRegistry.h"

#include "Framework/Common/FileManager.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Plugin/PluginManager.h"
#include "Framework/Common/ResourceMgr.h"
#include "Objects/Type.h"
#include "Render/Camera.h"
#include "Render/AssetPreviewGenerator.h"
#include "Render/CommonRenderPipeline.h"
#include "Render/Material.h"
#include "Render/Renderer.h"

#include "Framework/Parser/TextParser.h"
#include "Objects/JsonArchive.h"

#include "Common/CameraControllers.h"
#include "Common/EditorStyle.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "UI/Widget.h"
#include "Project/ProjectManager.h"

#include <format>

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

        String ResolveStartupScenePath()
        {
            if (!ProjectManager::Get().HasOpenedProject())
                return {};

            const auto &project = ProjectManager::Get().CurrentProject();
            String startup_scene = ToChar(project.Descriptor()._startup_scene);
            if (startup_scene.empty())
                return {};

            if (startup_scene.starts_with("project://"))
                return ResourceMgr::NormalizeAssetPath(startup_scene, EAssetDomain::kProject);

            startup_scene = PathUtils::FormatFilePath(startup_scene);
            if (PathUtils::IsSystemPath(startup_scene))
                return ResourceMgr::NormalizeAssetPath(startup_scene, EAssetDomain::kProject);

            const String asset_directory =
                    PathUtils::NormalizeRelativeDirectory(ToChar(project.Descriptor()._asset_directory));
            const String asset_prefix = asset_directory.empty() ? String{} : asset_directory + '/';
            if (!asset_prefix.empty() && startup_scene.starts_with(asset_prefix))
                startup_scene = startup_scene.substr(asset_prefix.size());

            return ResourceMgr::NormalizeAssetPath("project://" + startup_scene, EAssetDomain::kProject);
        }

        EditorApp::EditorApp()
        {
        }

        EditorApp::~EditorApp()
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
            g_pCommandMgr = AL_NEW_TAG(EMemoryTag::kEditor, CommandManager);
            _console_registry = MakeScope<ConsoleCommandRegistry>();
            _task_service = MakeScope<EditorTaskService>();
            Enum::InitTypeInfo();

            const WString ailu_root = Application::GetAiluRoot();
            const WString runtime_config_root = Application::GetWorkingPath();
            const WString project_engine_config_path = ailu_root + L"Editor/EngineConfig.json";
            Application::SetEngineConfigPath(runtime_config_root + L"EngineConfig.json", project_engine_config_path);
            s_editor_root_path = ailu_root + L"Editor/";
            s_editor_config_path = runtime_config_root + L"EditorConfig.json";
            ApplicationDesc desc;
            desc._window_width = 1600;
            desc._window_height = 900;
            desc._gameview_width = 1600;
            desc._gameview_height = 900;
            desc._window_flags = EWindowFlags::kWindow_NoTitleBar;
            _camera_controller = MakeScope<FirstPersonCameraController>();
            LoadEditorConfig(desc);
            if (init_ctx._render_width != 0u && init_ctx._render_height != 0u)
            {
                desc._gameview_width = init_ctx._render_width;
                desc._gameview_height = init_ctx._render_height;
            }
            if (!init_ctx._scene_path.empty())
                _opened_scene_path = init_ctx._scene_path;
            auto ret = Application::Initialize(desc,init_ctx);
            if (ret != 0)
            {
                Finalize();
                return ret;
            }
            if (!is_cpu_only)
            {
                _plugin_manager = MakeScope<PluginManager>();
                if (!_plugin_manager->Initialize())
                {
                    Finalize();
                    return 1;
                }
            }
            if (_plugin_manager != nullptr)
                _plugin_manager->SetProgressCallback([this, tasks = std::map<String, EditorProgressHandle>{}]
                (const char* title, const char* message, u64 completed, EPluginProgressState state) mutable
            {
                const String key = title ? title : "Plugin task";
                if (state == EPluginProgressState::kBegin)
                {
                    auto found = tasks.find(key);
                    if (found != tasks.end()) found->second.Cancel();
                    tasks[key] = _progress_service.BeginTask(key, 0, false);
                }
                auto found = tasks.find(key);
                if (found == tasks.end()) return;
                auto& handle = found->second;
                handle.SetCompleted(completed);
                handle.SetMessage(message ? message : "");
                if (state == EPluginProgressState::kCompleted) handle.Complete();
                else if (state == EPluginProgressState::kFailed) handle.Fail(message ? message : "Plugin task failed");
                else if (state == EPluginProgressState::kCancelled) handle.Cancel();
                if (state != EPluginProgressState::kBegin && state != EPluginProgressState::kRunning) tasks.erase(found);
            });
            if (_plugin_manager != nullptr)
                _plugin_tick_handle = _before_update.Subscribe([this]
            {
                if (_plugin_manager)
                    _plugin_manager->Tick(TimeMgr::s_delta_time);
            });
            if (_plugin_manager != nullptr)
            {
                LOG_INFO("[Plugin] Editor host initialized");
                _plugin_manager->ScanPlugins({(fs::path(Application::GetAiluRoot()) / L"Plugins").wstring(),
                    (fs::path(ProjectManager::Get().CurrentProject().RootDirectory()) / L"Plugins").wstring()});
            }
            if (!is_offscreen && !is_cpu_only)
            {
                _p_input_layer = AL_NEW_TAG(EMemoryTag::kEditor, InputLayer);
                PushLayer(_p_input_layer);
            }
            if (!is_cpu_only)
            {
                _pipeline = AL_NEW_TAG(EMemoryTag::kEditor, CommonRenderPipeline);
                Render::RenderPipeline::Register(_pipeline);
                Selection::RemoveSlection();
                if (_opened_scene_path.empty())
                    _opened_scene_path = ResolveStartupScenePath();

                if (_opened_scene_path.empty())
                {
                    _initialization_error_code = "scene_not_found";
                    _initialization_error_message = "failed to load scene: no startup scene configured";
                    LOG_ERROR("{}", _initialization_error_message);
                    Finalize();
                    return 1;
                }

                const auto opened_scene = SceneManagement::SceneMgr::Get().OpenScene(_opened_scene_path);
                if (opened_scene == nullptr)
                {
                    _initialization_error_code = "scene_not_found";
                    _initialization_error_message = std::format("failed to load scene '{}'",
                        _opened_scene_path);
                    LOG_ERROR("{}", _initialization_error_message);
                    Finalize();
                    return 1;
                }
            }
            if (!is_cpu_only && (is_offscreen || _is_batch_mode))
            {
                if (auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene(); active_scene != nullptr)
                {
                    if (auto *main_camera = active_scene->FindMainCamera(); main_camera != nullptr)
                        Camera::sCurrent = main_camera;
                }
                if (auto *target = GetOffscreenTarget(); target != nullptr)
                {
                    Camera::sCurrent->OutputSize(target->Width(), target->Height());
                    Camera::sCurrent->TargetTexture(target);
                }
            }
            if (!is_offscreen && !is_cpu_only)
            {
                LoadEditorResource();
                UI::ObjectAssetDropdown::SetAssetIconProvider([](Asset *asset)
                { return AssetTypeRegistry::Get().GetTypeIcon(asset); });
                if (!_is_batch_mode)
                    ResourceMgr::Get().MigrateLegacyAssetDocuments();
                InitializeEditorTheme();
            }
            if (!is_cpu_only)
            {
                RegisterComponentEditors();
                RegisterPlaceActors();
            }
            _view_capture_service = MakeScope<ViewCaptureService>();
            _view_capture_tick_handle = _before_update.Subscribe([this]
            {
                if (_view_capture_service)
                    _view_capture_service->Tick();
            });
            _view_capture_render_handle = _before_render.Subscribe([this]
            {
                if (_view_capture_service)
                    _view_capture_service->BeforeRender();
            });
            _automation_service = MakeScope<EditorAutomationService>();
            _automation_service->Initialize();
            _automation_tick_handle = _before_update.Subscribe([this]
            {
                if (_automation_service)
                    _automation_service->Tick();
            });
            _agent_dock_service = MakeScope<AgentDockService>();
            _agent_dock_service->SetRegistry(&_automation_service->Registry());
            _agent_dock_tick_handle = _before_update.Subscribe([this]
            {
                if (_agent_dock_service)
                    _agent_dock_service->Tick();
            });
            _gameplay_session = MakeScope<GameplayRunSession>();
            _gameplay_tick_handle = _before_update.Subscribe([this]
            {
                if (_gameplay_session)
                    _gameplay_session->Tick();
            });
            _gameplay_service = MakeScope<AutomationGameplayService>(*_gameplay_session, _view_capture_service.get());
            _gameplay_service->Register(_automation_service->Registry());
            {
                RegisterDefaultComponentDescriptors();
                AutomationAdapterRegistry::Get().Initialize();
                AutomationSceneService::Register(_automation_service->Registry());
                AutomationAssetService::Register(_automation_service->Registry());
                AutomationContentService::Register(_automation_service->Registry());
                AutomationReflectionService::Register(_automation_service->Registry());
                AutomationWriteService::Register(_automation_service->Registry());
                AutomationDestructiveService::Register(_automation_service->Registry());
                AutomationCaptureService::Register(_automation_service->Registry(), *_view_capture_service);
                RegisterEditorAutomationMethods(_automation_service->Registry(), _view_capture_service.get());
                const u32 automation_command_count =
                    RegisterAutomationConsoleCommands(*_console_registry, _automation_service->Registry());
                LOG_INFO("Registered {} automation commands in Terminal", automation_command_count);
            }
            if (_plugin_manager != nullptr)
            {
                // Plugin activation sees the complete Automation registry. The
                // Editor adapter outlives PluginManager shutdown below.
                _plugin_automation_host = MakeScope<EditorPluginAutomationHost>(_automation_service->Registry());
                _plugin_manager->SetAutomationService(_plugin_automation_host.get());
                if (!_is_batch_mode)
                {
                    _plugin_manager->LoadAutoloadPlugins();
                    if (!_startup_plugin_path.empty())
                        _plugin_manager->LoadPlugin(_startup_plugin_path);
                }
            }
            {
                // Built-in AI assistant: talks to the automation services in-process.
                AIAssistantService::Get().SetRegistry(&_automation_service->Registry());
                AIAssistantService::Get().SetProvider(MakeScope<DemoAIProvider>());
            }
            if (!is_cpu_only && !_is_batch_mode)
            {
                _pipe_server = MakeScope<AutomationPipeServer>();
                _pipe_server->Initialize(*_automation_service, _automation_host_policy);
                if (ProjectManager::Get().HasOpenedProject())
                {
                    AutomationSessionInfo session_info;
                    session_info._pid = GetCurrentProcessId();
                    session_info._session_id = _pipe_server->SessionId();
                    session_info._pipe_name = _pipe_server->PipeName();
                    session_info._project_path = ToChar(ProjectManager::Get().CurrentProject().RootDirectory());
                    session_info._editor_version = "0.1.0";
                    AutomationSession::Save(ProjectManager::Get().CurrentProject().RootDirectory(), session_info);
                }
            }
            if (!is_offscreen && !is_cpu_only && !_is_batch_mode)
            {
                _p_editor_layer = AL_NEW_TAG(EMemoryTag::kEditor, EditorLayer);
                PushLayer(_p_editor_layer);
            }
            _is_playing_mode = false;
            _is_simulate_mode = false;
            if (!is_offscreen && !is_cpu_only)
                ConfigureResourceReloading();
            LOG_INFO("EditorApp::Initialize {} cost {}ms", ret,timer.GetElapsedSinceLastMark());
            return ret;
        }
        void EditorApp::Finalize()
        {
            if (_task_service != nullptr)
            {
                _task_service->BeginShutdown();
                _task_service->Finalize();
                _task_service.reset();
            }
            _progress_service.Shutdown();
            JobSystem::Get().Wait(_progress_demo_jobs);
            _before_update.Unsubscribe(_plugin_tick_handle);
            _plugin_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_automation_tick_handle);
            _automation_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_view_capture_tick_handle);
            _view_capture_tick_handle = Delegate<>::kInvalidHandle;
            _before_render.Unsubscribe(_view_capture_render_handle);
            _view_capture_render_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_gameplay_tick_handle);
            _gameplay_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_agent_dock_tick_handle);
            _agent_dock_tick_handle = Delegate<>::kInvalidHandle;
            if (_agent_dock_service)
                _agent_dock_service->Shutdown();
            if (_gameplay_service)
                _gameplay_service->Shutdown();
            if (_view_capture_service)
                _view_capture_service->Shutdown();
            if (_plugin_manager)
            {
                _plugin_manager->Shutdown();
                _plugin_manager.reset();
            }
            if (_plugin_automation_host)
            {
                _plugin_automation_host->UnregisterAll();
                _plugin_automation_host.reset();
            }
            LOG_INFO("[Plugin] Editor tick unsubscribed and host shut down before Application teardown");
            if (!_is_batch_mode)
                SaveEditorConfig();
            AssetPreviewGenerator::Shutdown();
            if (_pipe_server)
                _pipe_server->Finalize();
            if (_agent_dock_service)
                _agent_dock_service.reset();
            if (_automation_service)
                _automation_service->Finalize();
            if (_gameplay_service)
                _gameplay_service.reset();
            if (_gameplay_session)
                _gameplay_session.reset();
            if (_view_capture_service)
                _view_capture_service.reset();
            if (_is_multi_thread_rendering.load())
                SetMultiThreadRendering(false);
            Render::RenderPipeline::Register(nullptr);
            Camera::sScene = nullptr;
            Camera::sCurrent = nullptr;
            AL_DELETE(_p_scene_camera);
            _console_registry.reset();
            AL_DELETE(g_pCommandMgr);
            AL_DELETE(_pipeline);
            _pipeline = nullptr;
            Application::Finalize();
            if (!_is_batch_mode)
            {
                fs::path p(s_editor_root_path);
                fs::directory_iterator dir_it(p);

                List<WString> deleted_wpix_files;
                for (auto it: dir_it)
                {
                    if (su::EndWith(it.path().string(), ".wpix"))
                        deleted_wpix_files.emplace_back(it.path().wstring());
                }
                for (auto &dp: deleted_wpix_files)
                    FileManager::DeleteDirectory(dp);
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
        void EditorApp::LoadEditorConfig(ApplicationDesc &desc)
        {
            //auto work_dir = PathUtils::ExtarctDirectory(Application::GetWorkingPath());
            JsonArchive ar;
            const WString project_config_path = Application::GetAiluRoot() + L"Editor/EditorConfig.json";
            const WString &load_path = fs::exists(s_editor_config_path) ? s_editor_config_path : project_config_path;
            ar.Load(load_path);
            const Type *type = EditorConfig::StaticType();
            for (auto &it: type->GetProperties())
                if (ar.IsLoaded() && ar.HasField(it.Name())) it.Deserialize(&_editor_config, ar);
            //INIParser parser;
            //parser.Load(s_editor_config_path);
            //const auto &config_values = parser.GetValues();
            //for (auto &it: type->GetProperties())
            //{
            //    if (auto itt = config_values.find(it.Name()); itt != config_values.end())
            //        it.SetValueFromString(&_editor_config, itt->second);
            //}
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
            _opened_scene_path = _editor_config._scene_path;
            desc._window_width = _editor_config._window_size.x;
            desc._window_height = _editor_config._window_size.y;            desc._gameview_width = _editor_config._viewport_size.x;
            desc._gameview_height = _editor_config._viewport_size.y;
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

            //INIParser ini_parser;
            //
            //for (auto &prop: EditorConfig::StaticType()->GetProperties())
            //{
            //    ini_parser.SetValue(prop.MetaInfo()._category, prop.Name(), prop.StringValue(&_editor_config));
            //}
            //ini_parser.Save(s_editor_config_path);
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
            auto mat_creator = [this](const String &shader_path, const String &mat_path,
                                      const String &mat_name) -> Material *
            {
                auto mat = MakeRef<Material>(ResourceMgr::Get().Get<Shader>(shader_path), mat_name);
                ResourceMgr::Get().RegisterResource(mat_path, mat);
                return mat.get();
            };
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/PointLightBillboard",
                        "PointLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/DirectionalLightBillboard",
                        "DirectionalLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/SpotLightBillboard", "SpotLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/AreaLightBillboard", "AreaLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/CameraBillboard", "CameraBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/LightProbeBillboard",
                        "LightProbeBillboard");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/PointLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "point_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/DirectionalLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "directional_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/SpotLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "spot_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/AreaLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "area_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/CameraBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "camera.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/LightProbeBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "light_probe.alasset");
            mat_creator("Shaders/hlsl/plane_grid.alasset", "Runtime/Material/GridPlane", "GridPlane")
                    ->SetFloat("_grid_alpha", 1.0f);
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

            _resource_reload_service.SetEngineConfigPath(s_engine_config_path);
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
            _file_watch_service.AddFile(Application::GetWorkingPath() + L"EngineConfig.json");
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
