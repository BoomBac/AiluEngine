#pragma once

#include "Assets/AssetCommon.h"
#include "Framework/Core/Containers/Vector.h"
#include <map>

namespace Ailu
{
    namespace Build { struct PackageManifest; }
    class DerivedDataCache;

    struct RuntimeCookedPayload
    {
        Path _path;
        AssetArtifactKey _artifact_key;
        EAssetArtifactType _type = EAssetArtifactType::kUnknown;
    };

    struct ResourceMgrProjectMountConfig
    {
        Path _project_root;
        Path _project_asset_root;
        Path _project_library_root;
        Path _project_database_path;
        Path _cache_root;
        Path _fallback_cache_root;
        bool _read_only = false;
    };

    struct ResourceMgrInitConfig
    {
        Path _engine_root;
        Path _editor_root;
        Path _project_root;
        Path _project_asset_root;
        Path _project_library_root;
        Path _project_database_path;
        Path _cache_root;
        Path _runtime_manifest_path;
        bool _mount_project = false;
        bool _mount_editor = true;
        bool _read_only = false;
        bool _cpu_only = false;
        bool _validate_builtin_roots = true;
        const Build::PackageManifest *_runtime_manifest = nullptr;
        Path _runtime_manifest_data_root;
    };

    struct AssetMount
    {
        EAssetDomain _domain = EAssetDomain::kEngine;
        String _scheme;
        Path _asset_root;
        Path _database_path;
        bool _read_only = true;
    };

    // Filesystem locations only. Runtime Objects and asset identity records belong to their respective owners.
    class AILU_API AssetStorage final
    {
    public:
        AssetStorage();
        ~AssetStorage();
        AssetStorage(const AssetStorage &) = delete;
        AssetStorage &operator=(const AssetStorage &) = delete;
        bool Configure(const ResourceMgrInitConfig &config, String &error);
        bool MountProject(const ResourceMgrProjectMountConfig &config, String &error);
        void UnmountProject(const Path &fallback_cache_root = {});
        void Clear();
        const Vector<AssetMount> &Mounts() const { return _mounts; }
        const AssetMount *FindMount(EAssetDomain domain) const;
        const Path &Root(EAssetDomain domain) const;
        const Path &ProjectRoot() const { return _project_root; }
        const Path &ProjectLibraryRoot() const { return _project_library_root; }
        const Path &ManifestPath() const { return _manifest_path; }
        bool IsReadOnly(EAssetDomain domain) const;
        u64 MountEpoch() const { return _mount_epoch; }
        DerivedDataCache *Cache() const { return _cache.get(); }
        static bool NormalizeUri(StringView input, String &out_uri, EAssetDomain default_domain = EAssetDomain::kEngine);
        static EAssetDomain GetDomain(StringView uri, EAssetDomain default_domain = EAssetDomain::kEngine);
        bool Resolve(StringView input, Path &out_path, EAssetDomain default_domain = EAssetDomain::kEngine) const;
        Path ResolvePath(const String &input) const;
        String GetUri(const Path &path) const;
        void SetCookedPayload(const Guid &guid, RuntimeCookedPayload payload);
        bool FindCookedPayload(const Guid &guid, RuntimeCookedPayload &out_payload) const;
        void ClearCookedPayloads() { _cooked_payloads.clear(); }
        size_t CookedPayloadCount() const { return _cooked_payloads.size(); }

    private:
        Vector<AssetMount> _mounts;
        Path _project_root;
        Path _project_library_root;
        Path _manifest_path;
        Scope<DerivedDataCache> _cache;
        std::map<Guid, RuntimeCookedPayload> _cooked_payloads;
        u64 _mount_epoch = 0u;
        bool _cpu_only = false;
    };
}
