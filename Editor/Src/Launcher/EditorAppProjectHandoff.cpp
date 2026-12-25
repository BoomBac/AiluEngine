#include "Widgets/EditorLayer.h"
#include "Common/EditorLogService.h"
#include "Common/ConsoleCommandRegistry.h"
#include "Common/EditorTaskService.h"
#include "Framework/Common/Log.h"
#include <thread>
#include <optional>
#include "Framework/Common/StringConversion.h"
#include "UI/UIRenderer.h"
#include "Common/EditorTheme.h"
#include <map>
#include <format>
#include "EditorApp.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Events/LayerStack.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCaptureService.h"
#include "Automation/AutomationConsoleBridge.h"
#include "Automation/AutomationDestructiveService.h"
#include "Automation/AgentDockService.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationVfxService.h"
#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationPhysicsService.h"
#include "Automation/AutomationUIService.h"
#include "Automation/AutomationUIPreviewService.h"
#include "Automation/AutomationTerrainService.h"
#include "Automation/AutomationScatterService.h"
#include "Automation/AutomationVfxPreviewService.h"
#include "Automation/AutomationAnimationPreviewService.h"
#include "Automation/AutomationAssetPreviewService.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationEditorService.h"
#include "Automation/AutomationGameplayService.h"
#include "Automation/AutomationPipeServer.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationSceneService.h"
#include "Automation/AutomationSceneStreamingService.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationSession.h"
#include "Automation/AutomationWriteService.h"
#include "Automation/PluginAutomationHost.h"
#include "Automation/ViewCaptureService.h"
#include "Gameplay/GameplayRunSession.h"
#include "Common/Selection.h"
#include "Common/Undo.h"
#include "Widgets/RenderView.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorRegistration.h"
#include "PlaceActor/PlaceActorRegistration.h"
#include "Assets/AssetTypeRegistry.h"

#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Path.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Plugin/PluginManager.h"
#include "Framework/Common/AssetSystem.h"
#include "Objects/Type.h"
#include "Render/Camera.h"
#include "Render/AssetPreviewGenerator.h"
#include "Render/RenderPipeline.h"
#include "Render/GraphicsContext.h"
#include "Render/Texture.h"
#include "Render/Material.h"
#include "Scene/Scene.h"
#include "Scene/Components/MeshComponents.h"

#include "Common/CameraControllers.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "UI/Widget.h"
#include "UI/Basic.h"
#include "Project/ProjectManager.h"

#include <cstdlib>

using namespace Ailu;

namespace Ailu
{
    using namespace Render;
    namespace Editor
    {
        namespace fs = std::filesystem;


            static bool ShouldInjectHandoffFailure(const char *stage_name)
            {
#ifdef _DEBUG
                const char *env_stage = std::getenv("AILU_TEST_LAUNCHER_HANDOFF_FAILURE_STAGE");
                if (env_stage != nullptr && String(env_stage) == stage_name)
                {
                    _putenv_s("AILU_TEST_LAUNCHER_HANDOFF_FAILURE_STAGE", "");
                    return true;
                }
#else
                (void) stage_name;
#endif
                return false;
            }


            static const char *ProjectLoadStageName(EProjectLoadStage stage)
            {
                switch (stage)
                {
                case EProjectLoadStage::kBindProject: return "BindProject";
                case EProjectLoadStage::kMountAssets: return "MountAssets";
                case EProjectLoadStage::kRuntimeServices: return "RuntimeServices";
                case EProjectLoadStage::kLoadScene: return "LoadScene";
                case EProjectLoadStage::kEditorServices: return "EditorServices";
                case EProjectLoadStage::kCommitWorkspace: return "CommitWorkspace";
                default: return "None";
                }
            }
            static void SetContainerChildrenInteractive(UI::UIElement *element, bool enabled)
            {
                if (element == nullptr)
                    return;
                for (const auto &child : element->GetChildren())
                {
                    if (child == nullptr)
                        continue;
                    if (auto *button = dynamic_cast<UI::Button *>(child.get()))
                        button->SetInteractiveEnabled(enabled);
                    SetContainerChildrenInteractive(child.get(), enabled);
                }
            }
        String ResolveStartupScenePath()
        {
            if (!ProjectManager::Get().HasOpenedProject())
                return {};

            const auto &project = ProjectManager::Get().CurrentProject();
            String startup_scene = ToChar(project.Descriptor()._startup_scene);
            if (startup_scene.empty())
                return {};

            if (startup_scene.starts_with("project://"))
                return AssetSystem::NormalizeAssetPath(startup_scene, EAssetDomain::kProject);

            startup_scene = PathUtils::FormatFilePath(startup_scene);
            if (PathUtils::IsSystemPath(startup_scene))
                return AssetSystem::NormalizeAssetPath(startup_scene, EAssetDomain::kProject);

            const String asset_directory =
                    PathUtils::NormalizeRelativeDirectory(ToChar(project.Descriptor()._asset_directory));
            const String asset_prefix = asset_directory.empty() ? String{} : asset_directory + '/';
            if (!asset_prefix.empty() && startup_scene.starts_with(asset_prefix))
                startup_scene = startup_scene.substr(asset_prefix.size());

            return AssetSystem::NormalizeAssetPath("project://" + startup_scene, EAssetDomain::kProject);
        }


        void EditorApp::HandleLauncherOpen(const WString &project_file)
        {
            if (_launcher_state != EEditorLauncherState::kBrowsing || _launcher_create_in_progress)
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("A project open request is already in progress.");
                return;
            }
            if (_launcher_status == nullptr || project_file.empty())
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Select a project file first.");
                return;
            }

