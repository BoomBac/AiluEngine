#pragma once

#include "Framework/Common/AssetSystem.h"

namespace Ailu
{
    struct AssetSystemTestAccess final
    {
        static AssetRegistry &Registry(AssetSystem &system)
        {
            return system._asset_registry;
        }
    };
}
