#pragma once
#ifndef __E2E_GAME_ACCEPTANCE_H__
#define __E2E_GAME_ACCEPTANCE_H__

#include "Automation/AutomationTypes.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Math/Transform.h"

#include <chrono>
#include <filesystem>
#include <future>
#include <optional>

namespace Ailu
{
    namespace Editor
    {
        class EditorApp;

        // Immutable M6 fixture: a fixed prompt plus the generated recipe,
        // replay inputs, objective expectations and the injected defect.
        struct M6Fixture
        {
            std::filesystem::path _directory;
            String _prompt;
            AutomationValue _recipe;
            AutomationValue _replay;
            AutomationValue _acceptance;
            AutomationValue _defect;
            AutomationValue _project_assets;
            String _prompt_hash;
            String _recipe_hash;
            String _replay_hash;
            String _acceptance_hash;
            String _defect_hash;
            String _project_assets_hash;
            String _script_hash;

            bool Load(const std::filesystem::path &directory, String &error);
        };

        // Drives the public Automation/MCP surface only:
        //   game.recipe.* / asset.* / scene.inspect_entity / scene.save /
        //   editor.apply_transaction / gameplay.* / render.capture_view*
        // It never synthesizes game content in C++; the recipe and replay come
        // from the fixture so the same data can also be driven by an external
        // MCP agent (see Test/RunE2EGameMcpSmoke.ps1).
        class E2EGameAcceptance final : public NonCopyable
        {
        public:
            enum class EMode
            {
                kAuthoring,
                kDefectRepair,
                kReload,
            };

            E2EGameAcceptance(EditorApp &app, EMode mode, M6Fixture fixture);
            ~E2EGameAcceptance();

            void Start();
            void Tick();
            void Cleanup();
            bool IsFinished() const { return _phase == EPhase::kFinished; }
            bool Passed() const { return _passed; }
            const String &ErrorCode() const { return _error_code; }
            const String &ErrorMessage() const { return _error_message; }
            const String &Actual() const { return _actual; }
            AutomationValue BuildReport() const;
            void WriteArtifacts(const std::filesystem::path &directory) const;

        private:
            enum class EPhase
            {
                kBegin,
                kAwaitProjectAsset,
                kAwaitPreview,
                kAwaitApply,
                kAwaitSave,
                kAwaitInspectBefore,
                kAwaitInject,
                kAwaitInspectInjected,
                kAwaitRepairTransaction,
                kAwaitInspectRepair,
                kAwaitDiagnoseAssert,
                kAwaitRepairSave,
                kRun,
                kFinished,
            };

            enum class ERunPurpose
            {
                kAcceptance,
                kDefect,
                kRepair,
                kReload,
            };

            enum class EReplayStage
            {
                kIdle,
                kAwaitStart,
                kQueueInputs,
                kStep,
                kAwaitStep,
                kSnapshot,
                kCaptureRequest,
                kCaptureStatus,
                kCaptureRead,
                kAssert,
                kStop,
            };

            struct TrackedNames
            {
                String _player;
                String _enemy;
                String _camera;
                String _score_bar;
                String _projectile;
                String _shot_event;
                String _kill_event;
                String _score_event;
                String _game_over_event;
                String _player_id;
                String _enemy_id;
                String _score_bar_id;
                String _camera_id;
                String _script_asset_id;
                String _sprite_asset_id;
            };

            struct CheckpointExpectation
            {
                u64 _step = 0u;
                String _capture;
                f64 _player_x = 0.0;
                f64 _player_tolerance = 0.0;
                u32 _shots = 0u;
                u32 _kills = 0u;
                u32 _score = 0u;
                f64 _bar_scale = 0.0;
                f64 _bar_tolerance = 0.0;
                bool _has_player = false;
                bool _has_shots = false;
                bool _has_kills = false;
                bool _has_score = false;
                bool _has_bar = false;
            };

            struct FinalExpectation
            {
                u64 _step = 0u;
                u32 _shots = 0u;
                u32 _kills = 0u;
                u32 _score = 0u;
                bool _game_over = false;
                bool _has_game_over = false;
                f64 _bar_scale = 0.0;
                f64 _bar_tolerance = 0.0;
                bool _has_bar = false;
                u32 _projectiles = 0u;
                bool _has_projectiles = false;
                u32 _max_log_errors = 0u;
            };

            struct RunMetrics
            {
                bool _valid = false;
                u64 _step = 0u;
                f64 _player_x = 0.0;
                f64 _bar_scale = 0.0;
                u32 _shots = 0u;
                u32 _kills = 0u;
                u32 _score = 0u;
                u32 _game_over = 0u;
                u32 _projectiles = 0u;
                String _state_hash;
            };

