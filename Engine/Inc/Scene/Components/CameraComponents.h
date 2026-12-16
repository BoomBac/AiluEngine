#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Render/Camera.h"

namespace Ailu
{
    namespace ECS
    {
        struct AILU_API CCamera
        {
            DECLARE_COMPONENT(CCamera, "Ailu.ECS.CCamera")
            Render::Camera _camera;
        };
    }// namespace ECS
}// namespace Ailu
