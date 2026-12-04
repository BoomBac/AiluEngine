#include "Assets/AssetReferences.h"
#include "Assets/AssetDocument.h"
#include "Assets/PrefabAsset.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <utility>

namespace Ailu
{
    namespace
    {
        void AddReference(Vector<AssetReference> &references, const Guid &guid, String origin)
        {
            if (!guid.IsEmpty())
            {
                references.push_back({guid, Guid::EmptyGuid(), EAssetReferenceKind::kRuntimeRequired, std::move(origin)});
            }
        }

        void AddReference(Vector<AssetReference> &references, const String &guid, String origin)
        {
            if (!guid.empty())
            {
                AddReference(references, Guid(guid), std::move(origin));
            }
        }

        void CollectHeaderReferences(Vector<AssetReference> &references, const AssetDocumentHeader &header)
        {
            for (const AssetDependency &dependency : header._dependencies)
            {
                if (dependency._guid.IsEmpty())
                {
                    continue;
                }
                const EAssetReferenceKind kind = dependency._type == EAssetDependencyType::kBuild ? EAssetReferenceKind::kBuildInput
                                                                                               : EAssetReferenceKind::kRuntimeRequired;
                references.push_back({dependency._guid, Guid::EmptyGuid(), kind, "Header.Dependencies", dependency._type});
            }
        }

        void CollectSceneEntityReferences(Vector<AssetReference> &references, const SceneEntityDocument &entity, u32 entity_index)
        {
            const String prefix = std::format("Entities[{}]", entity_index);
            if (entity._has_script_component)
            {
                AddReference(references, entity._script_component._script_asset, prefix + ".Script.Asset");
                for (u32 index = 0u; index < entity._script_component._properties.size(); ++index)
                {
                    const ECS::ScriptPropertyData &property = entity._script_component._properties[index];
                    if (property._type == ECS::EScriptPropertyType::kAsset && !property._is_orphan && property._is_override)
                    {
                        AddReference(references, property._guid_value, std::format("{}.Script.Properties[{}]", prefix, index));
                    }
                }
            }
            if (entity._has_static_mesh_component)
            {
                AddReference(references, entity._static_mesh_component._mesh_guid, prefix + ".StaticMesh.Mesh");
                for (u32 index = 0u; index < entity._static_mesh_component._material_guids.size(); ++index)
                {
                    AddReference(references, entity._static_mesh_component._material_guids[index],
                                     std::format("{}.StaticMesh.Materials[{}]", prefix, index));
                }
            }
            if (entity._has_skeleton_mesh_component)
            {
                AddReference(references, entity._skeleton_mesh_component._mesh_guid, prefix + ".SkeletonMesh.Mesh");
                AddReference(references, entity._skeleton_mesh_component._anim_clip_guid, prefix + ".SkeletonMesh.AnimationClip");
                for (u32 index = 0u; index < entity._skeleton_mesh_component._material_guids.size(); ++index)
                {
                    AddReference(references, entity._skeleton_mesh_component._material_guids[index],
                                     std::format("{}.SkeletonMesh.Materials[{}]", prefix, index));
                }
            }
            if (entity._has_animator_component)
            {
                AddReference(references, entity._animator_component._controller_guid, prefix + ".Animator.Controller");
                AddReference(references, entity._animator_component._clip_guid, prefix + ".Animator.Clip");
            }
            if (entity._has_vfx_component)
            {
                AddReference(references, entity._vfx_component._asset_guid, prefix + ".Vfx.Asset");
            }
            if (entity._has_sprite_renderer_component)
            {
                AddReference(references, entity._sprite_renderer_component._sprite_guid, prefix + ".Sprite.Sprite");
                AddReference(references, entity._sprite_renderer_component._material_guid, prefix + ".Sprite.Material");
            }
            if (entity._has_environment_component)
            {
                AddReference(references, entity._environment_component._texture_guid, prefix + ".Environment.Texture");
                AddReference(references, entity._environment_component._background_texture_guid, prefix + ".Environment.BackgroundTexture");
            }
            if (entity._has_light_probe_group_component)
            {
                AddReference(references, entity._light_probe_group_component._baked_data_guid, prefix + ".LightProbeGroup.BakedData");
            }
        }
    }

