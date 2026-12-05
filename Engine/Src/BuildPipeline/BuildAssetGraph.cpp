#include "Framework/Common/Utils.h"
#include "Framework/Core/FnvHash.h"
#include "BuildPipeline/BuildAssetGraph.h"

#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Assets/AssetDocument.h"
#include "Assets/PrefabAsset.h"
#include "Audio/AudioClipDocument.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "Graph/GraphAsset.h"
#include "Objects/JsonArchive.h"
#include "Project/Project.h"
#include "Render/2D/SpriteAtlas.h"
#include "Render/2D/Sprite.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Vfx/VfxCodec.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/istreamwrapper.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <functional>
#include <unordered_map>

namespace Ailu::Build
{
    namespace
    {
        namespace fs = std::filesystem;
        using JsonDocument = rapidjson::Document;
        using JsonValue = rapidjson::Value;

        constexpr u32 kBuildProfileVersion = 1u;
        constexpr u32 kBuildGraphVersion = 1u;

        struct AssetRecord
        {
            Guid _guid = Guid::EmptyGuid();
            EAssetDomain _domain = EAssetDomain::kProject;
            String _type;
            WString _logical_path;
            WString _system_path;
        };

        struct SubAssetRecord
        {
            Guid _guid = Guid::EmptyGuid();
            Guid _owner_guid = Guid::EmptyGuid();
            String _type;
            String _name;
        };

        struct PendingAsset
        {
            Guid _guid = Guid::EmptyGuid();
            bool _package_required = true;
            Vector<String> _chain;
        };

        using AssetTable = std::map<Guid, AssetRecord>;
        using SubAssetTable = std::map<Guid, SubAssetRecord>;

        bool HasSuffix(const String &value, const String &suffix)
        {
            return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
        }

        String DomainName(EAssetDomain domain)
        {
            switch (domain)
            {
            case EAssetDomain::kEngine: return "engine";
            case EAssetDomain::kProject: return "project";
            case EAssetDomain::kEditor: return "editor";
            case EAssetDomain::kRuntime: return "runtime";
            }
            return "unknown";
        }

        String ReferenceKindName(EBuildReferenceKind kind)
        {
            switch (kind)
            {
            case EBuildReferenceKind::kRuntimeRequired: return "runtime_required";
            case EBuildReferenceKind::kBuildInput: return "build_input";
            case EBuildReferenceKind::kOptionalRuntime: return "optional_runtime";
            }
            return "unknown";
        }

        String SeverityName(EBuildDiagnosticSeverity severity)
        {
            return severity == EBuildDiagnosticSeverity::kError ? "error" : "warning";
        }

        void AddDiagnostic(BuildGraphResult &result, String code, EBuildDiagnosticSeverity severity, Guid guid,
                           WString source, Vector<String> chain, String message)
        {
            const bool counts_as_missing = code == "MISSING_GUID" || code == "MISSING_DOCUMENT";
            result._diagnostics.push_back(BuildDiagnostic{std::move(code), severity, std::move(guid), std::move(source),
                                                          std::move(chain), std::move(message)});
            if (counts_as_missing)
                ++result._stats._missing_count;
        }

        bool ReadJsonFile(const WString &path, JsonDocument &document)
        {
            std::ifstream input(fs::path(path), std::ios::binary);
            if (!input)
                return false;
            rapidjson::IStreamWrapper stream(input);
            document.ParseStream(stream);
            return !document.HasParseError();
        }

        bool IsSafeRelativePath(const String &path)
        {
            if (path.empty() || path.find("://") != String::npos)
                return false;
            const fs::path parsed(ToWChar(path));
            return !parsed.is_absolute() && std::none_of(parsed.begin(), parsed.end(), [](const fs::path &part)
            {
                return part == L"..";
            });
        }

        bool LooksLikeGuid(const WString &value)
        {
            const String text = ToChar(value);
            if (text.size() != 36u)
                return false;
            for (u32 index = 0u; index < text.size(); ++index)
            {
                if (index == 8u || index == 13u || index == 18u || index == 23u)
                {
                    if (text[index] != '-')
                        return false;
                    continue;
                }
                if (!std::isxdigit(static_cast<unsigned char>(text[index])))
                    return false;
            }
            return true;
        }

        bool ReadRequiredString(const JsonValue &object, const char *name, String &out)
        {
            if (!object.IsObject() || !object.HasMember(name) || !object[name].IsString())
                return false;
            out.assign(object[name].GetString(), object[name].GetStringLength());
            return !out.empty();
        }

        bool ReadStringArray(const JsonValue &object, const char *name, Vector<WString> &out)
        {
            if (!object.HasMember(name) || !object[name].IsArray())
                return false;
            for (const auto &value : object[name].GetArray())
            {
                if (!value.IsString() || value.GetStringLength() == 0u)
                    return false;
                out.emplace_back(ToWChar(String(value.GetString(), value.GetStringLength())));
            }
            return true;
        }

        bool ValidateUri(const WString &uri, String &domain, String &relative)
        {
            const String text = ToChar(uri);
            const size_t separator = text.find("://");
            if (separator == String::npos)
                return false;
            domain = StringUtils::ToLowerAscii(text.substr(0u, separator));
            relative = text.substr(separator + 3u);
            return (domain == "engine" || domain == "project") && IsSafeRelativePath(relative);
        }

        WString NormalizeUri(const WString &uri)
        {
            String domain;
            String relative;
            if (!ValidateUri(uri, domain, relative))
                return {};
            const WString normalized = fs::path(ToWChar(relative)).lexically_normal().generic_wstring();
            return ToWChar(domain + "://" + ToChar(normalized));
        }

        WString NormalizeStartupSceneValues(const WString &startup_scene, const WString &asset_directory)
        {
            if (startup_scene.empty())
                return {};
            const WString uri = NormalizeUri(startup_scene);
            if (!uri.empty())
                return uri;
            if (PathUtils::IsSystemPath(startup_scene) || ToChar(startup_scene).find("://") != String::npos)
                return {};

            WString relative_path = PathUtils::FormatFilePath(startup_scene);
            const WString normalized_asset_directory = PathUtils::NormalizeRelativeDirectory(asset_directory);
            const WString asset_prefix = normalized_asset_directory.empty() ? WString{} : normalized_asset_directory + L'/';
            if (!asset_prefix.empty() && relative_path.starts_with(asset_prefix))
                relative_path = relative_path.substr(asset_prefix.size());
            const fs::path parsed(relative_path);
            if (relative_path.empty() || parsed.is_absolute() || parsed.has_root_name() ||
                std::any_of(parsed.begin(), parsed.end(), [](const fs::path &part) { return part == L".."; }))
                return {};
            return NormalizeUri(L"project://" + relative_path);
        }

