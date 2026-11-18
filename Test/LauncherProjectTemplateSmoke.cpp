#include "Launcher/ProjectBrowser.h"
#include "Project/ProjectTemplate.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <atomic>
#include <thread>

#include <Ext/rapidjson/inc/document.h>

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
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    std::cout << std::unitbuf;
    LogMgr::Init();
    Allocator::Init();
    if (argc != 3)
    {
        std::cerr << "usage: LauncherProjectTemplateSmoke <template-root> <artifact-directory>\n";
        return 2;
    }
    const fs::path template_root = fs::u8path(argv[1]);
    const fs::path artifact_root = fs::u8path(argv[2]);
    std::cout << "template smoke start\n";
    std::error_code error;
    Require(!fs::exists(artifact_root, error) && !error, "artifact directory must not already exist");
    fs::create_directories(artifact_root);
    std::cout << "artifact directory ready\n";

    Vector<ProjectTemplateInfo> templates;
    String load_error;
    Require(LoadProjectTemplates(template_root, templates, load_error), "load template manifest");
    std::cout << "manifest loaded\n";
    Require(templates.size() == 1u && templates.front()._id == "empty" && templates.front()._is_available,
            "empty template is available");

    const auto first = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), "空白 Project");
    std::cout << "first creation returned\n";
    const auto second = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), "Second Project");
    std::cout << "second creation returned\n";
    if (!second._succeeded)
        std::cerr << "second creation error: " << second._error_code << " / " << second._message << '\n';
    Require(first._succeeded && second._succeeded, "create two independent projects");
    Require(fs::is_regular_file(first._project_file) && fs::is_regular_file(second._project_file), "project descriptors committed");
    Require(fs::is_regular_file(artifact_root / L"空白 Project" / L"Assets" / L"Scenes" / L"Main.almap"), "startup scene copied");
    {
        std::ifstream scene_input(artifact_root / L"空白 Project" / L"Assets" / L"Scenes" / L"Main.almap", std::ios::binary);
        const String scene_text((std::istreambuf_iterator<char>(scene_input)), std::istreambuf_iterator<char>());
        rapidjson::Document scene_document;
        scene_document.Parse(scene_text.c_str(), scene_text.size());
        Require(scene_document.IsObject() && scene_document.HasMember("_header") &&
            scene_document["_header"].HasMember("_asset_type") &&
            String(scene_document["_header"]["_asset_type"].GetString()) == "Ailu::SceneManagement::Scene",
            "startup scene uses the registered scene asset type");
    }
    Require(!fs::exists(artifact_root / L"空白 Project" / L"Library"), "template cache not copied");

    const auto first_preflight = Editor::PreflightProject(first._project_file);
    const auto second_preflight = Editor::PreflightProject(second._project_file);
    Require(first_preflight._is_valid && second_preflight._is_valid, "created descriptors pass launcher preflight");
    Require(first_preflight._project_guid != second_preflight._project_guid, "new projects have distinct GUIDs");
    Require(first_preflight._startup_scene == L"project://Scenes/Main.almap", "startup scene uses project URI");

    const auto conflict = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), "Second Project");
    Require(!conflict._succeeded && conflict._error_code == "destination_exists", "existing destination preserved");
    const auto invalid_name = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), "CON");
    Require(!invalid_name._succeeded && invalid_name._error_code == "invalid_name", "Windows reserved name rejected");

    const auto linked_template_root = artifact_root / L"linked-template-root";
    fs::copy(template_root, linked_template_root, fs::copy_options::recursive);
    const auto outside_file = artifact_root / L"outside-template.txt";
    {
        std::ofstream output(outside_file, std::ios::binary | std::ios::trunc);
        output << "outside";
    }
    const auto link_path = linked_template_root / L"empty" / L"Assets" / L"outside.txt";
    fs::create_symlink(outside_file, link_path, error);
    if (!error)
    {
        const auto link_escape = CreateProjectFromTemplate(linked_template_root, "empty", artifact_root.wstring(), "Linked Project");
        if (!link_escape._succeeded)
            std::cout << "template link failure: " << link_escape._message << '\n';
        Require(!link_escape._succeeded, "template symlink rejected during copy");
        std::cout << "template symlink rejection PASS\n";
        for (const auto &entry : fs::directory_iterator(artifact_root))
            Require(!entry.path().filename().wstring().starts_with(L".ailu-create-"), "failed transaction staging cleaned");
    }
    else
        std::cout << "template symlink rejection NOT RUN: " << error.message() << '\n';

    const auto serialization_template_root = artifact_root / L"serialization-template-root";
    fs::copy(template_root, serialization_template_root, fs::copy_options::recursive);
    fs::create_directories(serialization_template_root / L"empty" / L"Config" / L"ProjectSettings.json");
    {
        std::ofstream output(serialization_template_root / L"empty" / L"Config" / L"ProjectSettings.json" / L"sentinel.txt",
                             std::ios::binary | std::ios::trunc);
        output << "not a settings file";
    }
    const auto serialization_failure = CreateProjectFromTemplate(
        serialization_template_root, "empty", artifact_root.wstring(), "Serialization Failure");
    if (serialization_failure._succeeded || serialization_failure._error_code != "creation_failed")
        std::cout << "serialization failure result: " << serialization_failure._error_code << " / "
                  << serialization_failure._message << " (code_size=" << serialization_failure._error_code.size()
                  << ", message_size=" << serialization_failure._message.size()
                  << ", succeeded=" << serialization_failure._succeeded << ")\n";
    Require(!serialization_failure._succeeded && serialization_failure._error_code == "creation_failed",
            "serialization failure is reported");
    for (const auto &entry : fs::directory_iterator(artifact_root))
        Require(!entry.path().filename().wstring().starts_with(L".ailu-create-"), "serialization failure staging cleaned");

    const auto race_template_root = artifact_root / L"race-template-root";
    fs::copy(template_root, race_template_root, fs::copy_options::recursive);
    const auto race_content = race_template_root / L"empty" / L"Assets" / L"RaceData";
    fs::create_directories(race_content);
    for (u32 index = 0u; index < 512u; ++index)
    {
        std::ofstream output(race_content / (std::to_wstring(index) + L".txt"), std::ios::binary | std::ios::trunc);
        output << index;
    }
    const fs::path race_destination = artifact_root / L"Commit Race";
    std::atomic_bool stop_racer = false;
    std::atomic_bool race_target_created = false;
    std::thread racer([&]
    {
        while (!stop_racer.load())
        {
            std::error_code scan_error;
            for (const auto &entry : fs::directory_iterator(artifact_root, scan_error))
            {
                if (entry.path().filename().wstring().starts_with(L".ailu-create-"))
                {
                    std::error_code create_error;
                    if (fs::create_directory(race_destination, create_error) && !create_error)
                    {
                        std::ofstream sentinel(race_destination / L"keep.txt", std::ios::binary | std::ios::trunc);
                        sentinel << "preserve";
                        race_target_created = sentinel.good();
                    }
                    return;
                }
            }
            std::this_thread::yield();
        }
    });
    const auto commit_race = CreateProjectFromTemplate(race_template_root, "empty", artifact_root.wstring(), "Commit Race");
    stop_racer = true;
    racer.join();
    Require(race_target_created && !commit_race._succeeded && commit_race._error_code == "destination_exists",
            "destination race rejected");
    std::ifstream race_sentinel(race_destination / L"keep.txt", std::ios::binary);
    Require(String((std::istreambuf_iterator<char>(race_sentinel)), std::istreambuf_iterator<char>()) == "preserve",
            "racing destination contents preserved");
    for (const auto &entry : fs::directory_iterator(artifact_root))
        Require(!entry.path().filename().wstring().starts_with(L".ailu-create-"), "commit race staging cleaned");

    const auto cancellation_template_root = artifact_root / L"cancellation-template-root";
    fs::copy(template_root, cancellation_template_root, fs::copy_options::recursive);
    const auto cancellation_content = cancellation_template_root / L"empty" / L"Assets" / L"CancelData";
    fs::create_directories(cancellation_content);
    for (u32 index = 0u; index < 2048u; ++index)
    {
        std::ofstream output(cancellation_content / (std::to_wstring(index) + L".txt"), std::ios::binary | std::ios::trunc);
        output << index;
    }
    std::atomic_bool cancel_requested = false;
    std::atomic_bool stop_cancel_racer = false;
    std::atomic_bool cancel_seen_staging = false;
    std::thread cancel_racer([&]
    {
        while (!stop_cancel_racer.load())
        {
            std::error_code scan_error;
            for (const auto &entry : fs::directory_iterator(artifact_root, scan_error))
            {
                if (entry.path().filename().wstring().starts_with(L".ailu-create-"))
                {
                    cancel_seen_staging = true;
                    cancel_requested.store(true, std::memory_order_relaxed);
                    return;
                }
            }
            std::this_thread::yield();
        }
    });
    const auto cancelled = CreateProjectFromTemplate(cancellation_template_root, "empty", artifact_root.wstring(),
                                                      "Cancelled During Copy", &cancel_requested);
    stop_cancel_racer = true;
    cancel_racer.join();
    Require(cancel_seen_staging && !cancelled._succeeded && cancelled._error_code == "cancelled",
            "copy cancellation observed between files");
    Require(!fs::exists(artifact_root / L"Cancelled During Copy"), "cancelled copy was not committed");
    for (const auto &entry : fs::directory_iterator(artifact_root))
        Require(!entry.path().filename().wstring().starts_with(L".ailu-create-"), "cancelled copy staging cleaned");
    std::cout << "LauncherProjectTemplateSmoke PASS\n";
    return 0;
}
