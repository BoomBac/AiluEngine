#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "BuildPipeline/PackageVerification.h"

#include "BuildPipeline/BuildPipeline.h"
#include "BuildPipeline/PackageManifest.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "BuildPipeline/RuntimeSupportFiles.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "Vfx/VfxDependencies.h"

#include <Ext/rapidjson/inc/document.h>
#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>

namespace Ailu::Build
{
    namespace
    {
        namespace fs = std::filesystem;
        using JsonDocument = rapidjson::Document;
        using JsonValue = rapidjson::Value;

        WString NormalizeResourceUri(const String &value)
        {
            const size_t separator = value.find("://");
            if (separator == String::npos) return {};
            const String domain = StringUtils::ToLowerAscii(value.substr(0u, separator));
            const String relative = value.substr(separator + 3u);
            const fs::path path(ToWChar(relative));
            if ((domain != "engine" && domain != "project") || relative.empty() || relative.find('\0') != String::npos || path.is_absolute() ||
                path.has_root_name() || std::any_of(path.begin(), path.end(), [](const fs::path &part) { return part == L".."; })) return {};
            return ToWChar(domain + "://") + path.lexically_normal().generic_wstring();
        }

        bool IsWithin(const fs::path &root, const fs::path &path)
        {
            const auto base = root.lexically_normal().generic_wstring();
            const auto candidate = path.lexically_normal().generic_wstring();
            if (candidate.size() < base.size() || base.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
                return false;
            const bool prefix = CompareStringOrdinal(base.c_str(), static_cast<int>(base.size()), candidate.c_str(),
                                                     static_cast<int>(base.size()), TRUE) == CSTR_EQUAL;
            return prefix && (candidate.size() == base.size() || base.ends_with(L'/') || candidate[base.size()] == L'/');
        }

        bool Error(PackageVerificationResult &result, const char *code, const fs::path &path, const String &message,
                   const Guid &guid = Guid::EmptyGuid(), Vector<String> chain = {})
        {
            result._diagnostics.push_back({code, EBuildDiagnosticSeverity::kError, guid, path.wstring(), std::move(chain), message});
            return false;
        }

        bool Canceled(PackageVerificationResult &result, IBuildReporter *reporter, String &phase, const fs::path &root)
        {
            if (reporter == nullptr || !reporter->IsCancellationRequested())
                return false;
            result._canceled = true;
            phase = "canceled";
            Error(result, "BUILD_CANCELED", root, "Static package verification was canceled; runtime was not executed");
            return true;
        }

        void Progress(IBuildReporter *reporter, const String &build_id, const char *message, u64 completed = 0u, u64 total = 1u)
        {
            if (reporter != nullptr)
                reporter->OnProgress({build_id, "Verify", completed, total, {}, message});
        }

        bool SafeRelative(const String &relative)
        {
            if (relative.empty() || relative.find(':') != String::npos || relative.find('\\') != String::npos || relative.find('\0') != String::npos ||
                relative.starts_with('/') || relative.ends_with('/') || relative.find("//") != String::npos)
                return false;
            for (const auto &part : fs::path(ToWChar(relative)))
            {
                const auto text = part.wstring();
                if (text.empty() || text == L"." || text == L".." || text.back() == L'.' || text.back() == L' ')
                    return false;
            }
            return true;
        }

        bool NoReparse(const fs::path &path)
        {
            fs::path cursor = path.root_path();
            const DWORD root_attributes = GetFileAttributesW(cursor.c_str());
            if (root_attributes == INVALID_FILE_ATTRIBUTES || (root_attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                return false;
            for (const auto &component : path.relative_path())
            {
                cursor /= component;
                const DWORD attributes = GetFileAttributesW(cursor.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                    return false;
            }
            return true;
        }

        bool SafePackageFile(const fs::path &root, const String &relative, fs::path &path, PackageVerificationResult &result)
        {
            if (!SafeRelative(relative))
                return Error(result, "PACKAGE_PATH_INVALID", root, "Unsafe package-relative path: " + relative);
            path = root / fs::path(ToWChar(relative));
            std::error_code error;
            if (!NoReparse(path))
            {
                const bool exists = fs::exists(path, error);
                return Error(result, exists ? "PACKAGE_PATH_ALIAS" : "PACKAGE_FILE_MISSING", path,
                             exists ? "Package paths must not use reparse aliases" : "Required package file is missing");
            }
            if (!fs::is_regular_file(path, error) || error)
                return Error(result, "PACKAGE_FILE_MISSING", path, "Required package file is not a readable regular file");
            return true;
        }

        bool ReadJson(const fs::path &path, JsonDocument &document)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            const auto length = input ? input.tellg() : std::streampos(-1);
            if (length < 0 || static_cast<u64>(length) > 128ull * 1024ull * 1024ull)
                return false;
            String text(static_cast<size_t>(length), '\0');
            input.seekg(0);
            if (!input.read(text.data(), static_cast<std::streamsize>(text.size())))
                return false;
            document.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
            return !document.HasParseError() && document.IsObject();
        }

        String JsonString(const JsonValue &value, const char *name)
        {
            return value.IsObject() && value.HasMember(name) && value[name].IsString()
                ? String(value[name].GetString(), value[name].GetStringLength()) : String{};
        }

        bool VersionOne(const JsonValue &value)
        {
            return value.HasMember("version") && value["version"].IsUint() && value["version"].GetUint() == 1u;
        }

        bool IsScene(const String &type) { return type == "Scene" || type.ends_with("::Scene"); }

        bool PreflightManifestPaths(const fs::path &root, const JsonDocument &manifest, PackageVerificationResult &result)
        {
            auto check_file = [&](const JsonValue &value)
            {
                const String relative = JsonString(value, "path");
                if (relative.empty()) return true; // The schema reader diagnoses absent/invalid required fields.
                fs::path path;
                return SafePackageFile(root, "Data/" + relative, path, result);
            };
            if (manifest.HasMember("assets") && manifest["assets"].IsArray())
            {
                for (const auto &asset : manifest["assets"].GetArray())
                {
                    if (!asset.IsObject()) continue;
                    const String payload = JsonString(asset, "payload");
                    fs::path path;
                    if (!payload.empty() && !SafePackageFile(root, "Data/" + payload, path, result)) return false;
                    if (asset.HasMember("files") && asset["files"].IsArray())
                        for (const auto &file : asset["files"].GetArray())
                            if (!check_file(file)) return false;
                }
            }
            if (manifest.HasMember("runtimeSupportFiles") && manifest["runtimeSupportFiles"].IsArray())
                for (const auto &file : manifest["runtimeSupportFiles"].GetArray())
                    if (!check_file(file)) return false;
            if (manifest.HasMember("shaders") && manifest["shaders"].IsArray())
            {
                for (const auto &shader : manifest["shaders"].GetArray())
                {
                    if (!shader.IsObject()) continue;
                    if (shader.HasMember("metadata") && !check_file(shader["metadata"])) return false;
                    if (shader.HasMember("variants") && shader["variants"].IsArray())
                        for (const auto &variant : shader["variants"].GetArray())
                            if (variant.IsObject() && variant.HasMember("file") && !check_file(variant["file"])) return false;
                }
            }
            if (manifest.HasMember("psoRecipe") && manifest["psoRecipe"].IsObject() && manifest["psoRecipe"].HasMember("file") &&
                !check_file(manifest["psoRecipe"]["file"])) return false;
            return true;
        }

        bool ValidateManifestFilePaths(const fs::path &root, const PackageManifest &manifest, PackageVerificationResult &result)
        {
            std::map<String, PackageFileRecord> declarations;
            auto check_file = [&](const PackageFileRecord &file)
            {
                fs::path path;
                if (!SafePackageFile(root, "Data/" + file._path, path, result))
                    return false;
                const String key = StringUtils::ToLowerAscii(file._path);
                const auto [found, inserted] = declarations.emplace(key, file);
                if (!inserted && (found->second._size != file._size || found->second._hash != file._hash))
                    return Error(result, "PACKAGE_FILE_DECLARATION_MISMATCH", path, "Two manifest entries declare different bytes for the same file");
                return true;
            };
            for (const auto &asset : manifest._assets)
            {
                const String uri = ToChar(asset._logical_path);
                const size_t scheme_end = uri.find("://");
                const String scheme = scheme_end == String::npos ? String{} : uri.substr(0u, scheme_end);
                const String relative = scheme_end == String::npos ? String{} : uri.substr(scheme_end + 3u);
                const String expected_payload = (scheme == "engine" ? "Engine/" : "Project/") + relative;
                if ((scheme != "engine" && scheme != "project") || !SafeRelative(relative) || StringUtils::ToLowerAscii(expected_payload) != StringUtils::ToLowerAscii(asset._payload))
                    return Error(result, "PACKAGE_ASSET_PATH_MISMATCH", root / L"Data" / ToWChar(asset._payload),
                                 "Logical asset URI and declared payload path differ: " + uri, asset._guid);
                bool primary = false;
                for (const auto &file : asset._files)
                {
                    if (!check_file(file)) return false;
                    if (file._path == asset._payload && file._size == asset._size && file._hash == asset._hash)
                        primary = true;
                }
                if (!primary)
                    return Error(result, "PACKAGE_PRIMARY_FILE_MISSING", root / L"Data" / ToWChar(asset._payload),
                                 "Asset payload must have a matching file/hash/size record", asset._guid);
            }
            for (const auto &file : manifest._runtime_support_files)
                if (!check_file(file)) return false;
            for (const auto &shader : manifest._shaders)
            {
                if (!check_file(shader._metadata)) return false;
                for (const auto &variant : shader._variants)
                    if (!check_file(variant._file)) return false;
            }
            if (manifest._has_pso_recipe && !check_file(manifest._pso_recipe._file)) return false;
            result._file_count = declarations.size();
            return true;
        }

        bool ValidateDependencies(const fs::path &root, const fs::path &manifest_path, const PackageManifest &manifest, PackageVerificationResult &result,
                                  IBuildReporter *reporter)
        {
            std::map<Guid, const PackageAssetRecord *> assets;
            std::map<WString, Guid> logical_assets;
            std::map<Guid, String> available_types;
            std::set<Guid> available;
            std::set<String> declared_files;
            for (const auto &asset : manifest._assets)
            {
                assets.emplace(asset._guid, &asset);
                logical_assets.emplace(asset._logical_path, asset._guid);
                available_types.emplace(asset._guid, asset._type);
                available.emplace(asset._guid);
                for (const auto &file : asset._files) declared_files.emplace(StringUtils::ToLowerAscii(file._path));
            }
            for (const auto &file : manifest._runtime_support_files) declared_files.emplace(StringUtils::ToLowerAscii(file._path));
            for (const auto &sub_asset : manifest._sub_assets)
            {
                available_types.emplace(sub_asset._guid, sub_asset._type);
                if (!assets.contains(sub_asset._owner_guid))
                    return Error(result, "PACKAGE_SUBASSET_OWNER_MISSING", manifest_path,
                                 "Sub-asset owner is absent from the package: " + sub_asset._owner_guid.ToString(), sub_asset._guid);
                available.emplace(sub_asset._guid);
            }
            for (const char *required : kRuntimeInitializationFiles)
            {
                if (Canceled(result, reporter, result._dependencies, root)) return false;
                const String relative = String("Engine/") + required;
                if (declared_files.contains(StringUtils::ToLowerAscii(relative))) continue;
                bool cooked_source = false;
                if (relative.ends_with(".fbx"))
                {
                    const String document = relative.substr(0u, relative.size() - 4u) + ".alasset";
                    for (const auto &asset : manifest._assets)
                        if (StringUtils::ToLowerAscii(asset._payload) == StringUtils::ToLowerAscii(document) && asset._has_artifact_key &&
                            (asset._type.ends_with("::Mesh") || asset._type.ends_with("::SkeletonMesh")))
                            cooked_source = true;
                }
                if (!cooked_source)
                    return Error(result, "PACKAGE_RUNTIME_SUPPORT_MISSING", root / L"Data" / ToWChar(relative),
                                 "Required runtime support is absent from the manifest: " + relative);
            }
            const VfxDescriptionResolver vfx_resolver = [&](const Guid &guid, VfxEffectDesc &description, String &error)
            {
                const auto found = assets.find(guid);
                const String type = found == assets.end() ? String{} : found->second->_type;
                if (type != "Ailu::VfxAsset" && type != "VfxAsset" && type != "Ailu::VfxAssetDocument" && type != "VfxAssetDocument")
                {
                    error = "VFX child GUID/type is absent from the package manifest";
                    return false;
                }
                const fs::path child_path = root / L"Data" / ToWChar(found->second->_payload);
                std::ifstream input(child_path, std::ios::binary | std::ios::ate);
                const auto length = input ? input.tellg() : std::streampos(-1);
                if (length <= 0 || static_cast<u64>(length) > 32ull * 1024ull * 1024ull)
                {
                    error = "Packaged child document is missing, empty or oversized";
                    return false;
                }
                String bytes(static_cast<size_t>(length), '\0');
                input.seekg(0);
                VfxCodecResult validation;
                if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
                    !DecodeVfxAssetDocument(bytes, guid, description, &validation))
                {
                    error = validation._message.empty() ? "Packaged child document could not be read" : validation._message;
                    return false;
                }
                return true;
            };
            for (const auto &asset : manifest._assets)
            {
                if (Canceled(result, reporter, result._dependencies, root)) return false;
                const fs::path path = root / L"Data" / ToWChar(asset._payload);
                JsonDocument document;
                if (!ReadJson(path, document))
                    return Error(result, "PACKAGE_DOCUMENT_INVALID", path, "Packaged asset document is not a JSON object", asset._guid);
                if (!document.HasMember("_header") || !document["_header"].IsObject() || JsonString(document["_header"], "_guid").empty() ||
                    Guid(JsonString(document["_header"], "_guid")) != asset._guid ||
                    (JsonString(document["_header"], "_asset_type") != asset._type &&
                     !(IsScene(JsonString(document["_header"], "_asset_type")) && IsScene(asset._type))))
                    return Error(result, "PACKAGE_ASSET_IDENTITY_MISMATCH", path, "Asset document header does not match manifest GUID/type", asset._guid);
                BuildAssetNode node;
                node._guid = asset._guid;
                node._domain = asset._domain;
                node._type = asset._type;
                node._logical_path = asset._logical_path;
                if (!BuildAssetGraphCollector::CollectDocumentReferences(path.wstring(), node, result._diagnostics, vfx_resolver))
                    return false;
                for (const auto &sub_asset : manifest._sub_assets)
                    if (sub_asset._owner_guid == asset._guid &&
                        std::find(node._sub_asset_guids.begin(), node._sub_asset_guids.end(), sub_asset._guid) == node._sub_asset_guids.end())
                        return Error(result, "PACKAGE_SUBASSET_IDENTITY_INVALID", path,
                                     "Manifest sub-asset " + sub_asset._guid.ToString() + " is absent from its declared owner document " +
                                     asset._guid.ToString(), sub_asset._guid,
                                     {ToChar(asset._logical_path), "Manifest.SubAssets", sub_asset._guid.ToString()});
                for (const auto &resource : node._script_resources)
                {
                    if (resource._reference.empty()) continue;
                    Guid target_guid(resource._reference);
                    if (resource._reference.find("://") != String::npos)
                    {
                        const auto target = logical_assets.find(NormalizeResourceUri(resource._reference));
                        target_guid = target == logical_assets.end() ? Guid::EmptyGuid() : target->second;
                    }
                    const String origin = std::format("Script.Properties[{}] (line {})", resource._name, resource._line);
                    const Vector<String> chain = {ToChar(asset._logical_path), origin, resource._reference};
                    if (!available.contains(target_guid))
                        return Error(result, "PACKAGE_SCRIPT_RESOURCE_MISSING", path,
                                     "Typed Lua default " + resource._reference + " from " + origin + " is absent from the package", asset._guid, chain);
                    const String &actual = available_types.at(target_guid);
                    if (!ScriptAssetValue::IsTypeCompatible(resource._asset_type, ScriptAssetValue::ResolveType(actual)))
                        return Error(result, "PACKAGE_SCRIPT_RESOURCE_TYPE_MISMATCH", path,
                                     "Typed Lua default requires " + resource._asset_type + ", actual=" + actual, asset._guid, chain);
                    node._references.push_back({target_guid, Guid::EmptyGuid(), EAssetReferenceKind::kRuntimeRequired, origin});
                }
                for (const auto &reference : node._references)
                {
                    // VFX renderer resources are OnDemand for runtime loading, but explicit references must still close within the package.
                    const bool vfx_renderer_reference = !reference._guid.IsEmpty() && !reference._expected_type.empty() &&
                                                        reference._origin_field.starts_with("Vfx.Emitters[");
                    if (vfx_renderer_reference)
                    {
                        const auto target = available_types.find(reference._guid);
                        const Vector<String> chain = {ToChar(asset._logical_path), reference._origin_field, reference._guid.ToString()};
                        if (target == available_types.end())
                            return Error(result, "PACKAGE_VFX_RENDERER_RESOURCE_MISSING", path,
                                         "VFX renderer resource " + reference._guid.ToString() + " from " + reference._origin_field +
                                             " requires " + reference._expected_type + ", actual=<missing>; asset is absent from the package",
                                         asset._guid, chain);
                        if (!ScriptAssetValue::IsTypeCompatible(reference._expected_type, ScriptAssetValue::ResolveType(target->second)))
                            return Error(result, "PACKAGE_VFX_RENDERER_RESOURCE_TYPE_MISMATCH", path,
                                         "VFX renderer resource " + reference._guid.ToString() + " from " + reference._origin_field +
                                             " requires " + reference._expected_type + ", actual=" + target->second,
                                         asset._guid, chain);
                    }
                    const bool terrain_texture = reference._origin_field.starts_with("Terrain.Layers[");
                    const bool terrain_shader = reference._origin_field == "Terrain.Shader";
                    if ((reference._kind == EAssetReferenceKind::kRuntimeRequired || terrain_texture || terrain_shader) &&
                        !available.contains(reference._guid))
                        return Error(result, "PACKAGE_STATIC_DEPENDENCY_MISSING", path,
                                     "Required asset " + reference._guid.ToString() + " from " + reference._origin_field + " is absent from the package",
                                     asset._guid, {reference._origin_field, reference._guid.ToString()});
                    if (terrain_texture && !available_types.at(reference._guid).ends_with("::Texture2D"))
                        return Error(result, "PACKAGE_TERRAIN_TEXTURE_TYPE_MISMATCH", path,
                                     "Terrain layer channel requires Texture2D", asset._guid, {reference._origin_field, reference._guid.ToString()});
                    if (terrain_shader && !available_types.at(reference._guid).ends_with("::Shader"))
                        return Error(result, "PACKAGE_TERRAIN_SHADER_TYPE_MISMATCH", path,
                                     "Terrain geometry requires its native Shader", asset._guid, {reference._origin_field, reference._guid.ToString()});
                }
                // Uncooked documents still require their declared source sidecars; cooked artifacts deliberately omit build-only inputs.
                if (asset._format == "document-v1" && !(manifest._strict_shaders &&
                    (asset._type.ends_with("::Shader") || asset._type.ends_with("::ComputeShader") || asset._type.ends_with("::RayTracingShader"))))
                {
                    const String domain = asset._domain == EAssetDomain::kEngine ? "Engine/" : "Project/";
                    for (const auto &input : node._build_inputs)
                    {
                        const auto parent_relative = (fs::path(asset._payload).parent_path() / fs::path(input)).lexically_normal();
                        const auto root_relative = fs::path(domain) / fs::path(input);
                        if (!declared_files.contains(StringUtils::ToLowerAscii(ToChar(parent_relative.generic_wstring()))) &&
                            !declared_files.contains(StringUtils::ToLowerAscii(ToChar(root_relative.generic_wstring()))))
                            return Error(result, "PACKAGE_STATIC_INPUT_MISSING", path,
                                         "Uncooked runtime input is absent from the package manifest: " + ToChar(input), asset._guid);
                    }
                }
            }
            return true;
        }
    }

    PackageVerificationResult PackageVerifier::Verify(const WString &package_directory, IBuildReporter *reporter, const String &build_id)
    {
        PackageVerificationResult result;
        std::error_code error;
        const fs::path root = fs::absolute(fs::path(package_directory), error).lexically_normal();
        if (error || package_directory.empty() || !fs::is_directory(root, error) || error || !NoReparse(root))
        {
            result._structure = "failed";
            Error(result, "PACKAGE_DIRECTORY_INVALID", root, "Package must be an existing directory without reparse aliases");
            return result;
        }
        if (Canceled(result, reporter, result._structure, root)) return result;
        Progress(reporter, build_id, "Checking static package structure");
        result._structure = "failed";
        fs::path config_path;
        JsonDocument config;
        if (!SafePackageFile(root, "player.json", config_path, result)) return result;
        if (!ReadJson(config_path, config) || !VersionOne(config) || JsonString(config, "assetMode") != "manifest_v1")
        {
            Error(result, "PACKAGE_PLAYER_CONFIG_INVALID", config_path, "Expected player.json version 1 and assetMode=manifest_v1");
            return result;
        }
        const String manifest_relative = JsonString(config, "manifest");
        if (!SafeRelative(manifest_relative) || !StringUtils::ToLowerAscii(manifest_relative).starts_with("data/"))
        {
            Error(result, "PACKAGE_MANIFEST_PATH_INVALID", config_path, "Expected a safe manifest path within package Data; actual=" + manifest_relative);
            return result;
        }
        if (JsonString(config, "engineRoot") != "Data/Engine" || JsonString(config, "projectRoot") != "Data/Project")
        {
            Error(result, "PACKAGE_ROOT_PATH_INVALID", config_path, "Engine/project roots must remain inside the package Data tree");
            return result;
        }
        fs::path manifest_path;
        if (!SafePackageFile(root, manifest_relative, manifest_path, result)) return result;
        JsonDocument raw_manifest;
        if (!ReadJson(manifest_path, raw_manifest))
        {
            Error(result, "MANIFEST_VERIFY_FAILED", manifest_path, "Manifest is not a valid JSON object");
            return result;
        }
        if (!PreflightManifestPaths(root, raw_manifest, result)) return result;
        PackageManifest manifest;
        String manifest_error;
        if (!PackageManifestReader::Load(manifest_path.wstring(), (root / L"Data").wstring(), manifest, manifest_error))
        {
            Error(result, "MANIFEST_VERIFY_FAILED", manifest_path, manifest_error);
            return result;
        }
        result._asset_count = static_cast<u32>(manifest._assets.size());
        if (manifest._platform != "windows_x64")
        {
            Error(result, "PACKAGE_PLATFORM_MISMATCH", manifest_path, "Expected windows_x64; actual=" + manifest._platform);
            return result;
        }
        if (!ValidateManifestFilePaths(root, manifest, result)) return result;
        const auto startup = std::find_if(manifest._assets.begin(), manifest._assets.end(), [&](const auto &asset)
        {
            return asset._guid == manifest._startup_scene_guid;
        });
        if (startup == manifest._assets.end() || !IsScene(startup->_type))
        {
            Error(result, "PACKAGE_STARTUP_SCENE_INVALID", manifest_path, "startupSceneGuid must identify a packaged Scene asset");
            return result;
        }
        if (JsonString(config, "startupScene") != ToChar(startup->_logical_path))
        {
            Error(result, "PACKAGE_STARTUP_SCENE_MISMATCH", config_path, "Expected " + ToChar(startup->_logical_path) +
                  "; actual=" + JsonString(config, "startupScene"), startup->_guid);
            return result;
        }
        fs::path engine_config;
        JsonDocument engine_document;
        if (!SafePackageFile(root, "EngineConfig.json", engine_config, result)) return result;
        if (!ReadJson(engine_config, engine_document))
        {
            Error(result, "PACKAGE_ENGINE_CONFIG_INVALID", engine_config, "EngineConfig.json must be a JSON object");
            return result;
        }
        fs::path build_info_path;
        JsonDocument build_info;
        if (!SafePackageFile(root, "BuildInfo.json", build_info_path, result)) return result;
        if (!ReadJson(build_info_path, build_info) || !VersionOne(build_info) || JsonString(build_info, "buildId") != manifest._build_id ||
            JsonString(build_info, "profile").empty() || !build_info.HasMember("assetCount") || !build_info["assetCount"].IsUint64() ||
            build_info["assetCount"].GetUint64() != manifest._assets.size() || !build_info.HasMember("fileCount") || !build_info["fileCount"].IsUint64())
        {
            Error(result, "PACKAGE_BUILD_INFO_INVALID", build_info_path, "BuildInfo version/buildId/assetCount/profile/fileCount do not match the package");
            return result;
        }
        result._structure = "passed";
        if (Canceled(result, reporter, result._runtime_suite, root)) return result;
        Progress(reporter, build_id, "Checking static runtime-suite pairing");
        RuntimeSuite suite;
        String suite_error;
        if (!RuntimeSuiteReader::Load((root / L"RuntimeSuite.json").wstring(), suite, suite_error))
        {
            const auto separator = suite_error.find(':');
            const String code = separator != String::npos && suite_error.starts_with("RUNTIME_")
                ? suite_error.substr(0u, separator) : "RUNTIME_SUITE_INVALID";
            result._runtime_suite = code == "RUNTIME_SUITE_PROVENANCE_UNKNOWN" ? "unknown" : "failed";
            Error(result, code.c_str(), root / L"RuntimeSuite.json", suite_error);
            return result;
        }
        if (manifest._runtime_suite_id.empty() || JsonString(build_info, "runtimeSuiteId").empty())
        {
            result._runtime_suite = "unknown";
            Error(result, "RUNTIME_SUITE_PROVENANCE_UNKNOWN", manifest_path, "Manifest/BuildInfo lack runtimeSuiteId; rebuild using package_player");
            return result;
        }
        if (manifest._runtime_suite_id != suite._suite_id || JsonString(build_info, "runtimeSuiteId") != suite._suite_id)
        {
            result._runtime_suite = "failed";
            Error(result, "RUNTIME_SUITE_ID_MISMATCH", build_info_path, "Expected suiteId " + suite._suite_id + "; manifest=" +
                  manifest._runtime_suite_id + "; BuildInfo=" + JsonString(build_info, "runtimeSuiteId"));
            return result;
        }
        result._runtime_suite = "passed";
        result._runtime_suite_id = suite._suite_id;
        result._player_path = (root / ToWChar(suite._player_path)).wstring();
        result._file_count += suite._files.size() + 4u;
        if (Canceled(result, reporter, result._dependencies, root)) return result;
        Progress(reporter, build_id, "Checking packaged static asset dependencies");
        result._dependencies = "failed";
        if (!ValidateDependencies(root, manifest_path, manifest, result, reporter)) return result;
        if (Canceled(result, reporter, result._dependencies, root)) return result;
        result._dependencies = "passed";
        Progress(reporter, build_id, "Static package checks passed; runtime not run", result._file_count, result._file_count);
        if (Canceled(result, reporter, result._dependencies, root)) return result;
        result._success = true;
        return result;
    }

    bool PackageVerifier::IsReportPathSafe(const WString &package_directory, const WString &report_path, String &error)
    {
        error.clear();
        auto fail = [&](const String &detail)
        {
            error = "PACKAGE_REPORT_PATH_UNSAFE: " + detail;
            return false;
        };
        if (package_directory.empty() || report_path.empty()) return fail("Package/report path is empty");
        std::error_code ec;
        const fs::path package = fs::absolute(fs::path(package_directory), ec).lexically_normal();
        if (ec) return fail("Package path cannot be resolved");
        const fs::path report = fs::absolute(fs::path(report_path), ec).lexically_normal();
        if (ec || IsWithin(package, report)) return fail("Report must be outside the inspected package: " + ToChar(report_path));
        for (const auto &part : report.relative_path())
            if (part.wstring().find(L':') != WString::npos) return fail("Report cannot name an alternate data stream");
        const fs::path canonical_package = fs::weakly_canonical(package, ec);
        if (ec) return fail("Package boundary cannot be resolved");
        const fs::path canonical_report = fs::weakly_canonical(report, ec);
        if (ec || IsWithin(canonical_package, canonical_report)) return fail("Report aliases a path inside the inspected package");
        if (fs::exists(report, ec) && !ec && fs::exists(package, ec) && !ec)
        {
            fs::recursive_directory_iterator iterator(package, ec), end;
            for (; !ec && iterator != end; iterator.increment(ec))
            {
                std::error_code compare_error;
                if (iterator->is_regular_file(compare_error) && !compare_error && fs::equivalent(report, iterator->path(), compare_error) && !compare_error)
                    return fail("Report is a hardlink/alias of a package file: " + ToChar(iterator->path().wstring()));
            }
            if (ec) return fail("Could not establish report isolation from package files");
        }
        return true;
    }
}
