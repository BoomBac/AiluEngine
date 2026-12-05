#pragma once
#ifndef __GAMEPLAY_RUN_SESSION_H__
#define __GAMEPLAY_RUN_SESSION_H__

#include "Animation/AnimationEvent.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Delegate.h"
#include "Framework/Core/String.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Vector.hpp"
#include "Input/InputValue.h"
#include "Physics/2D/Physics2DTypes.h"
#include "UI/WidgetObservation.h"
#include <memory>
#include <optional>
#include <unordered_map>

namespace Ailu
{
    namespace Render { class Camera; }
    namespace ECS
    {
        class System;
        class AnimationSystem;
    }// namespace ECS
    struct Physics3DEntityContact;
    namespace SceneManagement { class Scene; struct SceneLifetimeReference; }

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
        bool _observe_physics_events = false;
        bool _observe_animation_events = false;
        bool _observe_ui_events = false;
    };

    struct GameplayRunStatus
    {
        String _run_id;
        String _run_instance; // Opaque identity for this Start, independent of caller correlation id.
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

    struct GameplayPhysicsEventData
    {
        u32 _dimension = 0u;
        String _phase; // begin, stay or end; 2D retains its native begin/end semantics.
        u64 _world_epoch = 0u;
        bool _is_trigger = false;
        Vector3f _normal3 = Vector3f::kZero;
        // Internal full ECS identities only; never serialized as public entity/SDK indices.
        u64 _entity = 0u;
        u64 _other_entity = 0u;
    };

    struct GameplayPhysicsTraceStatus
    {
        bool _complete = false;
        u64 _world_epoch = 0u;
        String _reason;
    };

    struct GameplayAnimationEventData
    {
        // Internal generation identity; public event identity remains the persistent entity GUID.
        ECS::Entity _entity = ECS::kInvalidEntity;
        u32 _event_id = 0u;
        EAnimationEventKind _kind = EAnimationEventKind::kCosmetic;
        Guid _clip;
        String _state;
        f32 _key_seconds = 0.0f;
        f32 _sample_seconds = 0.0f;
        bool _provenance_available = false;
    };

    struct GameplayAnimationTraceStatus
    {
        bool _complete = false;
        String _reason;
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
        // Internal additive metadata; adapters serialize it only for explicit domain output requests.
        String _domain;
        u64 _sequence = 0u;
        std::optional<GameplayPhysicsEventData> _physics_event;
        std::optional<GameplayAnimationEventData> _animation_event;
        std::optional<UI::GameUIObservationEvent> _ui_event;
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
        [[nodiscard]] bool IsStepInProgress() const { return _step_in_progress; }
        [[nodiscard]] u64 CurrentStep() const { return _status._step_index; }
        [[nodiscard]] bool IsStepInProgress() const { return _step_in_progress; }
        [[nodiscard]] const GameplayRunConfig &Config() const { return _config; }
        [[nodiscard]] const Vector<GameplayEvent> &Events() const { return _events; }
        [[nodiscard]] bool EventsTruncated() const { return _events_truncated; }
        [[nodiscard]] bool IsUIObservationEnabled() const { return HasActiveRun() && _config._observe_ui_events; }
        [[nodiscard]] bool IsPhysicsObservationEnabled() const { return HasActiveRun() && _config._observe_physics_events; }
        [[nodiscard]] GameplayPhysicsTraceStatus ReadPhysicsTraceStatus(u32 dimension) const;
        [[nodiscard]] bool IsAnimationObservationEnabled() const { return HasActiveRun() && _config._observe_animation_events; }
        [[nodiscard]] GameplayAnimationTraceStatus ReadAnimationTraceStatus() const;
        [[nodiscard]] const SceneManagement::Scene *RuntimeScene() const;
        [[nodiscard]] std::weak_ptr<void> RunLifetime() const { return _callback_lifetime; }
        void RecordEvent(String type, String entity_guid, String other_entity_guid, const Vector3f &position,
                         const Vector2f &normal = Vector2f::kZero, String payload = {});
        bool Fail(String code, String message);

    private:
        void ApplyInputsForStep(u64 step);
        void AppendEvent(GameplayEvent event);
        void DetachRunEvents();
        void AttachAnimationEvents();
        void RecordAnimationEvents(std::span<const AnimationEventMessage> events);
        void AttachPhysicsObservation();
        void RefreshPhysicsObservation();
        std::shared_ptr<ECS::System> PhysicsOwner(u32 dimension) const;
        bool ResolvePhysicsGuid(u64 entity, String &guid);
        void RecordPhysics2D(const PhysicsContact2D &contact);
        void RecordPhysics3D(const Physics3DEntityContact &contact);
        void ResetRuntimeState(bool restore_application, bool cancel);
        void CaptureEntities(GameplayRunSnapshot &out, u32 max_entities,
                             const Vector<String> &entity_guids) const;
        static u64 HashSnapshot(const GameplayRunSnapshot &snapshot);
        static const char *StateToString(EGameplayRunState state);

        GameplayRunConfig _config;
        GameplayRunStatus _status;
        Vector<InputCommand> _input_commands;
        Vector<GameplayEvent> _events;
        SceneManagement::Scene *_runtime_scene = nullptr;
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
        u64 _runtime_scene_id = 0u;
        std::shared_ptr<u8> _callback_lifetime;
        Delegate<const PhysicsContact2D &>::EventView _contact_events;
        Delegate<const UI::GameUIObservationEvent &>::EventView _ui_events;
        Delegate<const UI::GameUIObservationEvent &>::Handle _ui_event_handle = Delegate<const UI::GameUIObservationEvent &>::kInvalidHandle;
        std::weak_ptr<ECS::System> _physics_2d_owner;
        std::weak_ptr<ECS::System> _physics_3d_owner;
        u64 _physics_2d_epoch = 0u;
        u64 _physics_2d_loss_baseline = 0u;
        u64 _physics_3d_epoch = 0u;
        u64 _physics_observer_token = 0u;
        String _physics_2d_incomplete;
        String _physics_3d_incomplete;
        std::unordered_map<u64, String> _physics_entity_guids;
        bool _physics_identity_cache_exhausted = false;
        bool _step_in_progress = false;
        Delegate<const PhysicsContact2D &>::Handle _contact_handle = Delegate<const PhysicsContact2D &>::kInvalidHandle;
        std::weak_ptr<ECS::AnimationSystem> _animation_system;
        Delegate<std::span<const AnimationEventMessage>>::EventView _animation_events;
        Delegate<std::span<const AnimationEventMessage>>::Handle _animation_handle = Delegate<std::span<const AnimationEventMessage>>::kInvalidHandle;
        String _animation_trace_reason;
        u64 _animation_last_completed_step = 0u;
        bool _animation_step_in_progress = false;
        bool _application_state_saved = false;
        bool _automatic_input_was_enabled = true;
        bool _automatic_scene_was_enabled = true;
        bool _device_polling_was_enabled = true;
        bool _events_truncated = false;
        bool _step_in_progress = false;
        u64 _next_run_serial = 1u;
        u64 _next_event_sequence = 1u;
    };
}// namespace Ailu

#endif// !__GAMEPLAY_RUN_SESSION_H__
