#include "Launcher/ProjectBrowser.h"

#include "Objects/JsonArchive.h"
#include "Project/ProjectDescriptor.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"

#include <fstream>
#include <format>
#include <algorithm>
#include <cwctype>
#include <iostream>
#include <set>
#include <sstream>

#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

namespace
{
    using namespace Ailu;

    bool WriteDescriptor(const std::filesystem::path &file_path, u32 version, const Guid &guid,
                         const WString &startup_scene = {})
    {
        ProjectDescriptor descriptor;
        descriptor._file_version = version;
        descriptor._project_name = "LauncherSmoke";
        descriptor._project_guid = guid;
        descriptor._startup_scene = startup_scene;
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
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    std::cout << std::unitbuf;
    if (argc != 2)
    {
        std::cerr << "usage: LauncherProjectBrowserSmoke <artifact-directory>\n";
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

        std::set<std::filesystem::path> before;
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root))
            before.insert(entry.path().lexically_relative(root));
        const auto valid = PreflightProject(descriptor_path.wstring());
        Require(valid._is_valid && valid._display_name == "LauncherSmoke", "valid project descriptor rejected");
        const auto unicode_valid = PreflightProject(unicode_project_path.wstring());
        Require(unicode_valid._is_valid && unicode_valid._display_name == "LauncherSmoke",
                "Unicode/space project path was rejected");
        std::set<std::filesystem::path> after;
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root))
            after.insert(entry.path().lexically_relative(root));
        Require(before == after, "preflight modified fixture files or directories");
        Require(ReadText(descriptor_path) == descriptor_before, "preflight modified project descriptor contents");

        const auto bad_extension = PreflightProject((root / L"ValidProject.json").wstring());
        Require(!bad_extension._is_valid && bad_extension._error_code == "invalid_extension", "invalid extension classification failed");
        const auto missing = PreflightProject((root / L"Missing.ailuproject").wstring());
        Require(!missing._is_valid && missing._error_code == "file_missing", "missing project classification failed");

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

        Allocator::Shutdown();
        LogMgr::Shutdown();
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
