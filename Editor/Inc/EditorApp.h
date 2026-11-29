#pragma once
#ifndef __EDITOR_APP__
#define __EDITOR_APP__

#include "Framework/Common/Application.h"
#include "Framework/Common/FileWatcher.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Vector.hpp"
#include "Widgets/EditorLayer.h"
#include "Common/EditorProgressService.h"
#include "Common/EditorLogService.h"
#include "Common/EditorTaskService.h"
#include "Common/ConsoleCommandRegistry.h"
#include "Framework/Common/JobSystem.h"
#include "Automation/AutomationTypes.h"
#include "Launcher/ProjectBrowser.h"
#include "Project/ProjectTemplate.h"
#include "Framework/Common/EngineConfig.h"
#include <filesystem>
#include <optional>
#include <atomic>
#include <mutex>
#include "generated/EditorApp.gen.h"

namespace Ailu
{
    namespace UI
    {
        class Button;
        class InputBlock;
        class Dropdown;
        class Text;
        class VerticalBox;
    }
    class PluginManager;
    class GameplayRunSession;
    using Math::Vector2f;
    using Math::Vector2UInt;
    using Math::Vector3f;
    using Math::Vector4f;

    namespace Render
    {
        class Camera;
    }
    namespace Editor
    {
        class GraphicsAnalyzerPreviewState;
        ASTRUCT()
        struct EditorConfig
        {
            GENERATED_BODY()
            APROPERTY(Category = "Window")
            Vector2UInt _window_size;
            APROPERTY(Category = "Window")
            Vector2UInt _viewport_size;
            APROPERTY(Category = "Camera")
            Vector3f _position;
            APROPERTY(Category = "Camera")
            Vector4f _rotation;
            APROPERTY(Category = "Camera")
            f32 _fov;
            APROPERTY(Category = "Camera")
            f32 _aspect;
            APROPERTY(Category = "Camera")
            f32 _near;
            APROPERTY(Category = "Camera")
            f32 _far;
            APROPERTY(Category = "Camera")
            f32 _move_speed;
            APROPERTY(Category = "Camera")
            Vector2f _controller_rot;
            APROPERTY(Category = "Scene")
            String _scene_path;
            APROPERTY(Category = "Theme")
            String _theme_preset = "Dark";
            APROPERTY(Category = "Theme")
            String _theme_style_path;
            APROPERTY(Category = "Theme")
            String _theme_ui_path;
            APROPERTY(Category = "Output")
            Color _output_info_color = Color(0.82f, 0.86f, 0.92f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_warning_color = Color(1.0f, 0.78f, 0.32f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_error_color = Color(1.0f, 0.36f, 0.36f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_debug_color = Color(0.62f, 0.78f, 1.0f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_trace_color = Color(0.65f, 0.68f, 0.74f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_general_color = Color(0.78f, 0.82f, 0.88f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_asset_color = Color(0.55f, 0.86f, 0.68f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_shader_color = Color(0.78f, 0.62f, 1.0f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_rhi_color = Color(0.98f, 0.64f, 0.42f, 1.0f);
            APROPERTY(Category = "Output")
            Color _output_editor_color = Color(0.40f, 0.82f, 1.0f, 1.0f);
        };

        ASTRUCT()
        struct TestObj
        {
            GENERATED_BODY()
            APROPERTY()
            String _name;
            APROPERTY()
            Object _p;
            APROPERTY()
            Vector<u32> _nums;
            APROPERTY()
            Vector<Object> _objs;
            APROPERTY()
            Vector2f _v2;
            APROPERTY()
            Vector3f _v3;
            APROPERTY()
            Vector4f _v4;
        };

        class InputLayer;
        class SceneLayer;
        class LauncherRecentList;
        class FirstPersonCameraController;
        class EditorAutomationService;
        class EditorPluginAutomationHost;
        class AutomationPipeServer;
        class ViewCaptureService;
        class AutomationGameplayService;
        class AgentDockService;
        struct LauncherHandoffSmokeContext;

        enum class EEditorLauncherState : u8
        {
            kBrowsing,
            kPreflighting,
            kLoadingProject,
            kCommittingWorkspace,
            kWorkspaceReady,
            kRollingBack,
            kShuttingDown,
        };

        enum class EProjectLoadStage : u8
        {
            kNone,
            kBindProject,
            kMountAssets,
            kRuntimeServices,
            kLoadScene,
            kEditorServices,
            kCommitWorkspace,
        };

        struct ProjectHandoffFailure
        {
            EProjectLoadStage _stage = EProjectLoadStage::kNone;
            String _error_code;
            String _message;
            WString _project_file;
        };

        struct LauncherBaselineSnapshot
        {
            bool _captured = false;
            EngineConfig _engine_config;
            WString _engine_config_path;
            WString _engine_config_fallback_path;
            WString _app_cache_path;
            WString _project_root_path;
            EditorConfig _editor_config;
            u32 _window_width = 1040u;
            u32 _window_height = 680u;
            String _window_title = "AiluEngine";
            bool _theme_overridden = false;
        };

        class EditorApp : public Ailu::Application
        {
            friend struct LauncherHandoffSmokeContext;
            DECLARE_DELEGATE(on_file_changed, const std::filesystem::path &);

        public:
            static EditorApp *GetEditor() { return static_cast<EditorApp *>(&Application::Get()); }
            //return  AiluEngine/Editor/EditorConfig.json
            static const WString &GetEditorConfigPath() { return s_editor_config_path; }
            static Path GetUserStateDirectory() { return Path(s_editor_config_path).parent_path(); }
            //return  AiluEngine/Editor/
            static const WString &GetEditorRootPath() { return s_editor_root_path; }

        public:
            EditorApp();
            ~EditorApp();
            int Initialize() final;
            int Initialize(ApplicationInitContext init_ctx);
            void Finalize() final;
            void Tick(f32 delta_time) final;
            // Startup-only override; DockManager retains this path for its load/save lifetime.
            void SetStartupDockLayoutPath(const WString &path) { _startup_dock_layout_path = path; }
            const WString &StartupDockLayoutPath() const { return _startup_dock_layout_path; }
            // Host-issued grant for the external automation pipe. Read-only by default.
            void SetAutomationHostPolicy(AutomationPermissionSet policy) { _automation_host_policy = policy; }
            // Explicit M1/live-plugin load after Automation setup; ignored in batch mode.
            void SetStartupPluginPath(const WString &path) { _startup_plugin_path = path; }
            FirstPersonCameraController &GetSceneCameraController() { return *_camera_controller; }
            Camera *GetSceneCamera() { return _p_scene_camera; }
            EditorAutomationService *GetAutomationService() { return _automation_service.get(); }
            EditorProgressService &GetProgressService() { return _progress_service; }
            EditorLogService *GetLogService() { return _log_service.get(); }
            ConsoleCommandRegistry *GetConsoleCommandRegistry() { return _console_registry.get(); }
            EditorTaskService *GetTaskService() { return _task_service.get(); }
            Ref<GraphicsAnalyzerPreviewState> GetGraphicsAnalyzerPreviewState();
            EditorConfig &GetEditorConfig() { return _editor_config; }
            const EditorConfig &GetEditorConfig() const { return _editor_config; }
            void SaveEditorConfig();
            void WatchEditorThemeFiles();
            bool IsBatchMode() const { return _is_batch_mode; }
            bool CanPersistWorkspace() const { return !_is_batch_mode && !IsUIOnlyMode() && _workspace_committed; }
            EEditorLauncherState LauncherState() const { return _launcher_state; }
            EProjectLoadStage LauncherLoadStage() const { return _launcher_load_stage; }
            const std::optional<ProjectHandoffFailure> &LastHandoffFailure() const { return _last_handoff_failure; }
            const String &InitializationErrorCode() const { return _initialization_error_code; }
            const String &InitializationErrorMessage() const { return _initialization_error_message; }
            bool LauncherInputSmokePassed() const
            {
                return _launcher_input_smoke_passed && _launcher_enter_smoke_passed && _launcher_tab_smoke_passed;
            }
            bool LauncherTemplateCreateSmokePassed() const { return _launcher_template_create_smoke_passed; }
            bool LauncherTemplateCloseSmokePassed() const { return _launcher_template_close_smoke_passed; }
            bool LauncherWindowSmokePassed() const { return _launcher_window_smoke_passed; }
            bool LauncherHandoffSmokePassed() const { return _launcher_handoff_smoke_passed; }
            bool HasLauncherOpenRequest() const { return _launcher_open_request.has_value(); }
            const ProjectPreflightResult *LauncherOpenRequest() const
            {
                return _launcher_open_request ? &*_launcher_open_request : nullptr;
            }
            void StartProgressDemo();
            PluginManager *GetPluginManager() { return _plugin_manager.get(); }
        private:
            void OnEvent(Event &event) final;
            bool OnGetFocus(WindowFocusEvent &e) final;
            bool OnLostFocus(WindowLostFocusEvent &e) final;
            bool OnWindowMinimize(WindowMinimizeEvent &e) final;
            bool OnWindowResize(WindowResizeEvent &e) final;
            void LoadEditorConfig(ApplicationDesc &desc, bool from_launcher_handoff = false);
            void LoadEditorResource();
            void ConfigureResourceReloading();
            void WatchDirectory();
            void ShutdownLogService();
            void ShutdownEditorServices();
            void RefreshLauncherRecentProjects();
            void SelectLauncherRecentItem(i32 index, bool focus_item);
            void OpenLauncherRecentItem(i32 index);
            Vector2f LauncherRecentScrollOffset() const;
            Vector2f LauncherRecentTargetOffset() const;
            void HandleLauncherOpen(const WString &project_file);
            void CancelLauncherOpen();
            void TickLauncherHandoff();
            void SetLauncherControlsInteractive(bool enabled);
            void CaptureLauncherBaselineSnapshot();
            void DestroyLauncherUI();
            bool RunStageBindProject(bool from_launcher, const ProjectPreflightResult &request, ApplicationDesc &desc,
                                     String &out_error_code, String &out_error_message);
            bool RunStageMountAssets(const ProjectPreflightResult &request, String &out_error_code,
                                     String &out_error_message);
            bool RunStageRuntimeServices(bool from_launcher, const ApplicationInitContext &ctx, String &out_error_code,
                                         String &out_error_message);
            bool RunStageLoadScene(bool from_launcher, const ApplicationInitContext &ctx, String &out_error_code,
                                   String &out_error_message);
            bool RunStageEditorServices(bool from_launcher, const ApplicationInitContext &ctx,
                                        String &out_error_code, String &out_error_message);
            bool RunStageCommitWorkspace(bool from_launcher, const ApplicationDesc &desc,
                                         String &out_error_code, String &out_error_message);
            void RollbackProjectStages(bool restore_launcher_ui);
            void SaveAutomationSessionIfActive();
            void TickLauncherHandoffSmoke();
            void BrowseLauncherProjects();
            void BrowseLauncherProjectParent();
            void UpdateLauncherProjectPathPreview();
            void ShowLauncherCreatePage(bool show);
            void CreateLauncherProject();
            void CancelLauncherProjectCreation();
            void PollLauncherProjectCreation();
            bool HandleLauncherNavigationKey(u8 key_code);

        private:
            inline static WString s_editor_config_path;
            inline static WString s_editor_config_seed;
            inline static WString s_editor_root_path;
            EditorLayer *_p_editor_layer = nullptr;
            InputLayer *_p_input_layer = nullptr;
            SceneLayer *_p_scene_layer = nullptr;
            ApplicationDesc _desc;
            ApplicationDesc _handoff_desc;
            ApplicationInitContext _init_ctx;
            Camera *_p_scene_camera = nullptr;
            String _opened_scene_path;
            EditorConfig _editor_config;
            WString _startup_dock_layout_path;
            WString _previous_app_cache_path;
            Scope<FirstPersonCameraController> _camera_controller;
            FileWatchService _file_watch_service;
            Vector<std::filesystem::path> _watched_theme_paths;
            FileChangeDispatcher _file_change_dispatcher;
            ResourceReloadService _resource_reload_service;
            Scope<ViewCaptureService> _view_capture_service;
            Scope<GameplayRunSession> _gameplay_session;
            Scope<AutomationGameplayService> _gameplay_service;
            Scope<AgentDockService> _agent_dock_service;
            Scope<EditorAutomationService> _automation_service;
            Scope<EditorPluginAutomationHost> _plugin_automation_host;
            Scope<AutomationPipeServer> _pipe_server;
            AutomationPermissionSet _automation_host_policy;
            WString _startup_plugin_path;
            Scope<PluginManager> _plugin_manager;
            Delegate<>::Handle _plugin_tick_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _automation_tick_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _view_capture_tick_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _view_capture_render_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _gameplay_tick_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _agent_dock_tick_handle = Delegate<>::kInvalidHandle;
            bool _is_resource_reload_configured = false;
            bool _editor_registries_registered = false;
            bool _is_batch_mode = false;
            bool _workspace_committed = false;
            bool _launcher_theme_overridden = false;
            EEditorLauncherState _launcher_state = EEditorLauncherState::kBrowsing;
            EProjectLoadStage _launcher_load_stage = EProjectLoadStage::kNone;
            LauncherBaselineSnapshot _launcher_baseline;
            std::optional<ProjectHandoffFailure> _last_handoff_failure;
            bool _stage_project_opened = false;
            bool _stage_assets_mounted = false;
            bool _stage_runtime_services = false;
            bool _stage_imgui_attached = false;
            bool _stage_input_layer_pushed = false;
            bool _stage_editor_layer_pushed = false;
            bool _stage_ui_mode_switched = false;
            bool _stage_mt_switched = false;
            bool _committing_frame_rendered = false;
            bool _launcher_load_cancel_requested = false;
            u64 _launcher_open_request_id = 0u;
            std::thread _launcher_preflight_thread;
            std::atomic_bool _launcher_preflight_result_ready = false;
            std::mutex _launcher_preflight_mutex;
            u64 _launcher_preflight_result_request_id = 0u;
            std::optional<ProjectPreflightResult> _launcher_preflight_result;
            String _initialization_error_code;
            String _initialization_error_message;
            EditorProgressService _progress_service;
            Ref<GraphicsAnalyzerPreviewState> _graphics_analyzer_preview_state;
            Scope<EditorLogService> _log_service;
            Ref<UI::Widget> _launcher_widget;
            UI::VerticalBox *_launcher_root = nullptr;
            Scope<RecentProjectStore> _launcher_recent_store;
            Vector<RecentProjectEntry> _launcher_recent_entries;
            Vector<UI::Button *> _launcher_recent_item_buttons;
            Vector<UI::Button *> _launcher_recent_remove_buttons;
            Vector<WString> _launcher_recent_item_paths;
            i32 _launcher_selected_recent_index = -1;
            std::optional<ProjectPreflightResult> _launcher_open_request;
            UI::VerticalBox *_launcher_recent_content = nullptr;
            LauncherRecentList *_launcher_recent_list = nullptr;
            UI::InputBlock *_launcher_input = nullptr;
            UI::Button *_launcher_action = nullptr;
            UI::Button *_launcher_cancel_load_button = nullptr;
            UI::Button *_launcher_theme_button = nullptr;
            UI::Button *_launcher_browse_button = nullptr;
            UI::Button *_launcher_new_project_button = nullptr;
            UI::Button *_launcher_create_action = nullptr;
            UI::Button *_launcher_create_back_action = nullptr;
            UI::Button *_launcher_project_parent_browse = nullptr;
            UI::Text *_launcher_status = nullptr;
            UI::VerticalBox *_launcher_browser_page = nullptr;
            UI::VerticalBox *_launcher_create_page = nullptr;
            UI::Dropdown *_launcher_template_picker = nullptr;
            Vector<ProjectTemplateInfo> _launcher_templates;
            String _launcher_template_id = "empty";
            UI::InputBlock *_launcher_project_name_input = nullptr;
            UI::InputBlock *_launcher_project_parent_input = nullptr;
            UI::Text *_launcher_project_path_preview = nullptr;
            UI::Text *_launcher_create_status = nullptr;
            u32 _launcher_button_click_count = 0u;
            bool _launcher_input_smoke_passed = false;
            bool _launcher_enter_smoke_passed = false;
            bool _launcher_tab_smoke_passed = false;
            bool _launcher_request_smoke_passed = false;
            bool _launcher_window_smoke_passed = false;
            bool _launcher_handoff_smoke_passed = false;
            Scope<LauncherHandoffSmokeContext> _launcher_handoff_smoke;
            bool _launcher_template_create_smoke_passed = false;
            bool _launcher_template_close_smoke_passed = false;
            bool _launcher_template_close_smoke_mode = false;
            bool _launcher_template_close_smoke_observed_copy = false;
            WString _launcher_template_close_smoke_parent;
            std::filesystem::path _launcher_template_root;
            bool _launcher_minimize_seen = false;
            u32 _launcher_resize_event_count = 0u;
            Delegate<>::Handle _launcher_input_smoke_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _launcher_template_create_smoke_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _launcher_window_smoke_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _launcher_create_poll_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _launcher_handoff_poll_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _launcher_after_update_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _launcher_handoff_smoke_handle = Delegate<>::kInvalidHandle;
            std::thread _launcher_restore_thread;
            std::thread _launcher_create_thread;
            std::atomic_bool _launcher_create_cancel_requested = false;
            std::atomic_bool _launcher_create_result_ready = false;
            std::mutex _launcher_create_result_mutex;
            std::optional<ProjectCreationResult> _launcher_create_result;
            bool _launcher_create_in_progress = false;
            bool _launcher_create_result_processed = false;
            bool _launcher_create_last_succeeded = false;
            bool _launcher_template_create_result_checked = false;
            bool _launcher_template_create_capture_page_opened = false;
            u32 _launcher_create_request_count = 0u;
            Scope<ConsoleCommandRegistry> _console_registry;
            Scope<EditorTaskService> _task_service;
            JobGroup _progress_demo_jobs;
        };// namespace Editor
    }// namespace Editor
}// namespace Ailu
#endif// !EDITOR_APP__
