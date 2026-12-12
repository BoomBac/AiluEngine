#pragma once

#include "Assets/AssetArtifact.h"
#include "Framework/Core/Containers/Map.h"

#include <filesystem>
#include <mutex>
#include <span>

namespace Ailu
{
    class AILU_API DerivedDataCache final
    {
    public:
        explicit DerivedDataCache(WString library_root);

        bool TryLoad(const Guid &asset_guid, const AssetArtifactKey &key, Vector<u8> &out_data) const;
        bool Store(const Guid &asset_guid, const AssetArtifactKey &key, std::span<const u8> data) const;
        bool RemoveArtifacts(const Guid &asset_guid) const;
        bool RemoveArtifacts(std::span<const Guid> asset_guids) const;
        bool RemoveOrphanArtifacts(const Vector<Guid> &live_asset_guids) const;

        [[nodiscard]] WString GetArtifactPath(const Guid &asset_guid, const AssetArtifactKey &key) const;

    private:
        bool EnsureIndexBuiltLocked() const;

        WString _artifact_root;
        mutable std::mutex _index_mutex;
        mutable bool _index_built = false;
        mutable u64 _store_epoch = 0u;
        mutable HashMap<WString, Vector<std::filesystem::path>> _artifacts_by_guid;
    };
}
