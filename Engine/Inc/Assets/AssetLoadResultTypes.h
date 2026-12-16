#pragma once

#include "Assets/AssetDependency.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/String.h"
#include "Framework/Math/Guid.h"

namespace Ailu
{
    class Object;

    struct SubAssetLoadResult
    {
        Guid _guid = Guid::EmptyGuid();
        String _local_id;
        String _name;
        Vector<Guid> _aliases;
        Vector<AssetDependency> _dependencies;
        Ref<Object> _object;
    };
}
