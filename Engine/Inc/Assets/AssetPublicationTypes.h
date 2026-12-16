#pragma once

#include "Assets/AssetHandle.h"

#include <functional>
#include <span>

namespace Ailu
{
    struct AILU_API AssetPublishedEvent
    {
        AssetHandleBase _asset;
        Guid _guid = Guid::EmptyGuid();
        EAssetLoadState _state = EAssetLoadState::kUnloaded;
        u64 _old_revision = 0u;
        u64 _new_revision = 0u;
        u64 _batch_revision = 0u;
        EAssetUpdateReason _reason = EAssetUpdateReason::kInitialLoad;
    };

    using AssetPublishedListener = std::function<void(const AssetPublishedEvent &)>;
    using AssetPublishedGroupListener = std::function<void(std::span<const AssetPublishedEvent>)>;
}
