#include "Framework/Common/ThreadPool.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "AssetHandlerFixture.h"
#include "Assets/AssetHandlers.h"
#include "Assets/WidgetAuthoring.h"

#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Project/ProjectTemplate.h"
#include "UI/Basic.h"
#include "UI/Container.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace
{
    namespace fs = std::filesystem;
    using namespace Ailu;
    namespace Authoring = Ailu::Editor::WidgetAuthoring;

    struct Check
    {
        String _name;
        bool _passed = false;
    };

    Vector<Check> s_checks;

    void Require(bool condition, const String &message)
    {
        s_checks.push_back({message, condition});
        if (!condition)
            throw std::runtime_error(message);
    }

    String Read(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            throw std::runtime_error("Cannot read fixture: " + path.string());
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    void Write(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output.good())
            throw std::runtime_error("Cannot write fixture: " + path.string());
    }

    String WidgetBody(const Ref<WidgetAsset> &asset)
    {
        WidgetAssetDocument document;
        document._design_size = asset->DesignSize();
        document._root = asset->RootRef();
        JsonArchive archive;
        for (const auto &property : WidgetAssetDocument::StaticType()->GetProperties())
            property.Serialize(&document, archive);
        rapidjson::Document json;
        const String text = archive.SaveToString();
        json.Parse(text.data(), text.size());
        if (!json.IsObject())
            throw std::runtime_error("Serialized widget body must be a JSON object");
        json.RemoveMember("_header");
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        json.Accept(writer);
        return String(buffer.GetString(), buffer.GetSize());
    }

    Ref<WidgetAsset> MakeNamedWidget(const String &name)
    {
        auto widget = MakeRef<WidgetAsset>(name);
        widget->SetDesignSize({640.0f, 360.0f});
        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");
        auto *label = root->AddChild<UI::Text>(name);
        label->Name("Label");
        auto *button = root->AddChild<UI::Button>("Continue");
        button->Name("ContinueButton");
        widget->SetRoot(root);
        return widget;
    }

    UI::Text *Label(const Ref<WidgetAsset> &widget)
    {
        for (const auto &child : widget->Root()->GetChildren())
            if (child->Name() == "Label")
                return dynamic_cast<UI::Text *>(child.get());
        return nullptr;
    }

    void InitializeResources(const fs::path &root)
    {
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        config._validate_builtin_roots = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only project resource initialization");
    }

    void ShutdownResources()
    {
        if (AssetSystem::TryGet() == nullptr)
            return;
        AssetSystem::Get().BeginShutdown();
        AssetSystem::Get().Drain();
        AssetSystem::Get().ReleaseRuntimeResources();
        AssetSystem::Shutdown();
    }

    void WriteReport(const fs::path &path, const std::map<String, Guid> &identities, const String &failure)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("passed"); writer.Bool(failure.empty());
        writer.Key("failure"); writer.String(failure.c_str());
        writer.Key("mode"); writer.String("CPU-only authoring and instance-clone smoke; GUI/Play/render not run");
        writer.Key("project"); writer.String("project/project.ailuproject");
        writer.Key("startup_scene"); writer.String("project://Scenes/Main.almap");
        writer.Key("checks"); writer.StartArray();
        for (const auto &check : s_checks)
        {
            writer.StartObject();
            writer.Key("name"); writer.String(check._name.c_str());
            writer.Key("passed"); writer.Bool(check._passed);
            writer.EndObject();
        }
        writer.EndArray();
        writer.Key("widget_guids"); writer.StartObject();
        for (const auto &[uri, guid] : identities)
        {
            writer.Key(uri.c_str()); writer.String(guid.ToString().c_str());
        }
        writer.EndObject();
        writer.EndObject();
        Write(path, String(buffer.GetString(), buffer.GetSize()));
    }
}

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    if (argc != 3)
    {
        std::cerr << "usage: WidgetAuthoringSmoke <new-artifact-directory> <template-root>\n";
        return 2;
    }
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    const fs::path template_root = fs::absolute(argv[2]).lexically_normal();
    if (fs::exists(root))
    {
        std::cerr << "Artifact directory must be new\n";
        return 2;
    }
    fs::create_directories(root / "EngineRes");
    fs::current_path(root);
    Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
    const fs::path database = root / "project/Library/AssetDatabase.json";
    const fs::path profiles = root / "project/Config/BuildProfiles.json";
    const String profiles_before = R"({"version":1,"profiles":{"development":{"platform":"windows_x64","configuration":"development",
