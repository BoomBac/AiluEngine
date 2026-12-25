#include "Animation/AnimationController.h"
#include "Animation/BlendSpace.h"

#include <algorithm>

namespace Ailu
{
    void AnimationController::BindBlendSpace(const Guid &asset_id, const BlendSpaceAsset *blend_space)
    {
        if (asset_id.IsEmpty() || blend_space == nullptr)
            return;
        _blend_spaces[asset_id] = blend_space;
    }

    void AnimationController::Update(AnimationInstance &instance, f32 delta_time) const
    {
        Update(instance, delta_time, nullptr);
    }

    void AnimationController::Update(AnimationInstance &instance, f32 delta_time, AnimationControllerObservation *observation) const
    {
        if (observation != nullptr)
            *observation = {};
        if (_asset == nullptr || !_asset->States().size() || !instance._initialized)
        {
            if (observation != nullptr)
                observation->_reason = "not_initialized";
            return;
        }

        if (instance._current_state == kInvalidAnimationState)
            instance._current_state = _asset->EntryState();
        if (instance._current_state >= _asset->States().size())
            return;

        const f32 dt = std::max(delta_time, 0.0f);
        instance._state_time += dt;
        const auto &active_state = _asset->States()[instance._current_state];
        if (instance._current_motion_duration > 0.0f)
        {
            instance._current_blend_phase += (dt * active_state._speed * instance._speed) / instance._current_motion_duration;
        }
        if (instance._in_transition)
        {
            if (observation != nullptr)
                observation->_reason = "transition_in_progress";
            instance._next_state_time += dt;
            if (instance._next_state < _asset->States().size() && instance._next_motion_duration > 0.0f)
            {
                const auto &target_state = _asset->States()[instance._next_state];
                instance._next_blend_phase += (dt * target_state._speed * instance._speed) / instance._next_motion_duration;
            }
            instance._transition_time += dt;
            if (instance._transition_time >= instance._transition_duration)
            {
                instance._current_state = instance._next_state;
                instance._state_time = instance._next_state_time;
                instance._current_blend_phase = instance._next_blend_phase;
                instance._next_state = kInvalidAnimationState;
                instance._next_state_time = 0.0f;
                instance._next_blend_phase = 0.0f;
                instance._transition_time = 0.0f;
                instance._transition_duration = 0.0f;
                instance._current_motion_duration = instance._next_motion_duration;
                instance._next_motion_duration = 0.0f;
                instance._in_transition = false;
            }
            return;
        }

        const auto &state = _asset->States()[instance._current_state];
        for (u16 transition_index : _asset->AnyStateTransitions())
        {
            if (TryStartTransition(instance, transition_index, observation))
                return;
        }
        for (u16 transition_index : state._transitions)
        {
            if (TryStartTransition(instance, transition_index, observation))
                return;
        }
    }

    AnimationEvaluation AnimationController::Evaluate(const AnimationInstance &instance) const
    {
        AnimationEvaluation evaluation;
        if (_asset == nullptr || !instance._initialized || instance._current_state >= _asset->States().size())
            return evaluation;

        const f32 current_previous_time = instance._previous_state == instance._current_state ?
                                               instance._previous_state_time :
                                               (instance._previous_next_state == instance._current_state ?
                                                    instance._previous_next_state_time : 0.0f);
        const f32 current_previous_phase = instance._previous_state == instance._current_state ?
                                               instance._previous_blend_phase :
                                               (instance._previous_next_state == instance._current_state ?
                                                    instance._previous_next_blend_phase : 0.0f);
        AddStateSample(instance, instance._current_state, instance._in_transition ?
                       1.0f - std::clamp(instance._transition_time / instance._transition_duration, 0.0f, 1.0f) : 1.0f,
                       instance._state_time, current_previous_time, instance._current_blend_phase, current_previous_phase,
                       instance._current_motion_duration, evaluation);
        if (instance._in_transition && instance._next_state != kInvalidAnimationState)
        {
            const f32 weight = std::clamp(instance._transition_time / instance._transition_duration, 0.0f, 1.0f);
            const f32 next_previous_time = instance._previous_next_state == instance._next_state ?
                                               instance._previous_next_state_time : 0.0f;
            const f32 next_previous_phase = instance._previous_next_state == instance._next_state ?
                                               instance._previous_next_blend_phase : 0.0f;
            AddStateSample(instance, instance._next_state, weight, instance._next_state_time,
                           next_previous_time, instance._next_blend_phase, next_previous_phase,
                           instance._next_motion_duration, evaluation);
        }
        return evaluation;
    }