            if (_launcher_preflight_thread.joinable())
                _launcher_preflight_thread.join();

            ++_launcher_open_request_id;
            const u64 request_id = _launcher_open_request_id;
            _launcher_state = EEditorLauncherState::kPreflighting;
            _launcher_load_stage = EProjectLoadStage::kNone;
            _launcher_load_cancel_requested = false;
            _last_handoff_failure.reset();
            _launcher_open_request.reset();
            _launcher_preflight_result_ready.store(false, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lock(_launcher_preflight_mutex);
                _launcher_preflight_result.reset();
                _launcher_preflight_result_request_id = 0u;
            }

            SetLauncherControlsInteractive(false);
            if (_launcher_cancel_load_button != nullptr)
            {
                _launcher_cancel_load_button->SetVisibility(UI::EVisibility::kVisible);
                _launcher_cancel_load_button->SetInteractiveEnabled(true);
            }
            _launcher_status->SetText("Preflighting project...");

            _launcher_preflight_thread = std::thread([this, project_file, request_id]()
            {
                ProjectPreflightResult result = PreflightProject(project_file);
                if (result._is_valid && ShouldInjectHandoffFailure("Preflight"))
                {
                    result._is_valid = false;
                    result._error_code = "preflight_injected_failure";
                    result._message = "Injected failure at Preflight.";
                }
                {
                    std::lock_guard<std::mutex> lock(_launcher_preflight_mutex);
                    _launcher_preflight_result = std::move(result);
                    _launcher_preflight_result_request_id = request_id;
                }
                _launcher_preflight_result_ready.store(true, std::memory_order_release);
            });
        }


        void EditorApp::CancelLauncherOpen()
        {
            if (_launcher_state != EEditorLauncherState::kPreflighting &&
                _launcher_state != EEditorLauncherState::kLoadingProject)
                return;

            _launcher_load_cancel_requested = true;
            if (_launcher_cancel_load_button != nullptr)
                _launcher_cancel_load_button->SetInteractiveEnabled(false);
            if (_launcher_status != nullptr)
                _launcher_status->SetText("Cancelling project open...");
            LOG_INFO("[LauncherHandoff] Cancel requested during state={} stage={}",
                     static_cast<u32>(_launcher_state), ProjectLoadStageName(_launcher_load_stage));
        }


        void EditorApp::SetLauncherControlsInteractive(bool enabled)
        {
            if (_launcher_input != nullptr)
                _launcher_input->SetInteractiveEnabled(enabled);
            if (_launcher_action != nullptr)
                _launcher_action->SetInteractiveEnabled(enabled);
            if (_launcher_browse_button != nullptr)
                _launcher_browse_button->SetInteractiveEnabled(enabled);
            if (_launcher_new_project_button != nullptr)
                _launcher_new_project_button->SetInteractiveEnabled(enabled);
            if (_launcher_theme_button != nullptr)
                _launcher_theme_button->SetInteractiveEnabled(enabled);
            SetContainerChildrenInteractive(_launcher_recent_content, enabled);
            if (_launcher_cancel_load_button != nullptr && enabled)
                _launcher_cancel_load_button->SetVisibility(UI::EVisibility::kCollapsed);
        }


        void EditorApp::CaptureLauncherBaselineSnapshot()
        {
            _launcher_baseline = {};
            _launcher_baseline._captured = true;
            _launcher_baseline._engine_config = g_engine_config;
            _launcher_baseline._engine_config_path = Application::GetEngineConfigPath();
            _launcher_baseline._engine_config_fallback_path = Application::GetEngineConfigFallbackPath();
            _launcher_baseline._app_cache_path = Application::GetAppCachePath();
            _launcher_baseline._project_root_path = Application::GetStoredProjectRootPath();
            _launcher_baseline._editor_config = _editor_config;
            _launcher_baseline._theme_overridden = _launcher_theme_overridden;
            if (GetWindowPtr() != nullptr)
            {
                const auto [w, h] = GetWindow().GetClientSize();
                _launcher_baseline._window_width = w;
                _launcher_baseline._window_height = h;
                _launcher_baseline._window_title = GetWindow().GetTitle();
            }
        }


        void EditorApp::DestroyLauncherUI()
        {
            if (_launcher_widget != nullptr)
            {
                if (auto *ui_manager = UI::UIManager::Get())
                    ui_manager->UnRegisterWidget(_launcher_widget.get());
                _launcher_widget.reset();
            }
            _launcher_recent_item_buttons.clear();
            _launcher_recent_remove_buttons.clear();
            _launcher_recent_item_paths.clear();
            _launcher_selected_recent_index = -1;
            _launcher_root = nullptr;
            _launcher_recent_content = nullptr;
            _launcher_recent_list = nullptr;
            _launcher_input = nullptr;
            _launcher_action = nullptr;
            _launcher_cancel_load_button = nullptr;
            _launcher_theme_button = nullptr;
            _launcher_browse_button = nullptr;
            _launcher_new_project_button = nullptr;
            _launcher_create_action = nullptr;
            _launcher_create_back_action = nullptr;
            _launcher_project_parent_browse = nullptr;
            _launcher_status = nullptr;
            _launcher_browser_page = nullptr;
            _launcher_create_page = nullptr;
            _launcher_template_picker = nullptr;
            _launcher_templates.clear();
            _launcher_project_name_input = nullptr;
            _launcher_project_parent_input = nullptr;
            _launcher_project_path_preview = nullptr;
            _launcher_create_status = nullptr;
        }


        void EditorApp::TickLauncherHandoff()
        {
            if (_launcher_state == EEditorLauncherState::kBrowsing ||
                _launcher_state == EEditorLauncherState::kWorkspaceReady ||
                _launcher_state == EEditorLauncherState::kRollingBack ||
                _launcher_state == EEditorLauncherState::kShuttingDown)
                return;

            if (State() == EApplicationState::EApplicationState_Exit)
                return;

            if (_launcher_state == EEditorLauncherState::kCommittingWorkspace)
            {
                if (!_committing_frame_rendered)
                    return;

                const ProjectPreflightResult opened = _launcher_open_request.value_or(ProjectPreflightResult{});
                DestroyLauncherUI();
                _workspace_committed = true;
                SetCanPersistEngineConfig(true);
                _launcher_state = EEditorLauncherState::kWorkspaceReady;
                _launcher_load_stage = EProjectLoadStage::kNone;
                _launcher_open_request.reset();

                if (_launcher_recent_store != nullptr && !opened._project_file.empty())
                {
                    String recent_error;
                    if (!_launcher_recent_store->RecordOpened(opened._project_file, opened._display_name, recent_error))
                        LOG_WARNING("[LauncherHandoff] Failed to record recent project: {}", recent_error);
                }
                SaveAutomationSessionIfActive();
                LOG_INFO(L"[LauncherHandoff] Workspace committed for {} ({})",
                         opened._project_file, ToWChar(opened._display_name));
                return;
            }

            if (_launcher_state == EEditorLauncherState::kPreflighting)
            {
                if (!_launcher_preflight_result_ready.load(std::memory_order_acquire))
                    return;

                if (_launcher_preflight_thread.joinable())
                    _launcher_preflight_thread.join();
                _launcher_preflight_result_ready.store(false, std::memory_order_release);

                std::optional<ProjectPreflightResult> result;
                u64 result_request_id = 0u;
                {
                    std::lock_guard<std::mutex> lock(_launcher_preflight_mutex);
                    result = std::move(_launcher_preflight_result);
                    result_request_id = _launcher_preflight_result_request_id;
                    _launcher_preflight_result.reset();
                }

                if (_launcher_load_cancel_requested || result_request_id != _launcher_open_request_id)
                {
                    _launcher_load_cancel_requested = false;
                    _launcher_state = EEditorLauncherState::kBrowsing;
                    _launcher_load_stage = EProjectLoadStage::kNone;
                    SetLauncherControlsInteractive(true);
                    if (_launcher_status != nullptr)
                        _launcher_status->SetText("Project open cancelled.");
                    return;
                }

                if (!result.has_value() || !result->_is_valid)
                {
                    const String error_code = result ? result->_error_code : String("preflight_no_result");
                    const String message = result ? result->_message : String("Preflight returned no result.");
                    _last_handoff_failure = ProjectHandoffFailure{
                        ._stage = EProjectLoadStage::kNone,
                        ._error_code = error_code,
                        ._message = message,
                        ._project_file = result ? result->_project_file : WString{}
                    };
                    _launcher_state = EEditorLauncherState::kBrowsing;
                    _launcher_load_stage = EProjectLoadStage::kNone;
                    SetLauncherControlsInteractive(true);
                    if (_launcher_status != nullptr)
                        _launcher_status->SetText(std::format("Preflight failed: {} ({})", message, error_code));
                    LOG_ERROR("[LauncherHandoff] Preflight failed: {} ({})", message, error_code);
                    return;
                }

                CaptureLauncherBaselineSnapshot();
                _launcher_open_request = std::move(*result);
                _launcher_state = EEditorLauncherState::kLoadingProject;
                _launcher_load_stage = EProjectLoadStage::kBindProject;
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Loading project: BindProject...");
                return;
            }

            if (_launcher_state != EEditorLauncherState::kLoadingProject || !_launcher_open_request.has_value())
                return;

            if (_launcher_load_cancel_requested)
            {
                const WString project_file = _launcher_open_request->_project_file;
                _last_handoff_failure = ProjectHandoffFailure{
                    ._stage = _launcher_load_stage,
                    ._error_code = "cancelled",
                    ._message = "Project load cancelled by user.",
                    ._project_file = project_file
                };
                RollbackProjectStages(true);
                if (_launcher_status != nullptr)
                    _launcher_status->SetText(std::format("Project load cancelled at {}.",
                                                          ProjectLoadStageName(_last_handoff_failure->_stage)));
                return;
            }

            const ProjectPreflightResult request = *_launcher_open_request;
            const EProjectLoadStage stage = _launcher_load_stage;
            String error_code;
            String error_message;
            bool ok = false;

            switch (stage)
            {
            case EProjectLoadStage::kBindProject:
                _handoff_desc = {};
                _handoff_desc._window_width = 1600u;
                _handoff_desc._window_height = 900u;
                _handoff_desc._gameview_width = 1600u;
                _handoff_desc._gameview_height = 900u;
                _handoff_desc._window_flags = _desc._window_flags;
                ok = RunStageBindProject(true, request, _handoff_desc, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kMountAssets;
                break;
            case EProjectLoadStage::kMountAssets:
                ok = RunStageMountAssets(request, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kRuntimeServices;
                break;
            case EProjectLoadStage::kRuntimeServices:
                ok = RunStageRuntimeServices(true, _init_ctx, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kLoadScene;
                break;
            case EProjectLoadStage::kLoadScene:
                ok = RunStageLoadScene(true, _init_ctx, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kEditorServices;
                break;
            case EProjectLoadStage::kEditorServices:
                ok = RunStageEditorServices(true, _init_ctx, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kCommitWorkspace;
                break;
            case EProjectLoadStage::kCommitWorkspace:
                _launcher_state = EEditorLauncherState::kCommittingWorkspace;
                _committing_frame_rendered = false;
                ok = RunStageCommitWorkspace(true, _handoff_desc, error_code, error_message);
                break;
            default:
                error_code = "invalid_stage";
                error_message = "Invalid project load stage.";
                ok = false;
                break;
            }

            if (!ok)
            {
                LOG_ERROR("[LauncherHandoff] Stage {} failed: {} ({})",
                          ProjectLoadStageName(stage), error_message, error_code);
                _last_handoff_failure = ProjectHandoffFailure{
                    ._stage = stage,
                    ._error_code = error_code,
                    ._message = error_message,
                    ._project_file = request._project_file
                };
                RollbackProjectStages(true);
                if (_launcher_status != nullptr)
                {
                    _launcher_status->SetText(std::format("{} failed: {} ({})",
                                                          ProjectLoadStageName(stage), error_message, error_code));
                }
                return;
            }

            if (_launcher_state == EEditorLauncherState::kLoadingProject && _launcher_status != nullptr)
            {
                _launcher_status->SetText(std::format("Loading project: {}...",
                                                      ProjectLoadStageName(_launcher_load_stage)));
            }
        }


        bool EditorApp::RunStageBindProject(bool from_launcher, const ProjectPreflightResult &request,
                                            ApplicationDesc &desc, String &out_error_code, String &out_error_message)
        {
            if (!from_launcher)
                return true;

            auto &proj_mgr = ProjectManager::Get();
            if (!proj_mgr.OpenProject(request._project_file))
            {
                out_error_code = "open_project_failed";
                out_error_message = std::format("Failed to open project descriptor '{}'.",
                                                ToChar(request._project_file));
                return false;
            }
            _stage_project_opened = true;

            Project &project = proj_mgr.CurrentProject();
            Application::SetProjectRootPath(project.RootDirectory());
            Application::SetAppCachePath(project.LibraryDirectory());
            Application::LoadEngineConfig();
            if (_init_ctx._graphics_mode == EApplicationGraphicsMode::kNone)
                g_engine_config.isMultiThreadRender = false;

            _camera_controller = MakeScope<FirstPersonCameraController>();
            LoadEditorConfig(desc, true);
            if (_init_ctx._render_width != 0u && _init_ctx._render_height != 0u)
            {
                desc._gameview_width = _init_ctx._render_width;
                desc._gameview_height = _init_ctx._render_height;
            }
            if (!_init_ctx._scene_path.empty())
                _opened_scene_path = _init_ctx._scene_path;

            if (ShouldInjectHandoffFailure("BindProject"))
            {
                out_error_code = "bind_project_injected_failure";
                out_error_message = "Injected failure at BindProject.";
                return false;
            }
            return true;
        }


        bool EditorApp::RunStageMountAssets(const ProjectPreflightResult &request, String &out_error_code,
                                            String &out_error_message)
        {
            (void) request;
            if (!ProjectManager::Get().HasOpenedProject())
            {
                out_error_code = "project_not_open";
                out_error_message = "No project is bound before mounting assets.";
                return false;
            }

            const Project &project = ProjectManager::Get().CurrentProject();
            AssetSystemProjectMountConfig mount_cfg;
            mount_cfg._project_root = project.RootDirectory();
            mount_cfg._project_asset_root = project.AssetDirectory();
            mount_cfg._project_library_root = project.LibraryDirectory();
            mount_cfg._project_database_path = Path(project.LibraryDirectory()) / "AssetDatabase.json";
            mount_cfg._cache_root = project.LibraryDirectory();
            mount_cfg._fallback_cache_root = _launcher_baseline._captured
                ? Path(_launcher_baseline._app_cache_path)
                : Path(Application::GetAppCachePath());
            mount_cfg._read_only = project.IsReadOnly();

            if (AssetSystem::Get().MountProject(mount_cfg) != 0)
            {
                out_error_code = "mount_assets_failed";
                out_error_message = std::format("Failed to mount project assets under '{}'.",
                                                ToChar(project.RootDirectory()));
                return false;
            }
            _stage_assets_mounted = true;

            if (ShouldInjectHandoffFailure("MountAssets"))
            {
                out_error_code = "mount_assets_injected_failure";
                out_error_message = "Injected failure at MountAssets.";
                return false;
            }
            return true;
        }


        bool EditorApp::RunStageRuntimeServices(bool from_launcher, const ApplicationInitContext &ctx,
                                                String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (from_launcher)
            {
                if (!InitializeProjectServicesForHandoff(ctx))
                {
                    out_error_code = "runtime_services_init_failed";
                    out_error_message = "Failed to initialize runtime project services.";
                    return false;
                }
                _stage_runtime_services = true;
            }

            if (!is_cpu_only)
            {
                _plugin_manager = MakeScope<PluginManager>();
                if (!_plugin_manager->Initialize())
                {
                    LOG_ERROR("[Plugin] Failed to initialize PluginManager");
                    _plugin_manager.reset();
                    out_error_code = "plugin_manager_init_failed";
                    out_error_message = "Failed to initialize PluginManager.";
                    return false;
                }
                _plugin_manager->SetProgressCallback([this, tasks = std::map<String, EditorProgressHandle>{}]
                    (const char *title, const char *message, u64 completed, EPluginProgressState state) mutable
                {
                    const String key = title ? title : "Plugin task";
                    if (state == EPluginProgressState::kBegin)
                    {
                        auto found = tasks.find(key);
                        if (found != tasks.end())
                            found->second.Cancel();
                        tasks[key] = _progress_service.BeginTask(key, 0, false);
                    }
                    auto found = tasks.find(key);
                    if (found == tasks.end())
                        return;
                    auto &handle = found->second;
                    handle.SetCompleted(completed);
                    handle.SetMessage(message ? message : "");
                    if (state == EPluginProgressState::kCompleted)
                        handle.Complete();
                    else if (state == EPluginProgressState::kFailed)
                        handle.Fail(message ? message : "Plugin task failed");
                    else if (state == EPluginProgressState::kCancelled)
                        handle.Cancel();
                    if (state != EPluginProgressState::kBegin && state != EPluginProgressState::kRunning)
                        tasks.erase(found);
                });
                _plugin_tick_handle = _before_update.Subscribe([this]
                {
                    if (_plugin_manager)
                        _plugin_manager->Tick(TimeMgr::s_delta_time);
                });
                LOG_INFO("[Plugin] Editor host initialized");
                _plugin_manager->ScanPlugins({(fs::path(Application::GetAiluRoot()) / L"Plugins").wstring(),
                    (fs::path(ProjectManager::Get().CurrentProject().RootDirectory()) / L"Plugins").wstring()});
            }

            if (!is_offscreen && !is_cpu_only)
            {
            }

            if (!is_cpu_only)
            {
                _pipeline = AL_NEW_TAG(EMemoryTag::kEditor, Render::RenderPipeline);
                Render::RenderPipeline::Register(_pipeline);
            }

            if (from_launcher && ShouldInjectHandoffFailure("RuntimeServices"))
            {
                out_error_code = "runtime_services_injected_failure";
                out_error_message = "Injected failure at RuntimeServices.";
                return false;
            }
            return true;
        }


        bool EditorApp::RunStageLoadScene(bool from_launcher, const ApplicationInitContext &ctx,
                                          String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (!is_cpu_only)
            {
                Selection::RemoveSlection();
                if (!ctx._scene_path.empty())
                {
                    _opened_scene_path = ctx._scene_path;
                }
                else
                {
                    const String startup_scene = ResolveStartupScenePath();
                    if (!from_launcher && !_opened_scene_path.empty())
                    {
                        Path resolved_scene_path;
                        std::error_code fs_error;
                        if (!AssetSystem::TryResolveAssetUri(_opened_scene_path, resolved_scene_path) ||
                            !fs::exists(resolved_scene_path, fs_error) || fs_error)
                        {
                            if (!startup_scene.empty())
                            {
                                LOG_WARNING("[EditorApp] Cached scene '{}' not found in project; falling back to startup scene '{}'.",
                                            _opened_scene_path, startup_scene);
                                _opened_scene_path = startup_scene;
                            }
                        }
                    }
                    else
                    {
                        _opened_scene_path = startup_scene;
                    }
                }

                if (_opened_scene_path.empty())
                {
                    out_error_code = "scene_not_found";
                    out_error_message = "failed to load scene: no startup scene configured";
                    return false;
                }
                if (from_launcher && ShouldInjectHandoffFailure("LoadScene"))
                {
                    out_error_code = "load_scene_injected_failure";
                    out_error_message = "Injected failure at LoadScene.";
                    return false;
                }
                SceneManagement::SceneMgr::Get().SetEditorStreamingHostEnabled(true);
                const auto opened_scene = SceneManagement::SceneMgr::Get().OpenScene(_opened_scene_path);
                if (opened_scene == nullptr)
                {
                    out_error_code = "scene_not_found";
                    out_error_message = std::format("failed to load scene '{}'", _opened_scene_path);
                    return false;
                }
            }
            if (!is_cpu_only && (is_offscreen || _is_batch_mode))
            {
                if (auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene(); active_scene != nullptr)
                {
                    if (auto *main_camera = active_scene->FindMainCamera(); main_camera != nullptr)
                        Camera::sCurrent = main_camera;
                }
                if (auto *target = GetOffscreenTarget(); target != nullptr && Camera::sCurrent != nullptr)
                {
                    Camera::sCurrent->OutputSize(target->Width(), target->Height());
                    Camera::sCurrent->TargetTexture(target);
                }
            }
            return true;
        }


        bool EditorApp::RunStageEditorServices(bool from_launcher, const ApplicationInitContext &ctx,
                                               String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (from_launcher && !is_offscreen && !is_cpu_only && !_stage_imgui_attached)
            {
                if (!CreateAndPushImGuiLayerForHandoff())
                {
                    out_error_code = "imgui_init_failed";
                    out_error_message = "Failed to initialize ImGui layer.";
                    return false;
                }
                _stage_imgui_attached = true;
            }

            if (!is_offscreen && !is_cpu_only)
            {
                LoadEditorResource();
                // Prewarm the bundled placeholder, not any candidate asset.
                AssetTypeRegistry::Get().GetTypeIcon(nullptr);
                UI::ObjectAssetDropdown::SetAssetIconProvider([](const Guid &guid, const Type *type, const Ref<Object> &)
                { return AssetTypeRegistry::Get().GetCachedIcon(guid, type); });
                InitializeEditorTheme();
            }

            if (!is_cpu_only && !_editor_registries_registered)
            {
                RegisterComponentEditors();
                RegisterPlaceActors();
                RegisterDefaultComponentDescriptors();
                AutomationAdapterRegistry::Get().Initialize();
                _editor_registries_registered = true;
            }

            if (!_console_registry)
                _console_registry = MakeScope<ConsoleCommandRegistry>();

            _vfx_preview_service = MakeScope<AutomationVfxPreviewService>();
            _asset_preview_service = MakeScope<AutomationAssetPreviewService>();
            _animation_preview_service = MakeScope<AutomationAnimationPreviewService>();
            _view_capture_service = MakeScope<ViewCaptureService>();
            if (!is_cpu_only && UI::UIManager::Get() != nullptr)
            {
                _ui_preview_service = MakeScope<AutomationUIPreviewService>(*this);
            }
            _view_capture_tick_handle = _before_update.Subscribe([this]
            {
                if (_view_capture_service)
                    _view_capture_service->Tick();
                if (_asset_preview_service)
                    _asset_preview_service->Tick();
                if (_animation_preview_service)
                {
                    _animation_preview_service->Tick();
                }
            });
            _view_capture_render_handle = _before_render.Subscribe([this]
            {
                if (_view_capture_service)
                    _view_capture_service->BeforeRender();
                if (_asset_preview_service)
                    _asset_preview_service->BeforeRender();
                if (_animation_preview_service)
                {
                    _animation_preview_service->BeforeRender();
                }
            });

            _automation_after_render_handle = _after_render.Subscribe([this]
            {
                if (_view_capture_service)
                {
                    _view_capture_service->AfterRender();
                }
                if (_ui_preview_service)
                {
                    _ui_preview_service->Tick();
                }
            });

            _automation_service = MakeScope<EditorAutomationService>();
            _automation_service->Initialize();
            if (auto *ui_renderer = UI::UIRenderer::Get())
            {
                _vfx_preview_frontend_handle = ui_renderer->FrontendUpdate().Subscribe([this]
                {
                    if (_vfx_preview_service)
                        _vfx_preview_service->Tick();
                    if (_automation_service)
                        _automation_service->TickFrontend();
                    if (_vfx_preview_service)
                        _vfx_preview_service->BeforeRender();
                });
            }
            _automation_tick_handle = _before_update.Subscribe([this]
            {
                if (_automation_service)
                    _automation_service->Tick();
                AutomationAssetService::Tick();
                AutomationSceneStreamingService::Tick();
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

            if (_material_publish_listener_id == 0u)
            {
                _material_publish_listener_id = AssetSystem::Get().AddPublishedListener(
                    [](const AssetPublishedEvent &event)
                    {
                        if (event._state != EAssetLoadState::kReady)
                            return;
                        auto &scene_mgr = SceneManagement::SceneMgr::Get();
                        if (scene_mgr.IsPlaying())
                            return;
                        SceneManagement::Scene *scene = scene_mgr.ActiveScene();
                        if (scene == nullptr)
                            return;
                        const auto published_material = std::dynamic_pointer_cast<Render::Material>(event._asset.ResolveMutableSnapshot());
                        if (!published_material)
                            return;
                        const auto sync_mesh_materials = [&event, &published_material](auto &components)
                        {
                            for (auto &comp : components)
                            {
                                const size_t count = std::min(comp._p_mats.size(), comp._material_guids.size());
                                for (size_t slot = 0u; slot < count; ++slot)
                                {
                                    if (comp._material_guids[slot] == event._guid && comp._p_mats[slot] != published_material)
                                        comp._p_mats[slot] = published_material;
                                }
                            }
                        };
                        sync_mesh_materials(scene->GetRegister().View<ECS::StaticMeshComponent>());
                        sync_mesh_materials(scene->GetRegister().View<ECS::CSkeletonMesh>());
                    });
            }
            {
                AutomationSceneService::Register(_automation_service->Registry());
                AutomationSceneStreamingService::Register(_automation_service->Registry());
                AutomationAssetService::Register(_automation_service->Registry());
                AutomationContentService::Register(_automation_service->Registry());
                AutomationAnimationService::Register(_automation_service->Registry());
                AutomationUIService::Register(_automation_service->Registry(), _gameplay_session.get());
                if (_ui_preview_service)
                {
                    _ui_preview_service->Register(_automation_service->Registry());
                }
                AutomationTerrainService::Register(_automation_service->Registry());
                AutomationScatterService::Register(_automation_service->Registry());
                AutomationVfxService::Register(_automation_service->Registry(),
                                               [this](EditorAutomationContext &context, const AutomationObject &arguments)
                                               {
                                                   return _vfx_preview_service->InspectRuntime(context, arguments);
                                               });
                _vfx_preview_service->Register(_automation_service->Registry());
                _asset_preview_service->Register(_automation_service->Registry());
                _animation_preview_service->Register(_automation_service->Registry());
                AutomationWriteService::Register(_automation_service->Registry());
                AutomationPhysicsService::Register(_automation_service->Registry());
                AutomationDestructiveService::Register(_automation_service->Registry());
                AutomationCaptureService::Register(_automation_service->Registry(), *_view_capture_service);
                RegisterEditorAutomationMethods(_automation_service->Registry(), _view_capture_service.get());
                const u32 automation_command_count =
                    RegisterAutomationConsoleCommands(*_console_registry, _automation_service->Registry());
                LOG_INFO("Registered {} automation commands in Terminal", automation_command_count);
            }

            if (_plugin_manager != nullptr)
            {
                _plugin_automation_host = MakeScope<EditorPluginAutomationHost>(_automation_service->Registry());
                _plugin_manager->SetAutomationService(_plugin_automation_host.get());
                if (!_is_batch_mode)
                {
                    _plugin_manager->LoadAutoloadPlugins();
                    if (!_startup_plugin_path.empty())
                        _plugin_manager->LoadPlugin(_startup_plugin_path);
                }
            }

            if (!is_cpu_only && !_is_batch_mode)
            {
                _pipe_server = MakeScope<AutomationPipeServer>();
                _pipe_server->Initialize(*_automation_service, _automation_host_policy);
            }

            if (from_launcher && ShouldInjectHandoffFailure("EditorServices"))
            {
                out_error_code = "editor_services_injected_failure";
                out_error_message = "Injected failure at EditorServices.";
                return false;
            }
            return true;
        }


        bool EditorApp::RunStageCommitWorkspace(bool from_launcher, const ApplicationDesc &desc,
                                                String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = _init_ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = _init_ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (from_launcher && _launcher_widget != nullptr)
            {
                if (auto *ui_manager = UI::UIManager::Get())
                    ui_manager->UnRegisterWidget(_launcher_widget.get());
            }

            if (!is_offscreen && !is_cpu_only && !_is_batch_mode)
            {
                _p_editor_layer = AL_NEW_TAG(EMemoryTag::kEditor, EditorLayer);
                PushLayer(_p_editor_layer);
                _stage_editor_layer_pushed = true;
            }

            _is_playing_mode = false;
            _is_simulate_mode = false;

            if (!is_offscreen && !is_cpu_only)
                ConfigureResourceReloading();

            if (from_launcher)
            {
                SetUIOnlyMode(false);
                _stage_ui_mode_switched = true;

                if (GetWindowPtr() != nullptr)
                {
                    const u32 target_w = desc._window_width > 0u ? desc._window_width : 1600u;
                    const u32 target_h = desc._window_height > 0u ? desc._window_height : 900u;
                    GetWindow().SetMinimumClientSize(640u, 480u);
                    const auto [cur_w, cur_h] = GetWindow().GetClientSize();
                    if (cur_w != target_w || cur_h != target_h)
                    {
                        GetWindow().SetClientSize(static_cast<u16>(target_w), static_cast<u16>(target_h));
                        Render::GraphicsContext::Get().ApplyPendingSwapChainResizes();
                        Render::RenderTexture::s_backbuffer = Render::RenderTexture::WindowBackBuffer(GetWindowPtr());
                    }
                    GetWindow().SetTitle(g_engine_config.isMultiThreadRender ? "AiluEngine -mt" : "AiluEngine");
                }

                if (!is_cpu_only && g_engine_config.isMultiThreadRender)
                {
                    SetMultiThreadRendering(true);
                    _stage_mt_switched = true;
                }

                if (ShouldInjectHandoffFailure("CommitWorkspace"))
                {
                    out_error_code = "commit_workspace_injected_failure";
                    out_error_message = "Injected failure at CommitWorkspace.";
                    return false;
                }
            }
            return true;
        }


        void EditorApp::ShutdownEditorServices()
        {
            if (auto *ui_renderer = UI::UIRenderer::Get())
                ui_renderer->FrontendUpdate().Unsubscribe(_vfx_preview_frontend_handle);
            _vfx_preview_frontend_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_plugin_tick_handle);
            _plugin_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_automation_tick_handle);
            _automation_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_view_capture_tick_handle);
            _view_capture_tick_handle = Delegate<>::kInvalidHandle;
            _before_render.Unsubscribe(_view_capture_render_handle);
            _view_capture_render_handle = Delegate<>::kInvalidHandle;
            _after_render.Unsubscribe(_automation_after_render_handle);
            _automation_after_render_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_gameplay_tick_handle);
            _gameplay_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_agent_dock_tick_handle);
            _agent_dock_tick_handle = Delegate<>::kInvalidHandle;
            if (_material_publish_listener_id != 0u)
            {
                if (auto *assets = AssetSystem::TryGet())
                    assets->RemovePublishedListener(_material_publish_listener_id);
                _material_publish_listener_id = 0u;
            }

            // Batch mode has no EditorLayer, but ImGui, previews and the pipeline can still own in-flight GPU resources.
            SetMultiThreadRendering(false);
            if (g_pGfxContext != nullptr)
                g_pGfxContext->WaitForGpu();

            if (_p_editor_layer != nullptr)
            {
                if (_stage_editor_layer_pushed)
                {
                    GetLayerStack().PopLayer(_p_editor_layer);
                }
                AL_DELETE(_p_editor_layer);
                _p_editor_layer = nullptr;
                _stage_editor_layer_pushed = false;
            }
            if (_pipe_server)
            {
                _pipe_server->Finalize();
                _pipe_server.reset();
            }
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
            if (_agent_dock_service)
            {
                _agent_dock_service->Shutdown();
                _agent_dock_service.reset();
            }
            if (_gameplay_service)
            {
                _gameplay_service->Shutdown();
                _gameplay_service.reset();
            }
            if (_gameplay_session)
                _gameplay_session.reset();
            if (_ui_preview_service)
            {
                _ui_preview_service->Shutdown();
                _ui_preview_service.reset();
            }
            if (_asset_preview_service)
            {
                _asset_preview_service->Shutdown();
                _asset_preview_service.reset();
            }
            if (_animation_preview_service)
            {
                _animation_preview_service->Shutdown();
                _animation_preview_service.reset();
            }
            if (_vfx_preview_service)
            {
                _vfx_preview_service->Shutdown();
                _vfx_preview_service.reset();
            }
            if (_view_capture_service)
            {
                _view_capture_service->Shutdown();
                _view_capture_service.reset();
            }
            if (_automation_service)
            {
                _automation_service->Finalize();
                AutomationAssetService::Shutdown();
                AutomationSceneStreamingService::Shutdown();
                // Owning Undo snapshots must release project resources before ResourceMgr/graphics teardown.
            }
            EditorCommandManager::Get().Clear();
            if (_automation_service)
                _automation_service.reset();
            AssetPreviewGenerator::Shutdown();
            AssetTypeRegistry::Get().ClearProjectPreviews();
            if (_stage_imgui_attached)
            {
                DestroyImGuiLayerForRollback();
                _stage_imgui_attached = false;
            }
            if (_is_resource_reload_configured)
            {
                AssetSystem::SetFileWatchService(nullptr);
                _resource_reload_service.Clear();
                _file_change_dispatcher.Clear();
                _file_watch_service.Clear();
                _watched_theme_paths.clear();
                _is_resource_reload_configured = false;
            }
            if (_is_multi_thread_rendering.load())
                SetMultiThreadRendering(false);
            Render::RenderPipeline::Register(nullptr);
            AL_DELETE(_pipeline);
            _pipeline = nullptr;
            Camera::sScene = nullptr;
            Camera::sCurrent = nullptr;
            AL_DELETE(_p_scene_camera);
            _p_scene_camera = nullptr;
            _camera_controller.reset();
            _opened_scene_path.clear();
            Selection::RemoveSlection();
            _console_registry.reset();
        }


        void EditorApp::RollbackProjectStages(bool restore_launcher_ui)
        {
            _launcher_state = EEditorLauncherState::kRollingBack;
            _launcher_load_cancel_requested = false;
            _committing_frame_rendered = false;

            if (_stage_mt_switched || _is_multi_thread_rendering.load())
            {
                SetMultiThreadRendering(false);
                _stage_mt_switched = false;
            }
            if (_stage_ui_mode_switched)
            {
                SetUIOnlyMode(true);
                _stage_ui_mode_switched = false;
            }
            SetCanPersistEngineConfig(false);
            _workspace_committed = false;

            ShutdownEditorServices();

            if (_stage_runtime_services)
            {
                ShutdownProjectServicesForHandoff();
                _stage_runtime_services = false;
            }
            if (_stage_assets_mounted)
            {
                const Path fallback_cache = _launcher_baseline._captured
                    ? Path(_launcher_baseline._app_cache_path)
                    : Path{};
                AssetSystem::Get().UnmountProject(fallback_cache);
                _stage_assets_mounted = false;
            }
            if (_stage_project_opened)
            {
                ProjectManager::Get().CloseProject();
                _stage_project_opened = false;
            }

            if (_launcher_baseline._captured)
            {
                g_engine_config = _launcher_baseline._engine_config;
                Application::SetEngineConfigPath(_launcher_baseline._engine_config_path,
                                                 _launcher_baseline._engine_config_fallback_path);
                Application::SetAppCachePath(_launcher_baseline._app_cache_path);
                Application::SetProjectRootPath(_launcher_baseline._project_root_path);
                _editor_config = _launcher_baseline._editor_config;
                _launcher_theme_overridden = _launcher_baseline._theme_overridden;
                if (restore_launcher_ui && GetWindowPtr() != nullptr)
                {
                    GetWindow().SetMinimumClientSize(800u, 560u);
                    const auto [cur_w, cur_h] = GetWindow().GetClientSize();
                    if (cur_w != _launcher_baseline._window_width || cur_h != _launcher_baseline._window_height)
                    {
                        GetWindow().SetClientSize(static_cast<u16>(_launcher_baseline._window_width),
                                                  static_cast<u16>(_launcher_baseline._window_height));
                        Render::GraphicsContext::Get().ApplyPendingSwapChainResizes();
                        Render::RenderTexture::s_backbuffer = Render::RenderTexture::WindowBackBuffer(GetWindowPtr());
                    }
                    GetWindow().SetTitle(_launcher_baseline._window_title);
                }
            }

            _launcher_open_request.reset();
            _launcher_load_stage = EProjectLoadStage::kNone;

            if (restore_launcher_ui)
            {
                _console_registry = MakeScope<ConsoleCommandRegistry>();
                if (_launcher_widget != nullptr)
                {
                    if (auto *ui_manager = UI::UIManager::Get())
                        ui_manager->RegisterWidget(_launcher_widget);
                }
                InitializeEditorTheme();
                SetLauncherControlsInteractive(true);
                _launcher_state = EEditorLauncherState::kBrowsing;
            }
        }


        void EditorApp::SaveAutomationSessionIfActive()
        {
            const bool is_cpu_only = _init_ctx._graphics_mode == EApplicationGraphicsMode::kNone;
            if (!is_cpu_only && !_is_batch_mode && _pipe_server && ProjectManager::Get().HasOpenedProject())
            {
                AutomationSessionInfo session_info;
                session_info._pid = GetCurrentProcessId();
                session_info._session_id = _pipe_server->SessionId();
                session_info._pipe_name = _pipe_server->PipeName();
                session_info._project_path = ToChar(ProjectManager::Get().CurrentProject().RootDirectory());
                session_info._editor_version = GetEditorBuildIdentity()._product_version;
                session_info._component_identity = GetEditorBuildIdentity()._identity_json;
                session_info._engine_identity = GetEngineBuildIdentity()._identity_json;
                AutomationSession::Save(ProjectManager::Get().CurrentProject().RootDirectory(), session_info);
            }
        }

        EditorApp::~EditorApp()
        {
        }

    }
}
