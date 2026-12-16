#pragma once

#include "Framework/Common/AssetSystem.h"
#include "Src/Assets/AssetSystemImpl.h"

namespace Ailu
{
    struct AssetSystemTestAccess final
    {
        static AssetRegistry &Registry(AssetSystem &system)
        {
            return system._impl->_asset_registry;
        }
    };
}
