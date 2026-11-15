#pragma once
#ifndef __GAMEPLAY_RUN_SESSION_H__
#define __GAMEPLAY_RUN_SESSION_H__

#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Delegate.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Vector.hpp"
#include "Input/InputValue.h"
#include "Physics/2D/Physics2DTypes.h"

namespace Ailu
{
    namespace Render { class Camera; }
    class Physics2DWorld;

    enum class EGameplayRunState : u8
    {
        kIdle,
        kRunning,
        kPaused,
        kCompleted,
        kFailed,
        kCancelled,
    };

    struct GameplayRunConfig
    {
        String _run_id;
        String _scene_guid;
        u64 _seed = 0u;
        f32 _fixed_delta_time = 1.0f / 60.0f;
        u32 _max_steps = 36000u;
        u32 _steps_per_tick = 16u;
        String _render_policy = "normal";
        String _artifact_policy = "none";
    };

    struct GameplayRunStatus
    {
        String _run_id;
        EGameplayRunState _state = EGameplayRunState::kIdle;
        u64 _step_index = 0u;
        u64 _target_steps = 0u;
        String _scene_guid;
        u64 _scene_revision = 0u;
        f32 _fixed_delta_time = 1.0f / 60.0f;
        u64 _seed = 0u;
        String _error_code;
        String _error_message;
    };

    struct GameplayEntitySnapshot
    {
        String _guid;
        String _name;
        bool _enabled = true;
        Vector3f _local_position = Vector3f::kZero;
        Vector3f _local_scale = Vector3f::kOne;
        Quaternion _local_rotation = Quaternion::Identity();
        bool _has_rigidbody2d = false;
        Vector2f _linear_velocity = Vector2f::kZero;
        f32 _angular_velocity = 0.0f;
    };

    struct GameplayEvent
    {
        String _type;
        String _entity_guid;
        String _other_entity_guid;
        u64 _step = 0u;
        Vector3f _position = Vector3f::kZero;
        Vector2f _normal = Vector2f::kZero;
        String _payload;
    };

    struct GameplayRunSnapshot
    {
        GameplayRunStatus _status;
        u64 _state_hash = 0u;
        Vector<GameplayEntitySnapshot> _entities;
        Vector<GameplayEvent> _events;
        bool _events_truncated = false;
    };

    // Fixed-step gameplay session. It owns Play-mode activation, action-level
    // input injection, manual SceneMgr stepping and bounded state capture.
    // Owner-thread only; Start/Tick/Stop run on the editor main thread.
    class AILU_API GameplayRunSession final : public NonCopyable
    {
    public:
        struct InputCommand
        {
            String _action;
            InputValue _value;
            u64 _step = 1u;
            u32 _hold_steps = 1u;
        };

        GameplayRunSession() = default;
        ~GameplayRunSession();

        bool Start(const GameplayRunConfig &config, String &error);
        bool RequestSteps(u32 steps, String &error);
        bool Pause(String &error);
        bool Resume(String &error);
        bool Stop(bool cancel, String &error);
        bool QueueInput(const InputCommand &command, String &error);
        bool Snapshot(GameplayRunSnapshot &out, u32 max_entities, const Vector<String> &entity_guids,
                      u32 max_events, String &error) const;
        void Tick();

        [[nodiscard]] const GameplayRunStatus &Status() const { return _status; }
        [[nodiscard]] bool HasActiveRun() const
        {
            return _status._state == EGameplayRunState::kRunning || _status._state == EGameplayRunState::kPaused;
        }
        [[nodiscard]] u64 CurrentStep() const { return _status._step_index; }
        [[nodiscard]] const GameplayRunConfig &Config() const { return _config; }
        [[nodiscard]] const Vector<GameplayEvent> &Events() const { return _events; }
        void RecordEvent(String type, String entity_guid, String other_entity_guid, const Vector3f &position,
                         const Vector2f &normal = Vector2f::kZero, String payload = {});
        bool Fail(String code, String message);

    private:
        void ApplyInputsForStep(u64 step);
        void ResetRuntimeState(bool restore_application, bool cancel);
        void CaptureEntities(GameplayRunSnapshot &out, u32 max_entities,
                             const Vector<String> &entity_guids) const;
        static u64 HashSnapshot(const GameplayRunSnapshot &snapshot);
        static const char *StateToString(EGameplayRunState state);

        GameplayRunConfig _config;
        GameplayRunStatus _status;
        Vector<InputCommand> _input_commands;
        Vector<GameplayEvent> _events;
        Physics2DWorld *_physics_world = nullptr;
        Delegate<const PhysicsContact2D &>::Handle _contact_handle = Delegate<const PhysicsContact2D &>::kInvalidHandle;
        bool _application_state_saved = false;
        bool _automatic_input_was_enabled = true;
        bool _automatic_scene_was_enabled = true;
        bool _device_polling_was_enabled = true;
        bool _events_truncated = false;
        u64 _next_run_serial = 1u;
    };
}// namespace Ailu

#endif// !__GAMEPLAY_RUN_SESSION_H__
