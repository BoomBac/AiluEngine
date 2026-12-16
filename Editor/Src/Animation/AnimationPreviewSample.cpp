#include "Animation/AnimationPreviewSample.h"

#include "Animation/AnimationController.h"
#include "Animation/AnimationInstance.h"
#include "Animation/Skeleton/SkeletonAnimationBinding.h"
#include "Animation/SpriteAnimationBinding.h"
#include "Scene/Components/SpriteComponents.h"
#include "Framework/Math/Guid.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Ailu::Editor
{
    bool SampleAnimationPreview(const Object &source, const Guid &source_guid, const AnimationPreviewOptions &options, f32 time,
                                const AnimationAuthoring::AssetResolver &resolve, const Skeleton *skeleton,
                                AnimationPreviewSample &out, String &error_code, String &error)
    {
        const auto fail = [&](const char *code, const char *message)
        {
            error_code = code;
            error = message;
            return false;
        };
        if (!std::isfinite(time) || time < 0.0f || !resolve || options._parameters.size() > 128u ||
            !std::isfinite(options._blend_position.x) || !std::isfinite(options._blend_position.y))
            return fail("invalid_argument", "Expected bounded finite time, blend position and parameter values.");
        const auto identity = resolve(source_guid);
        if (identity == nullptr || identity.get() != &source)
            return fail("not_ready", "Preview source identity does not match its pinned resolver snapshot.");
        AnimationPreviewSample sample;
        const auto clip = dynamic_cast<const AnimationClip *>(&source);
        const auto blend = dynamic_cast<const BlendSpaceAsset *>(&source);
        const auto controller_asset = dynamic_cast<const AnimationControllerAsset *>(&source);
        AnimationController controller;
        AnimationInstance instance;
        Ref<BlendSpaceAsset> motion_blend;
        if (controller_asset != nullptr)
        {
            if (controller_asset->Parameters().size() > 128u || controller_asset->States().size() > 4096u || options._state.empty())
                return fail("invalid_argument", "Controller preview requires an explicit state and at most128 native parameters.");
            u16 selected = kInvalidAnimationState;
            for (u16 index = 0u; index < controller_asset->States().size(); ++index)
            {
                if (controller_asset->States()[index]._name == options._state)
                {
                    if (selected != kInvalidAnimationState)
                        return fail("invalid_argument", "Controller preview state name is ambiguous.");
                    selected = index;
                }
            }
            if (selected == kInvalidAnimationState)
                return fail("invalid_argument", "Controller preview state was not found.");
            if (!std::isfinite(controller_asset->States()[selected]._speed) || controller_asset->States()[selected]._speed < 0.0f)
                return fail("invalid_argument", "Controller state speed is invalid.");
            std::unordered_set<String> names;
            for (const auto &definition : controller_asset->Parameters())
            {
                if (definition._name.empty() || !names.insert(definition._name).second || definition._type > EAnimationParameterType::kTrigger)
                    return fail("invalid_argument", "Controller parameter names/types are invalid or ambiguous.");
            }
            instance.Initialize(*controller_asset);
            // This is a private preview instance. No live entity/state mutation or transition progression is performed.
            instance._current_state = selected;
            instance._current_motion_duration = 1.0f;
            std::unordered_set<String> assigned;
            for (const auto &parameter : options._parameters)
            {
                if (!assigned.insert(parameter._name).second)
                    return fail("invalid_argument", "Duplicate preview parameter name.");
                const auto &definitions = controller_asset->Parameters();
                const auto found = std::find_if(definitions.begin(), definitions.end(), [&](const auto &value) { return value._name == parameter._name; });
                if (found == definitions.end() || found->_type != parameter._type)
                    return fail("invalid_argument", "Preview parameter name or exact type does not match the Controller.");
                const auto index = static_cast<AnimationParameterId>(std::distance(definitions.begin(), found));
                switch (parameter._type)
                {
                case EAnimationParameterType::kFloat:
                    if (!std::isfinite(parameter._float_value))
                        return fail("invalid_argument", "Preview float parameter must be finite.");
                    instance.SetFloat(index, parameter._float_value);
                    break;
                case EAnimationParameterType::kInt:
                    instance.SetInt(index, parameter._int_value);
                    break;
                case EAnimationParameterType::kBool:
                    instance.SetBool(index, parameter._bool_value);
                    break;
                case EAnimationParameterType::kTrigger:
                    if (parameter._bool_value)
                        instance.SetTrigger(index);
                    else
                        instance.ResetTrigger(index);
                    break;
                default:
                    return fail("invalid_argument", "Unsupported preview parameter type.");
                }
            }
            for (size_t index = 0u; index < controller_asset->Parameters().size(); ++index)
            {
                const auto &definition = controller_asset->Parameters()[index];
                AnimationParameterSnapshot value;
                value._name = definition._name;
                value._type = definition._type;
                value._float_value = instance._float_parameters[index];
                value._int_value = instance._int_parameters[index];
                value._bool_value = definition._type == EAnimationParameterType::kTrigger ?
                    instance._triggers[index] != 0u : instance._bool_parameters[index] != 0u;
                sample._parameters.push_back(std::move(value));
            }
            const auto &motion = controller_asset->States()[selected]._motion;
            if (motion._type == EAnimationMotionType::kBlendSpace)
            {
                motion_blend = std::dynamic_pointer_cast<BlendSpaceAsset>(resolve(motion._asset));
                if (motion_blend == nullptr)
                    return fail("not_ready", "Controller BlendSpace motion is unavailable.");
                controller.BindBlendSpace(motion._asset, motion_blend.get());
            }
            else if (motion._type != EAnimationMotionType::kClip)
                return fail("unsupported", "Unsupported Controller motion type.");
            controller.SetAsset(controller_asset);
            sample._evaluation = controller.Evaluate(instance);
            sample._state = options._state;
            sample._controller_clock = true;
        }
        else if (clip != nullptr)
        {
            if (!options._state.empty() || !options._parameters.empty())
                return fail("invalid_argument", "A direct Clip has no Controller state or parameters.");
            sample._evaluation.AddSample(AnimationSample{source_guid, 0.0f, 1.0f, options._loop});
        }
        else if (blend != nullptr)
        {
            if (!options._state.empty() || !options._parameters.empty())
                return fail("invalid_argument", "A direct BlendSpace takes blend_position, not Controller parameters.");
            blend->AddSamples(options._blend_position, 0.0f, 1.0f, options._loop, sample._evaluation);
        }
        else
            return fail("unsupported", "Preview requires Clip, Controller state or BlendSpace.");
        f32 weighted_duration = 0.0f;
        f32 weight_sum = 0.0f;
        for (u8 index = 0u; index < sample._evaluation._sample_count; ++index)
        {
            const auto &motion = sample._evaluation._samples[index];
            const auto snapshot = std::dynamic_pointer_cast<AnimationClip>(resolve(motion._clip));
            if (snapshot == nullptr || !std::isfinite(snapshot->Duration()) || snapshot->Duration() <= 0.0f ||
                !std::isfinite(motion._weight) || motion._weight < 0.0f)
                return fail("not_ready", "An evaluated Clip or motion weight is invalid/unavailable.");
            weighted_duration += snapshot->Duration() * motion._weight;
            weight_sum += motion._weight;
            const auto duplicate = std::find_if(sample._clips.begin(), sample._clips.end(), [&](const auto &value) { return value._guid == motion._clip; });
            if (duplicate == sample._clips.end())
                sample._clips.push_back({motion._clip, snapshot});
        }
        if (weight_sum <= 0.0f || !std::isfinite(weighted_duration) || weighted_duration <= 0.0f)
            return fail("not_ready", "No resolved weighted preview motion.");
        sample._duration_seconds = weighted_duration / weight_sum;
        sample._seconds = options._normalized ? time * sample._duration_seconds : time;
        if (!std::isfinite(sample._seconds) || sample._seconds > sample._duration_seconds || (options._normalized && time > 1.0f))
            return fail("invalid_argument", "Preview time is outside the intrinsic motion/state-clock interval.");
        if (controller_asset != nullptr)
        {
            instance._current_motion_duration = sample._duration_seconds;
            instance._state_time = sample._seconds;
            sample._evaluation = controller.Evaluate(instance);
        }
        else if (blend != nullptr)
        {
            sample._evaluation.Clear();
            blend->AddSamples(options._blend_position, sample._seconds / sample._duration_seconds, 1.0f, options._loop, sample._evaluation, true);
        }
        else
            sample._evaluation._samples[0u]._time = sample._seconds;
        bool skeletal = false;
        bool sprite = false;
        for (u8 index = 0u; index < sample._evaluation._sample_count; ++index)
        {
            auto &motion = sample._evaluation._samples[index];
            motion._loop = options._loop;
            const auto snapshot = std::dynamic_pointer_cast<AnimationClip>(resolve(motion._clip));
            if (snapshot == nullptr || !std::isfinite(motion._time) || !std::isfinite(motion._weight))
                return fail("not_ready", "Evaluated preview sample is unavailable or nonfinite.");
            skeletal = skeletal || snapshot->Size() != 0u;
            sprite = sprite || !snapshot->SpriteTrack().Empty();
            if (snapshot->Size() != 0u)
            {
                if (sample._skeleton.IsEmpty())
                    sample._skeleton = snapshot->SkeletonGuid();
                if (sample._skeleton != snapshot->SkeletonGuid())
                    return fail("incompatible_skeleton", "Evaluated clips do not share a Skeleton identity.");
            }
        }
        if (skeletal == sprite)
            return fail("incompatible_track", "Preview requires exactly one resolved skeletal or Sprite motion kind.");
        if (skeletal)
        {
            if (skeleton == nullptr || skeleton->JointNum() == 0u || skeleton->JointNum() > 4096u)
                return fail("not_ready", "Preview requires a resolved bounded Skeleton.");
            SkeletonAnimationBinding binding;
            for (const auto &snapshot : sample._clips)
            {
                for (u32 index = 0u; index < snapshot._clip->Size(); ++index)
                    if (snapshot._clip->GetIdAtIndex(index) >= skeleton->JointNum())
                        return fail("incompatible_skeleton", "Preview Clip has unbound native track IDs.");
            }
            for (u8 index = 0u; index < sample._evaluation._sample_count; ++index)
            {
                const auto &motion = sample._evaluation._samples[index];
                binding.Resolve(motion._clip, std::dynamic_pointer_cast<AnimationClip>(resolve(motion._clip)), *skeleton);
            }
            binding.Evaluate(sample._evaluation, *skeleton, sample._pose);
            for (u32 index = 0u; index < sample._pose.Size(); ++index)
            {
                const auto local = sample._pose.GetLocalTransform(index);
                for (const f32 value : {local._position.x, local._position.y, local._position.z, local._rotation.x, local._rotation.y,
                                       local._rotation.z, local._rotation.w, local._scale.x, local._scale.y, local._scale.z})
                    if (!std::isfinite(value))
                        return fail("invalid_runtime_numeric", "Actual sampled pose is nonfinite.");
            }
        }
        else
        {
            SpriteAnimationBinding binding;
            for (u8 index = 0u; index < sample._evaluation._sample_count; ++index)
            {
                const auto &motion = sample._evaluation._samples[index];
                binding.Resolve(motion._clip, std::dynamic_pointer_cast<AnimationClip>(resolve(motion._clip)));
            }
            ECS::SpriteRendererComponent renderer;
            if (!binding.EvaluateBinding(sample._evaluation, renderer))
                return fail("not_ready", "Actual native Sprite binding is unavailable.");
            sample._sprite = renderer._sprite_guid;
        }
        out = std::move(sample);
        error_code.clear();
        error.clear();
        return true;
    }
}
