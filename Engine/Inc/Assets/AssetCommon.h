#pragma once
#include "Framework/Common/Path.h"
#include "AssetArtifact.h"
#include "Assets/AssetResidency.h"
#include "Framework/Math/Guid.h"
#include "Framework/Core/ReflectionMacros.h"
#include <optional>
#include <span>
#include <utility>
#include "generated/AssetCommon.gen.h"

namespace Ailu
{
    AENUM()
    enum class EAssetDomain
    {
        kEngine,
        kEditor,
        kProject,
        kRuntime
    };

    AENUM()
    enum class EAssetDependencyType : u8
    {
        // Runtime references resolve through handles. A dependency publish does not invalidate
        // this asset's artifact or force a reload of its runtime snapshot.
        kRuntime,
        // The dependency participates in artifact generation, but does not require a runtime refresh.
        kBuild,
        // The dependency participates in both artifact generation and runtime cache validation.
        kBuildAndRuntime,
    };

    class FArchive;

    ASTRUCT()
    struct AILU_API AssetDependency
    {
        GENERATED_BODY()
        AssetDependency() = default;
        // Old document names are accepted only while reading; reflection and serialization use canonical values.
        void Deserialize(FArchive &archive);
        AssetDependency(Guid guid, EAssetDependencyType type) : _guid(guid), _type(type) {}

    public:
        APROPERTY()
        Guid _guid = Guid::EmptyGuid();

        APROPERTY()
        EAssetDependencyType _type = EAssetDependencyType::kRuntime;
    };

    // Transient source metadata for one field occurrence; never part of the persisted AssetDependency schema.
    struct AssetDependencyOrigin
    {
        Guid _guid = Guid::EmptyGuid();
        String _uri;
        EAssetDependencyType _type = EAssetDependencyType::kRuntime;
        String _field;
    };

    enum class EAssetDependencyState : u8
    {
        kUnknown,
        kError,
        kComplete
    };

    enum class EAssetArtifactLookupResult : u8
    {
        kNotAttempted,
        kHit,
        kMiss
    };

    using AssetPath = String;

    class Object;
    class AssetSystem;
    class AssetStorage;
    class AssetDatabase;
    class AssetRegistry;
    struct AssetRecord;
    struct ImportSetting;
    class DerivedDataCache;

    struct SubAssetLoadResult
    {
        Guid _guid = Guid::EmptyGuid();
        String _local_id;
        String _name;
        Vector<Guid> _aliases;
        Vector<AssetDependency> _dependencies;
        Ref<Object> _object;
    };

    struct AILU_API AssetLoadResult
    {
        Ref<Object> _object;
        Ref<AssetVersionResidency> _residency;
        Guid _document_guid = Guid::EmptyGuid();
        String _document_type;
        String _name;
        String _source_reference;
        AssetArtifactKey _artifact_key;
        Vector<AssetDependency> _dependencies;
        Vector<AssetDependencyOrigin> _dependency_origins;
        EAssetDependencyState _dependency_state = EAssetDependencyState::kUnknown;
        Vector<SubAssetLoadResult> _sub_assets;
        Ref<const ImportSetting> _import_setting;
        String _error;
        EAssetArtifactLookupResult _artifact_lookup = EAssetArtifactLookupResult::kNotAttempted;
        explicit operator bool() const { return _object != nullptr && _error.empty(); }
    };

    struct AILU_API AssetPrepareContext
    {
        // Points into task-owned immutable metadata; the coordinator drains tasks before cache teardown.
        const AssetRecord *_record = nullptr;
        Path _system_path;
        String _document_text;
        Vector<std::pair<String, Path>> _mount_roots;
        DerivedDataCache *_derived_data_cache = nullptr;
        Path _runtime_payload_path;
        AssetArtifactKey _runtime_artifact_key;
        bool _has_runtime_payload = false;
        bool _force_reimport = false;
        Path ResolvePath(StringView source) const;
    };

    struct AILU_API AssetPreparedData
    {
        virtual ~AssetPreparedData() = default;
        String _document_text;
        String _source_text;
        String _error;
        u64 _worker_thread_id = 0u;
        u64 _prepared_payload_bytes = 0u;
        String _payload_kind = "document";
        EAssetArtifactLookupResult _artifact_lookup = EAssetArtifactLookupResult::kNotAttempted;
    };

    struct AssetDependencySnapshot
    {
        Guid _guid = Guid::EmptyGuid();
        Ref<Object> _object;
    };

    struct AILU_API AssetLoadContext
    {
        const AssetRecord *_record = nullptr;
        const AssetStorage *_storage = nullptr;
        AssetSystem *_resource_mgr = nullptr;
        Ref<const AssetPreparedData> _prepared;
        std::span<const AssetDependencySnapshot> _dependencies;
        template<typename T> Ref<T> ResolveDependency(const Guid &guid) const
        {
            for (const auto &dependency : _dependencies)
            {
                if (dependency._guid == guid)
                    return std::dynamic_pointer_cast<T>(dependency._object);
            }
            return nullptr;
        }
        Path _system_path;
        const ImportSetting *_import_setting = nullptr;
        DerivedDataCache *_derived_data_cache = nullptr;
        Path _runtime_payload_path;
        AssetArtifactKey _runtime_artifact_key;
        bool _has_runtime_payload = false;
        bool _force_reimport = false;
    };

    struct AILU_API AssetSaveContext
    {
        const AssetRecord *_record = nullptr;
        Ref<const Object> _snapshot;
        const AssetStorage *_storage = nullptr;
        const AssetDatabase *_database = nullptr;
        const AssetRegistry *_registry = nullptr;
        std::span<const SubAssetLoadResult> _sub_assets;
        const ImportSetting *_import_setting = nullptr;
        Path _system_path;
        bool _metadata_only = false;
    };

    struct AssetSaveSidecar
    {
        String _uri;
        Vector<u8> _bytes;
    };

    struct AILU_API AssetSaveResult
    {
        String _document;
        String _source_reference;
        Vector<AssetDependency> _dependencies;
        EAssetDependencyState _dependency_state = EAssetDependencyState::kUnknown;
        std::optional<Vector<u8>> _mesh_sidecar;
        // Immutable content-addressed native sources are committed before the document referencing them.
        Vector<AssetSaveSidecar> _native_sidecars;
        String _error;
        explicit operator bool() const { return !_document.empty() && _error.empty(); }
    };

    class AILU_API IAssetHandler
    {
    public:
        virtual ~IAssetHandler() = default;
        virtual const Type *AssetType() const = 0;
        virtual Ref<AssetPreparedData> Prepare(const AssetPrepareContext &context);
        virtual AssetLoadResult Load(const AssetLoadContext &context) = 0;
        virtual AssetSaveResult Save(const AssetSaveContext &context) = 0;
    };

    inline constexpr u32 kSerializedAssetDocumentVersion = 1u;
}
