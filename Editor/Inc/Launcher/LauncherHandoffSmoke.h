#pragma once
#ifndef __LAUNCHER_HANDOFF_SMOKE_H__
#define __LAUNCHER_HANDOFF_SMOKE_H__

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include <cstdint>
#include <filesystem>
#include <optional>

namespace Ailu::Editor
{
    class EditorApp;

    struct LauncherHandoffRuntimeSnapshot
    {
        bool _captured = false;
        u32 _pid = 0u;
        uintptr_t _gfx_context_ptr = 0u;
        uintptr_t _ui_manager_ptr = 0u;
        uintptr_t _resource_mgr_ptr = 0u;
        u64 _asset_count = 0u;
        bool _has_mounted_project = false;
        bool _has_opened_project = false;
        String _opened_project_file;
        String _active_scene_path;
        size_t _layer_count = 0u;
        uintptr_t _camera_scene_ptr = 0u;
        uintptr_t _camera_current_ptr = 0u;
        uintptr_t _pipeline_ptr = 0u;
        uintptr_t _plugin_manager_ptr = 0u;
        uintptr_t _editor_layer_ptr = 0u;
        bool _multi_thread_render = false;
        u32 _client_width = 0u;
        u32 _client_height = 0u;
        u32 _launcher_state = 0u;
        u32 _launcher_load_stage = 0u;
        bool _workspace_committed = false;
        bool _ui_only_mode = false;
        String _last_failure_stage;
        String _last_failure_code;
        String _last_failure_message;
        String _status_text;
        size_t _recent_count = 0u;
        String _top_recent_project;
        bool _launcher_widget_alive = false;
    };

    struct LauncherHandoffSmokeSpec
    {
        String _scenario;
        WString _open_project;
        WString _retry_project;
        WString _create_parent;
        String _create_name;
        String _inject_failure_stage;
        String _expected_failure_stage;
        String _expected_failure_code;
        String _cancel_at_stage;
        String _close_at_stage;
        bool _click_spam = false;
        bool _capture_scene_view = false;
        std::filesystem::path _capture_dir;
        std::filesystem::path _result_json;
    };

    struct LauncherHandoffSmokeContext
    {
        ~LauncherHandoffSmokeContext();

        void Tick(EditorApp &app);

    private:
        enum class EPhase : u8
        {
            kInit,
            kCreateProjectWait,
            kOpenInitial,
            kWaitInitialOutcome,
            kOpenRetry,
            kWaitRetryOutcome,
            kWaitWorkspaceWarmup,
            kWaitCapture,
            kFinished,
        };

        bool LoadSpec(const WString &spec_path);
        void CaptureSnapshot(EditorApp &app, LauncherHandoffRuntimeSnapshot &out_snapshot) const;
        void WriteReport(EditorApp *app, bool final_write) const;
        bool ValidateSnapshots(const EditorApp &app) const;

        bool _spec_loaded = false;
        bool _spec_valid = false;
        bool _passed = false;
        bool _close_triggered = false;
        bool _cancel_triggered = false;
        bool _click_spam_verified = true;
        bool _create_triggered = false;
        u32 _workspace_warmup_frames = 0u;
        u64 _capture_id = 0u;
        u32 _capture_wait_frames = 0u;
        std::filesystem::path _captured_png_path;
        EPhase _phase = EPhase::kInit;
        LauncherHandoffSmokeSpec _spec;
        LauncherHandoffRuntimeSnapshot _initial_snapshot;
        LauncherHandoffRuntimeSnapshot _rollback_snapshot;
        LauncherHandoffRuntimeSnapshot _commit_snapshot;
        LauncherHandoffRuntimeSnapshot _close_pre_snapshot;
        String _error_detail;
    };
}// namespace Ailu::Editor

#endif// !__LAUNCHER_HANDOFF_SMOKE_H__
