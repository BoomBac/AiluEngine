#pragma once

#include "Assets/AssetCommon.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <thread>

namespace Ailu
{
    // Persistent type names retain legacy spellings independently of their runtime payload type.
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

    // All access belongs to the constructing owner thread. Pass returned values to workers as immutable task inputs.
    // Records own metadata only; aliases, URI lookup, child lists and reverse edges are derived indices over these records.
    class AILU_API AssetDatabase final
    {
    public:
        AssetDatabase();
        AssetDatabase(const AssetDatabase &) = delete;
        AssetDatabase &operator=(const AssetDatabase &) = delete;

        [[nodiscard]] std::optional<AssetRecord> Find(const Guid &guid) const;
        [[nodiscard]] std::optional<AssetRecord> Find(StringView uri) const;
        [[nodiscard]] Vector<AssetRecord> Query(const AssetQuery &query = {}) const;
        [[nodiscard]] Vector<AssetRecord> QueryDirectoryAssets(EAssetDomain domain, StringView directory_uri, bool recursive = false) const;
        void VisitTopLevel(const AssetQuery &query, const std::function<void(const AssetRecord &)> &visitor) const;
        [[nodiscard]] Guid CanonicalGuid(const Guid &guid) const;
        [[nodiscard]] Vector<Guid> Children(const Guid &owner_guid) const;
        [[nodiscard]] AssetDependencyQuery GetDependencies(const Guid &guid) const;
        [[nodiscard]] Vector<AssetDependency> GetDependents(const Guid &guid) const;
        [[nodiscard]] std::optional<AssetEditState> GetEditState(const Guid &guid) const;
        [[nodiscard]] u64 Size() const;
        [[nodiscard]] u64 Revision() const { CheckOwner(); return _revision; }
        [[nodiscard]] bool IsOwnerThread() const noexcept;

        AssetDatabaseResult Register(AssetRecord record);
        AssetDatabaseResult Update(AssetRecord record);
        AssetDatabaseResult Unregister(const Guid &guid);
        AssetDatabaseResult RegisterAlias(const Guid &alias, const Guid &canonical, const Guid &owner_guid, const Type *type);
        AssetDatabaseResult RemoveAlias(const Guid &alias);
        AssetDatabaseResult SetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state,
                                            String error = {}, Vector<AssetDependencyOrigin> origins = {});
        AssetDatabaseResult SetEditState(const Guid &guid, AssetEditState state);
        void Clear();

    private:
        friend class AssetSystem;
        friend class AssetEditor;
        void CheckOwner() const;
        Guid ResolveAlias(const Guid &guid) const;
        AssetDatabaseResult Validate(AssetRecord &record, bool updating) const;
        bool NormalizeDependencies(Vector<AssetDependency> &dependencies) const;
        bool NormalizeDependencyOrigins(Vector<AssetDependencyOrigin> &origins) const;
        void RemoveOutgoingDependencies(const Guid &guid);
        void AddOutgoingDependencies(const AssetRecord &record);
        void RemoveRecord(const Guid &guid);
        const String &RecordUri(const AssetRecord &record) const;

        std::thread::id _owner_thread;
        u64 _revision = 0u;
        std::map<Guid, AssetRecord> _records;
        std::map<String, Guid> _uri_to_guid;
        std::map<Guid, Guid> _aliases;
        std::map<Guid, std::set<Guid>> _aliases_by_child;
        std::map<Guid, std::set<Guid>> _children;
        std::map<Guid, std::map<Guid, EAssetDependencyType>> _dependents;
        std::map<Guid, AssetEditState> _edit_states;
    };
}
