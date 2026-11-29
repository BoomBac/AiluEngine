#include "Launcher/ProjectBrowser.h"
#include "Project/ProjectTemplate.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Log.h"
#include "Project/Project.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <atomic>
#include <map>
#include <thread>
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#pragma comment(lib, "Advapi32.lib")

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

    uint64_t HashFileFnv64(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        uint64_t hash = 14695981039346656037ull;
        char buffer[4096];
        while (input.read(buffer, sizeof(buffer)) || input.gcount() > 0)
        {
            const std::streamsize count = input.gcount();
            for (std::streamsize index = 0; index < count; ++index)
            {
                hash ^= static_cast<unsigned char>(buffer[index]);
                hash *= 1099511628211ull;
            }
        }
        return hash;
    }

    std::map<fs::path, uint64_t> SnapshotTreeHashes(const fs::path &root)
    {
        std::map<fs::path, uint64_t> snapshot;
        for (const auto &entry : fs::recursive_directory_iterator(root))
        {
            const auto relative = entry.path().lexically_relative(root);
            snapshot[relative] = entry.is_regular_file() ? HashFileFnv64(entry.path()) : 0ull;
        }
        return snapshot;
    }

    struct ScopedDenyDirWrite
    {
        fs::path _dir;
        PSECURITY_DESCRIPTOR _sd = nullptr;
        PACL _old_dacl = nullptr;
        PACL _new_dacl = nullptr;
        bool _active = false;

        bool Apply(const fs::path &dir)
        {
            _dir = dir;
            HANDLE token = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
                return false;
            DWORD size = 0;
            GetTokenInformation(token, TokenUser, nullptr, 0, &size);
            std::vector<BYTE> user_buf(size);
            if (!GetTokenInformation(token, TokenUser, user_buf.data(), size, &size))
            {
                CloseHandle(token);
                return false;
            }
            CloseHandle(token);
            PSID user_sid = reinterpret_cast<TOKEN_USER *>(user_buf.data())->User.Sid;
            if (GetNamedSecurityInfoW(_dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                      nullptr, nullptr, &_old_dacl, nullptr, &_sd) != ERROR_SUCCESS)
                return false;
            EXPLICIT_ACCESSW ea{};
            ea.grfAccessPermissions = FILE_ADD_SUBDIRECTORY | FILE_WRITE_DATA | FILE_ADD_FILE;
            ea.grfAccessMode = DENY_ACCESS;
            ea.grfInheritance = NO_INHERITANCE;
            ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
            ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
            ea.Trustee.ptstrName = static_cast<LPWSTR>(user_sid);
            if (SetEntriesInAclW(1, &ea, _old_dacl, &_new_dacl) != ERROR_SUCCESS)
                return false;
            if (SetNamedSecurityInfoW(const_cast<LPWSTR>(_dir.c_str()), SE_FILE_OBJECT,
                                      DACL_SECURITY_INFORMATION, nullptr, nullptr, _new_dacl, nullptr) != ERROR_SUCCESS)
                return false;
            _active = true;
            return true;
        }

        ~ScopedDenyDirWrite()
        {
            if (_active && _old_dacl != nullptr)
                SetNamedSecurityInfoW(const_cast<LPWSTR>(_dir.c_str()), SE_FILE_OBJECT,
                                      DACL_SECURITY_INFORMATION, nullptr, nullptr, _old_dacl, nullptr);
            if (_new_dacl != nullptr)
                LocalFree(_new_dacl);
            if (_sd != nullptr)
                LocalFree(_sd);
        }
    };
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

    const auto template_hashes_before = SnapshotTreeHashes(template_root);

    Vector<ProjectTemplateInfo> templates;
    String load_error;
    Require(LoadProjectTemplates(template_root, templates, load_error), "load template manifest");
    std::cout << "manifest loaded\n";
    Require(!templates.empty() && templates.front()._id == "empty" && templates.front()._is_available,
            "empty template is available");

    for (const String project_name : {String("empty"), String("EMPTY")})
    {
        const auto parent = artifact_root / (project_name == "empty" ? L"descriptor-match-lower" : L"descriptor-match-upper");
        fs::create_directories(parent);
        const auto matching_name = CreateProjectFromTemplate(template_root, "empty", parent.wstring(), project_name);
        Require(matching_name._succeeded && fs::is_regular_file(matching_name._project_file),
                "project name equal to the source descriptor, including Windows case aliases, retains the new descriptor");
    }
    {
        const auto settings_template_root = artifact_root / L"settings-template-root";
        fs::copy(template_root, settings_template_root, fs::copy_options::recursive);
        const auto seed_path = settings_template_root / L"empty" / L"Config" / L"ProjectSettings.json";
        const String seed = "{\"_tags\":[\"Untagged\",\"MainCamera\",\"TemplateSeed\"]}\n";
        std::ofstream(seed_path, std::ios::binary | std::ios::trunc) << seed;
        const auto created = CreateProjectFromTemplate(settings_template_root, "empty", artifact_root.wstring(), "Settings Seed");
        Require(created._succeeded, "project with persisted settings seed is created");
        Require(HashFileFnv64(seed_path) == HashFileFnv64(artifact_root / L"Settings Seed" / L"Config" / L"ProjectSettings.json"),
                "template project settings bytes are preserved");
        Project project;
        Require(project.Load(created._project_file) && project.Settings().HasTag("TemplateSeed"), "preserved project settings are effective after normal load");
        std::ofstream(seed_path, std::ios::binary | std::ios::trunc) << "{invalid settings";
        const auto invalid = CreateProjectFromTemplate(settings_template_root, "empty", artifact_root.wstring(), "Invalid Settings Seed");
        Require(!invalid._succeeded && invalid._error_code == "creation_failed" && !fs::exists(artifact_root / L"Invalid Settings Seed"),
                "invalid settings seed rejects creation and is not silently overwritten with defaults");
        std::ofstream(seed_path, std::ios::binary | std::ios::trunc) << "{\"_tags\":false}";
        const auto wrong_type = CreateProjectFromTemplate(settings_template_root, "empty", artifact_root.wstring(), "Wrong Settings Type");
        Require(!wrong_type._succeeded && wrong_type._error_code == "creation_failed" && !fs::exists(artifact_root / L"Wrong Settings Type"),
                "wrong settings array type is rejected before project publication");
    }

    for (const auto &entry : templates)
    {
        Require(entry._is_available, "every installed template is available");
        if (entry._id == "empty")
            continue;
        const String project_name = "Sample-" + entry._id;
        const auto created = CreateProjectFromTemplate(template_root, entry._id, artifact_root.wstring(), project_name);
        Require(created._succeeded, "create complete game project through the template API");
        Require(Editor::PreflightProject(created._project_file)._is_valid, "sample project passes launcher preflight");
        const auto project_root = fs::path(created._project_file).parent_path();
        const auto seed = entry._content_directory / L"Config" / L"TemplateAssetDatabase.json";
        Require(fs::is_regular_file(seed), "game template contains its persistent asset registry seed");
        Require(HashFileFnv64(seed) == HashFileFnv64(project_root / L"Library" / L"AssetDatabase.json"),
                "creation installs the complete asset registry without an authoring step");
        for (const auto &file : fs::recursive_directory_iterator(entry._content_directory / L"Assets"))
        {
            if (file.is_regular_file())
                Require(HashFileFnv64(file.path()) == HashFileFnv64(project_root / L"Assets" / file.path().lexically_relative(entry._content_directory / L"Assets")),
                        "every authored asset and source sidecar is copied unchanged");
        }
        std::cout << "sample creation PASS: " << entry._id << '\n';
    }

    const auto first = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), "空白 Project");
    std::cout << "first creation returned\n";
    const auto second = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), "Second Project");
    std::cout << "second creation returned\n";
    if (!second._succeeded)
        std::cerr << "second creation error: " << second._error_code << " / " << second._message << '\n';
    Require(first._succeeded && second._succeeded, "create two independent projects");
    Require(fs::is_regular_file(first._project_file) && fs::is_regular_file(second._project_file), "project descriptors committed");
    {
        Project project;
        Require(project.Load(first._project_file), "new template project loads");
        Require(project.Descriptor()._engine_version == GetEngineBuildIdentity()._product_version &&
            project.Descriptor()._created_engine_version == GetEngineBuildIdentity()._product_version,
            "template creation and save sources use loaded Engine version");
    }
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
    for (const char *bad_name : {"", "   ", "CON", "NUL", "COM1", "LPT1", "bad<name", "a/b", "a\\b", "foo.", "foo ", ".."})
    {
        const auto rejected = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), bad_name);
        Require(!rejected._succeeded && rejected._error_code == "invalid_name", "invalid project name rejected");
    }
    {
        const String long_name(250u, 'A');
        const auto too_long = CreateProjectFromTemplate(template_root, "empty", artifact_root.wstring(), long_name);
        Require(!too_long._succeeded && too_long._error_code == "path_too_long", "overlong component rejected");
    }
    {
        const auto file_parent = artifact_root / L"parent-is-file.txt";
        std::ofstream(file_parent, std::ios::binary | std::ios::trunc) << "not a dir";
        const auto bad_parent = CreateProjectFromTemplate(template_root, "empty", file_parent.wstring(), "ChildProj");
        Require(!bad_parent._succeeded && bad_parent._error_code == "invalid_parent", "file-as-parent rejected");
    }
    {
        const auto unwritable_parent = artifact_root / L"unwritable-parent";
        fs::create_directories(unwritable_parent);
        ScopedDenyDirWrite deny_guard;
        Require(deny_guard.Apply(unwritable_parent), "apply deny-write DACL on test parent directory");
        const auto unwritable = CreateProjectFromTemplate(template_root, "empty", unwritable_parent.wstring(), "BlockedProj");
        Require(!unwritable._succeeded && unwritable._error_code == "staging_failed",
                "unwritable parent directory rejected cleanly");
        Require(fs::is_empty(unwritable_parent), "unwritable parent directory left clean");
    }

    {
        const auto bad_manifest_root = artifact_root / L"bad-manifest-root";
        fs::create_directories(bad_manifest_root);
        std::ofstream(bad_manifest_root / L"templates.json", std::ios::binary | std::ios::trunc) << "{not-json";
        Vector<ProjectTemplateInfo> bad_templates;
        String bad_error;
        Require(!LoadProjectTemplates(bad_manifest_root, bad_templates, bad_error) && !bad_error.empty(),
                "malformed template manifest rejected");
    }
    {
        const auto future_manifest_root = artifact_root / L"future-manifest-root";
        fs::create_directories(future_manifest_root);
        std::ofstream(future_manifest_root / L"templates.json", std::ios::binary | std::ios::trunc)
            << R"({"version":99,"templates":[]})";
        Vector<ProjectTemplateInfo> future_templates;
        String future_error;
        Require(!LoadProjectTemplates(future_manifest_root, future_templates, future_error) && !future_error.empty(),
                "future template manifest version rejected");
    }
    {
        const auto dup_manifest_root = artifact_root / L"dup-manifest-root";
        fs::copy(template_root, dup_manifest_root, fs::copy_options::recursive);
        std::ofstream(dup_manifest_root / L"templates.json", std::ios::binary | std::ios::trunc)
            << R"({"version":1,"templates":[)"
            << R"({"id":"empty","name":"E1","description":"d","content_directory":"empty","project_descriptor":"empty.ailuproject","startup_scene":"project://Scenes/Main.almap"},)"
            << R"({"id":"empty","name":"E2","description":"d","content_directory":"empty","project_descriptor":"empty.ailuproject","startup_scene":"project://Scenes/Main.almap"}]})";
        Vector<ProjectTemplateInfo> dup_templates;
        String dup_error;
        Require(!LoadProjectTemplates(dup_manifest_root, dup_templates, dup_error) && !dup_error.empty(),
                "duplicate template ID rejected");
    }
    {
        const auto missing_scene_root = artifact_root / L"missing-scene-template-root";
        fs::copy(template_root, missing_scene_root, fs::copy_options::recursive);
        fs::remove(missing_scene_root / L"empty" / L"Assets" / L"Scenes" / L"Main.almap");
        Vector<ProjectTemplateInfo> missing_scene_templates;
        String missing_scene_error;
        Require(LoadProjectTemplates(missing_scene_root, missing_scene_templates, missing_scene_error) &&
                missing_scene_templates.size() == templates.size() && !missing_scene_templates.front()._is_available &&
                !missing_scene_templates.front()._unavailable_reason.empty(),
                "template with missing startup scene marked unavailable");
        const auto missing_scene_create = CreateProjectFromTemplate(
            missing_scene_root, "empty", artifact_root.wstring(), "MissingSceneProj");
        Require(!missing_scene_create._succeeded && missing_scene_create._error_code == "template_unavailable" &&
                !fs::exists(artifact_root / L"MissingSceneProj"),
                "creation from template with missing startup scene rejected");
    }
    {
        const auto traversal_template_root = artifact_root / L"traversal-template-root";
        fs::copy(template_root, traversal_template_root, fs::copy_options::recursive);
        std::ofstream(traversal_template_root / L"templates.json", std::ios::binary | std::ios::trunc)
            << R"({"version":1,"templates":[{"id":"empty","name":"Escape","description":"d","content_directory":"../empty","project_descriptor":"empty.ailuproject","startup_scene":"project://Scenes/Main.almap"}]})";
        Vector<ProjectTemplateInfo> traversal_templates;
        String traversal_error;
        Require(LoadProjectTemplates(traversal_template_root, traversal_templates, traversal_error) &&
                traversal_templates.size() == 1u && !traversal_templates.front()._is_available,
                "template content_directory traversal rejected");
    }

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
    const auto template_hashes_after = SnapshotTreeHashes(template_root);
    Require(template_hashes_before == template_hashes_after, "template source tree was modified during tests");
    std::cout << "LauncherProjectTemplateSmoke PASS\n";
    return 0;
}
