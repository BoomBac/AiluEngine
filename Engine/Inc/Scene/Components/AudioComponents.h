#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Audio/AudioHandle.h"
#include "Framework/Math/Guid.h"

namespace Ailu
{
    namespace ECS
    {
        struct AILU_API AudioSourceComponent
        {
            DECLARE_COMPONENT(AudioSourceComponent, "Ailu.ECS.AudioSourceComponent")
            Guid _audio_event;
            bool _play_on_awake = false;
            bool _loop = false;
            bool _spatial = true;
            f32 _volume = 1.0f;
            f32 _pitch = 1.0f;
            f32 _min_distance = 1.0f;
            f32 _max_distance = 30.0f;
            f32 _priority = 0.5f;
            AudioHandle _runtime_handle;
        };

        struct AILU_API AudioListenerComponent
        {
            DECLARE_COMPONENT(AudioListenerComponent, "Ailu.ECS.AudioListenerComponent")
        };
    }// namespace ECS
}// namespace Ailu
