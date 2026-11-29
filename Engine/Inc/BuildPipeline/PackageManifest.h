#pragma once

#include "Assets/AssetArtifact.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "BuildPipeline/PackageVerification.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu::Build
{
    class IBuildReporter;

    struct AILU_API PackageFileRecord
    {
        String _path;
        String _role;
        u64 _size = 0u;
        String _hash;
    };

    struct AILU_API PackageAssetRecord
    {
        Guid _guid = Guid::EmptyGuid();
        EAssetDomain _domain = EAssetDomain::kProject;
        String _type;
        WString _logical_path;
        String _payload;
        String _format = "document-v1";
        String _cook_key;
        AssetArtifactKey _artifact_key;
        bool _has_artifact_key = false;
        u64 _size = 0u;
        String _hash;
        Vector<PackageFileRecord> _files;
    };

    struct AILU_API PackageSubAssetRecord
    {
        Guid _guid = Guid::EmptyGuid();
        Guid _owner_guid = Guid::EmptyGuid();
        String _type;
        String _selector;
    };

    struct AILU_API PackageShaderVariant
    {
        String _name;
        u32 _type = 0;
        u32 _index = 0;
        u32 _variant = 0;
        u64 _artifact_key = 0;
        PackageFileRecord _file;
    };

    struct AILU_API PackageShaderRecord
    {
        String _logical_path;
        PackageFileRecord _metadata;
        Vector<PackageShaderVariant> _variants;
    };

    struct AILU_API PackagePsoRecipeRecord
    {
        PackageFileRecord _file;
        u32 _record_count = 0u;
    };

    struct AILU_API PackageManifest
    {
        u32 _version = 1u;
        String _build_id;
        // Optional for legacy manifest v1. Empty means runtime-suite provenance is unknown.
        String _runtime_suite_id;
        String _platform = "windows_x64";
        Guid _startup_scene_guid = Guid::EmptyGuid();
        bool _strict_shaders = false;
        Vector<PackageShaderRecord> _shaders;
        bool _has_pso_recipe = false;
        String _pso_recipe_warning;
        PackagePsoRecipeRecord _pso_recipe;
        Vector<PackageAssetRecord> _assets;
        Vector<PackageSubAssetRecord> _sub_assets;
        Vector<PackageFileRecord> _runtime_support_files;
    };

    enum class EPackageManifestValidationMode : u8
    {
        kStrict,
        kRuntimeFast
    };

    class AILU_API PackageManifestReader final
    {
    public:
        // Compatibility overload: Build/Verify use strict file validation by default.
        static bool Load(const WString &manifest_path, const WString &data_root,
                         PackageManifest &manifest, String &error, bool allow_invalid_optional_recipe = false);
        // RuntimeFast keeps structural, path and file-existence validation but skips full content hashing.
        static bool Load(const WString &manifest_path, const WString &data_root,
                         PackageManifest &manifest, String &error, EPackageManifestValidationMode validation_mode,
                         bool allow_invalid_optional_recipe = false);
        static bool IsSafeDataPath(const String &relative_path);
        static String HashFile(const WString &path, u64 *size = nullptr);
        static WString ResolveDataPath(const WString &data_root, const String &relative_path);
    };

    struct AILU_API PackageBuildRequest
    {
        WString _project_file_path;
        String _profile_name;
        WString _engine_asset_root;
        WString _player_path;
        WString _engine_config_path;
        WString _output_directory;
        String _build_id;
        bool _force_rebuild = false;
        IBuildReporter *_reporter = nullptr;
    };

    struct AILU_API PackageBuildResult
    {
        bool _success = false;
        PackageVerificationResult _verification;
        WString _package_path;
        WString _manifest_path;
        WString _stage_plan_path;
        WString _build_info_path;
        u32 _staged_file_count = 0u;
        u32 _asset_count = 0u;
        u32 _cook_cache_hit_count = 0u;
        bool _cook_success = false;
        u32 _cook_rebuilt_count = 0u;
        u32 _cook_compatibility_count = 0u;
        WString _cook_report_path;
        Vector<BuildDiagnostic> _diagnostics;
    };

    class AILU_API PackageBuilder final
    {
    public:
        static PackageBuildResult Execute(const PackageBuildRequest &request);
    };
}
