#include "Assets/EmbeddedMaterialIdentity.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Objects/JsonArchive.h"
#include <filesystem>
#include <algorithm>
#include <set>

namespace Ailu
{
    bool ResolveEmbeddedMaterialIdentities(Vector<Render::Mesh::ImportedMaterialInfo> &materials,
        const Vector<MeshEmbeddedMaterialDocument> &persisted, bool has_source_identity, String &error)
    {
        error.clear();
        auto resolved = materials;
        Vector<Vector<size_t>> groups;
        for (size_t index = 0; index < resolved.size(); ++index)
        {
            if (!resolved[index]._asset_guid.IsEmpty()) continue;
            auto group = std::find_if(groups.begin(), groups.end(), [&](const auto &indices)
            {
                const auto &first = resolved[indices.front()];
                if (resolved[index]._source_id != 0u) return resolved[index]._source_id == first._source_id;
                return first._source_id == 0u && resolved[index]._binding_key == first._binding_key &&
                       Render::GetImportedMaterialLocalId(resolved[index]) == Render::GetImportedMaterialLocalId(first);
            });
            if (group == groups.end()) groups.push_back({index});
            else group->push_back(index);
        }
        std::set<String> claimed;
        Vector<size_t> unmatched;
        for (size_t group_index = 0; group_index < groups.size(); ++group_index)
        {
            auto &material = resolved[groups[group_index].front()];
            const MeshEmbeddedMaterialDocument *match = nullptr;
            const auto select = [&](const auto &predicate) -> bool
            {
                Vector<const MeshEmbeddedMaterialDocument *> candidates;
                for (const auto &entry : persisted)
                    if (predicate(entry)) candidates.push_back(&entry);
                if (candidates.size() == 1u) match = candidates.front();
                return candidates.size() <= 1u;
            };
            bool unambiguous = true;
            if (has_source_identity && material._source_id != 0u)
                unambiguous = select([&](const auto &entry) { return entry._source_id == material._source_id; });
            if (unambiguous && match == nullptr && !material._local_id.empty())
                unambiguous = select([&](const auto &entry) { return entry._local_id == material._local_id; });
            if (unambiguous && match == nullptr && !material._binding_key.empty())
                unambiguous = select([&](const auto &entry)
                { return entry._name == material._name && entry._binding_key == material._binding_key; });
            if (unambiguous && match == nullptr)
            {
                const auto name_count = std::count_if(groups.begin(), groups.end(), [&](const auto &group)
                { return resolved[group.front()]._name == material._name; });
                const auto old_name_count = std::count_if(persisted.begin(), persisted.end(), [&](const auto &entry)
                { return entry._name == material._name; });
                if (old_name_count != 0u && name_count != 1u) unambiguous = false;
                else unambiguous = select([&](const auto &entry) { return entry._name == material._name; });
            }
            if (unambiguous && match == nullptr && !material._binding_key.empty())
            {
                const auto binding_count = std::count_if(groups.begin(), groups.end(), [&](const auto &group)
                { return resolved[group.front()]._binding_key == material._binding_key; });
                if (binding_count == 1u)
                    unambiguous = select([&](const auto &entry)
                    { return entry._binding_key == material._binding_key; });
            }
            if (!unambiguous || (match != nullptr &&
                (match->_local_id.empty() || !claimed.emplace(match->_local_id).second)))
            {
                error = "Ambiguous embedded material identity: " + material._name;
                return false;
            }
            if (match != nullptr)
            {
                for (const auto index : groups[group_index])
                {
                    resolved[index]._local_id = match->_local_id;
                    resolved[index]._legacy_slots = match->_legacy_slots;
                    if (!has_source_identity && resolved[index]._legacy_slots.empty())
                        resolved[index]._legacy_slots.emplace_back(match->_slot);
                }
            }
            else unmatched.emplace_back(group_index);
        }
        if (!unmatched.empty() && claimed.size() != persisted.size())
        {
            error = "Unmatched old and new embedded materials; explicit identity mapping is required";
            return false;
        }
        for (const auto group_index : unmatched)
        {
            auto &material = resolved[groups[group_index].front()];
            const String local_id = material._local_id.empty() ? Guid::Generate().ToString() : material._local_id;
            if (!claimed.emplace(local_id).second)
            {
                error = "Duplicate embedded material local ID: " + local_id;
                return false;
            }
            for (const auto index : groups[group_index]) resolved[index]._local_id = local_id;
        }
        std::map<u16, String> aliases;
        for (const auto &material : resolved)
            for (const auto slot : material._legacy_slots)
            {
                const auto [entry, inserted] = aliases.emplace(slot, material._local_id);
                if (!inserted && entry->second != material._local_id)
                {
                    error = "Legacy material slot alias is owned by more than one local ID";
                    return false;
                }
            }
        materials = std::move(resolved);
        return true;
    }

    bool ResolveEmbeddedMaterialIdentitiesForDocument(Render::Mesh &mesh, const Path &document_path, String &error)
    {
        MeshAssetDocument previous;
        if (std::filesystem::exists(document_path))
        {
            JsonArchive archive;
            archive.Load(document_path);
            if (!archive.IsLoaded())
            {
                error = "Cannot read existing mesh document for identity reconciliation";
                return false;
            }
            archive >> previous;
            if (previous._material_identity_version > 1u)
            {
                error = "Unsupported embedded material identity version";
                return false;
            }
        }
        return ResolveEmbeddedMaterialIdentities(mesh.GetMutableCacheMaterials(), previous._embedded_materials,
                                                previous._material_identity_version >= 1u, error);
    }
}
