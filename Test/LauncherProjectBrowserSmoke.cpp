#include "Framework/Common/StringConversion.h"
#include "Launcher/ProjectBrowser.h"

#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Project/ProjectDescriptor.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"

#include <fstream>
#include <format>
#include <algorithm>
#include <cwctype>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <windows.h>

#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

namespace
{
    using namespace Ailu;

    bool WriteDescriptor(const std::filesystem::path &file_path, u32 version, const Guid &guid,
                         const WString &startup_scene = {}, const WString &asset_directory = L"Assets")
    {
        ProjectDescriptor descriptor;
        descriptor._file_version = version;
        descriptor._project_name = "LauncherSmoke";
        descriptor._project_guid = guid;
        descriptor._startup_scene = startup_scene;
        descriptor._asset_directory = asset_directory;
        JsonArchive archive;
        for (const auto &property : ProjectDescriptor::StaticType()->GetProperties())
            property.Serialize(&descriptor, archive);
        std::ofstream output(file_path, std::ios::binary | std::ios::trunc);
        const String json = archive.SaveToString();
        output.write(json.data(), static_cast<std::streamsize>(json.size()));
        return output.good();
    }

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    Ailu::String ReadText(const std::filesystem::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        std::ostringstream contents;
        contents << input.rdbuf();
        return contents.str();
    }

