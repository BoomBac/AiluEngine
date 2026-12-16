#include "../Plugins/BlenderLiveLink/Inc/LiveLinkMaterialIndex.h"
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <new>
#include <stdexcept>

namespace
{
    std::ptrdiff_t s_fail_after = -1;
}

// CPU-only allocation-failure sweep: no Engine/DLL state participates in this executable.
void *operator new(std::size_t bytes)
{
    if (s_fail_after == 0)
        throw std::bad_alloc();
    if (s_fail_after > 0)
        --s_fail_after;
    if (void *memory = std::malloc(bytes == 0u ? 1u : bytes))
        return memory;
    throw std::bad_alloc();
}
void *operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete[](void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void *memory, std::size_t) noexcept { std::free(memory); }

namespace
{
    using namespace Ailu::LiveLinkMaterialIndex;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void RequireRebuildOracle(const ObjectMaterials &objects, const MaterialUsers &actual)
    {
        MaterialUsers expected;
        for (const auto &[object_guid, slots] : objects)
        {
            for (const auto &material_guid : slots)
            {
                if (!material_guid.empty())
                    expected[material_guid].insert(object_guid);
            }
        }
        Require(actual == expected, "Incremental reverse index differs from a full forward-table rebuild");
        Require(!actual.contains(""), "Empty material slots must not create reverse buckets");
        for (const auto &[material_guid, users] : actual)
            Require(!users.empty(), "An empty user bucket survived mutation or rollback");
    }

    void CheckLifecycle()
    {
        ObjectMaterials objects;
        MaterialUsers users;
        const std::vector<std::string> sparse{"material_a", "", "material_a", "material_b"};
        UpdateObjectMaterialGuids(objects, users, "object", sparse);
        RequireRebuildOracle(objects, users);
        Require(objects.at("object") == sparse && users.at("material_a").size() == 1u,
                "Sparse ordered slots and duplicate-slot semantics must remain intact");
        auto unchanged = sparse;
        s_fail_after = 0;
        UpdateObjectMaterialGuids(objects, users, "object", std::move(unchanged));
        s_fail_after = -1;
        RequireRebuildOracle(objects, users);
        UpdateObjectMaterialGuids(objects, users, "object", {"material_b", "", "material_c", "material_b"});
        RequireRebuildOracle(objects, users);
        Require(!users.contains("material_a") && users.at("material_b").size() == 1u, "Old/new difference was not applied");

        // Source metadata may precede MeshUpsert. Index membership must not require a runtime mesh.
        UpdateObjectMaterialGuids(objects, users, "metadata_without_mesh", {"material_c", "material_c"});
        UpdateObjectMaterialGuids(objects, users, "instance_a", {"", "material_c", "material_b"});
        UpdateObjectMaterialGuids(objects, users, "instance_b", {"material_c"});
        RequireRebuildOracle(objects, users);
        Require(users.at("material_c").size() == 4u, "Instances and metadata-only source identities must remain distinct users");

        // Mirrors the centralized paths used by delete, object type replacement and End prune, not a Scene mock.
        RemoveObjectMaterialGuids(objects, users, "object");
        RequireRebuildOracle(objects, users);
        RemoveObjectMaterialGuids(objects, users, "instance_a");
        UpdateObjectMaterialGuids(objects, users, "instance_a", {});
        RequireRebuildOracle(objects, users);
        Require(objects.at("instance_a").empty() && !users.contains("material_b"), "Type replacement retained old material edges");
        RemoveObjectMaterialGuids(objects, users, "instance_b");
        RemoveObjectMaterialGuids(objects, users, "missing");
        RequireRebuildOracle(objects, users);
        RemoveObjectMaterialGuids(objects, users, "metadata_without_mesh");
        RequireRebuildOracle(objects, users);
        Require(users.empty(), "Last-user deletion/prune must erase the material bucket");

        const std::string before_failed_sync = "before_failed_sync";
        UpdateObjectMaterialGuids(objects, users, before_failed_sync, {"material_a"});
        s_fail_after = 0;
        RemoveObjectMaterialGuids(objects, users, before_failed_sync);
        ClearObjectMaterialGuids(objects, users);
        s_fail_after = -1;
        RequireRebuildOracle(objects, users);
        Require(objects.empty() && users.empty(), "Reconnect/new Begin/reset must discard both session tables");
        UpdateObjectMaterialGuids(objects, users, "after_reconnect", {"material_b", "", "material_b"});
        RequireRebuildOracle(objects, users);
        Require(!users.contains("material_a"), "Previous session users leaked into the new baseline");
    }

