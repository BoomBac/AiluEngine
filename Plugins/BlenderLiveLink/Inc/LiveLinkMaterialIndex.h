#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Ailu::LiveLinkMaterialIndex
{
    using ObjectMaterials = std::unordered_map<std::string, std::vector<std::string>>;
    using MaterialUsers = std::unordered_map<std::string, std::unordered_set<std::string>>;

    inline void RemoveUser(MaterialUsers &material_users, const std::string &material_guid, const std::string &object_guid) noexcept
    {
        const auto users = material_users.find(material_guid);
        if (users == material_users.end())
            return;
        users->second.erase(object_guid);
        if (users->second.empty())
            material_users.erase(users);
    }

    // The original slot vector remains sparse and ordered; only reverse edges use unique nonempty source identities.
    inline void UpdateObjectMaterialGuids(ObjectMaterials &object_material_guids, MaterialUsers &material_users,
                                          const std::string &object_guid, std::vector<std::string> new_guids)
    {
        const auto previous = object_material_guids.find(object_guid);
        if (previous != object_material_guids.end() && previous->second == new_guids)
            return;
        std::unordered_set<std::string> old_unique;
        if (previous != object_material_guids.end())
        {
            for (const auto &guid : previous->second)
            {
                if (!guid.empty())
                    old_unique.insert(guid);
            }
        }
        std::unordered_set<std::string> new_unique;
        for (const auto &guid : new_guids)
        {
            if (!guid.empty())
                new_unique.insert(guid);
        }
        try
        {
            for (const auto &guid : new_unique)
            {
                if (!old_unique.contains(guid))
                    material_users[guid].insert(object_guid);
            }
            // Existing vector move assignment is noexcept; a failed new map insertion has no forward-table effect.
            object_material_guids.insert_or_assign(object_guid, std::move(new_guids));
        }
        catch (...)
        {
            // Allocation failure may have left an empty newly-created bucket; rollback every proposed new edge.
            for (const auto &guid : new_unique)
            {
                if (!old_unique.contains(guid))
                    RemoveUser(material_users, guid, object_guid);
            }
            throw;
        }
        for (const auto &guid : old_unique)
        {
            if (!new_unique.contains(guid))
                RemoveUser(material_users, guid, object_guid);
        }
    }

    inline void RemoveObjectMaterialGuids(ObjectMaterials &object_material_guids, MaterialUsers &material_users,
                                          const std::string &object_guid) noexcept
    {
        const auto previous = object_material_guids.find(object_guid);
        if (previous == object_material_guids.end())
            return;
        // No allocation in delete/prune paths. Duplicate slots only make later idempotent lookups; one edge is removed.
        for (const auto &guid : previous->second)
        {
            if (!guid.empty())
                RemoveUser(material_users, guid, object_guid);
        }
        object_material_guids.erase(previous);
    }

    inline void ClearObjectMaterialGuids(ObjectMaterials &object_material_guids, MaterialUsers &material_users) noexcept
    {
        object_material_guids.clear();
        material_users.clear();
    }
}
