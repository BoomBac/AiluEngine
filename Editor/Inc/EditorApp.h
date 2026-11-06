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
#include <filesystem>
#include "generated/EditorApp.gen.h"

namespace Ailu
{
    class PluginManager;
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
        class FirstPersonCameraController;
        class EditorAutomationService;
        class AutomationPipeServer;
        class EditorApp : public Ailu::Application
        {
            DECLARE_DELEGATE(on_file_changed, const std::filesystem::path &);

        public:
            static EditorApp *GetEditor() { return static_cast<EditorApp *>(&Application::Get()); }
            //return  AiluEngine/Editor/EditorConfig.json
            static const WString &GetEditorConfigPath() { return s_editor_config_path; }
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
            FirstPersonCameraController &GetSceneCameraController() { return *_camera_controller; }
            Camera *GetSceneCamera() { return _p_scene_camera; }
            EditorAutomationService *GetAutomationService() { return _automation_service.get(); }
            EditorProgressService &GetProgressService() { return _progress_service; }
            EditorLogService *GetLogService() { return _log_service.get(); }
            ConsoleCommandRegistry *GetConsoleCommandRegistry() { return _console_registry.get(); }
            EditorTaskService *GetTaskService() { return _task_service.get(); }
            EditorConfig &GetEditorConfig() { return _editor_config; }
            const EditorConfig &GetEditorConfig() const { return _editor_config; }
            void SaveEditorConfig();
            void WatchEditorThemeFiles();
            bool IsBatchMode() const { return _is_batch_mode; }
            const String &InitializationErrorCode() const { return _initialization_error_code; }
            const String &InitializationErrorMessage() const { return _initialization_error_message; }
            void StartProgressDemo();
            PluginManager *GetPluginManager() { return _plugin_manager.get(); }
        private:
            bool OnGetFocus(WindowFocusEvent &e) final;
            bool OnLostFocus(WindowLostFocusEvent &e) final;
            void LoadEditorConfig(ApplicationDesc &desc);
            void LoadEditorResource();
            void ConfigureResourceReloading();
            void WatchDirectory();
            void ShutdownLogService();

        private:
            inline static WString s_editor_config_path;
            inline static WString s_editor_root_path;
            EditorLayer *_p_editor_layer;
            InputLayer *_p_input_layer;
            SceneLayer *_p_scene_layer;
            ApplicationDesc _desc;
            Camera *_p_scene_camera;
            String _opened_scene_path;
            EditorConfig _editor_config;
            WString _startup_dock_layout_path;
            Scope<FirstPersonCameraController> _camera_controller;
            FileWatchService _file_watch_service;
            Vector<std::filesystem::path> _watched_theme_paths;
            FileChangeDispatcher _file_change_dispatcher;
            ResourceReloadService _resource_reload_service;
            Scope<EditorAutomationService> _automation_service;
            Scope<AutomationPipeServer> _pipe_server;
            Scope<PluginManager> _plugin_manager;
            Delegate<>::Handle _plugin_tick_handle = Delegate<>::kInvalidHandle;
            Delegate<>::Handle _automation_tick_handle = Delegate<>::kInvalidHandle;
            bool _is_resource_reload_configured = false;
            bool _is_batch_mode = false;
            String _initialization_error_code;
            String _initialization_error_message;
            EditorProgressService _progress_service;
            Scope<EditorLogService> _log_service;
            Scope<ConsoleCommandRegistry> _console_registry;
            Scope<EditorTaskService> _task_service;
            JobGroup _progress_demo_jobs;
        };// namespace Editor
    }// namespace Editor
}// namespace Ailu
#endif// !EDITOR_APP__
