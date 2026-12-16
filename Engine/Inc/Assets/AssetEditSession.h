#pragma once

#include "Assets/AssetLoadResultTypes.h"
#include "Assets/AssetResidency.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Types.h"
#include "Framework/Math/Guid.h"

namespace Ailu
{
    struct AssetEditPublication
    {
        u64 _revision = 0u;
        u64 _snapshot_revision = 0u;
    };

    struct AssetEditSession
    {
        Guid _guid = Guid::EmptyGuid();
        AssetResidencyPin _residency_pin;
        Ref<Object> _snapshot;
        Ref<Object> _working;
        Vector<SubAssetLoadResult> _sub_assets;
        u64 _edit_revision = 0u;
        u64 _snapshot_revision = 0u;
        u32 _slot_generation = 0u;
        bool _publishing = false;
    };
}
