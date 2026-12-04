#include "Animation/AnimationAuthoring.h"

#include "Animation/SkeletonAsset.h"
#include "Render/2D/Sprite.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Ailu::AnimationAuthoring
{
    namespace
    {
        bool IsName(StringView name)
        {
            return !name.empty() && name.size() <= 256u && std::none_of(name.begin(), name.end(), [](unsigned char value) { return value < 32u; });
        }

        bool IsPositive(f32 value) { return std::isfinite(value) && value > 0.0f; }
        bool IsNonnegative(f32 value) { return std::isfinite(value) && value >= 0.0f; }
        String At(StringView field, size_t index) { return String(field) + "[" + std::to_string(index) + "]"; }

        template<typename T>
        Ref<T> Resolve(const AssetResolver &resolve, const Guid &guid)
        {
            return !guid.IsEmpty() && guid.IsValid() && resolve ? std::dynamic_pointer_cast<T>(resolve(guid)) : nullptr;
        }

        template<typename T>
        size_t FindName(const Vector<T> &items, StringView name)
        {
            const auto item = std::find_if(items.begin(), items.end(), [name](const T &value) { return value._name == name; });
            return static_cast<size_t>(item - items.begin());
        }

        void Merge(Result &result, Result other, const String &prefix)
        {
            result._truncated = result._truncated || other._truncated;
            result._has_error = result._has_error || other._has_error;
            for (auto &diagnostic : other._diagnostics)
            {
                diagnostic._property_path = prefix + diagnostic._property_path;
                if (diagnostic._warning)
                    result.Warning(std::move(diagnostic._code), std::move(diagnostic._property_path), std::move(diagnostic._message));
                else
                    result.Error(std::move(diagnostic._code), std::move(diagnostic._property_path), std::move(diagnostic._message));
            }
        }

        void CheckClip(const AnimationClip &clip, const AssetResolver &resolve, Result &result)
        {
            if (!IsPositive(clip.Duration()) || !IsPositive(clip.FrameRate()) || !IsPositive(clip.FrameDuration()))
                result.Error("invalid_duration", "duration", "Clip duration, frame rate and frame duration must be finite and positive (seconds / Hz).");
            if (clip.SpriteTrack().Empty() && clip.Size() == 0u)
                result.Error("missing_motion", "tracks", "Clip has neither sprite frames nor skeleton tracks.");
            if (!clip.SpriteTrack().Empty() && clip.Size() != 0u)
                result.Error("incompatible_track", "tracks", "A motion must use sprite frames or skeleton tracks, not both.");
            if (clip.Size() != 0u && Resolve<SkeletonAsset>(resolve, clip.SkeletonGuid()) == nullptr)
                result.Error("incompatible_skeleton", "skeleton", "Skeleton tracks require an existing SkeletonAsset identity.");
            const auto check_keys = [&](const auto &track, const String &path)
            {
                f32 previous = -std::numeric_limits<f32>::infinity();
                for (u32 key_index = 0u; key_index < track.Size(); ++key_index)
                {
                    const auto &key = track[key_index];
                    if (!std::isfinite(key._time) || key._time < previous)
                        result.Error("invalid_key_time", path, "Track times must be finite and monotonically ordered.");
                    for (const auto value : key._value)
                    {
                        if (!std::isfinite(value))
                            result.Error("invalid_key_value", path, "Track key values must be finite.");
                    }
                    previous = key._time;
                }
            };
            for (u32 track_index = 0u; track_index < clip.Size(); ++track_index)
            {
                const auto &track = clip.GetTrackAtIndex(track_index);
                const String path = At("tracks", track_index);
                check_keys(track.GetPositionTrack(), path + ".position");
                check_keys(track.GetRotationTrack(), path + ".rotation");
                check_keys(track.GetScaleTrack(), path + ".scale");
            }
            f32 previous_time = -1.0f;
            for (size_t index = 0u; index < clip.SpriteTrack().Frames().size(); ++index)
            {
                const auto &frame = clip.SpriteTrack().Frames()[index];
                const String path = At("frames", index);
                if (!IsNonnegative(frame._time) || frame._time >= clip.Duration() || frame._time <= previous_time || (index == 0u && frame._time != 0.0f))
                    result.Error("invalid_frame_time", path, "Sprite frames start at zero and strictly increase before clip duration (seconds).");
                if (Resolve<Render::Sprite>(resolve, frame._sprite) == nullptr)
                    result.Error("missing_motion", path + ".sprite", "Expected a registered Sprite asset.");
                previous_time = frame._time;
            }
            for (size_t index = 0u; index < clip.Events().size(); ++index)
            {
                const auto &event = clip.Events()[index];
                if (!IsNonnegative(event._time) || event._time > clip.Duration())
                    result.Error("invalid_event_time", At("events", index) + ".time", "Event time must be inside [0, duration] seconds.");
                if (event._kind != EAnimationEventKind::kGameplay && event._kind != EAnimationEventKind::kCosmetic)
                    result.Error("invalid_event_kind", At("events", index) + ".kind", "Unknown event kind.");
            }
        }

        // Existing runtime 2D interpolation accepts collinear points; report the degeneracy without inventing a triangulation rule.
        void CheckBlend(const BlendSpaceAsset &blend, const AssetResolver &resolve, Result &result)
        {
            const auto check_range = [&result](const Vector2f &range, const char *path)
            {
                if (!std::isfinite(range.x) || !std::isfinite(range.y) || range.x >= range.y)
                    result.Error("invalid_range", path, "Axis range requires finite min < max.");
            };
            check_range(blend.XRange(), "x_range");
            if (blend.Is2D())
                check_range(blend.YRange(), "y_range");
            if (blend.Samples().empty() || blend.Samples().size() > 4096u)
                result.Error("invalid_samples", "samples", "BlendSpace requires 1..4096 samples.");
            Guid skeleton;
            bool first = true;
            bool sprite_motion = false;
            for (size_t index = 0u; index < blend.Samples().size(); ++index)
            {
                const auto &sample = blend.Samples()[index];
                const String path = At("samples", index);
                const auto position = sample._position;
                if (!std::isfinite(position.x) || !std::isfinite(position.y) || position.x < blend.XRange().x || position.x > blend.XRange().y ||
                    (blend.Is2D() && (position.y < blend.YRange().x || position.y > blend.YRange().y)) || (!blend.Is2D() && position.y != 0.0f))
                    result.Error("invalid_position", path + ".position", "Sample position must be finite and inside the declared axes (1D y = 0).");
                for (size_t previous = 0u; previous < index; ++previous)
                {
                    if (blend.Samples()[previous]._position.x == position.x &&
                        (!blend.Is2D() || blend.Samples()[previous]._position.y == position.y))
                        result.Error("duplicate_sample", path + ".position", "Duplicate sample positions are ambiguous.");
                }
                const auto clip = Resolve<AnimationClip>(resolve, sample._clip);
                if (clip == nullptr)
                {
                    result.Error("missing_motion", path + ".clip", "Expected an existing AnimationClip.");
                    continue;
                }
                CheckClip(*clip, resolve, result);
                if (!first && (sprite_motion != !clip->SpriteTrack().Empty() || skeleton != clip->SkeletonGuid()))
                    result.Error("incompatible_skeleton", path + ".clip", "All samples must use the same track kind and skeleton identity.");
                first = false;
                sprite_motion = !clip->SpriteTrack().Empty();
                skeleton = clip->SkeletonGuid();
            }
            if (blend.Is2D() && blend.Samples().size() < 3u)
                result.Warning("degenerate_samples", "samples", "2D inverse-distance blending is supported, but these samples cannot span a plane.");
        }

        bool IsConditionValid(EAnimationParameterType type, EAnimationConditionOp op)
        {
            if (type == EAnimationParameterType::kTrigger)
                return op == EAnimationConditionOp::kTriggered;
            if (type == EAnimationParameterType::kBool)
                return op == EAnimationConditionOp::kEqual || op == EAnimationConditionOp::kNotEqual;
            return (type == EAnimationParameterType::kFloat || type == EAnimationParameterType::kInt) &&
                   op >= EAnimationConditionOp::kEqual && op <= EAnimationConditionOp::kLessEqual;
        }

        void CheckController(const AnimationControllerAsset &asset, const AssetResolver &resolve, Result &result)
        {
            const size_t state_count = asset.States().size();
            if (state_count == 0u || state_count >= kInvalidAnimationState || asset.Parameters().size() >= kInvalidAnimationParameter ||
                asset.Transitions().size() >= kInvalidAnimationState)
            {
                result.Error("capacity", "controller", "States/parameters/transitions must fit below the reserved u16 invalid index; states cannot be empty.");
                return;
            }
            if (asset.EntryState() >= state_count)
                result.Error("invalid_entry", "entry", "Entry state is outside the state array.");
            std::unordered_set<String> names;
            std::unordered_set<u32> hashes;
            for (size_t index = 0u; index < asset.Parameters().size(); ++index)
            {
                const auto &parameter = asset.Parameters()[index];
                const String path = At("parameters", index);
                if (!IsName(parameter._name) || !names.insert(parameter._name).second)
                    result.Error("duplicate_name", path + ".name", "Parameter names must be nonempty, bounded and unique.");
                if (!hashes.insert(AnimationParameterNameHash(parameter._name)).second || parameter._name_hash != AnimationParameterNameHash(parameter._name))
                    result.Error("invalid_parameter_hash", path, "Parameter hashes must match unique names without hash collisions.");
                if (parameter._type > EAnimationParameterType::kTrigger)
                    result.Error("invalid_parameter_type", path + ".type", "Unknown parameter type.");
            }
            names.clear();
            Vector<u32> link_counts(asset.Transitions().size(), 0u);
            bool first_motion = true;
            Guid skeleton;
            bool sprite_motion = false;
            for (size_t index = 0u; index < state_count; ++index)
            {
                const auto &state = asset.States()[index];
                const String path = At("states", index);
                if (!IsName(state._name) || !names.insert(state._name).second)
                    result.Error("duplicate_name", path + ".name", "State names must be nonempty, bounded and unique.");
                if (!IsPositive(state._speed))
                    result.Error("invalid_speed", path + ".speed", "State speed must be finite and positive.");
                Vector<Ref<AnimationClip>> clips;
                if (state._motion._type == EAnimationMotionType::kClip)
                {
                    auto clip = Resolve<AnimationClip>(resolve, state._motion._asset);
                    if (clip == nullptr)
                        result.Error("missing_motion", path + ".motion", "Expected an existing AnimationClip.");
                    else
                        clips.push_back(std::move(clip));
                    if (state._motion._parameter_index != kInvalidAnimationParameter || state._motion._parameter_y_index != kInvalidAnimationParameter)
                        result.Error("invalid_parameter_type", path + ".motion", "Clip motions have no blend axes.");
                }
                else if (state._motion._type == EAnimationMotionType::kBlendSpace)
                {
                    const auto blend = Resolve<BlendSpaceAsset>(resolve, state._motion._asset);
                    if (blend == nullptr)
                        result.Error("missing_motion", path + ".motion", "Expected an existing BlendSpaceAsset.");
                    else
                    {
                        CheckBlend(*blend, resolve, result);
                        for (const auto &sample : blend->Samples())
                        {
                            if (auto clip = Resolve<AnimationClip>(resolve, sample._clip))
                                clips.push_back(std::move(clip));
                        }
                    }
                    const auto check_axis = [&](u16 parameter, const char *axis)
                    {
                        if (parameter >= asset.Parameters().size() || asset.Parameters()[parameter]._type != EAnimationParameterType::kFloat)
                            result.Error("invalid_parameter_type", path + axis, "Blend axes require explicitly named float parameters.");
                    };
                    check_axis(state._motion._parameter_index, ".motion.parameter");
                    if (blend != nullptr && blend->Is2D())
                        check_axis(state._motion._parameter_y_index, ".motion.parameter_y");
                    else if (state._motion._parameter_y_index != kInvalidAnimationParameter)
                        result.Error("invalid_parameter_type", path + ".motion.parameter_y", "1D blend has no y axis.");
                }
                else
                    result.Error("invalid_motion_type", path + ".motion", "Unknown motion type.");
                for (const auto &clip : clips)
                {
                    CheckClip(*clip, resolve, result);
                    if (!first_motion && (sprite_motion != !clip->SpriteTrack().Empty() || skeleton != clip->SkeletonGuid()))
                        result.Error("incompatible_skeleton", path + ".motion", "Controller motions must share a track kind and skeleton identity.");
                    first_motion = false;
                    sprite_motion = !clip->SpriteTrack().Empty();
                    skeleton = clip->SkeletonGuid();
                }
                for (const u16 link : state._transitions)
                {
                    if (link >= asset.Transitions().size() || asset.Transitions()[link]._from_state != index)
                        result.Error("bad_index", path + ".transitions", "Transition link does not belong to this source state.");
                    else
                        ++link_counts[link];
                }
            }
            for (const u16 link : asset.AnyStateTransitions())
            {
                if (link >= asset.Transitions().size() || asset.Transitions()[link]._from_state != kInvalidAnimationState)
                    result.Error("bad_index", "any_state_transitions", "Any State link has an invalid source/index.");
                else
                    ++link_counts[link];
            }
            for (size_t index = 0u; index < asset.Transitions().size(); ++index)
            {
                const auto &transition = asset.Transitions()[index];
                const String path = At("transitions", index);
                if (transition._to_state >= state_count || (transition._from_state != kInvalidAnimationState && transition._from_state >= state_count) ||
                    link_counts[index] != 1u)
                    result.Error("bad_index", path, "Transition endpoints and exactly one ordered source link are required.");
                if (!IsNonnegative(transition._duration) || !IsNonnegative(transition._exit_time))
                    result.Error("invalid_duration", path, "Duration (seconds) and exit time (normalized, may exceed one) must be finite and nonnegative.");
                if (transition._from_state == kInvalidAnimationState && transition._to_state < state_count)
                    result.Warning("any_state_self_transition", path, "Existing Any State semantics allow re-entering the destination while already in it.");
                for (size_t condition_index = 0u; condition_index < transition._conditions.size(); ++condition_index)
                {
                    const auto &condition = transition._conditions[condition_index];
                    if (condition._parameter_index >= asset.Parameters().size())
                        result.Error("bad_index", At(path + ".conditions", condition_index), "Condition parameter does not exist.");
                    else if (!IsConditionValid(asset.Parameters()[condition._parameter_index]._type, condition._op) || !std::isfinite(condition._float_value))
                        result.Error("invalid_parameter_type", At(path + ".conditions", condition_index),
                        "Condition operator/value is incompatible with its parameter.");
                }
            }
            Vector<bool> reachable(state_count, false);
            if (asset.EntryState() < state_count)
                reachable[asset.EntryState()] = true;
            bool changed = true;
            while (changed)
            {
                changed = false;
                for (const auto &transition : asset.Transitions())
                {
                    if (transition._to_state < state_count && !reachable[transition._to_state] &&
                        (transition._from_state == kInvalidAnimationState || (transition._from_state < state_count && reachable[transition._from_state])))
                    {
                        reachable[transition._to_state] = true;
                        changed = true;
                    }
                }
            }
            for (size_t index = 0u; index < state_count; ++index)
            {
                if (!reachable[index])
                    result.Warning("structurally_unreachable_state", At("states", index),
                        "No structural path from entry/Any State; conditions are not evaluated.");
            }
        }
    }

    bool Result::Succeeded() const
    {
        return !_has_error && std::none_of(_diagnostics.begin(), _diagnostics.end(), [](const Diagnostic &diagnostic) { return !diagnostic._warning; });
    }
    void Result::Error(String code, String path, String message)
    {
        _has_error = true;
        if (_diagnostics.size() < 128u)
            _diagnostics.push_back({std::move(code), std::move(path), std::move(message), false});
        else
            _truncated = true;
    }
    void Result::Warning(String code, String path, String message)
    {
        if (_diagnostics.size() < 128u)
            _diagnostics.push_back({std::move(code), std::move(path), std::move(message), true});
        else
            _truncated = true;
    }

    Result Validate(const Object &asset, const AssetResolver &resolve)
    {
        Result result;
        if (const auto *clip = dynamic_cast<const AnimationClip *>(&asset))
            CheckClip(*clip, resolve, result);
        else if (const auto *controller = dynamic_cast<const AnimationControllerAsset *>(&asset))
            CheckController(*controller, resolve, result);
        else if (const auto *blend = dynamic_cast<const BlendSpaceAsset *>(&asset))
            CheckBlend(*blend, resolve, result);
        else
            result.Error("invalid_type", "asset", "Expected Clip, Controller or BlendSpace.");
        return result;
    }

    Result BuildSpriteClip(const SpriteClipDescription &description, const AssetResolver &resolve, Ref<AnimationClip> &out)
    {
        Result result;
        if (description._sprites.empty() || description._sprites.size() > 65534u || !IsPositive(description._fps))
        {
            result.Error("invalid_frames", "frames", "Sprite Clip requires 1..65534 frames and finite positive FPS.");
            return result;
        }
        auto candidate = MakeRef<AnimationClip>();
        candidate->Duration(static_cast<f32>(description._sprites.size()) / description._fps);
        candidate->FrameCount(static_cast<u32>(description._sprites.size()));
        candidate->FrameRate(description._fps);
        candidate->FrameDuration(1.0f / description._fps);
        candidate->StartTime(0.0f);
        candidate->EndTime(candidate->Duration());
        for (size_t index = 0u; index < description._sprites.size(); ++index)
            candidate->SpriteTrack().AddFrame({static_cast<f32>(index) / description._fps, description._sprites[index]});
        for (const auto &event : description._events)
            candidate->AddEvent(event);
        result = Validate(*candidate, resolve);
        if (result.Succeeded())
            out = std::move(candidate);
        return result;
    }

    Result BuildBlendSpace(const BlendSpaceDescription &description, const AssetResolver &resolve, Ref<BlendSpaceAsset> &out)
    {
        auto candidate = MakeRef<BlendSpaceAsset>();
        candidate->Is2D(description._is_2d);
        candidate->XRange(description._x_range);
        candidate->YRange(description._y_range);
        for (const auto &sample : description._samples)
            candidate->AddSample(sample);
        auto result = Validate(*candidate, resolve);
        if (result.Succeeded())
            out = std::move(candidate);
        return result;
    }

    Result BuildController(const ControllerDescription &description, const AssetResolver &resolve, Ref<AnimationControllerAsset> &out)
    {
        Result result;
        if (description._states.empty() || description._states.size() >= kInvalidAnimationState ||
            description._parameters.size() >= kInvalidAnimationParameter || description._transitions.size() >= kInvalidAnimationState)
        {
            result.Error("capacity", "controller", "Named arrays exceed the u16 storage limit or states are empty.");
            return result;
        }
        auto candidate = MakeRef<AnimationControllerAsset>();
        for (const auto &parameter : description._parameters)
            candidate->AddParameter(parameter._name, parameter._type);
        for (const auto &state : description._states)
        {
            AnimationState value;
            value._name = state._name;
            value._speed = state._speed;
            value._loop = state._loop;
            value._motion._asset = state._motion._asset;
            value._motion._type = state._motion._type;
            const auto resolve_parameter = [&](StringView name, u16 &index)
            {
                if (name.empty())
                    return;
                const size_t found = FindName(description._parameters, name);
                if (found == description._parameters.size())
                    result.Error("unknown_parameter", "states." + state._name + ".motion", "Unknown blend parameter: " + String(name));
                else
                    index = static_cast<u16>(found);
            };
            resolve_parameter(state._motion._parameter, value._motion._parameter_index);
            resolve_parameter(state._motion._parameter_y, value._motion._parameter_y_index);
            candidate->AddState(std::move(value));
        }
        const size_t entry = FindName(description._states, description._entry);
        candidate->EntryState(entry < description._states.size() ? static_cast<u16>(entry) : kInvalidAnimationState);
        for (size_t index = 0u; index < description._transitions.size(); ++index)
        {
            const auto &transition = description._transitions[index];
            AnimationTransition value;
            value._duration = transition._duration;
            value._exit_time = transition._exit_time;
            value._has_exit_time = transition._has_exit_time;
            const size_t from = FindName(description._states, transition._from);
            const size_t to = FindName(description._states, transition._to);
            if ((!transition._from.empty() && from == description._states.size()) || to == description._states.size())
                result.Error("unknown_state", At("transitions", index),
                        "Transition source/destination must identify a unique state (empty source is Any State).");
            value._from_state = transition._from.empty() ? kInvalidAnimationState : static_cast<u16>(from);
            value._to_state = to < description._states.size() ? static_cast<u16>(to) : kInvalidAnimationState;
            for (const auto &condition : transition._conditions)
            {
                const size_t parameter = FindName(description._parameters, condition._parameter);
                if (parameter == description._parameters.size())
                    result.Error("unknown_parameter", At("transitions", index), "Unknown condition parameter: " + condition._parameter);
                AnimationCondition item;
                item._parameter_index = parameter < description._parameters.size() ? static_cast<u16>(parameter) : kInvalidAnimationParameter;
                item._op = condition._op;
                item._float_value = condition._float_value;
                item._int_value = condition._int_value;
                item._bool_value = condition._bool_value;
                value._conditions.push_back(item);
            }
            candidate->AddTransition(std::move(value));
        }
        Merge(result, Validate(*candidate, resolve), "");
        if (result.Succeeded())
            out = std::move(candidate);
        return result;
    }

    Result ReadController(const AnimationControllerAsset &asset, ControllerDescription &out)
    {
        Result result;
        if (asset.States().size() >= kInvalidAnimationState || asset.Parameters().size() >= kInvalidAnimationParameter ||
            asset.Transitions().size() >= kInvalidAnimationState)
        {
            result.Error("capacity", "controller", "Controller arrays exceed the u16 storage limit.");
            return result;
        }
        ControllerDescription description;
        description._parameters = asset.Parameters();
        if (asset.EntryState() >= asset.States().size())
        {
            result.Error("invalid_entry", "entry", "Controller has no valid entry state.");
            return result;
        }
        description._entry = asset.States()[asset.EntryState()]._name;
        for (const auto &state : asset.States())
        {
            StateDescription value;
            value._name = state._name;
            value._speed = state._speed;
            value._loop = state._loop;
            value._motion._asset = state._motion._asset;
            value._motion._type = state._motion._type;
            const auto parameter_name = [&](u16 parameter) -> String
            {
                if (parameter == kInvalidAnimationParameter)
                    return {};
                if (parameter >= asset.Parameters().size())
                {
                    result.Error("bad_index", "states.motion", "Invalid blend parameter index.");
                    return {};
                }
                return asset.Parameters()[parameter]._name;
            };
            value._motion._parameter = parameter_name(state._motion._parameter_index);
            value._motion._parameter_y = parameter_name(state._motion._parameter_y_index);
            description._states.push_back(std::move(value));
        }
        Vector<bool> linked(asset.Transitions().size(), false);
        const auto check_links = [&](const Vector<u16> &links, size_t source)
        {
            for (const u16 link : links)
            {
                if (link >= asset.Transitions().size() || asset.Transitions()[link]._from_state != source || linked[link])
                    result.Error("bad_index", "transitions", "Each transition requires one ordered link from its actual source.");
                else
                    linked[link] = true;
            }
        };
        for (size_t index = 0u; index < asset.States().size(); ++index)
            check_links(asset.States()[index]._transitions, index);
        check_links(asset.AnyStateTransitions(), kInvalidAnimationState);
        if (std::find(linked.begin(), linked.end(), false) != linked.end())
            result.Error("bad_index", "transitions", "Every transition requires an ordered source link.");
        if (!result.Succeeded())
            return result;

        // Keep cross-source global slots, but consume each source's actual runtime priority rather than its storage index order.
        Vector<size_t> source_cursors(asset.States().size() + 1u, 0u);
        for (const auto &slot : asset.Transitions())
        {
            const size_t source = slot._from_state == kInvalidAnimationState ? asset.States().size() : slot._from_state;
            const auto &links = source == asset.States().size() ? asset.AnyStateTransitions() : asset.States()[source]._transitions;
            const auto &transition = asset.Transitions()[links[source_cursors[source]++]];
            if (transition._to_state >= asset.States().size() ||
                (transition._from_state != kInvalidAnimationState && transition._from_state >= asset.States().size()))
            {
                result.Error("bad_index", "transitions", "Invalid transition endpoint.");
                continue;
            }
            TransitionDescription value;
            value._from = transition._from_state == kInvalidAnimationState ? String{} : asset.States()[transition._from_state]._name;
            value._to = asset.States()[transition._to_state]._name;
            value._duration = transition._duration;
            value._has_exit_time = transition._has_exit_time;
            value._exit_time = transition._exit_time;
            for (const auto &condition : transition._conditions)
            {
                if (condition._parameter_index >= asset.Parameters().size())
                {
                    result.Error("bad_index", "transitions.conditions", "Invalid condition parameter index.");
                    continue;
                }
                value._conditions.push_back({asset.Parameters()[condition._parameter_index]._name, condition._op,
                                             condition._float_value, condition._int_value, condition._bool_value});
            }
            description._transitions.push_back(std::move(value));
        }
        if (result.Succeeded())
            out = std::move(description);
        return result;
    }

    Result RenameState(ControllerDescription &description, StringView name, StringView replacement)
    {
        Result result;
        const size_t found = FindName(description._states, name);
        if (found == description._states.size() || !IsName(replacement) || FindName(description._states, replacement) != description._states.size())
            result.Error("duplicate_name", "states", "Rename requires an existing state and an unused legal replacement name.");
        if (!result.Succeeded())
            return result;
        description._states[found]._name = replacement;
        if (description._entry == name)
            description._entry = replacement;
        for (auto &transition : description._transitions)
        {
            if (transition._from == name)
                transition._from = replacement;
            if (transition._to == name)
                transition._to = replacement;
        }
        return result;
    }

    Result RenameParameter(ControllerDescription &description, StringView name, StringView replacement)
    {
        Result result;
        const size_t found = FindName(description._parameters, name);
        if (found == description._parameters.size() || !IsName(replacement) || FindName(description._parameters, replacement) != description._parameters.size())
            result.Error("duplicate_name", "parameters", "Rename requires an existing parameter and an unused legal replacement name.");
        if (!result.Succeeded())
            return result;
        description._parameters[found]._name = replacement;
        description._parameters[found]._name_hash = AnimationParameterNameHash(replacement);
        for (auto &state : description._states)
        {
            if (state._motion._parameter == name)
                state._motion._parameter = replacement;
            if (state._motion._parameter_y == name)
                state._motion._parameter_y = replacement;
        }
        for (auto &transition : description._transitions)
        {
            for (auto &condition : transition._conditions)
            {
                if (condition._parameter == name)
                    condition._parameter = replacement;
            }
        }
        return result;
    }

    Result RemoveState(ControllerDescription &description, StringView name)
    {
        Result result;
        const size_t found = FindName(description._states, name);
        const bool referenced = description._entry == name || std::any_of(description._transitions.begin(), description._transitions.end(),
            [name](const TransitionDescription &transition) { return transition._from == name || transition._to == name; });
        if (found == description._states.size() || referenced)
            result.Error("referenced_state", "states", "Remove requires an existing state with no entry or transition references.");
        else
            description._states.erase(description._states.begin() + found);
        return result;
    }

    Result RemoveParameter(ControllerDescription &description, StringView name)
    {
        Result result;
        const size_t found = FindName(description._parameters, name);
        bool referenced = false;
        for (const auto &state : description._states)
            referenced = referenced || state._motion._parameter == name || state._motion._parameter_y == name;
        for (const auto &transition : description._transitions)
        {
            for (const auto &condition : transition._conditions)
                referenced = referenced || condition._parameter == name;
        }
        if (found == description._parameters.size() || referenced)
            result.Error("referenced_parameter", "parameters", "Remove requires an existing parameter with no blend or condition references.");
        else
            description._parameters.erase(description._parameters.begin() + found);
        return result;
    }
}
