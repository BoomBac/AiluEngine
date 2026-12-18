#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "Framework/Core/FnvHash.h"
#include "BuildPipeline/BuildAssetGraph.h"

#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/Documents/SpriteDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/PrefabAsset.h"
#include "Audio/AudioClipDocument.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "Graph/GraphAsset.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Project/Project.h"
#include "Render/2D/SpriteAtlas.h"
#include "Render/2D/Sprite.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Scene/SceneStreamingSystem.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxDependencies.h"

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

        struct PendingAsset
        {
            Guid _guid = Guid::EmptyGuid();
            bool _package_required = true;
            Vector<String> _chain;
        };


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

        String ReferenceKindName(EAssetReferenceKind kind)
        {
            switch (kind)
            {
            case EAssetReferenceKind::kRuntimeRequired: return "runtime_required";
            case EAssetReferenceKind::kBuildInput: return "build_input";
            case EAssetReferenceKind::kOptionalRuntime: return "optional_runtime";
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

        bool LoadAssetDatabase(const WString &database_path, EAssetDomain domain, AssetDatabase &assets, BuildGraphResult &result)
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
                AssetRecord record;
                record._guid = guid;
                record._domain = domain;
                record._uri = ToChar(logical_path);
                record._name = ToChar(fs::path(logical_path).stem().wstring());
                record._type = FindAssetType(type);
                if (record._type == nullptr)
                {
                    AddDiagnostic(result, "UNSUPPORTED_TYPE", EBuildDiagnosticSeverity::kError, guid, database_path,
                                  {record._uri}, "AssetDatabase type is not registered: " + type);
                    continue;
                }
                const auto existing = assets.Find(guid);
                if (existing && existing->_uri == record._uri && existing->_type == record._type)
                {
                    continue;
                }
                const AssetDatabaseResult registered = assets.Register(std::move(record));
                if (!registered)
                {
                    const String code = existing ? "DUPLICATE_GUID" : "INVALID_ASSET_DB_ENTRY";
                    AddDiagnostic(result, code, EBuildDiagnosticSeverity::kError, guid, database_path, {ToChar(logical_path)},
                                  registered._code + ": " + registered._message);
                }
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

        bool ValidateStreamingSceneJsonComponents(const WString &path, const SceneAssetDocument &scene,
                                                  const Vector<SceneManagement::SceneStreamingGroupDescriptor> &groups,
                                                  String &error)
        {
            JsonDocument json;
            if (!ReadJsonFile(path, json) || !json.IsObject() || !json.HasMember("_entities") || !json["_entities"].IsArray())
            {
                error = "Streaming scene JSON has no valid _entities array";
                return false;
            }
            const auto &entity_array = json["_entities"];
            if (entity_array.Size() != scene._entities.size())
            {
                error = "Streaming scene JSON entity count changed during validation";
                return false;
            }

            const std::unordered_set<String> known_components{
                "_tag_component", "_transform_component", "_script_component", "_static_mesh_component", "_light_component",
                "_hierarchy_component", "_camera_component", "_lightprobe_component", "_light_probe_group_component",
                "_ddgi_volume_component", "_surfel_gi_component", "_environment_component", "_wind_global_component",
                "_character_controller_3d_component", "_rigidbody_component", "_collider_component",
                "_rigidbody_2d_component", "_collider_2d_component", "_skeleton_mesh_component", "_animator_component",
                "_vxgi_component", "_local_fog_volume_component", "_postprocess_volume_component",
                "_sprite_renderer_component", "_vfx_component"};
            Vector<bool> streaming_entity(scene._entities.size(), false);
            for (const auto &group : groups)
            {
                if (group._policy == EEntityStreamingPolicy::kAlwaysLoaded)
                    continue;
                for (const u32 index : group._document_indices)
                    streaming_entity[index] = true;
            }

            for (u32 index = 0u; index < entity_array.Size(); ++index)
            {
                if (!streaming_entity[index] || !entity_array[index].IsObject())
                    continue;
                for (auto member = entity_array[index].MemberBegin(); member != entity_array[index].MemberEnd(); ++member)
                {
                    const String name(member->name.GetString(), member->name.GetStringLength());
                    const bool component_payload = name.size() > 10u && name.ends_with("_component") && !name.starts_with("_has_");
                    const bool component_flag = name.starts_with("_has_") && name.ends_with("_component");
                    const String component_name = component_flag ? name.substr(4u) : name;
                    const bool unknown_component_flag = component_flag && !known_components.contains(component_name);
                    if ((component_payload && !known_components.contains(name)) || unknown_component_flag)
                    {
                        error = std::format("Streaming entity {} contains unknown component field {}", index, name);
                        return false;
                    }
                }
            }
            return true;
        }

        Guid ParseGuid(const String &value)
        {
            return value.empty() ? Guid::EmptyGuid() : Guid(value);
        }

        void AddReference(BuildAssetNode &node, const Guid &guid, String origin,
                          EAssetReferenceKind kind = EAssetReferenceKind::kRuntimeRequired)
        {
            if (guid.IsEmpty())
                return;
            node._references.push_back(AssetReference{guid, Guid::EmptyGuid(), kind, std::move(origin),
                kind == EAssetReferenceKind::kBuildInput ? EAssetDependencyType::kBuild : EAssetDependencyType::kRuntime});
        }

        void AddReference(BuildAssetNode &node, const String &guid, String origin,
                          EAssetReferenceKind kind = EAssetReferenceKind::kRuntimeRequired)
        {
            AddReference(node, ParseGuid(guid), std::move(origin), kind);
        }

        void AddHeaderReferences(BuildAssetNode &node, const AssetDocumentHeader &header)
        {
            // Scene/Prefab extraction already includes its header, preserving dependency flags without a second scan.
            if (HasSuffix(node._type, "::Scene") || HasSuffix(node._type, "::PrefabAsset") || HasSuffix(node._type, "::PrefabAssetDocument"))
            {
                return;
            }
            const bool script = HasSuffix(node._type, "::ScriptAsset");
            for (const auto &dependency : header._dependencies)
            {
                // Script runtime edges are a cache. Latest source is authoritative, including removal of a former default.
                if (dependency._guid.IsEmpty() || (script && dependency._type == EAssetDependencyType::kRuntime))
                {
                    continue;
                }
                const bool preview_mesh = HasSuffix(node._type, "::AnimationClip") &&
                    std::any_of(node._references.begin(), node._references.end(), [&](const AssetReference &reference)
                    {
                        return reference._guid == dependency._guid && reference._origin_field == "PreviewMesh" &&
                               reference._kind == EAssetReferenceKind::kBuildInput;
                    });
                const EAssetReferenceKind kind = script || preview_mesh || dependency._type == EAssetDependencyType::kBuild
                    ? EAssetReferenceKind::kBuildInput : EAssetReferenceKind::kRuntimeRequired;
                node._references.push_back({dependency._guid, Guid::EmptyGuid(), kind, "Header.Dependencies",
                                            preview_mesh ? EAssetDependencyType::kBuild : dependency._type});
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

        bool ReadScriptSource(const BuildAssetNode &node, const WString &document_path, String &source_name, String &source)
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
            else if (const fs::path declared(ToWChar(source_name)); declared.is_absolute() || declared.has_root_name())
            {
                if (!declared.is_absolute() || std::any_of(declared.begin(), declared.end(), [](const fs::path &part) { return part == L".."; }))
                    return false;
                path = declared.lexically_normal();
                const fs::path relative_input = path.lexically_relative(asset_root.lexically_normal());
                if (relative_input.empty() || !IsSafeRelativePath(ToChar(relative_input.generic_wstring())))
                    return false;
                std::error_code error;
                const fs::path canonical_root = fs::weakly_canonical(asset_root, error);
                if (error)
                    return false;
                const fs::path canonical_source = fs::weakly_canonical(path, error);
                if (error)
                    return false;
                const fs::path physical_relative = canonical_source.lexically_relative(canonical_root);
                if (physical_relative.empty() || !IsSafeRelativePath(ToChar(physical_relative.generic_wstring())))
                    return false; // A legacy system path must not escape its owner's domain through a junction/symlink.
                source_name = ToChar(relative_input.generic_wstring()); // Build inputs remain portable; the source document is not rewritten here.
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

        // Runtime preparation and package closure share typed Widget fields and their origin paths.
        bool CollectWidgetJsonReferences(BuildAssetNode &node, BuildGraphResult &result, const WString &system_path)
        {
            JsonDocument document;
            if (!ReadJsonFile(system_path, document) || !document.IsObject())
                return false;
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            document.Accept(writer);
            auto extracted = ExtractAssetDocumentReferences(node._type, StringView(buffer.GetString(), buffer.GetSize()));
            for (const auto &error : extracted._errors)
            {
                AddDiagnostic(result, "WIDGET_REFERENCE_INVALID", EBuildDiagnosticSeverity::kError, node._guid, system_path, {}, error);
            }
            if (!extracted._errors.empty())
                return false;
            for (auto &reference : extracted._references)
            {
                // The existing build Header collector preserves its dependency flags and adds these exactly once.
                if (reference._origin_field != "Header.Dependencies")
                    node._references.emplace_back(std::move(reference));
            }
            return true;
        }

        bool CollectDocument(BuildAssetNode &node, BuildGraphResult &result, const WString &system_path,
                             const VfxDescriptionResolver &vfx_resolver = {})
        {
            bool supported = true;
            if (HasSuffix(node._type, "::Scene"))
            {
                SceneAssetDocument document;
                if (!LoadDocument(system_path, document))
                {
                    return false;
                }
                if (document._streaming_enabled || !document._streaming_groups.empty() ||
                    document._streaming_budget._default_policy != static_cast<u8>(EEntityStreamingPolicy::kAlwaysLoaded))
                {
                    Vector<SceneManagement::SceneStreamingGroupDescriptor> groups;
                    HashMap<Guid, Guid, GuidHasher> entity_to_root;
                    String validation_error;
                    if (!SceneManagement::SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, &validation_error) ||
                        !SceneManagement::SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &validation_error) ||
                        (document._streaming_enabled &&
                         !ValidateStreamingSceneJsonComponents(system_path, document, groups, validation_error)))
                    {
                        AddDiagnostic(result, "SCENE_STREAMING_INVALID", EBuildDiagnosticSeverity::kError, node._guid,
                                      system_path, {}, validation_error);
                        return false;
                    }
                }
                node._references = ExtractSceneAssetReferences(document);
                for (const auto &entity : document._entities)
                {
                    if (!entity._has_foliage_component || entity._foliage_component._payload_uri.empty())
                        continue;
                    String payload = entity._foliage_component._payload_uri;
                    const String owner_uri = ToChar(node._logical_path);
                    if (payload.find("://") != String::npos)
                    {
                        String canonical;
                        if (!AssetStorage::NormalizeUri(payload, canonical) ||
                            AssetStorage::GetDomain(canonical) != AssetStorage::GetDomain(owner_uri))
                            return false;
                        const fs::path owner_path = ToWChar(owner_uri.substr(owner_uri.find("://") + 3u));
                        const fs::path payload_path = ToWChar(canonical.substr(canonical.find("://") + 3u));
                        payload = payload_path.lexically_relative(owner_path.parent_path()).generic_string();
                    }
                    if (!payload.ends_with(".ailufoliage") || !IsSafeRelativePath(payload))
                        return false;
                    node._build_inputs.emplace_back(ToWChar(payload));
                }
            }
            else if (HasSuffix(node._type, "::PrefabAsset") || HasSuffix(node._type, "::PrefabAssetDocument"))
            {
                PrefabAssetDocument document;
                if (!LoadDocument(system_path, document))
                    return false;
                node._references = ExtractPrefabAssetReferences(document);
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
                if (!document._skeleton.IsEmpty())
                    AddReference(node, document._skeleton, "Skeleton");
                else
                    AddReference(node, document._import_setting._skeleton, "ImportSetting.Skeleton");
                for (u32 index = 0u; index < document._materials.size(); ++index)
                    AddReference(node, document._materials[index], std::format("Materials[{}]", index));
                const SubAssetExtraction sub_assets = ExtractMeshSubAssets(node._guid, document);
                for (const String &error : sub_assets._errors)
                {
                    AddDiagnostic(result, "EMBEDDED_MATERIAL_MANIFEST_INVALID", EBuildDiagnosticSeverity::kError,
                                      node._guid, system_path, {}, error);
                }
                for (const SubAssetMetadata &metadata : sub_assets._sub_assets)
                {
                    BuildEmbeddedMaterial &embedded = node._embedded_materials.emplace_back();
                    embedded._local_id = metadata._local_id;
                    embedded._slot = metadata._slot;
                    embedded._name = metadata._name;
                    embedded._guid = metadata._guid;
                    node._sub_asset_guids.push_back(metadata._guid);
                    node._sub_asset_guids.insert(node._sub_asset_guids.end(), metadata._legacy_aliases.begin(), metadata._legacy_aliases.end());
                    for (const String &texture_path : metadata._source_inputs)
                    {
                        embedded._texture_paths.emplace_back(ToWChar(texture_path));
                        node._build_inputs.emplace_back(ToWChar(texture_path));
                    }
                }
                if (sub_assets._missing_embedded_manifest)
                {
                    const bool strict_manifest = result._profile._dynamic_reference_policy == "strict" ||
                                                 result._profile._configuration == "release";
                    AddDiagnostic(result, "EMBEDDED_MATERIAL_MANIFEST_MISSING",
                                  strict_manifest ? EBuildDiagnosticSeverity::kError : EBuildDiagnosticSeverity::kWarning,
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
                SpriteAtlasAssetDocument document;
                if (!LoadDocument(system_path, document))
                {
                    return false;
                }
                AddReference(node, document._texture, "Texture");
                const SubAssetExtraction sub_assets = ExtractSpriteAtlasSubAssets(node._guid, document);
                for (const String &error : sub_assets._errors)
                {
                    AddDiagnostic(result, "SPRITE_ATLAS_MANIFEST_INVALID", EBuildDiagnosticSeverity::kError, node._guid, system_path, {}, error);
                }
                for (const SubAssetMetadata &metadata : sub_assets._sub_assets)
                {
                    node._sub_asset_guids.push_back(metadata._guid);
                }
            }
            else if (HasSuffix(node._type, "::AnimationClip"))
            {
                JsonDocument document;
                if (!ReadJsonFile(system_path, document) || !document.IsObject())
                    return false;
                auto read_guid_field = [&](const char *field, const String &origin,
                                           EAssetReferenceKind kind = EAssetReferenceKind::kRuntimeRequired)
                {
                    if (document.HasMember(field) && document[field].IsString())
                        AddReference(node, ParseGuid(String(document[field].GetString(), document[field].GetStringLength())),
                                     origin, kind);
                };
                read_guid_field("_skeleton", "Skeleton");
                read_guid_field("_preview_mesh_guid", "PreviewMesh", EAssetReferenceKind::kBuildInput);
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
            else if (HasSuffix(node._type, "::TerrainAsset"))
            {
                JsonDocument document;
                String payload;
                if (!ReadJsonFile(system_path, document) || !ReadRequiredString(document, "_file", payload) || payload.empty())
                    return false;
                const String owner_uri = ToChar(node._logical_path);
                if (payload.find("://") != String::npos)
                {
                    String canonical;
                    if (!AssetStorage::NormalizeUri(payload, canonical) ||
                        AssetStorage::GetDomain(canonical) != AssetStorage::GetDomain(owner_uri))
                        return false;
                    const fs::path owner_path = ToWChar(owner_uri.substr(owner_uri.find("://") + 3u));
                    const fs::path payload_path = ToWChar(canonical.substr(canonical.find("://") + 3u));
                    payload = payload_path.lexically_relative(owner_path.parent_path()).generic_string();
                }
                if (!payload.ends_with(".alterrain"))
                    return false;
                node._build_inputs.emplace_back(ToWChar(payload));
                rapidjson::StringBuffer buffer;
                rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
                document.Accept(writer);
                const auto extracted = ExtractAssetDocumentReferences(node._type, StringView(buffer.GetString(), buffer.GetSize()));
                for (const auto &error : extracted._errors)
                    AddDiagnostic(result, "TERRAIN_REFERENCE_INVALID", EBuildDiagnosticSeverity::kError, node._guid, system_path, {}, error);
                if (!extracted._errors.empty())
                    return false;
                for (const auto &reference : extracted._references)
                {
                    if (reference._origin_field != "Header.Dependencies")
                        node._references.push_back(reference);
                }
            }
            else if (HasSuffix(node._type, "::VfxAsset") || HasSuffix(node._type, "::VfxAssetDocument"))
            {
                std::ifstream input(fs::path(system_path), std::ios::binary | std::ios::ate);
                const auto length = input ? input.tellg() : std::streampos(-1);
                if (length <= 0 || static_cast<u64>(length) > 32ull * 1024ull * 1024ull)
                    return false;
                String bytes(static_cast<size_t>(length), '\0');
                input.seekg(0);
                if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
                    return false;
                VfxEffectDesc description;
                VfxCodecResult validation;
                if (input.bad() || !DecodeVfxAssetDocument(bytes, node._guid, description, &validation))
                    return false;
                node._references = CollectVfxAssetReferences(description);
                if (vfx_resolver && !ValidateVfxChildGraph(node._guid, description, vfx_resolver, &validation))
                {
                    AddDiagnostic(result, validation._error_code, EBuildDiagnosticSeverity::kError, node._guid, system_path, {}, validation._message);
                    return false;
                }
            }
            else if (HasSuffix(node._type, "::WidgetAsset") || HasSuffix(node._type, "::WidgetAssetDocument"))
            {
                return CollectWidgetJsonReferences(node, result, system_path);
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
        return CollectDocumentReferences(document_path, node, diagnostics, {});
    }

    bool BuildAssetGraphCollector::CollectDocumentReferences(const WString &document_path, BuildAssetNode &node, Vector<BuildDiagnostic> &diagnostics,
                                                           const VfxDescriptionResolver &vfx_resolver)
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
        if (!LoadAssetDocumentHeader(document_path, header) || !CollectDocument(node, result, document_path, vfx_resolver))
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

        AssetDatabase assets;
        AssetStorage storage;
        const WString engine_root = request._engine_asset_root;
        const Path database_path = fs::path(project.LibraryDirectory()) / L"AssetDatabase.json";
        String storage_error;
        if (!engine_root.empty())
        {
            AssetSystemInitConfig config;
            config._engine_root = engine_root;
            config._project_root = project.RootDirectory();
            config._project_asset_root = project.AssetDirectory();
            config._project_library_root = project.LibraryDirectory();
            config._project_database_path = database_path;
            config._mount_project = true;
            config._mount_editor = false;
            config._read_only = true;
            config._cpu_only = true;
            config._validate_builtin_roots = false;
            if (!storage.Configure(config, storage_error))
            {
                AddDiagnostic(result, "ASSET_DB_MISSING", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(),
                              request._project_file_path, {}, storage_error);
                return result;
            }
            LoadAssetDatabase(PathUtils::FormatFilePath((fs::path(engine_root) / L"assetdb.alasset").wstring()),
                              EAssetDomain::kEngine, assets, result);
        }
        else
        {
            AssetSystemProjectMountConfig config;
            config._project_root = project.RootDirectory();
            config._project_asset_root = project.AssetDirectory();
            config._project_library_root = project.LibraryDirectory();
            config._project_database_path = database_path;
            config._read_only = true;
            if (!storage.MountProject(config, storage_error))
            {
                AddDiagnostic(result, "ASSET_DB_MISSING", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(),
                              request._project_file_path, {}, storage_error);
                return result;
            }
        }
        LoadAssetDatabase(PathUtils::FormatFilePath(database_path.wstring()), EAssetDomain::kProject, assets, result);

        for (const AssetRecord &record : assets.Query())
        {
            const Guid &owner_guid = record._guid;
            const String type = AssetTypeName(record._type);
            const WString system_path = storage.ResolvePath(record._uri).wstring();
            SubAssetExtraction extracted;
            if (HasSuffix(type, "::Mesh") || HasSuffix(type, "::SkeletonMesh"))
            {
                MeshAssetDocument document;
                if (!LoadDocument(system_path, document))
                {
                    continue;
                }
                extracted = ExtractMeshSubAssets(owner_guid, document);
            }
            else if (HasSuffix(type, "::SpriteAtlas"))
            {
                SpriteAtlasAssetDocument document;
                if (!LoadDocument(system_path, document))
                {
                    continue;
                }
                extracted = ExtractSpriteAtlasSubAssets(owner_guid, document);
            }
            else
            {
                continue;
            }
            // Invalid metadata is diagnosed when its owner enters the closure, as with the existing typed document checks.
            for (const SubAssetMetadata &metadata : extracted._sub_assets)
            {
                AssetRecord child;
                child._guid = metadata._guid;
                child._name = metadata._name;
                child._type = FindAssetType(metadata._type);
                child._domain = record._domain;
                child._sub_asset = SubAssetLocation{owner_guid, metadata._local_id};
                const auto existing = assets.Find(child._guid);
                if (!existing || !existing->_sub_asset || existing->_sub_asset->_owner_guid != owner_guid ||
                    existing->_sub_asset->_local_id != metadata._local_id || existing->_type != child._type)
                {
                    const AssetDatabaseResult registered = assets.Register(child);
                    if (!registered)
                    {
                        AddDiagnostic(result, "DUPLICATE_GUID", EBuildDiagnosticSeverity::kError, child._guid, system_path,
                                      {}, registered._code + ": " + registered._message);
                        continue;
                    }
                }
                for (const Guid &alias : metadata._legacy_aliases)
                {
                    const AssetDatabaseResult registered = assets.RegisterAlias(alias, child._guid, owner_guid, child._type);
                    if (!registered)
                    {
                        AddDiagnostic(result, "DUPLICATE_GUID", EBuildDiagnosticSeverity::kError, alias, system_path,
                                      {}, registered._code + ": " + registered._message);
                    }
                }
            }
        }

        auto find_root_guid = [&](const WString &uri, Guid &guid) -> bool
        {
            const auto record = assets.Find(StringView(ToChar(uri)));
            if (record)
            {
                guid = record->_guid;
                return true;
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
            const auto requested_record = assets.Find(pending._guid);
            const Guid owner_guid = requested_record && requested_record->_sub_asset ? requested_record->_sub_asset->_owner_guid : pending._guid;
            const auto record_copy = assets.Find(owner_guid);
            if (!record_copy)
            {
                AddDiagnostic(result, "MISSING_GUID", EBuildDiagnosticSeverity::kError, pending._guid, {}, pending._chain,
                              "Referenced GUID is not registered in the engine or project AssetDatabase");
                return;
            }
            if (active.contains(owner_guid))
            {
                AddDiagnostic(result, "REFERENCE_CYCLE", EBuildDiagnosticSeverity::kWarning, owner_guid,
                              ToWChar(record_copy->_uri), pending._chain, "Reference cycle detected");
                return;
            }
            if (visited.contains(owner_guid))
            {
                if (pending._package_required)
                    nodes[owner_guid]._package_required = true;
                return;
            }

            const AssetRecord &record = *record_copy;
            const WString system_path = storage.ResolvePath(record._uri).wstring();
            AssetDocumentHeader header;
            if (!FileManager::Exist(system_path))
            {
                AddDiagnostic(result, "MISSING_DOCUMENT", EBuildDiagnosticSeverity::kError, owner_guid,
                              system_path, pending._chain, "Asset document file does not exist");
                return;
            }
            if (!LoadAssetDocumentHeader(system_path, header))
            {
                AddDiagnostic(result, "MISSING_DOCUMENT", EBuildDiagnosticSeverity::kError, owner_guid,
                              system_path, pending._chain, "Asset document header could not be parsed");
                return;
            }
            if (Guid(header._guid) != owner_guid || FindAssetType(header._asset_type) != record._type)
            {
                AddDiagnostic(result, "HEADER_MISMATCH", EBuildDiagnosticSeverity::kError, owner_guid,
                              system_path, pending._chain, "Asset document header does not match AssetDatabase");
                return;
            }

            BuildAssetNode node;
            node._guid = owner_guid;
            node._domain = record._domain;
            node._type = AssetTypeName(record._type);
            node._logical_path = ToWChar(record._uri);
            node._package_required = pending._package_required;
            active.emplace(owner_guid);
            const size_t first_diagnostic = result._diagnostics.size();
            const VfxDescriptionResolver vfx_resolver = [&](const Guid &guid, VfxEffectDesc &description, String &error)
            {
                return ReadVfxAssetDescription(assets, storage, guid, description, error);
            };
            if (!CollectDocument(node, result, system_path, vfx_resolver))
            {
                for (size_t index = first_diagnostic; index < result._diagnostics.size(); ++index)
                    result._diagnostics[index]._reference_chain.insert(result._diagnostics[index]._reference_chain.begin(),
                                                                      pending._chain.begin(), pending._chain.end());
                AddDiagnostic(result, "MISSING_DOCUMENT", EBuildDiagnosticSeverity::kError, owner_guid,
                              system_path, pending._chain, "Typed asset document could not be loaded");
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
                const auto target = assets.Find(target_guid);
                if (!target)
                {
                    AddDiagnostic(result, "SCRIPT_RESOURCE_NOT_FOUND", EBuildDiagnosticSeverity::kError, owner_guid, system_path, chain,
                                  "Script resource " + resource._name + " at line " + std::to_string(resource._line) +
                                  " is not registered: " + resource._reference + "; repair the typed Lua property declaration.");
                    continue;
                }
                const auto target_owner = target->_sub_asset ? assets.Find(target->_sub_asset->_owner_guid) : target;
                chain.emplace_back(target_owner->_uri + " (" + target_guid.ToString() + ")");
                const String actual_type = AssetTypeName(target->_type);
                if (!ResourceTypeMatches(actual_type, resource._asset_type))
                {
                    AddDiagnostic(result, "SCRIPT_RESOURCE_TYPE_MISMATCH", EBuildDiagnosticSeverity::kError, owner_guid, system_path, chain,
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
                if (left._kind != right._kind)
                {
                    return static_cast<u8>(left._kind) < static_cast<u8>(right._kind);
                }
                return static_cast<u8>(left._dependency_type) < static_cast<u8>(right._dependency_type);
            });
            node._references.erase(std::unique(node._references.begin(), node._references.end(), [](const auto &left, const auto &right)
            {
                return left._guid == right._guid && left._origin_field == right._origin_field && left._kind == right._kind &&
                       left._dependency_type == right._dependency_type;
            }), node._references.end());
            std::sort(node._sub_asset_guids.begin(), node._sub_asset_guids.end());
            node._sub_asset_guids.erase(std::unique(node._sub_asset_guids.begin(), node._sub_asset_guids.end()), node._sub_asset_guids.end());
            nodes.emplace(owner_guid, node);
            node_chains.emplace(owner_guid, pending._chain);
            visited.emplace(owner_guid);
            for (auto &reference : nodes[owner_guid]._references)
            {
                const auto reference_record = assets.Find(reference._guid);
                if (reference._origin_field.starts_with("Terrain.Layers[") && reference_record &&
                    reference_record->_type != Render::Texture2D::StaticType())
                {
                    AddDiagnostic(result, "TERRAIN_TEXTURE_TYPE_MISMATCH", EBuildDiagnosticSeverity::kError, owner_guid, system_path,
                                  {reference._origin_field, reference._guid.ToString()}, "Terrain layer channels require Texture2D assets");
                }
                const bool is_sub_asset = reference_record && reference_record->_sub_asset.has_value();
                Guid target_guid = reference._guid;
                if (is_sub_asset)
                {
                    reference._owner_guid = reference_record->_sub_asset->_owner_guid;
                    target_guid = reference._owner_guid;
                    if (resolved_sub_assets.emplace(reference._guid).second)
                        ++result._stats._sub_asset_count;
                }
                Vector<String> chain = pending._chain;
                chain.emplace_back(reference._origin_field);
                chain.emplace_back(reference._guid.ToString());
                visit(PendingAsset{target_guid, reference._kind != EAssetReferenceKind::kBuildInput, std::move(chain)});
                if (is_sub_asset && nodes.contains(target_guid) &&
                    std::find(nodes.at(target_guid)._sub_asset_guids.begin(), nodes.at(target_guid)._sub_asset_guids.end(), reference._guid) ==
                        nodes.at(target_guid)._sub_asset_guids.end())
                {
                    AddDiagnostic(result, "SUBASSET_IDENTITY_INVALID", EBuildDiagnosticSeverity::kError, reference._guid, system_path,
                                  pending._chain, "Referenced sub-asset is absent from its real owner document: " + reference._guid.ToString());
                }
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
            const auto owner = assets.Find(owner_guid);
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
            AddDiagnostic(result, "DYNAMIC_REF_NOT_DECLARED", policy_severity, owner_guid, storage.ResolvePath(owner->_uri).wstring(), chain,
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
