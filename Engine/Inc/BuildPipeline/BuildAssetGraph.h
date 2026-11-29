#pragma once

#include "Assets/AssetCommon.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Guid.h"
#include "Framework/Script/ScriptDeclarations.h"

namespace Ailu::Build
{
    enum class EBuildReferenceKind : u8
    {
        kRuntimeRequired,
        kBuildInput,
        kOptionalRuntime,
    };

    struct AILU_API BuildAssetReference
    {
        Guid _guid = Guid::EmptyGuid();
        Guid _owner_guid = Guid::EmptyGuid();
        EBuildReferenceKind _kind = EBuildReferenceKind::kRuntimeRequired;
        String _origin_field;
    };

    struct AILU_API BuildEmbeddedMaterial
    {
        Guid _guid = Guid::EmptyGuid();
        String _local_id;
        u16 _slot = 0u;
        String _name;
        Vector<WString> _texture_paths;
    };

    struct AILU_API BuildAssetNode
    {
        Guid _guid = Guid::EmptyGuid();
        EAssetDomain _domain = EAssetDomain::kProject;
        String _type;
        WString _logical_path;
        bool _package_required = true;
        Vector<BuildAssetReference> _references;
        Vector<WString> _build_inputs;
        Vector<Guid> _sub_asset_guids;
        Vector<BuildEmbeddedMaterial> _embedded_materials;
        String _resource_reference_mode = "closed";
        Vector<ScriptResourceDeclaration> _script_resources;
        Vector<ScriptDeclarationDiagnostic> _script_declaration_diagnostics;
    };

    enum class EBuildDiagnosticSeverity : u8
    {
        kWarning,
        kError,
    };

    struct AILU_API BuildDiagnostic
    {
        String _code;
        EBuildDiagnosticSeverity _severity = EBuildDiagnosticSeverity::kError;
        Guid _asset_guid = Guid::EmptyGuid();
        WString _source;
        Vector<String> _reference_chain;
        String _message;
    };

    struct AILU_API BuildProfile
    {
        u32 _version = 0u;
        String _name;
        String _platform;
        String _configuration;
        Vector<WString> _scenes;
        Vector<WString> _additional_assets;
        WString _startup_scene_override;
        String _dynamic_reference_policy;
        String _package_format;
        String _shader_policy;
    };

    AILU_API WString NormalizeStartupSceneUri(const WString &startup_scene, const WString &asset_directory);

    struct AILU_API BuildGraphRequest
    {
        WString _project_file_path;
        String _profile_name;
        WString _engine_asset_root;
        WString _output_directory;
    };

    struct AILU_API BuildGraphStats
    {
        u32 _root_count = 0u;
        u32 _asset_count = 0u;
        u32 _build_input_count = 0u;
        u32 _sub_asset_count = 0u;
        u32 _missing_count = 0u;
    };

    struct AILU_API BuildGraphResult
    {
        bool _success = false;
        BuildProfile _profile;
        BuildGraphStats _stats;
        String _graph_hash;
        Vector<BuildAssetNode> _nodes;
        Vector<BuildDiagnostic> _diagnostics;
        WString _graph_path;
        WString _dependency_report_path;
    };

    class AILU_API BuildAssetGraphCollector final
    {
    public:
        static BuildGraphResult Collect(const BuildGraphRequest &request);
        // Read persisted references and current Script source declarations. Raw Script URI/GUIDs need caller-owned registry resolution; Lua is never executed.
        static bool CollectDocumentReferences(const WString &document_path, BuildAssetNode &node, Vector<BuildDiagnostic> &diagnostics);
        static bool WriteReports(const BuildGraphRequest &request, BuildGraphResult &result);
    };
}
