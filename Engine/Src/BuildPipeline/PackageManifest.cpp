#include "Framework/Common/Log.h"
#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "Framework/Core/FnvHash.h"
#include "BuildPipeline/PackageManifest.h"

#include "BuildPipeline/CookPipeline.h"
#include "BuildPipeline/ShaderCook.h"
#include "Render/ShaderArtifact.h"
#include "Render/PsoRecipeArtifact.h"
#include "BuildPipeline/BuildPipeline.h"
#include "BuildPipeline/RuntimeSupportFiles.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Assets/AssetDocumentHeader.h"

#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Project/Project.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/istreamwrapper.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <thread>

#if defined(_WIN32)
#include <Windows.h>
#include <RestartManager.h>
#pragma comment(lib, "Rstrtmgr.lib")
#endif

namespace Ailu::Build
{
    namespace
    {
        namespace fs = std::filesystem;
        using JsonDocument = rapidjson::Document;
        using JsonValue = rapidjson::Value;

        struct StageItem
        {
            WString _source;
            String _path;
            String _role;
            Guid _asset_guid = Guid::EmptyGuid();
            String _reason;
            String _status = "copied";
        };

#if defined(_WIN32)
        class PackagePublicationLock final
        {
        public:
            explicit PackagePublicationLock(const fs::path &path)
            {
                // Keep the inode after release: deleting a lock file allows contenders to lock different file objects.
                _handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0u, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (_handle == INVALID_HANDLE_VALUE) _error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
            }
            ~PackagePublicationLock() { if (_handle != INVALID_HANDLE_VALUE) CloseHandle(_handle); }
            PackagePublicationLock(const PackagePublicationLock &) = delete;
            PackagePublicationLock &operator=(const PackagePublicationLock &) = delete;
            const std::error_code &Error() const { return _error; }

        private:
            HANDLE _handle = INVALID_HANDLE_VALUE;
            std::error_code _error;
        };
#endif

        void RenamePackageDirectory(const fs::path &source, const fs::path &destination, std::error_code &error)
        {
#if defined(_WIN32)
            // Real-time protection can retain a copied Engine image for about 2.5 seconds after static Verify.
            // Use one wall-clock budget, including attempts, rather than requiring the producing process to exit.
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            auto delay = std::chrono::milliseconds(50);
            for (;;)
            {
                // No replacement: a concurrently created destination must survive, including an empty directory or file.
                if (MoveFileExW(source.c_str(), destination.c_str(), 0u)) { error.clear(); return; }
                error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
                const int native_error = error.value();
                if (native_error != ERROR_ACCESS_DENIED && native_error != ERROR_SHARING_VIOLATION && native_error != ERROR_LOCK_VIOLATION)
                    return;
                const auto remaining = deadline - std::chrono::steady_clock::now();
                if (remaining <= std::chrono::steady_clock::duration::zero()) return;
                std::this_thread::sleep_for(std::min(std::chrono::duration_cast<std::chrono::milliseconds>(remaining), delay));
                delay = std::min(delay * 2, std::chrono::milliseconds(200));
            }
#else
            fs::rename(source, destination, error);
#endif
        }

        String DescribeRenameFailure(const fs::path &source, const fs::path &destination, const std::error_code &error)
        {
            String message = std::format("{} ({}:{}); source={}; destination={}", error.message(), error.category().name(), error.value(),
                                         ToChar(source.wstring()), ToChar(destination.wstring()));
#if defined(_WIN32)
            DWORD session = 0u;
            WCHAR key[CCH_RM_SESSION_KEY + 1u]{};
            const DWORD started = RmStartSession(&session, 0u, key);
            if (started != ERROR_SUCCESS) return message + "; lock owner query failed=" + std::to_string(started);
            Vector<WString> files;
            std::error_code scan_error;
            for (fs::recursive_directory_iterator iterator(source, scan_error), end; !scan_error && iterator != end; iterator.increment(scan_error))
            {
                if (iterator->is_regular_file(scan_error)) files.push_back(iterator->path().wstring());
                if (files.size() == 4096u) break;
            }
            Vector<LPCWSTR> names;
            for (const auto &file : files) names.push_back(file.c_str());
            DWORD status = names.empty() ? ERROR_FILE_NOT_FOUND :
                RmRegisterResources(session, static_cast<UINT>(names.size()), names.data(), 0u, nullptr, 0u, nullptr);
            UINT needed = 0u;
            UINT count = 0u;
            DWORD reasons = 0u;
            if (status == ERROR_SUCCESS) status = RmGetList(session, &needed, &count, nullptr, &reasons);
            if (status == ERROR_MORE_DATA && needed <= 1024u)
            {
                Vector<RM_PROCESS_INFO> processes(needed);
                count = needed;
                status = RmGetList(session, &needed, &count, processes.data(), &reasons);
                if (status == ERROR_SUCCESS)
                    for (UINT index = 0u; index < count; ++index)
                        message += std::format("; lock owner pid={} app={} service={}", processes[index].Process.dwProcessId,
                                               ToChar(processes[index].strAppName), ToChar(processes[index].strServiceShortName));
            }
            RmEndSession(session);
            if (status != ERROR_SUCCESS) message += "; lock owner query status=" + std::to_string(status);
            if (scan_error) message += "; lock owner scan incomplete=" + scan_error.message();
#endif
            return message;
        }

        WString NormalizePath(const WString &path)
        {
            return PathUtils::FormatFilePath(path);
        }

        bool IsWithin(const fs::path &root, const fs::path &path)
        {
            const String root_text = StringUtils::ToLowerAscii(ToChar(root.lexically_normal().generic_wstring()));
            const String path_text = StringUtils::ToLowerAscii(ToChar(path.lexically_normal().generic_wstring()));
            if (path_text == root_text)
                return true;
            return path_text.size() > root_text.size() &&
                   path_text.starts_with(root_text) && path_text[root_text.size()] == '/';
        }

        bool ReadJson(const WString &path, JsonDocument &document)
        {
            std::ifstream input(fs::path(path), std::ios::binary);
            if (!input)
                return false;
            rapidjson::IStreamWrapper stream(input);
            document.ParseStream(stream);
            return !document.HasParseError();
        }

        bool WriteText(const WString &path, const String &text)
        {
            std::ofstream output(fs::path(path), std::ios::binary | std::ios::trunc);
            if (!output)
                return false;
            output.write(text.data(), static_cast<std::streamsize>(text.size()));
            return output.good();
        }

        void AddDiagnostic(PackageBuildResult &result, const char *code, const WString &source, const String &message)
        {
            result._diagnostics.push_back(BuildDiagnostic{code, EBuildDiagnosticSeverity::kError,
                                                          Guid::EmptyGuid(), source, {}, message});
        }

        void AddWarning(PackageBuildResult &result, const char *code, const WString &source, const String &message)
        {
            result._diagnostics.push_back(BuildDiagnostic{code, EBuildDiagnosticSeverity::kWarning,
                                                          Guid::EmptyGuid(), source, {}, message});
        }

        void AddSuiteDiagnostic(PackageBuildResult &result, const fs::path &path, const String &error)
        {
            const auto separator = error.find(':');
            const String code = error.starts_with("RUNTIME_") && separator != String::npos ? error.substr(0u, separator) : "RUNTIME_SUITE_INVALID";
            AddDiagnostic(result, code.c_str(), path.wstring(), error);
        }

