#pragma once
#ifndef __AUTOMATION_BATCH_RUNNER_H__
#define __AUTOMATION_BATCH_RUNNER_H__

#include "Automation/AutomationService.h"
#include "Automation/E2EGameAcceptance.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Render/ImageCapture/ImageCaptureTypes.h"

#include <chrono>
#include <filesystem>
#include <future>
#include <optional>

namespace Ailu
{
    namespace Render { class RenderTexture; class Shader; class Material; class Mesh; }
    namespace Editor
    {
        class EditorApp;
        class E2EGameAcceptance;
        class EditorPickingAcceptance;
        class AssetPreviewViewport3D;

        struct AutomationBatchOptions
        {
            bool _list_tests = false;
            String _test_filter;
            String _graphics_mode = "hidden-compat";
            WString _report_path;
            WString _run_id;
            u32 _timeout_seconds = 60u;
        };

        class AutomationBatchRunner final
        {
        public:
            AutomationBatchRunner(EditorApp &app, AutomationBatchOptions options);

            void Tick();
            bool IsFinished() const { return _is_finished; }
            int ExitCode() const { return _exit_code; }

        public:
            enum class ETestKind
            {
                kPing,
                kListMethods,
                kProjectOpen,
                kM0PermissionDeniedDestructive,
                kM0TransactionRollback,
                kM0TransactionUndoRedo,
                kM1PluginAutomation,
                kM2Observe,
                kM2ViewCaptureGame,
                kM2ViewCaptureScene,
                kM2ViewCaptureCamera,
                kM2CaptureCancel,
                kM2Contract,
                kM3GameplayDeterminism,
                kM3GameplayControl,
                kM3GameplayAssertions,
                kM3GameplayCancel,
                kM3GameplayLongRun,
                kM4ContentAuthoring,
                kM4Diagnostics,
                kM4Rollback,
                kM4Reload,
                kM5AgentLifecycle,
                kM5AgentApproval,
                kM5Isolation,
                kM6EndToEnd,
                kM6DefectRepair,
                kM6Reload,
                kCpuCapabilities,
                kCpuAssetDatabase,
                kCpuSceneDocuments,
                kCpuGpuAccessRejected,
                kMemoryAutomationTelemetry,
                kOffscreenFrameSingle,
                kOffscreenFrameBoundary,
                kOffscreenFrameStress,
                kOffscreenCapture,
                kOffscreenCapturePending,
                kOffscreenResize,
                kOffscreenGraphCapture,
                kOffscreenGraphFinalCapture,
                kPsoPreviewCapture,
                kPsoRecipeBudget,
                kPickingSceneSwitch,
                kDeliberateFailure,
                kDeliberateTimeout,
            };

            struct TestDesc
            {
                String _name;
                String _category;
                String _required_graphics;
                ETestKind _kind;
                u32 _timeout_seconds = 5u;
            };

            struct TestResult
            {
                String _name;
                String _status;
                u64 _duration_ms = 0u;
                String _error_code;
                String _error_message;
                String _expected;
                String _actual;
            };

        private:

            void Prepare();
            void StartCurrentTest();
            void FinishCurrentTest(TestResult result);
            void Complete(String status, String error_code = {}, String error_message = {});
            bool WriteReport(const String &status, const String &error_code, const String &error_message);
            bool WriteAuxiliaryFiles(const std::filesystem::path &run_directory);
            AutomationRequest MakeRequest(const char *method) const;
            void SubmitAutomation(const char *method, AutomationPermissionSet policy, AutomationObject arguments = {});
            void StartM6(ETestKind kind);
            void TickM6(const TestDesc &test);
            void FinishM6(const TestDesc &test);
            std::filesystem::path ResolveM6FixtureDirectory() const;
            static bool ValidateSceneCapturePng(const std::filesystem::path &path, String &error);
            static bool Matches(StringView value, StringView pattern);
            static Vector<TestDesc> BuildTests();

        private:
            EditorApp &_app;
            AutomationBatchOptions _options;
            WString _m1_plugin_path;
            WString _m5_plugin_path;
            Vector<TestDesc> _selected_tests;
            Vector<TestResult> _results;
            std::optional<std::future<AutomationResult>> _pending_request;
            std::chrono::steady_clock::time_point _run_started;
            std::chrono::steady_clock::time_point _test_started;
            size_t _current_index = 0u;
            u64 _request_id = 1u;
        Render::ImageCaptureSessionId _capture_session = 0u;
            std::filesystem::path _capture_output_path;
            Ref<Render::RenderTexture> _pso_preview_target;
            Ref<Render::Shader> _pso_reload_shader;
            Ref<Render::Material> _pso_reload_material;
            Ref<AssetPreviewViewport3D> _asset_preview_viewport;
            Ref<Render::Mesh> _preview_mesh;
            Ref<EditorPickingAcceptance> _picking_acceptance;
            u8 _pso_reload_stage = 0;
            u64 _pso_recipe_processed = 0u;
            u64 _graph_capture_session = 0u;
            WString _graph_capture_output_directory;
            u64 _graph_mode_ready_frame = 0u;
            size_t _offscreen_resize_stage = 0u;
            u64 _offscreen_resize_wait_frame = 0u;
            u32 _m0_stage = 0u;
            u64 _m0_expected_revision = 0u;
            String _m0_entity_guid;
            String _m0_original_name;
            u32 _m1_stage = 0u;
            u64 _m1_revision_before = 0u;
            u32 _m2_stage = 0u;
            u64 _m2_capture_id = 0u;
            u64 _m2_scene_revision = 0u;
            String _m2_view_kind;
            String _m2_camera_guid;
            String _m2_run_id;
            u32 _m3_stage = 0u;
            u32 _m3_run_index = 0u;
            u64 _m3_source_revision = 0u;
            u64 _m3_paused_step = 0u;
            String _m3_probe_guid;
            String _m3_run_id;
            Vector<u64> _m3_hashes;
            Vector<f32> _m3_positions;
            u32 _m4_stage = 0u;
            u32 _m4_entity_count = 0u;
            u64 _m4_source_revision = 0u;
            u64 _m4_snapshot_hash = 0u;
            f32 _m4_player_x = 0.0f;
            String _m4_player_guid;
            String _m4_camera_guid;
            String _m4_script_guid;
            String _m4_sprite_guid;
            String _m4_run_id;
            u32 _m5_stage = 0u;
            String _m5_session_id;
            String _m5_target_guid;
            String _m5_target_name;
            String _m5_throwaway_guid;
            u64 _m5_registry_revision = 0u;
            u64 _m5_target_revision = 0u;
            Scope<E2EGameAcceptance> _m6_run;
            Vector<AutomationValue> _m6_reports;
            bool _capture_saw_pending = false;
            bool _has_unsupported_capability = false;
            bool _is_prepared = false;
            bool _current_started = false;
            bool _is_finished = false;
            int _exit_code = 3;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_BATCH_RUNNER_H__