            struct CaptureEvidence
            {
                String _label;
                String _run_id;
                u64 _step = 0u;
                u64 _capture_id = 0u;
                String _path;
                String _camera_name;
                Vector3f _camera_position = Vector3f::kZero;
                Vector3f _camera_forward = Vector3f::kForward;
                bool _camera_orthographic = false;
                f32 _camera_size = 0.0f;
                f32 _camera_near = 0.0f;
                f32 _camera_far = 0.0f;
                u32 _width = 0u;
                u32 _height = 0u;
                u64 _frame_index = 0u;
                u64 _bytes = 0u;
                bool _image_ok = false;
            };

            struct CheckpointResult
            {
                CheckpointExpectation _expectation;
                RunMetrics _metrics;
                AutomationValue _snapshot;
                Vector<String> _failures;
            };

            void Submit(StringView method, AutomationObject arguments, AutomationPermissionSet policy);
            bool PollPending(AutomationResult &out);
            void HandlePhaseResult(AutomationResult result);
            void HandleReplayResult(AutomationResult result);
            void Fail(String code, String message);
            void Succeed(String message);
            void SubmitRunStart();
            void SubmitNextProjectAsset();
            bool CopyFixtureTexture(StringView source_uri, String &error);
            void SubmitTransaction(const String &entity_guid, StringView component_type, StringView property_path,
                                   const String &value, String &error);
            void SubmitInspect(const String &entity_guid);

            bool ResolveMappedEntity(const AutomationObject &data, StringView id, String &guid, String &action) const;
            bool ResolveMappedAsset(const AutomationObject &data, StringView id, String &guid, String &action) const;
            bool VerifyBuiltScene(bool require_asset_refs, String &error);
            bool VerifyPersistedScene(String &error);
            bool VerifyFixtureUnchanged(String &error) const;
            bool ReadColliderPreset(const AutomationResult &inspect, String &preset, String &error) const;
            bool EvaluateCheckpoint(const CheckpointExpectation &expectation, const RunMetrics &metrics,
                                    Vector<String> &failures) const;
            bool EvaluateFinal(const FinalExpectation &expectation, const RunMetrics &metrics,
                               Vector<String> &failures) const;
            bool CheckpointHasCapture(u64 step, String &label) const;
            void StartRun(ERunPurpose purpose);
            void TickReplay();
            void CompleteReplay();
            void RecordCheckpoint(u64 step);
            void RequestCapture(StringView label);
            void TickCapture();
            void RecordMetricsFromSnapshot(const AutomationValue &snapshot);
            void BuildNativeAssertions(AutomationArray &assertions) const;
            void RecordTiming(StringView name, std::chrono::milliseconds duration);
            AutomationValue MetricsValue(const RunMetrics &metrics) const;
            AutomationValue MakeCheckpointReport(const CheckpointResult &result) const;
            static const char *PurposeName(ERunPurpose purpose);

            EditorApp &_app;
            EMode _mode;
            M6Fixture _fixture;
            TrackedNames _tracked;
            Vector<CheckpointExpectation> _checkpoints;
            FinalExpectation _final;
            FinalExpectation _defect_expectation;
            HashMap<String, String> _entity_guids;
            HashMap<String, String> _asset_guids;

            EPhase _phase = EPhase::kBegin;
            std::optional<std::future<AutomationResult>> _pending;
            u64 _request_id = 1u;
            size_t _next_project_asset = 0u;

            ERunPurpose _purpose = ERunPurpose::kAcceptance;
            EReplayStage _replay_stage = EReplayStage::kIdle;
            u32 _run_serial = 0u;
            u64 _current_step = 0u;
            u64 _target_step = 0u;
            bool _defect_run_expects_failure = false;
            size_t _next_action = 0u;
            size_t _next_checkpoint = 0u;
            u64 _capture_id = 0u;
            String _capture_label;
            u64 _capture_step = 0u;
            bool _replay_gate_passed = true;
            bool _native_assert_passed = false;
            bool _native_assert_recorded = false;
            bool _stop_clean = false;
            String _run_id;
            u64 _scene_revision_before_run = 0u;
            u64 _scene_revision_before_defect = 0u;
            u64 _scene_revision_after_inject = 0u;
            String _inspect_preset_before;
            String _inspect_preset_injected;
            String _inspect_preset_after_repair;
            String _diagnosis;
            String _defect_native_failures;
            bool _defect_failure_observed = false;
            bool _repaired = false;
            bool _completed = false;
            bool _run_active = false;
            bool _fixture_integrity_ok = false;
            RunMetrics _current_metrics;
            RunMetrics _final_metrics;
            RunMetrics _defect_metrics;
            String _capture_path;

            Vector<CheckpointResult> _checkpoint_results;
            Vector<CheckpointResult> _defect_checkpoint_results;
            Vector<CaptureEvidence> _captures;
            AutomationValue _native_assert_result;
            AutomationValue _defect_native_assert_result;
            AutomationArray _build_result;
            AutomationObject _timings;
            String _error_code;
            String _error_message;
            String _actual;
            bool _passed = false;
            std::chrono::steady_clock::time_point _test_started;
            std::chrono::steady_clock::time_point _stage_started;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__E2E_GAME_ACCEPTANCE_H__