    bool AnimationController::CheckTransition(const AnimationInstance &instance, const AnimationTransition &transition,
                                               AnimationTransitionObservation *observation, u32 *condition_budget) const
    {
        const auto reject = [&](const char *reason)
        {
            if (observation != nullptr)
                observation->_reason = reason;
            return false;
        };
        if (transition._from_state != kInvalidAnimationState && transition._from_state != instance._current_state)
            return reject("source_state_mismatch");
        if (transition._to_state == kInvalidAnimationState || transition._to_state >= _asset->States().size())
            return reject("invalid_target_state");
        if (transition._has_exit_time)
        {
            if (instance._current_motion_duration <= 0.0f)
                return reject("motion_duration_unavailable");
            if (instance._state_time / instance._current_motion_duration < transition._exit_time)
                return reject("waiting_exit_time");
        }
        for (const auto &condition : transition._conditions)
        {
            const bool matched = CheckCondition(instance, condition);
            if (observation != nullptr && condition_budget != nullptr && *condition_budget < 128u)
            {
                const StringView raw_name = condition._parameter_index < _asset->Parameters().size() ?
                    StringView(_asset->Parameters()[condition._parameter_index]._name) : StringView{};
                const String name = raw_name.size() <= 256u ? String(raw_name) : String{};
                observation->_conditions.push_back({condition._parameter_index, name, matched});
                ++*condition_budget;
            }
            if (!matched)
                return reject("condition_not_met");
        }
        return true;
    }

    bool AnimationController::CheckCondition(const AnimationInstance &instance,
                                             const AnimationCondition &condition) const
    {
        if (condition._parameter_index >= _asset->Parameters().size())
            return false;
        const auto &parameter = _asset->Parameters()[condition._parameter_index];
        switch (parameter._type)
        {
        case EAnimationParameterType::kFloat:
        {
            const f32 value = instance._float_parameters[condition._parameter_index];
            switch (condition._op)
            {
            case EAnimationConditionOp::kEqual: return value == condition._float_value;
            case EAnimationConditionOp::kNotEqual: return value != condition._float_value;
            case EAnimationConditionOp::kGreater: return value > condition._float_value;
            case EAnimationConditionOp::kGreaterEqual: return value >= condition._float_value;
            case EAnimationConditionOp::kLess: return value < condition._float_value;
            case EAnimationConditionOp::kLessEqual: return value <= condition._float_value;
            default: return false;
            }
        }
        case EAnimationParameterType::kInt:
        {
            const i32 value = instance._int_parameters[condition._parameter_index];
            switch (condition._op)
            {
            case EAnimationConditionOp::kEqual: return value == condition._int_value;
            case EAnimationConditionOp::kNotEqual: return value != condition._int_value;
            case EAnimationConditionOp::kGreater: return value > condition._int_value;
            case EAnimationConditionOp::kGreaterEqual: return value >= condition._int_value;
            case EAnimationConditionOp::kLess: return value < condition._int_value;
            case EAnimationConditionOp::kLessEqual: return value <= condition._int_value;
            default: return false;
            }
        }
        case EAnimationParameterType::kBool:
        {
            const bool value = instance._bool_parameters[condition._parameter_index] != 0u;
            if (condition._op == EAnimationConditionOp::kEqual)
                return value == condition._bool_value;
            if (condition._op == EAnimationConditionOp::kNotEqual)
                return value != condition._bool_value;
            return false;
        }
        case EAnimationParameterType::kTrigger:
            return condition._op == EAnimationConditionOp::kTriggered &&
                   instance._triggers[condition._parameter_index] != 0u;
        default:
            return false;
        }
    }

    bool AnimationController::TryStartTransition(AnimationInstance &instance, u16 transition_index, AnimationControllerObservation *observation) const
    {
        if (transition_index >= _asset->Transitions().size())
            return false;
        const auto &transition = _asset->Transitions()[transition_index];
        AnimationTransitionObservation *entry = nullptr;
        if (observation != nullptr)
        {
            if (observation->_transitions.size() < 128u)
            {
                observation->_transitions.emplace_back();
                entry = &observation->_transitions.back();
                entry->_transition = transition_index;
                entry->_from = transition._from_state;
                entry->_to = transition._to_state;
                entry->_any_state = transition._from_state == kInvalidAnimationState;
                if (transition._from_state < _asset->States().size())
                {
                    const auto &name = _asset->States()[transition._from_state]._name;
                    entry->_from_name = name.size() <= 256u ? name : String{};
                }
                if (transition._to_state < _asset->States().size())
                {
                    const auto &name = _asset->States()[transition._to_state]._name;
                    entry->_to_name = name.size() <= 256u ? name : String{};
                }
                observation->_truncated = observation->_truncated || transition._conditions.size() > 128u;
            }
            else
                observation->_truncated = true;
        }
        const bool matched = CheckTransition(instance, transition, entry, observation != nullptr ? &observation->_condition_count : nullptr);
        if (observation != nullptr)
        {
            observation->_truncated = observation->_truncated || observation->_condition_count >= 128u ||
                (transition._from_state < _asset->States().size() && _asset->States()[transition._from_state]._name.size() > 256u) ||
                (transition._to_state < _asset->States().size() && _asset->States()[transition._to_state]._name.size() > 256u);
            for (const auto &condition : transition._conditions)
                observation->_truncated = observation->_truncated || (condition._parameter_index < _asset->Parameters().size() &&
                    _asset->Parameters()[condition._parameter_index]._name.size() > 256u);
        }
        if (!matched)
            return false;
        if (entry != nullptr)
        {
            entry->_selected = true;
            entry->_reason = "selected_by_runtime_priority";
            observation->_later_candidates_not_evaluated = true;
        }

        ConsumeTriggers(instance, transition);
        instance._next_state = transition._to_state;
        instance._next_state_time = 0.0f;
        instance._next_blend_phase = 0.0f;
        instance._transition_time = 0.0f;
        instance._transition_duration = std::max(transition._duration, 0.0f);
        instance._in_transition = instance._transition_duration > 0.0f;
        if (!instance._in_transition)
        {
            instance._current_state = instance._next_state;
            instance._state_time = 0.0f;
            instance._current_blend_phase = 0.0f;
            instance._next_state = kInvalidAnimationState;
        }
        return true;
    }

