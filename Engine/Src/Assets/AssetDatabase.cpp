#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Terrain/TerrainAsset.h"

#include "Framework/Common/Path.h"
#include "Framework/Core/StringEncoding.h"
#include "Objects/Type.h"
#include "Render/Material.h"

#include <algorithm>
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        AssetDatabaseResult Failure(const Guid &guid, const char *code, const char *message)
        {
            return {false, guid, code, message};
        }

        bool CompatibleType(const Type *requested, const Type *actual)
        {
            for (const Type *type = actual; type != nullptr; type = type->BaseType())
            {
                if (type == requested)
                {
                    return true;
                }
            }
            return requested == nullptr;
        }

        bool NormalizeUri(StringView uri, String &normalized, EAssetDomain &domain)
        {
            if (uri.find("://") == StringView::npos || !AssetStorage::NormalizeUri(uri, normalized))
            {
                return false;
            }
            domain = AssetStorage::GetDomain(normalized);
            const size_t scheme_end = normalized.find("://");
            return domain != EAssetDomain::kRuntime && scheme_end != String::npos && normalized.size() > scheme_end + 3u;
        }
    }

    const Type *FindAssetType(StringView type_name)
    {
        if (type_name.empty())
        {
            return nullptr;
        }
        if (type_name == "Ailu::Render::StandardMaterial")
        {
            return Render::Material::StaticType();
        }
        if (type_name == "Scene" || type_name == "Ailu::SceneManagement::Scene" || type_name == "Ailu::SceneAssetDocument")
        {
            return SceneAssetDocument::StaticType();
        }
        if (type_name == "TerrainAsset" || type_name == "Ailu::TerrainAsset")
        {
            return TerrainAsset::StaticType();
        }
        return Type::Find(String(type_name));
    }

    String AssetTypeName(const Type *type)
    {
        return type == SceneAssetDocument::StaticType() ? String("Ailu::SceneManagement::Scene") : type ? type->FullName() : String{};
    }

    u64 AssetEditState::MarkModified()
    {
        _revision = ++_next_revision;
        return _revision;
    }

    void AssetEditState::RestoreRevision(u64 revision)
    {
        _revision = revision;
        _next_revision = std::max(_next_revision, revision);
    }

    void AssetEditState::MarkSaved(u64 revision)
    {
        _saved_revision = revision;
        _next_revision = std::max(_next_revision, revision);
    }

    AssetDatabase::AssetDatabase() : _owner_thread(std::this_thread::get_id()) {}

    bool AssetDatabase::IsOwnerThread() const noexcept
    {
        return std::this_thread::get_id() == _owner_thread;
    }

    void AssetDatabase::CheckOwner() const
    {
        if (!IsOwnerThread())
        {
            throw std::logic_error("AssetDatabase access requires its owner thread; pass metadata copies to workers");
        }
    }

    Guid AssetDatabase::ResolveAlias(const Guid &guid) const
    {
        const auto alias = _aliases.find(guid);
        return alias != _aliases.end() ? alias->second : guid;
    }

    Guid AssetDatabase::CanonicalGuid(const Guid &guid) const
    {
        CheckOwner();
        const Guid canonical = ResolveAlias(guid);
        return _records.contains(canonical) ? canonical : Guid::EmptyGuid();
    }

    std::optional<AssetRecord> AssetDatabase::Find(const Guid &guid) const
    {
        const auto *record = FindRecord(guid);
        return record ? std::optional(*record) : std::nullopt;
    }

    const AssetRecord *AssetDatabase::FindRecord(const Guid &guid) const
    {
        CheckOwner();
        const auto record = _records.find(ResolveAlias(guid));
        return record != _records.end() ? &record->second : nullptr;
    }

    std::optional<AssetRecord> AssetDatabase::Find(StringView uri) const
    {
        CheckOwner();
        String normalized;
        EAssetDomain domain;
        if (!NormalizeUri(uri, normalized, domain))
        {
            return std::nullopt;
        }
        const auto found = _uri_to_guid.find(normalized);
        return found != _uri_to_guid.end() ? Find(found->second) : std::nullopt;
    }

    const String &AssetDatabase::RecordUri(const AssetRecord &record) const
    {
        if (record._sub_asset)
        {
            return _records.at(record._sub_asset->_owner_guid)._uri;
        }
        return record._uri;
    }

    Vector<AssetRecord> AssetDatabase::Query(const AssetQuery &query) const
    {
        CheckOwner();
        Vector<AssetRecord> records;
        for (const auto &[guid, record] : _records)
        {
            if ((query._domain && record._domain != *query._domain) || !CompatibleType(query._type, record._type) ||
                !RecordUri(record).starts_with(query._uri_prefix))
            {
                continue;
            }
            records.push_back(record);
        }
        std::sort(records.begin(), records.end(), [this](const AssetRecord &left, const AssetRecord &right)
        {
            const String &left_uri = RecordUri(left);
            const String &right_uri = RecordUri(right);
            return left_uri != right_uri ? left_uri < right_uri : left._guid < right._guid;
        });
        return records;
    }

    Vector<AssetRecord> AssetDatabase::QueryDirectoryAssets(EAssetDomain domain, StringView directory_uri, bool recursive) const
    {
        CheckOwner();
        Vector<AssetRecord> records;
        if (directory_uri.empty())
            return records;
        String prefix(directory_uri);
        if (prefix.back() != '/')
            prefix.push_back('/');
        for (auto it = _uri_to_guid.lower_bound(prefix); it != _uri_to_guid.end() && it->first.starts_with(prefix); ++it)
        {
            if (!recursive && it->first.find('/', prefix.size()) != String::npos)
                continue;
            const auto found = _records.find(it->second);
            if (found == _records.end() || found->second._domain != domain || found->second._sub_asset)
                continue;
            records.push_back(found->second);
        }
        return records;
    }

    void AssetDatabase::VisitTopLevel(const AssetQuery &query, const std::function<void(const AssetRecord &)> &visitor) const
    {
        CheckOwner();
        if (!visitor)
            return;
        auto it = query._uri_prefix.empty() ? _uri_to_guid.begin() : _uri_to_guid.lower_bound(query._uri_prefix);
        for (; it != _uri_to_guid.end(); ++it)
        {
            if (!query._uri_prefix.empty() && !it->first.starts_with(query._uri_prefix))
                break;
            const auto found = _records.find(it->second);
            if (found == _records.end())
                continue;
            const auto &record = found->second;
            if ((query._domain && record._domain != *query._domain) || !CompatibleType(query._type, record._type) || record._sub_asset)
                continue;
            visitor(record);
        }
    }

    Vector<Guid> AssetDatabase::Children(const Guid &owner_guid) const
    {
        CheckOwner();
        const auto found = _children.find(ResolveAlias(owner_guid));
        return found != _children.end() ? Vector<Guid>(found->second.begin(), found->second.end()) : Vector<Guid>{};
    }

    AssetDependencyQuery AssetDatabase::GetDependencies(const Guid &guid) const
    {
        const auto record = Find(guid);
        if (!record)
        {
            return {EAssetDependencyState::kError, {}, {}, "asset_not_found"};
        }
        return {record->_dependency_state, record->_dependencies, record->_dependency_origins, record->_dependency_error};
    }

    Vector<AssetDependency> AssetDatabase::GetDependents(const Guid &guid) const
    {
        CheckOwner();
        Vector<AssetDependency> dependencies;
        const auto found = _dependents.find(ResolveAlias(guid));
        if (found != _dependents.end())
        {
            for (const auto &[owner, type] : found->second)
            {
                dependencies.emplace_back(owner, type);
            }
        }
        return dependencies;
    }

    std::optional<AssetEditState> AssetDatabase::GetEditState(const Guid &guid) const
    {
        CheckOwner();
        const auto found = _edit_states.find(ResolveAlias(guid));
        return found != _edit_states.end() ? std::optional(found->second) : std::nullopt;
    }

    u64 AssetDatabase::Size() const
    {
        CheckOwner();
        return _records.size();
    }

    bool AssetDatabase::NormalizeDependencies(Vector<AssetDependency> &dependencies) const
    {
        std::map<Guid, EAssetDependencyType> merged;
        for (const auto &dependency : dependencies)
        {
            if (dependency._type != EAssetDependencyType::kRuntime && dependency._type != EAssetDependencyType::kBuild &&
                dependency._type != EAssetDependencyType::kBuildAndRuntime)
            {
                return false;
            }
            if (dependency._guid.IsEmpty())
            {
                continue;
            }
            const Guid guid = ResolveAlias(dependency._guid);
            const auto [found, inserted] = merged.emplace(guid, dependency._type);
            if (!inserted && found->second != dependency._type)
            {
                found->second = EAssetDependencyType::kBuildAndRuntime;
            }
        }
        dependencies.clear();
        dependencies.reserve(merged.size());
        for (const auto &[guid, type] : merged)
        {
            dependencies.emplace_back(guid, type);
        }
        return true;
    }

    bool AssetDatabase::NormalizeDependencyOrigins(Vector<AssetDependencyOrigin> &origins) const
    {
        for (auto &origin : origins)
        {
            if ((origin._guid.IsEmpty() && origin._uri.empty()) ||
                (origin._type != EAssetDependencyType::kRuntime && origin._type != EAssetDependencyType::kBuild &&
                 origin._type != EAssetDependencyType::kBuildAndRuntime))
                return false;
            if (!origin._guid.IsEmpty())
                origin._guid = ResolveAlias(origin._guid);
        }
        return true;
    }

    AssetDatabaseResult AssetDatabase::Validate(AssetRecord &record, bool updating) const
    {
        if (record._guid.IsEmpty() || record._type == nullptr || record._domain == EAssetDomain::kRuntime)
        {
            return Failure(record._guid, "invalid_record", "Persistent records require a GUID, type and persistent domain");
        }
        if (_aliases.contains(record._guid))
        {
            return Failure(record._guid, "guid_conflict", "The GUID is already a sub-asset alias");
        }
        const auto existing = _records.find(record._guid);
        if (!updating && existing != _records.end())
        {
            return Failure(record._guid, "guid_conflict", "The GUID is already registered");
        }
        if (updating && existing == _records.end())
        {
            return Failure(record._guid, "asset_not_found", "The GUID is not registered");
        }
        if (record._sub_asset)
        {
            WString validated;
            const auto owner = _records.find(record._sub_asset->_owner_guid);
            if (record._sub_asset->_local_id.find('\0') != String::npos || !Utf8ToWide(record._sub_asset->_local_id, validated))
            {
                return Failure(record._guid, "invalid_sub_asset", "A child local locator must be valid UTF-8 without embedded NUL");
            }
            if (!record._uri.empty() || record._sub_asset->_local_id.empty() || owner == _records.end() || owner->second._sub_asset ||
                owner->second._domain != record._domain || record._sub_asset->_owner_guid == record._guid)
            {
                return Failure(record._guid, "invalid_sub_asset", "A child requires its top-level owner, domain and local locator, with no URI");
            }
            const auto children = _children.find(record._sub_asset->_owner_guid);
            if (children != _children.end())
            {
                for (const auto &child : children->second)
                {
                    if (child != record._guid && _records.at(child)._sub_asset->_local_id == record._sub_asset->_local_id)
                    {
                        return Failure(record._guid, "locator_conflict", "The owner/local locator already belongs to another child GUID");
                    }
                }
            }
        }
        else
        {
            String normalized;
            EAssetDomain domain;
            if (!NormalizeUri(record._uri, normalized, domain) || domain != record._domain)
            {
                return Failure(record._guid, "invalid_uri", "The record URI must have a valid matching persistent domain");
            }
            record._uri = std::move(normalized);
            const auto uri = _uri_to_guid.find(record._uri);
            if (uri != _uri_to_guid.end() && uri->second != record._guid)
            {
                return Failure(record._guid, "uri_conflict", "The URI already belongs to another GUID");
            }
        }
        if (updating)
        {
            const auto &previous = existing->second._sub_asset;
            if (previous.has_value() != record._sub_asset.has_value() ||
                (previous && (previous->_owner_guid != record._sub_asset->_owner_guid || previous->_local_id != record._sub_asset->_local_id)))
            {
                return Failure(record._guid, "identity_conflict", "Update cannot change a child owner or stable local identity");
            }
        }
        if (record._dependency_state != EAssetDependencyState::kUnknown && record._dependency_state != EAssetDependencyState::kError &&
            record._dependency_state != EAssetDependencyState::kComplete)
        {
            return Failure(record._guid, "invalid_dependencies", "Invalid dependency completeness state");
        }
        if (record._dependency_state == EAssetDependencyState::kError && record._dependency_error.empty())
        {
            return Failure(record._guid, "invalid_dependencies", "Failed dependency extraction requires its diagnostic");
        }
        if (!NormalizeDependencies(record._dependencies))
        {
            return Failure(record._guid, "invalid_dependencies", "Invalid dependency type");
        }
        if (!NormalizeDependencyOrigins(record._dependency_origins))
            return Failure(record._guid, "invalid_dependencies", "Invalid dependency source origin");
        if (record._dependency_state != EAssetDependencyState::kError)
        {
            record._dependency_error.clear();
        }
        return {true, record._guid, {}, {}};
    }

    void AssetDatabase::RemoveOutgoingDependencies(const Guid &guid)
    {
        for (const auto &dependency : _records.at(guid)._dependencies)
        {
            const auto reverse = _dependents.find(dependency._guid);
            if (reverse == _dependents.end())
            {
                continue;
            }
            reverse->second.erase(guid);
            if (reverse->second.empty())
            {
                _dependents.erase(reverse);
            }
        }
    }

    void AssetDatabase::AddOutgoingDependencies(const AssetRecord &record)
    {
        for (const auto &dependency : record._dependencies)
        {
            _dependents[dependency._guid][record._guid] = dependency._type;
        }
    }

    AssetDatabaseResult AssetDatabase::Register(AssetRecord record)
    {
        CheckOwner();
        const auto result = Validate(record, false);
        if (!result)
        {
            return result;
        }
        const Guid guid = record._guid;
        if (record._sub_asset)
        {
            _children[record._sub_asset->_owner_guid].insert(guid);
        }
        else
        {
            _uri_to_guid.emplace(record._uri, guid);
        }
        const auto registered = _records.emplace(guid, std::move(record)).first;
        _edit_states.emplace(guid, AssetEditState{});
        AddOutgoingDependencies(registered->second);
        ++_revision;
        return result;
    }

    AssetDatabaseResult AssetDatabase::Update(AssetRecord record)
    {
        CheckOwner();
        const auto result = Validate(record, true);
        if (!result)
        {
            return result;
        }
        auto &previous = _records.at(record._guid);
        RemoveOutgoingDependencies(record._guid);
        if (!previous._sub_asset && previous._uri != record._uri)
        {
            _uri_to_guid.erase(previous._uri);
            _uri_to_guid.emplace(record._uri, record._guid);
        }
        previous = std::move(record);
        if (!previous._sub_asset)
        {
            for (const auto &child : Children(previous._guid))
            {
                _records.at(child)._domain = previous._domain;
            }
        }
        AddOutgoingDependencies(previous);
        ++_revision;
        return result;
    }

    void AssetDatabase::RemoveRecord(const Guid &guid)
    {
        const auto found = _records.find(guid);
        if (found == _records.end())
        {
            return;
        }
        RemoveOutgoingDependencies(guid);
        if (found->second._sub_asset)
        {
            const auto children = _children.find(found->second._sub_asset->_owner_guid);
            if (children != _children.end())
            {
                children->second.erase(guid);
                if (children->second.empty())
                {
                    _children.erase(children);
                }
            }
        }
        else
        {
            _uri_to_guid.erase(found->second._uri);
        }
        if (const auto aliases = _aliases_by_child.find(guid); aliases != _aliases_by_child.end())
        {
            for (const auto &alias : aliases->second)
                _aliases.erase(alias);
            _aliases_by_child.erase(aliases);
        }
        _edit_states.erase(guid);
        _records.erase(found);
        ++_revision;
    }

    AssetDatabaseResult AssetDatabase::Unregister(const Guid &guid)
    {
        CheckOwner();
        if (_aliases.contains(guid))
        {
            return RemoveAlias(guid);
        }
        if (!_records.contains(guid))
        {
            return Failure(guid, "asset_not_found", "The GUID is not registered");
        }
        for (const auto &child : Children(guid))
        {
            RemoveRecord(child);
        }
        RemoveRecord(guid);
        return {true, guid, {}, {}};
    }

    AssetDatabaseResult AssetDatabase::RegisterAlias(const Guid &alias, const Guid &canonical, const Guid &owner_guid, const Type *type)
    {
        CheckOwner();
        const Guid target = ResolveAlias(canonical);
        const auto record = _records.find(target);
        if (alias.IsEmpty() || alias == target || _records.contains(alias))
        {
            return Failure(alias, "guid_conflict", "An alias must have its own unused GUID");
        }
        if (record == _records.end() || !record->second._sub_asset || record->second._sub_asset->_owner_guid != owner_guid ||
            type == nullptr || !CompatibleType(type, record->second._type))
        {
            return Failure(alias, "invalid_alias", "An alias must resolve to a canonical child with the expected owner and type");
        }
        const auto existing = _aliases.find(alias);
        if (existing != _aliases.end())
        {
            return existing->second == target ? AssetDatabaseResult{true, target, {}, {}} : Failure(alias, "guid_conflict", "Alias GUID conflict");
        }
        _aliases_by_child[target].insert(alias);
        try
        {
            _aliases.emplace(alias, target);
        }
        catch (...)
        {
            _aliases_by_child[target].erase(alias);
            if (_aliases_by_child[target].empty())
                _aliases_by_child.erase(target);
            throw;
        }
        const auto reverse = _dependents.find(alias);
        if (reverse != _dependents.end())
        {
            const auto affected = reverse->second;
            for (const auto &[owner, type] : affected)
            {
                auto &dependent = _records.at(owner);
                RemoveOutgoingDependencies(owner);
                NormalizeDependencies(dependent._dependencies);
                for (auto &origin : dependent._dependency_origins)
                    if (origin._guid == alias)
                        origin._guid = target;
                AddOutgoingDependencies(dependent);
            }
        }
        ++_revision;
        return {true, target, {}, {}};
    }

    AssetDatabaseResult AssetDatabase::RemoveAlias(const Guid &alias)
    {
        CheckOwner();
        const auto found = _aliases.find(alias);
        if (found == _aliases.end())
            return Failure(alias, "alias_not_found", "The alias GUID is not registered");
        const auto reverse = _aliases_by_child.find(found->second);
        if (reverse != _aliases_by_child.end())
        {
            reverse->second.erase(alias);
            if (reverse->second.empty())
                _aliases_by_child.erase(reverse);
        }
        _aliases.erase(found);
        ++_revision;
        return {true, alias, {}, {}};
    }

    AssetDatabaseResult AssetDatabase::SetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state, String error,
                                                       Vector<AssetDependencyOrigin> origins)
    {
        auto record = Find(guid);
        if (!record)
        {
            return Failure(guid, "asset_not_found", "The GUID is not registered");
        }
        record->_dependencies = std::move(dependencies);
        record->_dependency_origins = std::move(origins);
        record->_dependency_state = state;
        record->_dependency_error = std::move(error);
        return Update(std::move(*record));
    }

    AssetDatabaseResult AssetDatabase::SetEditState(const Guid &guid, AssetEditState state)
    {
        CheckOwner();
        const Guid canonical = ResolveAlias(guid);
        if (!_records.contains(canonical))
        {
            return Failure(guid, "asset_not_found", "The GUID is not registered");
        }
        state._next_revision = std::max({state._next_revision, state._revision, state._saved_revision});
        _edit_states[canonical] = state;
        ++_revision;
        return {true, canonical, {}, {}};
    }

    void AssetDatabase::Clear()
    {
        CheckOwner();
        ++_revision;
        _records.clear();
        _uri_to_guid.clear();
        _aliases.clear();
        _aliases_by_child.clear();
        _children.clear();
        _dependents.clear();
        _edit_states.clear();
    }
}
