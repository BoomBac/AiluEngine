#include "Assets/AssetReferences.h"
#include "Assets/AssetDocument.h"
#include "Assets/PrefabAsset.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/GraphicsContext.h"

#include <algorithm>
#include <format>
#include <iostream>
#include <stdexcept>

using namespace Ailu;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }

    Guid MakeGuid(u32 value)
    {
        return Guid(std::format("30000000-0000-0000-0000-{:012x}", value));
    }

    void RequireReference(const Vector<AssetReference> &references, const Guid &guid, const String &origin,
                          EAssetReferenceKind kind = EAssetReferenceKind::kRuntimeRequired,
                          EAssetDependencyType dependency_type = EAssetDependencyType::kRuntime)
    {
        const auto found = std::find_if(references.begin(), references.end(), [&](const AssetReference &reference)
        {
            return reference._guid == guid && reference._origin_field == origin && reference._kind == kind &&
                   reference._dependency_type == dependency_type && reference._owner_guid.IsEmpty();
        });
        if (found == references.end())
        {
            throw std::runtime_error("Missing reference: " + origin + " -> " + guid.ToString());
        }
    }

    SceneEntityDocument MakeEntity()
    {
        SceneEntityDocument entity;
        entity._entity_guid = MakeGuid(1u);
        entity._tag_component._source_scene_guid = MakeGuid(2u).ToString();
        entity._tag_component._source_object_guid = MakeGuid(3u).ToString();
        entity._tag_component._prefab_entity = MakeGuid(4u);
        entity._has_hierarchy_component = true;
        entity._hierarchy_component._parent_guid = MakeGuid(5u);
        entity._has_script_component = true;
        entity._script_component._script_asset = MakeGuid(10u);
        ECS::ScriptPropertyData property;
        property._type = ECS::EScriptPropertyType::kAsset;
        property._guid_value = MakeGuid(11u);
        entity._script_component._properties.push_back(property);
        property._is_orphan = true;
        property._guid_value = MakeGuid(6u);
        entity._script_component._properties.push_back(property);
        property._is_orphan = false;
        property._is_override = false;
        property._guid_value = MakeGuid(7u);
        entity._script_component._properties.push_back(property);
        property._is_override = true;
        property._type = ECS::EScriptPropertyType::kEntity;
        property._guid_value = MakeGuid(8u);
        entity._script_component._properties.push_back(property);
        entity._has_static_mesh_component = true;
        entity._static_mesh_component._mesh_guid = MakeGuid(12u).ToString();
        entity._static_mesh_component._material_guids = {MakeGuid(13u).ToString(), "", MakeGuid(13u).ToString()};
        entity._has_skeleton_mesh_component = true;
        entity._skeleton_mesh_component._mesh_guid = MakeGuid(14u).ToString();
        entity._skeleton_mesh_component._anim_clip_guid = MakeGuid(15u).ToString();
        entity._skeleton_mesh_component._material_guids = {MakeGuid(16u).ToString()};
        entity._has_animator_component = true;
        entity._animator_component._controller_guid = MakeGuid(17u).ToString();
        entity._animator_component._clip_guid = MakeGuid(18u).ToString();
        entity._has_vfx_component = true;
        entity._vfx_component._asset_guid = MakeGuid(19u).ToString();
        entity._has_sprite_renderer_component = true;
        entity._sprite_renderer_component._sprite_guid = MakeGuid(20u).ToString();
        entity._sprite_renderer_component._material_guid = MakeGuid(21u).ToString() + ":EmbeddedMaterial:source:123";
        entity._has_environment_component = true;
        entity._environment_component._texture_guid = MakeGuid(22u).ToString();
        entity._environment_component._background_texture_guid = MakeGuid(23u).ToString();
        entity._has_light_probe_group_component = true;
        entity._light_probe_group_component._baked_data_guid = MakeGuid(24u).ToString();
        return entity;
    }

    void CheckEntityReferences(const Vector<AssetReference> &references)
    {
        const struct ExpectedReference
        {
            u32 _value;
            const char *_origin;
        } kExpected[] = {
            {10u, "Entities[0].Script.Asset"}, {11u, "Entities[0].Script.Properties[0]"},
            {12u, "Entities[0].StaticMesh.Mesh"}, {13u, "Entities[0].StaticMesh.Materials[0]"},
            {13u, "Entities[0].StaticMesh.Materials[2]"}, {14u, "Entities[0].SkeletonMesh.Mesh"},
            {15u, "Entities[0].SkeletonMesh.AnimationClip"}, {16u, "Entities[0].SkeletonMesh.Materials[0]"},
            {17u, "Entities[0].Animator.Controller"}, {18u, "Entities[0].Animator.Clip"}, {19u, "Entities[0].Vfx.Asset"},
            {20u, "Entities[0].Sprite.Sprite"}, {22u, "Entities[0].Environment.Texture"},
            {23u, "Entities[0].Environment.BackgroundTexture"}, {24u, "Entities[0].LightProbeGroup.BakedData"},
        };
        for (const auto &expected : kExpected)
        {
            RequireReference(references, MakeGuid(expected._value), expected._origin);
        }
        RequireReference(references, Guid(MakeGuid(21u).ToString() + ":EmbeddedMaterial:source:123"), "Entities[0].Sprite.Material");
        for (u32 value = 1u; value <= 8u; ++value)
        {
            Require(std::none_of(references.begin(), references.end(), [&](const AssetReference &reference) { return reference._guid == MakeGuid(value); }),
                        "Entity/provenance GUIDs, orphan and nonoverride properties are not asset references");
        }
    }

    void CheckHeaderReferences(const Vector<AssetReference> &references)
    {
        RequireReference(references, MakeGuid(30u), "Header.Dependencies");
        RequireReference(references, MakeGuid(31u), "Header.Dependencies", EAssetReferenceKind::kBuildInput, EAssetDependencyType::kBuild);
        RequireReference(references, MakeGuid(32u), "Header.Dependencies", EAssetReferenceKind::kRuntimeRequired, EAssetDependencyType::kBuildAndRuntime);
    }

    void CheckSubAssets()
    {
        const Guid owner_guid = MakeGuid(40u);
        MeshAssetDocument mesh;
        mesh._material_identity_version = 1u;
        mesh._materials = {"", ""};
        MeshEmbeddedMaterialDocument first;
        first._local_id = "stable-local-a";
        first._name = "First";
        first._slot = 0u;
        first._legacy_slots = {3u, 4u, 3u};
        first._texture_paths = {"textures/albedo.png", "project://Textures/normal.png"};
        MeshEmbeddedMaterialDocument second;
        second._local_id = "source:123";
        second._name = "Second";
        second._slot = 1u;
        mesh._embedded_materials = {first, second};
        const auto original = ExtractMeshSubAssets(owner_guid, mesh);
        Require(original._errors.empty() && !original._missing_embedded_manifest && original._sub_assets.size() == 2u,
                "Mesh persisted manifest extracts two CPU metadata rows");
        const Guid canonical(owner_guid.ToString() + ":EmbeddedMaterial:stable-local-a");
        Require(original._sub_assets[0]._guid == canonical && original._sub_assets[0]._local_id == first._local_id &&
                original._sub_assets[0]._name == first._name && original._sub_assets[0]._type == "Ailu::Render::Material",
                "Embedded canonical identity is owner/local based and carries its real material type");
        Require(original._sub_assets[0]._source_inputs == first._texture_paths && original._sub_assets[0]._legacy_aliases.size() == 2u,
                "Embedded source inputs and all persisted aliases survive extraction");
        Require(original._sub_assets[0]._legacy_aliases[0] == Guid(owner_guid.ToString() + ":EmbeddedMaterial:3") &&
                original._sub_assets[0]._legacy_aliases[1] == Guid(owner_guid.ToString() + ":EmbeddedMaterial:4"),
                "Legacy slot aliases resolve to the same canonical embedded identity");
        mesh._embedded_materials[0]._slot = 1u;
        mesh._embedded_materials[1]._slot = 0u;
        std::reverse(mesh._embedded_materials.begin(), mesh._embedded_materials.end());
        const auto reordered = ExtractMeshSubAssets(owner_guid, mesh);
        const auto preserved = std::find_if(reordered._sub_assets.begin(), reordered._sub_assets.end(),
            [&](const SubAssetMetadata &metadata) { return metadata._guid == canonical; });
        Require(preserved != reordered._sub_assets.end() && preserved->_slot == 1u &&
                preserved->_legacy_aliases == original._sub_assets[0]._legacy_aliases && preserved->_source_inputs == first._texture_paths,
                "Material slot reordering changes slot, retaining canonical GUID, legacy aliases and source inputs");
        MeshAssetDocument conflicting_mesh;
        conflicting_mesh._material_identity_version = 1u;
        second._legacy_slots = {3u};
        conflicting_mesh._embedded_materials = {first, second};
        Require(!ExtractMeshSubAssets(owner_guid, conflicting_mesh)._errors.empty(),
                "Two different embedded identities cannot claim the same legacy slot alias");
        second._local_id = "3";
        second._legacy_slots.clear();
        conflicting_mesh._embedded_materials = {first, second};
        Require(!ExtractMeshSubAssets(owner_guid, conflicting_mesh)._errors.empty(),
                "An embedded canonical identity cannot also alias another material");
        second._local_id = "source:123";
        mesh._material_identity_version = 0u;
        mesh._embedded_materials = {second};
        mesh._embedded_materials.front()._slot = 7u;
        const auto legacy = ExtractMeshSubAssets(owner_guid, mesh);
        Require(legacy._sub_assets.front()._legacy_aliases == Vector<Guid>{Guid(owner_guid.ToString() + ":EmbeddedMaterial:7")},
                "Version-zero manifest without explicit aliases retains its old slot alias");
        mesh._embedded_materials.clear();
        Require(ExtractMeshSubAssets(owner_guid, mesh)._missing_embedded_manifest,
                "Missing persisted embedded manifest is explicit for existing strict/release diagnostics");
        mesh._embedded_materials.emplace_back();
        Require(ExtractMeshSubAssets(owner_guid, mesh)._errors.size() == 1u, "Empty local ID is an error, never a generated GUID");
        Require(!ExtractMeshSubAssets(Guid::EmptyGuid(), mesh)._errors.empty(), "A missing owner cannot synthesize child identity");
        SpriteAtlasAssetDocument atlas;
        SpriteAtlasEntryDocument sprite;
        sprite._guid = MakeGuid(41u);
        sprite._name = "Left";
        atlas._sprites.push_back(sprite);
        sprite._guid = MakeGuid(42u);
        sprite._name = "Right";
        atlas._sprites.push_back(sprite);
        atlas._sprites.emplace_back();
        const auto sprites = ExtractSpriteAtlasSubAssets(owner_guid, atlas);
        Require(sprites._sub_assets.size() == 2u && sprites._errors.size() == 1u,
                "Atlas extracts persisted sprite identities and reports missing identity without guessing");
        Require(sprites._sub_assets[0]._guid == MakeGuid(41u) && sprites._sub_assets[0]._local_id == MakeGuid(41u).ToString() &&
                sprites._sub_assets[0]._name == "Left" && sprites._sub_assets[0]._type == "Ailu::Render::Sprite" &&
                sprites._sub_assets[1]._guid == MakeGuid(42u), "Atlas sprite GUID/name/type are available without loading its texture");
        atlas._sprites.pop_back();
        atlas._sprites.back()._guid = atlas._sprites.front()._guid;
        const auto duplicate_sprites = ExtractSpriteAtlasSubAssets(owner_guid, atlas);
        Require(duplicate_sprites._errors.size() == 1u && duplicate_sprites._sub_assets.size() == 1u,
                "Two atlas payload rows cannot share a persisted sprite GUID");
    }

}

