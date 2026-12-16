#pragma once

#include "Animation/AnimationControllerAsset.h"
#include "Animation/AnimationEvaluation.h"
#include "Scene/EntityTypes.h"

namespace Ailu
{
    // Owner-thread value copies. No borrowed controller, pose, ECS or asset pointers escape.
    struct AnimationConditionObservation
    {
        u16 _parameter = kInvalidAnimationParameter;
        String _name;
        bool _matched = false;
    };

    struct AnimationTransitionObservation
    {
        u16 _transition = kInvalidAnimationState;
        u16 _from = kInvalidAnimationState;
        u16 _to = kInvalidAnimationState;
        String _reason;
        String _from_name;
        String _to_name;
        bool _any_state = false;
        bool _selected = false;
        Vector<AnimationConditionObservation> _conditions;
    };

    struct AnimationControllerObservation
    {
        Vector<AnimationTransitionObservation> _transitions;
        bool _truncated = false;
        u32 _condition_count = 0u;
        bool _later_candidates_not_evaluated = false;
        String _reason;
    };

    struct AnimationParameterSnapshot
    {
        String _name;
        EAnimationParameterType _type = EAnimationParameterType::kFloat;
        f32 _float_value = 0.0f;
        i32 _int_value = 0;
        bool _bool_value = false;
    };

    struct AnimationMotionSnapshot
    {
        AnimationSample _sample;
        u64 _evaluated_asset_revision = 0u;
        u64 _current_asset_revision = 0u;
        Guid _skeleton = Guid::EmptyGuid();
        f32 _duration_seconds = 0.0f;
        f32 _sample_seconds = 0.0f;
        f32 _normalized_unwrapped = 0.0f;
        f32 _phase = 0.0f;
        bool _resolved = false;
        bool _sprite_track = false;
    };

    struct AnimationBindingSnapshot
    {
        Guid _skeleton = Guid::EmptyGuid();
        u32 _joint_count = 0u;
        u32 _consumer_count = 0u;
        u32 _unbound_tracks = 0u;
    };

    struct AnimationRuntimeSnapshot
    {
        ECS::Entity _entity = ECS::kInvalidEntity;
        bool _available = false;
        String _reason;
        bool _direct_clip = false;
        Guid _source = Guid::EmptyGuid();
        u64 _bound_asset_revision = 0u;
        u64 _current_asset_revision = 0u;
        bool _stale_asset = false;
        bool _truncated = false;
        String _current_state;
        String _next_state;
        f32 _state_seconds = 0.0f;
        f32 _next_state_seconds = 0.0f;
        f32 _motion_duration_seconds = 0.0f;
        f32 _normalized_unwrapped = 0.0f;
        f32 _exit_normalized = 0.0f;
        f32 _phase = 0.0f;
        bool _loop = false;
        bool _in_transition = false;
        f32 _transition_elapsed_seconds = 0.0f;
        f32 _transition_duration_seconds = 0.0f;
        f32 _transition_progress = 0.0f;
        f32 _speed = 0.0f;
        u32 _pending_commands = 0u;
        Vector<AnimationParameterSnapshot> _parameters;
        Vector<AnimationMotionSnapshot> _motions;
        Vector<AnimationBindingSnapshot> _bindings;
        Guid _sprite = Guid::EmptyGuid();
        bool _sprite_bound = false;
        bool _binding_valid = false;
        RootMotionDelta _root_motion;
        ERootMotionMode _root_motion_mode = ERootMotionMode::kDisabled;
        bool _root_motion_consumed = false;
        bool _root_motion_applied = false;
        bool _root_motion_evaluated = false;
        bool _observation_available = false;
        AnimationControllerObservation _observation;
        Vector<String> _diagnostics;
    };
}
