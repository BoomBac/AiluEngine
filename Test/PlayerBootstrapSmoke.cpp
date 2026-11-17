#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Project/ProjectManager.h"

#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace Ailu;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }
}

int main(int argc, char **argv)
{
    const bool preserve_artifacts = argc >= 2;
    const std::filesystem::path artifact_parent = preserve_artifacts
        ? std::filesystem::absolute(std::filesystem::path(argv[1]))
        : std::filesystem::temp_directory_path();
    const std::filesystem::path fixture_root = artifact_parent / "PlayerBootstrapSmoke";
    if (!preserve_artifacts)
        std::filesystem::remove_all(fixture_root);
    std::filesystem::create_directories(fixture_root / "Data" / "Project");
    std::filesystem::create_directories(fixture_root / "UserData");

    LogMgr::Init();
    ProjectManager::Init();

    int result = 0;
    try
    {
        auto &project_manager = ProjectManager::Get();
        const WString project_root = PathUtils::NormalizeDirectoryPath(fixture_root.wstring());
        const WString asset_root = PathUtils::NormalizeDirectoryPath((fixture_root / "Data" / "Project").wstring());
        const WString user_data_root = PathUtils::NormalizeDirectoryPath((fixture_root / "UserData").wstring());
        Require(project_manager.OpenRuntimeProject(project_root, asset_root, user_data_root, L"project://Scenes/main.almap"),
                "runtime project open");
        Require(project_manager.HasOpenedProject(), "runtime project is available");

        const Project &project = project_manager.CurrentProject();
        Require(project.IsReadOnly(), "runtime project is read-only");
        Require(project.RootDirectory() == project_root, "runtime project root");
        Require(PathUtils::NormalizePathWithoutTrailingSlash(project.AssetDirectory()) ==
                    PathUtils::NormalizePathWithoutTrailingSlash(asset_root), "runtime asset root");
        Require(PathUtils::NormalizePathWithoutTrailingSlash(project.SavedDirectory()) ==
                    PathUtils::NormalizePathWithoutTrailingSlash(user_data_root), "runtime user data root");
        Require(project.Descriptor()._startup_scene == L"project://Scenes/main.almap", "runtime startup scene");
        Require(!project.Save(), "runtime project save rejected");

        std::cout << "PlayerBootstrapSmoke passed: read-only runtime project, separated roots and save protection\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "PlayerBootstrapSmoke failed: " << error.what() << '\n';
        result = 1;
    }

    ProjectManager::Shutdown();
    LogMgr::Shutdown();
    if (!preserve_artifacts)
        std::filesystem::remove_all(fixture_root);
    return result;
}
