#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Assets/AssetRef.h"
#include "Framework/Core/ReflectionMacros.h"

namespace Ailu
{
    class TerrainAsset;
}

#include "generated/TerrainComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        ASTRUCT()
        struct AILU_API TerrainComponent
        {
            GENERATED_BODY()
            DECLARE_COMPONENT(TerrainComponent, "Ailu.ECS.TerrainComponent")
            AssetRef<TerrainAsset> _terrain;
            APROPERTY()
            f32 _lod_error = 2.0f;
            APROPERTY()
            bool _cast_shadow = true;
            APROPERTY()
            bool _enable_collision = true;
            APROPERTY()
            bool _visible = true;
        };
    }// namespace ECS
}// namespace Ailu
