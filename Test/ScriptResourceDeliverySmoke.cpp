#include "Scene/EntitySerializer.h"
#include "Objects/Type.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/ScriptComponents.h"
#include "Render/Texture.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Common/ThreadPool.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "BuildPipeline/BuildProfileStore.h"
#include "BuildPipeline/PackageManifest.h"
#include "BuildPipeline/RuntimeSupportFiles.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Input/InputActionAsset.h"
#include "Project/ProjectTemplate.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <Windows.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    Vector<String> s_checks;

    void Require(bool condition, const String &message)
    {
        if (!condition) throw std::runtime_error(message);
        s_checks.push_back(message);
    }

    String Read(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot read " + path.string());
        return String(std::istreambuf_iterator<char>(input), {});
    }

    void Write(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output.good()) throw std::runtime_error("Cannot write " + path.string());
    }

    void WriteJson(const fs::path &path, const rapidjson::Document &document)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        document.Accept(writer);
        Write(path, String(buffer.GetString(), buffer.GetSize()));
    }

    void ShutdownResources()
    {
        if (AssetSystem::TryGet() == nullptr) return;
        AssetSystem::Get().BeginShutdown();
        AssetSystem::Get().Drain();
        AssetSystem::Get().ReleaseRuntimeResources();
        AssetSystem::Shutdown();
    }

    void InitializeSource(const fs::path &root)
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
        Require(AssetSystem::Get().Initialize(config) == 0 && AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject),
                "CPU project mounted with public index save");
    }

    std::set<Guid> Guids(const Build::BuildGraphResult &graph)
    {
        std::set<Guid> guids;
        for (const auto &node : graph._nodes) guids.emplace(node._guid);
        return guids;
    }

    void PrintDiagnostics(const Vector<Build::BuildDiagnostic> &diagnostics)
    {
        for (const auto &diagnostic : diagnostics) std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
    }

    Build::BuildGraphResult Collect(const fs::path &project, const fs::path &engine, const fs::path &reports, const String &profile)
    {
        Build::BuildGraphRequest request;
        request._project_file_path = project.wstring();
        request._engine_asset_root = engine.wstring();
        request._output_directory = reports.wstring();
        request._profile_name = profile;
        auto graph = Build::BuildAssetGraphCollector::Collect(request);
        Build::BuildAssetGraphCollector::WriteReports(request, graph);
        return graph;
    }

    class HiddenSource
    {
    public:
        explicit HiddenSource(fs::path project) : _project(std::move(project))
        {
            try
            {
                for (const char *name : {"Assets", "Library", "Config"})
                {
                    const fs::path original = _project / name;
                    const fs::path hidden = _project / (String(name) + ".m4-hidden");
                    if (fs::exists(hidden)) throw std::runtime_error("Source hiding destination already exists");
                    _moved.emplace_back(original, hidden);
                    try { fs::rename(original, hidden); }
                    catch (...) { _moved.pop_back(); throw; }
                }
            }
            catch (...) { Restore(); throw; }
        }
        ~HiddenSource() { Restore(); }
    private:
        void Restore()
        {
            for (auto it = _moved.rbegin(); it != _moved.rend(); ++it)
            {
                std::error_code error;
                fs::rename(it->second, it->first, error);
                if (error) std::cerr << "Source restore failed: " << it->first << ": " << error.message() << '\n';
            }
            _moved.clear();
        }
        fs::path _project;
        Vector<std::pair<fs::path, fs::path>> _moved;
    };

    void WriteTga(const fs::path &path)
    {
        const std::array<u8, 18> header{0u, 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 2u, 0u, 2u, 0u, 32u, 8u};
        const std::array<u8, 16> pixels{0u, 0u, 255u, 255u, 0u, 255u, 0u, 255u, 255u, 0u, 0u, 255u, 255u, 255u, 255u, 255u};
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char *>(header.data()), header.size());
        output.write(reinterpret_cast<const char *>(pixels.data()), pixels.size());
        Require(output.good(), "real 2x2 TGA source produced for texture Cook");
    }

    std::map<String, String> Snapshot(const fs::path &root)
    {
        std::map<String, String> result;
        for (const auto &entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file())
                result.emplace(entry.path().lexically_relative(root).generic_string(), Build::PackageManifestReader::HashFile(entry.path().wstring()));
        return result;
    }
}

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    if (argc != 5) return 2;
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || fs::exists(root)) return 2;
    const fs::path template_root = fs::absolute(argv[2]);
    const fs::path suite = fs::absolute(argv[3]);
    const fs::path real_engine = fs::absolute(argv[4]);
    fs::create_directories(root / "EngineRes");
    fs::current_path(root);
    LogMgr::Init();
    Allocator::Init();
    TimeMgr::Init();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    String failure;
    WString package_path;
    try
    {
        const auto project = CreateProjectFromTemplate(template_root, "empty", root.wstring(), "project");
        Require(project._succeeded, "public Empty template created isolated delivery project");
        for (const char *relative : Build::kRuntimeInitializationFiles)
        {
            const auto destination = root / "EngineRes" / relative;
            fs::create_directories(destination.parent_path());
            fs::copy_file(real_engine / relative, destination);
        }
        Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
        fs::create_directories(root / "project/Library");
        fs::create_directories(root / "project/Config");
        fs::create_directories(root / "project/Assets/Scripts");
        fs::create_directories(root / "project/Assets/Textures");
        InitializeSource(root);
        auto &resources = AssetSystem::Get();
        const String texture_uri = "project://Textures/Accent.alasset";
        const auto texture = resources.Authoring().CreateAndSave(texture_uri, MakeRef<Render::Texture2D>());
        Require(texture._success, "typed CPU texture metadata created through common authoring API");
        WriteTga(root / "project/Assets/Textures/Accent.tga");
        const auto texture_source = resources.Authoring().Create(texture_uri, resources.GetHandle<Render::Texture2D>(texture._guid).ResolveMutableSnapshot(), true,
                                                                "project://Textures/Accent.tga");
        Require(texture_source._success && texture_source._guid == texture._guid, "registered texture source metadata updated");
        resources.Authoring().MarkModified(texture._guid);
        Require(resources.Authoring().Save(texture._guid), "texture source identity saved through common handler");
        const std::array<const char *, 5> names{"HUD", "MainMenu", "Pause", "Upgrade", "Result"};
        Vector<Guid> pages;
        for (const char *name : names)
        {
            auto widget = MakeRef<WidgetAsset>(name);
            auto *canvas = dynamic_cast<UI::Canvas *>(widget->Root());
            canvas->AddChild<UI::Text>(name);
            canvas->AddChild<UI::Button>("Continue");
            if (String(name) == "HUD") canvas->AddChild<UI::Image>()->_texture_guid = texture._guid.ToString();
            const auto created = resources.Authoring().CreateAndSave("project://Widgets/" + String(name) + ".alasset", widget);
            Require(created._success, String("registered normal page ") + name);
            pages.push_back(created._guid);
        }
        const auto unused = resources.Authoring().CreateAndSave("project://Widgets/Unused.alasset", MakeRef<WidgetAsset>("Unused"));
        const String unused_guid = unused._guid.ToString();
        const auto input = resources.Authoring().CreateAndSave("project://Input/Actions.alasset", MakeRef<InputActionAsset>("Actions"));
        Require(unused._success && input._success, "unreferenced page and Input created through common API");
        const fs::path script_source = root / "project/Assets/Scripts/Controller.lua";
        Vector<Guid> declared{pages[1], pages[2], pages[3], pages[4], input._guid};
        const auto make_source = [&](const Vector<Guid> &references, bool dynamic)
        {
            String source = "local Controller = {}\n";
            for (size_t index = 0u; index < references.size(); ++index)
            {
                String reference = resources.GuidToAssetPath(references[index]);
                if (reference.empty()) reference = references[index].ToString();
                const String constructor = references[index] == input._guid ? "InputAction" : "Widget";
                source += "-- @property\nController.resource_" + std::to_string(index) + " = " + constructor + "(\"" + reference + "\")\n";
            }
            if (dynamic)
                source += "function Controller:open_selected(key) ui.create_widget(\"project://Widgets/\" .. key) end\n";
            return source + "return Controller\n";
        };
        Write(script_source, make_source(declared, false));
        const String script_uri = "project://Scripts/Controller.alasset";
        const auto script = resources.Authoring().CreateAndSave(script_uri, MakeRef<ScriptAsset>("project://Scripts/Controller.lua"));
        Require(script._success && resources.GetAssetDependencies(script._guid)._dependencies.size() == 5u,
                "source declarations create the ScriptAsset and derive four page/default Input dependencies automatically");
        const auto save_source = [&](const Vector<Guid> &references, bool dynamic = false)
        {
            Write(script_source, make_source(references, dynamic));
            resources.Authoring().MarkModified(script._guid);
            return resources.Authoring().Save(script._guid);
        };
        auto scene = MakeRef<SceneManagement::Scene>("Delivery", false);
        scene->SetGameUIAssetGuid(pages[0]);
        const ECS::Entity actor = scene->AddObject("Controller");
        auto &component = scene->GetRegister().AddComponent<ECS::ScriptComponent>(actor, script._guid);
        ECS::ScriptPropertyData property;
        property._name = "actions";
        property._type = ECS::EScriptPropertyType::kAsset;
        property._guid_value = input._guid;
        component._properties.push_back(property);
        auto scene_document = MakeRef<SceneAssetDocument>();
        Require(SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *scene_document), "capture explicit delivery Scene");
        const auto scene_asset = resources.Authoring().CreateAndSave("project://Scenes/Delivery.almap", scene_document);
        Require(scene_asset._success, "Scene HUD and ScriptComponent asset property persisted through normal scene handler");
        scene->SetAssetGuid(scene_asset._guid);
        const auto save_scene = [&]
        {
            auto captured = MakeRef<SceneAssetDocument>();
            if (!SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *captured))
            {
                return false;
            }
            const auto edit = resources.Authoring().EditState(scene_asset._guid);
            const auto snapshot_revision = resources.GetHandle<SceneAssetDocument>(scene_asset._guid).GetRevision();
            return resources.Authoring().SaveSceneDocument(scene_asset._guid, std::move(captured), edit._revision, snapshot_revision);
        };
        const fs::path profiles = root / "project/Config/BuildProfiles.json";
        const String settings = R"({"platform":"windows_x64","configuration":"development","scenes":["project://Scenes/Delivery.almap"],)"
                                R"("startupSceneOverride":"project://Scenes/Delivery.almap","additionalAssets":[],"dynamicReferencePolicy":"strict",)"
                                R"("shaderPolicy":"compatibility","packageFormat":"loose","futureProfileField":{"keep":true}})";
        Write(profiles, "{\"version\":1,\"futureTop\":17,\"profiles\":{\"normal_a\":" + settings + ",\"normal_b\":" + settings +
                        ",\"dynamic\":" + settings + "}}");
        rapidjson::Document profile_fixture;
        profile_fixture.Parse(Read(profiles).c_str());
        profile_fixture["profiles"]["dynamic"]["dynamicReferencePolicy"].SetString("warn", profile_fixture.GetAllocator());
        WriteJson(profiles, profile_fixture);
        const fs::path descriptor = fs::path(project._project_file);
        auto collect = [&](const String &profile, const String &label)
        {
            return Collect(descriptor, root / "EngineRes", root / "graphs" / label, profile);
        };
        const auto first = collect("normal_a", "normal-a");
        const auto second = collect("normal_b", "normal-b");
        if (!first._success) PrintDiagnostics(first._diagnostics);
        Require(first._success && second._success && first._profile._additional_assets.empty() && second._profile._additional_assets.empty(),
                "two profiles collect normal resources with empty additionalAssets");
        const auto normal_guids = Guids(first);
        Require(normal_guids == Guids(second) && normal_guids.size() == 9u && !normal_guids.contains(unused._guid),
                "normal closure is Scene/Script/five pages/Input/texture and excludes the unreferenced page");
        declared.erase(declared.begin() + 3);
        Require(save_source(declared), "editing the source declaration removes the only Result page reference");
        Require(!Guids(collect("normal_a", "removed-only-edge")).contains(pages[4]), "resource leaves closure after removing its unique ordinary edge");
        property._name = "secondary_page";
        property._guid_value = pages[4];
        component._properties.push_back(property);
        resources.Authoring().MarkModified(scene_asset._guid);
        Require(save_scene() && Guids(collect("normal_a", "secondary-edge")).contains(pages[4]),
                "another ScriptComponent asset property keeps the page in the closure");
        component._properties.pop_back();
        resources.Authoring().MarkModified(scene_asset._guid);
        Require(save_scene(), "temporary secondary reference removed through scene save");
        declared.push_back(pages[4]);
        Require(save_source(declared), "normal source declarations saved through the common handler");
        const auto source = root / "project/Assets/Textures/Accent.tga";
        fs::rename(source, source.wstring() + L".hidden");
        const auto missing_texture = collect("normal_a", "missing-texture-source");
        Build::PackageBuildRequest missing_request;
        missing_request._project_file_path = descriptor.wstring();
        missing_request._profile_name = "normal_a";
        missing_request._engine_asset_root = (root / "EngineRes").wstring();
        missing_request._player_path = (suite / "Player.exe").wstring();
        missing_request._engine_config_path = (suite / "EngineConfig.json").wstring();
        missing_request._output_directory = (root / "project/Build/MissingTexture").wstring();
        missing_request._build_id = "m4-missing-texture-source";
        const auto missing_package = Build::PackageBuilder::Execute(missing_request);
        fs::rename(source.wstring() + L".hidden", source);
        Require(missing_texture._success && !missing_package._success && std::any_of(missing_package._diagnostics.begin(),
                missing_package._diagnostics.end(), [](const auto &diagnostic) { return diagnostic._code == "MISSING_PAYLOAD"; }),
                "missing downstream texture source fails Cook/Stage with its exact payload diagnostic");
        String error;
        Vector<String> additional;
        Require(Build::BuildProfileStore::WriteAdditionalAssets(profiles, "dynamic", {unused_guid, unused_guid}, error) &&
                Build::BuildProfileStore::ReadAdditionalAssets(profiles, "dynamic", additional, error) && additional.size() == 1u,
                "shared profile API deduplicates dynamic supplementary roots");
        Require(Build::BuildProfileStore::ReadAdditionalAssets(profiles, "normal_a", additional, error) && additional.empty(),
                "supplementary roots remain isolated to their profile");
        rapidjson::Document saved_profiles;
        saved_profiles.Parse(Read(profiles).c_str());
        Require(saved_profiles["futureTop"].GetInt() == 17 && saved_profiles["profiles"]["normal_b"]["futureProfileField"]["keep"].GetBool(),
                "profile edits preserve other profiles and unknown fields");
        const String profiles_before_failure = Read(profiles);
        HANDLE locked = CreateFileW(profiles.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(locked != INVALID_HANDLE_VALUE, "profile failure fixture holds a real write/delete lock");
        const bool rejected_write = !Build::BuildProfileStore::WriteAdditionalAssets(profiles, "dynamic", {}, error);
        CloseHandle(locked);
        Require(rejected_write && Read(profiles) == profiles_before_failure, "profile IO failure preserves the full previous document");
        Require(save_source(declared, true), "source with an unresolved dynamic loader retains its statically declared defaults");
        Require(!collect("normal_a", "dynamic-strict")._success && collect("dynamic", "dynamic-warn")._success,
                "strict rejects unbounded expressions while warn permits explicit supplements without pretending the source is closed");
        Build::PackageBuildRequest request;
        request._project_file_path = descriptor.wstring();
        request._profile_name = "dynamic";
        request._engine_asset_root = (root / "EngineRes").wstring();
        request._player_path = (suite / "Player.exe").wstring();
        request._engine_config_path = (suite / "EngineConfig.json").wstring();
        request._output_directory = (root / "project/Build/M4Dynamic").wstring();
        request._build_id = "m4-script-dynamic-delivery";
        const auto dynamic_package = Build::PackageBuilder::Execute(request);
        if (!dynamic_package._success) PrintDiagnostics(dynamic_package._diagnostics);
        Require(dynamic_package._success && dynamic_package._verification._success,
                "warn-policy dynamic source and explicit supplementary profile root produce a verified package");
        Build::PackageManifest dynamic_manifest;
        Require(Build::PackageManifestReader::Load(dynamic_package._manifest_path,
                (fs::path(dynamic_package._package_path) / "Data").wstring(), dynamic_manifest, error) &&
                std::count_if(dynamic_manifest._assets.begin(), dynamic_manifest._assets.end(),
                    [](const auto &asset) { return asset._domain == EAssetDomain::kProject; }) == 10,
                "dynamic package contains exactly ten project assets plus independently staged Engine runtime support");
        const fs::path negative_package = root / "scope-negative-package";
        fs::copy(dynamic_package._package_path, negative_package, fs::copy_options::recursive);
        const fs::path negative_manifest = negative_package / "Data/manifest.json";
        rapidjson::Document negative_document;
        negative_document.Parse(Read(negative_manifest).c_str());
        auto &negative_assets = negative_document["assets"];
        const auto removed = std::find_if(negative_assets.Begin(), negative_assets.End(), [&](const auto &asset)
        {
            return asset.HasMember("guid") && pages[1].ToString() == asset["guid"].GetString();
        });
        Require(removed != negative_assets.End(), "negative fixture locates the supplementary scope manifest record");
        negative_assets.Erase(removed);
        WriteJson(negative_manifest, negative_document);
        rapidjson::Document negative_info;
        negative_info.Parse(Read(negative_package / "BuildInfo.json").c_str());
        negative_info["assetCount"].SetUint64(negative_assets.Size());
        WriteJson(negative_package / "BuildInfo.json", negative_info);
        Build::PackageManifest negative_loaded;
        Require(Build::PackageManifestReader::Load(negative_manifest.wstring(), (negative_package / "Data").wstring(), negative_loaded, error),
                "negative fixture retains valid remaining payload hashes and manifest structure");
        const auto negative_verification = Build::PackageVerifier::Verify(negative_package.wstring());
        Require(!negative_verification._success && std::any_of(negative_verification._diagnostics.begin(),
                negative_verification._diagnostics.end(), [](const auto &diagnostic)
                { return diagnostic._code == "PACKAGE_SCRIPT_RESOURCE_MISSING"; }),
                "static verifier resolves the latest source declarations and rejects a missing default resource");
        Require(save_source(declared) && Build::BuildProfileStore::WriteAdditionalAssets(profiles, "dynamic", {}, error),
                "normal source declarations restored and supplemental roots removed through common profile API");
        request._profile_name = "normal_a";
        request._output_directory = (root / "project/Build/M4Delivery").wstring();
        request._build_id = "m4-script-resource-delivery";
        const auto package = Build::PackageBuilder::Execute(request);
        if (!package._success) PrintDiagnostics(package._diagnostics);
        Require(package._success && package._verification._success && package._verification._runtime == "not_run",
                "Cook/Stage/static Verify succeed without running Player");
        package_path = package._package_path;
        Build::PackageManifest manifest;
        Require(Build::PackageManifestReader::Load(package._manifest_path, (fs::path(package_path) / "Data").wstring(), manifest, error),
                "published manifest and payload hashes validate");
        Require(std::count_if(manifest._assets.begin(), manifest._assets.end(),
                [](const auto &asset) { return asset._domain == EAssetDomain::kProject; }) == 9 &&
                std::any_of(manifest._assets.begin(), manifest._assets.end(), [&](const auto &asset)
                { return asset._guid == texture._guid && asset._has_artifact_key; }),
                "normal texture edge produces a cooked artifact in the package");
        const auto package_before_load = Snapshot(package_path);
        ShutdownResources();
        {
            HiddenSource hidden(root / "project");
            Require(!fs::exists(root / "project/Assets") && !fs::exists(root / "project/Library") && !fs::exists(root / "project/Config"),
                    "source Assets/Library/Config are genuinely unavailable during isolated native loading");
            AssetSystem::Init();
            AssetSystemInitConfig runtime;
            runtime._engine_root = fs::path(package_path) / "Data/Engine";
            runtime._project_root = package_path;
            runtime._project_asset_root = fs::path(package_path) / "Data/Project";
            runtime._project_library_root = root / "runtime-library";
            runtime._project_database_path = runtime._project_library_root / "AssetDatabase.json";
            runtime._mount_project = true;
            runtime._mount_editor = false;
            runtime._read_only = true;
            runtime._cpu_only = true;
            runtime._validate_builtin_roots = false;
            runtime._runtime_manifest_path = fs::path(package_path) / "Data/manifest.json";
            runtime._runtime_manifest = &manifest;
            runtime._runtime_manifest_data_root = fs::path(package_path) / "Data";
            Require(AssetSystem::Get().Initialize(runtime) == 0, "native ResourceMgr mounts only the packaged manifest in CPU-only read-only mode");
            for (size_t index = 1u; index < names.size(); ++index)
            {
                const String uri = "project://Widgets/" + String(names[index]) + ".alasset";
                const auto page = AssetSystem::Get().LoadSnapshot<WidgetAsset>(uri);
                Require(page && page->CreateInstance() && AssetSystem::Get().Database().Find(uri)->_guid == pages[index],
                        String("source-free native Widget load and clone: ") + names[index]);
            }
            Require(AssetSystem::Get().LoadSnapshot<InputActionAsset>("project://Input/Actions.alasset") != nullptr,
                    "source-free native InputActionAsset load succeeds");
            const auto loaded_script = AssetSystem::Get().LoadSnapshot<ScriptAsset>(script_uri);
            Require(loaded_script && AssetSystem::Get().GetAssetDependencies(script._guid)._dependencies.size() == 5u,
                    "source-free native ScriptAsset re-derives its five default resource references from packaged Lua");
            ShutdownResources();
        }
        Require(fs::exists(root / "project/Assets") && fs::exists(root / "project/Library") && fs::exists(root / "project/Config"),
                "owned source directories restored");
        Require(Snapshot(package_path) == package_before_load, "isolated package loading does not mutate packaged bytes");
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "FAIL: " << failure << '\n';
    }
    ShutdownResources();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(failure.empty());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("checks"); writer.Uint64(s_checks.size());
    writer.Key("package"); writer.String(PathUtils::ToUtf8(fs::path(package_path)).c_str());
    writer.Key("limits"); writer.String("CPU native loading covers four untextured pages, Input and Script; textured HUD/GPU/Player/first-frame are not run");
    writer.Key("details"); writer.StartArray();
    for (const auto &check : s_checks) writer.String(check.c_str());
    writer.EndArray(); writer.EndObject();
    Write(root / "report.json", String(buffer.GetString(), buffer.GetSize()));
    std::cout << "ScriptResourceDeliverySmoke " << (failure.empty() ? "PASS" : "FAIL") << " (" << s_checks.size() << " checks)\n";
    return failure.empty() ? 0 : 1;
}
