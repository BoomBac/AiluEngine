#pragma once

#include "Assets/AssetCommon.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu
{
    class SceneAssetDocument;
    class PrefabAssetDocument;
    class MeshAssetDocument;
    class SpriteAtlasAssetDocument;

    enum class EAssetReferenceKind : u8
    {
        kRuntimeRequired,
        kBuildInput,
        kOptionalRuntime,
    };

    struct AILU_API AssetReference
    {
        Guid _guid = Guid::EmptyGuid();
        // Target subasset owner, filled by catalog resolution; extraction preserves the authored GUID.
        Guid _owner_guid = Guid::EmptyGuid();
        EAssetReferenceKind _kind = EAssetReferenceKind::kRuntimeRequired;
        String _origin_field;
        EAssetDependencyType _dependency_type = EAssetDependencyType::kRuntime;
        // Unresolved source declarations keep their URI until the owner resolves Catalog metadata.
        String _uri;
        String _expected_type;
        // Transient existing-handler fallback policy only; never serialized as asset metadata.
        bool _allow_unresolved = false;
    };

    struct AILU_API AssetReferenceExtraction
    {
        Vector<AssetReference> _references;
        Vector<String> _errors;
    };

    // Worker-safe extraction from exact immutable input bytes; never consults Catalog, Registry or runtime Objects.
    // OptionalRuntime means OnDemand: retained by package closure, but not a prerequisite for constructing this asset.
    AILU_API AssetReferenceExtraction ExtractAssetDocumentReferences(StringView type_name, StringView document_text);
    AILU_API AssetReferenceExtraction ExtractScriptAssetReferences(StringView source);

    struct AILU_API SubAssetMetadata
    {
        Guid _guid = Guid::EmptyGuid();
        String _local_id;
        String _name;
        String _type;
        u16 _slot = 0u;
        Vector<Guid> _legacy_aliases;
        Vector<String> _source_inputs;
    };

    struct AILU_API SubAssetExtraction
    {
        Vector<SubAssetMetadata> _sub_assets;
        Vector<String> _errors;
        bool _missing_embedded_manifest = false;
    };

    // Pure CPU extraction from immutable documents. Includes declared header dependencies and typed resource fields;
    // keeps distinct field origins and authored subasset identities, and never resolves/loads an asset or scans entity GUIDs.
    AILU_API Vector<AssetReference> ExtractSceneAssetReferences(const SceneAssetDocument &document);
    AILU_API Vector<AssetReference> ExtractPrefabAssetReferences(const PrefabAssetDocument &document);
    AILU_API SubAssetExtraction ExtractMeshSubAssets(const Guid &owner_guid, const MeshAssetDocument &document);
    AILU_API SubAssetExtraction ExtractSpriteAtlasSubAssets(const Guid &owner_guid, const SpriteAtlasAssetDocument &document);
}
