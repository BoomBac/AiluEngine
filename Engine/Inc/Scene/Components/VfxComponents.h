#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Framework/Math/Guid.h"
#include "Framework/Core/ReflectionMacros.h"

#include "generated/VfxComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        ASTRUCT()
        struct AILU_API VfxComponent
        {
            GENERATED_BODY()
            DECLARE_COMPONENT(VfxComponent, "Ailu.ECS.VfxComponent")
            APROPERTY()
            Guid _asset_guid = Guid::EmptyGuid();
            APROPERTY()
            u64 _seed_override = 0u;
            APROPERTY()
            bool _has_seed_override = false;
            APROPERTY()
            bool _play_on_awake = true;
            APROPERTY(Range(0.0f, 64.0f))
            f32 _playback_speed = 1.0f;
            APROPERTY()
            bool _auto_destroy = false;
            APROPERTY()
            bool _visible = true;
        };
    }// namespace ECS
}// namespace Ailu
