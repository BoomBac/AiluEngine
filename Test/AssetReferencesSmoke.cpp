#include "Assets/AssetReferences.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/ScriptComponents.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/SpriteDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/PrefabAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/GraphicsContext.h"
#include "Vfx/VfxCodec.h"
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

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

    void CheckWorkerDocumentReferences()
    {
        for (const char *type : {"ScriptAsset", "Sprite", "SpriteAtlas", "Shader", "ComputeShader", "RayTracingShader", "Texture2D", "Material",
                                "SkeletonAsset", "AudioClip", "Mesh", "SkeletonMesh", "PrefabAssetDocument", "Scene", "AnimationClip", "AnimationControllerAsset",
                                "BlendSpaceAsset", "InputActionAsset", "GraphAsset", "StaticDiffuseProbeData", "WidgetAsset"})
        {
            const auto extracted = ExtractAssetDocumentReferences(type, "{\"_header\":{\"_dependencies\":[]}}");
            Require(extracted._errors.empty() && extracted._references.empty(), "known handler documents support immutable worker reference extraction");
        }
        rapidjson::StringBuffer vfx_buffer;
        rapidjson::Writer<rapidjson::StringBuffer> vfx_writer(vfx_buffer);
        vfx_writer.StartObject();
        vfx_writer.Key("_header"); vfx_writer.StartObject(); vfx_writer.EndObject();
        const String body = EncodeVfxEffect(VfxEffectDesc{});
        vfx_writer.Key("_body"); vfx_writer.String(body.data(), static_cast<rapidjson::SizeType>(body.size()));
        vfx_writer.EndObject();
        const auto vfx_refs = ExtractAssetDocumentReferences("VfxAsset", StringView(vfx_buffer.GetString(), vfx_buffer.GetSize()));
        Require(vfx_refs._errors.empty() && vfx_refs._references.empty(), "Vfx codec payload supports the same immutable document extractor");
        Require(!ExtractAssetDocumentReferences("UnknownAsset", "{\"_header\":{}}")._errors.empty(), "unknown handler does not claim complete references");
        Require(!ExtractAssetDocumentReferences("GraphAsset", "")._errors.empty(), "empty immutable document reports a structured error");
        const String nul_document("{\"_header\":{}}\0suffix", 22u);
        Require(!ExtractAssetDocumentReferences("GraphAsset", nul_document)._errors.empty(), "embedded NUL document cannot hide a truncated payload");
        const Guid shader = MakeGuid(70u), texture = MakeGuid(71u), cached = MakeGuid(72u);
        const String material = "{\"_header\":{\"_dependencies\":[]},\"_shader_guid\":\"" + shader.ToString() +
            "\",\"_texture_properties\":[{\"_texture_guid\":\"" + texture.ToString() + "\"}]}";
        const auto material_refs = ExtractAssetDocumentReferences("Material", material);
        Require(material_refs._errors.empty() && material_refs._references.size() == 2u, "Material typed fields complete Required edges beyond an empty header");
        RequireReference(material_refs._references, shader, "Shader");
        RequireReference(material_refs._references, texture, "TextureProperties[0]");
        Require(std::all_of(material_refs._references.begin(), material_refs._references.end(),
                    [](const AssetReference &reference) { return reference._allow_unresolved && reference._kind == EAssetReferenceKind::kRuntimeRequired; }),
                "Material attempts Required bindings while preserving its existing unbound Shader/Texture fallback");
        const String controller = "{\"_header\":{\"_dependencies\":[{\"_guid\":\"" + cached.ToString() +
            "\",\"_type\":\"kRuntime\"}]},\"_states\":[{\"_motion\":{\"_asset\":\"" + cached.ToString() + "\"}}]}";
        const auto controller_refs = ExtractAssetDocumentReferences("AnimationControllerAsset", controller);
        Require(controller_refs._errors.empty() && controller_refs._references.size() == 2u &&
                    std::all_of(controller_refs._references.begin(), controller_refs._references.end(),
                        [](const AssetReference &reference) { return reference._kind == EAssetReferenceKind::kOptionalRuntime; }),
                "unused animation state remains OnDemand even when a legacy header repeats its runtime edge");
        const String script_document = "{\"_header\":{\"_dependencies\":[{\"_guid\":\"" + cached.ToString() + "\",\"_type\":\"kRuntime\"}]}}";
        Require(ExtractAssetDocumentReferences("ScriptAsset", script_document)._references.empty(), "Script stale runtime header is not source declaration authority");
        const auto declarations = ExtractScriptAssetReferences("local M={}\n-- @property\nM.mesh=Mesh('project://Models/Live.alasset')\nreturn M\n");
        Require(declarations._errors.empty() && declarations._references.size() == 1u &&
                    declarations._references.front()._uri == "project://Models/Live.alasset" &&
                    declarations._references.front()._expected_type == "Mesh" &&
                    declarations._references.front()._kind == EAssetReferenceKind::kOptionalRuntime,
                "current immutable Script source carries URI type and OnDemand declaration origin");
        const String scene = "{\"_header\":{\"_dependencies\":[]},\"_entities\":[{\"_entity_guid\":\"" + shader.ToString() +
            "\",\"_has_static_mesh_component\":false,\"_static_mesh_component\":{\"_mesh_guid\":\"" + texture.ToString() +
            "\"},\"_has_hierarchy_component\":true,\"_hierarchy_component\":{\"_parent_guid\":\"" + cached.ToString() + "\"}}]}";
        Require(ExtractAssetDocumentReferences("Scene", scene)._references.empty(), "worker extraction excludes entity identities and disabled component residue");
        const Guid prefab_guid = MakeGuid(73u);
        const String prefab_scene = "{\"_header\":{\"_dependencies\":[]},\"_prefab_instances\":[{\"_prefab_asset\":\"" +
            prefab_guid.ToString() + "\"}]}";
        const auto prefab_refs = ExtractAssetDocumentReferences("Scene", prefab_scene);
        Require(prefab_refs._errors.empty() && prefab_refs._references.size() == 1u,
                "Scene prefab instances produce their one typed owner dependency without document/header cache edges");
        RequireReference(prefab_refs._references, prefab_guid, "PrefabInstances[0].Prefab");
        const auto &prefab_reference = prefab_refs._references.front();
        Require(!prefab_reference._allow_unresolved && prefab_reference._expected_type == "PrefabAssetDocument" &&
                    FindAssetType("Ailu::" + prefab_reference._expected_type) == PrefabAssetDocument::StaticType(),
                "Scene prefab Required type resolves to the concrete reflected runtime payload, not a nonexistent PrefabAsset suffix");
    }

    void CheckFallbackAndMeshTargetPolicy()
    {
        const Guid texture = MakeGuid(90u), nested = MakeGuid(91u), top = MakeGuid(92u), mesh_guid = MakeGuid(93u), material = MakeGuid(94u);
        for (const char *type : {"Sprite", "SpriteAtlas"})
        {
            const String document = "{\"_header\":{\"_dependencies\":[{\"_guid\":\"" + texture.ToString() +
                "\",\"_type\":\"kRuntime\"}]},\"_texture\":\"" + texture.ToString() + "\"}";
            const auto references = ExtractAssetDocumentReferences(type, document);
            Require(references._errors.empty() && references._references.size() == 2u &&
                        std::all_of(references._references.begin(), references._references.end(), [](const auto &reference)
                        { return reference._kind == EAssetReferenceKind::kRuntimeRequired && reference._allow_unresolved; }),
                    "Sprite and Atlas attempt texture readiness but retain existing null fallback, including duplicate header edges");
        }
        const String strict = "{\"_header\":{\"_dependencies\":[{\"_guid\":\"" + texture.ToString() + "\",\"_type\":\"kRuntime\"}]}}";
        const auto graph = ExtractAssetDocumentReferences("GraphAsset", strict);
        Require(graph._references.size() == 1u && !graph._references.front()._allow_unresolved &&
                    graph._references.front()._kind == EAssetReferenceKind::kRuntimeRequired, "ordinary declared Required edges do not inherit domain-specific fallback");
        const String nested_mesh = "{\"_header\":{\"_dependencies\":[]},\"_skeleton\":\"\",\"_import_setting\":{\"_skeleton\":\"" + nested.ToString() + "\"}}";
        const auto nested_refs = ExtractAssetDocumentReferences("SkeletonMesh", nested_mesh);
        Require(nested_refs._errors.empty() && nested_refs._references.size() == 1u && nested_refs._references.front()._guid == nested &&
                    nested_refs._references.front()._origin_field == "ImportSetting.Skeleton" && nested_refs._references.front()._allow_unresolved &&
                    nested_refs._references.front()._kind == EAssetReferenceKind::kRuntimeRequired,
                "Mesh uses its effective nested import target as Required with the existing missing-target remap fallback");
        const String top_mesh = "{\"_header\":{\"_dependencies\":[]},\"_skeleton\":\"" + top.ToString() +
            "\",\"_import_setting\":{\"_skeleton\":\"" + nested.ToString() + "\"}}";
        const auto top_refs = ExtractAssetDocumentReferences("SkeletonMesh", top_mesh);
        Require(top_refs._errors.empty() && top_refs._references.size() == 1u && top_refs._references.front()._guid == top &&
                    top_refs._references.front()._origin_field == "Skeleton", "top-level Mesh target overrides the inactive nested import setting");
        const String scene = "{\"_header\":{\"_dependencies\":[]},\"_entities\":[{\"_has_static_mesh_component\":true,\"_static_mesh_component\":{\"_mesh_guid\":\"" +
            mesh_guid.ToString() + "\",\"_material_guids\":[\"" + material.ToString() + "\"]}}]}";
        const auto scene_refs = ExtractAssetDocumentReferences("Scene", scene);
        Require(std::any_of(scene_refs._references.begin(), scene_refs._references.end(), [&](const auto &reference)
            { return reference._guid == mesh_guid && !reference._allow_unresolved && reference._kind == EAssetReferenceKind::kRuntimeRequired; }),
                "Scene Mesh remains a strict Required payload");
        Require(std::any_of(scene_refs._references.begin(), scene_refs._references.end(), [&](const auto &reference)
            { return reference._guid == material && reference._allow_unresolved && reference._kind == EAssetReferenceKind::kRuntimeRequired; }),
                "Scene material on an actual Mesh may use the existing embedded-material fallback");
    }

    void CheckWidgetReferences()
    {
        String document = R"json({"_header":{"_dependencies":[{"_guid":"$IMAGE","_type":"kRuntime"}]},"_root":{
            "_type_name":"Ailu::UI::Canvas","_name":"Root","_children":[{
                "_type_name":"Ailu::UI::Border","_name":"Panel","_background":{"_type":2,"_texture_guid":"$BORDER"},"_children":[
                    {"_type_name":"Ailu::UI::Image","_name":"Icon","_texture_guid":"$IMAGE"},
                    {"_type_name":"Ailu::UI::ProgressBar","_name":"Active","_background":{"_type":"kBackdropBlur","_texture_guid":"$BLUR"},
                        "_fill":{"_type":2,"_texture_guid":"$FILL"}},
                    {"_type_name":"Ailu::UI::ProgressBar","_name":"Inactive","_background":{"_type":"kColor","_texture_guid":"$COLOR"},
                        "_fill":{"_type":"kNone","_texture_guid":"$NONE"}},
                    {"_type_name":"Ailu::UI::ProgressBar","_name":"MissingType","_background":{"_texture_guid":"$MISSING"},
                        "_fill":{"_type":3,"_texture_guid":"$NINE"}},
                    {"_type_name":"Ailu::UI::Button","_name":"Button","_texture_guid":"$BUTTON"}
                ]}]}})json";
        u32 value = 80u;
        for (const char *token : {"$IMAGE", "$BORDER", "$BLUR", "$FILL", "$COLOR", "$NONE", "$MISSING", "$NINE", "$BUTTON"})
        {
            const String guid = MakeGuid(value++).ToString();
            for (size_t offset = document.find(token); offset != String::npos; offset = document.find(token, offset + guid.size()))
            {
                document.replace(offset, std::char_traits<char>::length(token), guid);
            }
        }
        const auto extracted = ExtractAssetDocumentReferences("WidgetAsset", document);
        Require(extracted._errors.empty(), "nested Widget tree uses typed Image and ProgressBar extraction");
        for (const u32 guid : {80u, 82u, 83u, 87u})
        {
            Require(std::any_of(extracted._references.begin(), extracted._references.end(), [&](const AssetReference &reference)
                { return reference._guid == MakeGuid(guid) && reference._kind == EAssetReferenceKind::kRuntimeRequired && reference._expected_type == "Texture2D" && !reference._allow_unresolved; }),
                    "Image and active Texture NineSlice BackdropBlur brush references are Required");
        }
        for (const u32 guid : {81u, 88u})
        {
            Require(std::none_of(extracted._references.begin(), extracted._references.end(), [&](const AssetReference &reference)
                { return reference._guid == MakeGuid(guid); }), "unsupported direct fields and node residue do not become asset references");
        }
        for (const u32 guid : {84u, 85u, 86u})
        {
            Require(std::any_of(extracted._references.begin(), extracted._references.end(), [&](const AssetReference &reference)
                { return reference._guid == MakeGuid(guid) && reference._kind == EAssetReferenceKind::kOptionalRuntime; }) &&
                std::none_of(extracted._references.begin(), extracted._references.end(), [&](const AssetReference &reference)
                { return reference._guid == MakeGuid(guid) && reference._kind == EAssetReferenceKind::kRuntimeRequired; }),
                    "inactive/default Color/None Progress brushes retain package metadata without preloading textures");
        }
        Require(std::all_of(extracted._references.begin(), extracted._references.end(), [&](const AssetReference &reference)
            { return reference._guid != MakeGuid(80u) || reference._kind == EAssetReferenceKind::kRuntimeRequired; }),
                "a duplicate legacy header edge cannot downgrade a typed Widget Required Texture");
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
    // Type::Find's lazy reflection lookup logs before registration; no ResourceMgr or graphics bootstrap is needed.
    Allocator::Init();
    LogMgr::Init();
    struct FoundationScope
    {
        ~FoundationScope()
        {
            Allocator::Shutdown();
            LogMgr::Shutdown();
        }
    } foundation_scope;
    try
    {
        Require(AssetSystem::TryGet() == nullptr && Render::g_pGfxContext == nullptr, "No mounted resource system or graphics device is needed");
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
        CheckWorkerDocumentReferences();
        CheckWidgetReferences();
        CheckFallbackAndMeshTargetPolicy();
        SceneAssetDocument empty;
        Require(ExtractSceneAssetReferences(empty).empty(), "An empty Scene has no invented dependencies");
        Require(AssetSystem::TryGet() == nullptr && Render::g_pGfxContext == nullptr, "Extraction does not mount resources or initialize graphics");
        std::cout << "AssetReferencesSmoke PASS scene=" << scene_references.size() << " prefab=" << prefab_references.size() << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetReferencesSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
