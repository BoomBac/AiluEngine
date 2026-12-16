#include "Framework/Common/StringConversion.h"
#include "Project/ProjectTemplate.h"

#include "Project/ProjectDescriptor.h"
#include "Project/ProjectSettings.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Path.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <unordered_set>

#include <Ext/rapidjson/inc/document.h>

namespace Ailu
{
    namespace
    {
        constexpr size_t kMaxManifestBytes = 1024u * 1024u;
        constexpr wchar_t kOwnerMarker[] = L".ailu-project-create-owner";

        bool IsSafeRelativePath(const std::filesystem::path &path)
        {
            if (path.empty() || path.is_absolute() || path.has_root_name() || path.has_root_directory())
                return false;
            for (const auto &part : path)
            {
                if (part == L".." || part == L".")
                    return false;
            }
            return true;
        }

        bool IsReparsePoint(const std::filesystem::path &path)
        {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u;
        }

        bool ReadJson(const std::filesystem::path &path, rapidjson::Document &out_document)
        {
            std::error_code error;
            const auto size = std::filesystem::file_size(path, error);
            if (error || size > kMaxManifestBytes)
                return false;
            std::ifstream input(path, std::ios::binary);
            if (!input)
                return false;
            String text(static_cast<size_t>(size), '\0');
            input.read(text.data(), static_cast<std::streamsize>(text.size()));
            if (!input.good() && !(input.eof() && static_cast<size_t>(input.gcount()) == text.size()))
                return false;
            out_document.Parse(text.c_str(), text.size());
            return !out_document.HasParseError() && out_document.IsObject();
        }

        bool ReadProjectDescriptor(const std::filesystem::path &path, ProjectDescriptor &out_descriptor)
        {
            JsonArchive archive;
            archive.Load(path.wstring());
            if (!archive.IsLoaded())
                return false;
            try
            {
                for (const auto &property : ProjectDescriptor::StaticType()->GetProperties())
                    property.Deserialize(&out_descriptor, archive);
            }
            catch (...)
            {
                return false;
            }
            return true;
        }

        bool SaveProjectDescriptor(const std::filesystem::path &path, ProjectDescriptor &descriptor)
        {
            JsonArchive archive;
            for (const auto &property : ProjectDescriptor::StaticType()->GetProperties())
                property.Serialize(&descriptor, archive);
            return archive.Save(path.wstring());
        }

        bool SaveDefaultProjectSettings(const std::filesystem::path &path)
        {
            ProjectSettings settings;
            JsonArchive archive;
            for (const auto &property : ProjectSettings::StaticType()->GetProperties())
                property.Serialize(&settings, archive);
            return archive.Save(path.wstring());
        }

        bool EnsureTemplateProjectSettings(const std::filesystem::path &path)
        {
            std::error_code error;
            if (!std::filesystem::exists(path, error))
                return !error && SaveDefaultProjectSettings(path);
            rapidjson::Document document;
            if (error || !ReadJson(path, document))
                return false;
            for (const char *field : {"_layers", "_tags", "_physics_2d_collision_masks"})
            {
                if (!document.HasMember(field))
                    continue;
                if (!document[field].IsArray())
                    return false;
                for (const auto &value : document[field].GetArray())
                    if (StringView(field) == "_physics_2d_collision_masks" ? !value.IsUint() : !value.IsString())
                        return false;
            }
            JsonArchive archive;
            archive.Load(path.wstring());
            if (!archive.IsLoaded())
                return false;
            try
            {
                ProjectSettings settings;
                for (const auto &property : ProjectSettings::StaticType()->GetProperties())
                    property.Deserialize(&settings, archive);
                settings.EnsureValid();
            }
            catch (...)
            {
                return false;
            }
            return true;
        }

        bool InstallTemplateAssetDatabase(const std::filesystem::path &root, const ProjectDescriptor &descriptor, String &out_error)
        {
            const auto config_directory = std::filesystem::path(descriptor._config_directory);
            const auto library_directory = std::filesystem::path(descriptor._library_directory);
            if (!IsSafeRelativePath(config_directory) || !IsSafeRelativePath(library_directory))
            {
                out_error = "Template config or library directory is invalid.";
                return false;
            }
            const auto seed = root / config_directory / L"TemplateAssetDatabase.json";
            std::error_code error;
            if (!std::filesystem::exists(seed, error))
                return !error;
            rapidjson::Document database;
            if (!ReadJson(seed, database) || !database.HasMember("assets") || !database["assets"].IsArray())
            {
                out_error = "Template asset database seed is invalid.";
                return false;
            }
            std::filesystem::create_directories(root / library_directory, error);
            if (!error)
                std::filesystem::copy_file(seed, root / library_directory / L"AssetDatabase.json", std::filesystem::copy_options::none, error);
            if (error)
                out_error = "Unable to install template asset database: " + error.message();
            return !error;
        }

