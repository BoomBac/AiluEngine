#include "Scene/Components/ScriptComponents.h"
#include "Assets/AssetReferences.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/SpriteDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/PrefabAsset.h"
#include "Framework/Script/ScriptDeclarations.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxDependencies.h"
#include "Terrain/TerrainRuntime.h"

#include <Ext/rapidjson/inc/document.h>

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

        // Save may cache optional light/medium bindings in Header.Dependencies. Mirror JSON
        // typed-field precedence without weakening any other required uses.
        void ApplyOptionalLightingHeaderFallback(Vector<AssetReference> &references)
        {
            for (auto &header : references)
            {
                if (header._origin_field != "Header.Dependencies" ||
                    header._kind != EAssetReferenceKind::kRuntimeRequired ||
                    header._dependency_type != EAssetDependencyType::kRuntime)
                    continue;
                bool optional_lighting = false;
                bool another_required = false;
                for (const auto &typed : references)
                {
                    if (typed._guid != header._guid || typed._origin_field == "Header.Dependencies")
                        continue;
                    if (typed._origin_field.ends_with(".Environment.AerosolWeatherTexture") ||
                        typed._origin_field.ends_with(".Light.IESProfile"))
                        optional_lighting = true;
                    else if (typed._kind == EAssetReferenceKind::kRuntimeRequired && !typed._allow_unresolved)
                        another_required = true;
                }
                if (optional_lighting && !another_required)
                {
                    header._kind = EAssetReferenceKind::kOptionalRuntime;
                    header._allow_unresolved = true;
                }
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
            if (entity._has_terrain_component && !Guid(entity._terrain_component._asset_guid).IsEmpty())
            {
                references.push_back({Guid(entity._terrain_component._asset_guid), Guid::EmptyGuid(), EAssetReferenceKind::kRuntimeRequired,
                                      prefix + ".Terrain.Asset", EAssetDependencyType::kRuntime, {}, "TerrainAsset"});
            }
            if (entity._has_foliage_component)
            {
                for (u32 index = 0u; index < entity._foliage_component._layers.size(); ++index)
                {
                    const auto &layer = entity._foliage_component._layers[index];
                    AddReference(references, layer._mesh_guid, std::format("{}.Foliage.Layers[{}].Mesh", prefix, index));
                    AddReference(references, layer._material_guid, std::format("{}.Foliage.Layers[{}].Material", prefix, index));
                    for (u32 lod_index = 0u; lod_index < layer._lods.size(); ++lod_index)
                    {
                        const auto &lod = layer._lods[lod_index];
                        AddReference(references, lod._mesh_guid,
                                     std::format("{}.Foliage.Layers[{}].Lods[{}].Mesh", prefix, index, lod_index));
                        AddReference(references, lod._material_guid,
                                     std::format("{}.Foliage.Layers[{}].Lods[{}].Material", prefix, index, lod_index));
                    }
                }
            }
            if (entity._has_sprite_renderer_component)
            {
                AddReference(references, entity._sprite_renderer_component._sprite_guid, prefix + ".Sprite.Sprite");
                AddReference(references, entity._sprite_renderer_component._material_guid, prefix + ".Sprite.Material");
            }
            if (entity._has_light_component)
            {
                const Guid profile(entity._light_component._light._ies_profile_guid);
                if (!profile.IsEmpty())
                    references.push_back({profile, Guid::EmptyGuid(), EAssetReferenceKind::kRuntimeRequired,
                        prefix + ".Light.IESProfile", EAssetDependencyType::kRuntime, {}, "Texture2D", true});
            }
            if (entity._has_local_volumetric_cloud_component)
                AddReference(references, entity._local_volumetric_cloud_component._density_texture, prefix + ".LocalVolumetricCloud.Density");
            if (entity._has_environment_component)
            {
                AddReference(references, entity._environment_component._texture_guid, prefix + ".Environment.Texture");
                AddReference(references, entity._environment_component._default_weather_preset_guid, prefix + ".Environment.DefaultWeatherPreset");
                AddReference(references, entity._environment_component._background_texture_guid, prefix + ".Environment.BackgroundTexture");
                AddReference(references, entity._environment_component._cloud_coverage_texture_guid, prefix + ".Environment.CloudCoverageTexture");
                AddReference(references, entity._environment_component._cloud_structure_atlas_guid, prefix + ".Environment.CloudStructureAtlas");
                const Guid aerosol_guid(entity._environment_component._aerosol_weather_texture_guid);
                if (!aerosol_guid.IsEmpty())
                    references.push_back({aerosol_guid, Guid::EmptyGuid(), EAssetReferenceKind::kOptionalRuntime,
                        prefix + ".Environment.AerosolWeatherTexture", EAssetDependencyType::kRuntime, {}, "Texture2D", true});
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
        ApplyOptionalLightingHeaderFallback(references);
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
        ApplyOptionalLightingHeaderFallback(references);
        return references;
    }

    namespace
    {
        using ReferenceJson = rapidjson::Value;

        const ReferenceJson *ReferenceField(const ReferenceJson &object, const char *name)
        {
            if (!object.IsObject())
                return nullptr;
            const auto field = object.FindMember(name);
            return field == object.MemberEnd() ? nullptr : &field->value;
        }

        String ReferenceString(const ReferenceJson *value)
        {
            return value != nullptr && value->IsString() ? String(value->GetString(), value->GetStringLength()) : String{};
        }

        bool ReferenceFlag(const ReferenceJson &object, const char *name, bool fallback)
        {
            const auto *value = ReferenceField(object, name);
            return value != nullptr && value->IsBool() ? value->GetBool() : fallback;
        }

        void AddJsonReference(AssetReferenceExtraction &result, const ReferenceJson *value, String origin,
                              EAssetReferenceKind kind = EAssetReferenceKind::kRuntimeRequired, String expected_type = {}, bool allow_unresolved = false)
        {
            if (value == nullptr)
                return;
            if (!value->IsString())
            {
                result._errors.push_back(origin + ": asset reference must be a GUID string");
                return;
            }
            const Guid guid(ReferenceString(value));
            if (!guid.IsEmpty())
            {
                result._references.push_back({guid, Guid::EmptyGuid(), kind, std::move(origin),
                    kind == EAssetReferenceKind::kBuildInput ? EAssetDependencyType::kBuild : EAssetDependencyType::kRuntime,
                    {}, std::move(expected_type), allow_unresolved});
            }
        }

        template<typename TCallback>
        void ForEachReferenceArray(const ReferenceJson &object, const char *field, TCallback &&callback)
        {
            const auto *values = ReferenceField(object, field);
            if (values == nullptr || !values->IsArray())
                return;
            u32 index = 0u;
            for (const auto &value : values->GetArray())
            {
                callback(value, index++);
            }
        }

        void CollectJsonEntityReferences(AssetReferenceExtraction &result, const ReferenceJson &entity, const String &prefix,
                                         EAssetReferenceKind kind)
        {
            const auto component = [&](const char *field, const char *legacy_flag) -> const ReferenceJson *
            {
                const auto *value = ReferenceField(entity, field);
                return ReferenceFlag(entity, legacy_flag, value != nullptr) ? value : nullptr;
            };
            const auto collect = [&](const ReferenceJson *value, const char *field, String origin, String expected_type = {})
            {
                if (value != nullptr)
                    AddJsonReference(result, ReferenceField(*value, field), prefix + std::move(origin), kind, std::move(expected_type));
            };
            const auto material_array = [&](const ReferenceJson &value, const String &origin)
            {
                const bool mesh_fallback = kind == EAssetReferenceKind::kRuntimeRequired &&
                    !Guid(ReferenceString(ReferenceField(value, "_mesh_guid"))).IsEmpty();
                ForEachReferenceArray(value, "_material_guids", [&](const auto &guid, u32 index)
                {
                    AddJsonReference(result, &guid, std::format("{}{}.Materials[{}]", prefix, origin, index), kind, "Material", mesh_fallback);
                });
            };
            if (const auto *script = component("_script_component", "_has_script_component"))
            {
                collect(script, "_script_asset", ".Script.Asset", "ScriptAsset");
                ForEachReferenceArray(*script, "_properties", [&](const auto &property, u32 index)
                {
                    const auto *type = ReferenceField(property, "_type");
                    const bool asset = type != nullptr && ((type->IsString() && ReferenceString(type) == "kAsset") ||
                                                           (type->IsUint() && type->GetUint() == static_cast<u32>(ECS::EScriptPropertyType::kAsset)));
                    if (asset && !ReferenceFlag(property, "_is_orphan", false) && ReferenceFlag(property, "_is_override", true))
                    {
                        AddJsonReference(result, ReferenceField(property, "_guid_value"),
                                          std::format("{}.Script.Properties[{}]", prefix, index), kind);
                    }
                });
            }
            if (const auto *mesh = component("_static_mesh_component", "_has_static_mesh_component"))
            {
                collect(mesh, "_mesh_guid", ".StaticMesh.Mesh", "Mesh");
                material_array(*mesh, ".StaticMesh");
            }
            if (const auto *mesh = component("_skeleton_mesh_component", "_has_skeleton_mesh_component"))
            {
                collect(mesh, "_mesh_guid", ".SkeletonMesh.Mesh", "SkeletonMesh");
                collect(mesh, "_anim_clip_guid", ".SkeletonMesh.AnimationClip", "AnimationClip");
                material_array(*mesh, ".SkeletonMesh");
            }
            if (const auto *animator = component("_animator_component", "_has_animator_component"))
            {
                collect(animator, "_controller_guid", ".Animator.Controller", "AnimationControllerAsset");
                collect(animator, "_clip_guid", ".Animator.Clip", "AnimationClip");
            }
            collect(component("_vfx_component", "_has_vfx_component"), "_asset_guid", ".Vfx.Asset", "VfxAsset");
            collect(component("_terrain_component", "_has_terrain_component"), "_asset_guid", ".Terrain.Asset", "TerrainAsset");
            if (const auto *foliage = component("_foliage_component", "_has_foliage_component"))
            {
                if (const auto *layers = ReferenceField(*foliage, "_layers"); layers != nullptr && layers->IsArray())
                {
                    for (rapidjson::SizeType index = 0u; index < layers->Size(); ++index)
                    {
                        const auto &layer = (*layers)[index];
                        if (!layer.IsObject())
                            continue;
                        bool visited_lods = false;
                        if (const auto *lods = ReferenceField(layer, "_lods"); lods != nullptr && lods->IsArray() && !lods->Empty())
                        {
                            visited_lods = true;
                            for (rapidjson::SizeType lod_index = 0u; lod_index < lods->Size(); ++lod_index)
                            {
                                const auto &lod = (*lods)[lod_index];
                                if (!lod.IsObject())
                                    continue;
                                AddJsonReference(result, ReferenceField(lod, "_mesh_guid"),
                                                 std::format("{}.Foliage.Layers[{}].Lods[{}].Mesh", prefix, index, lod_index),
                                                 EAssetReferenceKind::kRuntimeRequired, "Mesh");
                                AddJsonReference(result, ReferenceField(lod, "_material_guid"),
                                                 std::format("{}.Foliage.Layers[{}].Lods[{}].Material", prefix, index, lod_index),
                                                 EAssetReferenceKind::kRuntimeRequired, "Material");
                            }
                        }
                        if (!visited_lods)
                        {
                            AddJsonReference(result, ReferenceField(layer, "_mesh_guid"),
                                             std::format("{}.Foliage.Layers[{}].Mesh", prefix, index),
                                             EAssetReferenceKind::kRuntimeRequired, "Mesh");
                            AddJsonReference(result, ReferenceField(layer, "_material_guid"),
                                             std::format("{}.Foliage.Layers[{}].Material", prefix, index),
                                             EAssetReferenceKind::kRuntimeRequired, "Material");
                        }
                    }
                }
            }
            if (const auto *sprite = component("_sprite_renderer_component", "_has_sprite_renderer_component"))
            {
                collect(sprite, "_sprite_guid", ".Sprite.Sprite", "Sprite");
                collect(sprite, "_material_guid", ".Sprite.Material", "Material");
            }
            if (const auto *light = component("_light_component", "_has_light_component"))
                if (const auto *data = ReferenceField(*light, "_light"))
                    AddJsonReference(result, ReferenceField(*data, "_ies_profile_guid"),
                        prefix + ".Light.IESProfile", EAssetReferenceKind::kRuntimeRequired, "Texture2D", true);
            if (const auto *cloud = component("_local_volumetric_cloud_component", "_has_local_volumetric_cloud_component"))
                collect(cloud, "_density_texture", ".LocalVolumetricCloud.Density", "Texture3D");
            if (const auto *environment = component("_environment_component", "_has_environment_component"))
            {
                collect(environment, "_texture_guid", ".Environment.Texture", "Texture2D");
                collect(environment, "_background_texture_guid", ".Environment.BackgroundTexture", "Texture2D");
                collect(environment, "_default_weather_preset_guid", ".Environment.DefaultWeatherPreset", "WeatherPreset");
                collect(environment, "_cloud_coverage_texture_guid", ".Environment.CloudCoverageTexture", "Texture2D");
                collect(environment, "_cloud_structure_atlas_guid", ".Environment.CloudStructureAtlas", "Texture2D");
                AddJsonReference(result, ReferenceField(*environment, "_aerosol_weather_texture_guid"),
                    prefix + ".Environment.AerosolWeatherTexture", EAssetReferenceKind::kOptionalRuntime, "Texture2D", true);
            }
            collect(component("_light_probe_group_component", "_has_light_probe_group_component"),
                      "_baked_data_guid", ".LightProbeGroup.BakedData", "StaticDiffuseProbeData");
        }

        void CollectJsonWidgetReferences(AssetReferenceExtraction &result, const ReferenceJson &element, const String &path)
        {
            String type_name = ReferenceString(ReferenceField(element, "_type_name"));
            if (const auto separator = type_name.rfind("::"); separator != String::npos)
                type_name.erase(0u, separator + 2u);
            if (type_name == "Image")
                AddJsonReference(result, ReferenceField(element, "_texture_guid"), path + "._texture_guid",
                                  EAssetReferenceKind::kRuntimeRequired, "Texture2D");
            const auto collect_brush = [&](const ReferenceJson &owner, const char *field, const String &owner_path, bool active_runtime)
            {
                const auto *brush = ReferenceField(owner, field);
                if (brush == nullptr || !brush->IsObject())
                    return;
                const auto *type = ReferenceField(*brush, "_type");
                const String type_value = ReferenceString(type);
                const bool active = type != nullptr &&
                    ((type->IsString() && type_value != "kNone" && type_value != "kColor") ||
                     (type->IsInt() && type->GetInt() != 0 && type->GetInt() != 1));
                // Package closure retains authored fields even when masked/inactive; only actual eager brush use requests payloads.
                AddJsonReference(result, ReferenceField(*brush, "_texture_guid"), owner_path + "." + field + "._texture_guid",
                                  active_runtime && active ? EAssetReferenceKind::kRuntimeRequired : EAssetReferenceKind::kOptionalRuntime, "Texture2D");
            };
            if (type_name == "ProgressBar")
            {
                collect_brush(element, "_background", path, true);
                collect_brush(element, "_fill", path, true);
            }
            if (const auto *style = ReferenceField(element, "_style_override"); style != nullptr && style->IsObject())
            {
                const String style_path = path + "._style_override";
                if (type_name == "Canvas" || type_name == "LinearBox" || type_name == "HorizontalBox" || type_name == "VerticalBox" ||
                    type_name == "Text" || type_name == "Image" || type_name == "Border")
                {
                    collect_brush(*style, "_background", style_path, false);
                    collect_brush(*style, "_foreground", style_path, false);
                }
                else if (type_name == "Button")
                {
                    for (const char *state : {"_normal", "_hovered", "_pressed", "_focused", "_disabled"})
                    {
                        if (const auto *value = ReferenceField(*style, state); value != nullptr && value->IsObject())
                            collect_brush(*value, "_background", style_path + "." + state, false);
                    }
                }
            }
            ForEachReferenceArray(element, "_children", [&](const auto &child, u32 index)
            {
                const String name = ReferenceString(ReferenceField(child, "_name"));
                CollectJsonWidgetReferences(result, child, path + "/" + (name.empty() ? std::to_string(index) : name));
            });
        }

        void CollectJsonHeaderReferences(AssetReferenceExtraction &result, const ReferenceJson &document, bool script)
        {
            const auto *header = ReferenceField(document, "_header");
            if (header == nullptr || !header->IsObject())
            {
                result._errors.emplace_back("Asset document has no object header");
                return;
            }
            ForEachReferenceArray(*header, "_dependencies", [&](const auto &dependency, u32 index)
            {
                const auto *type_field = ReferenceField(dependency, "_type");
                const String type = ReferenceString(type_field);
                EAssetDependencyType dependency_type = EAssetDependencyType::kRuntime;
                if (type == "kBuild" || (type_field != nullptr && type_field->IsUint() && type_field->GetUint() == 1u))
                    dependency_type = EAssetDependencyType::kBuild;
                else if (type == "kBuildAndRuntime" || (type_field != nullptr && type_field->IsUint() && type_field->GetUint() == 2u))
                    dependency_type = EAssetDependencyType::kBuildAndRuntime;
                else if (!type.empty() && type != "kRuntime" && type != "kHard" && type != "kSoft" && type != "kEditorOnly")
                {
                    result._errors.push_back(std::format("Header.Dependencies[{}]: unknown dependency type {}", index, type));
                    return;
                }
                // Script runtime header edges cache former source declarations; current source supplies those edges.
                if (script && dependency_type == EAssetDependencyType::kRuntime)
                    return;
                const Guid guid(ReferenceString(ReferenceField(dependency, "_guid")));
                const bool preview_mesh = std::any_of(result._references.begin(), result._references.end(), [&](const AssetReference &reference)
                {
                    return reference._guid == guid && reference._origin_field == "PreviewMesh" && reference._kind == EAssetReferenceKind::kBuildInput;
                });
                if (preview_mesh)
                    dependency_type = EAssetDependencyType::kBuild;
                EAssetReferenceKind kind = script || dependency_type == EAssetDependencyType::kBuild ? EAssetReferenceKind::kBuildInput
                    : EAssetReferenceKind::kRuntimeRequired;
                // Typed fields define loading semantics even when a legacy header cached the same OnDemand dependency.
                const auto typed = std::find_if(result._references.begin(), result._references.end(),
                    [&](const AssetReference &reference) { return reference._guid == guid; });
                if (typed != result._references.end() && kind == EAssetReferenceKind::kRuntimeRequired)
                    kind = typed->_kind;
                const bool allow_unresolved = typed != result._references.end() &&
                    std::all_of(result._references.begin(), result._references.end(), [&](const AssetReference &reference)
                    {
                        return reference._guid != guid || reference._allow_unresolved;
                    });
                const size_t previous_size = result._references.size();
                AddJsonReference(result, ReferenceField(dependency, "_guid"), "Header.Dependencies", kind, {}, allow_unresolved);
                if (result._references.size() != previous_size)
                    result._references.back()._dependency_type = dependency_type;
            });
        }
    }

    AssetReferenceExtraction ExtractAssetDocumentReferences(StringView type_name, StringView document_text)
    {
        AssetReferenceExtraction result;
        if (document_text.empty() || document_text.find('\0') != StringView::npos)
        {
            result._errors.emplace_back("Asset document bytes are empty or contain embedded NUL");
            return result;
        }
        rapidjson::Document document;
        document.Parse<rapidjson::kParseValidateEncodingFlag>(document_text.data(), document_text.size());
        if (document.HasParseError() || !document.IsObject())
        {
            result._errors.emplace_back("Asset document is not a valid JSON object");
            return result;
        }
        const auto separator = type_name.rfind("::");
        const StringView type = separator == StringView::npos ? type_name : type_name.substr(separator + 2u);
        const bool prefab = type == "PrefabAsset" || type == "PrefabAssetDocument";
        const bool script = type == "ScriptAsset";
        if (type == "Scene" || prefab)
        {
            ForEachReferenceArray(document, "_entities", [&](const auto &entry, u32 index)
            {
                const auto *entity = prefab ? ReferenceField(entry, "_entity") : &entry;
                if (entity != nullptr)
                    CollectJsonEntityReferences(result, *entity, std::format("Entities[{}]", index),
                        prefab ? EAssetReferenceKind::kOptionalRuntime : EAssetReferenceKind::kRuntimeRequired);
            });
            if (!prefab)
            {
                ForEachReferenceArray(document, "_prefab_instances", [&](const auto &instance, u32 index)
                {
                    AddJsonReference(result, ReferenceField(instance, "_prefab_asset"), std::format("PrefabInstances[{}].Prefab", index),
                                      EAssetReferenceKind::kRuntimeRequired, "PrefabAssetDocument");
                });
                AddJsonReference(result, ReferenceField(document, "_game_ui_asset_guid"), "GameUIAsset",
                                  EAssetReferenceKind::kRuntimeRequired, "WidgetAsset");
            }
        }
        else if (type == "Material")
        {
            AddJsonReference(result, ReferenceField(document, "_shader_guid"), "Shader", EAssetReferenceKind::kRuntimeRequired, "Shader", true);
            ForEachReferenceArray(document, "_texture_properties", [&](const auto &property, u32 index)
            {
                AddJsonReference(result, ReferenceField(property, "_texture_guid"), std::format("TextureProperties[{}]", index),
                                  EAssetReferenceKind::kRuntimeRequired, "Texture2D", true);
            });
        }
        else if (type == "Mesh" || type == "SkeletonMesh")
        {
            const auto *skeleton = ReferenceField(document, "_skeleton");
            if (!Guid(ReferenceString(skeleton)).IsEmpty())
                AddJsonReference(result, skeleton, "Skeleton", EAssetReferenceKind::kRuntimeRequired, "SkeletonAsset", true);
            else if (const auto *setting = ReferenceField(document, "_import_setting"))
                AddJsonReference(result, ReferenceField(*setting, "_skeleton"), "ImportSetting.Skeleton",
                                  EAssetReferenceKind::kRuntimeRequired, "SkeletonAsset", true);
            ForEachReferenceArray(document, "_materials", [&](const auto &guid, u32 index)
            {
                AddJsonReference(result, &guid, std::format("Materials[{}]", index), EAssetReferenceKind::kRuntimeRequired, "Material");
            });
        }
        else if (type == "Sprite" || type == "SpriteAtlas")
        {
            AddJsonReference(result, ReferenceField(document, "_texture"), "Texture", EAssetReferenceKind::kRuntimeRequired, "Texture2D", true);
        }
        else if (type == "AnimationClip")
        {
            AddJsonReference(result, ReferenceField(document, "_skeleton"), "Skeleton", EAssetReferenceKind::kOptionalRuntime, "SkeletonAsset");
            AddJsonReference(result, ReferenceField(document, "_preview_mesh_guid"), "PreviewMesh", EAssetReferenceKind::kBuildInput, "Mesh");
            ForEachReferenceArray(document, "_sprite_frames", [&](const auto &frame, u32 index)
            {
                AddJsonReference(result, ReferenceField(frame, "_sprite"), std::format("SpriteFrames[{}]", index),
                                  EAssetReferenceKind::kOptionalRuntime, "Sprite");
            });
        }
        else if (type == "AnimationControllerAsset")
        {
            ForEachReferenceArray(document, "_states", [&](const auto &state, u32 index)
            {
                if (const auto *motion = ReferenceField(state, "_motion"))
                    AddJsonReference(result, ReferenceField(*motion, "_asset"), std::format("States[{}].Motion", index),
                                      EAssetReferenceKind::kOptionalRuntime);
            });
        }
        else if (type == "BlendSpaceAsset")
        {
            ForEachReferenceArray(document, "_samples", [&](const auto &sample, u32 index)
            {
                AddJsonReference(result, ReferenceField(sample, "_clip"), std::format("Samples[{}]", index),
                                  EAssetReferenceKind::kOptionalRuntime, "AnimationClip");
            });
        }
        else if (type == "WidgetAsset" || type == "WidgetAssetDocument")
        {
            if (const auto *root = ReferenceField(document, "_root"))
            {
                const String name = ReferenceString(ReferenceField(*root, "_name"));
                CollectJsonWidgetReferences(result, *root, name.empty() ? "Root" : "Root/" + name);
            }
        }
        else if (type == "TerrainAsset")
        {
            result._references.push_back({Guid(kTerrainShaderGuid), Guid::EmptyGuid(), EAssetReferenceKind::kOptionalRuntime,
                                          "Terrain.Shader", EAssetDependencyType::kRuntime, kTerrainShaderUri, "Shader"});
            ForEachReferenceArray(document, "_layers", [&](const auto &layer, u32 index)
            {
                for (const char *field : {"_albedo", "_normal", "_mask"})
                {
                    AddJsonReference(result, ReferenceField(layer, field), std::format("Terrain.Layers[{}].{}", index, field),
                                      EAssetReferenceKind::kOptionalRuntime, "Texture2D");
                }
            });
        }
        else if (type == "VfxAsset" || type == "VfxAssetDocument")
        {
            VfxEffectDesc description;
            VfxCodecResult validation;
            const auto *header = ReferenceField(document, "_header");
            const Guid guid(header ? ReferenceString(ReferenceField(*header, "_guid")) : String{});
            if (!DecodeVfxAssetDocument(document_text, guid, description, &validation))
                result._errors.push_back(validation._error_code + ": " + validation._message);
            else
                result._references = CollectVfxAssetReferences(description);
        }
        else if (!script && type != "Texture2D" && type != "Texture3D" && type != "Shader" && type != "ComputeShader" &&
                 type != "RayTracingShader" && type != "AudioClip" && type != "Skeleton" && type != "SkeletonAsset" &&
                 type != "InputActionAsset" && type != "GraphAsset" && type != "StaticDiffuseProbeData" && type != "WeatherPreset")
        {
            result._errors.emplace_back("No typed asset reference extractor for " + String(type_name));
        }
        CollectJsonHeaderReferences(result, document, script);
        return result;
    }

    AssetReferenceExtraction ExtractScriptAssetReferences(StringView source)
    {
        AssetReferenceExtraction result;
        const auto analysis = AnalyzeScriptDeclarations(source);
        for (const auto &resource : analysis._resources)
        {
            AssetReference reference;
            reference._kind = EAssetReferenceKind::kOptionalRuntime;
            reference._origin_field = std::format("Script.Properties[{}] (line {})", resource._name, resource._line);
            reference._expected_type = resource._asset_type;
            if (resource._reference.find("://") != String::npos)
                reference._uri = resource._reference;
            else
                reference._guid = Guid(resource._reference);
            if (!reference._guid.IsEmpty() || !reference._uri.empty())
                result._references.emplace_back(std::move(reference));
        }
        return result;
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