int main()
{
    try
    {
        Require(ResourceMgr::TryGet() == nullptr && Render::g_pGfxContext == nullptr, "No mounted resource system or graphics device is needed");
        SceneAssetDocument scene;
        scene._header._guid = MakeGuid(9u).ToString();
        scene._header._dependencies = {{MakeGuid(30u), EAssetDependencyType::kRuntime}, {MakeGuid(31u), EAssetDependencyType::kBuild},
                                      {MakeGuid(32u), EAssetDependencyType::kBuildAndRuntime}, {Guid::EmptyGuid(), EAssetDependencyType::kRuntime}};
        scene._entities.push_back(MakeEntity());
        SceneEntityDocument absent_component;
        absent_component._static_mesh_component._mesh_guid = MakeGuid(8u).ToString();
        scene._entities.push_back(absent_component);
        SceneManagement::PrefabInstance instance;
        instance._prefab_asset = MakeGuid(33u);
        instance._root_entity = MakeGuid(1u);
        scene._prefab_instances.push_back(instance);
        scene._game_ui_asset_guid = MakeGuid(34u).ToString();
        const auto scene_references = ExtractSceneAssetReferences(scene);
        Require(scene_references.size() == 21u, "Scene keeps typed references, both material origins, header flags, Prefab and HUD exactly once");
        CheckEntityReferences(scene_references);
        CheckHeaderReferences(scene_references);
        RequireReference(scene_references, MakeGuid(33u), "PrefabInstances[0].Prefab");
        RequireReference(scene_references, MakeGuid(34u), "GameUIAsset");
        const bool includes_document_identity = std::any_of(scene_references.begin(), scene_references.end(),
            [&](const AssetReference &reference) { return reference._guid == MakeGuid(9u); });
        Require(!includes_document_identity,
                "The document GUID is identity, not a dependency");
        PrefabAssetDocument prefab;
        prefab._header = scene._header;
        prefab._root = MakeGuid(1u);
        PrefabEntityDocument prefab_entity;
        prefab_entity._guid = MakeGuid(1u);
        prefab_entity._parent = MakeGuid(2u);
        prefab_entity._entity = scene._entities.front();
        prefab._entities.push_back(prefab_entity);
        const auto prefab_references = ExtractPrefabAssetReferences(prefab);
        Require(prefab_references.size() == 19u, "Prefab uses the same typed entity/header extraction without local identity edges");
        CheckEntityReferences(prefab_references);
        CheckHeaderReferences(prefab_references);
        CheckSubAssets();
        SceneAssetDocument empty;
        Require(ExtractSceneAssetReferences(empty).empty(), "An empty Scene has no invented dependencies");
        Require(ResourceMgr::TryGet() == nullptr && Render::g_pGfxContext == nullptr, "Extraction does not mount resources or initialize graphics");
        std::cout << "AssetReferencesSmoke PASS scene=" << scene_references.size() << " prefab=" << prefab_references.size() << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetReferencesSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