        bool IsValidProjectName(const String &name, String &out_message)
        {
            if (name.empty())
            {
                out_message = "Enter a project name.";
                return false;
            }
            const WString wide_name = ToWChar(name);
            if (std::all_of(wide_name.begin(), wide_name.end(), [](wchar_t character) { return std::iswspace(character) != 0; }))
            {
                out_message = "Enter a project name.";
                return false;
            }
            if (wide_name.back() == L'.' || std::iswspace(wide_name.back()) != 0 ||
                wide_name.find_first_of(L"<>:\"/\\|?*") != WString::npos)
            {
                out_message = "The project name contains an invalid Windows filename character.";
                return false;
            }
            for (const wchar_t character : wide_name)
            {
                if (character < 0x20u || character == 0x7Fu)
                {
                    out_message = "The project name contains an invalid control character.";
                    return false;
                }
            }
            const String stem = name.substr(0u, name.find('.'));
            String upper = stem;
            std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            static const std::unordered_set<String> reserved = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5",
                "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
            if (reserved.contains(upper))
            {
                out_message = "The project name is reserved by Windows.";
                return false;
            }
            return true;
        }

        String ManifestString(const rapidjson::Value &value, const char *key)
        {
            if (!value.HasMember(key) || !value[key].IsString())
                return {};
            return String(value[key].GetString(), value[key].GetStringLength());
        }

        ProjectTemplateInfo ParseTemplate(const std::filesystem::path &root, const rapidjson::Value &value)
        {
            ProjectTemplateInfo result;
            result._id = ManifestString(value, "id");
            result._name = ManifestString(value, "name");
            result._description = ManifestString(value, "description");
            result._project_descriptor = ManifestString(value, "project_descriptor");
            const String content_directory = ManifestString(value, "content_directory");
            const String startup_scene = ManifestString(value, "startup_scene");
            result._startup_scene = ToWChar(startup_scene);
            const auto content_relative = std::filesystem::path(ToWChar(content_directory));
            const auto descriptor_relative = std::filesystem::path(ToWChar(result._project_descriptor));
            if (result._id.empty() || result._name.empty() || !IsSafeRelativePath(content_relative) ||
                !IsSafeRelativePath(descriptor_relative) || !result._startup_scene.starts_with(L"project://"))
            {
                result._unavailable_reason = "Template metadata is incomplete or contains an unsafe path.";
                return result;
            }
            result._content_directory = root / content_relative;
            const auto descriptor_path = result._content_directory / descriptor_relative;
            std::error_code error;
            const auto scene_relative = std::filesystem::path(result._startup_scene.substr(10u));
            ProjectDescriptor descriptor;
            if (IsReparsePoint(root) || IsReparsePoint(result._content_directory) || !IsSafeRelativePath(scene_relative) ||
                !std::filesystem::is_regular_file(descriptor_path, error) || error ||
                IsReparsePoint(descriptor_path) || !ReadProjectDescriptor(descriptor_path, descriptor) ||
                descriptor._startup_scene != result._startup_scene)
            {
                result._unavailable_reason = "Template descriptor or startup scene is missing or unsafe.";
                return result;
            }
            const auto asset_directory = std::filesystem::path(descriptor._asset_directory);
            if (!IsSafeRelativePath(asset_directory))
            {
                result._unavailable_reason = "Template asset directory is invalid.";
                return result;
            }
            const auto scene_path = result._content_directory / asset_directory / scene_relative;
            if (!std::filesystem::is_regular_file(scene_path, error) || error || IsReparsePoint(scene_path))
            {
                result._unavailable_reason = "Template startup scene is missing or unsafe.";
                return result;
            }
            result._is_available = true;
            return result;
        }

        bool IsCancellationRequested(const std::atomic_bool *cancel_requested)
        {
            return cancel_requested != nullptr && cancel_requested->load(std::memory_order_relaxed);
        }

