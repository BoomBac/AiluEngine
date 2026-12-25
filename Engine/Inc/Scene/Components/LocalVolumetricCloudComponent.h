#pragma once

#include "Scene/ComponentTypes.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Math/Guid.h"
#include "generated/LocalVolumetricCloudComponent.gen.h"

namespace Ailu::ECS
{
    ASTRUCT()
    struct AILU_API LocalVolumetricCloudComponent
    {
        GENERATED_BODY()
        DECLARE_COMPONENT(LocalVolumetricCloudComponent, "Ailu.ECS.LocalVolumetricCloudComponent")

        // Imported density, not a shape/noise texture. Transform scale converts source units to scene units.
        APROPERTY()
        Guid _density_texture = Guid::EmptyGuid();
        APROPERTY(Range(0.0f, 16.0f))
        f32 _density_multiplier = 1.0f;

        // Advect the entire baked volume without changing the authored transform.
        APROPERTY()
        bool _follow_global_wind = false;
    };
}