        bool LoadProfile(const WString &path, const String &profile_name, BuildProfile &profile, BuildGraphResult &result)
        {
            JsonDocument document;
            if (!ReadJsonFile(path, document) || !document.IsObject() || !document.HasMember("version") ||
                !document["version"].IsUint() || document["version"].GetUint() != kBuildProfileVersion)
            {
                AddDiagnostic(result, "INVALID_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                              "BuildProfiles.json is missing or has an unsupported schema version");
                return false;
            }
            if (!document.HasMember("profiles") || !document["profiles"].IsObject() ||
                !document["profiles"].HasMember(profile_name.c_str()))
            {
                AddDiagnostic(result, "UNKNOWN_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                              "Requested build profile does not exist");
                return false;
            }

            const JsonValue &profile_value = document["profiles"][profile_name.c_str()];
            if (!profile_value.IsObject())
            {
                AddDiagnostic(result, "INVALID_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                              "Build profile must be an object");
                return false;
            }
            profile._version = document["version"].GetUint();
            profile._name = profile_name;
            if (!ReadRequiredString(profile_value, "platform", profile._platform) ||
                !ReadRequiredString(profile_value, "configuration", profile._configuration) ||
                !ReadStringArray(profile_value, "scenes", profile._scenes) || profile._scenes.empty() ||
                !ReadStringArray(profile_value, "additionalAssets", profile._additional_assets) ||
                !ReadRequiredString(profile_value, "dynamicReferencePolicy", profile._dynamic_reference_policy) ||
                !ReadRequiredString(profile_value, "packageFormat", profile._package_format))
            {
                AddDiagnostic(result, "INVALID_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                              "Build profile contains a missing or incorrectly typed required field");
                return false;
            }
            profile._shader_policy = "strict";
            if (profile_value.HasMember("shaderPolicy"))
            {
                if (!profile_value["shaderPolicy"].IsString())
                {
                    AddDiagnostic(result, "INVALID_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {}, "shaderPolicy must be a string");
                    return false;
                }
                profile._shader_policy = profile_value["shaderPolicy"].GetString();
            }
            if (profile_value.HasMember("startupSceneOverride"))
            {
                if (!profile_value["startupSceneOverride"].IsString())
                {
                    AddDiagnostic(result, "INVALID_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                                  "startupSceneOverride must be a string");
                    return false;
                }
                profile._startup_scene_override = ToWChar(String(profile_value["startupSceneOverride"].GetString(),
                                                                  profile_value["startupSceneOverride"].GetStringLength()));
            }
            if (profile._platform != "windows_x64" ||
                (profile._configuration != "development" && profile._configuration != "release") ||
                (profile._dynamic_reference_policy != "warn" && profile._dynamic_reference_policy != "strict") ||
                (profile._shader_policy != "strict" && profile._shader_policy != "compatibility") ||
                profile._package_format != "loose")
            {
                AddDiagnostic(result, "INVALID_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                              "Profile platform, configuration, dynamic policy or package format is unsupported");
                return false;
            }

            std::set<String> seen_uris;
            auto normalize_list = [&](Vector<WString> &uris, bool allow_guid)
            {
                for (WString &uri : uris)
                {
                    const WString normalized = NormalizeUri(uri);
                    if (normalized.empty())
                    {
                        if (!allow_guid || !LooksLikeGuid(uri))
                        {
                            AddDiagnostic(result, "INVALID_URI", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                                          "Build profile contains an absolute path, editor URI, traversal or invalid GUID");
                            return false;
                        }
                    }
                    else
                        uri = normalized;
                    if (!seen_uris.emplace(ToChar(uri)).second)
                    {
                        AddDiagnostic(result, "DUPLICATE_ROOT", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                                      "Build profile contains a duplicate scene or additional asset");
                        return false;
                    }
                }
                return true;
            };
            if (!normalize_list(profile._scenes, false) || !normalize_list(profile._additional_assets, true))
                return false;
            if (!profile._startup_scene_override.empty())
            {
                profile._startup_scene_override = NormalizeUri(profile._startup_scene_override);
                if (profile._startup_scene_override.empty())
                {
                    AddDiagnostic(result, "INVALID_URI", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), path, {},
                                  "startupSceneOverride is not a safe engine/project URI");
                    return false;
                }
            }
            return true;
        }

        bool LoadAssetDatabase(const WString &database_path, EAssetDomain domain, const WString &asset_root,
                               AssetTable &assets, BuildGraphResult &result)
        {
            JsonDocument document;
            if (!ReadJsonFile(database_path, document) || !document.IsObject() || !document.HasMember("assets") ||
                !document["assets"].IsArray())
            {
                AddDiagnostic(result, "ASSET_DB_MISSING", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), database_path, {},
                              "AssetDatabase.json is missing or malformed");
                return false;
            }
            for (const auto &asset : document["assets"].GetArray())
            {
                String guid_text;
                String logical_text;
                String type;
                if (!ReadRequiredString(asset, "guid", guid_text) || !ReadRequiredString(asset, "path", logical_text) ||
                    !ReadRequiredString(asset, "type", type))
                {
                    AddDiagnostic(result, "INVALID_ASSET_DB_ENTRY", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(),
                                  database_path, {}, "AssetDatabase entry is missing guid, path or type");
                    continue;
                }
                const Guid guid(guid_text);
                const WString logical_path = NormalizeUri(ToWChar(logical_text));
                if (guid.IsEmpty() || logical_path.empty())
                {
                    AddDiagnostic(result, "INVALID_ASSET_DB_ENTRY", EBuildDiagnosticSeverity::kError, guid, database_path, {},
                                  "AssetDatabase entry has an invalid GUID or URI");
                    continue;
                }
                const String expected_domain = DomainName(domain);
                String uri_domain;
                String relative;
                ValidateUri(logical_path, uri_domain, relative);
                if (uri_domain != expected_domain)
                {
                    AddDiagnostic(result, "INVALID_ASSET_DB_ENTRY", EBuildDiagnosticSeverity::kError, guid, database_path, {},
                                  "AssetDatabase entry belongs to a different asset domain");
                    continue;
                }
                const AssetRecord record{guid, domain, type, logical_path,
                                         PathUtils::FormatFilePath((fs::path(asset_root) / fs::path(ToWChar(relative))).wstring())};
                const auto existing = assets.find(guid);
                if (existing != assets.end())
                {
                    if (existing->second._logical_path != record._logical_path || existing->second._type != record._type)
                        AddDiagnostic(result, "DUPLICATE_GUID", EBuildDiagnosticSeverity::kError, guid, database_path, {},
                                      "GUID is registered with different paths or types");
                    continue;
                }
                assets.emplace(guid, record);
            }
            return true;
        }

        template<typename TDocument>
        bool LoadDocument(const WString &path, TDocument &document)
        {
            JsonArchive archive;
            archive.Load(path);
            if (!archive.IsLoaded())
                return false;
            if constexpr (requires(TDocument &value, FArchive &ar) { value.Deserialize(ar); })
                document.Deserialize(archive);
            else
            {
                for (const auto &property : document.GetType()->GetProperties())
                    property.Deserialize(&document, archive);
            }
            return true;
        }

        Guid ParseGuid(const String &value)
        {
            return value.empty() ? Guid::EmptyGuid() : Guid(value);
        }

        void AddReference(BuildAssetNode &node, const Guid &guid, String origin,
                          EBuildReferenceKind kind = EBuildReferenceKind::kRuntimeRequired)
        {
            if (guid.IsEmpty())
                return;
            node._references.push_back(BuildAssetReference{guid, Guid::EmptyGuid(), kind, std::move(origin)});
        }

        void AddReference(BuildAssetNode &node, const String &guid, String origin,
                          EBuildReferenceKind kind = EBuildReferenceKind::kRuntimeRequired)
        {
            AddReference(node, ParseGuid(guid), std::move(origin), kind);
        }

        void AddHeaderReferences(BuildAssetNode &node, const AssetDocumentHeader &header)
        {
            const bool script = HasSuffix(node._type, "::ScriptAsset");
            for (const auto &dependency : header._dependencies)
            {
                // Script runtime edges are a cache. Latest source is authoritative, including removal of a former default.
                if (script && dependency._type == EAssetDependencyType::kRuntime) continue;
                const bool preview_mesh = HasSuffix(node._type, "::AnimationClip") &&
                    std::any_of(node._references.begin(), node._references.end(), [&](const BuildAssetReference &reference)
                    {
                        return reference._guid == dependency._guid && reference._origin_field == "PreviewMesh" &&
                               reference._kind == EBuildReferenceKind::kBuildInput;
                    });
                // Correct legacy Clip headers only. Independent Skeleton/SpriteFrames/runtime consumers retain their own edges.
                const auto kind = script || preview_mesh || dependency._type == EAssetDependencyType::kBuild
                    ? EBuildReferenceKind::kBuildInput : EBuildReferenceKind::kRuntimeRequired;
                AddReference(node, dependency._guid, "Header.Dependencies", kind);
            }
        }

        bool ResourceTypeMatches(const String &actual, const String &expected)
        {
            return ScriptAssetValue::IsTypeCompatible(expected, ScriptAssetValue::ResolveType(actual));
        }

        String DeclarationOrigin(const ScriptResourceDeclaration &resource)
        {
            return std::format("Script.Properties[{}] (line {})", resource._name, resource._line);
        }

        bool ReadScriptSource(const BuildAssetNode &node, const WString &document_path, const String &source_name, String &source)
        {
            String domain, relative;
            if (source_name.find('\0') != String::npos || !ValidateUri(node._logical_path, domain, relative)) return false;
            fs::path asset_root = fs::path(document_path);
            for (const auto &part : fs::path(ToWChar(relative))) { (void)part; asset_root = asset_root.parent_path(); }
            String source_domain, source_relative;
            fs::path path;
            if (ValidateUri(ToWChar(source_name), source_domain, source_relative))
            {
                if (source_domain != domain) return false;
                path = asset_root / ToWChar(source_relative);
            }
            else
            {
                if (!IsSafeRelativePath(source_name)) return false;
                path = fs::path(document_path).parent_path() / ToWChar(source_name);
                std::error_code error;
                if (!fs::is_regular_file(path, error) || error) path = asset_root / ToWChar(source_name);
            }
            std::ifstream input(path, std::ios::binary);
            if (!input) return false;
            source.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
            return !input.bad();
        }

        void AddScriptPropertyReferences(BuildAssetNode &node, const Vector<ECS::ScriptPropertyData> &properties)
        {
            for (u32 index = 0u; index < properties.size(); ++index)
            {
                const auto &property = properties[index];
                if (property._type == ECS::EScriptPropertyType::kAsset && !property._is_orphan && property._is_override)
                    AddReference(node, property._guid_value, std::format("Entities[*].Script.Properties[{}]", index));
            }
        }

        void CollectSceneEntityReferences(BuildAssetNode &node, const SceneEntityDocument &entity, u32 entity_index)
        {
            const String prefix = std::format("Entities[{}]", entity_index);
            if (entity._has_script_component)
            {
                AddReference(node, entity._script_component._script_asset, prefix + ".Script.Asset");
                AddScriptPropertyReferences(node, entity._script_component._properties);
            }
            if (entity._has_static_mesh_component)
            {
                AddReference(node, entity._static_mesh_component._mesh_guid, prefix + ".StaticMesh.Mesh");
                for (u32 index = 0u; index < entity._static_mesh_component._material_guids.size(); ++index)
                    AddReference(node, entity._static_mesh_component._material_guids[index],
                                 std::format("{}.StaticMesh.Materials[{}]", prefix, index));
            }
            if (entity._has_skeleton_mesh_component)
            {
                AddReference(node, entity._skeleton_mesh_component._mesh_guid, prefix + ".SkeletonMesh.Mesh");
                AddReference(node, entity._skeleton_mesh_component._anim_clip_guid, prefix + ".SkeletonMesh.AnimationClip");
                for (u32 index = 0u; index < entity._skeleton_mesh_component._material_guids.size(); ++index)
                    AddReference(node, entity._skeleton_mesh_component._material_guids[index],
                                 std::format("{}.SkeletonMesh.Materials[{}]", prefix, index));
            }
            if (entity._has_animator_component)
            {
                AddReference(node, entity._animator_component._controller_guid, prefix + ".Animator.Controller");
                AddReference(node, entity._animator_component._clip_guid, prefix + ".Animator.Clip");
            }
            if (entity._has_vfx_component)
                AddReference(node, entity._vfx_component._asset_guid, prefix + ".Vfx.Asset");
            if (entity._has_sprite_renderer_component)
            {
                AddReference(node, entity._sprite_renderer_component._sprite_guid, prefix + ".Sprite.Sprite");
                AddReference(node, entity._sprite_renderer_component._material_guid, prefix + ".Sprite.Material");
            }
            if (entity._has_environment_component)
            {
                AddReference(node, entity._environment_component._texture_guid, prefix + ".Environment.Texture");
                AddReference(node, entity._environment_component._background_texture_guid,
                             prefix + ".Environment.BackgroundTexture");
            }
            if (entity._has_light_probe_group_component)
                AddReference(node, entity._light_probe_group_component._baked_data_guid, prefix + ".LightProbeGroup.BakedData");
        }

        bool CollectSceneJsonReferences(BuildAssetNode &node, BuildGraphResult &result, const WString &system_path)
        {
            JsonDocument document;
            if (!ReadJsonFile(system_path, document) || !document.IsObject())
                return false;

            auto add_guid_field = [&](const JsonValue &object, const char *field, const String &origin,
                                      EBuildReferenceKind kind = EBuildReferenceKind::kRuntimeRequired)
            {
                if (object.IsObject() && object.HasMember(field) && object[field].IsString())
                    AddReference(node, ParseGuid(String(object[field].GetString(), object[field].GetStringLength())),
                                 origin, kind);
            };
            auto add_guid_array = [&](const JsonValue &object, const char *field, const String &origin)
            {
                if (!object.IsObject() || !object.HasMember(field) || !object[field].IsArray())
                    return;
                u32 index = 0u;
                for (const auto &value : object[field].GetArray())
                {
                    if (value.IsString())
                        AddReference(node, ParseGuid(String(value.GetString(), value.GetStringLength())),
                                     std::format("{}[{}]", origin, index));
                    ++index;
                }
            };

            if (document.HasMember("_entities") && document["_entities"].IsArray())
            {
                u32 entity_index = 0u;
                for (const auto &entity : document["_entities"].GetArray())
                {
                    if (!entity.IsObject())
                    {
                        ++entity_index;
                        continue;
                    }
                    const String prefix = std::format("Entities[{}]", entity_index);
                    if (entity.HasMember("_static_mesh_component") && entity["_static_mesh_component"].IsObject())
                    {
                        const auto &component = entity["_static_mesh_component"];
                        add_guid_field(component, "_mesh_guid", prefix + ".StaticMesh.Mesh");
                        add_guid_array(component, "_material_guids", prefix + ".StaticMesh.Materials");
                    }
                    if (entity.HasMember("_skeleton_mesh_component") && entity["_skeleton_mesh_component"].IsObject())
                    {
                        const auto &component = entity["_skeleton_mesh_component"];
                        add_guid_field(component, "_mesh_guid", prefix + ".SkeletonMesh.Mesh");
                        add_guid_field(component, "_anim_clip_guid", prefix + ".SkeletonMesh.AnimationClip");
                        add_guid_array(component, "_material_guids", prefix + ".SkeletonMesh.Materials");
                    }
                    if (entity.HasMember("_animator_component") && entity["_animator_component"].IsObject())
                    {
                        const auto &component = entity["_animator_component"];
                        add_guid_field(component, "_controller_guid", prefix + ".Animator.Controller");
                        add_guid_field(component, "_clip_guid", prefix + ".Animator.Clip");
                    }
                    if (entity.HasMember("_sprite_renderer_component") && entity["_sprite_renderer_component"].IsObject())
                    {
                        const auto &component = entity["_sprite_renderer_component"];
                        add_guid_field(component, "_sprite_guid", prefix + ".Sprite.Sprite");
                        add_guid_field(component, "_material_guid", prefix + ".Sprite.Material");
                    }
                    if (entity.HasMember("_environment_component") && entity["_environment_component"].IsObject())
                    {
                        const auto &component = entity["_environment_component"];
                        add_guid_field(component, "_texture_guid", prefix + ".Environment.Texture");
                        add_guid_field(component, "_background_texture_guid", prefix + ".Environment.BackgroundTexture");
                    }
                    if (entity.HasMember("_light_probe_group_component") && entity["_light_probe_group_component"].IsObject())
                        add_guid_field(entity["_light_probe_group_component"], "_baked_data_guid",
                                       prefix + ".LightProbeGroup.BakedData");
                    if (entity.HasMember("_script_component") && entity["_script_component"].IsObject())
                    {
                        const auto &component = entity["_script_component"];
                        add_guid_field(component, "_script_asset", prefix + ".Script.Asset");
                        if (component.HasMember("_properties") && component["_properties"].IsArray())
                        {
                            u32 property_index = 0u;
                            for (const auto &property : component["_properties"].GetArray())
                            {
                                if (!property.IsObject() || (property.HasMember("_is_orphan") && property["_is_orphan"].IsBool() &&
                                    property["_is_orphan"].GetBool()) || (property.HasMember("_is_override") && property["_is_override"].IsBool() &&
                                    !property["_is_override"].GetBool())) { ++property_index; continue; }
                                add_guid_field(property, "_guid_value",
                                               std::format("{}.Script.Properties[{}]", prefix, property_index));
                                ++property_index;
                            }
                        }
                    }
                    ++entity_index;
                }
            }
            if (document.HasMember("_prefab_instances") && document["_prefab_instances"].IsArray())
            {
                u32 index = 0u;
                for (const auto &instance : document["_prefab_instances"].GetArray())
                {
                    add_guid_field(instance, "_prefab_asset", std::format("PrefabInstances[{}].Prefab", index));
                    ++index;
                }
            }
            add_guid_field(document, "_game_ui_asset_guid", "GameUIAsset");
            return true;
        }

        void CollectWidgetBrushReference(BuildAssetNode &node, const JsonValue &owner, const char *field, const String &path)
        {
            if (!owner.IsObject() || !owner.HasMember(field) || !owner[field].IsObject())
            {
                return;
            }
            const auto &brush = owner[field];
            if (brush.HasMember("_texture_guid") && brush["_texture_guid"].IsString())
            {
                AddReference(node, ParseGuid(String(brush["_texture_guid"].GetString(), brush["_texture_guid"].GetStringLength())),
                             path + "." + field + "._texture_guid");
            }
        }

        void CollectWidgetStyleReferences(BuildAssetNode &node, const JsonValue &element, const String &path)
        {
            const String type = element.HasMember("_type_name") && element["_type_name"].IsString() ? element["_type_name"].GetString() : "";
            if (type == "Ailu::UI::ProgressBar")
            {
                CollectWidgetBrushReference(node, element, "_fill", path);
                CollectWidgetBrushReference(node, element, "_background", path);
            }
            if (!element.HasMember("_style_override") || !element["_style_override"].IsObject())
            {
                return;
            }
            const auto &style = element["_style_override"];
            const String style_path = path + "._style_override";
            // Persisted references are collected conservatively, even with an inactive override mask or nontexture brush type.
            if (type == "Ailu::UI::Canvas" || type == "Ailu::UI::LinearBox" || type == "Ailu::UI::HorizontalBox" ||
                type == "Ailu::UI::VerticalBox" || type == "Ailu::UI::Text" || type == "Ailu::UI::Image" || type == "Ailu::UI::Border")
            {
                CollectWidgetBrushReference(node, style, "_background", style_path);
                CollectWidgetBrushReference(node, style, "_foreground", style_path);
            }
            else if (type == "Ailu::UI::Button")
            {
                for (const char *state : {"_normal", "_hovered", "_pressed", "_focused", "_disabled"})
                {
                    if (style.HasMember(state) && style[state].IsObject())
                    {
                        CollectWidgetBrushReference(node, style[state], "_background", style_path + "." + state);
                    }
                }
            }
        }

        // Widget trees are self-describing JSON: every element carries _type_name, _name and _children.
        // Only serialized resource fields are collected; the per-element _guid is identity, not a dependency.
        void CollectWidgetElementReferences(BuildAssetNode &node, const JsonValue &element, const String &path)
        {
            if (!element.IsObject())
                return;
            if (element.HasMember("_texture_guid") && element["_texture_guid"].IsString())
                AddReference(node, ParseGuid(String(element["_texture_guid"].GetString(),
                                                      element["_texture_guid"].GetStringLength())),
                             path + "._texture_guid");
            CollectWidgetStyleReferences(node, element, path);
            if (!element.HasMember("_children") || !element["_children"].IsArray())
                return;
            u32 index = 0u;
            for (const auto &child : element["_children"].GetArray())
            {
                String child_path = std::format("{}/{}", path, index);
                if (child.IsObject() && child.HasMember("_name") && child["_name"].IsString())
                {
                    const String child_name(child["_name"].GetString(), child["_name"].GetStringLength());
                    if (!child_name.empty())
                        child_path = std::format("{}/{}", path, child_name);
                }
                CollectWidgetElementReferences(node, child, child_path);
                ++index;
            }
        }

        bool CollectWidgetJsonReferences(BuildAssetNode &node, const WString &system_path)
        {
            JsonDocument document;
            if (!ReadJsonFile(system_path, document) || !document.IsObject())
                return false;
            if (!document.HasMember("_root") || !document["_root"].IsObject())
                return true;
            const JsonValue &root = document["_root"];
            String root_path = "Root";
            if (root.HasMember("_name") && root["_name"].IsString())
            {
                const String root_name(root["_name"].GetString(), root["_name"].GetStringLength());
                if (!root_name.empty())
                    root_path += "/" + root_name;
            }
            CollectWidgetElementReferences(node, root, root_path);
            return true;
        }

        bool CollectDocument(BuildAssetNode &node, BuildGraphResult &result, const WString &system_path)
        {
            bool supported = true;
            if (HasSuffix(node._type, "::Scene"))
            {
                if (!CollectSceneJsonReferences(node, result, system_path))
                    return false;
            }
            else if (HasSuffix(node._type, "::PrefabAsset") || HasSuffix(node._type, "::PrefabAssetDocument"))
            {
                PrefabAssetDocument document;
                if (!LoadDocument(system_path, document))
                    return false;
                for (u32 index = 0u; index < document._entities.size(); ++index)
                    CollectSceneEntityReferences(node, document._entities[index]._entity, index);
            }
            else if (HasSuffix(node._type, "::Material"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_shader_guid") && document["_shader_guid"].IsString())
                    AddReference(node, ParseGuid(String(document["_shader_guid"].GetString(),
                                                        document["_shader_guid"].GetStringLength())), "Shader");
                if (document.HasMember("_texture_properties") && document["_texture_properties"].IsArray())
                {
                    u32 index = 0u;
                    for (const auto &property : document["_texture_properties"].GetArray())
                    {
                        if (property.IsObject() && property.HasMember("_texture_guid") && property["_texture_guid"].IsString())
                            AddReference(node, ParseGuid(String(property["_texture_guid"].GetString(),
                                                                property["_texture_guid"].GetStringLength())),
                                         std::format("TextureProperties[{}]", index));
                        ++index;
                    }
                }
            }
            else if (HasSuffix(node._type, "::Mesh") || HasSuffix(node._type, "::SkeletonMesh"))
            {
                MeshAssetDocument document;
                if (!LoadDocument(system_path, document))
                    return false;
                AddReference(node, document._skeleton, "Skeleton");
                for (u32 index = 0u; index < document._materials.size(); ++index)
                    AddReference(node, document._materials[index], std::format("Materials[{}]", index));
                std::set<String> embedded_material_ids;
                for (const MeshEmbeddedMaterialDocument &document_material : document._embedded_materials)
                {
                    if (document_material._local_id.empty())
                    {
                        AddDiagnostic(result, "EMBEDDED_MATERIAL_MANIFEST_INVALID", EBuildDiagnosticSeverity::kError,
                                      node._guid, system_path, {}, "Embedded material manifest contains an empty local id");
                        continue;
                    }
                    if (!embedded_material_ids.emplace(document_material._local_id).second)
                        continue;
                    BuildEmbeddedMaterial &embedded = node._embedded_materials.emplace_back();
                    embedded._local_id = document_material._local_id;
                    embedded._slot = document_material._slot;
                    embedded._name = document_material._name;
                    embedded._guid = Guid(std::format("{}:EmbeddedMaterial:{}", node._guid.ToString(), embedded._local_id));
                    node._sub_asset_guids.emplace_back(embedded._guid);
                    for (const auto slot : document_material._legacy_slots)
                        node._sub_asset_guids.emplace_back(Guid(std::format("{}:EmbeddedMaterial:{}", node._guid.ToString(), slot)));
                    if (document._material_identity_version == 0u && document_material._legacy_slots.empty())
                        node._sub_asset_guids.emplace_back(Guid(std::format("{}:EmbeddedMaterial:{}", node._guid.ToString(),
                                                                          document_material._slot)));
                    for (const String &texture_path : document_material._texture_paths)
                    {
                        embedded._texture_paths.emplace_back(ToWChar(texture_path));
                        node._build_inputs.emplace_back(ToWChar(texture_path));
                    }
                }
                const bool has_empty_material_slot = std::any_of(document._materials.begin(), document._materials.end(),
                                                                  [](const String &material_guid) { return material_guid.empty(); });
                if (has_empty_material_slot && document._embedded_materials.empty())
                {
                    const bool strict_manifest = result._profile._dynamic_reference_policy == "strict" ||
                                                 result._profile._configuration == "release";
                    AddDiagnostic(result, "EMBEDDED_MATERIAL_MANIFEST_MISSING",
                                  strict_manifest ? EBuildDiagnosticSeverity::kError
                                                  : EBuildDiagnosticSeverity::kWarning,
                                  node._guid, system_path, {},
                                  "Mesh has embedded material slots but no persisted embedded material manifest");
                }
                if (!document._file.empty())
                    node._build_inputs.emplace_back(ToWChar(document._file));
            }
            else if (HasSuffix(node._type, "::Sprite"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_texture") && document["_texture"].IsString())
                    AddReference(node, ParseGuid(String(document["_texture"].GetString(), document["_texture"].GetStringLength())),
                                 "Texture");
            }
            else if (HasSuffix(node._type, "::SpriteAtlas"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_texture") && document["_texture"].IsString())
                    AddReference(node, ParseGuid(String(document["_texture"].GetString(), document["_texture"].GetStringLength())),
                                 "Texture");
                if (document.HasMember("_sprites") && document["_sprites"].IsArray())
                {
                    for (const auto &sprite : document["_sprites"].GetArray())
                    {
                        if (sprite.IsObject() && sprite.HasMember("_guid") && sprite["_guid"].IsString())
                            node._sub_asset_guids.emplace_back(ParseGuid(String(sprite["_guid"].GetString(),
                                                                             sprite["_guid"].GetStringLength())));
                    }
                }
            }
            else if (HasSuffix(node._type, "::AnimationClip"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                auto read_guid_field = [&](const char *field, const String &origin,
                                           EBuildReferenceKind kind = EBuildReferenceKind::kRuntimeRequired)
                {
                    if (document.HasMember(field) && document[field].IsString())
                        AddReference(node, ParseGuid(String(document[field].GetString(), document[field].GetStringLength())),
                                     origin, kind);
                };
                read_guid_field("_skeleton", "Skeleton");
                read_guid_field("_preview_mesh_guid", "PreviewMesh", EBuildReferenceKind::kBuildInput);
                if (document.HasMember("_sprite_frames") && document["_sprite_frames"].IsArray())
                {
                    u32 index = 0u;
                    for (const auto &frame : document["_sprite_frames"].GetArray())
                    {
                        if (frame.IsObject() && frame.HasMember("_sprite") && frame["_sprite"].IsString())
                            AddReference(node, ParseGuid(String(frame["_sprite"].GetString(), frame["_sprite"].GetStringLength())),
                                         std::format("SpriteFrames[{}]", index));
                        ++index;
                    }
                }
            }
            else if (HasSuffix(node._type, "::AnimationControllerAsset"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_states") && document["_states"].IsArray())
                {
                    u32 index = 0u;
                    for (const auto &state : document["_states"].GetArray())
                    {
                        if (state.IsObject() && state.HasMember("_motion") && state["_motion"].IsObject() &&
                            state["_motion"].HasMember("_asset") && state["_motion"]["_asset"].IsString())
                            AddReference(node, ParseGuid(String(state["_motion"]["_asset"].GetString(),
                                                                state["_motion"]["_asset"].GetStringLength())),
                                         std::format("States[{}].Motion", index));
                        ++index;
                    }
                }
            }
            else if (HasSuffix(node._type, "::BlendSpaceAsset"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_samples") && document["_samples"].IsArray())
                {
                    u32 index = 0u;
                    for (const auto &sample : document["_samples"].GetArray())
                    {
                        if (sample.IsObject() && sample.HasMember("_clip") && sample["_clip"].IsString())
                            AddReference(node, ParseGuid(String(sample["_clip"].GetString(), sample["_clip"].GetStringLength())),
                                         std::format("Samples[{}]", index));
                        ++index;
                    }
                }
            }
            else if (HasSuffix(node._type, "::Texture2D") || HasSuffix(node._type, "::Texture3D"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_file") && document["_file"].IsString())
                    node._build_inputs.emplace_back(ToWChar(String(document["_file"].GetString(), document["_file"].GetStringLength())));
            }
            else if (HasSuffix(node._type, "::Shader") || HasSuffix(node._type, "::ComputeShader") ||
                     HasSuffix(node._type, "::RayTracingShader"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_file") && document["_file"].IsString())
                    node._build_inputs.emplace_back(ToWChar(String(document["_file"].GetString(), document["_file"].GetStringLength())));
            }
            else if (HasSuffix(node._type, "::ScriptAsset"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                String source_name, source;
                if (!ReadRequiredString(document, "_file", source_name) || !ReadScriptSource(node, system_path, source_name, source))
                {
                    AddDiagnostic(result, "SCRIPT_SOURCE_UNREADABLE", EBuildDiagnosticSeverity::kError, node._guid, system_path,
                                  {ToChar(node._logical_path), "Script.Source=" + source_name},
                                  "Current Lua source must be readable for declaration analysis; restore the source sidecar. Lua was not executed.");
                    return false;
                }
                node._build_inputs.emplace_back(ToWChar(source_name));
                const auto analysis = AnalyzeScriptDeclarations(source);
                node._script_resources = analysis._resources;
                node._script_declaration_diagnostics = analysis._diagnostics;
                node._resource_reference_mode = analysis._has_dynamic_resources ? "dynamic" : "closed";
            }
            else if (HasSuffix(node._type, "::AudioClip"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                if (document.HasMember("_source_file") && document["_source_file"].IsString())
                    node._build_inputs.emplace_back(ToWChar(String(document["_source_file"].GetString(),
                                                                    document["_source_file"].GetStringLength())));
            }
            else if (HasSuffix(node._type, "::VfxAsset") || HasSuffix(node._type, "::VfxAssetDocument"))
            {
                JsonDocument document;
                String body;
                VfxEffectDesc description;
                if (!ReadJsonFile(system_path, document) || !ReadRequiredString(document, "_body", body) || !DecodeVfxEffect(body, description))
                    return false;
                for (const auto &emitter : description._emitters)
                    for (const auto &renderer : emitter._renderers)
                        for (const auto &guid : {renderer._material_guid, renderer._texture_guid})
                            if (!guid.IsEmpty()) AddReference(node, guid, "Vfx.Renderer");
            }
            else if (HasSuffix(node._type, "::WidgetAsset") || HasSuffix(node._type, "::WidgetAssetDocument"))
            {
                return CollectWidgetJsonReferences(node, system_path);
            }
            else if (HasSuffix(node._type, "::Skeleton") || HasSuffix(node._type, "::SkeletonAsset") ||
                     HasSuffix(node._type, "::InputActionAsset") ||
                     HasSuffix(node._type, "::GraphAsset") ||
                     HasSuffix(node._type, "::StaticDiffuseProbeData"))
            {
                // These documents currently have no additional typed runtime references beyond their header.
            }
            else
                supported = false;

            if (!supported)
            {
                AddDiagnostic(result, "UNSUPPORTED_TYPE", EBuildDiagnosticSeverity::kError, node._guid, node._logical_path, {},
                              "No CPU-only dependency collector is registered for this asset type");
                return true;
            }
            return true;
        }

        bool IsError(const BuildDiagnostic &diagnostic)
        {
            return diagnostic._severity == EBuildDiagnosticSeverity::kError;
        }

        u64 HashBytes(StringView text)
        {
            return Hash::Fnv1a64(text);
        }

        String HashText(StringView text)
        {
            return std::format("{:016x}", HashBytes(text));
        }

        void WriteJsonString(rapidjson::Writer<rapidjson::StringBuffer> &writer, const String &value)
        {
            writer.String(value.c_str(), static_cast<rapidjson::SizeType>(value.size()));
        }

        void WriteJsonGuid(rapidjson::Writer<rapidjson::StringBuffer> &writer, const Guid &guid)
        {
            WriteJsonString(writer, guid.ToString());
        }

        String GraphJson(const BuildGraphResult &result)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version"); writer.Uint(kBuildGraphVersion);
            writer.Key("profile"); WriteJsonString(writer, result._profile._name);
            writer.Key("graphHash"); WriteJsonString(writer, result._graph_hash);
            writer.Key("stats");
            writer.StartObject();
            writer.Key("rootCount"); writer.Uint(result._stats._root_count);
            writer.Key("assetCount"); writer.Uint(result._stats._asset_count);
            writer.Key("buildInputCount"); writer.Uint(result._stats._build_input_count);
            writer.Key("subAssetCount"); writer.Uint(result._stats._sub_asset_count);
            writer.Key("missingCount"); writer.Uint(result._stats._missing_count);
            writer.EndObject();
            writer.Key("nodes"); writer.StartArray();
            for (const auto &node : result._nodes)
            {
                writer.StartObject();
                writer.Key("guid"); WriteJsonGuid(writer, node._guid);
                writer.Key("domain"); WriteJsonString(writer, DomainName(node._domain));
                writer.Key("type"); WriteJsonString(writer, node._type);
                writer.Key("path"); WriteJsonString(writer, ToChar(node._logical_path));
                writer.Key("packageRequired"); writer.Bool(node._package_required);
                if (HasSuffix(node._type, "::ScriptAsset"))
                {
                    writer.Key("resourceReferenceMode"); WriteJsonString(writer, node._resource_reference_mode);
                    writer.Key("scriptDeclarations"); writer.StartArray();
                    for (const auto &resource : node._script_resources)
                    {
                        writer.StartObject(); writer.Key("name"); WriteJsonString(writer, resource._name);
                        writer.Key("type"); WriteJsonString(writer, resource._asset_type);
                        writer.Key("reference"); WriteJsonString(writer, resource._reference);
                        writer.Key("line"); writer.Uint(resource._line); writer.EndObject();
                    }
                    writer.EndArray();
                }
                writer.Key("buildInputs"); writer.StartArray();
                for (const WString &input : node._build_inputs)
                    WriteJsonString(writer, ToChar(input));
                writer.EndArray();
                writer.Key("subAssets"); writer.StartArray();
                for (const Guid &guid : node._sub_asset_guids)
                    WriteJsonGuid(writer, guid);
                writer.EndArray();
                writer.Key("embeddedMaterials"); writer.StartArray();
                for (const auto &material : node._embedded_materials)
                {
                    writer.StartObject();
                    writer.Key("guid"); WriteJsonGuid(writer, material._guid);
                    writer.Key("localId"); WriteJsonString(writer, material._local_id);
                    writer.Key("slot"); writer.Uint(material._slot);
                    writer.Key("name"); WriteJsonString(writer, material._name);
                    writer.Key("texturePaths"); writer.StartArray();
                    for (const WString &texture_path : material._texture_paths)
                        WriteJsonString(writer, ToChar(texture_path));
                    writer.EndArray();
                    writer.EndObject();
                }
                writer.EndArray();
                writer.Key("references"); writer.StartArray();
                for (const auto &reference : node._references)
                {
                    writer.StartObject();
                    writer.Key("guid"); WriteJsonGuid(writer, reference._guid);
                    writer.Key("ownerGuid"); WriteJsonGuid(writer, reference._owner_guid);
                    writer.Key("kind"); WriteJsonString(writer, ReferenceKindName(reference._kind));
                    writer.Key("origin"); WriteJsonString(writer, reference._origin_field);
                    writer.EndObject();
                }
                writer.EndArray();
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return buffer.GetString();
        }

        String DependencyReportJson(const BuildGraphResult &result)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version"); writer.Uint(kBuildGraphVersion);
            writer.Key("success"); writer.Bool(result._success);
            writer.Key("diagnostics"); writer.StartArray();
            for (const auto &diagnostic : result._diagnostics)
            {
                writer.StartObject();
                writer.Key("code"); WriteJsonString(writer, diagnostic._code);
                writer.Key("severity"); WriteJsonString(writer, SeverityName(diagnostic._severity));
                writer.Key("assetGuid"); WriteJsonGuid(writer, diagnostic._asset_guid);
                writer.Key("source"); WriteJsonString(writer, ToChar(diagnostic._source));
                writer.Key("referenceChain"); writer.StartArray();
                for (const String &part : diagnostic._reference_chain)
                    WriteJsonString(writer, part);
                writer.EndArray();
                writer.Key("message"); WriteJsonString(writer, diagnostic._message);
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return buffer.GetString();
        }

        bool WriteTextFile(const WString &path, const String &text)
        {
            std::ofstream output(fs::path(path), std::ios::binary | std::ios::trunc);
            if (!output)
                return false;
            output.write(text.data(), static_cast<std::streamsize>(text.size()));
            return output.good();
        }
    }

    WString NormalizeStartupSceneUri(const WString &startup_scene, const WString &asset_directory)
    {
        return NormalizeStartupSceneValues(startup_scene, asset_directory);
    }

    bool BuildAssetGraphCollector::CollectDocumentReferences(const WString &document_path, BuildAssetNode &node, Vector<BuildDiagnostic> &diagnostics)
    {
        BuildGraphResult result;
        AssetDocumentHeader header;
        node._references.clear();
        node._build_inputs.clear();
        node._sub_asset_guids.clear();
        node._embedded_materials.clear();
        node._resource_reference_mode = "closed";
        node._script_resources.clear();
        node._script_declaration_diagnostics.clear();
        if (!LoadAssetDocumentHeader(document_path, header) || !CollectDocument(node, result, document_path))
        {
            diagnostics.insert(diagnostics.end(), result._diagnostics.begin(), result._diagnostics.end());
            diagnostics.push_back({"PACKAGE_DOCUMENT_INVALID", EBuildDiagnosticSeverity::kError, node._guid, document_path, {},
                                   "Packaged typed asset document could not be read"});
            return false;
        }
        AddHeaderReferences(node, header);
        const bool success = std::none_of(result._diagnostics.begin(), result._diagnostics.end(), IsError);
        diagnostics.insert(diagnostics.end(), result._diagnostics.begin(), result._diagnostics.end());
        return success;
    }

    BuildGraphResult BuildAssetGraphCollector::Collect(const BuildGraphRequest &request)
    {
        BuildGraphResult result;
        Project project;
        if (!project.Load(request._project_file_path))
        {
            AddDiagnostic(result, "INVALID_PROJECT", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(),
                          request._project_file_path, {}, "Project descriptor could not be loaded");
            return result;
        }

        const WString profile_path = PathUtils::FormatFilePath((fs::path(project.ConfigDirectory()) / L"BuildProfiles.json").wstring());
        if (!LoadProfile(profile_path, request._profile_name, result._profile, result))
            return result;

        const WString descriptor_startup = NormalizeStartupSceneUri(project.Descriptor()._startup_scene,
                                                                     project.Descriptor()._asset_directory);
        bool startup_scene_valid = true;
        if (descriptor_startup.empty() && result._profile._startup_scene_override.empty())
        {
            AddDiagnostic(result, "MISSING_STARTUP_SCENE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(),
                          request._project_file_path, {}, "Project has no startup scene and profile has no override");
            startup_scene_valid = false;
        }
        const WString expected_startup = result._profile._startup_scene_override.empty()
            ? descriptor_startup : result._profile._startup_scene_override;
        if (!expected_startup.empty() &&
            std::find(result._profile._scenes.begin(), result._profile._scenes.end(), expected_startup) ==
                result._profile._scenes.end())
        {
            AddDiagnostic(result, "STARTUP_SCENE_NOT_IN_PROFILE", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(),
                          profile_path, {}, "Startup scene must be present in the profile scenes list");
            startup_scene_valid = false;
        }
        if (!startup_scene_valid)
            return result;

        AssetTable assets;
        SubAssetTable sub_assets;
        const WString engine_root = request._engine_asset_root;
        if (!engine_root.empty())
            LoadAssetDatabase(PathUtils::FormatFilePath((fs::path(engine_root) / L"assetdb.alasset").wstring()),
                              EAssetDomain::kEngine, engine_root, assets, result);
        LoadAssetDatabase(PathUtils::FormatFilePath((fs::path(project.LibraryDirectory()) / L"AssetDatabase.json").wstring()),
                          EAssetDomain::kProject, project.AssetDirectory(), assets, result);

        for (const auto &[owner_guid, record] : assets)
        {
            if (HasSuffix(record._type, "::Mesh") || HasSuffix(record._type, "::SkeletonMesh"))
            {
                JsonDocument document;
                if (!ReadJsonFile(record._system_path, document) || !document.IsObject() ||
                    !document.HasMember("_embedded_materials") || !document["_embedded_materials"].IsArray())
                    continue;
                for (const auto &material : document["_embedded_materials"].GetArray())
                {
                    if (!material.IsObject() || !material.HasMember("_local_id") || !material["_local_id"].IsString())
                        continue;
                    const String local_id(material["_local_id"].GetString(), material["_local_id"].GetStringLength());
                    if (local_id.empty())
                        continue;
                    const Guid sub_guid(std::format("{}:EmbeddedMaterial:{}", owner_guid.ToString(), local_id));
                    const auto existing = sub_assets.find(sub_guid);
                    if (existing != sub_assets.end() && existing->second._owner_guid != owner_guid)
                        AddDiagnostic(result, "DUPLICATE_GUID", EBuildDiagnosticSeverity::kError, sub_guid,
                                      record._system_path, {}, "Sub-asset GUID is owned by multiple assets");
                    else
                    {
                        const String name = material.HasMember("_name") && material["_name"].IsString()
                            ? String(material["_name"].GetString(), material["_name"].GetStringLength()) : String{};
                        sub_assets.emplace(sub_guid, SubAssetRecord{sub_guid, owner_guid, "Material", name});
                        Vector<u32> legacy_slots;
                        if (material.HasMember("_legacy_slots") && material["_legacy_slots"].IsArray())
                            for (const auto &slot : material["_legacy_slots"].GetArray())
                                if (slot.IsUint() && slot.GetUint() <= 65535u) legacy_slots.emplace_back(slot.GetUint());
                        const bool legacy_identity = !document.HasMember("_material_identity_version") ||
                            !document["_material_identity_version"].IsUint() || document["_material_identity_version"].GetUint() == 0u;
                        if (legacy_identity && legacy_slots.empty() && material.HasMember("_slot") && material["_slot"].IsUint())
                            legacy_slots.emplace_back(material["_slot"].GetUint());
                        for (const auto slot : legacy_slots)
                        {
                            const Guid alias(std::format("{}:EmbeddedMaterial:{}", owner_guid.ToString(), slot));
                            sub_assets.emplace(alias, SubAssetRecord{alias, owner_guid, "Material", name});
                        }
                    }
                }
                continue;
            }
            if (!HasSuffix(record._type, "::SpriteAtlas"))
                continue;
            JsonDocument document;
            if (!ReadJsonFile(record._system_path, document) || !document.IsObject() ||
                !document.HasMember("_sprites") || !document["_sprites"].IsArray())
                continue;
            for (const auto &sprite : document["_sprites"].GetArray())
            {
                if (!sprite.IsObject() || !sprite.HasMember("_guid") || !sprite["_guid"].IsString())
                    continue;
                const Guid sub_guid(String(sprite["_guid"].GetString(), sprite["_guid"].GetStringLength()));
                if (sub_guid.IsEmpty())
                    continue;
                const auto existing = sub_assets.find(sub_guid);
                if (existing != sub_assets.end() && existing->second._owner_guid != owner_guid)
                    AddDiagnostic(result, "DUPLICATE_GUID", EBuildDiagnosticSeverity::kError, sub_guid,
                                  record._system_path, {}, "Sub-asset GUID is owned by multiple assets");
                else
                    sub_assets.emplace(sub_guid, SubAssetRecord{sub_guid, owner_guid, "Sprite", {}});
            }
        }

        auto find_root_guid = [&](const WString &uri, Guid &guid) -> bool
        {
            for (const auto &[candidate_guid, record] : assets)
            {
                if (record._logical_path == uri)
                {
                    guid = candidate_guid;
                    return true;
                }
            }
            return false;
        };

        std::vector<PendingAsset> roots;
        auto add_root = [&](const WString &uri)
        {
            Guid guid;
            const Guid direct_guid(ToChar(uri));
            if (ToChar(uri).find("://") == String::npos && LooksLikeGuid(uri) && direct_guid.IsValid())
                guid = direct_guid;
            else if (!find_root_guid(uri, guid))
            {
                AddDiagnostic(result, "MISSING_GUID", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), uri, {ToChar(uri)},
                              "Profile root URI is not present in AssetDatabase");
                return;
            }
            roots.push_back(PendingAsset{guid, true, {ToChar(uri)}});
        };
        for (const WString &scene : result._profile._scenes)
            add_root(scene);
        for (const WString &asset : result._profile._additional_assets)
            add_root(asset);
        result._stats._root_count = static_cast<u32>(roots.size());

        std::map<Guid, BuildAssetNode> nodes;
        std::map<Guid, Vector<String>> node_chains;
        std::set<Guid> active;
        std::set<Guid> visited;
        std::set<Guid> resolved_sub_assets;
        std::function<void(const PendingAsset &)> visit = [&](const PendingAsset &pending)
        {
            auto sub_iter = sub_assets.find(pending._guid);
            Guid owner_guid = pending._guid;
            if (sub_iter != sub_assets.end())
                owner_guid = sub_iter->second._owner_guid;
            const auto record_iter = assets.find(owner_guid);
            if (record_iter == assets.end())
            {
                AddDiagnostic(result, "MISSING_GUID", EBuildDiagnosticSeverity::kError, pending._guid, {}, pending._chain,
                              "Referenced GUID is not registered in the engine or project AssetDatabase");
                return;
            }
            if (active.contains(owner_guid))
            {
                AddDiagnostic(result, "REFERENCE_CYCLE", EBuildDiagnosticSeverity::kWarning, owner_guid,
                              record_iter->second._logical_path, pending._chain, "Reference cycle detected");
                return;
            }
            if (visited.contains(owner_guid))
            {
                if (pending._package_required)
                    nodes[owner_guid]._package_required = true;
                return;
            }

            const AssetRecord &record = record_iter->second;
            AssetDocumentHeader header;
            if (!FileManager::Exist(record._system_path))
            {
                AddDiagnostic(result, "MISSING_DOCUMENT", EBuildDiagnosticSeverity::kError, owner_guid,
                              record._system_path, pending._chain, "Asset document file does not exist");
                return;
            }
            if (!LoadAssetDocumentHeader(record._system_path, header))
            {
                AddDiagnostic(result, "MISSING_DOCUMENT", EBuildDiagnosticSeverity::kError, owner_guid,
                              record._system_path, pending._chain, "Asset document header could not be parsed");
                return;
            }
            if (Guid(header._guid) != owner_guid || header._asset_type != record._type)
            {
                AddDiagnostic(result, "HEADER_MISMATCH", EBuildDiagnosticSeverity::kError, owner_guid,
                              record._system_path, pending._chain, "Asset document header does not match AssetDatabase");
                return;
            }

            BuildAssetNode node;
            node._guid = owner_guid;
            node._domain = record._domain;
            node._type = record._type;
            node._logical_path = record._logical_path;
            node._package_required = pending._package_required;
            active.emplace(owner_guid);
            const size_t first_diagnostic = result._diagnostics.size();
            if (!CollectDocument(node, result, record._system_path))
            {
                for (size_t index = first_diagnostic; index < result._diagnostics.size(); ++index)
                    result._diagnostics[index]._reference_chain.insert(result._diagnostics[index]._reference_chain.begin(),
                                                                      pending._chain.begin(), pending._chain.end());
                AddDiagnostic(result, "MISSING_DOCUMENT", EBuildDiagnosticSeverity::kError, owner_guid,
                              record._system_path, pending._chain, "Typed asset document could not be loaded");
                active.erase(owner_guid);
                return;
            }
            AddHeaderReferences(node, header);
            for (const auto &resource : node._script_resources)
            {
                if (resource._reference.empty()) continue;
                Vector<String> chain = pending._chain;
                const String origin = DeclarationOrigin(resource);
                chain.emplace_back(origin);
                chain.emplace_back(resource._reference);
                Guid target_guid(resource._reference);
                if (resource._reference.find("://") != String::npos)
                {
                    target_guid = Guid::EmptyGuid();
                    find_root_guid(NormalizeUri(ToWChar(resource._reference)), target_guid);
                }
                const auto sub = sub_assets.find(target_guid);
                const Guid target_owner = sub == sub_assets.end() ? target_guid : sub->second._owner_guid;
                const auto target = assets.find(target_owner);
                if (target == assets.end())
                {
                    AddDiagnostic(result, "SCRIPT_RESOURCE_NOT_FOUND", EBuildDiagnosticSeverity::kError, owner_guid, record._system_path, chain,
                                  "Script resource " + resource._name + " at line " + std::to_string(resource._line) +
                                  " is not registered: " + resource._reference + "; repair the typed Lua property declaration.");
                    continue;
                }
                chain.emplace_back(ToChar(target->second._logical_path) + " (" + target_guid.ToString() + ")");
                const String &actual_type = sub == sub_assets.end() ? target->second._type : sub->second._type;
                if (!ResourceTypeMatches(actual_type, resource._asset_type))
                {
                    AddDiagnostic(result, "SCRIPT_RESOURCE_TYPE_MISMATCH", EBuildDiagnosticSeverity::kError, owner_guid, record._system_path, chain,
                                  "Typed Lua property " + resource._name + " requires " + resource._asset_type + ", actual=" + actual_type +
                                  "; repair the property default or its asset.");
                    continue;
                }
                AddReference(node, target_guid, origin);
            }
            std::sort(node._references.begin(), node._references.end(), [](const auto &left, const auto &right)
            {
                if (left._guid != right._guid)
                    return left._guid < right._guid;
                if (left._origin_field != right._origin_field)
                    return left._origin_field < right._origin_field;
                return static_cast<u8>(left._kind) < static_cast<u8>(right._kind);
            });
            node._references.erase(std::unique(node._references.begin(), node._references.end(), [](const auto &left, const auto &right)
            {
                return left._guid == right._guid && left._origin_field == right._origin_field && left._kind == right._kind;
            }), node._references.end());
            std::sort(node._sub_asset_guids.begin(), node._sub_asset_guids.end());
            node._sub_asset_guids.erase(std::unique(node._sub_asset_guids.begin(), node._sub_asset_guids.end()), node._sub_asset_guids.end());
            nodes.emplace(owner_guid, node);
            node_chains.emplace(owner_guid, pending._chain);
            visited.emplace(owner_guid);
            for (const Guid &sub_guid : node._sub_asset_guids)
            {
                if (sub_assets.contains(sub_guid) && sub_assets[sub_guid]._owner_guid != owner_guid)
                    AddDiagnostic(result, "DUPLICATE_GUID", EBuildDiagnosticSeverity::kError, sub_guid,
                                  record._system_path, pending._chain, "Sub-asset GUID is owned by multiple assets");
                else
                {
                    const auto embedded = std::find_if(node._embedded_materials.begin(), node._embedded_materials.end(),
                                                       [&sub_guid](const BuildEmbeddedMaterial &material)
                                                       {
                                                           return material._guid == sub_guid;
                                                       });
                    sub_assets.emplace(sub_guid, SubAssetRecord{sub_guid, owner_guid,
                        embedded == node._embedded_materials.end() ? "Sprite" : "Material",
                        embedded == node._embedded_materials.end() ? String{} : embedded->_name});
                }
            }
            for (auto &reference : nodes[owner_guid]._references)
            {
                auto reference_sub = sub_assets.find(reference._guid);
                Guid target_guid = reference._guid;
                if (reference_sub != sub_assets.end())
                {
                    reference._owner_guid = reference_sub->second._owner_guid;
                    target_guid = reference._owner_guid;
                    if (resolved_sub_assets.emplace(reference._guid).second)
                        ++result._stats._sub_asset_count;
                }
                Vector<String> chain = pending._chain;
                chain.emplace_back(reference._origin_field);
                chain.emplace_back(reference._guid.ToString());
                visit(PendingAsset{target_guid, reference._kind != EBuildReferenceKind::kBuildInput, std::move(chain)});
                if (reference_sub != sub_assets.end() && nodes.contains(target_guid) &&
                    std::find(nodes.at(target_guid)._sub_asset_guids.begin(), nodes.at(target_guid)._sub_asset_guids.end(), reference._guid) ==
                        nodes.at(target_guid)._sub_asset_guids.end())
                    AddDiagnostic(result, "SUBASSET_IDENTITY_INVALID", EBuildDiagnosticSeverity::kError, reference._guid, record._system_path,
                                  pending._chain, "Referenced sub-asset is absent from its real owner document: " + reference._guid.ToString());
            }
            active.erase(owner_guid);
        };

        for (const PendingAsset &root : roots)
        {
            visit(root);
        }

        // Source expressions that cannot be resolved statically remain dynamic regardless of supplemental roots.
        const bool strict_dynamic = result._profile._dynamic_reference_policy == "strict" || result._profile._configuration == "release";
        for (const auto &[owner_guid, node] : nodes)
        {
            if (!node._package_required || !HasSuffix(node._type, "::ScriptAsset") || node._resource_reference_mode == "closed") continue;
            const AssetRecord &owner = assets.at(owner_guid);
            Vector<String> chain = node_chains.at(owner_guid);
            chain.emplace_back("Script.SourceAnalysis=" + node._resource_reference_mode);
            const String owner_text = ToChar(node._logical_path) + " (" + owner_guid.ToString() + ")";
            const auto policy_severity = strict_dynamic ? EBuildDiagnosticSeverity::kError : EBuildDiagnosticSeverity::kWarning;
            String detail;
            for (const auto &diagnostic : node._script_declaration_diagnostics)
            {
                chain.emplace_back(std::format("Script.Source line {}: {}", diagnostic._line, diagnostic._code));
                detail += std::format(" line {}: {};", diagnostic._line, diagnostic._message);
            }
            AddDiagnostic(result, "DYNAMIC_REF_NOT_DECLARED", policy_severity, owner_guid, owner._system_path, chain,
                          "Profile " + result._profile._name + ": " + owner_text + " source analysis=dynamic;" + detail +
                          " express fixed defaults with typed literal Lua properties. additionalAssets may supplement warn-mode content, "
                          "but cannot prove this Script closed; strict/Release requires statically supported declarations.");
        }

        result._nodes.reserve(nodes.size());
        for (auto &[guid, node] : nodes)
        {
            std::sort(node._build_inputs.begin(), node._build_inputs.end());
            node._build_inputs.erase(std::unique(node._build_inputs.begin(), node._build_inputs.end()), node._build_inputs.end());
            result._stats._build_input_count += static_cast<u32>(node._build_inputs.size());
            result._nodes.emplace_back(std::move(node));
        }
        result._stats._asset_count = static_cast<u32>(result._nodes.size());
        std::sort(result._nodes.begin(), result._nodes.end(), [](const auto &left, const auto &right)
        {
            if (left._domain != right._domain)
                return static_cast<u8>(left._domain) < static_cast<u8>(right._domain);
            if (left._logical_path != right._logical_path)
                return left._logical_path < right._logical_path;
            return left._guid < right._guid;
        });
        result._graph_hash = HashText(GraphJson(result));
        result._success = std::none_of(result._diagnostics.begin(), result._diagnostics.end(), IsError);
        if (!request._output_directory.empty())
            WriteReports(request, result);
        return result;
    }

    bool BuildAssetGraphCollector::WriteReports(const BuildGraphRequest &request, BuildGraphResult &result)
    {
        try
        {
            const fs::path output_directory(request._output_directory);
            fs::create_directories(output_directory);
            result._graph_path = (output_directory / L"build-graph.json").wstring();
            result._dependency_report_path = (output_directory / L"dependency-report.json").wstring();
            return WriteTextFile(result._graph_path, GraphJson(result)) &&
                   WriteTextFile(result._dependency_report_path, DependencyReportJson(result));
        }
        catch (const std::exception &)
        {
            return false;
        }
    }
}