        bool CopyTemplateFiles(const std::filesystem::path &source, const std::filesystem::path &destination,
                               const std::atomic_bool *cancel_requested, bool &out_cancelled, String &out_error)
        {
            std::error_code error;
            for (std::filesystem::recursive_directory_iterator iterator(source, error), end; iterator != end && !error;
                 iterator.increment(error))
            {
                if (IsCancellationRequested(cancel_requested))
                {
                    out_cancelled = true;
                    return false;
                }
                const auto relative = iterator->path().lexically_relative(source);
                if (!IsSafeRelativePath(relative) || IsReparsePoint(iterator->path()))
                {
                    out_error = "Template contains a link or unsafe path: " + ToChar(iterator->path().wstring());
                    return false;
                }
                if (iterator->is_directory(error))
                {
                    const auto leaf = relative.filename().wstring();
                    if (leaf == L"Library" || leaf == L"Intermediate" || leaf == L"Saved" || leaf == L"Build")
                        iterator.disable_recursion_pending();
                    continue;
                }
                if (error || !iterator->is_regular_file(error))
                    continue;
                const auto target = destination / relative;
                std::filesystem::create_directories(target.parent_path(), error);
                if (error)
                    break;
                std::filesystem::copy_file(iterator->path(), target, std::filesystem::copy_options::none, error);
                if (error)
                    break;
            }
            if (IsCancellationRequested(cancel_requested))
            {
                out_cancelled = true;
                return false;
            }
            if (error)
            {
                out_error = "Unable to copy template file: " + error.message();
                return false;
            }
            return true;
        }

        ProjectCreationResult Failure(String code, String message)
        {
            ProjectCreationResult result;
            result._error_code = std::move(code);
            result._message = std::move(message);
            return result;
        }
    }

    bool LoadProjectTemplates(const std::filesystem::path &template_root, Vector<ProjectTemplateInfo> &out_templates, String &out_error)
    {
        out_templates.clear();
        rapidjson::Document manifest;
        if (!ReadJson(template_root / L"templates.json", manifest) || !manifest.HasMember("version") ||
            !manifest["version"].IsUint() || manifest["version"].GetUint() != 1u || !manifest.HasMember("templates") ||
            !manifest["templates"].IsArray())
        {
            out_error = "Template manifest is invalid or uses an unsupported version.";
            return false;
        }
        std::unordered_set<String> ids;
        for (const auto &value : manifest["templates"].GetArray())
        {
            if (!value.IsObject())
                continue;
            ProjectTemplateInfo entry = ParseTemplate(template_root, value);
            if (entry._id.empty() || !ids.insert(entry._id).second)
            {
                out_error = "Template manifest contains an empty or duplicate template ID.";
                out_templates.clear();
                return false;
            }
            out_templates.push_back(std::move(entry));
        }
        return true;
    }

