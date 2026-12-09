#include "Assets/AssetDatabase.h"
#include "Framework/Common/AssetSystem.h"
#include "Objects/Object.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"
#include "Render/Texture.h"

#include <format>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <type_traits>

using namespace Ailu;
using namespace Ailu::Render;

static_assert(!std::is_base_of_v<Object, AssetRecord>);
static_assert(!std::is_base_of_v<Object, AssetDatabase>);

static void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static AssetRecord Record(const Guid &guid, String uri, const Type *type, EAssetDomain domain = EAssetDomain::kProject)
{
    AssetRecord record;
    record._guid = guid;
    record._uri = std::move(uri);
    record._name = "metadata";
    record._type = type;
    record._domain = domain;
    return record;
}

int main()
{
    try
    {
        Require(AssetSystem::TryGet() == nullptr && g_pGfxContext == nullptr, "metadata fixture starts with no resources or graphics");
        const Type *texture_type = Texture2D::StaticType();
        const Type *material_type = Material::StaticType();
        AssetDatabase database;
        for (u32 index = 0u; index < 10000u; ++index)
        {
            const EAssetDomain domain = static_cast<EAssetDomain>(index % 3u);
            const char *scheme = domain == EAssetDomain::kEngine ? "engine://" : domain == EAssetDomain::kEditor ? "editor://" : "project://";
            const Guid guid(std::format("00000000-0000-0000-0000-{:012}", index + 1u));
            Require(database.Register(Record(guid, std::format("{}bulk/{:05}.alasset", scheme, index), texture_type, domain))._success,
                    "register 10000 metadata records");
        }
        Require(database.Size() == 10000u, "metadata record count");
        AssetQuery query;
        query._domain = EAssetDomain::kEngine;
        query._type = Texture::StaticType();
        const auto engine_records = database.Query(query);
        Require(engine_records.size() == 3334u, "domain and compatible base type query");
        query._type = material_type;
        Require(database.Query(query).empty(), "incompatible type query");
        query = {};
        query._uri_prefix = "project://bulk/";
        Require(database.Query(query).size() == 3333u, "URI prefix query");
        const auto sorted = database.Query();
        for (size_t index = 1u; index < sorted.size(); ++index)
            Require(sorted[index - 1u]._uri < sorted[index]._uri, "query is deterministically sorted by URI");
        const auto first = engine_records.front();
        Require(database.Find(first._guid)->_uri == first._uri && database.Find(first._uri)->_guid == first._guid, "GUID and URI lookup");
        auto detached = database.Find(first._guid).value();
        detached._name = "detached change";
        Require(database.Find(first._guid)->_name == first._name, "Find returns a detached metadata copy");

        const Guid collision("collision");
        auto result = database.Register(Record(collision, first._uri, texture_type, first._domain));
        Require(!result._success && result._code == "uri_conflict" && !database.Find(collision), "URI collision is structured and atomic");
        result = database.Register(Record(first._guid, "engine://unrelated.alasset", texture_type, first._domain));
        Require(!result._success && result._code == "guid_conflict" && database.Find(first._guid)->_uri == first._uri,
                "GUID collision retains the original metadata");
        Require(!database.Register(Record(Guid("traversal"), "project://../outside.alasset", texture_type))._success,
                "URI root traversal is rejected");
        Require(!database.Register(Record(Guid("native"), "C:/outside.alasset", texture_type))._success, "native paths are not catalog URIs");
        Require(!database.Register(Record(Guid("runtime"), "runtime://generated", texture_type, EAssetDomain::kRuntime))._success,
                "generated runtime IDs are not persistent records");
        Require(!database.Register(Record(Guid("encoding"), "project://" + String(1u, static_cast<char>(0xff)), texture_type))._success,
                "malformed UTF-8 URI is rejected");
        const Guid unicode_guid("unicode");
        const String unicode_uri = "project://\xe7\x9b\xae\xe5\xbd\x95/\xe6\x9d\x90\xe8\xb4\xa8.alasset";
        Require(database.Register(Record(unicode_guid, unicode_uri, material_type))._success && database.Find(unicode_uri)->_guid == unicode_guid,
                "Unicode URI round trip");
        Require(!database.Register(Record(Guid("canonical-collision"), "project://sub/../" + unicode_uri.substr(10u), material_type))._success,
                "canonical URI aliases cannot bypass unique identity");

        auto edit = database.GetEditState(first._guid).value();
        const u64 revision = edit.MarkModified();
        const u64 catalog_revision = database.Revision();
        Require(database.SetEditState(first._guid, edit)._success, "store independent edit state");
        Require(database.Revision() > catalog_revision, "edit-state writes invalidate owner residency observations");
        auto renamed = first;
        renamed._uri = "engine://renamed.alasset";
        Require(database.Update(renamed)._success && !database.Find(first._uri) && database.Find(renamed._uri)->_guid == first._guid,
                "rename updates the URI index without replacing identity");
        edit = database.GetEditState(first._guid).value();
        Require(edit._revision == revision && edit.IsDirty(), "metadata update preserves unsaved revision");
        edit.MarkSaved(revision);
        edit.MarkModified();
        edit.RestoreRevision(revision);
        const u64 next_revision = edit.MarkModified();
        Require(next_revision > revision && edit.IsDirty(), "revision restore retains a monotonic next edit revision");
        Require(database.SetEditState(first._guid, edit)._success, "store restored edit state");
        const auto second = engine_records[1u];
        renamed._uri = second._uri;
        result = database.Update(renamed);
        Require(!result._success && result._code == "uri_conflict" && database.Find(first._guid)->_uri == "engine://renamed.alasset" &&
                    database.GetEditState(first._guid)->_revision == next_revision, "failed rename preserves both metadata and edit state");

        const Guid owner_guid("mesh-owner"), child_a("material-a"), child_b("material-b"), alias("legacy-material");
        Require(database.Register(Record(owner_guid, "project://Meshes/owner.alasset", Mesh::StaticType()))._success, "register metadata-only owner");
        auto material_a = Record(child_a, {}, material_type);
        material_a._sub_asset = SubAssetLocation{owner_guid, "stable-material-a"};
        auto material_b = Record(child_b, {}, material_type);
        material_b._sub_asset = SubAssetLocation{owner_guid, "stable-material-b"};
        Require(database.Register(material_a)._success && database.Register(material_b)._success, "register child locators without payload or fake URI");
        const Guid atlas_guid("atlas-owner"), sprite_a("sprite-a"), sprite_b("sprite-b");
        Require(database.Register(Record(atlas_guid, "project://Atlas.alasset", SpriteAtlas::StaticType()))._success, "metadata-only atlas owner");
        auto sprite_record = Record(sprite_a, {}, Sprite::StaticType());
        sprite_record._sub_asset = SubAssetLocation{atlas_guid, "first"};
        Require(database.Register(sprite_record)._success, "first unloaded atlas sprite");
        sprite_record._guid = sprite_b;
        sprite_record._sub_asset->_local_id = "second";
        Require(database.Register(sprite_record)._success && database.Children(atlas_guid).size() == 2u, "second unloaded atlas sprite");
        Require(database.GetDependencies(owner_guid)._state == EAssetDependencyState::kUnknown, "unread dependency metadata stays unknown");
        Require(database.SetDependencies(owner_guid, {}, EAssetDependencyState::kError, "document unreadable")._success &&
                    database.GetDependencies(owner_guid)._error == "document unreadable", "dependency failure is explicit");
        Require(!database.SetDependencies(owner_guid, {}, EAssetDependencyState::kError)._success &&
                    database.GetDependencies(owner_guid)._error == "document unreadable", "failed dependency update preserves previous diagnostics");
        Vector<AssetDependency> dependencies{{child_a, EAssetDependencyType::kRuntime}, {alias, EAssetDependencyType::kBuild},
                                            {child_a, EAssetDependencyType::kBuild}, {child_b, EAssetDependencyType::kRuntime}};
        Vector<AssetDependencyOrigin> origins{{alias, {}, EAssetDependencyType::kBuild, "Entities[0].StaticMesh.Materials[0]"},
            {child_a, {}, EAssetDependencyType::kRuntime, "Entities[0].StaticMesh.Materials[1]"},
            {{}, "project://Missing.alasset", EAssetDependencyType::kBuild, "OptionalTexture"}};
        Require(database.SetDependencies(owner_guid, dependencies, EAssetDependencyState::kComplete, {}, origins)._success,
                "set typed metadata dependencies and source origins");
        Require(!database.RegisterAlias(alias, child_a, owner_guid, texture_type)._success, "alias type mismatch is rejected");
        Require(!database.RegisterAlias(alias, child_a, Guid("other-owner"), material_type)._success, "alias owner mismatch is rejected");
        Require(database.RegisterAlias(alias, child_a, owner_guid, material_type)._success, "legacy alias resolves to the canonical child");
        const auto dependency_query = database.GetDependencies(owner_guid);
        Require(dependency_query._state == EAssetDependencyState::kComplete && dependency_query._dependencies.size() == 2u &&
                    dependency_query._dependencies.front()._guid == child_a &&
                    dependency_query._dependencies.front()._type == EAssetDependencyType::kBuildAndRuntime,
                "dependencies merge runtime/build semantics by canonical GUID, including late alias registration");
        Require(dependency_query._origins.size() == 3u && dependency_query._origins[0]._guid == child_a &&
                    dependency_query._origins[1]._guid == child_a && dependency_query._origins[0]._field != dependency_query._origins[1]._field &&
                    dependency_query._origins[2]._guid.IsEmpty() && dependency_query._origins[2]._uri == "project://Missing.alasset",
                "origin metadata canonicalizes aliases while preserving duplicate fields and unresolved URI references");
        Require(database.GetDependents(alias).size() == 1u && database.GetDependents(alias).front()._guid == owner_guid &&
                    database.GetDependents(alias).front()._type == EAssetDependencyType::kBuildAndRuntime,
                "reverse dependency index follows the same merged authoritative edges");
        Require(database.CanonicalGuid(alias) == child_a && database.Find(alias)->_guid == child_a && database.Find(alias)->_uri.empty(),
                "canonical child lookup does not invent a physical URI");
        Require(database.SetDependencies(owner_guid, {}, EAssetDependencyState::kError, "reference extraction failed")._success &&
                    database.GetDependencies(owner_guid)._origins.empty(), "failed refresh clears stale reference origins");
        Require(!database.RegisterAlias(alias, child_b, owner_guid, material_type)._success && database.CanonicalGuid(alias) == child_a,
                "alias collision cannot replace a canonical identity");
        auto duplicate_locator = material_a;
        duplicate_locator._guid = Guid("duplicate-locator");
        Require(!database.Register(duplicate_locator)._success && database.Children(owner_guid).size() == 2u, "owner/local locator uniqueness");
        material_a._name = "slot 1";
        material_b._name = "slot 0";
        Require(database.Update(material_b)._success && database.Update(material_a)._success && database.CanonicalGuid(alias) == child_a &&
                    database.Find(child_a)->_sub_asset->_local_id == "stable-material-a", "slot reorder retains canonical identity and legacy aliases");
        query = {};
        query._uri_prefix = "project://Meshes/";
        Require(database.Query(query).size() == 3u, "owner URI prefix includes child locators without adding URI index entries");
        AssetDatabase restarted;
        const auto metadata = database.Query();
        for (const auto &record : metadata)
        {
            if (!record._sub_asset)
                Require(restarted.Register(record)._success, "restart top-level metadata");
        }
        for (const auto &record : metadata)
        {
            if (record._sub_asset)
                Require(restarted.Register(record)._success, "restart child metadata");
        }
        Require(restarted.RegisterAlias(alias, child_a, owner_guid, material_type)._success && restarted.CanonicalGuid(alias) == child_a &&
                    restarted.Children(owner_guid) == database.Children(owner_guid), "reconstructed catalog retains stable child and alias identities");
        Require(database.Unregister(alias)._success && !database.Find(alias) && database.Find(child_a).has_value(),
                "unregistering an alias does not delete its canonical child");
        Require(database.RegisterAlias(alias, child_a, owner_guid, material_type)._success, "restore alias for owner removal");

        bool worker_mutation_rejected = false;
        bool worker_read_rejected = false;
        u64 copied_records = 0u;
        const auto immutable_copy = database.Query();
        std::thread worker([&]
        {
            copied_records = immutable_copy.size();
            try { database.Register(Record(Guid("worker"), "project://worker.alasset", texture_type)); }
            catch (const std::logic_error &) { worker_mutation_rejected = true; }
            try { (void)database.Find(owner_guid); }
            catch (const std::logic_error &) { worker_read_rejected = true; }
        });
        worker.join();
        Require(worker_mutation_rejected && worker_read_rejected && copied_records == database.Size() && !database.Find(Guid("worker")),
                "workers consume immutable copies and cannot access the owner catalog");
        Require(database.Unregister(owner_guid)._success && !database.Find(child_a) && !database.Find(child_b) && !database.Find(alias) &&
                    !database.GetEditState(child_a), "owner removal cleans child identities, aliases and edit state");
        Require(database.GetDependencies(owner_guid)._state == EAssetDependencyState::kError, "missing identity is not a complete empty dependency list");
        const Guid edit_guid("edit-state");
        auto editable = Record(edit_guid, "project://Editable.alasset", material_type);
        AssetEditState edit_state;
        const u64 edit_revision = edit_state.MarkModified();
        Require(database.Register(editable)._success && database.SetEditState(edit_guid, edit_state)._success,
                "metadata and editing state commit into the sole database authority");
        editable._name = "registered record";
        edit_state.MarkSaved(edit_revision);
        Require(database.Update(editable)._success && database.SetEditState(edit_guid, edit_state)._success &&
                    database.Find(edit_guid)->_name == "registered record" && !database.GetEditState(edit_guid)->IsDirty(),
                "metadata updates and editing revisions remain independent from runtime payload ownership");
        database.Clear();
        Require(database.Size() == 0u && database.Query().empty(), "catalog clear removes all metadata and indices");
        Require(AssetSystem::TryGet() == nullptr && g_pGfxContext == nullptr,
                "10000 metadata records and child queries never initialize resource loaders or graphics");
        std::cout << "AssetDatabaseSmoke PASS metadata=10000 payload=0 gpu=absent\n";
        return 0;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "AssetDatabaseSmoke FAIL: " << exception.what() << '\n';
        return 1;
    }
}
