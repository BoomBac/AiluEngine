#include "Framework/Common/StringConversion.h"
#include "Launcher/ProjectBrowser.h"

#include "Framework/Common/Path.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Project/ProjectDescriptor.h"

#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <unordered_set>

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

namespace Ailu::Editor
{
    namespace
    {
        constexpr size_t kMaxRecentFileBytes = 1024u * 1024u;
        constexpr size_t kMaxRecentEntries = 32u;
        constexpr size_t kMaxPathChars = 32768u;

        WString NormalizeProjectFile(const WString &path)
        {
            if (path.empty())
                return {};
            std::error_code error;
            const auto absolute = std::filesystem::absolute(std::filesystem::path(path), error);
            return PathUtils::FormatFilePath((error ? std::filesystem::path(path) : absolute).lexically_normal().wstring());
        }

        String PathKey(const WString &path)
        {
            String key = ToChar(NormalizeProjectFile(path));
            std::transform(key.begin(), key.end(), key.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            return key;
        }

        bool HasTraversal(const WString &path)
        {
            for (const auto &part : std::filesystem::path(path))
            {
                if (part == L"..")
                    return true;
            }
            return false;
        }

        bool ReadBounded(const std::filesystem::path &path, String &out_text)
        {
            std::error_code error;
            const auto size = std::filesystem::file_size(path, error);
            if (error || size > kMaxRecentFileBytes)
                return false;
            std::ifstream input(path, std::ios::binary);
            if (!input)
                return false;
            out_text.resize(static_cast<size_t>(size));
            input.read(out_text.data(), static_cast<std::streamsize>(out_text.size()));
            return input.good() || input.eof() && static_cast<size_t>(input.gcount()) == out_text.size();
        }

        bool WriteRecentFile(const std::filesystem::path &path, const Vector<RecentProjectEntry> &entries, String &out_error)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version");
            writer.Uint(1u);
            writer.Key("entries");
            writer.StartArray();
            for (const auto &entry : entries)
            {
                writer.StartObject();
                writer.Key("project_file");
                const String project_file = ToChar(entry._project_file);
                writer.String(project_file.c_str(), static_cast<rapidjson::SizeType>(project_file.size()));
                writer.Key("display_name");
                writer.String(entry._display_name.c_str(), static_cast<rapidjson::SizeType>(entry._display_name.size()));
                writer.Key("last_opened_utc");
                writer.String(entry._last_opened_utc.c_str(), static_cast<rapidjson::SizeType>(entry._last_opened_utc.size()));
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();

            std::error_code filesystem_error;
            std::filesystem::create_directories(path.parent_path(), filesystem_error);
            if (filesystem_error)
            {
                out_error = "Unable to create the recent-projects directory.";
                return false;
            }
            auto temporary_path = path;
            temporary_path += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64()) + L".tmp";
            {
                std::ofstream output(temporary_path, std::ios::binary | std::ios::trunc);
                output.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
                output.flush();
                if (!output)
                {
                    std::filesystem::remove(temporary_path, filesystem_error);
                    out_error = "Unable to write the recent-projects file.";
                    return false;
                }
            }
            if (!MoveFileExW(temporary_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                std::filesystem::remove(temporary_path, filesystem_error);
                out_error = "Unable to replace the recent-projects file.";
                return false;
            }
            return true;
        }

        ProjectPreflightResult Failure(String code, String message, WString path)
        {
            ProjectPreflightResult result;
            result._error_code = std::move(code);
            result._message = std::move(message);
            result._project_file = std::move(path);
            return result;
        }

        String CurrentUtcTimestampIso8601()
        {
            SYSTEMTIME utc{};
            GetSystemTime(&utc);
            char buffer[32]{};
            std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                          static_cast<unsigned>(utc.wYear), static_cast<unsigned>(utc.wMonth),
                          static_cast<unsigned>(utc.wDay), static_cast<unsigned>(utc.wHour),
                          static_cast<unsigned>(utc.wMinute), static_cast<unsigned>(utc.wSecond));
            return String(buffer);
        }
    }

