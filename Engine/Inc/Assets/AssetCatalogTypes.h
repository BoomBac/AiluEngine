#pragma once

#include "Assets/AssetCommon.h"

#include <optional>

namespace Ailu
{
    AILU_API const Type *FindAssetType(StringView type_name);
    AILU_API String AssetTypeName(const Type *type);

    AILU_API const Type *FindAssetType(StringView type_name);
    AILU_API String AssetTypeName(const Type *type);

    struct SubAssetLocation
    {
        Guid _owner_guid = Guid::EmptyGuid();
        String _local_id;
    };

    struct AssetRecord
    {
        Guid _guid = Guid::EmptyGuid();
        String _uri;
        String _name;
        const Type *_type = nullptr;
        EAssetDomain _domain = EAssetDomain::kProject;
        String _source_reference;
        Vector<AssetDependency> _dependencies;
        Vector<AssetDependencyOrigin> _dependency_origins;
        EAssetDependencyState _dependency_state = EAssetDependencyState::kUnknown;
        String _dependency_error;
        std::optional<SubAssetLocation> _sub_asset;
    };

    struct AssetQuery
    {
        std::optional<EAssetDomain> _domain;
        const Type *_type = nullptr;
        String _uri_prefix;
    };

    struct AILU_API AssetEditState
    {
        u64 _revision = 0u;
        u64 _saved_revision = 0u;
        u64 _next_revision = 0u;
        [[nodiscard]] bool IsDirty() const { return _revision != _saved_revision; }
        u64 MarkModified();
        void RestoreRevision(u64 revision);
        void MarkSaved(u64 revision);
    };

    struct AssetDependencyQuery
    {
        EAssetDependencyState _state = EAssetDependencyState::kUnknown;
        Vector<AssetDependency> _dependencies;
        Vector<AssetDependencyOrigin> _origins;
        String _error;
    };

    struct AssetDatabaseResult
    {
        bool _success = false;
        Guid _guid = Guid::EmptyGuid();
        String _code;
        String _message;
        explicit operator bool() const { return _success; }
    };
}