    ProjectCreationResult CreateProjectFromTemplate(const std::filesystem::path &template_root, const String &template_id,
                                                     const WString &parent_directory, const String &project_name,
                                                     const std::atomic_bool *cancel_requested)
    {
        if (IsCancellationRequested(cancel_requested))
            return Failure("cancelled", "Project creation was cancelled before staging began.");
        String validation_message;
        if (!IsValidProjectName(project_name, validation_message))
            return Failure("invalid_name", std::move(validation_message));
        Vector<ProjectTemplateInfo> templates;
        String manifest_error;
        if (!LoadProjectTemplates(template_root, templates, manifest_error))
            return Failure("invalid_manifest", std::move(manifest_error));
        const auto found = std::find_if(templates.begin(), templates.end(), [&template_id](const ProjectTemplateInfo &item)
        {
            return item._id == template_id;
        });
        if (found == templates.end() || !found->_is_available)
            return Failure("template_unavailable", found == templates.end() ? "The selected template does not exist." : found->_unavailable_reason);

        std::error_code error;
        const auto parent = std::filesystem::weakly_canonical(std::filesystem::path(parent_directory), error);
        if (error || !std::filesystem::is_directory(parent, error) || error || IsReparsePoint(parent))
            return Failure("invalid_parent", "Choose an existing writable parent directory without a link." );
        const auto destination = parent / std::filesystem::path(ToWChar(project_name));
        const auto final_project_file = destination / std::filesystem::path(ToWChar(project_name + ".ailuproject"));
        if ((ToWChar(project_name) + L".ailuproject").size() > 255u || final_project_file.wstring().size() >= 32767u)
            return Failure("path_too_long", "The project path exceeds the Windows path limit." );
        if (std::filesystem::exists(destination, error) || error)
            return Failure("destination_exists", "The destination directory already exists." );
        const auto owner_id = Guid::Generate().ToString();
        const auto staging = parent / (L".ailu-create-" + ToWChar(owner_id));
        if (!std::filesystem::create_directory(staging, error) || error)
            return Failure("staging_failed", "Unable to create a unique staging directory." );
        {
            std::ofstream marker(staging / kOwnerMarker, std::ios::binary | std::ios::trunc);
            marker << owner_id;
            if (!marker)
            {
                std::filesystem::remove(staging / kOwnerMarker, error);
                std::filesystem::remove(staging, error);
                return Failure("staging_failed", "Unable to mark the staging directory owner." );
            }
        }
        const auto staging_root = staging / L"content";
        std::filesystem::create_directory(staging_root, error);
        String copy_error;
        bool cancelled = false;
        bool destination_appeared = false;
        bool succeeded = !error && CopyTemplateFiles(found->_content_directory, staging_root, cancel_requested, cancelled, copy_error);
        const auto staged_descriptor = staging_root / std::filesystem::path(ToWChar(found->_project_descriptor));
        ProjectDescriptor descriptor;
        if (succeeded)
        {
            cancelled = IsCancellationRequested(cancel_requested);
            succeeded = !cancelled;
        }
        if (succeeded)
            succeeded = ReadProjectDescriptor(staged_descriptor, descriptor);
        if (succeeded)
            succeeded = InstallTemplateAssetDatabase(staging_root, descriptor, copy_error);
        if (succeeded)
        {
            descriptor._project_name = project_name;
            descriptor._project_guid = Guid::Generate();
            descriptor._startup_scene = found->_startup_scene;
            descriptor._engine_version = GetEngineBuildIdentity()._product_version;
            descriptor._created_engine_version = descriptor._engine_version;
            const auto final_descriptor = staging_root / std::filesystem::path(ToWChar(project_name + ".ailuproject"));
            succeeded = SaveProjectDescriptor(final_descriptor, descriptor);
            if (succeeded && !std::filesystem::equivalent(staged_descriptor, final_descriptor, error) && !error)
                std::filesystem::remove(staged_descriptor, error);
            error.clear();
            if (succeeded)
            {
                cancelled = IsCancellationRequested(cancel_requested);
                if (cancelled)
                    succeeded = false;
                else
                {
                    const auto config_directory = staging_root / std::filesystem::path(descriptor._config_directory);
                    std::filesystem::create_directories(config_directory, error);
                    succeeded = !error && EnsureTemplateProjectSettings(config_directory / L"ProjectSettings.json");
                }
            }
            if (succeeded)
            {
                ProjectDescriptor verified_descriptor;
                const auto final_descriptor = staging_root / std::filesystem::path(ToWChar(project_name + ".ailuproject"));
                const auto scene_relative = std::filesystem::path(found->_startup_scene.substr(10u));
                const auto scene_path = staging_root / std::filesystem::path(descriptor._asset_directory) / scene_relative;
                succeeded = ReadProjectDescriptor(final_descriptor, verified_descriptor) &&
                    verified_descriptor._project_name == project_name && verified_descriptor._project_guid == descriptor._project_guid &&
                    verified_descriptor._startup_scene == found->_startup_scene && IsSafeRelativePath(scene_relative) &&
                    std::filesystem::is_regular_file(scene_path, error) && !error;
            }
        }
        if (succeeded)
        {
            cancelled = IsCancellationRequested(cancel_requested);
            succeeded = !cancelled;
        }
        if (succeeded)
        {
            destination_appeared = std::filesystem::exists(destination, error);
            succeeded = !error && !destination_appeared;
            if (succeeded)
            {
                std::filesystem::rename(staging_root, destination, error);
                succeeded = !error;
            }
            if (succeeded)
            {
                std::filesystem::remove(staging / kOwnerMarker, error);
                error.clear();
                std::filesystem::remove(staging, error);
            }
        }
        if (!succeeded)
        {
            String found_owner;
            {
                std::ifstream marker(staging / kOwnerMarker, std::ios::binary);
                found_owner.assign(std::istreambuf_iterator<char>(marker), std::istreambuf_iterator<char>());
            }
            const auto staging_relative = staging.lexically_relative(parent);
            const bool is_owned_child = !staging_relative.empty() && staging_relative.parent_path().empty() &&
                staging_relative.filename().wstring().starts_with(L".ailu-create-");
            String cleanup_error;
            if (found_owner == owner_id && is_owned_child)
            {
                error.clear();
                std::filesystem::remove_all(staging, error);
                if (error)
                    cleanup_error = error.message();
            }
            String failure_message = copy_error.empty() ? "Unable to create the project from this template." : copy_error;
            error.clear();
            if (std::filesystem::exists(staging, error) || error)
                failure_message += " Staging data remains at: " + ToChar(staging.wstring()) +
                    " (owner_match=" + (found_owner == owner_id ? String("true") : String("false")) +
                    ", child_path=" + (is_owned_child ? String("true") : String("false")) +
                    (cleanup_error.empty() ? String{} : ", cleanup_error=" + cleanup_error) + ")";
            if (cancelled)
                return Failure("cancelled", std::move(failure_message));
            return destination_appeared
                ? Failure("destination_exists", "The destination appeared during creation and was preserved.")
                : Failure("creation_failed", std::move(failure_message));
        }
        ProjectCreationResult result;
        result._succeeded = true;
        result._project_file = PathUtils::FormatFilePath(final_project_file.wstring());
        return result;
    }
}
