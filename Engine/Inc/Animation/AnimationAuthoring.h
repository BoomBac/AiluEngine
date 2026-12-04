#pragma once

#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"

#include <functional>

namespace Ailu::AnimationAuthoring
{
    // Owner-thread, temporary authoring values. These are not a second persistent asset format.
    using AssetResolver = std::function<Ref<Object>(const Guid &)>;

    struct Diagnostic
    {
        String _code;
        String _property_path;
        String _message;
        bool _warning = false;
    };

    struct AILU_API Result
    {
        Vector<Diagnostic> _diagnostics;
        bool _truncated = false;
        bool _has_error = false;
        bool Succeeded() const;
        void Error(String code, String path, String message);
        void Warning(String code, String path, String message);
    };

    struct SpriteClipDescription
    {
        Vector<Guid> _sprites;
        f32 _fps = 12.0f;
        Vector<AnimationEvent> _events;
    };

    struct MotionDescription
    {
        EAnimationMotionType _type = EAnimationMotionType::kClip;
        Guid _asset = Guid::EmptyGuid();
        String _parameter;
        String _parameter_y;
    };

    struct StateDescription
    {
        String _name;
        MotionDescription _motion;
        f32 _speed = 1.0f;
        bool _loop = true;
    };

    struct ConditionDescription
    {
        String _parameter;
        EAnimationConditionOp _op = EAnimationConditionOp::kEqual;
        f32 _float_value = 0.0f;
        i32 _int_value = 0;
        bool _bool_value = false;
    };

    struct TransitionDescription
    {
        // Empty _from denotes Any State. State names may otherwise contain any non-control text.
        String _from;
        String _to;
        Vector<ConditionDescription> _conditions;
        f32 _duration = 0.15f;
        bool _has_exit_time = false;
        f32 _exit_time = 1.0f;
    };

    struct ControllerDescription
    {
        Vector<AnimationParameterDesc> _parameters;
        Vector<StateDescription> _states;
        Vector<TransitionDescription> _transitions;
        String _entry;
    };

    struct BlendSpaceDescription
    {
        bool _is_2d = false;
        Vector2f _x_range = Vector2f(0.0f, 1.0f);
        Vector2f _y_range = Vector2f(0.0f, 1.0f);
        Vector<BlendSpaceSample> _samples;
    };

    // Candidate outputs change only on success. Resolver must return owning snapshots on the caller's thread.
    AILU_API Result BuildSpriteClip(const SpriteClipDescription &description, const AssetResolver &resolve, Ref<AnimationClip> &out);
    AILU_API Result BuildController(const ControllerDescription &description, const AssetResolver &resolve, Ref<AnimationControllerAsset> &out);
    AILU_API Result BuildBlendSpace(const BlendSpaceDescription &description, const AssetResolver &resolve, Ref<BlendSpaceAsset> &out);
    AILU_API Result Validate(const Object &asset, const AssetResolver &resolve);
    AILU_API Result ReadController(const AnimationControllerAsset &asset, ControllerDescription &out);
    AILU_API Result RenameState(ControllerDescription &description, StringView name, StringView replacement);
    AILU_API Result RenameParameter(ControllerDescription &description, StringView name, StringView replacement);
    AILU_API Result RemoveState(ControllerDescription &description, StringView name);
    AILU_API Result RemoveParameter(ControllerDescription &description, StringView name);
}