    std::size_t CheckAllocationRollback(bool new_object)
    {
        ObjectMaterials baseline;
        MaterialUsers baseline_users;
        UpdateObjectMaterialGuids(baseline, baseline_users, "existing_object", {"material_a", "material_b", "material_a"});
        UpdateObjectMaterialGuids(baseline, baseline_users, "other_user", {"material_a", "material_c"});
        std::size_t failures = 0u;
        std::size_t successes = 0u;
        for (std::ptrdiff_t fail_after = 0; fail_after < 128; ++fail_after)
        {
            auto objects = baseline;
            auto users = baseline_users;
            const std::string object_guid = new_object ? "new_object" : "existing_object";
            const std::vector<std::string> expected{"material_c", "material_b", "", "material_d", "material_c"};
            auto incoming = expected;
            bool failed = false;
            s_fail_after = fail_after;
            try
            {
                UpdateObjectMaterialGuids(objects, users, object_guid, std::move(incoming));
            }
            catch (const std::bad_alloc &)
            {
                failed = true;
            }
            s_fail_after = -1;
            RequireRebuildOracle(objects, users);
            if (failed)
            {
                ++failures;
                Require(objects == baseline && users == baseline_users, "Allocation failure published a partial binding/index change");
            }
            else
            {
                ++successes;
                Require(objects.at(object_guid) == expected, "Successful fault-sweep update changed slot values/order");
            }
        }
        Require(failures != 0u && successes != 0u, "Allocation sweep did not exercise both failed and successful updates");
        return failures;
    }

    void CheckVisitedWork()
    {
        ObjectMaterials objects;
        MaterialUsers users;
        for (std::size_t index = 0u; index < 4096u; ++index)
            UpdateObjectMaterialGuids(objects, users, "unrelated_" + std::to_string(index), {"other_material", "", "other_material"});
        for (const std::string object_guid : {"source_object", "instance_a", "instance_b", "metadata_without_mesh"})
            UpdateObjectMaterialGuids(objects, users, object_guid, {"target", "", "target"});
        RequireRebuildOracle(objects, users);
        std::size_t visited = 0u;
        for (const auto &object_guid : users.at("target"))
        {
            ++visited;
            const auto &slots = objects.at(object_guid);
            Require(std::find(slots.begin(), slots.end(), "target") != slots.end(), "Visited a non-user");
        }
        Require(visited == 4u && objects.size() == 4100u, "Material lookup must visit unique actual users, not the whole object table");
        std::cout << "Material index work: actual_users_visited=" << visited << ", previous_full_table_records=" << objects.size() << '\n';
    }
}

int main()
{
    const char *stage = "lifecycle";
    try
    {
        CheckLifecycle();
        stage = "existing-object allocation rollback";
        const auto existing_failures = CheckAllocationRollback(false);
        stage = "new-object allocation rollback";
        const auto new_failures = CheckAllocationRollback(true);
        stage = "actual user visitation";
        CheckVisitedWork();
        std::cout << "BlenderMaterialIndexSmoke PASS: sparse/repeated slots, reassignment, metadata, instances, delete/type/prune/reset, "
                     "rebuild oracle; injected_allocation_failures=" << existing_failures + new_failures << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        s_fail_after = -1;
        std::cerr << "BlenderMaterialIndexSmoke FAIL: stage=" << stage << ": " << error.what() << '\n';
        return 1;
    }
}
