#include "Framework/Common/ThreadPool.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/ScriptComponents.h"
#include "Assets/AssetEditor.h"
#include "BuildPipeline/BuildAssetGraph.h"

#include "Assets/AssetDatabase.h"
#include "Assets/Documents/ShaderDocuments.h"
#include "Assets/Documents/TextureDocuments.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/InputDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Input/InputActionAsset.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Project/ProjectTemplate.h"
#include "Render/Texture.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

namespace
{
    namespace fs = std::filesystem;
    using namespace Ailu;
    using namespace Ailu::Build;

    constexpr const char *kScene = "b4000000-0000-0000-0000-000000000001";
    constexpr const char *kScript = "b4000000-0000-0000-0000-000000000002";
    constexpr const char *kHud = "b4000000-0000-0000-0000-000000000003";
    constexpr const char *kMainMenu = "b4000000-0000-0000-0000-000000000004";
    constexpr const char *kPause = "b4000000-0000-0000-0000-000000000005";
    constexpr const char *kUpgrade = "b4000000-0000-0000-0000-000000000006";
    constexpr const char *kResult = "b4000000-0000-0000-0000-000000000007";
    constexpr const char *kInput = "b4000000-0000-0000-0000-000000000008";
    constexpr const char *kTexture = "b4000000-0000-0000-0000-000000000009";
    constexpr const char *kUnused = "b4000000-0000-0000-0000-00000000000a";
    constexpr const char *kMissing = "b4000000-0000-0000-0000-0000000000ff";

    struct Check
    {
        String _name;
        bool _passed = false;
    };
    Vector<Check> s_checks;

    void Require(bool condition, const String &name)
    {
        s_checks.push_back({name, condition});
        if (!condition) throw std::runtime_error(name);
    }

