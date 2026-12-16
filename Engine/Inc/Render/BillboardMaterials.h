#pragma once

#include "Framework/Core/SmartPtr.h"

namespace Ailu::Render
{
    class Material;

    // Editor-created materials retained by their render consumers; no asset/runtime-ID registration.
    struct BillboardMaterials
    {
        Ref<Material> _point_light;
        Ref<Material> _directional_light;
        Ref<Material> _spot_light;
        Ref<Material> _area_light;
        Ref<Material> _camera;
        Ref<Material> _light_probe;
    };
}
