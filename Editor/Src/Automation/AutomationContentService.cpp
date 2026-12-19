#include "Framework/Common/Log.h"
#include <optional>
#include "Animation/Clip.h"
#include "Framework/Core/FnvHash.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationVfxService.h"
#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationTerrainService.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainAuthoring.h"

#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationTransaction.h"
#include "BuildPipeline/BuildProfileStore.h"
#include "Project/ProjectManager.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/PrefabAsset.h"
#include "Assets/ScriptAsset.h"
#include "Assets/AssetPersistence.h"
#include "Assets/WidgetAuthoring.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Parser/GltfParser.h"
#include "Framework/Script/ScriptSystem.h"
#include "Input/InputActionAsset.h"
#include "Input/InputComposite.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Render/2D/Sprite.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Render/Shader.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Scene/PrefabSystem.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

using Ailu::Render::Texture2D;

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            void RegisterBuildProfileMethods(EditorAutomationRegistry &registry)
            {
                for (bool write : {false, true})
                {
                    AutomationMethodDesc desc;
                    desc._name = write ? "build.profile_roots.set" : "build.profile_roots.get";
                    desc._description = write ? "Replace one profile's supplemental roots; ordinary references remain owned by assets."
                                              : "Read a profile's supplemental asset URI/GUID roots.";
                    desc._permission = write ? EAutomationPermission::kSafeWrite : EAutomationPermission::kReadOnly;
                    desc._run_mode = write ? EAutomationRunMode::kEdit : EAutomationRunMode::kAny;
                    desc._input_schema.AddParam("profile", "Existing BuildProfiles.json profile name.", EAutomationValueType::kString, true);
                    if (write)
                        desc._input_schema.AddParam("assets", "Additional asset URI/GUID roots. Empty removes only this profile's supplements.",
                                                    EAutomationValueType::kString, true, true);
                    const String method = desc._name;
                    registry.Register(method, std::move(desc), [write](EditorAutomationContext &, const AutomationObject &arguments)
                    {
                        const auto &scene_manager = SceneManagement::SceneMgr::Get();
                        if (write && (scene_manager.IsPlaying() || scene_manager.IsSimulating()))
                            return AutomationResult::Fail(AutomationErrors::kEditorInPlayMode, "Build profile roots cannot change during Play or Simulate mode");
                        if (!ProjectManager::Get().HasOpenedProject())
                            return AutomationResult::Fail("project_not_open", "Open a project before editing build profiles");
                        const auto &project = ProjectManager::Get().CurrentProject();
                        if (write && project.IsReadOnly())
                            return AutomationResult::Fail("project_read_only", "Build profile roots cannot change in a read-only project");
                        const String name = arguments.at("profile").AsString();
                        const Path path = Path(project.ConfigDirectory()) / L"BuildProfiles.json";
                        Vector<String> assets;
                        String error;
                        if (write)
                        {
                            for (const auto &entry : arguments.at("assets").AsArray()) assets.push_back(entry.AsString());
                            if (!Build::BuildProfileStore::WriteAdditionalAssets(path, name, assets, error))
                                return AutomationResult::Fail("build_profile_write_failed", error);
                        }
                        if (!Build::BuildProfileStore::ReadAdditionalAssets(path, name, assets, error))
                            return AutomationResult::Fail("build_profile_read_failed", error);
                        AutomationArray roots;
                        for (const auto &asset : assets) roots.emplace_back(AutomationValue(asset));
                        return AutomationResult::Ok(AutomationValue(AutomationObject{{"profile", AutomationValue(name)},
                                                                                    {"assets", AutomationValue(std::move(roots))}}));
                    });
                }
            }

            using namespace SceneManagement;

            constexpr u64 kFnvOffset = 1469598103934665603ull;
            constexpr u32 kMaxRecipeAssets = 64u;
            constexpr u32 kMaxRecipeEntities = 256u;
            constexpr size_t kMaxScriptBytes = 4u * 1024u * 1024u;

            String HashHex(StringView text)
            {
                return std::format("{:016x}", Hash::Fnv1a64(text.data(), text.size(), kFnvOffset));
            }

            bool LooksLikeGuid(StringView text)
            {
                // Guid::IsValid() only checks non-empty; detect the serialized form explicitly.
                if (text.size() != 36u)
                    return false;
                for (size_t index = 0u; index < text.size(); ++index)
                {
                    const char character = text[index];
                    const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                    if (separator ? character != '-' : !std::isxdigit(static_cast<unsigned char>(character)))
                        return false;
                }
                return true;
            }

            AutomationObject MakeConflict(StringView code, StringView target, StringView message)
            {
                AutomationObject conflict;
                conflict.emplace("code", AutomationValue(String(code)));
                conflict.emplace("target", AutomationValue(String(target)));
                conflict.emplace("message", AutomationValue(String(message)));
                return conflict;
            }

            AutomationObject MakeWarning(StringView code, StringView target, StringView message)
            {
                return MakeConflict(code, target, message);
            }

            AutomationValue ToValueArray(const Vector<AutomationObject> &objects)
            {
                AutomationArray array;
                array.reserve(objects.size());
                for (const AutomationObject &object : objects)
                    array.emplace_back(AutomationValue(object));
                return AutomationValue(std::move(array));
            }

            bool NormalizeProjectUri(StringView input, String &out_uri, String &error)
            {
                out_uri.clear();
                String uri;
                if (input.empty() || !AssetSystem::TryNormalizeAssetUri(input, uri, EAssetDomain::kProject) ||
                    !uri.starts_with("project://") ||
                    AssetSystem::GetAssetPathDomain(uri) != EAssetDomain::kProject)
                {
                    error = std::format("'{}' must be a project:// asset path", input);
                    return false;
                }
                out_uri = std::move(uri);
                return true;
            }

            bool ResolveScriptPaths(StringView input, String &asset_path, String &source_path, String &error)
            {
                String uri;
                if (!NormalizeProjectUri(input, uri, error))
                    return false;
                if (uri.ends_with(".alasset"))
                {
                    asset_path = uri;
                    source_path = uri.substr(0u, uri.size() - 8u) + ".lua";
                }
                else if (uri.ends_with(".lua"))
                {
                    source_path = uri;
                    asset_path = uri.substr(0u, uri.size() - 4u) + ".alasset";
                }
                else
                {
                    error = "script asset path must end with .alasset or .lua";
                    return false;
                }
                return true;
            }

            bool RequireAssetExtension(StringView uri, StringView extension, String &error)
            {
                if (!uri.ends_with(extension))
                {
                    error = std::format("asset path must end with {}", extension);
                    return false;
                }
                return true;
            }

            Path ProjectSysPath(StringView uri)
            {
                return AssetSystem::GetResSysPath(String(uri));
            }

            // Import is intentionally restricted to the glTF subset handled by the existing importer.
            AutomationResult ImportProjectMesh(const AutomationObject &arguments)
            {
                namespace fs = std::filesystem;
                constexpr u64 kMaxSourceBytes = 16ull * 1024 * 1024;
                constexpr u64 kMaxDependencyBytes = 64ull * 1024 * 1024;
                constexpr u64 kMaxTotalBytes = 128ull * 1024 * 1024;
                constexpr size_t kMaxDependencies = 64u, kMaxOutputs = 256u;
                if (!ProjectManager::Get().HasOpenedProject())
                    return AutomationResult::Fail(AutomationErrors::kProjectNotOpen, "Open a project before importing a mesh");
                auto &resources = AssetSystem::Get();
                if (ProjectManager::Get().CurrentProject().IsReadOnly() || resources.Storage().IsReadOnly(EAssetDomain::kProject))
                    return AutomationResult::Fail(AutomationErrors::kPermissionDenied, "The project is read-only");
                const auto &manager = SceneManagement::SceneMgr::Get();
                if (manager.IsPlaying() || manager.IsSimulating())
                    return AutomationResult::Fail(AutomationErrors::kEditorInPlayMode, "Mesh import requires Edit mode");
                const auto source_it = arguments.find("source_path"), dest_it = arguments.find("destination_dir");
                if (arguments.size() != 2u || source_it == arguments.end() || dest_it == arguments.end() ||
                    !source_it->second.IsString() || !dest_it->second.IsString())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "source_path and destination_dir are required");

                String source_uri, dest_uri, error;
                if (!NormalizeProjectUri(source_it->second.AsString(), source_uri, error) ||
                    !NormalizeProjectUri(dest_it->second.AsString(), dest_uri, error) ||
                    source_uri != source_it->second.AsString() || dest_uri != dest_it->second.AsString() ||
                    !(source_uri.ends_with(".gltf") || source_uri.ends_with(".glb")) || dest_uri == "project://")
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Use canonical project URIs and a .gltf or .glb source");
                const bool is_glb = source_uri.ends_with(".glb");
                Path source, destination;
                String checked;
                if (!resources.Authoring().ResolveWritablePath(source_uri, checked, source, error) ||
                    !resources.Authoring().ResolveWritablePath(dest_uri, checked, destination, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, error);
                std::error_code ec;
                if (!fs::is_directory(destination.parent_path(), ec) || ec || fs::exists(destination, ec) || ec ||
                    !resources.Database().QueryDirectoryAssets(EAssetDomain::kProject, dest_uri, true).empty())
                    return AutomationResult::Fail(AutomationErrors::kAssetExists, "Destination must be a new directory under an existing project directory");

                struct ReadLeases
                {
                    Vector<HANDLE> _handles;
                    ~ReadLeases()
                    {
                        for (const HANDLE handle : _handles)
                            CloseHandle(handle);
                    }
                    bool Acquire(const Path &path, u64 limit, u64 &size)
                    {
                        HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                                    FILE_ATTRIBUTE_NORMAL, nullptr);
                        if (handle == INVALID_HANDLE_VALUE)
                            return false;
                        LARGE_INTEGER length{};
                        if (!GetFileSizeEx(handle, &length) || length.QuadPart < 0 || static_cast<u64>(length.QuadPart) > limit)
                        {
                            CloseHandle(handle);
                            return false;
                        }
                        _handles.push_back(handle);
                        size = static_cast<u64>(length.QuadPart);
                        return true;
                    }
                } leases;
                leases._handles.reserve(kMaxDependencies + 1u);
                u64 source_size = 0u;
                const u64 source_limit = is_glb ? kMaxDependencyBytes : kMaxSourceBytes;
                if (!leases.Acquire(source, source_limit, source_size))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  is_glb ? "Source is missing, busy, or exceeds 64 MiB"
                                                         : "Source is missing, busy, or exceeds 16 MiB");
                String json;
                if (!GltfParser::ValidateImportBudget(source.wstring(), error, &json))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);
                AutomationValue parsed;
                if (!AutomationJson::Read(json, parsed) || !parsed.IsObject())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Invalid glTF JSON");
                const auto &document = parsed.AsObject();
                const auto asset = document.find("asset");
                if (asset == document.end() || !asset->second.IsObject() || !asset->second.AsObject().contains("version") ||
                    !asset->second.AsObject().at("version").IsString() || asset->second.AsObject().at("version").AsString() != "2.0")
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Only glTF 2.0 is supported");
                for (const char *key : {"extensionsUsed", "extensionsRequired"})
                    if (const auto it = document.find(key); it != document.end() &&
                        (!it->second.IsArray() || !it->second.AsArray().empty()))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "glTF extensions are not supported by this import endpoint");
                for (const auto &[key, limit] : Vector<std::pair<String, size_t>>{
                         {"buffers", kMaxDependencies}, {"images", kMaxDependencies}, {"materials", 64u}, {"meshes", 64u},
                         {"nodes", 4096u}, {"accessors", 16384u}, {"bufferViews", 16384u}})
                {
                    if (const auto it = document.find(key); it != document.end() &&
                        (!it->second.IsArray() || it->second.AsArray().size() > limit))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "glTF array exceeds the import budget: " + key);
                }
                std::set<String> external;
                u64 buffer_bytes = 0u;
                for (const String &kind : {String("buffers"), String("images")})
                {
                    const auto entries = document.find(kind);
                    if (entries == document.end())
                        continue;
                    for (const auto &entry : entries->second.AsArray())
                    {
                        if (!entry.IsObject())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Invalid glTF resource entry");
                        const auto &object = entry.AsObject();
                        if (kind == "buffers")
                        {
                            const auto length = object.find("byteLength");
                            if (length == object.end() || !length->second.IsInt() || length->second.AsFloat() < 0 ||
                                length->second.AsFloat() > static_cast<f64>(kMaxDependencyBytes) ||
                                buffer_bytes + length->second.AsUInt() > kMaxTotalBytes)
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "glTF buffer budget exceeded");
                            buffer_bytes += length->second.AsUInt();
                        }
                        const auto uri = object.find("uri");
                        if (is_glb && uri == object.end())
                        {
                            if (kind == "buffers")
                                continue;
                            const auto buffer_view = object.find("bufferView");
                            if (kind == "images" && buffer_view != object.end() && buffer_view->second.IsInt() &&
                                buffer_view->second.AsInt() >= 0)
                                continue;
                        }
                        if (uri == object.end() || !uri->second.IsString())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Embedded images and missing buffer URIs are unsupported");
                        const String &value = uri->second.AsString();
                        if (value.starts_with("data:"))
                        {
                            const auto comma = value.find(',');
                            if (kind != "buffers" || comma == String::npos ||
                                !(value.starts_with("data:application/octet-stream;base64,") ||
                                  value.starts_with("data:application/gltf-buffer;base64,")))
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unsupported glTF data URI");
                            continue;
                        }
                        if (value.empty() || value.size() > 512u || value.find_first_of("\\:%?#") != String::npos ||
                            value.starts_with("/") || value.find("..") != String::npos)
                            return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "glTF dependencies must be contained relative paths");
                        external.insert(value);
                    }
                }
                if (external.size() > kMaxDependencies)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Too many glTF dependencies");
                const auto importer_uris = GltfParser::CollectExternalDependencyUris(source.wstring());
                if (importer_uris.size() != external.size() ||
                    std::any_of(importer_uris.begin(), importer_uris.end(), [&](const auto &uri) { return !external.contains(uri); }))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "glTF dependency parser disagreement");
                u64 total = source_size;
                std::set<String> copied_names;
                for (const auto &uri : external)
                {
                    Path dependency;
                    if (!GltfParser::TryResolveExternalDependencyPath(source.wstring(), uri, dependency))
                        return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Invalid glTF dependency path");
                    String filename = PathUtils::ToUtf8(dependency.filename());
                    std::transform(filename.begin(), filename.end(), filename.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (!copied_names.insert(filename).second)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "glTF dependency filenames must be unique");
                    const String dependency_uri = resources.GetAssetUri(dependency);
                    Path checked_path;
                    if (!dependency_uri.starts_with("project://") ||
                        !resources.Authoring().ResolveWritablePath(dependency_uri, checked, checked_path, error) ||
                        checked_path != fs::absolute(dependency, ec).lexically_normal() || ec)
                        return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "glTF dependency is outside the project or uses a reparse path");
                    u64 size = 0u;
                    if (!leases.Acquire(checked_path, kMaxDependencyBytes, size) || total + size > kMaxTotalBytes)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "glTF dependency is missing, busy, or exceeds the byte budget");
                    total += size;
                }
                if (!fs::create_directory(destination, ec) || ec)
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed, "Could not create the new destination directory");

                const auto partial_failure = [&](const String &message)
                {
                    auto result = AutomationResult::Fail(AutomationErrors::kContentWriteFailed, message);
                    result._error._details.emplace("destination_dir", AutomationValue(dest_uri));
                    result._error._details.emplace("state_restored", AutomationValue(false));
                    result._error._details.emplace("rollback_failures", AutomationValue(AutomationArray{
                        AutomationValue("Import may have written source files or assets; inspect the new destination before retrying")}));
                    return result;
                };
                try
                {
                    MeshImportSetting setting;
                    setting._is_copy = true;
                    setting._is_combine_mesh = true;
                    setting._import_flag = MeshImportSetting::kImportFlagMesh | MeshImportSetting::kImportFlagMaterial;
                    if (!resources.Authoring().Import(source, destination, setting))
                        return partial_failure("Mesh import failed; inspect the destination");
                    const auto outputs = resources.Database().QueryDirectoryAssets(EAssetDomain::kProject, dest_uri, true);
                    if (outputs.empty() || outputs.size() > kMaxOutputs)
                        return partial_failure("Mesh import output count is invalid; inspect the destination");
                    AutomationArray registered;
                    bool has_mesh = false;
                    for (const auto &output : outputs)
                    {
                        const String type = NormalizeTypeName(Ailu::AssetTypeName(output._type));
                        has_mesh = has_mesh || type == "Ailu.Render.Mesh";
                        registered.emplace_back(AutomationObject{{"asset_guid", AutomationValue(output._guid.ToString())},
                            {"path", AutomationValue(output._uri)}, {"type", AutomationValue(type)}});
                    }
                    if (!has_mesh)
                        return partial_failure("Mesh import produced no registered static Mesh");
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"source_path", AutomationValue(source_uri)},
                        {"destination_dir", AutomationValue(dest_uri)}, {"outputs", AutomationValue(std::move(registered))}}));
                }
                catch (const std::exception &exception)
                {
                    return partial_failure(String("Mesh import failed: ") + exception.what());
                }
            }

            bool EnsureParentDirectory(const Path &path)
            {
                std::error_code ec;
                if (!path.parent_path().empty())
                    std::filesystem::create_directories(path.parent_path(), ec);
                return !ec;
            }

            bool WriteTextAtomically(const Path &path, StringView text)
            {
                return EnsureParentDirectory(path) && SaveAssetTextAtomically(text, path);
            }

            bool ReadTextFile(const Path &path, String &out)
            {
                out.clear();
                std::ifstream input(path, std::ios::binary);
                if (!input) return false;
                out.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
                return !input.bad();
            }

            bool ReadScriptSource(const Path &path, String &out)
            {
                out.clear();
                std::ifstream input(path, std::ios::binary | std::ios::ate);
                const auto length = input ? input.tellg() : std::streampos(-1);
                if (length < 0 || static_cast<u64>(length) > kMaxScriptBytes)
                    return false;
                out.resize(static_cast<size_t>(length));
                input.seekg(0);
                return static_cast<bool>(input.read(out.data(), static_cast<std::streamsize>(length))) && out.find('\0') == String::npos;
            }

            bool ReplaceScriptSource(const Path &path, StringView source, const String &expected_hash, String &current_hash)
            {
                Path temporary = path;
                temporary += Path(".pending-" + Guid::Generate().ToString());
                if (!WriteTextAtomically(temporary, source))
                    return false;

                // Prepare the replacement first, then compare the live file immediately before ReplaceFileW.
                // Windows has no pathname compare-and-swap primitive, so a noncooperating rename can still race this check.
                String current;
                bool replaced = false;
                const DWORD attributes = GetFileAttributesW(path.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_READONLY)) &&
                    ReadScriptSource(path, current))
                {
                    current_hash = HashHex(current);
                    if (current_hash == expected_hash)
                        replaced = ReplaceFileW(path.c_str(), temporary.c_str(), nullptr, 0u, nullptr, nullptr) != FALSE;
                }
                std::error_code error;
                std::filesystem::remove(temporary, error);
                return replaced;
            }

            AutomationResult ResolveProjectScript(const AutomationObject &arguments, std::optional<AssetRecord> &asset, Path &source_path)
            {
                if (!ProjectManager::Get().HasOpenedProject())
                    return AutomationResult::Fail("project_not_open", "Open a project before accessing scripts");
                auto &resources = AssetSystem::Get();
                if (const auto guid_it = arguments.find("asset_guid"); guid_it != arguments.end())
                {
                    if (!guid_it->second.IsString() || !LooksLikeGuid(guid_it->second.AsString()))
                        return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "asset_guid is invalid");
                    asset = resources.Database().Find(Guid(guid_it->second.AsString()));
                }
                else if (const auto path_it = arguments.find("asset_path"); path_it != arguments.end() && path_it->second.IsString())
                {
                    String uri, error;
                    if (!NormalizeProjectUri(path_it->second.AsString(), uri, error))
                        return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, error);
                    asset = resources.Database().Find(uri);
                }
                else
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_guid or asset_path is required");

                if (!asset)
                    return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "script asset not found");
                if (asset->_domain != EAssetDomain::kProject || asset->_type != ScriptAsset::StaticType() || !asset->_uri.starts_with("project://"))
                    return AutomationResult::Fail(AutomationErrors::kAssetConflict, "a project ScriptAsset is required");
                if (!resources.GetHandle<Object>(asset->_guid).ResolveMutableSnapshot())
                {
                    AssetDocumentHeader header;
                    if (!LoadAssetDocumentHeader(ProjectSysPath(asset->_uri).wstring(), header) || header._guid != asset->_guid.ToString() ||
                        NormalizeTypeName(header._asset_type) != NormalizeTypeName(asset->_type->FullName()))
                        return AutomationResult::Fail(AutomationErrors::kAssetConflict, "Script document identity differs from its registered asset");
                    if (!resources.LoadSnapshot<ScriptAsset>(asset->_uri))
                        return AutomationResult::Fail(AutomationErrors::kContentWriteFailed, "Script asset could not be loaded");
                }
                const auto script = resources.LoadSnapshot<ScriptAsset>(asset->_guid);
                if (!script || script->SourceFile().empty())
                    return AutomationResult::Fail(AutomationErrors::kAssetConflict, "Script asset has no source file");
                source_path = PathUtils::IsSystemPath(script->SourceFile()) ? PathUtils::FromUtf8(script->SourceFile())
                                                                            : ProjectSysPath(script->SourceFile());
                std::error_code ec;
                const Path canonical = std::filesystem::canonical(source_path, ec);
                const Path root = std::filesystem::canonical(resources.Storage().Root(EAssetDomain::kProject), ec);
                const Path relative = canonical.lexically_relative(root);
                if (ec || relative.empty() || relative.is_absolute() || *relative.begin() == ".." || canonical.extension() != ".lua")
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Script source must be a project asset Lua file");
                return AutomationResult::Ok(AutomationValue{});
            }

            u32 ScriptErrorLine(StringView message)
            {
                for (size_t index = 0u; index < message.size(); ++index)
                {
                    if (message[index] != ':')
                        continue;
                    u32 line = 0u;
                    size_t cursor = index + 1u;
                    while (cursor < message.size() && message[cursor] >= '0' && message[cursor] <= '9' && line < 1000000u)
                        line = line * 10u + static_cast<u32>(message[cursor++] - '0');
                    if (line && cursor < message.size() && message[cursor] == ':')
                        return line;
                }
                return 0u;
            }

            AutomationObject ScriptStatusValue(const AssetRecord &asset, const Path &path, StringView source)
            {
                const auto status = ScriptSystem::Get().GetScriptReloadStatus(asset._guid);
                const String source_hash = HashHex(source);
                String state = status._status;
                if (state == "ready" && status._active_hash != source_hash)
                    state = "pending";
                return {{"asset_guid", AutomationValue(asset._guid.ToString())},
                        {"asset_path", AutomationValue(asset._uri)},
                        {"source_path", AutomationValue(AssetSystem::Get().Storage().GetUri(path))},
                        {"source_hash", AutomationValue(source_hash)},
                        {"content_hash", AutomationValue(source_hash)},
                        {"active_hash", AutomationValue(status._active_hash)},
                        {"generation", AutomationValue(status._generation)},
                        {"instance_count", AutomationValue(status._instance_count)},
                        {"adopted_count", AutomationValue(status._adopted_count)},
                        {"observed_count", AutomationValue(status._observed_count)},
                        {"failed_count", AutomationValue(status._failed_count)},
                        {"status", AutomationValue(state)},
                        {"message", AutomationValue(status._message)},
                        {"line", AutomationValue(status._line)},
                        {"available", AutomationValue(status._available)}};
            }

            std::optional<AssetRecord> CreateAndSaveAsset(const String &asset_path, const Ref<Object> &object)
            {
                const auto result = AssetSystem::Get().Authoring().CreateAndSave(asset_path, object);
                if (!result._success)
                    LOG_ERROR("Asset creation failed: {} [{}]: {}", asset_path, result._code, result._message);
                return result._success ? AssetSystem::Get().Database().Find(result._guid) : std::optional<AssetRecord>{};
            }

            String UriStem(StringView uri)
            {
                const size_t slash = uri.find_last_of('/');
                String file(uri.substr(slash == StringView::npos ? 0u : slash + 1u));
                const size_t dot = file.find_last_of('.');
                return dot == String::npos ? file : file.substr(0u, dot);
            }

            String AssetTypeName(const std::optional<AssetRecord> &asset)
            {
                return asset.has_value() && asset->_type != nullptr
                           ? NormalizeTypeName(asset->_type->FullName())
                           : String{};
            }

            const ComponentEditorInfo *FindComponentInfo(StringView component_type)
            {
                for (const ComponentEditorInfo &info : ComponentEditorRegistry::Get().Components())
                {
                    if (ComponentStableTypeName(info._component_type) == component_type)
                        return &info;
                }
                return nullptr;
            }

            String MakeDefaultScriptSource(StringView class_name)
            {
                return std::format(R"(-- {} : AiluScript
local script = {{}}

function script:on_create()
end

function script:on_update(delta_time)
end

return script
)", class_name);
            }

            bool ValidateScript(StringView source, StringView name, String &error)
            {
                return ScriptSystem::Get().ValidateScriptSource(String(source), String(name), error);
            }

            bool IsAssetGuidProperty(StringView component_type, StringView property_path)
            {
                return (component_type == "Ailu.ECS.TerrainComponent" && property_path == "_terrain_guid") ||
                       (component_type == "Ailu.ECS.ScriptComponent" && property_path == "_script_asset") ||
                       (component_type == "Ailu.ECS.SpriteRendererComponent" &&
                        (property_path == "_sprite_guid" || property_path == "_material_guid"));
            }

            bool ValidateAssetGuidReference(StringView component_type, StringView property_path, const Guid &guid,
                                            String &error)
            {
                if (guid.IsEmpty())
                    return true;
                if (!guid.IsValid() || (component_type == "Ailu.ECS.TerrainComponent" && !LooksLikeGuid(guid.ToString())))
                {
                    error = "asset reference guid is invalid";
                    return false;
                }
                if (component_type == "Ailu.ECS.TerrainComponent" && property_path == "_terrain_guid")
                {
                    if (AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid) == nullptr)
                    {
                        error = std::format("terrain asset {} could not be loaded", guid.ToString());
                        return false;
                    }
                    return true;
                }
                if (component_type == "Ailu.ECS.ScriptComponent")
                {
                    if (AssetSystem::Get().LoadSnapshot<ScriptAsset>(guid) == nullptr)
                    {
                        error = std::format("script asset {} could not be loaded", guid.ToString());
                        return false;
                    }
                    return true;
                }
                if (component_type == "Ailu.ECS.SpriteRendererComponent" && property_path == "_sprite_guid")
                {
                    if (AssetSystem::Get().LoadSnapshot<Render::Sprite>(guid) == nullptr)
                    {
                        error = std::format("sprite asset {} could not be loaded", guid.ToString());
                        return false;
                    }
                    return true;
                }
                if (component_type == "Ailu.ECS.SpriteRendererComponent" && property_path == "_material_guid")
                {
                    if (AssetSystem::Get().LoadSnapshot<Render::Material>(guid) == nullptr)
                    {
                        error = std::format("material asset {} could not be loaded", guid.ToString());
                        return false;
                    }
                    return true;
                }
                return true;
            }

            bool ResolveRecipeValue(const AutomationValue &value, const HashMap<String, String> &asset_guids,
                                    AutomationValue &out, String &error)
            {
                if (value.IsString())
                {
                    const String &text = value.AsString();
                    if (text.size() > 1u && text[0] == '$')
                    {
                        const auto it = asset_guids.find(text.substr(1u));
                        if (it == asset_guids.end())
                        {
                            error = std::format("asset reference '{}' is not declared", text);
                            return false;
                        }
                        out = AutomationValue(it->second);
                        return true;
                    }
                    out = value;
                    return true;
                }
                if (value.IsArray())
                {
                    AutomationArray array;
                    array.reserve(value.AsArray().size());
                    for (const AutomationValue &entry : value.AsArray())
                    {
                        AutomationValue resolved;
                        if (!ResolveRecipeValue(entry, asset_guids, resolved, error))
                            return false;
                        array.emplace_back(std::move(resolved));
                    }
                    out = AutomationValue(std::move(array));
                    return true;
                }
                if (value.IsObject())
                {
                    AutomationObject object;
                    for (const auto &[key, entry] : value.AsObject())
                    {
                        AutomationValue resolved;
                        if (!ResolveRecipeValue(entry, asset_guids, resolved, error))
                            return false;
                        object.emplace(key, std::move(resolved));
                    }
                    out = AutomationValue(std::move(object));
                    return true;
                }
                out = value;
                return true;
            }

            struct RecipeAssetSpec
            {
                String _id;
                String _kind;
                String _asset_path;
                String _source_path;
                String _source;
                String _texture_ref;
                String _texture_guid;
                String _texture_path;
                String _shader_path;
                AutomationObject _terrain_arguments;
                Ref<TerrainAsset> _terrain_candidate;
                f32 _size = 1.0f;
                Vector2f _pivot = Vector2f(0.5f, 0.5f);
                Vector4f _uv_rect = Vector4f(0.0f, 0.0f, 1.0f, 1.0f);
            };

            struct RecipeEntitySpec
            {
                String _id;
                String _name;
                String _identity_tag;
                bool _is_camera = false;
                Vector3f _position = Vector3f::kZero;
                Quaternion _rotation = Quaternion::Identity();
                Vector3f _scale = Vector3f::kOne;
                bool _has_position = false;
                bool _has_rotation = false;
                bool _has_scale = false;
                Vector<std::pair<String, AutomationObject>> _components;
            };

            struct ParsedRecipe
            {
                String _id;
                i32 _version = 1;
                Vector<RecipeAssetSpec> _assets;
                Vector<std::pair<String, String>> _asset_refs;
                Vector<std::pair<String, String>> _input_actions;
                Vector<RecipeEntitySpec> _entities;
            };

            struct RecipeAssetResolution
            {
                RecipeAssetSpec _spec;
                String _guid;
                String _action;
                bool _exists = false;
                String _content_hash;
            };

            struct RecipeEntityResolution
            {
                RecipeEntitySpec _spec;
                Guid _guid;
                bool _exists = false;
                String _action;
                Vector<String> _components_to_add;
            };

            struct RecipePlan
            {
                ParsedRecipe _recipe;
                Vector<RecipeAssetResolution> _assets;
                Vector<RecipeEntityResolution> _entities;
                HashMap<String, String> _asset_guids;
                Vector<AutomationObject> _conflicts;
                Vector<AutomationObject> _warnings;
                u32 _operations_planned = 0u;
                bool _valid = true;
            };



            bool ReadVector3Member(const AutomationObject &object, const char *key, Vector3f &out, bool &present,
                                   String &error)
            {
                const auto it = object.find(key);
                if (it == object.end())
                    return true;
                if (!it->second.IsArray() || it->second.AsArray().size() != 3u)
                {
                    error = std::format("'{}' must be [x,y,z]", key);
                    return false;
                }
                const AutomationArray &array = it->second.AsArray();
                for (const AutomationValue &component : array)
                {
                    if (!component.IsNumber() || !std::isfinite(component.AsFloat()))
                    {
                        error = std::format("'{}' components must be finite numbers", key);
                        return false;
                    }
                }
                out = ToVector3f(it->second);
                present = true;
                return true;
            }

            bool ReadQuaternionMember(const AutomationObject &object, const char *key, Quaternion &out, bool &present,
                                      String &error)
            {
                const auto it = object.find(key);
                if (it == object.end())
                    return true;
                if (!it->second.IsArray() || it->second.AsArray().size() != 4u)
                {
                    error = std::format("'{}' must be [x,y,z,w]", key);
                    return false;
                }
                for (const AutomationValue &component : it->second.AsArray())
                {
                    if (!component.IsNumber() || !std::isfinite(component.AsFloat()))
                    {
                        error = std::format("'{}' components must be finite numbers", key);
                        return false;
                    }
                }
                out = ToQuaternion(it->second);
                present = true;
                return true;
            }

            bool IsValidRecipeId(StringView id)
            {
                if (id.empty() || id.size() > 64u)
                    return false;
                return std::all_of(id.begin(), id.end(), [](char character)
                {
                    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                           (character >= '0' && character <= '9') || character == '_' || character == '-' ||
                           character == '.';
                });
            }

            bool ParseInputValueType(StringView name, EInputValueType &out)
            {
                if (name == "button") out = EInputValueType::kButton;
                else if (name == "axis1d") out = EInputValueType::kAxis1D;
                else if (name == "axis2d") out = EInputValueType::kAxis2D;
                else if (name == "axis3d") out = EInputValueType::kAxis3D;
                else return false;
                return true;
            }

            void AddButtonBinding(InputAction &action, StringView control_path)
            {
                InputBinding binding;
                binding._name = "Binding";
                binding._control_path = String(control_path);
                action.AddBinding(std::move(binding));
            }

            bool ParseInputAction(const AutomationValue &value, InputAction &out, u32 id, String &error)
            {
                if (!value.IsObject())
                {
                    error = "input action must be an object";
                    return false;
                }
                const AutomationObject &object = value.AsObject();
                const auto name_it = object.find("name");
                const auto type_it = object.find("type");
                if (name_it == object.end() || !name_it->second.IsString() || name_it->second.AsString().empty() ||
                    type_it == object.end() || !type_it->second.IsString())
                {
                    error = "input action requires name and type";
                    return false;
                }
                EInputValueType value_type = EInputValueType::kButton;
                if (!ParseInputValueType(type_it->second.AsString(), value_type))
                {
                    error = std::format("input action '{}' has unsupported type '{}'", name_it->second.AsString(),
                                        type_it->second.AsString());
                    return false;
                }
                out = InputAction(name_it->second.AsString());
                out.SetId(id);
                out.SetValueType(value_type);
                out.SetActionType(value_type == EInputValueType::kButton ? EInputActionType::kButton
                                                                         : EInputActionType::kValue);
                if (value_type == EInputValueType::kButton)
                {
                    if (const auto bindings_it = object.find("bindings"); bindings_it != object.end())
                    {
                        if (!bindings_it->second.IsArray())
                        {
                            error = std::format("input action '{}' bindings must be an array", out.GetName());
                            return false;
                        }
                        for (const AutomationValue &binding_value : bindings_it->second.AsArray())
                        {
                            if (!binding_value.IsString())
                            {
                                error = std::format("input action '{}' binding must be a string", out.GetName());
                                return false;
                            }
                            AddButtonBinding(out, binding_value.AsString());
                        }
                    }
                }
                else if (value_type == EInputValueType::kAxis1D)
                {
                    const auto positive_it = object.find("positive");
                    const auto negative_it = object.find("negative");
                    if (positive_it == object.end() || !positive_it->second.IsString() ||
                        negative_it == object.end() || !negative_it->second.IsString())
                    {
                        error = std::format("input action '{}' axis1d requires positive and negative paths", out.GetName());
                        return false;
                    }
                    auto composite = MakeScope<Axis1DCompositeBinding>();
                    composite->_positive._control_path = positive_it->second.AsString();
                    composite->_negative._control_path = negative_it->second.AsString();
                    out.SetComposite(std::move(composite));
                }
                else if (value_type == EInputValueType::kAxis2D)
                {
                    const char *keys[] = {"up", "down", "left", "right"};
                    const AutomationValue *values[4] = {};
                    for (size_t index = 0u; index < 4u; ++index)
                    {
                        const auto it = object.find(keys[index]);
                        if (it == object.end() || !it->second.IsString())
                        {
                            error = std::format("input action '{}' axis2d requires up/down/left/right paths",
                                                out.GetName());
                            return false;
                        }
                        values[index] = &it->second;
                    }
                    auto composite = MakeScope<Axis2DCompositeBinding>();
                    composite->_up._control_path = values[0]->AsString();
                    composite->_down._control_path = values[1]->AsString();
                    composite->_left._control_path = values[2]->AsString();
                    composite->_right._control_path = values[3]->AsString();
                    out.SetComposite(std::move(composite));
                }
                else
                {
                    error = std::format("input action '{}' axis3d is not supported by this authoring API", out.GetName());
                    return false;
                }
                return true;
            }

            bool ParseAssetSpec(const AutomationObject &object, const String &default_kind, RecipeAssetSpec &out,
                                Vector<AutomationObject> &conflicts, String &error)
            {
                const auto id_it = object.find("id");
                const auto path_it = object.find("path");
                if (id_it == object.end() || !id_it->second.IsString() || !IsValidRecipeId(id_it->second.AsString()))
                {
                    error = "asset id is required and must be a bounded identifier";
                    return false;
                }
                if (path_it == object.end() || !path_it->second.IsString())
                {
                    error = std::format("asset '{}' requires a path", id_it->second.AsString());
                    return false;
                }
                out._id = id_it->second.AsString();
                out._kind = default_kind;
                if (const auto kind_it = object.find("kind"); kind_it != object.end())
                {
                    if (!kind_it->second.IsString())
                    {
                        error = std::format("asset '{}' kind must be a string", out._id);
                        return false;
                    }
                    out._kind = kind_it->second.AsString();
                }
                if (out._kind != "script" && out._kind != "sprite" && out._kind != "material" && out._kind != "terrain")
                {
                    error = std::format("asset '{}' has unsupported kind '{}'", out._id, out._kind);
                    return false;
                }
                if (out._kind == "script")
                {
                    if (!ResolveScriptPaths(path_it->second.AsString(), out._asset_path, out._source_path, error))
                        return false;
                    const auto source_it = object.find("source");
                    const auto source_path_it = object.find("source_path");
                    if (source_it != object.end() && source_path_it != object.end())
                    {
                        error = std::format("asset '{}' cannot declare both source and source_path", out._id);
                        return false;
                    }
                    if (source_it != object.end())
                    {
                        if (!source_it->second.IsString())
                        {
                            error = std::format("asset '{}' source must be a string", out._id);
                            return false;
                        }
                        out._source = source_it->second.AsString();
                    }
                    else if (source_path_it != object.end())
                    {
                        if (!source_path_it->second.IsString())
                        {
                            error = std::format("asset '{}' source_path must be a string", out._id);
                            return false;
                        }
                        String source_uri;
                        String path_error;
                        if (!NormalizeProjectUri(source_path_it->second.AsString(), source_uri, path_error))
                        {
                            error = std::format("asset '{}': {}", out._id, path_error);
                            return false;
                        }
                        if (!ReadTextFile(ProjectSysPath(source_uri), out._source))
                        {
                            error = std::format("asset '{}' source_path '{}' could not be read", out._id, source_uri);
                            return false;
                        }
                    }
                    if (out._source.empty())
                        out._source = MakeDefaultScriptSource(UriStem(out._source_path));
                    String compile_error;
                    if (!ValidateScript(out._source, out._source_path, compile_error))
                    {
                        AutomationObject conflict = MakeConflict(AutomationErrors::kScriptCompileFailed, out._id,
                                                                 compile_error);
                        conflict.emplace("asset_path", AutomationValue(out._asset_path));
                        conflicts.emplace_back(std::move(conflict));
                        return false;
                    }
                }
                else
                {
                    if (!RequireAssetExtension(path_it->second.AsString(), ".alasset", error))
                        return false;
                    String normalized;
                    if (!NormalizeProjectUri(path_it->second.AsString(), normalized, error))
                        return false;
                    out._asset_path = normalized;
                    if (out._kind == "terrain")
                    {
                        out._terrain_arguments = {{"kind", AutomationValue("terrain")}, {"asset_path", AutomationValue(normalized)}};
                        if (const auto terrain_it = object.find("terrain"); terrain_it != object.end())
                            out._terrain_arguments.emplace("terrain", terrain_it->second);
                        const auto prepared = AutomationTerrainService::PrepareCreate(out._terrain_arguments, out._terrain_candidate);
                        if (!prepared._success)
                        {
                            error = std::format("terrain asset '{}': {}", out._id, prepared._error._message);
                            conflicts.emplace_back(MakeConflict(prepared._error._code, out._id, prepared._error._message));
                            return false;
                        }
                        return true;
                    }
                    if (!ReadStringMember(object, "texture_ref", out._texture_ref, false, error) ||
                        !ReadStringMember(object, "texture_guid", out._texture_guid, false, error) ||
                        !ReadStringMember(object, "texture_path", out._texture_path, false, error) ||
                        !ReadStringMember(object, "shader_path", out._shader_path, false, error))
                        return false;
                    if (const auto size_it = object.find("size"); size_it != object.end())
                    {
                        if (!size_it->second.IsNumber() || !std::isfinite(size_it->second.AsFloat()) ||
                            size_it->second.AsFloat() <= 0.0)
                        {
                            error = std::format("asset '{}' size must be positive", out._id);
                            return false;
                        }
                        out._size = static_cast<f32>(size_it->second.AsFloat());
                    }
                    if (const auto pivot_it = object.find("pivot"); pivot_it != object.end())
                    {
                        if (!pivot_it->second.IsArray() || pivot_it->second.AsArray().size() != 2u)
                        {
                            error = std::format("asset '{}' pivot must be [x,y]", out._id);
                            return false;
                        }
                        out._pivot = ToVector2f(pivot_it->second, out._pivot);
                    }
                    if (const auto uv_it = object.find("uv_rect"); uv_it != object.end())
                    {
                        if (!uv_it->second.IsArray() || uv_it->second.AsArray().size() != 4u)
                        {
                            error = std::format("asset '{}' uv_rect must be [x,y,w,h]", out._id);
                            return false;
                        }
                        out._uv_rect = ToVector4f(uv_it->second, out._uv_rect);
                    }
                    if (out._kind == "sprite")
                    {
                        if (out._texture_ref.empty() && out._texture_guid.empty() && out._texture_path.empty())
                        {
                            error = std::format("sprite asset '{}' requires texture_ref, texture_guid or texture_path",
                                                out._id);
                            return false;
                        }
                    }
                }
                return true;
            }

            bool ParseComponentProperties(const AutomationObject &components, StringView owner,
                                          Vector<std::pair<String, AutomationObject>> &out, String &error)
            {
                Vector<String> component_types;
                component_types.reserve(components.size());
                for (const auto &[component_type, properties] : components)
                {
                    if (!properties.IsObject())
                    {
                        error = std::format("{} component '{}' properties must be an object", owner, component_type);
                        return false;
                    }
                    component_types.emplace_back(component_type);
                }
                std::sort(component_types.begin(), component_types.end());
                for (const String &component_type : component_types)
                {
                    if (FindComponentInfo(component_type) == nullptr)
                    {
                        error = std::format("{} uses unsupported component '{}'", owner, component_type);
                        return false;
                    }
                    const ComponentDescriptor *descriptor = ComponentDescriptorRegistry::Get().Find(component_type);
                    if (descriptor == nullptr)
                    {
                        error = std::format("{} component '{}' has no automation descriptor", owner, component_type);
                        return false;
                    }
                    const AutomationObject &properties = components.at(component_type).AsObject();
                    Vector<String> property_paths;
                    property_paths.reserve(properties.size());
                    for (const auto &[path, value] : properties)
                    {
                        (void) value;
                        property_paths.emplace_back(path);
                    }
                    std::sort(property_paths.begin(), property_paths.end());
                    for (const String &path : property_paths)
                    {
                        if (!descriptor->_writers.contains(path))
                        {
                            error = std::format("{} component '{}' property '{}' is not editable", owner, component_type,
                                                path);
                            return false;
                        }
                    }
                    out.emplace_back(component_type, properties);
                }
                return true;
            }

            bool ParseRecipe(const AutomationObject &recipe, ParsedRecipe &out, Vector<AutomationObject> &conflicts,
                             String &error)
            {
                ReadStringMember(recipe, "id", out._id, true, error);
                if (error.empty() && !IsValidRecipeId(out._id))
                    error = "recipe id must be a bounded identifier";
                if (!error.empty())
                    return false;
                if (const auto version_it = recipe.find("version"); version_it != recipe.end())
                {
                    if (!version_it->second.IsInt() || version_it->second.AsInt() != 1)
                    {
                        error = "recipe version must be 1";
                        return false;
                    }
                }
                static const std::array<StringView, 9> kAllowedKeys = {
                    "id", "version", "description", "assets", "asset_refs", "scripts", "entities", "camera",
                    "input_actions"};
                for (const auto &[key, value] : recipe)
                {
                    (void) value;
                    if (std::find(kAllowedKeys.begin(), kAllowedKeys.end(), StringView(key)) == kAllowedKeys.end())
                    {
                        error = std::format("unknown recipe key '{}'", key);
                        return false;
                    }
                }

                HashMap<String, bool> ids;
                u64 terrain_bytes = 0u;
                auto add_asset = [&](const RecipeAssetSpec &spec) -> bool
                {
                    if (out._assets.size() >= kMaxRecipeAssets)
                    {
                        error = std::format("recipe exceeds {} assets", kMaxRecipeAssets);
                        return false;
                    }
                    if (ids.contains(spec._id))
                    {
                        error = std::format("duplicate asset id '{}'", spec._id);
                        return false;
                    }
                    if (spec._terrain_candidate)
                    {
                        const auto &data = spec._terrain_candidate->GetData();
                        const u64 bytes = data._heights.size() * sizeof(f32) + data._weights.size();
                        if (bytes > kTerrainMaxPayloadBytes || terrain_bytes > kTerrainMaxPayloadBytes - bytes)
                        {
                            error = "Terrain recipe candidates exceed the aggregate 128MiB budget; split asset creation into separate recipes";
                            conflicts.emplace_back(MakeConflict("budget_exceeded", spec._id, error));
                            return false;
                        }
                        terrain_bytes += bytes;
                    }
                    ids.emplace(spec._id, true);
                    out._assets.emplace_back(spec);
                    return true;
                };

                if (const auto refs_it = recipe.find("asset_refs"); refs_it != recipe.end())
                {
                    if (!refs_it->second.IsArray())
                    {
                        error = "asset_refs must be an array";
                        return false;
                    }
                    for (const AutomationValue &entry : refs_it->second.AsArray())
                    {
                        if (!entry.IsObject())
                        {
                            error = "each asset_refs entry must be an object";
                            return false;
                        }
                        const AutomationObject &object = entry.AsObject();
                        String id;
                        if (!ReadStringMember(object, "id", id, true, error) || !IsValidRecipeId(id))
                        {
                            error = error.empty() ? "asset_ref id must be a bounded identifier" : error;
                            return false;
                        }
                        if (ids.contains(id))
                        {
                            error = std::format("duplicate asset id '{}'", id);
                            return false;
                        }
                        String path;
                        String guid;
                        if (!ReadStringMember(object, "path", path, false, error) ||
                            !ReadStringMember(object, "guid", guid, false, error))
                            return false;
                        if (path.empty() == guid.empty())
                        {
                            error = std::format("asset_ref '{}' requires exactly one of path or guid", id);
                            return false;
                        }
                        ids.emplace(id, true);
                        out._asset_refs.emplace_back(id, path.empty() ? guid : path);
                    }
                }

                if (const auto assets_it = recipe.find("assets"); assets_it != recipe.end())
                {
                    if (!assets_it->second.IsArray())
                    {
                        error = "assets must be an array";
                        return false;
                    }
                    for (const AutomationValue &entry : assets_it->second.AsArray())
                    {
                        if (!entry.IsObject())
                        {
                            error = "each assets entry must be an object";
                            return false;
                        }
                        RecipeAssetSpec spec;
                        if (!ParseAssetSpec(entry.AsObject(), String{}, spec, conflicts, error))
                            return false;
                        if (!add_asset(spec))
                            return false;
                    }
                }

                if (const auto scripts_it = recipe.find("scripts"); scripts_it != recipe.end())
                {
                    if (!scripts_it->second.IsArray())
                    {
                        error = "scripts must be an array";
                        return false;
                    }
                    for (const AutomationValue &entry : scripts_it->second.AsArray())
                    {
                        if (!entry.IsObject())
                        {
                            error = "each scripts entry must be an object";
                            return false;
                        }
                        RecipeAssetSpec spec;
                        if (!ParseAssetSpec(entry.AsObject(), "script", spec, conflicts, error))
                            return false;
                        if (!add_asset(spec))
                            return false;
                    }
                }

                HashMap<String, bool> entity_ids;
                HashMap<String, bool> entity_names;
                auto add_entity = [&](const RecipeEntitySpec &spec) -> bool
                {
                    if (out._entities.size() >= kMaxRecipeEntities)
                    {
                        error = std::format("recipe exceeds {} entities", kMaxRecipeEntities);
                        return false;
                    }
                    if (entity_ids.contains(spec._id))
                    {
                        error = std::format("duplicate entity id '{}'", spec._id);
                        return false;
                    }
                    if (entity_names.contains(spec._name))
                    {
                        error = std::format("duplicate entity name '{}'", spec._name);
                        return false;
                    }
                    entity_ids.emplace(spec._id, true);
                    entity_names.emplace(spec._name, true);
                    out._entities.emplace_back(spec);
                    return true;
                };

                if (const auto entities_it = recipe.find("entities"); entities_it != recipe.end())
                {
                    if (!entities_it->second.IsArray())
                    {
                        error = "entities must be an array";
                        return false;
                    }
                    for (const AutomationValue &entry : entities_it->second.AsArray())
                    {
                        if (!entry.IsObject())
                        {
                            error = "each entities entry must be an object";
                            return false;
                        }
                        const AutomationObject &object = entry.AsObject();
                        static const std::array<StringView, 8> kEntityKeys = {
                            "id", "name", "position", "rotation", "scale", "components", "tag", "layer_mask"};
                        for (const auto &[key, value] : object)
                        {
                            (void) value;
                            if (std::find(kEntityKeys.begin(), kEntityKeys.end(), StringView(key)) == kEntityKeys.end())
                            {
                                error = std::format("entity has unknown key '{}'", key);
                                return false;
                            }
                        }
                        RecipeEntitySpec spec;
                        if (!ReadStringMember(object, "id", spec._id, true, error) || !IsValidRecipeId(spec._id))
                        {
                            error = error.empty() ? "entity id must be a bounded identifier" : error;
                            return false;
                        }
                        if (!ReadStringMember(object, "name", spec._name, false, error))
                            return false;
                        if (spec._name.empty())
                            spec._name = spec._id;
                        if (object.contains("tag"))
                        {
                            error = std::format("entity '{}' must not set tag; recipe ownership uses _tag", spec._id);
                            return false;
                        }
                        spec._identity_tag = std::format("recipe:{}:{}", out._id, spec._id);
                        if (!ReadVector3Member(object, "position", spec._position, spec._has_position, error) ||
                            !ReadQuaternionMember(object, "rotation", spec._rotation, spec._has_rotation, error) ||
                            !ReadVector3Member(object, "scale", spec._scale, spec._has_scale, error))
                            return false;
                        if (const auto components_it = object.find("components"); components_it != object.end())
                        {
                            if (!components_it->second.IsObject())
                            {
                                error = std::format("entity '{}' components must be an object", spec._id);
                                return false;
                            }
                            if (!ParseComponentProperties(components_it->second.AsObject(),
                                                          std::format("entity '{}'", spec._id), spec._components,
                                                          error))
                                return false;
                        }
                        if (!add_entity(spec))
                            return false;
                    }
                }

                if (const auto camera_it = recipe.find("camera"); camera_it != recipe.end())
                {
                    if (!camera_it->second.IsObject())
                    {
                        error = "camera must be an object";
                        return false;
                    }
                    const AutomationObject &object = camera_it->second.AsObject();
                    static const std::array<StringView, 10> kCameraKeys = {
                        "id", "name", "position", "rotation", "projection", "size", "near", "far", "fov", "components"};
                    for (const auto &[key, value] : object)
                    {
                        (void) value;
                        if (std::find(kCameraKeys.begin(), kCameraKeys.end(), StringView(key)) == kCameraKeys.end())
                        {
                            error = std::format("camera has unknown key '{}'", key);
                            return false;
                        }
                    }
                    RecipeEntitySpec spec;
                    spec._is_camera = true;
                    spec._identity_tag = "MainCamera";
                    if (!ReadStringMember(object, "id", spec._id, false, error))
                        return false;
                    if (spec._id.empty())
                        spec._id = "main_camera";
                    if (!IsValidRecipeId(spec._id))
                    {
                        error = "camera id must be a bounded identifier";
                        return false;
                    }
                    if (!ReadStringMember(object, "name", spec._name, false, error))
                        return false;
                    if (spec._name.empty())
                        spec._name = "Main Camera";
                    spec._position = Vector3f(0.0f, 0.0f, -10.0f);
                    spec._has_position = true;
                    if (!ReadVector3Member(object, "position", spec._position, spec._has_position, error) ||
                        !ReadQuaternionMember(object, "rotation", spec._rotation, spec._has_rotation, error))
                        return false;

                    AutomationObject camera_props;
                    camera_props.emplace("_camera._type", AutomationValue(0));
                    camera_props.emplace("_camera._size", AutomationValue(10.0f));
                    camera_props.emplace("_camera._near_clip", AutomationValue(0.1f));
                    camera_props.emplace("_camera._far_clip", AutomationValue(100.0f));
                    if (const auto projection_it = object.find("projection"); projection_it != object.end())
                    {
                        if (!projection_it->second.IsString() ||
                            (projection_it->second.AsString() != "orthographic" &&
                             projection_it->second.AsString() != "perspective"))
                        {
                            error = "camera projection must be orthographic or perspective";
                            return false;
                        }
                        camera_props["_camera._type"] = AutomationValue(
                            projection_it->second.AsString() == "perspective" ? 1 : 0);
                    }
                    for (const auto &[key, property] :
                         {std::pair{"size", "_camera._size"}, std::pair{"near", "_camera._near_clip"},
                          std::pair{"far", "_camera._far_clip"}, std::pair{"fov", "_camera._fov_h"}})
                    {
                        const auto it = object.find(key);
                        if (it == object.end())
                            continue;
                        if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()) || it->second.AsFloat() <= 0.0)
                        {
                            error = std::format("camera {} must be positive", key);
                            return false;
                        }
                        camera_props[property] = it->second;
                    }
                    if (const auto components_it = object.find("components"); components_it != object.end())
                    {
                        if (!components_it->second.IsObject())
                        {
                            error = "camera components must be an object";
                            return false;
                        }
                        Vector<std::pair<String, AutomationObject>> extra;
                        if (!ParseComponentProperties(components_it->second.AsObject(), "camera", extra, error))
                            return false;
                        for (const auto &entry : extra)
                        {
                            if (entry.first == "Ailu.ECS.CCamera")
                            {
                                error = "camera components must not declare CCamera; use projection/size/near/far/fov";
                                return false;
                            }
                        }
                        for (auto &entry : extra)
                            spec._components.emplace_back(std::move(entry));
                    }
                    spec._components.emplace_back("Ailu.ECS.CCamera", std::move(camera_props));
                    if (!add_entity(spec))
                        return false;
                }

                if (const auto actions_it = recipe.find("input_actions"); actions_it != recipe.end())
                {
                    if (!actions_it->second.IsArray())
                    {
                        error = "input_actions must be an array";
                        return false;
                    }
                    HashMap<String, bool> action_names;
                    for (const AutomationValue &entry : actions_it->second.AsArray())
                    {
                        if (!entry.IsObject())
                        {
                            error = "each input_actions entry must be an object";
                            return false;
                        }
                        String name;
                        String type = "button";
                        if (!ReadStringMember(entry.AsObject(), "name", name, true, error) ||
                            !ReadStringMember(entry.AsObject(), "type", type, false, error))
                            return false;
                        if (name.empty())
                        {
                            error = "input action name must not be empty";
                            return false;
                        }
                        if (!action_names.emplace(name, true).second)
                        {
                            error = std::format("duplicate input action '{}'", name);
                            return false;
                        }
                        if (type != "button" && type != "axis1d" && type != "axis2d" && type != "axis3d")
                        {
                            error = std::format("input action '{}' has unsupported type '{}'", name, type);
                            return false;
                        }
                        out._input_actions.emplace_back(name, type);
                    }
                }
                return true;
            }

            ECS::Entity FindEntityByTag(Scene &scene, StringView tag, u32 *match_count = nullptr)
            {
                ECS::Entity found = ECS::kInvalidEntity;
                u32 matches = 0u;
                u32 index = 0u;
                for (const auto &tag_component : scene.GetRegister().View<ECS::TagComponent>())
                {
                    const ECS::Entity entity = scene.GetRegister().GetEntity<ECS::TagComponent>(index++);
                    if (scene.IsSceneRoot(entity) || tag_component._tag != tag)
                        continue;
                    if (matches == 0u)
                        found = entity;
                    ++matches;
                }
                if (match_count != nullptr)
                    *match_count = matches;
                return found;
            }

            ECS::Entity FindEntityByName(Scene &scene, StringView name)
            {
                u32 index = 0u;
                for (const auto &tag_component : scene.GetRegister().View<ECS::TagComponent>())
                {
                    const ECS::Entity entity = scene.GetRegister().GetEntity<ECS::TagComponent>(index++);
                    if (!scene.IsSceneRoot(entity) && tag_component._name == name)
                        return entity;
                }
                return ECS::kInvalidEntity;
            }

            bool EntityHasComponent(Scene &scene, ECS::Entity entity, StringView stable_type)
            {
                for (const ECS::ComponentTypeId type_id : scene.GetRegister().GetEntityComponentTypes(entity))
                {
                    if (ComponentStableTypeName(type_id) == stable_type)
                        return true;
                }
                return false;
            }

            bool ResolveTextureReference(const RecipeAssetSpec &spec, const HashMap<String, String> &asset_guids,
                                         String &out_guid, String &error)
            {
                out_guid.clear();
                if (!spec._texture_guid.empty())
                {
                    const Guid guid(spec._texture_guid);
                    if (guid.IsEmpty() || !guid.IsValid() || AssetSystem::Get().LoadSnapshot<Texture2D>(guid) == nullptr)
                    {
                        error = std::format("texture guid '{}' could not be loaded", spec._texture_guid);
                        return false;
                    }
                    out_guid = guid.ToString();
                    return true;
                }
                String reference = spec._texture_ref;
                if (reference.empty())
                    reference = spec._texture_path;
                if (reference.empty())
                {
                    error = "sprite requires a texture reference";
                    return false;
                }
                if (reference.size() > 1u && reference[0] == '$')
                {
                    const auto it = asset_guids.find(reference.substr(1u));
                    if (it == asset_guids.end())
                    {
                        error = std::format("texture reference '{}' is not declared in asset_refs", reference);
                        return false;
                    }
                    const Guid guid(it->second);
                    if (!guid.IsValid() || AssetSystem::Get().LoadSnapshot<Texture2D>(guid) == nullptr)
                    {
                        error = std::format("texture reference '{}' is not a Texture2D asset", reference);
                        return false;
                    }
                    out_guid = it->second;
                    return true;
                }
                Ref<Texture2D> texture = AssetSystem::Get().LoadSnapshot<Texture2D>(reference);
                if (texture == nullptr)
                {
                    error = std::format("texture '{}' could not be loaded", reference);
                    return false;
                }
                out_guid = AssetSystem::Get().GetAssetGuid(texture.get()).ToString();
                return true;
            }

            bool PlanRecipe(Scene &scene, const ParsedRecipe &recipe, RecipePlan &out)
            {
                out._recipe = recipe;
                out._valid = true;

                for (const auto &[id, reference] : recipe._asset_refs)
                {
                    std::optional<AssetRecord> asset;
                    if (LooksLikeGuid(reference))
                        asset = AssetSystem::Get().Database().Find(Guid(reference));
                    else
                        asset = AssetSystem::Get().Database().Find(reference);
                    if (!asset)
                    {
                        out._conflicts.emplace_back(MakeConflict(AutomationErrors::kAssetReferenceMissing, id,
                                                                 std::format("asset_ref '{}' could not be resolved", reference)));
                        out._valid = false;
                        continue;
                    }
                    out._asset_guids.emplace(id, asset->_guid.ToString());
                }

                for (const RecipeAssetSpec &spec : recipe._assets)
                {
                    RecipeAssetResolution resolution;
                    resolution._spec = spec;
                    auto existing = AssetSystem::Get().Database().Find(spec._asset_path);
                    if (existing.has_value() && !AssetSystem::Get().GetHandle<Object>(existing->_guid).ResolveMutableSnapshot() && existing->_type != nullptr)
                    {
                        // An asset-database record alone carries no runtime object, so As<T>() below would
                        // report a bogus type conflict for an existing project asset. Materialize it first.
                        (void) AssetSystem::Get().Load(spec._asset_path, nullptr, existing->_type);
                        existing = AssetSystem::Get().Database().Find(spec._asset_path);
                    }
                    if (existing.has_value())
                    {
                        resolution._exists = true;
                        const String type_name = AssetTypeName(existing);
                        const bool type_matches =
                            (spec._kind == "script" && AssetSystem::Get().GetHandle<ScriptAsset>(existing->_guid).ResolveMutableSnapshot().get() != nullptr) ||
                            (spec._kind == "sprite" && AssetSystem::Get().GetHandle<Render::Sprite>(existing->_guid).ResolveMutableSnapshot().get() != nullptr) ||
                            (spec._kind == "material" && AssetSystem::Get().GetHandle<Render::Material>(existing->_guid).ResolveMutableSnapshot().get() != nullptr) ||
                            (spec._kind == "terrain" && AssetSystem::Get().GetHandle<TerrainAsset>(existing->_guid).ResolveMutableSnapshot().get() != nullptr);
                        if (!type_matches)
                        {
                            out._conflicts.emplace_back(MakeConflict(
                                AutomationErrors::kAssetConflict, spec._id,
                                std::format("asset '{}' already exists with type '{}'", spec._asset_path, type_name)));
                            resolution._action = "conflict";
                        }
                        else if (spec._kind == "terrain")
                        {
                            const auto current = AssetSystem::Get().GetHandle<TerrainAsset>(existing->_guid).ResolveMutableSnapshot();
                            const u64 requested_hash = TerrainContentHash(spec._terrain_candidate->GetData());
                            resolution._content_hash = std::format("{:016x}", TerrainContentHash(current->GetData()));
                            if (TerrainContentHash(current->GetData()) == requested_hash)
                                resolution._action = "reused";
                            else
                            {
                                out._conflicts.emplace_back(MakeConflict("terrain_content_conflict", spec._id,
                                    "Existing terrain differs from requested creation content; use explicit terrain.preview/apply with expected_revision"));
                                resolution._action = "conflict";
                            }
                        }
                        else if (spec._kind == "script")
                        {
                            const auto script = AssetSystem::Get().GetHandle<ScriptAsset>(existing->_guid).ResolveMutableSnapshot();
                            String current_source;
                            const Path source_path = PathUtils::IsSystemPath(script->SourceFile())
                                                         ? Path(script->SourceFile())
                                                         : ProjectSysPath(script->SourceFile());
                            if (!ReadTextFile(source_path, current_source))
                            {
                                out._conflicts.emplace_back(MakeConflict(
                                    AutomationErrors::kAssetReferenceMissing, spec._id,
                                    std::format("script source '{}' could not be read", PathUtils::ToUtf8(source_path))));
                                resolution._action = "conflict";
                            }
                            else
                            {
                                resolution._content_hash = HashHex(current_source);
                                if (current_source == spec._source)
                                    resolution._action = "reused";
                                else
                                {
                                    out._conflicts.emplace_back(MakeConflict(
                                        "script_content_conflict", spec._id,
                                        std::format("script '{}' differs from the recipe source; use asset.write_script for destructive replacement",
                                                    spec._asset_path)));
                                    resolution._action = "conflict";
                                }
                            }
                        }
                        else
                        {
                            resolution._action = "reused";
                        }
                        resolution._guid = existing->_guid.ToString();
                    }
                    else
                    {
                        resolution._action = "create";
                        if (spec._kind == "terrain")
                            resolution._content_hash = std::format("{:016x}", TerrainContentHash(spec._terrain_candidate->GetData()));
                        if (spec._kind == "sprite")
                        {
                            String texture_error;
                            if (!ResolveTextureReference(spec, out._asset_guids, resolution._guid, texture_error))
                            {
                                out._conflicts.emplace_back(
                                    MakeConflict(AutomationErrors::kAssetReferenceMissing, spec._id, texture_error));
                                resolution._action = "conflict";
                            }
                            resolution._guid.clear();
                        }
                    }
                    if (resolution._action == "conflict")
                        out._valid = false;
                    if (!resolution._guid.empty())
                        out._asset_guids.emplace(spec._id, resolution._guid);
                    out._assets.emplace_back(std::move(resolution));
                }

                HashMap<String, ECS::Entity> entity_by_tag;
                HashMap<String, ECS::Entity> entity_by_name;
                u32 tag_index = 0u;
                for (const auto &tag_component : scene.GetRegister().View<ECS::TagComponent>())
                {
                    const ECS::Entity entity = scene.GetRegister().GetEntity<ECS::TagComponent>(tag_index++);
                    if (scene.IsSceneRoot(entity))
                        continue;
                    entity_by_tag.emplace(tag_component._tag, entity);
                    entity_by_name.emplace(tag_component._name, entity);
                }

                for (const RecipeEntitySpec &spec : recipe._entities)
                {
                    RecipeEntityResolution resolution;
                    resolution._spec = spec;
                    ECS::Entity existing = ECS::kInvalidEntity;
                    if (spec._is_camera)
                    {
                        u32 camera_count = 0u;
                        existing = FindEntityByTag(scene, "MainCamera", &camera_count);
                        if (camera_count > 1u)
                        {
                            out._conflicts.emplace_back(MakeConflict(
                                "entity_tag_ambiguous", spec._id,
                                "multiple entities are tagged MainCamera; cannot choose the recipe camera"));
                            resolution._action = "conflict";
                        }
                    }
                    else
                    {
                        const auto it = entity_by_tag.find(spec._identity_tag);
                        if (it != entity_by_tag.end())
                            existing = it->second;
                    }
                    if (resolution._action == "conflict")
                    {
                        out._valid = false;
                        out._entities.emplace_back(std::move(resolution));
                        continue;
                    }
                    if (existing != ECS::kInvalidEntity)
                    {
                        resolution._exists = true;
                        resolution._guid = scene.GetEntityGuid(existing);
                        resolution._action = "updated";
                    }
                    else
                    {
                        const auto name_it = entity_by_name.find(spec._name);
                        if (name_it != entity_by_name.end())
                        {
                            out._conflicts.emplace_back(MakeConflict(
                                "entity_name_conflict", spec._id,
                                std::format("entity name '{}' is already used by {}; recipe will not take it over", spec._name,
                                            scene.GetEntityGuid(name_it->second).ToString())));
                            out._valid = false;
                            resolution._action = "conflict";
                            out._entities.emplace_back(std::move(resolution));
                            continue;
                        }
                        resolution._action = "create";
                    }

                    for (const auto &[component_type, properties] : spec._components)
                    {
                        (void) properties;
                        if (existing != ECS::kInvalidEntity && EntityHasComponent(scene, existing, component_type))
                            continue;
                        resolution._components_to_add.emplace_back(component_type);
                    }
                    out._entities.emplace_back(std::move(resolution));
                }

                // Resolve declared asset references and reject dangling/mistyped
                // references during preview, before any file or scene mutation.
                HashMap<String, String> preview_guids = out._asset_guids;
                for (const RecipeAssetResolution &resolution : out._assets)
                    preview_guids.emplace(resolution._spec._id, resolution._guid);
                for (const RecipeEntitySpec &spec : recipe._entities)
                {
                    for (const auto &[component_type, properties] : spec._components)
                    {
                        for (const auto &[path, value] : properties)
                        {
                            AutomationValue resolved;
                            String resolve_error;
                            const String target = std::format("{}.{}.{}", spec._id, component_type, path);
                            if (!ResolveRecipeValue(value, preview_guids, resolved, resolve_error))
                            {
                                out._conflicts.emplace_back(
                                    MakeConflict(AutomationErrors::kAssetReferenceMissing, target, resolve_error));
                                out._valid = false;
                                continue;
                            }
                            if (!IsAssetGuidProperty(component_type, path))
                                continue;
                            if (!resolved.IsString())
                            {
                                out._conflicts.emplace_back(MakeConflict(
                                    AutomationErrors::kRecipeInvalid, target,
                                    "asset reference property must be a guid string or $id"));
                                out._valid = false;
                                continue;
                            }
                            const Guid guid(resolved.AsString());
                            if (guid.IsEmpty())
                                continue;
                            String reference_error;
                            if (!ValidateAssetGuidReference(component_type, path, guid, reference_error))
                            {
                                out._conflicts.emplace_back(
                                    MakeConflict(AutomationErrors::kAssetReferenceMissing, target, reference_error));
                                out._valid = false;
                            }
                        }
                    }
                }
                return true;
            }

            u32 CountPlannedOperations(const RecipePlan &plan)
            {
                u32 count = 0u;
                for (const RecipeEntityResolution &entity : plan._entities)
                {
                    if (!entity._exists)
                        ++count;
                    count += 2u; // Tag _name and _tag
                    if (entity._spec._has_position) ++count;
                    if (entity._spec._has_rotation) ++count;
                    if (entity._spec._has_scale) ++count;
                    count += static_cast<u32>(entity._components_to_add.size());
                    for (const auto &[component_type, properties] : entity._spec._components)
                    {
                        (void) component_type;
                        count += static_cast<u32>(properties.size());
                    }
                }
                return count;
            }

            struct RecipeAssetRollback
            {
                struct CreatedAsset
                {
                    Guid _guid = Guid::EmptyGuid();
                    Vector<Path> _files;
                };
                Vector<CreatedAsset> _created_assets;
                Vector<std::pair<Path, String>> _updated_scripts;
            };

            void RollbackRecipeAssets(RecipeAssetRollback &rollback_token, Vector<AutomationObject> &rollback_failures)
            {
                const bool had_created_assets = !rollback_token._created_assets.empty();
                for (RecipeAssetRollback::CreatedAsset &record : rollback_token._created_assets)
                {
                    if (!record._guid.IsEmpty())
                        AssetSystem::Get().Unregister(record._guid);
                    for (const Path &path : record._files)
                    {
                        std::error_code ec;
                        std::filesystem::remove(path, ec);
                        if (ec)
                            rollback_failures.emplace_back(
                                MakeConflict("rollback_failed", PathUtils::ToUtf8(path), ec.message()));
                    }
                }
                rollback_token._created_assets.clear();
                for (const auto &[path, content] : rollback_token._updated_scripts)
                {
                    if (!WriteTextAtomically(path, content))
                    {
                        rollback_failures.emplace_back(
                            MakeConflict("rollback_failed", PathUtils::ToUtf8(path),
                                         "failed to restore previous script content"));
                    }
                }
                rollback_token._updated_scripts.clear();
                if (had_created_assets && !AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject))
                    rollback_failures.emplace_back(MakeConflict("rollback_failed", "project://", "failed to persist the rolled-back asset index"));
            }

            bool ExecuteRecipeAssets(EditorAutomationContext &context, RecipePlan &plan, String &error, RecipeAssetRollback &rollback_token,
                                     Vector<AutomationObject> &rollback_failures)
            {
                auto &created = rollback_token._created_assets;
                auto &updated_scripts = rollback_token._updated_scripts;

                const auto rollback = [&]()
                {
                    RollbackRecipeAssets(rollback_token, rollback_failures);
                };

                for (RecipeAssetResolution &resolution : plan._assets)
                {
                    RecipeAssetSpec &spec = resolution._spec;
                    if (resolution._action == "reused")
                        continue;
                    if (resolution._action == "update")
                    {
                        const Path source_path = ProjectSysPath(spec._source_path);
                        String previous;
                        if (!ReadTextFile(source_path, previous))
                        {
                            error = std::format("failed to read previous script source '{}'", spec._source_path);
                            rollback();
                            return false;
                        }
                        updated_scripts.emplace_back(source_path, std::move(previous));
                        if (!WriteTextAtomically(source_path, spec._source))
                        {
                            error = std::format("failed to write script source '{}'", spec._source_path);
                            rollback();
                            return false;
                        }
                        ScriptSystem::Get().OnScriptFileChanged(source_path);
                        resolution._content_hash = HashHex(spec._source);
                        continue;
                    }

                    if (spec._kind == "script")
                    {
                        String normalized_uri;
                        Path document_path;
                        if (!AssetSystem::Get().Authoring().ResolveWritablePath(spec._asset_path, normalized_uri, document_path, error))
                        {
                            rollback();
                            return false;
                        }
                        const Path source_path = ProjectSysPath(spec._source_path);
                        const Path asset_path = ProjectSysPath(spec._asset_path);
                        if (!WriteTextAtomically(source_path, spec._source))
                        {
                            error = std::format("failed to write script source '{}'", spec._source_path);
                            rollback();
                            return false;
                        }
                        auto script_asset = MakeRef<ScriptAsset>(PathUtils::ToUtf8(source_path));
                        script_asset->Name(UriStem(spec._asset_path));
                        auto asset = CreateAndSaveAsset(spec._asset_path, script_asset);
                        if (!asset)
                        {
                            std::error_code ignored;
                            std::filesystem::remove(source_path, ignored);
                            error = std::format("failed to create script asset '{}'", spec._asset_path);
                            rollback();
                            return false;
                        }
                        resolution._guid = asset->_guid.ToString();
                        resolution._content_hash = HashHex(spec._source);
                        created.emplace_back(RecipeAssetRollback::CreatedAsset{asset->_guid, {source_path, asset_path}});
                    }
                    else if (spec._kind == "sprite")
                    {
                        String texture_guid;
                        if (!ResolveTextureReference(spec, plan._asset_guids, texture_guid, error))
                        {
                            rollback();
                            return false;
                        }
                        const Guid guid(texture_guid);
                        Ref<Texture2D> texture = AssetSystem::Get().LoadSnapshot<Texture2D>(guid);
                        if (texture == nullptr)
                        {
                            error = std::format("texture '{}' could not be loaded", texture_guid);
                            rollback();
                            return false;
                        }
                        auto sprite = MakeRef<Render::Sprite>(UriStem(spec._asset_path));
                        sprite->SetTexture(guid, texture);
                        sprite->_pivot = spec._pivot;
                        sprite->_uv_rect = spec._uv_rect;
                        sprite->_size = spec._size;
                        if (!EnsureParentDirectory(ProjectSysPath(spec._asset_path)))
                        {
                            error = std::format("failed to create directory for '{}'", spec._asset_path);
                            rollback();
                            return false;
                        }
                        auto asset = CreateAndSaveAsset(spec._asset_path, sprite);
                        if (!asset)
                        {
                            error = std::format("failed to create sprite asset '{}'", spec._asset_path);
                            rollback();
                            return false;
                        }
                        resolution._guid = asset->_guid.ToString();
                        created.emplace_back(RecipeAssetRollback::CreatedAsset{asset->_guid, {ProjectSysPath(spec._asset_path)}});
                    }
                    else if (spec._kind == "terrain")
                    {
                        Vector<u8> payload;
                        if (!SerializeTerrainPayload(spec._terrain_candidate->GetData(), payload, &error))
                        {
                            rollback();
                            return false;
                        }
                        const Path payload_path = ProjectSysPath(spec._asset_path + std::format(".{:016x}.alterrain", TerrainPayloadHash(payload)));
                        std::error_code file_error;
                        const bool payload_existed = std::filesystem::exists(payload_path, file_error);
                        if (file_error)
                        {
                            error = "Could not inspect terrain sidecar before recipe asset creation";
                            rollback();
                            return false;
                        }
                        const auto result = AutomationTerrainService::Create(context, spec._terrain_arguments);
                        if (!result._success)
                        {
                            error = std::format("terrain asset '{}': {}", spec._id, result._error._message);
                            rollback();
                            return false;
                        }
                        resolution._guid = ReadStringMember(result._data.AsObject(), "asset_guid");
                        Vector<Path> created_files{ProjectSysPath(spec._asset_path)};
                        if (!payload_existed)
                            created_files.push_back(payload_path);
                        created.emplace_back(RecipeAssetRollback::CreatedAsset{Guid(resolution._guid), std::move(created_files)});
                        resolution._action = "created";
                        if (ReadStringMember(result._data.AsObject(), "content_hash") != resolution._content_hash)
                        {
                            error = "Terrain creation content changed after planning; recipe was rolled back";
                            rollback();
                            return false;
                        }
                    }
                    else if (spec._kind == "material")
                    {
                        Ref<Render::Material> material;
                        if (!spec._shader_path.empty())
                        {
                            Ref<Render::Shader> shader = AssetSystem::Get().LoadSnapshot<Render::Shader>(spec._shader_path);
                            if (shader == nullptr)
                            {
                                error = std::format("shader '{}' could not be loaded", spec._shader_path);
                                rollback();
                                return false;
                            }
                            material = MakeRef<Render::Material>(shader.get(), UriStem(spec._asset_path));
                        }
                        else
                        {
                            material = Render::Material::CreateStandard(UriStem(spec._asset_path));
                        }
                        if (!EnsureParentDirectory(ProjectSysPath(spec._asset_path)))
                        {
                            error = std::format("failed to create directory for '{}'", spec._asset_path);
                            rollback();
                            return false;
                        }
                        auto asset = CreateAndSaveAsset(spec._asset_path, material);
                        if (!asset)
                        {
                            error = std::format("failed to create material asset '{}'", spec._asset_path);
                            rollback();
                            return false;
                        }
                        resolution._guid = asset->_guid.ToString();
                        created.emplace_back(RecipeAssetRollback::CreatedAsset{asset->_guid, {ProjectSysPath(spec._asset_path)}});
                    }
                    if (!resolution._guid.empty())
                        plan._asset_guids[spec._id] = resolution._guid;
                }
                return true;
            }

            bool BuildRecipeTransaction(RecipePlan &plan, AutomationTransaction &transaction, String &error)
            {
                HashMap<String, String> asset_guids = plan._asset_guids;
                for (const RecipeAssetResolution &resolution : plan._assets)
                    if (!resolution._guid.empty())
                        asset_guids[resolution._spec._id] = resolution._guid;

                for (const RecipeEntityResolution &resolution : plan._entities)
                {
                    const RecipeEntitySpec &spec = resolution._spec;
                    const String entity_ref = resolution._exists
                                                  ? resolution._guid.ToString()
                                                  : std::format("$recipe_entity_{}", spec._id);
                    if (!resolution._exists)
                    {
                        AutomationTransactionOperation create;
                        create._operation = "scene.create_entity";
                        create._temporary_id = std::format("recipe_entity_{}", spec._id);
                        create._arguments.emplace("name", AutomationValue(spec._name));
                        transaction._operations.emplace_back(std::move(create));
                    }

                    const auto add_property = [&](StringView component_type, StringView property_path,
                                                  AutomationValue value)
                    {
                        AutomationObject target;
                        target.emplace("entity_guid", AutomationValue(entity_ref));
                        target.emplace("component_type", AutomationValue(String(component_type)));
                        AutomationTransactionOperation operation;
                        operation._operation = "scene.set_property";
                        operation._arguments.emplace("target", AutomationValue(std::move(target)));
                        operation._arguments.emplace("property_path", AutomationValue(String(property_path)));
                        operation._arguments.emplace("value", std::move(value));
                        transaction._operations.emplace_back(std::move(operation));
                    };

                    add_property("Ailu.ECS.TagComponent", "_name", AutomationValue(spec._name));
                    add_property("Ailu.ECS.TagComponent", "_tag", AutomationValue(spec._identity_tag));
                    if (spec._has_position)
                        add_property("Ailu.ECS.TransformComponent", "_local_transform._position",
                                     ToAutomationValue(spec._position));
                    if (spec._has_rotation)
                        add_property("Ailu.ECS.TransformComponent", "_local_transform._rotation",
                                     ToAutomationValue(spec._rotation));
                    if (spec._has_scale)
                        add_property("Ailu.ECS.TransformComponent", "_local_transform._scale",
                                     ToAutomationValue(spec._scale));

                    for (const String &component_type : resolution._components_to_add)
                    {
                        AutomationObject arguments;
                        arguments.emplace("entity_guid", AutomationValue(entity_ref));
                        arguments.emplace("component_type", AutomationValue(component_type));
                        AutomationTransactionOperation operation;
                        operation._operation = "scene.add_component";
                        operation._arguments = std::move(arguments);
                        transaction._operations.emplace_back(std::move(operation));
                    }

                    for (const auto &[component_type, properties] : spec._components)
                    {
                        Vector<String> property_paths;
                        property_paths.reserve(properties.size());
                        for (const auto &[path, value] : properties)
                        {
                            (void) value;
                            property_paths.emplace_back(path);
                        }
                        std::sort(property_paths.begin(), property_paths.end());
                        for (const String &path : property_paths)
                        {
                            AutomationValue resolved;
                            if (!ResolveRecipeValue(properties.at(path), asset_guids, resolved, error))
                                return false;
                            if (IsAssetGuidProperty(component_type, path))
                            {
                                const Guid guid(resolved.AsString());
                                String reference_error;
                                if (!ValidateAssetGuidReference(component_type, path, guid, reference_error))
                                {
                                    error = std::format("{}.{}: {}", component_type, path, reference_error);
                                    return false;
                                }
                            }
                            add_property(component_type, path, std::move(resolved));
                        }
                    }
                }
                return true;
            }

            AutomationObject BuildAssetResultValue(const RecipeAssetResolution &resolution)
            {
                AutomationObject entry;
                entry.emplace("id", AutomationValue(resolution._spec._id));
                entry.emplace("kind", AutomationValue(resolution._spec._kind));
                entry.emplace("asset_path", AutomationValue(resolution._spec._asset_path));
                entry.emplace("asset_guid", AutomationValue(resolution._guid));
                entry.emplace("action", AutomationValue(resolution._action));
                entry.emplace("exists", AutomationValue(resolution._exists));
                if (!resolution._content_hash.empty())
                    entry.emplace("content_hash", AutomationValue(resolution._content_hash));
                return entry;
            }

            AutomationObject BuildEntityResultValue(const RecipeEntityResolution &resolution)
            {
                AutomationObject entry;
                entry.emplace("id", AutomationValue(resolution._spec._id));
                entry.emplace("name", AutomationValue(resolution._spec._name));
                entry.emplace("entity_guid", AutomationValue(resolution._guid.ToString()));
                entry.emplace("action", AutomationValue(resolution._action));
                entry.emplace("is_camera", AutomationValue(resolution._spec._is_camera));
                AutomationArray added;
                for (const String &component_type : resolution._components_to_add)
                    added.emplace_back(AutomationValue(component_type));
                entry.emplace("components_added", AutomationValue(std::move(added)));
                u32 property_count = 0u;
                for (const auto &[component_type, properties] : resolution._spec._components)
                {
                    (void) component_type;
                    property_count += static_cast<u32>(properties.size());
                }
                entry.emplace("properties_set", AutomationValue(property_count));
                return entry;
            }

            AutomationResult BuildRecipeFailure(const RecipePlan &plan, String message)
            {
                AutomationResult result = AutomationResult::Fail(AutomationErrors::kRecipeConflict, std::move(message));
                result._error._details.emplace("conflicts", ToValueArray(plan._conflicts));
                return result;
            }

            void AttachRecipeFailureStages(AutomationResult &result, const RecipePlan &plan, StringView failed_stage,
                                           const Vector<AutomationObject> &rollback_failures)
            {
                AutomationArray assets;
                for (const auto &resolution : plan._assets)
                {
                    auto asset = BuildAssetResultValue(resolution);
                    const bool created = !resolution._exists && !resolution._guid.empty();
                    asset.emplace("creation", AutomationValue(created ? "created" : resolution._exists ? "reused" : "not_started"));
                    if (created)
                    {
                        const bool registered = AssetSystem::Get().Database().Find(Guid(resolution._guid)).has_value();
                        asset.emplace("rollback", AutomationValue(registered ? "incomplete" : rollback_failures.empty() ? "completed" : "check_failures"));
                    }
                    assets.emplace_back(AutomationValue(std::move(asset)));
                }
                result._error._details.emplace("failed_stage", AutomationValue(String(failed_stage)));
                result._error._details.emplace("assets", AutomationValue(std::move(assets)));
                result._error._details.emplace("terrain_edit", AutomationValue("not_requested; use explicit terrain.preview/apply with expected_revision"));
                result._error._details.emplace("rollback_failures", ToValueArray(rollback_failures));
            }

            AutomationResult RunRecipe(EditorAutomationContext &context, const AutomationObject &arguments, bool force_preview)
            {
                Scene *scene = SceneMgr::Get().ActiveScene();
                if (scene == nullptr)
                    return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");

                AutomationTransaction scene_guard;
                String guard_error;
                if (!ParseSceneGuard(arguments, scene_guard, guard_error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(guard_error));
                const auto guard = CheckSceneGuard(scene_guard, scene);
                if (!guard._success)
                    return CommandResultToAutomation(guard);

                AutomationValue recipe_value = AutomationValue{};
                if (const auto recipe_it = arguments.find("recipe"); recipe_it != arguments.end())
                {
                    if (!recipe_it->second.IsObject())
                        return AutomationResult::Fail(AutomationErrors::kRecipeInvalid, "recipe must be an object");
                    recipe_value = recipe_it->second;
                }
                else if (const auto path_it = arguments.find("recipe_path"); path_it != arguments.end())
                {
                    if (!path_it->second.IsString())
                        return AutomationResult::Fail(AutomationErrors::kRecipeInvalid,
                                                      "recipe_path must be a string");
                    String uri;
                    String error;
                    if (!NormalizeProjectUri(path_it->second.AsString(), uri, error))
                        return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                    String text;
                    if (!ReadTextFile(ProjectSysPath(uri), text))
                        return AutomationResult::Fail(AutomationErrors::kAssetNotFound,
                                                      std::format("recipe file '{}' could not be read", uri));
                    if (!AutomationJson::Read(text, recipe_value) || !recipe_value.IsObject())
                        return AutomationResult::Fail(AutomationErrors::kRecipeInvalid,
                                                      "recipe file is not a JSON object");
                }
                else
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "recipe or recipe_path is required");
                }

                bool dry_run = force_preview;
                if (const auto dry_run_it = arguments.find("dry_run"); dry_run_it != arguments.end())
                {
                    if (!dry_run_it->second.IsBool())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "dry_run must be a boolean");
                    dry_run = dry_run || dry_run_it->second.AsBool();
                }
                if (const auto overwrite_it = arguments.find("overwrite_scripts"); overwrite_it != arguments.end())
                {
                    if (!overwrite_it->second.IsBool())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "overwrite_scripts must be a boolean");
                    if (overwrite_it->second.AsBool())
                        return AutomationResult::Fail(
                            AutomationErrors::kInvalidArgument,
                            "recipes never replace existing script sources; use asset.write_script for destructive updates");
                }
                ParsedRecipe recipe;
                Vector<AutomationObject> parse_conflicts;
                String error;
                if (!ParseRecipe(recipe_value.AsObject(), recipe, parse_conflicts, error))
                {
                    AutomationResult result = AutomationResult::Fail(AutomationErrors::kRecipeInvalid, std::move(error));
                    if (!parse_conflicts.empty())
                        result._error._details.emplace("conflicts", ToValueArray(parse_conflicts));
                    return result;
                }

                const u64 scene_revision_before = scene->EditRevision();
                RecipePlan plan;
                if (!PlanRecipe(*scene, recipe, plan))
                    return AutomationResult::Fail(AutomationErrors::kInternalError, "failed to plan recipe");
                plan._operations_planned = CountPlannedOperations(plan);

                const auto build_result = [&]() -> AutomationResult
                {
                    AutomationObject result;
                    result.emplace("recipe_id", AutomationValue(recipe._id));
                    result.emplace("version", AutomationValue(recipe._version));
                    result.emplace("dry_run", AutomationValue(dry_run));
                    result.emplace("valid", AutomationValue(plan._valid));
                    result.emplace("scene_guid", AutomationValue(scene->AssetGuid().ToString()));
                    result.emplace("scene_revision_before", AutomationValue(scene_revision_before));
                    result.emplace("scene_revision_after", AutomationValue(scene->EditRevision()));
                    result.emplace("operations_planned", AutomationValue(plan._operations_planned));
                    AutomationArray assets;
                    for (const RecipeAssetResolution &resolution : plan._assets)
                        assets.emplace_back(AutomationValue(BuildAssetResultValue(resolution)));
                    result.emplace("assets", AutomationValue(std::move(assets)));
                    AutomationArray entities;
                    for (const RecipeEntityResolution &resolution : plan._entities)
                        entities.emplace_back(AutomationValue(BuildEntityResultValue(resolution)));
                    result.emplace("entities", AutomationValue(std::move(entities)));
                    AutomationArray refs;
                    for (const auto &[id, reference] : recipe._asset_refs)
                    {
                        const auto it = plan._asset_guids.find(id);
                        refs.emplace_back(AutomationValue(AutomationObject{
                            {"id", AutomationValue(id)},
                            {"reference", AutomationValue(reference)},
                            {"asset_guid", AutomationValue(it != plan._asset_guids.end() ? it->second : String{})}}));
                    }
                    result.emplace("asset_refs", AutomationValue(std::move(refs)));
                    AutomationArray input_actions;
                    for (const auto &[name, type] : recipe._input_actions)
                    {
                        input_actions.emplace_back(AutomationValue(
                            AutomationObject{{"name", AutomationValue(name)}, {"type", AutomationValue(type)}}));
                    }
                    result.emplace("input_actions", AutomationValue(std::move(input_actions)));
                    result.emplace("conflicts", ToValueArray(plan._conflicts));
                    result.emplace("warnings", ToValueArray(plan._warnings));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                };

                if (!plan._valid)
                {
                    if (dry_run)
                        return build_result();
                    return BuildRecipeFailure(plan, "recipe has unresolved conflicts");
                }
                if (dry_run)
                    return build_result();

                Vector<AutomationObject> rollback_failures;
                RecipeAssetRollback rollback_token;
                if (!ExecuteRecipeAssets(context, plan, error, rollback_token, rollback_failures))
                {
                    AutomationResult result = AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                                     std::move(error));
                    AttachRecipeFailureStages(result, plan, "asset_creation", rollback_failures);
                    return result;
                }

                AutomationTransaction transaction = std::move(scene_guard);
                if (!BuildRecipeTransaction(plan, transaction, error))
                {
                    RollbackRecipeAssets(rollback_token, rollback_failures);
                    AutomationResult result = AutomationResult::Fail(AutomationErrors::kRecipeConflict,
                                                                     std::move(error));
                    AttachRecipeFailureStages(result, plan, "entity_transaction_plan", rollback_failures);
                    return result;
                }
                const EditorCommandResult command_result = EditorCommandManager::Get().ExecuteCommand(
                    MakeScope<TransactionCommand>(std::move(transaction), BuildDefaultTransactionBuilders()));
                if (!command_result._success)
                {
                    RollbackRecipeAssets(rollback_token, rollback_failures);
                    AutomationResult result = AutomationResult::Fail(
                        command_result._error_code.empty() ? AutomationErrors::kTransactionFailed
                                                          : command_result._error_code,
                        command_result._message);
                    result._error._details = command_result._details;
                    result._error._details.emplace("asset_rollback_failures", ToValueArray(rollback_failures));
                    if (!rollback_failures.empty())
                    {
                        result._error._details["state_restored"] = AutomationValue(false);
                    }
                    AttachRecipeFailureStages(result, plan, "entity_transaction", rollback_failures);
                    return result;
                }

                for (RecipeEntityResolution &resolution : plan._entities)
                {
                    if (resolution._exists)
                        continue;
                    ECS::Entity entity = FindEntityByTag(*scene, resolution._spec._identity_tag);
                    if (entity == ECS::kInvalidEntity)
                        entity = FindEntityByName(*scene, resolution._spec._name);
                    if (entity != ECS::kInvalidEntity)
                    {
                        resolution._guid = scene->GetEntityGuid(entity);
                        resolution._action = "created";
                    }
                    else
                    {
                        resolution._action = "missing_after_apply";
                    }
                }
                for (RecipeEntityResolution &resolution : plan._entities)
                {
                    if (resolution._exists)
                        resolution._action = "updated";
                }
                return build_result();
            }
        }// namespace

        void AutomationContentService::Register(EditorAutomationRegistry &registry)
        {
            RegisterBuildProfileMethods(registry);
            {
                AutomationMethodDesc desc;
                desc._name = "asset.create";
                desc._description =
                    "Create a project asset document from structured data: script (with optional Lua source), "
                    "sprite (texture reference), material, prefab, imported texture, input action, WidgetAsset, VfxAsset, "
                    "AnimationClip, AnimationControllerAsset or BlendSpaceAsset. "
                    "Never overwrites existing assets; identical Widget requests reuse their stable GUID.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("asset_path", "Target project:// asset path (.alasset; scripts may use .lua).",
                                            EAutomationValueType::kString, true);
                AutomationParamDesc &kind_param = desc._input_schema.AddParam(
                    "kind", "script, sprite, material, prefab, texture, input_action, widget, vfx, animation_clip, animation_controller, blend_space or terrain.",
                    EAutomationValueType::kEnum, true);
                kind_param._enum_values = {"script", "sprite", "material", "prefab", "texture", "input_action", "widget", "vfx",
                                           "animation_clip", "animation_controller", "blend_space", "terrain"};
                desc._input_schema.AddParam("animation", "Animation body: sprite sequence, named controller or existing blend samples.",
                                            EAutomationValueType::kObject);
                desc._input_schema.AddParam("vfx", "VFX body described by vfx.describe; omit for the default upward particle template.",
                                            EAutomationValueType::kObject);
                desc._input_schema.AddParam("widget", "WidgetAsset document body (_design_size and _root); omit for an empty Canvas. No _header.",
                                            EAutomationValueType::kObject);
                desc._input_schema.AddParam("register_existing", "For kind=widget: register a valid existing .alasset at asset_path, preserving its GUID.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("source", "Lua source for kind=script.", EAutomationValueType::kString);
                desc._input_schema.AddParam("source_path", "Project path to read Lua source or texture image from.",
                                            EAutomationValueType::kString);
                desc._input_schema.AddParam("action_maps", "Input action maps for kind=input_action.",
                                            EAutomationValueType::kObject, false, true);
                desc._input_schema.AddParam("contexts", "Input contexts for kind=input_action.",
                                            EAutomationValueType::kObject, false, true);
                desc._input_schema.AddParam("texture_guid", "Texture asset guid for kind=sprite.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("texture_path", "Texture asset path for kind=sprite.", EAutomationValueType::kString);
                desc._input_schema.AddParam("size", "Sprite height in world units.", EAutomationValueType::kFloat);
                desc._input_schema.AddParam("pivot", "Sprite pivot [x,y].", EAutomationValueType::kVector);
                desc._input_schema.AddParam("uv_rect", "Sprite UV rect [x,y,w,h].", EAutomationValueType::kVector);
                desc._input_schema.AddParam("shader_path", "Shader asset path for kind=material.", EAutomationValueType::kString);
                desc._input_schema.AddParam("entity_guid", "Source entity for kind=prefab.", EAutomationValueType::kGuid);
                AutomationTerrainService::AddCreateSchema(desc._input_schema);
                registry.Register("asset.create", std::move(desc), HandleAssetCreate);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.import_mesh";
                desc._description = "Import a bounded project-local glTF 2.0 (.gltf or .glb) into a new directory using the existing asset importer.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._run_mode = EAutomationRunMode::kEdit;
                desc._input_schema.AddParam("source_path", "Canonical project:// path to a .gltf or .glb source.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("destination_dir", "New project:// directory under an existing directory.", EAutomationValueType::kString, true);
                registry.Register("asset.import_mesh", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    return ImportProjectMesh(arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.write_script";
                desc._description =
                    "Replace a ScriptAsset Lua source after optional hash and compile checks. Destructive: no undo.";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("asset_guid", "Script asset guid.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("asset_path", "Script asset path.", EAutomationValueType::kString);
                desc._input_schema.AddParam("source", "New Lua source.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("expected_asset_guid", "Optional original ScriptAsset identity guard.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("expected_hash", "Required current content hash (hex).", EAutomationValueType::kString);
                desc._input_schema.AddParam("validate", "Compile the source before writing (default true).",
                                            EAutomationValueType::kBool);
                registry.Register("asset.write_script", std::move(desc), HandleWriteScript);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "script.validate";
                desc._description = "Compile a project ScriptAsset source without executing it. Omit source to validate the current file.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("asset_path", "Project ScriptAsset URI.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("source", "Optional candidate Lua source, up to 4 MiB.", EAutomationValueType::kString);
                registry.Register("script.validate", std::move(desc), HandleValidateScript);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "script.status";
                desc._description = "Read the current source hash and observed runtime prototype and instance adoption state.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("asset_path", "Project ScriptAsset URI.", EAutomationValueType::kString, true);
                registry.Register("script.status", std::move(desc), HandleScriptStatus);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "game.recipe.preview";
                desc._description =
                    "Validate a declarative GameRecipe and return a dry-run diff: assets, entities, conflicts and planned operations.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("recipe", "GameRecipe object.", EAutomationValueType::kObject);
                desc._input_schema.AddParam("recipe_path", "Project path to a GameRecipe JSON file.", EAutomationValueType::kString);
                desc._input_schema.AddParam("overwrite_scripts", "Reserved; script replacement uses asset.write_script.",
                                            EAutomationValueType::kBool);
                registry.Register("game.recipe.preview", std::move(desc), HandleRecipePreview);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "game.recipe.apply";
                desc._description =
                    "Create recipe assets, then apply all entity/component changes as one undoable transaction. "
                    "Conflicts fail before the scene is modified.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("recipe", "GameRecipe object.", EAutomationValueType::kObject);
                desc._input_schema.AddParam("recipe_path", "Project path to a GameRecipe JSON file.", EAutomationValueType::kString);
                desc._input_schema.AddParam("dry_run", "Plan only; identical to game.recipe.preview.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("overwrite_scripts", "Reserved; script replacement uses asset.write_script.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("expected_scene_guid", "Optional active Scene identity guard.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene revision guard.",
                                            EAutomationValueType::kInteger);
                registry.Register("game.recipe.apply", std::move(desc), HandleRecipeApply);
            }
        }

        AutomationResult AutomationContentService::HandleAssetCreate(EditorAutomationContext &context,
                                                                      const AutomationObject &arguments)
        {
            const auto path_it = arguments.find("asset_path");
            const auto kind_it = arguments.find("kind");
            if (path_it == arguments.end() || !path_it->second.IsString() || kind_it == arguments.end() ||
                !kind_it->second.IsString())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_path and kind are required");
            if (const auto overwrite_it = arguments.find("overwrite"); overwrite_it != arguments.end() &&
                overwrite_it->second.AsBool())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                              "asset.create never overwrites; use asset.write_script or asset.set_property");

            const String kind = kind_it->second.AsString();
            if (kind == "vfx") return AutomationVfxService::Create(context, arguments);
            if (kind == "animation_clip" || kind == "animation_controller" || kind == "blend_space")
                return AutomationAnimationService::Create(context, arguments);
            if (kind == "terrain")
                return AutomationTerrainService::Create(context, arguments);
            const String name = UriStem(path_it->second.AsString());
            String error;

            if (kind == "widget")
            {
                String asset_path;
                if (!NormalizeProjectUri(path_it->second.AsString(), asset_path, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                if (!RequireAssetExtension(asset_path, ".alasset", error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
                const auto widget_it = arguments.find("widget");
                const auto register_it = arguments.find("register_existing");
                const bool register_existing = register_it != arguments.end() && register_it->second.AsBool();
                if ((register_existing && widget_it != arguments.end()) || arguments.contains("source_path"))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "Widget registration uses register_existing=true at asset_path without widget or source_path");
                const String widget_json = widget_it == arguments.end() ? String{} : AutomationJson::Write(widget_it->second);
                const auto authored = register_existing ? WidgetAuthoring::RegisterExisting(asset_path) : WidgetAuthoring::Create(asset_path, widget_json);
                if (!authored._success || authored._guid.IsEmpty())
                {
                    AutomationError failure = AutomationError::Make(authored._code.empty() ? AutomationErrors::kContentWriteFailed : authored._code,
                                                                    authored._message);
                    failure._details.emplace("asset_path", AutomationValue(asset_path));
                    AutomationArray diagnostics;
                    for (const auto &diagnostic : authored._diagnostics)
                    {
                        diagnostics.emplace_back(AutomationValue(AutomationObject{
                            {"code", AutomationValue(diagnostic._code)},
                            {"asset_path", AutomationValue(PathUtils::ToUtf8(Path(diagnostic._asset_path)))},
                            {"control_path", AutomationValue(diagnostic._element_path)},
                            {"actual_type", AutomationValue(diagnostic._actual_type)},
                            {"expected_type", AutomationValue(diagnostic._expected_type)},
                            {"message", AutomationValue(diagnostic._message)}}));
                    }
                    failure._details.emplace("diagnostics", AutomationValue(std::move(diagnostics)));
                    return AutomationResult::Fail(std::move(failure));
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"asset_path", AutomationValue(asset_path)},
                    {"asset_guid", AutomationValue(authored._guid.ToString())},
                    {"type", AutomationValue(AssetTypeName(AssetSystem::Get().Database().Find(authored._guid)))},
                    {"kind", AutomationValue(kind)},
                    {"created", AutomationValue(!authored._reused && !register_existing)},
                    {"reused", AutomationValue(authored._reused)},
                    {"action", AutomationValue(authored._reused ? "reused" : register_existing ? "registered" : "created")}}));
            }

            if (kind == "script")
            {
                String asset_path;
                String source_path;
                if (!ResolveScriptPaths(path_it->second.AsString(), asset_path, source_path, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                String normalized_uri;
                Path document_path;
                if (!AssetSystem::Get().Authoring().ResolveWritablePath(asset_path, normalized_uri, document_path, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                if (AssetSystem::Get().Database().Find(asset_path).has_value() || std::filesystem::exists(ProjectSysPath(asset_path)) ||
                    std::filesystem::exists(ProjectSysPath(source_path)))
                    return AutomationResult::Fail(AutomationErrors::kAssetExists,
                                                  std::format("script asset '{}' already exists", asset_path));
                String source;
                if (const auto source_it = arguments.find("source"); source_it != arguments.end())
                {
                    if (!source_it->second.IsString())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "source must be a string");
                    source = source_it->second.AsString();
                }
                else if (const auto source_path_it = arguments.find("source_path"); source_path_it != arguments.end())
                {
                    if (!source_path_it->second.IsString())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "source_path must be a string");
                    String source_uri;
                    if (!NormalizeProjectUri(source_path_it->second.AsString(), source_uri, error))
                        return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                    if (!ReadTextFile(ProjectSysPath(source_uri), source))
                        return AutomationResult::Fail(AutomationErrors::kAssetNotFound,
                                                      std::format("source_path '{}' could not be read", source_uri));
                }
                if (source.empty())
                    source = MakeDefaultScriptSource(name);
                String compile_error;
                if (!ValidateScript(source, source_path, compile_error))
                    return AutomationResult::Fail(AutomationErrors::kScriptCompileFailed, std::move(compile_error));
                const Path source_sys = ProjectSysPath(source_path);
                if (!WriteTextAtomically(source_sys, source))
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to write '{}'", source_path));
                auto script_asset = MakeRef<ScriptAsset>(PathUtils::ToUtf8(source_sys));
                script_asset->Name(name);
                auto asset = CreateAndSaveAsset(asset_path, script_asset);
                if (!asset)
                {
                    std::error_code ignored;
                    std::filesystem::remove(source_sys, ignored);
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create '{}'", asset_path));
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"asset_path", AutomationValue(asset_path)},
                    {"asset_guid", AutomationValue(asset->_guid.ToString())},
                    {"type", AutomationValue(AssetTypeName(asset))},
                    {"kind", AutomationValue(kind)},
                    {"source_path", AutomationValue(source_path)},
                    {"content_hash", AutomationValue(HashHex(source))},
                    {"created", AutomationValue(true)}}));
            }

            if (kind == "sprite")
            {
                String asset_path;
                if (!NormalizeProjectUri(path_it->second.AsString(), asset_path, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                if (!RequireAssetExtension(asset_path, ".alasset", error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
                if (AssetSystem::Get().Database().Find(asset_path).has_value() || std::filesystem::exists(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kAssetExists,
                                                  std::format("asset '{}' already exists", asset_path));
                Guid texture_guid;
                Ref<Texture2D> texture;
                if (const auto guid_it = arguments.find("texture_guid"); guid_it != arguments.end())
                {
                    texture_guid = Guid(guid_it->second.AsString());
                    texture = AssetSystem::Get().LoadSnapshot<Texture2D>(texture_guid);
                }
                else if (const auto path_it2 = arguments.find("texture_path"); path_it2 != arguments.end())
                {
                    texture = AssetSystem::Get().LoadSnapshot<Texture2D>(path_it2->second.AsString());
                    if (texture != nullptr)
                        texture_guid = AssetSystem::Get().GetAssetGuid(texture.get());
                }
                if (texture == nullptr || texture_guid.IsEmpty())
                    return AutomationResult::Fail(AutomationErrors::kAssetReferenceMissing,
                                                  "texture_guid or texture_path must resolve to a Texture2D asset");
                auto sprite = MakeRef<Render::Sprite>(name);
                sprite->SetTexture(texture_guid, texture);
                if (const auto size_it = arguments.find("size"); size_it != arguments.end())
                {
                    if (!size_it->second.IsNumber() || size_it->second.AsFloat() <= 0.0)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "size must be positive");
                    sprite->_size = static_cast<f32>(size_it->second.AsFloat());
                }
                if (const auto pivot_it = arguments.find("pivot"); pivot_it != arguments.end())
                    sprite->_pivot = ToVector2f(pivot_it->second, sprite->_pivot);
                if (const auto uv_it = arguments.find("uv_rect"); uv_it != arguments.end())
                    sprite->_uv_rect = ToVector4f(uv_it->second, sprite->_uv_rect);
                if (!EnsureParentDirectory(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create directory for '{}'", asset_path));
                auto asset = CreateAndSaveAsset(asset_path, sprite);
                if (!asset)
                {
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create '{}'", asset_path));
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"asset_path", AutomationValue(asset_path)},
                    {"asset_guid", AutomationValue(asset->_guid.ToString())},
                    {"type", AutomationValue(AssetTypeName(asset))},
                    {"kind", AutomationValue(kind)},
                    {"texture_guid", AutomationValue(texture_guid.ToString())},
                    {"created", AutomationValue(true)}}));
            }

            if (kind == "material")
            {
                String asset_path;
                if (!NormalizeProjectUri(path_it->second.AsString(), asset_path, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                if (!RequireAssetExtension(asset_path, ".alasset", error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
                if (AssetSystem::Get().Database().Find(asset_path).has_value() || std::filesystem::exists(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kAssetExists,
                                                  std::format("asset '{}' already exists", asset_path));
                Ref<Render::Material> material;
                if (const auto shader_it = arguments.find("shader_path"); shader_it != arguments.end())
                {
                    Ref<Render::Shader> shader = AssetSystem::Get().LoadSnapshot<Render::Shader>(shader_it->second.AsString());
                    if (shader == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kAssetReferenceMissing,
                                                      "shader_path could not be loaded");
                    material = MakeRef<Render::Material>(shader.get(), name);
                }
                else
                {
                    material = Render::Material::CreateStandard(name);
                }
                if (!EnsureParentDirectory(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create directory for '{}'", asset_path));
                auto asset = CreateAndSaveAsset(asset_path, material);
                if (!asset)
                {
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create '{}'", asset_path));
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"asset_path", AutomationValue(asset_path)},
                    {"asset_guid", AutomationValue(asset->_guid.ToString())},
                    {"type", AutomationValue(AssetTypeName(asset))},
                    {"kind", AutomationValue(kind)},
                    {"created", AutomationValue(true)}}));
            }

            if (kind == "prefab")
            {
                String asset_path;
                if (!NormalizeProjectUri(path_it->second.AsString(), asset_path, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                if (!RequireAssetExtension(asset_path, ".alasset", error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
                if (AssetSystem::Get().Database().Find(asset_path).has_value() || std::filesystem::exists(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kAssetExists,
                                                  std::format("asset '{}' already exists", asset_path));
                Scene *scene = SceneMgr::Get().ActiveScene();
                const auto entity_it = arguments.find("entity_guid");
                if (scene == nullptr || entity_it == arguments.end())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "entity_guid and an active scene are required for prefab creation");
                const ECS::Entity entity = scene->FindEntity(Guid(entity_it->second.AsString()));
                if (entity == ECS::kInvalidEntity)
                    return AutomationResult::Fail(AutomationErrors::kEntityNotFound, "entity not found");
                Ref<PrefabAssetDocument> prefab = PrefabSystem::CreatePrefabDocument(*scene, entity);
                if (prefab == nullptr)
                    return AutomationResult::Fail(AutomationErrors::kCommandFailed, "failed to capture prefab document");
                prefab->Name(name);
                if (!EnsureParentDirectory(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create directory for '{}'", asset_path));
                auto asset = CreateAndSaveAsset(asset_path, prefab);
                if (!asset)
                {
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create '{}'", asset_path));
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"asset_path", AutomationValue(asset_path)},
                    {"asset_guid", AutomationValue(asset->_guid.ToString())},
                    {"type", AutomationValue(AssetTypeName(asset))},
                    {"kind", AutomationValue(kind)},
                    {"created", AutomationValue(true)}}));
            }

            if (kind == "texture")
            {
                const auto source_it = arguments.find("source_path");
                if (source_it == arguments.end() || !source_it->second.IsString())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "source_path is required for kind=texture");
                String source_uri;
                if (!NormalizeProjectUri(source_it->second.AsString(), source_uri, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                const String stem = UriStem(source_uri);
                String asset_path;
                if (const auto path_it = arguments.find("asset_path"); path_it != arguments.end())
                {
                    if (!path_it->second.IsString() ||
                        !NormalizeProjectUri(path_it->second.AsString(), asset_path, error))
                        return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                    if (UriStem(asset_path) != stem)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "texture asset_path stem must match source_path stem");
                }
                else
                {
                    const size_t slash = source_uri.find_last_of('/');
                    asset_path = (slash == String::npos ? source_uri : source_uri.substr(0u, slash + 1u)) + stem +
                                 ".alasset";
                }
                if (!RequireAssetExtension(asset_path, ".alasset", error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
                if (AssetSystem::Get().Database().Find(asset_path).has_value() || std::filesystem::exists(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kAssetExists,
                                                  std::format("asset '{}' already exists", asset_path));
                const Path source_sys = ProjectSysPath(source_uri);
                if (!FileManager::Exist(source_sys))
                    return AutomationResult::Fail(AutomationErrors::kAssetNotFound,
                                                  std::format("texture source '{}' does not exist", source_uri));
                if (!EnsureParentDirectory(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create directory for '{}'", asset_path));
                TextureImportSetting setting = TextureImportSetting::Default();
                setting._is_copy = source_sys.parent_path() != ProjectSysPath(asset_path).parent_path();
                setting._name_id = stem;
                Ref<void> imported = AssetSystem::Get().Authoring().Import(source_sys, ProjectSysPath(asset_path).parent_path(),
                                                                       setting);
                if (imported == nullptr)
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to import texture '{}'", source_uri));
                auto asset = AssetSystem::Get().Database().Find(asset_path);
                if (!asset)
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("texture import did not create '{}'", asset_path));
                return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"asset_path", AutomationValue(asset_path)},
                    {"asset_guid", AutomationValue(asset->_guid.ToString())},
                    {"type", AutomationValue(AssetTypeName(asset))},
                    {"kind", AutomationValue(kind)},
                    {"source_path", AutomationValue(source_uri)},
                    {"created", AutomationValue(true)}}));
            }

            if (kind == "input_action")
            {
                String asset_path;
                if (!NormalizeProjectUri(path_it->second.AsString(), asset_path, error))
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(error));
                if (!RequireAssetExtension(asset_path, ".alasset", error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
                if (AssetSystem::Get().Database().Find(asset_path).has_value() || std::filesystem::exists(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kAssetExists,
                                                  std::format("asset '{}' already exists", asset_path));
                const auto maps_it = arguments.find("action_maps");
                if (maps_it == arguments.end() || !maps_it->second.IsArray() || maps_it->second.AsArray().empty())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "action_maps must be a non-empty array");
                auto input_asset = MakeRef<InputActionAsset>(name);
                HashMap<String, Ref<InputActionMap>> map_refs;
                u32 action_id = 1u;
                for (const AutomationValue &map_value : maps_it->second.AsArray())
                {
                    if (!map_value.IsObject())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "each action_map must be an object");
                    const AutomationObject &map_object = map_value.AsObject();
                    const auto map_name_it = map_object.find("name");
                    if (map_name_it == map_object.end() || !map_name_it->second.IsString() ||
                        map_name_it->second.AsString().empty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "action_map requires a name");
                    auto map = MakeRef<InputActionMap>(map_name_it->second.AsString());
                    const auto actions_it = map_object.find("actions");
                    if (actions_it == map_object.end() || !actions_it->second.IsArray())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      std::format("action_map '{}' requires an actions array",
                                                                  map->GetName()));
                    for (const AutomationValue &action_value : actions_it->second.AsArray())
                    {
                        InputAction action;
                        if (!ParseInputAction(action_value, action, action_id++, error))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
                        map->AddAction(std::move(action));
                    }
                    map_refs[map->GetName()] = map;
                    input_asset->AddActionMap(*map);
                }
                if (const auto contexts_it = arguments.find("contexts"); contexts_it != arguments.end())
                {
                    if (!contexts_it->second.IsArray())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "contexts must be an array");
                    for (const AutomationValue &context_value : contexts_it->second.AsArray())
                    {
                        if (!context_value.IsObject())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "each context must be an object");
                        const AutomationObject &context_object = context_value.AsObject();
                        const auto context_name_it = context_object.find("name");
                        if (context_name_it == context_object.end() || !context_name_it->second.IsString() ||
                            context_name_it->second.AsString().empty())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "context requires a name");
                        InputContext context(context_name_it->second.AsString());
                        if (const auto priority_it = context_object.find("priority");
                            priority_it != context_object.end() && priority_it->second.IsInt())
                            context.SetPriority(static_cast<i32>(priority_it->second.AsInt()));
                        if (const auto consume_it = context_object.find("consume_input");
                            consume_it != context_object.end() && consume_it->second.IsBool())
                            context.SetConsumeInput(consume_it->second.AsBool());
                        if (const auto block_it = context_object.find("block_lower_contexts");
                            block_it != context_object.end() && block_it->second.IsBool())
                            context.SetBlocksLowerContexts(block_it->second.AsBool());
                        context.SetActive(false);
                        const auto context_maps_it = context_object.find("action_maps");
                        if (context_maps_it == context_object.end() || !context_maps_it->second.IsArray() ||
                            context_maps_it->second.AsArray().empty())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "context requires a non-empty action_maps array");
                        for (const AutomationValue &map_name_value : context_maps_it->second.AsArray())
                        {
                            if (!map_name_value.IsString())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "context action_maps entries must be strings");
                            const auto map_ref = map_refs.find(map_name_value.AsString());
                            if (map_ref == map_refs.end())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              std::format("context references unknown action map '{}'",
                                                                          map_name_value.AsString()));
                            context.AddActionMap(map_ref->second);
                        }
                        input_asset->AddContext(std::move(context));
                    }
                }
                if (!EnsureParentDirectory(ProjectSysPath(asset_path)))
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create directory for '{}'", asset_path));
                auto asset = CreateAndSaveAsset(asset_path, input_asset);
                if (!asset)
                    return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                                  std::format("failed to create '{}'", asset_path));
                return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"asset_path", AutomationValue(asset_path)},
                    {"asset_guid", AutomationValue(asset->_guid.ToString())},
                    {"type", AutomationValue(AssetTypeName(asset))},
                    {"kind", AutomationValue(kind)},
                    {"created", AutomationValue(true)}}));
            }

            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                          "kind must be script, sprite, material, prefab, texture, input_action, widget, vfx, "
                                          "animation_clip, animation_controller, blend_space or terrain");
        }

        AutomationResult AutomationContentService::HandleWriteScript(EditorAutomationContext &,
                                                                     const AutomationObject &arguments)
        {
            const auto source_it = arguments.find("source");
            if (source_it == arguments.end() || !source_it->second.IsString())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "source is required");
            const String &source = source_it->second.AsString();
            if (source.size() > kMaxScriptBytes || source.find('\0') != String::npos)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "source must be at most 4 MiB and contain no NUL");
            std::optional<AssetRecord> asset;
            Path source_path;
            const auto resolved = ResolveProjectScript(arguments, asset, source_path);
            if (!resolved._success)
                return resolved;
            if (const auto expected = arguments.find("expected_asset_guid"); expected != arguments.end())
            {
                if (!expected->second.IsString() || !LooksLikeGuid(expected->second.AsString()))
                    return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "expected_asset_guid is invalid");
                if (Guid(expected->second.AsString()) != asset->_guid)
                {
                    auto error = AutomationError::Make(AutomationErrors::kAssetConflict, "Script asset identity changed; no source was written");
                    error._details.emplace("expected_asset_guid", expected->second);
                    error._details.emplace("current_asset_guid", AutomationValue(asset->_guid.ToString()));
                    return AutomationResult::Fail(std::move(error));
                }
            }
            if (ProjectManager::Get().CurrentProject().IsReadOnly() || AssetSystem::Get().Storage().IsReadOnly(EAssetDomain::kProject))
                return AutomationResult::Fail("project_read_only", "Script source cannot be written in a read-only project");
            const auto revision = AssetSystem::Get().Authoring().EditState(asset->_guid)._revision;
            String previous;
            if (!ReadScriptSource(source_path, previous))
                return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                              "Existing script source could not be read or exceeds 4 MiB; no changes were made");
            const String previous_hash = HashHex(previous);
            String expected_hash = previous_hash;
            if (const auto expected_it = arguments.find("expected_hash"); expected_it != arguments.end())
            {
                if (!expected_it->second.IsString())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "expected_hash must be a string");
                expected_hash = expected_it->second.AsString();
            }
            const auto hash_conflict = [&](const String &current_hash)
            {
                auto error = AutomationError::Make(AutomationErrors::kAssetConflict,
                    std::format("content hash mismatch: current '{}', expected '{}'", current_hash, expected_hash));
                error._details.emplace("current_hash", AutomationValue(current_hash));
                error._details.emplace("expected_hash", AutomationValue(expected_hash));
                return AutomationResult::Fail(std::move(error));
            };
            if (expected_hash != previous_hash)
                return hash_conflict(previous_hash);

            bool validate = true;
            if (const auto validate_it = arguments.find("validate"); validate_it != arguments.end())
                validate = validate_it->second.AsBool();
            if (arguments.contains("expected_hash"))
                validate = true;
            String compile_error;
            if (validate && !ValidateScript(source, asset->_uri, compile_error))
                return AutomationResult::Fail(AutomationErrors::kScriptCompileFailed, std::move(compile_error));

            // Compilation can take time. Recheck the actual file and owner immediately before atomic replacement.
            String current;
            if (!ReadScriptSource(source_path, current))
                return AutomationResult::Fail(AutomationErrors::kContentWriteFailed, "Script source became unreadable before replacement");
            const String current_hash = HashHex(current);
            if (current_hash != expected_hash)
                return hash_conflict(current_hash);
            const auto current_asset = AssetSystem::Get().Database().Find(asset->_guid);
            if (!current_asset || current_asset->_uri != asset->_uri || current_asset->_type != asset->_type ||
                AssetSystem::Get().Authoring().EditState(asset->_guid)._revision != revision)
                return AutomationResult::Fail(AutomationErrors::kAssetConflict, "Script asset identity or revision changed before replacement");

            String replacement_hash;
            if (!ReplaceScriptSource(source_path, source, expected_hash, replacement_hash))
            {
                if (!replacement_hash.empty() && replacement_hash != expected_hash)
                    return hash_conflict(replacement_hash);
                return AutomationResult::Fail(AutomationErrors::kContentWriteFailed,
                                              std::format("failed to replace '{}'", PathUtils::ToUtf8(source_path)));
            }
            const auto previous_revision = AssetSystem::Get().Authoring().EditState(asset->_guid)._revision;
            AssetSystem::Get().Authoring().MarkModified(asset->_guid);
            if (!AssetSystem::Get().Authoring().Save(asset->_guid))
            {
                AssetSystem::Get().Authoring().RestoreRevision(asset->_guid, previous_revision);
                String on_disk_hash;
                const bool restored = ReplaceScriptSource(source_path, previous, HashHex(source), on_disk_hash);
                auto error = AutomationError::Make(AutomationErrors::kContentWriteFailed,
                    restored ? "Script declarations could not be saved; the previous source and asset were retained"
                             : "Script declaration save failed; source changed or could not be restored. Inspect the file before retrying");
                error._details.emplace("state_restored", AutomationValue(restored));
                error._details.emplace("asset_guid", AutomationValue(asset->_guid.ToString()));
                error._details.emplace("asset_path", AutomationValue(asset->_uri));
                error._details.emplace("expected_hash", AutomationValue(previous_hash));
                error._details.emplace("written_hash", AutomationValue(HashHex(source)));
                if (restored)
                    on_disk_hash = previous_hash;
                if (!on_disk_hash.empty())
                    error._details.emplace("current_hash", AutomationValue(on_disk_hash));
                AutomationArray failures;
                if (!restored)
                {
                    failures.emplace_back(AutomationObject{{"code", AutomationValue(AutomationErrors::kContentWriteFailed)},
                        {"message", AutomationValue("Source changed or could not be restored")}});
                    error._details.emplace("recovery", AutomationValue("Inspect the current source and asset before retrying with the current identity and hash"));
                }
                error._details.emplace("rollback_failures", AutomationValue(std::move(failures)));
                return AutomationResult::Fail(std::move(error));
            }
            ScriptSystem::Get().OnScriptFileChanged(source_path);
            const u32 line_count = static_cast<u32>(1u + std::count(source.begin(), source.end(), '\n'));
            AutomationObject receipt = ScriptStatusValue(*asset, source_path, source);
            receipt.emplace("previous_hash", AutomationValue(previous_hash));
            receipt.emplace("lines", AutomationValue(line_count));
            receipt.emplace("saved", AutomationValue(true));
            receipt.emplace("compiled", AutomationValue(validate));
            return AutomationResult::Ok(AutomationValue(std::move(receipt)));
        }

        AutomationResult AutomationContentService::HandleValidateScript(EditorAutomationContext &, const AutomationObject &arguments)
        {
            std::optional<AssetRecord> asset;
            Path path;
            const auto resolved = ResolveProjectScript(arguments, asset, path);
            if (!resolved._success)
                return resolved;
            String source;
            if (const auto candidate = arguments.find("source"); candidate != arguments.end())
            {
                if (!candidate->second.IsString())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "source must be a string");
                source = candidate->second.AsString();
            }
            else if (!ReadScriptSource(path, source))
                return AutomationResult::Fail(AutomationErrors::kContentWriteFailed, "Script source could not be read or exceeds 4 MiB");
            if (source.size() > kMaxScriptBytes || source.find('\0') != String::npos)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "source must be at most 4 MiB and contain no NUL");
            String message;
            const bool valid = ValidateScript(source, asset->_uri, message);
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"asset_guid", AutomationValue(asset->_guid.ToString())},
                {"asset_path", AutomationValue(asset->_uri)}, {"source_hash", AutomationValue(HashHex(source))},
                {"valid", AutomationValue(valid)}, {"message", AutomationValue(message)}, {"line", AutomationValue(ScriptErrorLine(message))}}));
        }

        AutomationResult AutomationContentService::HandleScriptStatus(EditorAutomationContext &, const AutomationObject &arguments)
        {
            std::optional<AssetRecord> asset;
            Path path;
            const auto resolved = ResolveProjectScript(arguments, asset, path);
            if (!resolved._success)
                return resolved;
            String source;
            if (!ReadScriptSource(path, source))
                return AutomationResult::Fail(AutomationErrors::kContentWriteFailed, "Script source could not be read or exceeds 4 MiB");
            return AutomationResult::Ok(AutomationValue(ScriptStatusValue(*asset, path, source)));
        }

        AutomationResult AutomationContentService::HandleRecipePreview(EditorAutomationContext &context,
                                                                       const AutomationObject &arguments)
        {
            return RunRecipe(context, arguments, true);
        }

        AutomationResult AutomationContentService::HandleRecipeApply(EditorAutomationContext &context,
                                                                     const AutomationObject &arguments)
        {
            return RunRecipe(context, arguments, false);
        }
    }// namespace Editor
}// namespace Ailu
