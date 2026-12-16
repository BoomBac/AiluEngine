#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Framework/Math/Guid.h"
#include "Animation/AnimationInstance.h"
#include "Animation/RootMotion.h"

namespace Ailu
{
    namespace ECS
    {
        struct AILU_API AnimatorComponent
        {
            DECLARE_COMPONENT(AnimatorComponent, "Ailu.ECS.AnimatorComponent")
            Guid _controller = Guid::EmptyGuid();
            Guid _clip = Guid::EmptyGuid();
            f32 _speed = 1.0f;
            bool _play_on_awake = true;
            ERootMotionMode _root_motion_mode = ERootMotionMode::kDisabled;
            AnimationInstanceHandle _instance = kInvalidAnimationInstanceHandle;
            bool _started = false;
        };
    }// namespace ECS
}// namespace Ailu