    RecentProjectStore::RecentProjectStore(std::filesystem::path file_path) : _file_path(std::move(file_path))
    {
    }

    std::filesystem::path RecentProjectStore::DefaultPath()
    {
        PWSTR local_app_data = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local_app_data)) && local_app_data)
        {
            std::filesystem::path path(local_app_data);
            CoTaskMemFree(local_app_data);
            return path / L"AiluEngine" / L"Launcher.json";
        }
        return std::filesystem::temp_directory_path() / L"AiluEngine" / L"Launcher.json";
    }

    bool RecentProjectStore::Load(Vector<RecentProjectEntry> &out_entries, String &out_warning) const
    {
        out_entries.clear();
        std::error_code error;
        if (!std::filesystem::exists(_file_path, error))
            return !error;
        String text;
        if (!ReadBounded(_file_path, text))
        {
            out_warning = "Recent-project data is unreadable or exceeds the size limit; showing an empty list.";
            return true;
        }
        rapidjson::Document document;
        document.Parse(text.c_str(), text.size());
        if (document.HasParseError() || !document.IsObject() || !document.HasMember("version") ||
            !document["version"].IsUint() || document["version"].GetUint() != 1u || !document.HasMember("entries") ||
            !document["entries"].IsArray())
        {
            out_warning = "Recent-project data is invalid or from a newer version; showing an empty list.";
            return true;
        }
        std::unordered_set<String> seen;
        for (const auto &item : document["entries"].GetArray())
        {
            if (!item.IsObject() || !item.HasMember("project_file") || !item["project_file"].IsString() ||
                !item.HasMember("display_name") || !item["display_name"].IsString() ||
                !item.HasMember("last_opened_utc") || !item["last_opened_utc"].IsString())
                continue;
            const String path_utf8(item["project_file"].GetString(), item["project_file"].GetStringLength());
            const WString path = NormalizeProjectFile(ToWChar(path_utf8));
            if (path.empty() || path.size() > kMaxPathChars || !seen.insert(PathKey(path)).second)
                continue;
            const auto &name = item["display_name"];
            const auto &opened = item["last_opened_utc"];
            if (name.GetStringLength() > 512u || opened.GetStringLength() > 64u)
                continue;
            out_entries.push_back({path, String(name.GetString(), name.GetStringLength()),
                                   String(opened.GetString(), opened.GetStringLength())});
            if (out_entries.size() == kMaxRecentEntries)
                break;
        }
        return true;
    }

    bool RecentProjectStore::RecordOpened(const WString &project_file, const String &display_name, String &out_error) const
    {
        const WString normalized = NormalizeProjectFile(project_file);
        if (normalized.empty())
        {
            out_error = "Project path is empty.";
            return false;
        }
        Vector<RecentProjectEntry> entries;
        String warning;
        if (!Load(entries, warning))
        {
            out_error = "Unable to read the recent-projects file.";
            return false;
        }
        const String key = PathKey(normalized);
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&key](const RecentProjectEntry &entry)
        {
            return PathKey(entry._project_file) == key;
        }), entries.end());
        RecentProjectEntry latest;
        latest._project_file = normalized;
        latest._display_name = display_name.empty() ? ToChar(std::filesystem::path(normalized).stem().wstring()) : display_name;
        latest._last_opened_utc = CurrentUtcTimestampIso8601();
        entries.insert(entries.begin(), std::move(latest));
        if (entries.size() > kMaxRecentEntries)
            entries.resize(kMaxRecentEntries);
        return WriteRecentFile(_file_path, entries, out_error);
    }

    bool RecentProjectStore::Remove(const WString &project_file, String &out_error) const
    {
        Vector<RecentProjectEntry> entries;
        String warning;
        if (!Load(entries, warning))
        {
            out_error = "Unable to read the recent-projects file.";
            return false;
        }
        const String remove_key = PathKey(project_file);
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&remove_key](const RecentProjectEntry &entry)
        {
            return PathKey(entry._project_file) == remove_key;
        }), entries.end());
        return WriteRecentFile(_file_path, entries, out_error);
    }

    ProjectPreflightResult PreflightProject(const WString &project_file)
    {
        const WString normalized = NormalizeProjectFile(project_file);
        if (normalized.empty() || std::filesystem::path(normalized).extension() != kProjectFileExtension)
            return Failure("invalid_extension", "Choose a .ailuproject file.", normalized);
        std::error_code error;
        const bool exists = std::filesystem::exists(normalized, error);
        if (error)
            return Failure("unreadable_file", "The project file cannot be accessed.", normalized);
        if (!exists)
            return Failure("file_missing", "The project file does not exist.", normalized);
        if (std::filesystem::is_directory(normalized, error))
            return Failure("not_a_file", "The selected project path is a directory.", normalized);
        if (error)
            return Failure("unreadable_file", "The project file cannot be accessed.", normalized);
        String text;
        if (!ReadBounded(normalized, text))
            return Failure("unreadable_file", "The project file cannot be read or exceeds the size limit.", normalized);

        JsonArchive archive;
        if (!archive.LoadFromString(text))
            return Failure("invalid_json", "The project file contains invalid JSON.", normalized);
        ProjectDescriptor descriptor;
        try
        {
            for (const auto &property : ProjectDescriptor::StaticType()->GetProperties())
                property.Deserialize(&descriptor, archive);
        }
        catch (...)
        {
            return Failure("invalid_descriptor", "The project file does not contain a readable descriptor.", normalized);
        }
        if (descriptor._file_version == 0u || descriptor._file_version > 1u)
            return Failure("unsupported_version", "This project file version is not supported.", normalized);
        if (descriptor._project_name.empty())
            return Failure("missing_name", "The project name is empty.", normalized);
        if (!descriptor._project_guid.IsValid())
            return Failure("invalid_guid", "The project GUID is missing or invalid.", normalized);
        const WString directories[] = {descriptor._asset_directory, descriptor._config_directory,
            descriptor._library_directory, descriptor._intermediate_directory, descriptor._saved_directory,
            descriptor._build_directory};
        for (const WString &directory : directories)
        {
            if (directory.empty() || HasTraversal(directory))
                return Failure("invalid_directory", "A project directory is empty or contains parent traversal.", normalized);
        }
        const WString startup_scene = descriptor._startup_scene;
        if (!startup_scene.empty())
        {
            std::filesystem::path scene_path;
            if (startup_scene.starts_with(L"project://"))
            {
                const WString relative = startup_scene.substr(10u);
                if (relative.empty() || HasTraversal(relative) || std::filesystem::path(relative).is_absolute())
                    return Failure("invalid_directory", "The startup scene path is invalid or contains parent traversal.", normalized);
                scene_path = std::filesystem::path(normalized).parent_path() / descriptor._asset_directory / relative;
            }
            else if (std::filesystem::path(startup_scene).is_absolute())
                scene_path = startup_scene;
            else
            {
                if (HasTraversal(startup_scene))
                    return Failure("invalid_directory", "The startup scene path contains parent traversal.", normalized);
                WString relative = PathUtils::FormatFilePath(startup_scene);
                const WString asset_directory = PathUtils::NormalizeRelativeDirectory(descriptor._asset_directory);
                const WString asset_prefix = asset_directory.empty() ? WString{} : asset_directory + L'/';
                if (!asset_prefix.empty() && relative.starts_with(asset_prefix))
                    relative.erase(0u, asset_prefix.size());
                scene_path = std::filesystem::path(normalized).parent_path() / descriptor._asset_directory / relative;
            }
            const bool scene_exists = std::filesystem::exists(scene_path, error);
            if (error)
                return Failure("unreadable_file", "The configured startup scene file cannot be accessed.", normalized);
            if (!scene_exists)
                return Failure("startup_scene_missing", "The configured startup scene file is missing.", normalized);
        }
        ProjectPreflightResult result;
        result._is_valid = true;
        result._project_file = normalized;
        result._display_name = descriptor._project_name;
        result._project_guid = descriptor._project_guid;
        result._startup_scene = descriptor._startup_scene;
        return result;
    }
}