    void AnimationController::ConsumeTriggers(AnimationInstance &instance, const AnimationTransition &transition) const
    {
        for (const auto &condition : transition._conditions)
        {
            if (condition._parameter_index < _asset->Parameters().size() &&
                _asset->Parameters()[condition._parameter_index]._type == EAnimationParameterType::kTrigger &&
                condition._op == EAnimationConditionOp::kTriggered)
                instance.ResetTrigger(condition._parameter_index);
        }
    }

    void AnimationController::AddStateSample(const AnimationInstance &instance, u16 state_index, f32 weight,
                                             f32 state_time, f32 previous_state_time, f32 blend_phase,
                                             f32 previous_blend_phase, f32 motion_duration,
                                             AnimationEvaluation &evaluation) const
    {
        const auto &state = _asset->States()[state_index];
        if (weight <= 0.0f)
            return;

        const f32 sample_time = state_time * state._speed * instance._speed;
        const f32 previous_sample_time = previous_state_time * state._speed * instance._speed;
        if (state._motion._type == EAnimationMotionType::kClip)
        {
            AnimationSample sample{state._motion._asset, sample_time, weight, state._loop};
            sample._previous_time = previous_sample_time;
            sample._has_previous_time = true;
            evaluation.AddSample(sample);
            return;
        }

        const auto blend_space_iter = _blend_spaces.find(state._motion._asset);
        if (blend_space_iter == _blend_spaces.end() || blend_space_iter->second == nullptr)
            return;

        Vector2f position = Vector2f::kZero;
        u16 parameter_index = state._motion._parameter_index;
        u16 parameter_y_index = state._motion._parameter_y_index;
        for (u16 axis = 0u; axis < 2u; ++axis)
        {
            u16 &axis_index = axis == 0u ? parameter_index : parameter_y_index;
            if (axis_index != kInvalidAnimationParameter)
                continue;
            for (u16 index = 0u; index < _asset->Parameters().size(); ++index)
            {
                if (_asset->Parameters()[index]._type == EAnimationParameterType::kFloat &&
                    (axis == 0u || index != parameter_index))
                {
                    axis_index = index;
                    break;
                }
            }
        }
        if (parameter_index < instance._float_parameters.size())
            position.x = instance._float_parameters[parameter_index];
        if (parameter_y_index < instance._float_parameters.size())
            position.y = instance._float_parameters[parameter_y_index];
        // Use monotonically integrated normalized phase so varying BlendSpace clip durations
        // never cause phase jumps or backward playback as parameters change.
        const f32 phase = motion_duration > 0.0f ? blend_phase : 0.0f;
        blend_space_iter->second->AddSamples(position, phase, weight, state._loop, evaluation, true);
        const f32 previous_phase = motion_duration > 0.0f ? previous_blend_phase : 0.0f;
        AnimationEvaluation previous_evaluation;
        blend_space_iter->second->AddSamples(position, previous_phase, 1.0f, state._loop, previous_evaluation, true);
        for (u8 sample_index = evaluation._sample_count; sample_index > 0u; --sample_index)
        {
            AnimationSample &sample = evaluation._samples[sample_index - 1u];
            for (u8 previous_index = 0u; previous_index < previous_evaluation._sample_count; ++previous_index)
            {
                const AnimationSample &previous = previous_evaluation._samples[previous_index];
                if (sample._clip == previous._clip)
                {
                    sample._previous_time = previous._time;
                    sample._has_previous_time = true;
                    break;
                }
            }
        }
    }
}