"scenes":["project://Scenes/Main.almap"],"additionalAssets":[],"dynamicReferencePolicy":"warn","packageFormat":"loose"}}})";
    std::map<String, Guid> identities;
    String failure;
    LogMgr::Init();
    Allocator::Init();
    TimeMgr::Init();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    try
    {
        const auto project = CreateProjectFromTemplate(template_root, "empty", root.wstring(), "project");
        Require(project._succeeded && fs::is_regular_file(root / "project/Assets/Scenes/Main.almap"),
                "public Empty template creates a real Editor project and startup Scene");
        fs::create_directories(root / "project/Assets/Widgets");
        fs::create_directories(root / "project/Library");
        Write(profiles, profiles_before);
        InitializeResources(root);
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "public resource API initializes the empty project index");
        const String database_before_invalid_paths = Read(database);
        const u64 assets_before_invalid_paths = AssetSystem::Get().AssetNum();
        for (const char *invalid_uri : {"project://Widgets/NUL.alasset", "project://CON/Child.alasset"})
        {
            const auto rejected = Authoring::Create(invalid_uri);
            Require(!rejected._success && rejected._code == "widget_path_invalid" &&
                    AssetSystem::Get().AssetNum() == assets_before_invalid_paths && Read(database) == database_before_invalid_paths,
                    String("Win32 device path rejected without registration or database write: ") + invalid_uri);
        }
        const std::array<const char *, 5> names = {"HUD", "MainMenu", "Pause", "Upgrade", "Result"};
        for (const char *name : names)
        {
            const String uri = "project://Widgets/" + String(name) + ".alasset";
            const String body = WidgetBody(MakeNamedWidget(name));
            const auto created = Authoring::Create(uri, body);
            Require(created._success && !created._reused && !created._guid.IsEmpty(), String("create and save ") + name);
            const Guid guid = created._guid;
            identities.emplace(uri, guid);
            Require(!guid.IsEmpty() && AssetSystem::Get().Database().Find(uri)->_guid == created._guid, String("registered stable owner ") + name);
            auto widget = AssetSystem::Get().GetHandle<WidgetAsset>(created._guid).ResolveMutableSnapshot();
            Require(widget != nullptr && Label(widget) != nullptr && Label(widget)->GetText() == name, String("authored tree ") + name);
            const auto first = widget->CreateInstance();
            const auto second = widget->CreateInstance();
            Require(first != nullptr && second != nullptr && first->Root() != widget->Root() && first->Root() != second->Root(),
                    String("independent runtime instance clones ") + name);
            const String saved = Read(AssetSystem::GetResSysPath(uri));
            const auto repeated = Authoring::Create(uri);
            Require(repeated._success && repeated._reused && repeated._guid == guid && Read(AssetSystem::GetResSysPath(uri)) == saved,
                    String("default repeat preserves file and GUID ") + name);
            const auto repeated_body = Authoring::Create(uri, body);
            Require(repeated_body._success && repeated_body._reused && repeated_body._guid == guid &&
                    Read(AssetSystem::GetResSysPath(uri)) == saved, String("same-content repeat preserves file and GUID ") + name);
        }

        const String hud_uri = "project://Widgets/HUD.alasset";
        const String original_hud = Read(AssetSystem::GetResSysPath(hud_uri));
        const String original_database = Read(database);
        const auto conflict = Authoring::Create(hud_uri, WidgetBody(MakeNamedWidget("Different content")));
        Require(!conflict._success && Read(AssetSystem::GetResSysPath(hud_uri)) == original_hud && Read(database) == original_database,
                "same-name different content refuses overwrite and preserves database");
        const auto hud_session = AssetSystem::Get().Authoring().BeginEdit(identities.at(hud_uri));
        auto hud_widget = std::dynamic_pointer_cast<WidgetAsset>(hud_session->_working);
        Label(hud_widget)->SetText("HUD updated");

        Require(AssetSystem::Get().Authoring().Save(*hud_session) && hud_session->_guid == identities.at(hud_uri), "text save preserves existing asset GUID");

        const String legacy_uri = "project://Widgets/Existing.alasset";
        const Guid legacy_guid = Guid::Generate();
        AssetRecord legacy;
        legacy._guid = legacy_guid;
        legacy._uri = legacy_uri;
        legacy._type = WidgetAsset::StaticType();
        AssetSaveContext legacy_save;
        legacy_save._record = &legacy;
        legacy_save._snapshot = MakeNamedWidget("Existing");
        legacy_save._storage = &AssetSystem::Get().Storage();
        legacy_save._database = &AssetSystem::Get().Database();
        legacy_save._registry = &AssetSystem::Get().GetAssetRegistry();
        legacy_save._system_path = AssetSystem::GetResSysPath(legacy_uri);
        WidgetAssetHandler legacy_handler;
        Require(Test::WriteFixtureDocument(legacy_save._system_path, static_cast<IAssetHandler &>(legacy_handler).Save(legacy_save)), "write existing legitimate unregistered Widget through handler");
        Require(!AssetSystem::Get().Database().Find(legacy_uri), "unregistered document has no database entry");
        const String legacy_before = Read(AssetSystem::GetResSysPath(legacy_uri));
        const auto registered = Authoring::RegisterExisting(legacy_uri);
        Require(registered._success && !registered._guid.IsEmpty() && registered._guid == legacy_guid &&
                Read(AssetSystem::GetResSysPath(legacy_uri)) == legacy_before, "register existing document preserves original GUID and bytes");
        identities.emplace(legacy_uri, legacy_guid);
        const auto registered_again = Authoring::RegisterExisting(legacy_uri);
        Require(registered_again._success && registered_again._reused && registered_again._guid == legacy_guid,
                "repeated registration reuses the existing owner");

        const String duplicate_uri = "project://Widgets/DuplicateGuid.alasset";
        AssetRecord duplicate;
        duplicate._guid = legacy_guid;
        duplicate._uri = duplicate_uri;
        duplicate._type = WidgetAsset::StaticType();
        AssetSaveContext duplicate_save;
        duplicate_save._record = &duplicate;
        duplicate_save._snapshot = MakeNamedWidget("Duplicate");
        duplicate_save._storage = &AssetSystem::Get().Storage();
        duplicate_save._database = &AssetSystem::Get().Database();
        duplicate_save._registry = &AssetSystem::Get().GetAssetRegistry();
        duplicate_save._system_path = AssetSystem::GetResSysPath(duplicate_uri);
        WidgetAssetHandler duplicate_handler;
        Require(Test::WriteFixtureDocument(duplicate_save._system_path, static_cast<IAssetHandler &>(duplicate_handler).Save(duplicate_save)), "write duplicate-GUID import fixture through handler");
        const String duplicate_before = Read(AssetSystem::GetResSysPath(duplicate_uri));
        const String database_before_conflict = Read(database);
        const auto duplicate_result = Authoring::RegisterExisting(duplicate_uri);
        Require(!duplicate_result._success && !AssetSystem::Get().Database().Find(duplicate_uri) &&
                AssetSystem::Get().Database().Find(legacy_uri)->_guid == legacy_guid && Read(database) == database_before_conflict &&
                Read(AssetSystem::GetResSysPath(duplicate_uri)) == duplicate_before, "GUID conflict preserves owner, source bytes and database");

        const fs::path database_backup = database.wstring() + L".backup";
        fs::rename(database, database_backup);
        fs::create_directory(database);
        const String failed_uri = "project://Widgets/Retry.alasset";
        const auto failed = Authoring::Create(failed_uri);
        const bool no_partial_asset = !failed._success && !AssetSystem::Get().Database().Find(failed_uri) &&
                                      !fs::exists(AssetSystem::GetResSysPath(failed_uri));
        fs::remove(database);
        fs::rename(database_backup, database);
        Require(no_partial_asset, "database save failure leaves no file or registered owner");
        Require(Read(database) == database_before_conflict, "failed database commit preserves previous database bytes");
        const auto retried = Authoring::Create(failed_uri);
        Require(retried._success && !retried._guid.IsEmpty(), "retry after database failure succeeds");
        identities.emplace(failed_uri, retried._guid);

        const String blocked_uri = "project://Blocked/Retry.alasset";
        Write(root / "project/Assets/Blocked", "parent is deliberately a file");
        const auto blocked = Authoring::Create(blocked_uri);
        Require(!blocked._success && !AssetSystem::Get().Database().Find(blocked_uri), "file save failure leaves no registered owner");
        fs::remove(root / "project/Assets/Blocked");
        const auto unblocked = Authoring::Create(blocked_uri);
        Require(unblocked._success && !unblocked._guid.IsEmpty(), "retry after file save failure succeeds");
        identities.emplace(blocked_uri, unblocked._guid);
        Require(Read(profiles) == profiles_before, "creation and registration do not modify profile additionalAssets");
        ShutdownResources();

        InitializeResources(root);
        for (const auto &[uri, guid] : identities)
        {
            const auto entry = AssetSystem::Get().Database().Find(uri);
            Require(entry && entry->_guid == guid, "reopen resolves original URI/GUID: " + uri);
            auto loaded = AssetSystem::Get().LoadSnapshot<WidgetAsset>(uri);
            Require(loaded != nullptr && loaded->CreateInstance() != nullptr, "reopen loads and instantiates: " + uri);
            Require(AssetSystem::Get().GuidToAssetPath(guid) == uri && AssetSystem::Get().LoadSnapshot<WidgetAsset>(guid) == loaded,
                    "reopen GUID load resolves the same owner: " + uri);
        }
        auto reopened_hud = AssetSystem::Get().LoadSnapshot<WidgetAsset>(hud_uri);
        Require(Label(reopened_hud) != nullptr && Label(reopened_hud)->GetText() == "HUD updated", "text edit survives resource-manager restart");
        Require(Read(profiles) == profiles_before, "reopen retains unchanged additionalAssets");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << '\n';
        const fs::path backup = database.wstring() + L".backup";
        if (fs::exists(backup))
        {
            if (fs::is_empty(database))
                fs::remove(database);
            if (!fs::exists(database))
                fs::rename(backup, database);
        }
    }
    ShutdownResources();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    WriteReport(root / "report.json", identities, failure);
    std::cout << (failure.empty() ? "PASS" : "FAIL") << ": " << s_checks.size() << " Widget authoring checks\n";
    return failure.empty() ? 0 : 1;
}