    void Write(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output.good()) throw std::runtime_error("Cannot write fixture: " + path.string());
    }

    String Read(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot read fixture: " + path.string());
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    template<class T>
    void SaveDocument(const fs::path &path, T &document)
    {
        JsonArchive archive;
        if constexpr (requires(T &value, FArchive &ar) { value.Serialize(ar); }) document.Serialize(archive);
        else for (const auto &property : document.GetType()->GetProperties()) property.Serialize(&document, archive);
        Require(archive.Save(path), "typed fixture document saved: " + path.filename().string());
    }

    void RegisterMetadata(const char *guid, const Type *type, const char *uri)
    {
        const auto result = AssetSystem::Get().Authoring().RegisterDocument(uri, type);
        Require(result._success && result._guid == Guid(guid), String("register typed metadata through resource API: ") + uri);
    }

    std::set<String> Guids(const BuildGraphResult &graph)
    {
        std::set<String> guids;
        for (const auto &node : graph._nodes) if (node._package_required) guids.emplace(node._guid.ToString());
        return guids;
    }

    const BuildDiagnostic *Diagnostic(const BuildGraphResult &graph, const char *code)
    {
        const auto found = std::find_if(graph._diagnostics.begin(), graph._diagnostics.end(),
                                        [code](const auto &diagnostic) { return diagnostic._code == code; });
        return found == graph._diagnostics.end() ? nullptr : &*found;
    }

    bool ChainContains(const BuildDiagnostic &diagnostic, const char *text)
    {
        return std::any_of(diagnostic._reference_chain.begin(), diagnostic._reference_chain.end(),
                           [text](const String &entry) { return entry.find(text) != String::npos; });
    }

    void WriteProfiles(const fs::path &project, const String &policy, const Vector<String> &first = {}, const Vector<String> &second = {},
                       const String &configuration = "development")
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject(); writer.Key("version"); writer.Uint(1u); writer.Key("profiles"); writer.StartObject();
        for (const char *name : {"first", "second"})
        {
            writer.Key(name); writer.StartObject();
            writer.Key("platform"); writer.String("windows_x64");
            writer.Key("configuration"); writer.String(configuration.c_str());
            writer.Key("scenes"); writer.StartArray(); writer.String("project://Scenes/Main.almap"); writer.EndArray();
            writer.Key("additionalAssets"); writer.StartArray();
            for (const auto &uri : String(name) == "first" ? first : second) writer.String(uri.c_str());
            writer.EndArray();
            writer.Key("dynamicReferencePolicy"); writer.String(policy.c_str());
            writer.Key("packageFormat"); writer.String("loose"); writer.EndObject();
        }
        writer.EndObject(); writer.EndObject();
        Write(project / "Config/BuildProfiles.json", String(buffer.GetString(), buffer.GetSize()));
    }

    struct Fixture
    {
        fs::path _root;
        fs::path _project;
        SceneAssetDocument _scene;
        ScriptAssetDocument _script;
        u32 _report_index = 0u;

        fs::path ScenePath() const { return _project / "Assets/Scenes/Main.almap"; }
        fs::path ScriptPath() const { return _project / "Assets/Scripts/Controller.alasset"; }
        fs::path TexturePath() const { return _project / "Assets/Textures/Hud.alasset"; }

        void SaveScene(bool property_reference = false, bool override_reference = true, bool orphan = false)
        {
            _scene._entities.front()._script_component._properties.clear();
            if (property_reference)
            {
                ECS::ScriptPropertyData property;
                property._name = "ResultPage";
                property._type = ECS::EScriptPropertyType::kAsset;
                property._guid_value = Guid(kResult);
                property._is_override = override_reference;
                property._is_orphan = orphan;
                _scene._entities.front()._script_component._properties.push_back(property);
            }
            SaveDocument(ScenePath(), _scene);
        }

        void WriteSource(const String &source)
        {
            Write(_project / "Assets/Scripts/Controller.lua", source);
        }

        void NormalScript(bool include_result = true)
        {
            String source = "local script = {}\n";
            for (const char *name : {"MainMenu", "Pause", "Upgrade", "Result"})
                if (include_result || String(name) != "Result")
                    source += "-- @property\nscript." + String(name) + " = Widget('project://Widgets/" + name + ".alasset')\n";
            source += "-- @property\nscript.Controls = InputAction('project://Input/Controls.alasset')\nreturn script\n";
            WriteSource(source);
        }

        BuildGraphResult Collect(const char *name, const char *profile = "first")
        {
            BuildGraphRequest request;
            request._project_file_path = (_project / "project.ailuproject").wstring();
            request._profile_name = profile;
            request._engine_asset_root = (_root / "EngineRes").wstring();
            request._output_directory = (_root / "graphs" / (std::to_string(++_report_index) + "-" + name + "-" + profile)).wstring();
            return BuildAssetGraphCollector::Collect(request);
        }
    };

    void WriteReport(const fs::path &path, const String &failure)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject(); writer.Key("passed"); writer.Bool(failure.empty());
        writer.Key("failure"); writer.String(failure.c_str());
        writer.Key("mode"); writer.String("CPU-only dependency graph and policy; no scripts executed, no hand-written asset database");
        writer.Key("checks"); writer.StartArray();
        for (const auto &check : s_checks)
        {
            writer.StartObject(); writer.Key("name"); writer.String(check._name.c_str());
            writer.Key("passed"); writer.Bool(check._passed); writer.EndObject();
        }
        writer.EndArray(); writer.EndObject();
        Write(path, String(buffer.GetString(), buffer.GetSize()));
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 3)
    {
        std::cerr << "usage: ScriptResourceGraphSmoke <new-artifact-directory> <template-root>\n";
        return 2;
    }
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    if (fs::exists(root) || !root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/")) return 2;
    fs::create_directories(root / "EngineRes");
    fs::current_path(root);
    Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
    String failure;
    LogMgr::Init(); Allocator::Init(); TimeMgr::Init(); Enum::InitTypeInfo(); JobSystem::Init(2u);
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    try
    {
        const auto created = CreateProjectFromTemplate(fs::absolute(argv[2]), "empty", root.wstring(), "project");
        Require(created._succeeded, "public Empty template creates the test project");
        Fixture fixture;
        fixture._root = root;
        fixture._project = root / "project";
        for (const char *directory : {"Assets/Scripts", "Assets/Widgets", "Assets/Textures", "Assets/Input", "Library"})
            fs::create_directories(fixture._project / directory);
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = fixture._project;
        config._project_asset_root = fixture._project / "Assets";
        config._project_library_root = fixture._project / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._mount_project = true; config._mount_editor = false; config._cpu_only = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only resource registry initialized");
        fixture._scene._header = {kSerializedAssetDocumentVersion, kScene, SceneManagement::Scene::StaticType()->FullName(), "Main", {}};
        fixture._scene._game_ui_asset_guid = kHud;
        SceneEntityDocument entity;
        entity._has_script_component = true;
        entity._script_component._script_asset = Guid(kScript);
        fixture._scene._entities.push_back(entity);
        fixture.SaveScene();
        fixture._script._header = {kSerializedAssetDocumentVersion, kScript, ScriptAsset::StaticType()->FullName(), "Controller", {}};
        fixture._script._file = "Controller.lua";
        // Deliberately stale persisted runtime cache: source, rather than this header, owns current defaults.
        for (const char *guid : {kMainMenu, kPause, kUpgrade, kResult, kInput})
            fixture._script._header._dependencies.emplace_back(Guid(guid), EAssetDependencyType::kRuntime);
        fixture._script._header._dependencies.emplace_back(Guid(kUnused), EAssetDependencyType::kBuildAndRuntime);
        SaveDocument(fixture.ScriptPath(), fixture._script);
        fixture.NormalScript();
        const std::pair<const char *, const char *> pages[] = {
            {kHud, "HUD"}, {kMainMenu, "MainMenu"}, {kPause, "Pause"}, {kUpgrade, "Upgrade"}, {kResult, "Result"}, {kUnused, "Unused"}};
        for (const auto &[guid, name] : pages)
        {
            WidgetAssetDocument widget;
            widget._header = {kSerializedAssetDocumentVersion, guid, WidgetAsset::StaticType()->FullName(), name, {}};
            auto canvas = MakeRef<UI::Canvas>();
            canvas->Name("RootCanvas");
            if (String(name) == "HUD")
            {
                auto *image = canvas->AddChild<UI::Image>();
                image->Name("HudImage");
                image->_texture_guid = kTexture;
            }
            widget._root = canvas;
            const String uri = "project://Widgets/" + String(name) + ".alasset";
            SaveDocument(fixture._project / "Assets/Widgets" / (String(name) + ".alasset"), widget);
            RegisterMetadata(guid, WidgetAsset::StaticType(), uri.c_str());
        }
        InputActionAssetDocument input;
        input._header = {kSerializedAssetDocumentVersion, kInput, InputActionAsset::StaticType()->FullName(), "Controls", {}};
        SaveDocument(fixture._project / "Assets/Input/Controls.alasset", input);
        RegisterMetadata(kInput, InputActionAsset::StaticType(), "project://Input/Controls.alasset");
        Texture2DAssetDocument texture;
        texture._header = {kSerializedAssetDocumentVersion, kTexture, Render::Texture2D::StaticType()->FullName(), "Hud", {}};
        texture._file = "Hud.png";
        SaveDocument(fixture.TexturePath(), texture);
        Write(fixture._project / "Assets/Textures/Hud.png", "source-sidecar fixture; graph collection does not decode textures");
        RegisterMetadata(kTexture, Render::Texture2D::StaticType(), "project://Textures/Hud.alasset");
        RegisterMetadata(kScene, SceneAssetDocument::StaticType(), "project://Scenes/Main.almap");
        RegisterMetadata(kScript, ScriptAsset::StaticType(), "project://Scripts/Controller.alasset");
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "project index persisted only by the resource API");
        WriteProfiles(fixture._project, "strict");
        const auto normal_first = fixture.Collect("normal", "first");
        const auto normal_second = fixture.Collect("normal", "second");
        const std::set<String> expected = {kScene, kScript, kHud, kMainMenu, kPause, kUpgrade, kResult, kInput, kTexture};
        Require(normal_first._success && normal_second._success && Guids(normal_first) == expected && Guids(normal_second) == expected,
                "both profiles collect five pages, Input and downstream texture with empty additionalAssets");
        Require(!Guids(normal_first).contains(kUnused) && !Diagnostic(normal_first, "DYNAMIC_REF_NOT_DECLARED"),
                "closed declared Script includes no unreferenced Widget and no unconditional dynamic diagnostic");
        const String normal_report = Read(normal_first._graph_path);
        Require(normal_report.find("scriptDeclarations") != String::npos && normal_report.find("Script.Properties[MainMenu]") != String::npos &&
                    normal_report.find("GameUIAsset") != String::npos, "graph report exposes source declaration names, lines and normal edge origins");
        const auto unused_node = std::find_if(normal_first._nodes.begin(), normal_first._nodes.end(),
                                               [](const auto &node) { return node._guid == Guid(kUnused); });
        Require(unused_node != normal_first._nodes.end() && !unused_node->_package_required,
                "Script BuildAndRuntime cached dependency retains only its Build requirement");
        const String stale_document = Read(fixture.ScriptPath());
        fixture.NormalScript(false);
        const auto removed = fixture.Collect("source-removes-default-without-header-save");
        Require(removed._success && !Guids(removed).contains(kResult) && Read(fixture.ScriptPath()) == stale_document,
                "removing a source default excludes its old runtime Header cache without saving the Script document");
        fixture.SaveScene(true, false);
        Require(!Guids(fixture.Collect("stale-scene-default-cache")).contains(kResult),
                "non-override Scene property cache cannot retain an obsolete source default");
        fixture.SaveScene(true, true);
        const auto retained = fixture.Collect("explicit-instance-override");
        Require(retained._success && Guids(retained).contains(kResult), "an explicit ScriptComponent override owns a second ordinary edge");
        fixture.SaveScene(true, true, true);
        Require(!Guids(fixture.Collect("orphan-instance-property")).contains(kResult), "orphan instance properties do not retain obsolete assets");
        fixture.SaveScene(true, true);
        rapidjson::Document legacy_scene;
        const String scene_json = Read(fixture.ScenePath());
        legacy_scene.Parse(scene_json.data(), scene_json.size());
        legacy_scene["_entities"][0]["_script_component"]["_properties"][0].RemoveMember("_is_override");
        rapidjson::StringBuffer legacy_scene_buffer;
        rapidjson::Writer<rapidjson::StringBuffer> legacy_scene_writer(legacy_scene_buffer);
        legacy_scene.Accept(legacy_scene_writer);
        Write(fixture.ScenePath(), String(legacy_scene_buffer.GetString(), legacy_scene_buffer.GetSize()));
        Require(Guids(fixture.Collect("legacy-instance-override")).contains(kResult), "legacy instance properties missing override flag preserve their edge");
        fixture.SaveScene();
        Require(!Guids(fixture.Collect("remove-instance-override")).contains(kResult), "removing the remaining override excludes its resource again");
        fixture.WriteSource("local script = {}\n-- @property\nscript.Added = Widget('project://Widgets/Unused.alasset')\nreturn script\n");
        const auto added = fixture.Collect("source-adds-default-without-header-save");
        Require(added._success && Guids(added).contains(kUnused) && !Guids(added).contains(kMainMenu) &&
                    Read(fixture.ScriptPath()) == stale_document, "adding a fresh source literal enters the closure and ignores stale Header runtime edges");

        fixture.WriteSource("local script = {}\n-- @property\nscript.MissingPage = Widget('project://Widgets/Missing.alasset')\nreturn script\n");
        const auto missing_reference = fixture.Collect("missing-declared-uri");
        const auto *missing = Diagnostic(missing_reference, "SCRIPT_RESOURCE_NOT_FOUND");
        Require(!missing_reference._success && missing && missing->_asset_guid == Guid(kScript) &&
                    ChainContains(*missing, "MissingPage") && ChainContains(*missing, "line 3") && ChainContains(*missing, "Entities[0].Script.Asset"),
                "unregistered declaration reports Script owner, property, source line and complete Scene chain");
        fixture.WriteSource("local script = {}\n-- @property\nscript.BadPage = Widget('project://Input/Controls.alasset')\nreturn script\n");
        const auto wrong_type = fixture.Collect("wrong-declaration-type");
        const auto *type_error = Diagnostic(wrong_type, "SCRIPT_RESOURCE_TYPE_MISMATCH");
        Require(!wrong_type._success && type_error && ChainContains(*type_error, "BadPage") && ChainContains(*type_error, "line 3") &&
                    ChainContains(*type_error, kInput), "wrong typed default reports expected type, real target GUID, property and line");
        fixture.NormalScript();
        const fs::path hidden_texture = fixture.TexturePath().wstring() + L".hidden";
        fs::rename(fixture.TexturePath(), hidden_texture);
        const auto missing_texture = fixture.Collect("missing-downstream-texture");
        fs::rename(hidden_texture, fixture.TexturePath());
        const auto *downstream = Diagnostic(missing_texture, "MISSING_DOCUMENT");
        Require(!missing_texture._success && downstream && ChainContains(*downstream, "GameUIAsset") && ChainContains(*downstream, "HudImage"),
                "missing downstream texture reports the Scene-to-Widget-to-image chain");
        Require(fixture.Collect("repaired-downstream")._success, "repairing the downstream document restores the normal closure");

        fixture.WriteSource("local script = {}\nscript.Menu = Widget('" + String(kMainMenu) + "')\n"
                            "script.Unassigned = InputAction()\n"
                            "local inert_text = \"ui.create_widget('project://Widgets/Unused.alasset')\"\n"
                            "-- ui.create_widget('project://Widgets/Unused.alasset')\n"
                            "--[[ script.Unused = Widget('project://Widgets/Unused.alasset') ]]\n"
                            "error('build must not execute this')\nreturn script\n");
        const auto literal = fixture.Collect("literal-guid-inert-comments-and-side-effects");
        Require(literal._success && Guids(literal).contains(kMainMenu) && !Guids(literal).contains(kUnused) &&
                    !Diagnostic(literal, "DYNAMIC_REF_NOT_DECLARED"),
                "literal GUID and empty typed properties work without executing side effects or parsing comments/string contents");
        fixture.WriteSource("local script = {}\nreturn script\n");
        const auto empty = fixture.Collect("no-resource-script");
        Require(empty._success && !Diagnostic(empty, "DYNAMIC_REF_NOT_DECLARED") && !Guids(empty).contains(kMainMenu),
                "a Script with no resource declaration is closed even with obsolete runtime Header caches");

        fixture.WriteSource("local script = {}\n-- @property\nscript.Page = Widget('project://Widgets/' .. page_name .. '.alasset')\nreturn script\n");
        WriteProfiles(fixture._project, "strict", {"project://Widgets/Unused.alasset"});
        const auto dynamic_strict = fixture.Collect("dynamic-strict-unrelated-supplement");
        Require(!dynamic_strict._success && Diagnostic(dynamic_strict, "DYNAMIC_REF_NOT_DECLARED"),
                "nonempty supplemental roots cannot prove an unresolved source expression closed under strict policy");
        WriteProfiles(fixture._project, "warn", {"project://Widgets/MainMenu.alasset"});
        const auto dynamic_first = fixture.Collect("dynamic-warn-first", "first");
        const auto dynamic_second = fixture.Collect("dynamic-warn-second", "second");
        const auto *dynamic = Diagnostic(dynamic_first, "DYNAMIC_REF_NOT_DECLARED");
        Require(dynamic_first._success && dynamic_second._success && dynamic && dynamic->_severity == EBuildDiagnosticSeverity::kWarning &&
                    dynamic->_message.find("source analysis=dynamic") != String::npos && ChainContains(*dynamic, "line 3"),
                "unresolved declaration is an explicit warning with source line and repair guidance under warn policy");
        Require(Guids(dynamic_first).contains(kMainMenu) && !Guids(dynamic_second).contains(kMainMenu),
                "warn-mode supplements remain per-profile roots and do not become hidden Script dependencies");
        WriteProfiles(fixture._project, "warn", {"project://Widgets/MainMenu.alasset"}, {}, "release");
        Require(!fixture.Collect("dynamic-release")._success, "Release requires static closure even when dynamic policy says warn");

        constexpr const char *kMeshOwner = "b4000000-0000-0000-0000-00000000000c";
        MeshAssetDocument mesh;
        mesh._header = {kSerializedAssetDocumentVersion, kMeshOwner, Render::Mesh::StaticType()->FullName(), "Embedded", {}};
        MeshEmbeddedMaterialDocument material;
        material._local_id = "source:123";
        material._name = "Embedded";
        mesh._embedded_materials.push_back(material);
        SaveDocument(fixture._project / "Assets/Textures/Embedded.alasset", mesh);
        RegisterMetadata(kMeshOwner, Render::Mesh::StaticType(), "project://Textures/Embedded.alasset");
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "embedded owner metadata persisted through resource API");
        WriteProfiles(fixture._project, "strict");
        fixture.WriteSource("local script = {}\nscript.material = Material('" + String(kMeshOwner) + ":EmbeddedMaterial:source:123')\nreturn script\n");
        const auto derived = fixture.Collect("typed-derived-material");
        Require(derived._success && Guids(derived).contains(kMeshOwner) && derived._stats._sub_asset_count == 1u,
                "typed Material default resolves an exact owner-derived subasset and includes its real owner");
        fixture.WriteSource("local script = {}\nscript.material = Material('" + String(kMeshOwner) + ":EmbeddedMaterial:missing')\nreturn script\n");
        const auto missing_derived = fixture.Collect("missing-typed-derived-material");
        Require(!missing_derived._success && Diagnostic(missing_derived, "SCRIPT_RESOURCE_NOT_FOUND"),
                "syntactically valid derived identity is rejected unless the real subasset is registered under its owner");

        constexpr const char *kSkeletonMesh = "b4000000-0000-0000-0000-00000000000d";
        MeshAssetDocument skeleton_mesh;
        skeleton_mesh._header = {kSerializedAssetDocumentVersion, kSkeletonMesh, Render::SkeletonMesh::StaticType()->FullName(), "Skinned", {}};
        SaveDocument(fixture._project / "Assets/Textures/Skinned.alasset", skeleton_mesh);
        RegisterMetadata(kSkeletonMesh, Render::SkeletonMesh::StaticType(), "project://Textures/Skinned.alasset");
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "derived mesh metadata persisted through resource API");
        fixture.WriteSource("local script = {}\nscript.model = Mesh('project://Textures/Skinned.alasset')\nreturn script\n");
        const auto mesh_base = fixture.Collect("mesh-declaration-accepts-skeleton-mesh");
        const auto skinned_node = std::find_if(mesh_base._nodes.begin(), mesh_base._nodes.end(), [kSkeletonMesh](const auto &node)
        {
            return node._guid == Guid(kSkeletonMesh) && node._type == Render::SkeletonMesh::StaticType()->FullName();
        });
        Require(mesh_base._success && Guids(mesh_base).contains(kSkeletonMesh) && skinned_node != mesh_base._nodes.end() &&
                    !Diagnostic(mesh_base, "SCRIPT_RESOURCE_TYPE_MISMATCH"),
                "Mesh declaration accepts a real SkeletonMesh document and collects the derived asset in the runtime closure");
        fixture.WriteSource("local script = {}\nscript.model = SkeletonMesh('project://Textures/Embedded.alasset')\nreturn script\n");
        const auto mesh_reverse = fixture.Collect("skeleton-mesh-declaration-rejects-base-mesh");
        const auto *mesh_mismatch = Diagnostic(mesh_reverse, "SCRIPT_RESOURCE_TYPE_MISMATCH");
        Require(!mesh_reverse._success && mesh_mismatch && mesh_mismatch->_asset_guid == Guid(kScript) &&
                    ChainContains(*mesh_mismatch, "model") && ChainContains(*mesh_mismatch, "project://Textures/Embedded.alasset"),
                "SkeletonMesh declaration rejects a base Mesh document and identifies the Script property and target");

        fixture.NormalScript(); WriteProfiles(fixture._project, "strict");
        rapidjson::Document legacy;
        const String script_json = Read(fixture.ScriptPath());
        legacy.Parse(script_json.data(), script_json.size());
        legacy.RemoveMember("_resource_reference_mode"); legacy.RemoveMember("_dynamic_resource_scope");
        rapidjson::StringBuffer legacy_buffer;
        rapidjson::Writer<rapidjson::StringBuffer> legacy_writer(legacy_buffer);
        legacy.Accept(legacy_writer);
        Write(fixture.ScriptPath(), String(legacy_buffer.GetString(), legacy_buffer.GetSize()));
        Require(fixture.Collect("legacy-no-manual-declaration-fields")._success,
                "legacy documents without manual declaration fields use readable current source and pass strict policy");
        const fs::path source_path = fixture._project / "Assets/Scripts/Controller.lua";
        const fs::path hidden_source = source_path.wstring() + L".hidden";
        fs::rename(source_path, hidden_source);
        const auto unreadable = fixture.Collect("unreadable-current-source");
        fs::rename(hidden_source, source_path);
        Require(!unreadable._success && Diagnostic(unreadable, "SCRIPT_SOURCE_UNREADABLE"),
                "unreadable current source fails instead of trusting stale cached dependencies");
        Require(fixture.Collect("restored-current-source")._success, "restoring source recovers the normal empty-additionalAssets closure");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << '\n';
    }
    if (AssetSystem::TryGet())
    {
        AssetSystem::Get().BeginShutdown(); AssetSystem::Get().Drain(); AssetSystem::Get().ReleaseRuntimeResources(); AssetSystem::Shutdown();
    }
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown(); TimeMgr::Shutdown(); LogMgr::Shutdown();
    WriteReport(root / "report.json", failure);
    std::cout << (failure.empty() ? "PASS" : "FAIL") << ": " << s_checks.size() << " Script resource graph checks\n";
    return failure.empty() ? 0 : 1;
}
