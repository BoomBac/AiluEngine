#pragma once

#include "Animation/AnimationAuthoring.h"
#include "Animation/AnimationRuntimeSnapshot.h"
#include "Animation/Skeleton/SkeletonPose.h"

namespace Ailu::Editor
{
    struct AnimationPreviewOptions
    {
        String _state;
        Vector<AnimationParameterSnapshot> _parameters;
        Vector2f _blend_position = Vector2f::kZero;
        bool _loop = false;
        bool _normalized = false;
    };

    struct AnimationPreviewClip
    {
        Guid _guid = Guid::EmptyGuid();
        Ref<const AnimationClip> _clip;
    };

    struct AnimationPreviewSample
    {
        AnimationEvaluation _evaluation;
        Vector<AnimationPreviewClip> _clips;
        SkeletonPose _pose;
        Vector<AnimationParameterSnapshot> _parameters;
        Guid _skeleton = Guid::EmptyGuid();
        Guid _sprite = Guid::EmptyGuid();
        String _state;
        f32 _seconds = 0.0f;
        f32 _duration_seconds = 0.0f;
        bool _controller_clock = false;
    };

    // Editor-only CPU value sample. Never advances a Scene, invokes Lua, publishes assets or mutates a runtime Animator.
    // Controller state is an explicit private-instance seek, not a transition simulation; normalized means intrinsic motion/state-clock fraction.
    // Source/resolver must provide pinned owning snapshots. The result changes only on success.
    bool SampleAnimationPreview(const Object &source, const Guid &source_guid, const AnimationPreviewOptions &options, f32 time,
                                const AnimationAuthoring::AssetResolver &resolve, const Skeleton *skeleton,
                                AnimationPreviewSample &out, String &error_code, String &error);
}