    Vector<AssetReference> ExtractSceneAssetReferences(const SceneAssetDocument &document)
    {
        Vector<AssetReference> references;
        CollectHeaderReferences(references, document._header);
        for (u32 index = 0u; index < document._entities.size(); ++index)
        {
            CollectSceneEntityReferences(references, document._entities[index], index);
        }
        for (u32 index = 0u; index < document._prefab_instances.size(); ++index)
        {
            AddReference(references, document._prefab_instances[index]._prefab_asset, std::format("PrefabInstances[{}].Prefab", index));
        }
        AddReference(references, document._game_ui_asset_guid, "GameUIAsset");
        return references;
    }

    Vector<AssetReference> ExtractPrefabAssetReferences(const PrefabAssetDocument &document)
    {
        Vector<AssetReference> references;
        CollectHeaderReferences(references, document._header);
        for (u32 index = 0u; index < document._entities.size(); ++index)
        {
            CollectSceneEntityReferences(references, document._entities[index]._entity, index);
        }
        return references;
    }

    SubAssetExtraction ExtractMeshSubAssets(const Guid &owner_guid, const MeshAssetDocument &document)
    {
        SubAssetExtraction result;
        result._missing_embedded_manifest = document._embedded_materials.empty() &&
            std::any_of(document._materials.begin(), document._materials.end(), [](const String &guid) { return guid.empty(); });
        if (owner_guid.IsEmpty())
        {
            result._errors.emplace_back("Mesh sub-assets require an owner GUID");
            return result;
        }
        std::set<String> local_ids;
        for (const MeshEmbeddedMaterialDocument &material : document._embedded_materials)
        {
            if (material._local_id.empty())
            {
                result._errors.emplace_back("Embedded material manifest contains an empty local id");
                continue;
            }
            if (!local_ids.emplace(material._local_id).second)
            {
                continue;
            }
            SubAssetMetadata &metadata = result._sub_assets.emplace_back();
            metadata._guid = Guid(std::format("{}:EmbeddedMaterial:{}", owner_guid.ToString(), material._local_id));
            metadata._local_id = material._local_id;
            metadata._name = material._name;
            metadata._type = "Ailu::Render::Material";
            metadata._slot = material._slot;
            metadata._source_inputs = material._texture_paths;
            const auto add_alias = [&](u16 slot)
            {
                const Guid alias(std::format("{}:EmbeddedMaterial:{}", owner_guid.ToString(), slot));
                if (alias != metadata._guid &&
                    std::find(metadata._legacy_aliases.begin(), metadata._legacy_aliases.end(), alias) == metadata._legacy_aliases.end())
                {
                    metadata._legacy_aliases.push_back(alias);
                }
            };
            for (const u16 slot : material._legacy_slots)
            {
                add_alias(slot);
            }
            if (document._material_identity_version == 0u && material._legacy_slots.empty())
            {
                add_alias(material._slot);
            }
        }
        std::map<Guid, Guid> identity_owners;
        for (const SubAssetMetadata &metadata : result._sub_assets)
        {
            const auto register_identity = [&](const Guid &identity)
            {
                const auto [existing, inserted] = identity_owners.emplace(identity, metadata._guid);
                if (!inserted && existing->second != metadata._guid)
                {
                    result._errors.emplace_back(std::format("Embedded material identity {} maps to both {} and {}", identity.ToString(),
                                                          existing->second.ToString(), metadata._guid.ToString()));
                }
            };
            register_identity(metadata._guid);
            for (const Guid &alias : metadata._legacy_aliases)
            {
                register_identity(alias);
            }
        }
        return result;
    }

    SubAssetExtraction ExtractSpriteAtlasSubAssets(const Guid &owner_guid, const SpriteAtlasAssetDocument &document)
    {
        SubAssetExtraction result;
        if (owner_guid.IsEmpty())
        {
            result._errors.emplace_back("SpriteAtlas sub-assets require an owner GUID");
            return result;
        }
        std::set<Guid> sprite_guids;
        for (const SpriteAtlasEntryDocument &sprite : document._sprites)
        {
            if (sprite._guid.IsEmpty())
            {
                result._errors.emplace_back("SpriteAtlas manifest contains an empty sprite GUID");
                continue;
            }
            if (!sprite_guids.emplace(sprite._guid).second)
            {
                result._errors.emplace_back("SpriteAtlas manifest contains a duplicate sprite GUID: " + sprite._guid.ToString());
                continue;
            }
            SubAssetMetadata &metadata = result._sub_assets.emplace_back();
            metadata._guid = sprite._guid;
            metadata._local_id = sprite._guid.ToString();
            metadata._name = sprite._name;
            metadata._type = "Ailu::Render::Sprite";
        }
        return result;
    }

}
