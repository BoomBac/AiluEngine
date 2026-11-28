#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "Project/Project.h"
#include "Project/ProjectManager.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <windows.h>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;

    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << message << '\n';
            std::exit(1);
        }
    }

    String ReadFile(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        return String((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    }

    fs::path WriteProject(const fs::path &root, const char *name, const char *version_fields)
    {
        const auto directory = root / name;
        fs::create_directories(directory / "Config");
        const auto path = directory / "Version.ailuproject";
        std::ofstream(path, std::ios::binary) << "{\"_file_version\":1,\"_project_name\":\"Version\"," << version_fields
            << "\"_project_guid\":\"a0c0e24f-1b1d-4e0b-b5e6-cf064e635660\"}";
        return path;
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    if (argc != 2)
    {
        std::cerr << "usage: ProjectVersionSmoke <new-artifact-directory>\n";
        return 2;
    }
    LogMgr::Init();
    Allocator::Init();
    const fs::path root = fs::u8path(argv[1]);
    Require(!fs::exists(root), "artifact directory must be new");
    fs::create_directories(root);
    const String current_version = GetEngineBuildIdentity()._product_version;
    Require(!current_version.empty(), "Engine version is known");
    {
        const auto invalid_path = root / "non-finite.json";
        JsonArchive archive;
        archive.BeginObject("non_finite");
        archive << std::numeric_limits<f64>::quiet_NaN();
        archive.EndObject();
        Require(!archive.Save(invalid_path), "JSON save reports non-finite number serialization failure");
        const HANDLE reopened = CreateFileW(invalid_path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(reopened != INVALID_HANDLE_VALUE, "serialization failure closes the destination file");
        CloseHandle(reopened);
    }

    struct LegacyCase
    {
        const char *_name;
        const char *_fields;
        const char *_expected_version;
    };
    for (const auto &test : {LegacyCase{"missing", "", ""}, LegacyCase{"empty", "\"_engine_version\":\"\",", ""},
             LegacyCase{"legacy", "\"_engine_version\":\"0.1.0\",", "0.1.0"},
             LegacyCase{"different", "\"_engine_version\":\"99.0.0\",", "99.0.0"}})
    {
        const auto path = WriteProject(root, test._name, test._fields);
        const String before = ReadFile(path);
        Project project;
        Require(project.Load(path.wstring()), "old and different-version projects load");
        Require(project.Descriptor()._engine_version == test._expected_version, "load preserves existing save source");
        Require(project.Descriptor()._created_engine_version.empty(), "legacy creation source remains unknown");
        Require(ReadFile(path) == before, "opening a project does not write its descriptor");
        Require(!fs::exists(path.parent_path() / "Config" / "ProjectSettings.json"), "opening does not create settings");
        Require(project.Save(), "explicit project save succeeds");
        Require(project.Descriptor()._engine_version == current_version, "successful save updates in-memory source");
        Project reloaded;
        Require(reloaded.Load(path.wstring()), "saved project reloads");
        Require(reloaded.Descriptor()._engine_version == current_version && reloaded.Descriptor()._created_engine_version.empty(),
            "saved provenance round trips without inventing creation history");
        Require(reloaded.Descriptor()._file_version == 1u, "product provenance does not change project format version");
    }

    const auto created_path = WriteProject(root, "known-creation",
        "\"_engine_version\":\"0.1.0\",\"_created_engine_version\":\"0.0.8\",");
    Project created;
    Require(created.Load(created_path.wstring()) && created.Save(), "project with known creation source saves");
    Require(created.Descriptor()._created_engine_version == "0.0.8", "saving preserves known creation source");
    Project creation_reloaded;
    Require(creation_reloaded.Load(created_path.wstring()) && creation_reloaded.Descriptor()._created_engine_version == "0.0.8",
        "known creation source round trips");

    for (const bool block_settings : {true, false})
    {
        const auto path = WriteProject(root, block_settings ? "settings-failure" : "descriptor-failure", "\"_engine_version\":\"0.1.0\",");
        const String before = ReadFile(path);
        Project project;
        Require(project.Load(path.wstring()), "save-failure fixture loads");
        const auto blocked_path = block_settings ? path.parent_path() / "Config" / "ProjectSettings.json" : path;
        const HANDLE file_lock = CreateFileW(blocked_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(file_lock != INVALID_HANDLE_VALUE, "lock save destination without write sharing");
        const bool saved = project.Save();
        CloseHandle(file_lock);
        Require(!saved, "save propagates settings and descriptor write failures");
        Require(project.Descriptor()._engine_version == "0.1.0" && project.Descriptor()._created_engine_version.empty(),
            "failed save preserves in-memory provenance");
        Require(ReadFile(path) == before, "failed save preserves descriptor provenance on disk");
    }

    ProjectManager::Init();
    Require(ProjectManager::Get().CreateProject(root.wstring(), "Created Project"), "public project creation succeeds");
    const auto &new_descriptor = ProjectManager::Get().CurrentProject().Descriptor();
    Require(new_descriptor._engine_version == current_version && new_descriptor._created_engine_version == current_version,
        "public creation records creation and save sources from the loaded Engine");
    ProjectManager::Shutdown();
    std::cout << "ProjectVersionSmoke PASS\n";
    return 0;
}
