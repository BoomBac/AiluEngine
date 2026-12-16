#pragma once

#include "Assets/AssetCommon.h"

namespace Ailu
{
    namespace Build { struct PackageManifest; }

    struct RuntimeCookedPayload
    {
        Path _path;
        AssetArtifactKey _artifact_key;
        EAssetArtifactType _type = EAssetArtifactType::kUnknown;
    };

    struct AssetSystemProjectMountConfig
    {
        Path _project_root;
        Path _project_asset_root;
        Path _project_library_root;
        Path _project_database_path;
        Path _cache_root;
        Path _fallback_cache_root;
        bool _read_only = false;
    };

    struct AssetSystemInitConfig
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
}