    uint64_t HashBytesFnv64(const std::string &bytes)
    {
        uint64_t hash = 14695981039346656037ull;
        for (const unsigned char byte : bytes)
        {
            hash ^= byte;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    std::map<std::filesystem::path, uint64_t> SnapshotTreeHashes(const std::filesystem::path &root)
    {
        std::map<std::filesystem::path, uint64_t> snapshot;
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root))
        {
            const auto relative = entry.path().lexically_relative(root);
            snapshot[relative] = entry.is_regular_file() ? HashBytesFnv64(ReadText(entry.path())) : 0ull;
        }
        return snapshot;
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    std::cout << std::unitbuf;
    if (argc < 2 || argc > 3)
    {
        std::cerr << "usage: LauncherProjectBrowserSmoke <artifact-directory> [project-to-preflight]\n";
        return 2;
    }
    bool passed = false;
    try
    {
        LogMgr::Init();
        Allocator::Init();
        {
        const std::filesystem::path root = std::filesystem::absolute(argv[1]);
        Require(!std::filesystem::exists(root) || std::filesystem::is_empty(root), "artifact directory must be empty");
        std::filesystem::create_directories(root);
        const auto descriptor_path = root / L"ValidProject.ailuproject";
        Require(WriteDescriptor(descriptor_path, 1u, Guid::Generate()), "failed to write valid project descriptor");
        const String descriptor_before = ReadText(descriptor_path);
        const auto unicode_project_path = root / L"项目 空格" / L"中文 project.ailuproject";
        std::filesystem::create_directories(unicode_project_path.parent_path());
        Require(WriteDescriptor(unicode_project_path, 1u, Guid::Generate()), "failed to write Unicode path fixture");

        const auto before_hashes = SnapshotTreeHashes(root);
        const auto valid = PreflightProject(descriptor_path.wstring());
        Require(valid._is_valid && valid._display_name == "LauncherSmoke", "valid project descriptor rejected");
        const auto unicode_valid = PreflightProject(unicode_project_path.wstring());
        Require(unicode_valid._is_valid && unicode_valid._display_name == "LauncherSmoke",
                "Unicode/space project path was rejected");
        const auto after_hashes = SnapshotTreeHashes(root);
        Require(before_hashes == after_hashes, "preflight modified fixture files, contents, or directories");
        Require(ReadText(descriptor_path) == descriptor_before, "preflight modified project descriptor contents");

        const auto bad_extension = PreflightProject((root / L"ValidProject.json").wstring());
        Require(!bad_extension._is_valid && bad_extension._error_code == "invalid_extension", "invalid extension classification failed");
        const auto missing = PreflightProject((root / L"Missing.ailuproject").wstring());
        Require(!missing._is_valid && missing._error_code == "file_missing", "missing project classification failed");

        const auto dir_as_project = root / L"DirAsProject.ailuproject";
        std::filesystem::create_directories(dir_as_project);
        const auto not_a_file = PreflightProject(dir_as_project.wstring());
        Require(!not_a_file._is_valid && not_a_file._error_code == "not_a_file", "directory-as-project classification failed");

        const auto locked_path = root / L"Locked.ailuproject";
        Require(WriteDescriptor(locked_path, 1u, Guid::Generate()), "failed to write locked fixture");
        HANDLE locked_handle = CreateFileW(locked_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0u, nullptr,
                                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(locked_handle != INVALID_HANDLE_VALUE, "failed to acquire exclusive lock on fixture");
        const auto unreadable = PreflightProject(locked_path.wstring());
        CloseHandle(locked_handle);
        Require(!unreadable._is_valid && unreadable._error_code == "unreadable_file",
                "exclusively locked project must report unreadable_file distinct from invalid_json/file_missing");

        {
            const auto traversal_dir_path = root / L"TraversalDir.ailuproject";
            ProjectDescriptor desc;
            desc._file_version = 1u;
            desc._project_name = "TraversalDir";
            desc._project_guid = Guid::Generate();
            desc._asset_directory = L"../outside";
            JsonArchive archive;
            for (const auto &property : ProjectDescriptor::StaticType()->GetProperties())
                property.Serialize(&desc, archive);
            std::ofstream out(traversal_dir_path, std::ios::binary | std::ios::trunc);
            const String json = archive.SaveToString();
            out.write(json.data(), static_cast<std::streamsize>(json.size()));
            out.close();
            const auto traversal = PreflightProject(traversal_dir_path.wstring());
            Require(!traversal._is_valid && traversal._error_code == "invalid_directory",
                    "descriptor directory traversal was not rejected");
        }

        {
            const auto traversal_scene_path = root / L"TraversalScene.ailuproject";
            Require(WriteDescriptor(traversal_scene_path, 1u, Guid::Generate(), L"project://../outside.almap"),
                    "failed to write scene traversal fixture");
            const auto traversal_scene = PreflightProject(traversal_scene_path.wstring());
            Require(!traversal_scene._is_valid && traversal_scene._error_code == "invalid_directory",
                    "startup scene project:// traversal was not rejected");
        }

        const auto malformed_path = root / L"Malformed.ailuproject";
        std::ofstream(malformed_path, std::ios::binary) << "{";
        const auto malformed = PreflightProject(malformed_path.wstring());
        Require(!malformed._is_valid && malformed._error_code == "invalid_json", "malformed JSON classification failed");

        const auto invalid_guid_path = root / L"InvalidGuid.ailuproject";
        Require(WriteDescriptor(invalid_guid_path, 1u, Guid::EmptyGuid()), "failed to write invalid GUID fixture");
        const auto invalid_guid = PreflightProject(invalid_guid_path.wstring());
        Require(!invalid_guid._is_valid && invalid_guid._error_code == "invalid_guid", "invalid GUID classification failed");

        const auto future_version_path = root / L"FutureVersion.ailuproject";
        Require(WriteDescriptor(future_version_path, 2u, Guid::Generate()), "failed to write future version fixture");
        const auto future_version = PreflightProject(future_version_path.wstring());
        Require(!future_version._is_valid && future_version._error_code == "unsupported_version", "future version classification failed");

        const auto missing_scene_path = root / L"MissingScene.ailuproject";
        Require(WriteDescriptor(missing_scene_path, 1u, Guid::Generate(), L"Missing.almap"), "failed to write scene fixture");
        const auto missing_scene = PreflightProject(missing_scene_path.wstring());
        Require(!missing_scene._is_valid && missing_scene._error_code == "startup_scene_missing", "missing startup scene classification failed");

        const auto scene_path = root / L"Assets" / L"scene" / L"main.almap";
        const auto custom_scene_path = root / L"Content" / L"scene" / L"main.almap";
        std::filesystem::create_directories(scene_path.parent_path());
        std::filesystem::create_directories(custom_scene_path.parent_path());
        std::ofstream(scene_path, std::ios::binary) << "startup scene fixture";
        std::ofstream(custom_scene_path, std::ios::binary) << "custom startup scene fixture";
        struct StartupSceneCase
        {
            WString _scene;
            WString _asset_directory;
        };
        const StartupSceneCase startup_cases[] = {
            {L"scene/main.almap", L"Assets"},
            {L"Assets/scene/main.almap", L"Assets"},
            {L"Assets\\scene\\main.almap", L"Assets/"},
            {L"project://scene/main.almap", L"Assets"},
            {scene_path.wstring(), L"Assets"},
            {L"Content/scene/main.almap", L"Content"},
        };
        for (u32 case_index = 0u; case_index < std::size(startup_cases); ++case_index)
        {
            const auto &startup_case = startup_cases[case_index];
            const auto project_path = root / std::format(L"StartupScene{}.ailuproject", case_index);
            Require(WriteDescriptor(project_path, 1u, Guid::Generate(), startup_case._scene, startup_case._asset_directory),
                    "failed to write startup scene path fixture");
            const auto before = SnapshotTreeHashes(root);
            const auto preflight = PreflightProject(project_path.wstring());
            Require(preflight._is_valid && preflight._startup_scene == startup_case._scene, "existing startup scene path was rejected or rewritten");
            Require(SnapshotTreeHashes(root) == before, "startup scene preflight modified project files");
        }

        const auto recent_path = root / L"Launcher.json";
        RecentProjectStore empty_store(root / L"NoRecent.json");
        Vector<RecentProjectEntry> empty_entries;
        String empty_warning;
        Require(empty_store.Load(empty_entries, empty_warning) && empty_entries.empty() && empty_warning.empty(),
                "missing recent-project file should recover as an empty list");
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version");
            writer.Uint(1u);
            writer.Key("entries");
            writer.StartArray();
            for (u32 index = 0u; index < 40u; ++index)
            {
                writer.StartObject();
                writer.Key("project_file");
                WString entry_path = (root / (std::to_wstring(index) + L".ailuproject")).wstring();
                if (index == 0u || index == 1u)
                {
                    entry_path = descriptor_path.wstring();
                    if (index == 1u)
                        std::transform(entry_path.begin(), entry_path.end(), entry_path.begin(), towupper);
                }
                else if (index == 2u)
                    entry_path = unicode_project_path.wstring();
                const String path = ToChar(entry_path);
                writer.String(path.c_str());
                writer.Key("display_name");
                const String name = std::format("Project {}", index);
                writer.String(name.c_str());
                writer.Key("last_opened_utc");
                writer.String("2026-11-17T00:00:00Z");
                writer.EndObject();
            }
            writer.StartObject();
            writer.Key("project_file");
            const String duplicate_path = ToChar(descriptor_path.wstring());
            writer.String(duplicate_path.c_str());
            writer.Key("display_name");
            writer.String("Duplicate");
            writer.Key("last_opened_utc");
            writer.String("2026-11-17T00:00:00Z");
            writer.EndObject();
            writer.EndArray();
            writer.EndObject();
            std::ofstream recent(recent_path, std::ios::binary | std::ios::trunc);
            recent.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
        }
        RecentProjectStore store(recent_path);
        Vector<RecentProjectEntry> entries;
        String warning;
        Require(store.Load(entries, warning) && entries.size() == 32u, "recent list bounds failed");
        Require(std::count_if(entries.begin(), entries.end(), [&descriptor_path](const RecentProjectEntry &entry)
            { return std::filesystem::path(entry._project_file).filename() == descriptor_path.filename(); }) == 1,
            "case-insensitive recent path deduplication failed");
        Require(std::any_of(entries.begin(), entries.end(), [&unicode_project_path](const RecentProjectEntry &entry)
            { return std::filesystem::path(entry._project_file).filename() == unicode_project_path.filename(); }),
            "Unicode/space recent path did not survive JSON round-trip");
        String remove_error;
        Require(store.Remove(descriptor_path.wstring(), remove_error), "recent entry removal failed");
        Require(std::filesystem::exists(descriptor_path), "removing recent entry deleted the project file");
        Require(ReadText(descriptor_path) == descriptor_before, "removing recent entry modified the project file");

        std::ofstream(recent_path, std::ios::binary | std::ios::trunc) << "not-json";
        Require(store.Load(entries, warning) && entries.empty() && !warning.empty(), "corrupt recent list recovery failed");
        std::ofstream(recent_path, std::ios::binary | std::ios::trunc) << R"({"version":2,"entries":[]})";
        Require(store.Load(entries, warning) && entries.empty() && !warning.empty(), "future recent list recovery failed");

        String seed_error;
        Require(store.RecordOpened(descriptor_path.wstring(), "LauncherSmoke", seed_error), "seed recent list failed");
        const String recent_before_readonly = ReadText(recent_path);
        const DWORD original_attrs = GetFileAttributesW(recent_path.c_str());
        Require(original_attrs != INVALID_FILE_ATTRIBUTES &&
                SetFileAttributesW(recent_path.c_str(), original_attrs | FILE_ATTRIBUTE_READONLY) != FALSE,
                "failed to set read-only attribute on recent file");
        String save_fail_error;
        const bool record_failed = !store.RecordOpened(unicode_project_path.wstring(), "UnicodeProject", save_fail_error);
        const bool remove_failed = !store.Remove(descriptor_path.wstring(), save_fail_error);
        SetFileAttributesW(recent_path.c_str(), original_attrs);
        Require(record_failed && remove_failed && !save_fail_error.empty(),
                "recent-store save failure must return false with diagnostic error");
        Require(ReadText(recent_path) == recent_before_readonly,
                "failed recent-store save must preserve existing recent file contents");

        const auto regular_file_parent = root / L"RegularFileParent";
        std::ofstream(regular_file_parent, std::ios::binary | std::ios::trunc) << "file";
        RecentProjectStore bad_parent_store(regular_file_parent / L"Launcher.json");
        String bad_parent_error;
        Require(!bad_parent_store.RecordOpened(descriptor_path.wstring(), "LauncherSmoke", bad_parent_error) &&
                !bad_parent_error.empty(),
                "recent-store with unwritable parent must fail cleanly");

        if (argc == 3)
        {
            const std::filesystem::path external_project = std::filesystem::absolute(argv[2]);
            const String before = ReadText(external_project);
            const auto preflight = PreflightProject(external_project.wstring());
            Require(preflight._is_valid, "requested external project failed preflight");
            Require(ReadText(external_project) == before, "preflight modified requested project descriptor");
            std::cout << "External project preflight PASS: " << external_project << '\n';
        }
        std::cout << "LauncherProjectBrowserSmoke PASS\n";
        passed = true;
        }
    }
    catch (const std::exception &error)
    {
        std::cerr << "LauncherProjectBrowserSmoke FAIL: " << error.what() << '\n';
    }
    Allocator::Shutdown();
    // Keep LogMgr alive through CRT teardown; reflected Type statics may still report final diagnostics.
    return passed ? 0 : 1;
}