        bool ReadBinary(const fs::path &path, Vector<std::uint8_t> &bytes)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            if (!input)
                return false;
            const auto size = input.tellg();
            if (size <= 0)
                return false;
            bytes.resize(static_cast<size_t>(size));
            input.seekg(0, std::ios::beg);
            return input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size)).good();
        }

        bool WriteBinary(const fs::path &path, const Vector<std::uint8_t> &bytes)
        {
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            return output.write(reinterpret_cast<const char *>(bytes.data()),
                                static_cast<std::streamsize>(bytes.size())).good();
        }

        String RecipeShaderSource(const String &logical_uri, const fs::path &engine_root, const fs::path &project_root)
        {
            const auto scheme_end = logical_uri.find("://");
            if (scheme_end == String::npos)
                return {};
            const String scheme = logical_uri.substr(0, scheme_end + 3u);
            if (scheme != "engine://" && scheme != "project://")
                return {};
            const String relative = logical_uri.substr(scheme_end + 3u);
            if (!PackageManifestReader::IsSafeDataPath(relative))
                return {};
            const fs::path root = fs::absolute(scheme == "engine://" ? engine_root : project_root).lexically_normal();
            const fs::path document_path = root / PathUtils::FromUtf8(relative);
            JsonDocument document;
            if (!ReadJson(document_path.wstring(), document) || !document.IsObject() ||
                !document.HasMember("_file") || !document["_file"].IsString())
                return {};
            const String input_text(document["_file"].GetString(), document["_file"].GetStringLength());
            String source_scheme = scheme;
            fs::path source_root = root;
            fs::path source;
            if (input_text.find("://") != String::npos)
            {
                String source_uri;
                if (!AssetSystem::TryNormalizeAssetUri(input_text, source_uri) ||
                    (!source_uri.starts_with("engine://") && !source_uri.starts_with("project://")))
                    return {};
                source_scheme = source_uri.starts_with("engine://") ? "engine://" : "project://";
                source_root = fs::absolute(source_scheme == "engine://" ? engine_root : project_root).lexically_normal();
                source = source_root / PathUtils::FromUtf8(source_uri.substr(source_scheme.size()));
            }
            else
            {
                fs::path input;
                if (!PathUtils::TryPathFromUtf8(input_text, input))
                    return {};
                source = (document_path.parent_path() / input).lexically_normal();
                if (!fs::is_regular_file(source))
                    source = source_root / input;
            }
            source = source.lexically_normal();
            const String source_relative = PathUtils::FormatFilePath(PathUtils::ToUtf8(source.lexically_relative(source_root)));
            const fs::path physical_relative = fs::weakly_canonical(source).lexically_relative(fs::weakly_canonical(source_root));
            if (!PackageManifestReader::IsSafeDataPath(source_relative) ||
                !PackageManifestReader::IsSafeDataPath(PathUtils::FormatFilePath(PathUtils::ToUtf8(physical_relative))))
                return {};
            return source_scheme + source_relative;
        }

        bool RecipeVariantInManifest(const Render::PsoRecipeArtifact &recipe, const PackageManifest &manifest,
                                     const String &logical_source)
        {
            const auto shader = std::find_if(manifest._shaders.begin(), manifest._shaders.end(),
                [&recipe, &logical_source](const auto &record)
                {
                    return StringUtils::ToLowerAscii(record._logical_path) == StringUtils::ToLowerAscii(recipe._logical_shader_uri) ||
                        (!logical_source.empty() && StringUtils::ToLowerAscii(record._logical_path) == StringUtils::ToLowerAscii(logical_source));
                });
            if (shader == manifest._shaders.end())
                return false;
            const u32 type = recipe._pipeline_type == Render::EPsoRecipePipelineType::kGraphics ? 0u : 1u;
            return std::any_of(shader->_variants.begin(), shader->_variants.end(),
                [&recipe, type](const auto &variant)
                {
                    return variant._type == type && variant._index == recipe._pass_or_kernel_index &&
                        variant._variant == recipe._variant_identity && variant._name == recipe._pass_or_kernel_name;
                });
        }

        bool PreparePsoRecipe(const fs::path &source, const fs::path &destination, const PackageManifest &manifest,
                              PackageBuildResult &result, PackagePsoRecipeRecord &out_record,
                              const fs::path &engine_root, const fs::path &project_root)
        {
            std::error_code error;
            if (!fs::is_regular_file(source, error) || error)
                return true;
            Vector<std::uint8_t> bytes;
            Render::PsoRecipeSet recipes;
            String parse_error;
            if (!ReadBinary(source, bytes) || !Render::DeserializePsoRecipeSet(bytes, recipes, &parse_error))
            {
                AddWarning(result, "PSO_RECIPE_SKIPPED", source.wstring(),
                           "PSO Recipe is invalid and will not be included: " + parse_error);
                return true;
            }
            if (manifest._strict_shaders)
            {
                std::map<String, String> logical_sources;
                Vector<Render::PsoRecipeArtifact> valid_records;
                valid_records.reserve(recipes._records.size());
                for (const auto &recipe : recipes._records)
                {
                    auto [source_it, inserted] = logical_sources.try_emplace(recipe._logical_shader_uri);
                    if (inserted)
                        source_it->second = RecipeShaderSource(recipe._logical_shader_uri, engine_root, project_root);
                    if (RecipeVariantInManifest(recipe, manifest, source_it->second))
                        valid_records.push_back(recipe);
                    else
                        AddWarning(result, "PSO_RECIPE_VARIANT_SKIPPED", source.wstring(),
                                   "Shader/pass/variant is not present in the strict Shader catalog: " +
                                       recipe._logical_shader_uri + ":" + recipe._pass_or_kernel_name + ":" +
                                       std::to_string(recipe._variant_identity));
                }
                recipes._records = std::move(valid_records);
            }
            if (recipes._records.empty())
                return true;
            Vector<std::uint8_t> packaged;
            String serialize_error;
            if (!Render::SerializePsoRecipeSet(recipes, packaged, &serialize_error))
            {
                AddWarning(result, "PSO_RECIPE_SKIPPED", source.wstring(),
                           "PSO Recipe could not be serialized for package: " + serialize_error);
                return true;
            }
            fs::create_directories(destination.parent_path(), error);
            if (error || !WriteBinary(destination, packaged))
            {
                AddDiagnostic(result, "PSO_RECIPE_STAGE_FAILED", destination.wstring(),
                              "PSO Recipe package payload could not be written");
                return false;
            }
            out_record._file = {"Project/PSO/recipes.bin", "pso_recipe", packaged.size(),
                                PackageManifestReader::HashFile(destination.wstring())};
            out_record._record_count = static_cast<u32>(recipes._records.size());
            return true;
        }

        bool IsCanceled(const PackageBuildRequest &request)
        {
            return request._reporter != nullptr && request._reporter->IsCancellationRequested();
        }

        void ReportProgress(const PackageBuildRequest &request, const String &stage, u64 completed, u64 total,
                            const String &message, const String &asset_guid = {})
        {
            if (request._reporter == nullptr)
                return;
            request._reporter->OnProgress(BuildProgressEvent{request._build_id, stage, completed, total, asset_guid, message});
        }

        void WriteString(rapidjson::Writer<rapidjson::StringBuffer> &writer, const String &value)
        {
            writer.String(value.c_str(), static_cast<rapidjson::SizeType>(value.size()));
        }

        void WriteGuid(rapidjson::Writer<rapidjson::StringBuffer> &writer, const Guid &guid)
        {
            WriteString(writer, guid.ToString());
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

        bool SafeSegment(const String &value)
        {
            if (value.empty() || value == "." || value == "..")
                return false;
            return std::all_of(value.begin(), value.end(), [](unsigned char value)
            {
                return std::isalnum(value) || value == '_' || value == '-';
            });
        }

        bool ParseRelativeUri(const WString &uri, String &domain, String &relative)
        {
            const String text = ToChar(uri);
            const size_t separator = text.find("://");
            if (separator == String::npos)
                return false;
            domain = StringUtils::ToLowerAscii(text.substr(0u, separator));
            relative = PathUtils::FormatFilePath(PathUtils::ToUtf8(PathUtils::FromUtf8(text.substr(separator + 3u))));
            return (domain == "engine" || domain == "project") &&
                   PackageManifestReader::IsSafeDataPath(relative);
        }

        String DataRelativePath(const String &domain, const String &relative)
        {
            return domain == "engine" ? "Engine/" + relative : "Project/" + relative;
        }

        String ManifestJson(const PackageManifest &manifest)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version"); writer.Uint(manifest._version);
            writer.Key("buildId"); WriteString(writer, manifest._build_id);
            if (!manifest._runtime_suite_id.empty())
            {
                writer.Key("runtimeSuiteId"); WriteString(writer, manifest._runtime_suite_id);
            }
            writer.Key("platform"); WriteString(writer, manifest._platform);
            writer.Key("startupSceneGuid"); WriteGuid(writer, manifest._startup_scene_guid);
            writer.Key("shaderAbiVersion"); writer.Uint(Render::kShaderAbiVersion);
            writer.Key("strictShaders"); writer.Bool(manifest._strict_shaders);
            const auto write_file = [&](const PackageFileRecord &file)
            {
                writer.StartObject();
                writer.Key("path"); WriteString(writer, file._path);
                writer.Key("role"); WriteString(writer, file._role);
                writer.Key("size"); writer.Uint64(file._size);
                writer.Key("hash"); WriteString(writer, file._hash);
                writer.EndObject();
            };
            writer.Key("shaders"); writer.StartArray();
            for (const auto &shader : manifest._shaders)
            {
                writer.StartObject();
                writer.Key("logicalPath"); WriteString(writer, shader._logical_path);
                writer.Key("metadataVersion"); writer.Uint(1);
                writer.Key("metadata"); write_file(shader._metadata);
                writer.Key("variants"); writer.StartArray();
                for (const auto &variant : shader._variants)
                {
                    writer.StartObject();
                    writer.Key("name"); WriteString(writer, variant._name);
                    writer.Key("type"); writer.Uint(variant._type);
                    writer.Key("index"); writer.Uint(variant._index);
                    writer.Key("variant"); writer.Uint(variant._variant);
                    writer.Key("artifactKey"); writer.Uint64(variant._artifact_key);
                    writer.Key("file"); write_file(variant._file);
                    writer.EndObject();
                }
                writer.EndArray();
                writer.EndObject();
            }
            writer.EndArray();
            if (manifest._has_pso_recipe)
            {
                writer.Key("psoRecipe");
                writer.StartObject();
                writer.Key("schemaVersion"); writer.Uint(Render::kPsoRecipeSchemaVersion);
                writer.Key("recordCount"); writer.Uint(manifest._pso_recipe._record_count);
                writer.Key("file"); write_file(manifest._pso_recipe._file);
                writer.EndObject();
            }
            writer.Key("assets"); writer.StartArray();
            for (const auto &asset : manifest._assets)
            {
                writer.StartObject();
                writer.Key("guid"); WriteGuid(writer, asset._guid);
                writer.Key("domain"); WriteString(writer, DomainName(asset._domain));
                writer.Key("type"); WriteString(writer, asset._type);
                writer.Key("logicalPath"); WriteString(writer, ToChar(asset._logical_path));
                writer.Key("payload"); WriteString(writer, asset._payload);
                writer.Key("size"); writer.Uint64(asset._size);
                writer.Key("hash"); WriteString(writer, asset._hash);
                writer.Key("format"); WriteString(writer, asset._format);
                if (!asset._cook_key.empty())
                {
                    writer.Key("cookKey"); WriteString(writer, asset._cook_key);
                }
                if (asset._has_artifact_key)
                {
                    writer.Key("artifactKey");
                    writer.StartObject();
                    writer.Key("sourceHash"); writer.Uint64(asset._artifact_key._source_hash);
                    writer.Key("importSettingHash"); writer.Uint64(asset._artifact_key._import_setting_hash);
                    writer.Key("dependencyHash"); writer.Uint64(asset._artifact_key._dependency_hash);
                    writer.Key("importerVersion"); writer.Uint(asset._artifact_key._importer_version);
                    writer.Key("artifactVersion"); writer.Uint(asset._artifact_key._artifact_version);
                    writer.EndObject();
                }
                writer.Key("files"); writer.StartArray();
                for (const auto &file : asset._files)
                {
                    writer.StartObject();
                    writer.Key("path"); WriteString(writer, file._path);
                    writer.Key("role"); WriteString(writer, file._role);
                    writer.Key("size"); writer.Uint64(file._size);
                    writer.Key("hash"); WriteString(writer, file._hash);
                    writer.EndObject();
                }
                writer.EndArray();
                writer.EndObject();
            }
            writer.EndArray();
            writer.Key("subAssets"); writer.StartArray();
            for (const auto &sub_asset : manifest._sub_assets)
            {
                writer.StartObject();
                writer.Key("guid"); WriteGuid(writer, sub_asset._guid);
                writer.Key("ownerGuid"); WriteGuid(writer, sub_asset._owner_guid);
                writer.Key("type"); WriteString(writer, sub_asset._type);
                writer.Key("selector"); WriteString(writer, sub_asset._selector);
                writer.EndObject();
            }
            writer.EndArray();
            writer.Key("runtimeSupportFiles"); writer.StartArray();
            for (const auto &file : manifest._runtime_support_files)
            {
                writer.StartObject();
                writer.Key("path"); WriteString(writer, file._path);
                writer.Key("role"); WriteString(writer, file._role);
                writer.Key("size"); writer.Uint64(file._size);
                writer.Key("hash"); WriteString(writer, file._hash);
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return buffer.GetString();
        }

        String StagePlanJson(const Vector<StageItem> &items, bool include_sources)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version"); writer.Uint(1u);
            writer.Key("files"); writer.StartArray();
            for (const auto &item : items)
            {
                writer.StartObject();
                if (include_sources) { writer.Key("source"); WriteString(writer, ToChar(item._source)); }
                writer.Key("destination"); WriteString(writer, item._path);
                writer.Key("role"); WriteString(writer, item._role);
                writer.Key("assetGuid"); WriteGuid(writer, item._asset_guid);
                writer.Key("reason"); WriteString(writer, item._reason);
                writer.Key("status"); WriteString(writer, item._status);
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return buffer.GetString();
        }

        bool AddCopy(PackageBuildResult &result, Vector<StageItem> &items, std::map<String, size_t> &destinations,
                     const WString &source, const String &destination, const String &role, const Guid &asset_guid,
                     const String &reason)
        {
            if (!PackageManifestReader::IsSafeDataPath(destination))
            {
                AddDiagnostic(result, "INVALID_PAYLOAD_PATH", source, "Staged destination is not a safe Data-relative path");
                return false;
            }
            std::error_code error;
            if (!fs::is_regular_file(fs::path(source), error) || error)
            {
                AddDiagnostic(result, "MISSING_PAYLOAD", source, "Required package file does not exist");
                return false;
            }
            const String key = StringUtils::ToLowerAscii(destination);
            auto existing = destinations.find(key);
            if (existing != destinations.end())
            {
                if (NormalizePath(items[existing->second]._source) != NormalizePath(source))
                {
                    AddDiagnostic(result, "PAYLOAD_COLLISION", source, "Two source files map to the same package path");
                    return false;
                }
                return true;
            }
            destinations.emplace(key, items.size());
            items.push_back(StageItem{NormalizePath(source), destination, role, asset_guid, reason, "copied"});
            return true;
        }

        bool StageItems(PackageBuildResult &result, const Vector<StageItem> &items, const fs::path &stage_root)
        {
            for (const auto &item : items)
            {
                const bool package_root_file = item._role == "runtime_binary" || item._role == "runtime_config" || item._role == "runtime_suite";
                const fs::path destination = stage_root /
                    (package_root_file ? fs::path{} : fs::path(L"Data")) / fs::path(ToWChar(item._path));
                std::error_code error;
                fs::create_directories(destination.parent_path(), error);
                if (error)
                {
                    AddDiagnostic(result, "STAGE_DIRECTORY_FAILED", destination.wstring(), error.message());
                    return false;
                }
                fs::copy_file(fs::path(item._source), destination, fs::copy_options::overwrite_existing, error);
                if (error)
                {
                    AddDiagnostic(result, "STAGE_COPY_FAILED", item._source, error.message());
                    return false;
                }
            }
            return true;
        }

        bool FindAsset(const BuildGraphResult &graph, const WString &logical_path, Guid &guid)
        {
            for (const auto &node : graph._nodes)
            {
                if (node._logical_path == logical_path)
                {
                    guid = node._guid;
                    return true;
                }
            }
            return false;
        }

        bool AddRuntimeSupport(PackageBuildResult &result, Vector<StageItem> &items, std::map<String, size_t> &destinations,
                               const WString &engine_root, const std::set<String> &cooked_runtime_inputs, bool strict_shaders)
        {
            for (const char *relative : kRuntimeInitializationFiles)
            {
                if (cooked_runtime_inputs.contains(StringUtils::ToLowerAscii(relative)))
                    continue;
                const fs::path source = fs::path(engine_root) / relative;
                if (!AddCopy(result, items, destinations, source.wstring(), String("Engine/") + relative,
                             "runtime_support", Guid::EmptyGuid(), "ResourceMgr runtime initialization"))
                    return false;
            }
            if (strict_shaders)
                return true;
            const fs::path shader_root = fs::path(engine_root) / L"Shaders";
            std::error_code error;
            if (fs::exists(shader_root, error))
            {
                for (const auto &entry : fs::recursive_directory_iterator(shader_root, error))
                {
                    if (error)
                        break;
                    if (!entry.is_regular_file())
                        continue;
                    const String relative = entry.path().lexically_relative(shader_root).generic_string();
                    if (relative.empty() || !AddCopy(result, items, destinations, entry.path().wstring(), "Engine/Shaders/" + relative,
                                          "runtime_support", Guid::EmptyGuid(), "engine shader runtime support"))
                        return false;
                }
            }
            // Shader interop headers come from the validated runtime suite, including in strict packages.
            return true;
        }

        bool AddRuntimeShaderCookRoots(BuildGraphResult &graph, const WString &engine_root, PackageBuildResult &result)
        {
            if (graph._profile._shader_policy != "strict") return true;
            const fs::path shader_root = fs::path(engine_root) / L"Shaders";
            if (!fs::is_directory(shader_root)) return true;
            Vector<fs::path> documents;
            for (const auto &entry : fs::recursive_directory_iterator(shader_root))
                if (entry.is_regular_file() && entry.path().extension() == L".alasset") documents.push_back(entry.path());
            std::sort(documents.begin(), documents.end());
            for (const auto &path : documents)
            {
                JsonDocument document;
                if (!ReadJson(path.wstring(), document) || !document.IsObject() || !document.HasMember("_header")) continue;
                AssetDocumentHeader header;
                if (!LoadAssetDocumentHeader(path.wstring(), header)) continue;
                const String type = header._asset_type;
                if (!type.ends_with("::Shader") && !type.ends_with("::ComputeShader") && !type.ends_with("::RayTracingShader")) continue;
                if (!document.HasMember("_file") || !document["_file"].IsString() || !PackageManifestReader::IsSafeDataPath(document["_file"].GetString()))
                {
                    AddDiagnostic(result, "INVALID_RUNTIME_SHADER_SOURCE", path.wstring(), "Runtime Shader document requires a safe relative source identity");
                    return false;
                }
                const Guid guid(header._guid);
                const WString logical_path = L"engine://" + path.lexically_relative(engine_root).generic_wstring();
                const auto existing = std::find_if(graph._nodes.begin(), graph._nodes.end(), [&guid](const auto &node) { return node._guid == guid; });
                if (existing != graph._nodes.end())
                {
                    if (existing->_logical_path != logical_path || existing->_type != type)
                    {
                        AddDiagnostic(result, "RUNTIME_SHADER_GUID_CONFLICT", path.wstring(), "Runtime Shader GUID conflicts with another asset");
                        return false;
                    }
                    continue;
                }
                BuildAssetNode &node = graph._nodes.emplace_back();
                node._guid = guid;
                node._domain = EAssetDomain::kEngine;
                node._type = type;
                node._logical_path = logical_path;
                node._build_inputs.push_back(ToWChar(document["_file"].GetString()));
            }
            graph._stats._asset_count = static_cast<u32>(graph._nodes.size());
            return true;
        }

        bool AddRuntimeMeshCookRoots(BuildGraphResult &graph, const WString &engine_root,
                                     PackageBuildResult &result)
        {
            for (const char *runtime_file : kRuntimeInitializationFiles)
            {
                const String relative_path(runtime_file);
                if (!relative_path.starts_with("Meshs/src_res/") || !relative_path.ends_with(".alasset"))
                    continue;

                const WString source_path = NormalizePath((fs::path(engine_root) / ToWChar(relative_path)).wstring());
                AssetDocumentHeader header;
                JsonDocument document;
                if (!LoadAssetDocumentHeader(source_path, header) || !ReadJson(source_path, document) ||
                    !document.IsObject() || !document.HasMember("_file") || !document["_file"].IsString())
                    continue;

                const Guid guid(header._guid);
                const String type = header._asset_type;
                if (guid.IsEmpty() || (!type.ends_with("::Mesh") && !type.ends_with("::SkeletonMesh")))
                    continue;

                const WString logical_path = L"engine://" + ToWChar(relative_path);
                const auto existing = std::find_if(graph._nodes.begin(), graph._nodes.end(),
                                                   [&guid](const BuildAssetNode &node) { return node._guid == guid; });
                if (existing != graph._nodes.end())
                {
                    if (existing->_logical_path != logical_path || existing->_type != type)
                    {
                        AddDiagnostic(result, "RUNTIME_MESH_GUID_CONFLICT", source_path,
                                      "Runtime mesh GUID conflicts with a different build graph asset");
                        return false;
                    }
                    continue;
                }

                const String input = document["_file"].GetString();
                if (!PackageManifestReader::IsSafeDataPath(input))
                    continue;
                BuildAssetNode &node = graph._nodes.emplace_back();
                node._guid = guid;
                node._domain = EAssetDomain::kEngine;
                node._type = type;
                node._logical_path = logical_path;
                node._build_inputs.emplace_back(ToWChar(input));
            }
            graph._stats._asset_count = static_cast<u32>(graph._nodes.size());
            return true;
        }
    }

    bool PackageManifestReader::IsSafeDataPath(const String &relative_path)
    {
        if (relative_path.empty() || relative_path.find("://") != String::npos)
            return false;
        const fs::path path(ToWChar(relative_path));
        if (path.is_absolute() || path.has_root_name() || path.has_root_directory())
            return false;
        for (const auto &part : path)
        {
            if (part == L".." || part == L".")
                return false;
        }
        return true;
    }

    String PackageManifestReader::HashFile(const WString &path, u64 *size)
    {
        if (size != nullptr) *size = 0u;
        std::ifstream input(fs::path(path), std::ios::binary);
        if (!input)
            return {};
        u64 hash = Hash::kFnv1a64OffsetBasis;
        u64 total = 0u;
        char buffer[64 * 1024];
        while (input.read(buffer, sizeof(buffer)) || input.gcount() > 0)
        {
            const std::streamsize count = input.gcount();
            total += static_cast<u64>(count);
            hash = Hash::Fnv1a64(buffer, static_cast<size_t>(count), hash);
        }
        if (input.bad()) return {};
        if (size != nullptr)
            *size = total;
        return std::format("fnv1a64:{:016x}", hash);
    }

    WString PackageManifestReader::ResolveDataPath(const WString &data_root, const String &relative_path)
    {
        if (!IsSafeDataPath(relative_path))
            return {};
        const fs::path root = fs::path(NormalizePath(data_root));
        const fs::path path = root / fs::path(ToWChar(relative_path));
        std::error_code error;
        const fs::path canonical_root = fs::weakly_canonical(root, error);
        const fs::path canonical_path = fs::weakly_canonical(path, error);
        if (error || !IsWithin(canonical_root, canonical_path))
            return {};
        return NormalizePath(canonical_path.wstring());
    }

    bool PackageManifestReader::Load(const WString &manifest_path, const WString &data_root,
                                     PackageManifest &manifest, String &error, bool allow_invalid_optional_recipe)
    {
        return Load(manifest_path, data_root, manifest, error, EPackageManifestValidationMode::kStrict,
                    allow_invalid_optional_recipe);
    }

    bool PackageManifestReader::Load(const WString &manifest_path, const WString &data_root,
                                     PackageManifest &manifest, String &error,
                                     EPackageManifestValidationMode validation_mode,
                                     bool allow_invalid_optional_recipe)
    {
        error.clear();
        TimeMgr load_stage_timer;
        load_stage_timer.MarkLocal();
        auto log_load_stage = [&](const char *stage)
        {
            LOG_INFO("[StartupTiming] PackageManifest stage={} ms={}", stage,
                     load_stage_timer.GetElapsedSinceLastLocalMark());
            load_stage_timer.MarkLocal();
        };
        JsonDocument document;
        if (!ReadJson(manifest_path, document) || !document.IsObject())
        {
            error = "manifest is missing or malformed";
            return false;
        }
        log_load_stage("json_read");
        if (!document.HasMember("version") || !document["version"].IsUint() || document["version"].GetUint() != 1u ||
            !document.HasMember("buildId") || !document["buildId"].IsString() ||
            !document.HasMember("platform") || !document["platform"].IsString() ||
            !document.HasMember("startupSceneGuid") || !document["startupSceneGuid"].IsString() ||
            !document.HasMember("assets") || !document["assets"].IsArray())
        {
            error = "manifest header or assets array is invalid";
            return false;
        }
        log_load_stage("header");

        manifest = {};
        manifest._build_id = String(document["buildId"].GetString(), document["buildId"].GetStringLength());
        if (document.HasMember("runtimeSuiteId"))
        {
            if (!document["runtimeSuiteId"].IsString())
            {
                error = "invalid runtimeSuiteId";
                return false;
            }
            manifest._runtime_suite_id = String(document["runtimeSuiteId"].GetString(), document["runtimeSuiteId"].GetStringLength());
        }
        manifest._platform = String(document["platform"].GetString(), document["platform"].GetStringLength());
        manifest._startup_scene_guid = Guid(String(document["startupSceneGuid"].GetString(),
                                                    document["startupSceneGuid"].GetStringLength()));
        if (manifest._startup_scene_guid.IsEmpty())
        {
            error = "manifest startupSceneGuid is invalid";
            return false;
        }

        std::set<Guid> guids;
        std::set<String> paths;
        u32 validated_file_count = 0u;
        auto read_file = [&](const JsonValue &value, PackageFileRecord &file) -> bool
        {
            if (!value.IsObject() || !value.HasMember("path") || !value["path"].IsString() ||
                !value.HasMember("size") || !value["size"].IsUint64() || !value.HasMember("hash") ||
                !value["hash"].IsString())
                return false;
            file._path = String(value["path"].GetString(), value["path"].GetStringLength());
            const WString resolved_path = ResolveDataPath(data_root, file._path);
            if (!IsSafeDataPath(file._path) || resolved_path.empty())
                return false;
            file._role = value.HasMember("role") && value["role"].IsString()
                ? String(value["role"].GetString(), value["role"].GetStringLength()) : "payload";
            file._size = value["size"].GetUint64();
                file._hash = String(value["hash"].GetString(), value["hash"].GetStringLength());
            std::error_code file_error;
            const bool valid = validation_mode == EPackageManifestValidationMode::kRuntimeFast
                ? fs::is_regular_file(fs::path(resolved_path), file_error) && !file_error
                : [&]()
                {
                    u64 actual_size = 0u;
                    return HashFile(resolved_path, &actual_size) == file._hash && actual_size == file._size;
                }();
            if (valid)
                ++validated_file_count;
            return valid;
        };

        if (document.HasMember("strictShaders"))
        {
            if (!document["strictShaders"].IsBool()) { error = "invalid strictShaders"; return false; }
            manifest._strict_shaders = document["strictShaders"].GetBool();
        }
        if (manifest._strict_shaders && (!document.HasMember("shaderAbiVersion") || !document["shaderAbiVersion"].IsUint() ||
            document["shaderAbiVersion"].GetUint() != Render::kShaderAbiVersion))
        { error = "shader ABI mismatch"; return false; }
        if (manifest._strict_shaders && (!document.HasMember("shaders") || !document["shaders"].IsArray() || document["shaders"].Empty()))
        { error = "strict package requires shader manifest"; return false; }
        if (document.HasMember("shaders"))
        {
            if (!document["shaders"].IsArray()) { error = "invalid shader manifest"; return false; }
            std::set<String> shader_paths;
            for (const auto &value : document["shaders"].GetArray())
            {
                PackageShaderRecord shader;
                if (!value.IsObject() || !value.HasMember("logicalPath") || !value["logicalPath"].IsString() ||
                    !value.HasMember("metadataVersion") || !value["metadataVersion"].IsUint() || value["metadataVersion"].GetUint() != 1 ||
                    !value.HasMember("metadata") || !read_file(value["metadata"], shader._metadata) ||
                    !value.HasMember("variants") || !value["variants"].IsArray() || value["variants"].Empty())
                { error = "invalid shader metadata entry"; return false; }
                shader._logical_path = value["logicalPath"].GetString();
                String domain, relative;
                if (!ParseRelativeUri(ToWChar(shader._logical_path), domain, relative) || !shader_paths.insert(StringUtils::ToLowerAscii(shader._logical_path)).second)
                { error = "invalid or duplicate shader logical path"; return false; }
                std::set<String> variant_ids;
                for (const auto &entry : value["variants"].GetArray())
                {
                    PackageShaderVariant variant;
                    if (!entry.IsObject() || !entry.HasMember("name") || !entry["name"].IsString() ||
                        !entry.HasMember("type") || !entry["type"].IsUint() || entry["type"].GetUint() > 2 ||
                        !entry.HasMember("index") || !entry["index"].IsUint() || entry["index"].GetUint() > 65535 ||
                        !entry.HasMember("variant") || !entry["variant"].IsUint() ||
                        !entry.HasMember("artifactKey") || !entry["artifactKey"].IsUint64() ||
                        !entry.HasMember("file") || !read_file(entry["file"], variant._file))
                    { error = "invalid shader variant entry"; return false; }
                    variant._name = entry["name"].GetString();
                    variant._type = entry["type"].GetUint();
                    variant._index = entry["index"].GetUint();
                    variant._variant = entry["variant"].GetUint();
                    variant._artifact_key = entry["artifactKey"].GetUint64();
                    const String identity = std::to_string(variant._type) + ":" + std::to_string(variant._index) + ":" +
                        variant._name + ":" + std::to_string(variant._variant);
                    if (!variant_ids.insert(identity).second) { error = "duplicate shader variant"; return false; }
                    shader._variants.push_back(std::move(variant));
                }
                std::set<String> declared_variants, indexed_variants;
                std::ifstream metadata(fs::path(ResolveDataPath(data_root, shader._metadata._path)), std::ios::binary);
                String metadata_line;
                while (std::getline(metadata, metadata_line))
                    if (metadata_line.starts_with("//cooked_variant ")) declared_variants.insert(metadata_line);
                for (const auto &variant : shader._variants)
                    indexed_variants.insert(std::format("//cooked_variant {}:{}:{}:{}:{}", variant._type, variant._index,
                        variant._name, variant._variant, variant._artifact_key));
                if (declared_variants != indexed_variants)
                {
                    error = "PACKAGE_SHADER_VARIANT_CATALOG_MISMATCH: " + shader._logical_path;
                    return false;
                }
                manifest._shaders.push_back(std::move(shader));
            }
        }
        LOG_INFO("[StartupTiming] PackageManifest stage=shader_catalog ms={} files={} shaders={}",
                 load_stage_timer.GetElapsedSinceLastLocalMark(), validated_file_count, manifest._shaders.size());
        load_stage_timer.MarkLocal();
        if (document.HasMember("psoRecipe"))
        {
            String recipe_error;
            const auto load_recipe = [&]()
            {
                const auto &value = document["psoRecipe"];
                if (!value.IsObject() || !value.HasMember("schemaVersion") || !value["schemaVersion"].IsUint() ||
                    value["schemaVersion"].GetUint() != Render::kPsoRecipeSchemaVersion ||
                    !value.HasMember("recordCount") || !value["recordCount"].IsUint() ||
                    !value.HasMember("file") || !value["file"].IsObject())
                {
                    recipe_error = "invalid PSO Recipe manifest entry";
                    return false;
                }
                PackagePsoRecipeRecord recipe;
                recipe._record_count = value["recordCount"].GetUint();
                if (!read_file(value["file"], recipe._file))
                {
                    recipe_error = "invalid PSO Recipe payload entry";
                    return false;
                }
                Vector<std::uint8_t> bytes;
                Render::PsoRecipeSet recipes;
                if (recipe._file._size > Render::kPsoRecipeMaxFileBytes ||
                    !ReadBinary(ResolveDataPath(data_root, recipe._file._path), bytes) ||
                    !Render::DeserializePsoRecipeSet(bytes, recipes, &recipe_error) ||
                    recipe._record_count != recipes._records.size())
                {
                    recipe_error = "invalid PSO Recipe payload: " + recipe_error;
                    return false;
                }
                manifest._has_pso_recipe = true;
                manifest._pso_recipe = std::move(recipe);
                return true;
            };
            if (!load_recipe())
            {
                if (!allow_invalid_optional_recipe)
                {
                    error = recipe_error;
                    return false;
                }
                manifest._pso_recipe_warning = recipe_error;
            }
        }
        LOG_INFO("[StartupTiming] PackageManifest stage=pso_recipe ms={} files={} has_recipe={}",
                 load_stage_timer.GetElapsedSinceLastLocalMark(), validated_file_count, manifest._has_pso_recipe);
        load_stage_timer.MarkLocal();
        for (const auto &value : document["assets"].GetArray())
        {
            if (!value.IsObject() || !value.HasMember("guid") || !value["guid"].IsString() ||
                !value.HasMember("type") || !value["type"].IsString() || !value.HasMember("logicalPath") ||
                !value["logicalPath"].IsString() || !value.HasMember("payload") || !value["payload"].IsString() ||
                !value.HasMember("size") || !value["size"].IsUint64() || !value.HasMember("hash") ||
                !value["hash"].IsString() || !value.HasMember("files") || !value["files"].IsArray())
            {
                error = "manifest asset entry is invalid";
                return false;
            }
            PackageAssetRecord asset;
            asset._guid = Guid(String(value["guid"].GetString(), value["guid"].GetStringLength()));
            asset._type = String(value["type"].GetString(), value["type"].GetStringLength());
            asset._logical_path = ToWChar(String(value["logicalPath"].GetString(), value["logicalPath"].GetStringLength()));
            asset._payload = String(value["payload"].GetString(), value["payload"].GetStringLength());
            asset._size = value["size"].GetUint64();
            asset._hash = String(value["hash"].GetString(), value["hash"].GetStringLength());
            if (asset._guid.IsEmpty() || !IsSafeDataPath(asset._payload) ||
                !ResolveDataPath(data_root, asset._payload).size() || !guids.emplace(asset._guid).second ||
                !paths.emplace(StringUtils::ToLowerAscii(asset._payload)).second)
            {
                error = "manifest contains an invalid or duplicate asset path/GUID";
                return false;
            }
            if (value.HasMember("domain") && value["domain"].IsString())
            {
                const String domain(value["domain"].GetString(), value["domain"].GetStringLength());
                asset._domain = domain == "engine" ? EAssetDomain::kEngine : EAssetDomain::kProject;
            }
            if (value.HasMember("format") && value["format"].IsString())
                asset._format = String(value["format"].GetString(), value["format"].GetStringLength());
            if (value.HasMember("cookKey") && value["cookKey"].IsString())
                asset._cook_key = String(value["cookKey"].GetString(), value["cookKey"].GetStringLength());
            if (value.HasMember("artifactKey") && value["artifactKey"].IsObject())
            {
                const auto &key = value["artifactKey"];
                if (!key.HasMember("sourceHash") || !key["sourceHash"].IsUint64() ||
                    !key.HasMember("importSettingHash") || !key["importSettingHash"].IsUint64() ||
                    !key.HasMember("dependencyHash") || !key["dependencyHash"].IsUint64() ||
                    !key.HasMember("importerVersion") || !key["importerVersion"].IsUint() ||
                    !key.HasMember("artifactVersion") || !key["artifactVersion"].IsUint())
                {
                    error = "manifest artifact key is invalid";
                    return false;
                }
                asset._artifact_key._source_hash = key["sourceHash"].GetUint64();
                asset._artifact_key._import_setting_hash = key["importSettingHash"].GetUint64();
                asset._artifact_key._dependency_hash = key["dependencyHash"].GetUint64();
                asset._artifact_key._importer_version = key["importerVersion"].GetUint();
                asset._artifact_key._artifact_version = key["artifactVersion"].GetUint();
                asset._has_artifact_key = true;
            }
            for (const auto &file_value : value["files"].GetArray())
            {
                PackageFileRecord file;
                if (!read_file(file_value, file))
                {
                    error = "manifest asset file entry is invalid";
                    return false;
                }
                asset._files.emplace_back(std::move(file));
            }
            manifest._assets.emplace_back(std::move(asset));
        }
        LOG_INFO("[StartupTiming] PackageManifest stage=asset_records ms={} assets={} files={}",
                 load_stage_timer.GetElapsedSinceLastLocalMark(), manifest._assets.size(), validated_file_count);
        load_stage_timer.MarkLocal();
        if (document.HasMember("subAssets") && document["subAssets"].IsArray())
        {
            for (const auto &value : document["subAssets"].GetArray())
            {
                if (!value.IsObject() || !value.HasMember("guid") || !value["guid"].IsString() ||
                    !value.HasMember("ownerGuid") || !value["ownerGuid"].IsString() ||
                    !value.HasMember("type") || !value["type"].IsString())
                {
                    error = "manifest sub-asset entry is invalid";
                    return false;
                }
                PackageSubAssetRecord sub_asset;
                sub_asset._guid = Guid(String(value["guid"].GetString(), value["guid"].GetStringLength()));
                sub_asset._owner_guid = Guid(String(value["ownerGuid"].GetString(), value["ownerGuid"].GetStringLength()));
                sub_asset._type = String(value["type"].GetString(), value["type"].GetStringLength());
                if (value.HasMember("selector") && value["selector"].IsString())
                    sub_asset._selector = String(value["selector"].GetString(), value["selector"].GetStringLength());
                if (sub_asset._guid.IsEmpty() || sub_asset._owner_guid.IsEmpty() || !guids.emplace(sub_asset._guid).second)
                {
                    error = "manifest contains an invalid or duplicate sub-asset GUID";
                    return false;
                }
                manifest._sub_assets.emplace_back(std::move(sub_asset));
            }
        }
        LOG_INFO("[StartupTiming] PackageManifest stage=sub_assets ms={} count={}",
                 load_stage_timer.GetElapsedSinceLastLocalMark(), manifest._sub_assets.size());
        load_stage_timer.MarkLocal();
        if (manifest._strict_shaders)
        {
            for (const auto &asset : manifest._assets)
            {
                const bool is_ray = asset._type.ends_with("::RayTracingShader");
                const bool is_compute = asset._type.ends_with("::ComputeShader");
                if (!is_ray && !is_compute && !asset._type.ends_with("::Shader")) continue;
                JsonDocument shader_document;
                String domain, relative_document;
                if (!ReadJson(ResolveDataPath(data_root, asset._payload), shader_document) || !shader_document.IsObject() ||
                    !shader_document.HasMember("_file") || !shader_document["_file"].IsString() ||
                    !ParseRelativeUri(asset._logical_path, domain, relative_document))
                { error = "invalid packaged Shader document"; return false; }
                const String input_text(shader_document["_file"].GetString(), shader_document["_file"].GetStringLength());
                const bool has_source_uri = input_text.find("://") != String::npos;
                String source_uri = input_text;
                if (!has_source_uri)
                {
                    fs::path input;
                    if (!PathUtils::TryPathFromUtf8(input_text, input) || input.is_absolute() || input.has_root_name() || input.has_root_directory())
                    {
                        error = "PACKAGE_SHADER_KEY_MISSING: invalid source path";
                        return false;
                    }
                    source_uri = domain + "://" + PathUtils::FormatFilePath(
                        PathUtils::ToUtf8(PathUtils::FromUtf8(relative_document).parent_path() / input));
                }
                String normalized_uri, logical_source;
                if (!AssetSystem::TryNormalizeAssetUri(source_uri, normalized_uri) ||
                    !PathUtils::NormalizeLogicalAssetUri(normalized_uri, logical_source) ||
                    (!logical_source.starts_with("engine://") && !logical_source.starts_with("project://")))
                {
                    error = "PACKAGE_SHADER_KEY_MISSING: invalid source URI";
                    return false;
                }
                logical_source = StringUtils::ToLowerAscii(logical_source);
                const String relative_source = logical_source.substr(logical_source.find("://") + 3u);
                const u32 expected_type = is_ray ? 2u : is_compute ? 1u : 0u;
                const auto shader = std::find_if(manifest._shaders.begin(), manifest._shaders.end(),
                    [&](const auto &record) { return StringUtils::ToLowerAscii(record._logical_path) == logical_source; });
                if (!IsSafeDataPath(relative_source) || shader == manifest._shaders.end() ||
                    std::none_of(shader->_variants.begin(), shader->_variants.end(),
                        [&](const auto &variant) { return variant._type == expected_type; }))
                { error = "PACKAGE_SHADER_KEY_MISSING: " + logical_source; return false; }
            }
        }
        LOG_INFO("[StartupTiming] PackageManifest stage=strict_shader_links ms={} assets={}",
                 load_stage_timer.GetElapsedSinceLastLocalMark(), manifest._assets.size());
        load_stage_timer.MarkLocal();
        if (document.HasMember("runtimeSupportFiles") && document["runtimeSupportFiles"].IsArray())
        {
            for (const auto &value : document["runtimeSupportFiles"].GetArray())
            {
                PackageFileRecord file;
                if (!read_file(value, file))
                {
                    error = "manifest runtime support file entry is invalid";
                    return false;
                }
                manifest._runtime_support_files.emplace_back(std::move(file));
            }
        }
        LOG_INFO("[StartupTiming] PackageManifest stage=runtime_support ms={} files={} validated_files={}",
                 load_stage_timer.GetElapsedSinceLastLocalMark(), manifest._runtime_support_files.size(),
                 validated_file_count);
        return true;
    }

    PackageBuildResult PackageBuilder::Execute(const PackageBuildRequest &request)
    {
        PackageBuildResult result;
        const String build_id = request._build_id.empty()
            ? "local-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())
            : request._build_id;
        ReportProgress(request, "Validate", 0u, 1u, "Validating package request");
        if (IsCanceled(request))
        {
            AddDiagnostic(result, "BUILD_CANCELED", {}, "Package build was canceled");
            return result;
        }
        BuildGraphRequest graph_request;
        graph_request._project_file_path = request._project_file_path;
        graph_request._profile_name = request._profile_name;
        graph_request._engine_asset_root = request._engine_asset_root;
        BuildGraphResult graph = BuildAssetGraphCollector::Collect(graph_request);
        result._diagnostics = graph._diagnostics;
        result._asset_count = graph._stats._asset_count;
        for (const auto &diagnostic : graph._diagnostics)
            if (request._reporter != nullptr)
                request._reporter->OnDiagnostic(diagnostic);
        ReportProgress(request, "Collect", graph._success ? 1u : 0u, 1u,
                       graph._success ? "Asset graph collected" : "Asset graph failed");
        if (!graph._success)
            return result;
        if (!AddRuntimeMeshCookRoots(graph, request._engine_asset_root, result) ||
            !AddRuntimeShaderCookRoots(graph, request._engine_asset_root, result))
            return result;
        result._asset_count = graph._stats._asset_count;

        Project project;
        if (!project.Load(request._project_file_path))
        {
            AddDiagnostic(result, "INVALID_PROJECT", request._project_file_path, "Project descriptor could not be loaded");
            return result;
        }
        if (request._player_path.empty() || request._engine_asset_root.empty())
        {
            AddDiagnostic(result, "INVALID_PACKAGE_REQUEST", request._project_file_path,
                          "Player path and engine asset root are required");
            return result;
        }

        const fs::path player_source = fs::absolute(fs::path(request._player_path)).lexically_normal();
        const fs::path player_directory = player_source.parent_path();
        const fs::path suite_record = player_directory / L"RuntimeSuite.json";
        RuntimeSuite runtime_suite;
        String suite_error;
        if (!RuntimeSuiteReader::Load(suite_record.wstring(), runtime_suite, suite_error))
        {
            AddSuiteDiagnostic(result, suite_record, suite_error);
            return result;
        }
        if (StringUtils::ToLowerAscii(player_source.filename().generic_string()) != StringUtils::ToLowerAscii(runtime_suite._player_path))
        {
            AddDiagnostic(result, "RUNTIME_SUITE_PLAYER_MISMATCH", player_source.wstring(), "--player does not name the Player in RuntimeSuite.json");
            return result;
        }
        const bool debug_suite = runtime_suite._configuration == "Debug";
        const bool debug_profile = graph._profile._configuration != "release";
        if (debug_suite != debug_profile)
        {
            AddDiagnostic(result, "RUNTIME_SUITE_CONFIGURATION_MISMATCH", suite_record.wstring(), "Build profile and runtime suite configuration differ");
            return result;
        }

        CookRequest cook_request;
        cook_request._project_asset_root = project.AssetDirectory();
        cook_request._engine_asset_root = request._engine_asset_root;
        cook_request._project_library_root = project.LibraryDirectory();
        cook_request._intermediate_root = project.IntermediateDirectory();
        cook_request._platform = graph._profile._platform;
        cook_request._configuration = graph._profile._configuration;
        cook_request._force_rebuild = request._force_rebuild;
        ReportProgress(request, "Cook", 0u, graph._nodes.size(), "Cooking assets");
        const CookResult cook = CookPipeline::Execute(graph, cook_request);
        result._cook_cache_hit_count = cook._stats._cache_hit_count;
        result._cook_rebuilt_count = cook._stats._rebuilt_count;
        result._cook_compatibility_count = cook._stats._compatibility_count;
        result._cook_report_path = cook._report_path;
        result._diagnostics.insert(result._diagnostics.end(), cook._diagnostics.begin(), cook._diagnostics.end());
        for (const auto &diagnostic : cook._diagnostics)
            if (request._reporter != nullptr)
                request._reporter->OnDiagnostic(diagnostic);
        ReportProgress(request, "Cook", cook._stats._cache_hit_count + cook._stats._rebuilt_count,
                       graph._nodes.size(), cook._success ? "Cook completed" : "Cook failed");
        if (!cook._success)
            return result;
        std::map<Guid, const CookAssetRecord *> cook_records;
        for (const auto &record : cook._records)
            cook_records.emplace(record._guid, &record);

        const String profile_segment = request._profile_name;
        if (!SafeSegment(profile_segment))
        {
            AddDiagnostic(result, "INVALID_PROFILE_PATH", request._project_file_path,
                          "Profile name contains characters unsafe for a package directory");
            return result;
        }
        const fs::path package_path = fs::absolute(request._output_directory.empty()
            ? fs::path(project.BuildDirectory()) / L"Windows-x64" / fs::path(ToWChar(profile_segment))
            : fs::path(request._output_directory)).lexically_normal();
        const fs::path output_parent = package_path.parent_path();
        const fs::path stage_path = output_parent / fs::path(ToWChar(".stage-" + build_id));
        std::error_code error;
        if (fs::exists(stage_path, error) || error)
        {
            AddDiagnostic(result, "STAGE_ALREADY_EXISTS", stage_path.wstring(), "Generated staging directory already exists");
            return result;
        }
        if (IsCanceled(request))
        {
            AddDiagnostic(result, "BUILD_CANCELED", stage_path.wstring(), "Package build was canceled");
            std::error_code cleanup_error;
            fs::remove_all(stage_path, cleanup_error);
            return result;
        }
        fs::create_directories(output_parent, error);
        if (error)
        {
            AddDiagnostic(result, "OUTPUT_DIRECTORY_FAILED", output_parent.wstring(), error.message());
            return result;
        }

        Vector<StageItem> items;
        std::map<String, size_t> destinations;
        PackageManifest manifest;
        manifest._strict_shaders = graph._profile._shader_policy == "strict";
        manifest._build_id = build_id;
        manifest._runtime_suite_id = runtime_suite._suite_id;
        manifest._platform = graph._profile._platform;
        const WString startup_uri = graph._profile._startup_scene_override.empty()
            ? NormalizeStartupSceneUri(project.Descriptor()._startup_scene, project.Descriptor()._asset_directory)
            : graph._profile._startup_scene_override;
        if (!FindAsset(graph, startup_uri, manifest._startup_scene_guid))
        {
            AddDiagnostic(result, "STARTUP_SCENE_NOT_FOUND", startup_uri, "Startup scene is not present in the build graph");
            return result;
        }

        auto add_asset = [&](const BuildAssetNode &node) -> bool
        {
            String domain;
            String relative;
            if (!ParseRelativeUri(node._logical_path, domain, relative))
            {
                AddDiagnostic(result, "INVALID_ASSET_URI", node._logical_path, "Asset logical path is not packageable");
                return false;
            }
            const WString source_root = domain == "engine" ? request._engine_asset_root : project.AssetDirectory();
            const WString source = NormalizePath((fs::path(source_root) / fs::path(ToWChar(relative))).wstring());
            const String payload = DataRelativePath(domain, relative);
            if (!AddCopy(result, items, destinations, source, payload, "primary", node._guid, "BuildGraph package-required asset"))
                return false;
            PackageAssetRecord asset;
            asset._guid = node._guid;
            asset._domain = node._domain;
            asset._type = node._type;
            asset._logical_path = node._logical_path;
            asset._payload = payload;
            asset._size = 0u;
            asset._hash = PackageManifestReader::HashFile(source, &asset._size);
            asset._files.push_back(PackageFileRecord{payload, "primary", asset._size, asset._hash});
            const auto cook_iter = cook_records.find(node._guid);
            const CookAssetRecord *cook_record = cook_iter == cook_records.end() ? nullptr : cook_iter->second;
            if (cook_record != nullptr && cook_record->_is_cooked)
            {
                const String cooked_payload = domain == "engine"
                    ? "RuntimeArtifacts/Engine/" + relative + ".artifact"
                    : "Cooked/project/" + relative + ".artifact";
                if (!AddCopy(result, items, destinations, cook_record->_payload_path, cooked_payload, "cooked", node._guid,
                             "Validated typed DDC Artifact"))
                    return false;
                asset._format = CookFormatName(cook_record->_format);
                asset._cook_key = cook_record->_cook_key;
                asset._artifact_key = cook_record->_artifact_key;
                asset._has_artifact_key = cook_record->_has_artifact_key;
                u64 cooked_size = 0u;
                const String cooked_hash = PackageManifestReader::HashFile(cook_record->_payload_path, &cooked_size);
                asset._files.push_back(PackageFileRecord{cooked_payload, "cooked", cooked_size, cooked_hash});
            }
            for (const WString &input : node._build_inputs)
            {
                fs::path input_path(input);
                if (manifest._strict_shaders && (node._type.ends_with("::Shader") || node._type.ends_with("::ComputeShader") ||
                    node._type.ends_with("::RayTracingShader")))
                    continue;
                if (input_path.is_absolute() || input_path.has_root_name())
                {
                    AddDiagnostic(result, "INVALID_BUILD_INPUT", input, "External build input must be relative to the asset root");
                    return false;
                }
                fs::path candidate = (fs::path(source).parent_path() / input_path).lexically_normal();
                if (!fs::is_regular_file(candidate, error))
                    candidate = (fs::path(source_root) / input_path).lexically_normal();
                if (!fs::is_regular_file(candidate, error))
                {
                    AddDiagnostic(result, "MISSING_PAYLOAD", input, "Asset build input is missing from the package");
                    return false;
                }
                if (cook_record != nullptr && cook_record->_is_cooked &&
                    StringUtils::ToLower(candidate.extension().string()) != ".almesh")
                    continue;
                const fs::path relative_input = candidate.lexically_relative(fs::path(source_root));
                if (relative_input.empty() || relative_input.is_absolute() ||
                    std::any_of(relative_input.begin(), relative_input.end(), [](const fs::path &part)
                    {
                        return part == L"..";
                    }))
                {
                    AddDiagnostic(result, "INVALID_BUILD_INPUT", candidate.wstring(), "Build input escapes the asset root");
                    return false;
                }
                const String input_payload = DataRelativePath(domain, relative_input.generic_string());
                if (!AddCopy(result, items, destinations, candidate.wstring(), input_payload, "sidecar", node._guid,
                             "Asset document external source"))
                    return false;
                u64 input_size = 0u;
                const String input_hash = PackageManifestReader::HashFile(candidate.wstring(), &input_size);
                asset._files.push_back(PackageFileRecord{input_payload, "sidecar", input_size, input_hash});
            }
            manifest._assets.emplace_back(std::move(asset));
            for (const auto &embedded : node._embedded_materials)
                manifest._sub_assets.push_back(PackageSubAssetRecord{embedded._guid, node._guid, "Material", embedded._local_id});
            for (const Guid &sub_guid : node._sub_asset_guids)
            {
                const bool already_recorded = std::any_of(manifest._sub_assets.begin(), manifest._sub_assets.end(),
                                                          [&sub_guid](const PackageSubAssetRecord &record)
                                                          {
                                                              return record._guid == sub_guid;
                                                          });
                if (!already_recorded)
                    manifest._sub_assets.push_back(PackageSubAssetRecord{sub_guid, node._guid, "SubAsset", sub_guid.ToString()});
            }
            return true;
        };
        for (const auto &node : graph._nodes)
        {
            if (IsCanceled(request))
            {
                AddDiagnostic(result, "BUILD_CANCELED", stage_path.wstring(), "Package build was canceled");
                std::error_code cleanup_error;
                fs::remove_all(stage_path, cleanup_error);
                return result;
            }
            if (node._package_required && !add_asset(node))
                return result;
        }
        ReportProgress(request, "Stage", 0u, items.size(), "Staging package files");
        std::set<String> cooked_runtime_inputs;
        for (const auto &node : graph._nodes)
        {
            if (node._domain != EAssetDomain::kEngine ||
                (!node._type.ends_with("::Mesh") && !node._type.ends_with("::SkeletonMesh")))
                continue;
            const auto cook_iter = cook_records.find(node._guid);
            if (cook_iter == cook_records.end() || !cook_iter->second->_is_cooked)
                continue;
            String domain;
            String relative_document;
            if (!ParseRelativeUri(node._logical_path, domain, relative_document))
                continue;
            const fs::path document_path(ToWChar(relative_document));
            for (const WString &input : node._build_inputs)
            {
                if (StringUtils::ToLower(fs::path(input).extension().string()) != ".fbx")
                    continue;
                cooked_runtime_inputs.emplace(StringUtils::ToLowerAscii((document_path.parent_path() / fs::path(input)).generic_string()));
            }
        }
        if (!AddRuntimeSupport(result, items, destinations, request._engine_asset_root, cooked_runtime_inputs, manifest._strict_shaders))
            return result;
        for (const auto &item : items)
        {
            if (item._role != "runtime_support")
                continue;
            u64 size = 0u;
            const String hash = PackageManifestReader::HashFile(item._source, &size);
            manifest._runtime_support_files.push_back(PackageFileRecord{item._path, item._role, size, hash});
        }

        if (manifest._strict_shaders)
        {
            String shader_error;
            const fs::path shader_output = fs::path(project.IntermediateDirectory()) / L"Build" / ToWChar(build_id) / L"Shaders";
            if (!CookPackageShaders(request._engine_asset_root, project.AssetDirectory(), graph, shader_output.wstring(), manifest._shaders, shader_error, request._reporter, build_id))
            {
                AddDiagnostic(result, IsCanceled(request) ? "BUILD_CANCELED" : "SHADER_COOK_FAILED", {}, shader_error);
                return result;
            }
            for (const auto &shader : manifest._shaders)
            {
                Vector<PackageFileRecord> files{shader._metadata};
                for (const auto &variant : shader._variants) files.push_back(variant._file);
                for (const auto &file : files)
                {
                    manifest._runtime_support_files.push_back(file);
                    if (!AddCopy(result, items, destinations, (shader_output / ToWChar(file._path)).wstring(), file._path,
                        "runtime_support", Guid::EmptyGuid(), "Cooked shader artifact or metadata"))
                        return result;
                }
            }
        }
        const fs::path recipe_source = fs::path(project.LibraryDirectory()) / L"PSO/recipes.bin";
        const fs::path recipe_output = fs::path(project.IntermediateDirectory()) / L"Build" /
            ToWChar(build_id) / L"PSO/recipes.bin";
        if (!PreparePsoRecipe(recipe_source, recipe_output, manifest, result, manifest._pso_recipe,
                              request._engine_asset_root, project.AssetDirectory()))
            return result;
        manifest._has_pso_recipe = manifest._pso_recipe._record_count != 0u;
        if (manifest._has_pso_recipe &&
            !AddCopy(result, items, destinations, recipe_output.wstring(), manifest._pso_recipe._file._path,
                     "pso_recipe", Guid::EmptyGuid(), "Validated PSO Recipe artifact"))
            return result;
        result._cook_success = true;

        if (!AddCopy(result, items, destinations, suite_record.wstring(), "RuntimeSuite.json", "runtime_suite", Guid::EmptyGuid(),
                     "Official runtime suite record"))
            return result;
        for (const auto &file : runtime_suite._files)
        {
            if (!AddCopy(result, items, destinations, (player_directory / ToWChar(file._path)).wstring(), file._path,
                         "runtime_suite", Guid::EmptyGuid(), "Verified runtime suite " + file._role))
                return result;
        }
        const fs::path engine_config = request._engine_config_path.empty()
            ? player_directory / L"EngineConfig.json" : fs::path(request._engine_config_path);
        if (!AddCopy(result, items, destinations, engine_config.wstring(), "EngineConfig.json", "runtime_config",
                     Guid::EmptyGuid(), "Engine runtime configuration"))
            return result;

        const fs::path stage_data = stage_path / L"Data";
        fs::create_directories(stage_data, error);
        if (error || !StageItems(result, items, stage_path))
            return result;
        ReportProgress(request, "Stage", items.size(), items.size(), "Package files staged");
        fs::create_directories(stage_path, error);
        const String startup_scene = ToChar(startup_uri);
        const String player_json = std::format(
            "{{\n    \"version\": 1,\n    \"assetMode\": \"manifest_v1\",\n    \"manifest\": \"Data/manifest.json\",\n"
            "    \"engineRoot\": \"Data/Engine\",\n    \"projectRoot\": \"Data/Project\",\n"
            "    \"startupScene\": \"{}\",\n    \"windowWidth\": 1600,\n    \"windowHeight\": 900,\n    \"developmentMode\": {}\n}}\n",
            startup_scene, manifest._strict_shaders ? "false" : "true");
        if (!WriteText((stage_path / L"player.json").wstring(), player_json) ||
            !WriteText((stage_path / L"Data/manifest.json").wstring(), ManifestJson(manifest)) ||
            !WriteText((stage_path / L"stage-plan.json").wstring(), StagePlanJson(items, !manifest._strict_shaders)) ||
            !WriteText((stage_path / L"BuildInfo.json").wstring(),
                       std::format("{{\"version\":1,\"buildId\":\"{}\",\"runtimeSuiteId\":\"{}\",\"profile\":\"{}\",\"assetCount\":{},\"fileCount\":{}}}\n",
                                   build_id, runtime_suite._suite_id, request._profile_name, manifest._assets.size(), items.size())))
        {
            AddDiagnostic(result, "STAGE_METADATA_FAILED", stage_path.wstring(), "Failed to write package metadata");
            return result;
        }

        result._verification = PackageVerifier::Verify(stage_path.wstring(), request._reporter, build_id);
        result._diagnostics.insert(result._diagnostics.end(), result._verification._diagnostics.begin(), result._verification._diagnostics.end());
        if (!result._verification._success)
            return result;
        if (result._verification._runtime_suite_id != runtime_suite._suite_id)
        {
            AddDiagnostic(result, "RUNTIME_SUITE_STAGE_MISMATCH", stage_path.wstring(), "Staged runtime suite differs from the validated source suite");
            result._verification._success = false;
            result._verification._runtime_suite = "failed";
            return result;
        }
#if defined(_WIN32)
        const fs::path publication_lock_path = output_parent / (L"." + package_path.filename().wstring() + L".publish.lock");
        PackagePublicationLock publication_lock(publication_lock_path);
        if (publication_lock.Error())
        {
            AddDiagnostic(result, "COMMIT_BUSY", publication_lock_path.wstring(),
                          std::format("Cannot acquire package publication lock ({}:{}): {}; candidate={}; destination={}",
                                      publication_lock.Error().category().name(), publication_lock.Error().value(), publication_lock.Error().message(),
                                      ToChar(stage_path.wstring()), ToChar(package_path.wstring())));
            return result;
        }
#endif
        fs::path previous;
        bool has_previous = false;
        const bool destination_exists = fs::exists(package_path, error);
        if (error)
        {
            AddDiagnostic(result, "COMMIT_INSPECT_FAILED", package_path.wstring(), error.message());
            return result;
        }
        if (destination_exists)
        {
            previous = output_parent / fs::path(ToWChar(".previous-" + build_id));
            RenamePackageDirectory(package_path, previous, error);
            if (error)
            {
                AddDiagnostic(result, "COMMIT_BACKUP_FAILED", package_path.wstring(), DescribeRenameFailure(package_path, previous, error));
                return result;
            }
            has_previous = true;
        }
        RenamePackageDirectory(stage_path, package_path, error);
        if (error)
        {
            if (has_previous)
            {
                std::error_code restore_error;
                RenamePackageDirectory(previous, package_path, restore_error);
                if (restore_error)
                    AddDiagnostic(result, "COMMIT_ROLLBACK_FAILED", previous.wstring(), DescribeRenameFailure(previous, package_path, restore_error));
            }
            AddDiagnostic(result, "COMMIT_FAILED", package_path.wstring(), DescribeRenameFailure(stage_path, package_path, error));
            return result;
        }
        result._success = true;
        result._verification._player_path = (package_path / ToWChar(runtime_suite._player_path)).wstring();
        result._package_path = package_path.wstring();
        result._manifest_path = (package_path / L"Data/manifest.json").wstring();
        result._stage_plan_path = (package_path / L"stage-plan.json").wstring();
        result._build_info_path = (package_path / L"BuildInfo.json").wstring();
        result._staged_file_count = static_cast<u32>(items.size());
        ReportProgress(request, "Verify", result._verification._file_count, result._verification._file_count,
                       "Static checks passed and package committed; runtime not verified");
        return result;
    }
}
