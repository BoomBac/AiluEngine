#include "Framework/Common/ThreadPool.h"
#include "Assets/AssetDocument.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/TimeMgr.h"
#include "Input/InputActionAsset.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <Windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    Vector<String> s_checks;

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
        s_checks.emplace_back(message);
    }

    String Read(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Could not read fixture: " + path.string());
        return String(std::istreambuf_iterator<char>(input), {});
    }

    void Write(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output.good()) throw std::runtime_error("Could not write fixture: " + path.string());
    }

    template<typename TDocument>
    void SaveTypedDocument(const fs::path &path, TDocument &document)
    {
        JsonArchive archive;
        for (const auto &property : document.GetType()->GetProperties()) property.Serialize(&document, archive);
        Require(archive.Save(path.wstring()), "typed asset document fixture saved without changing the project index");
    }

    Guid RegisterMeshMetadata(const String &uri, const Type *type)
    {
        MeshAssetDocument document;
        const Guid guid = Guid::Generate();
        document._header._guid = guid.ToString();
        document._header._asset_type = type->FullName();
        document._header._asset_name = "MetadataOnlyMesh";
        const fs::path path = ResourceMgr::GetResSysPath(uri);
        fs::create_directories(path.parent_path());
        SaveTypedDocument(path, document);
        const auto asset = ResourceMgr::Get().Authoring().RegisterDocument(uri, type);
        Require(asset._success && !ResourceMgr::Get().GetRef<Object>(guid), "Mesh metadata fixture registered without constructing a GPU-backed resource");
        return asset._guid;
    }

    bool SameDependencies(const Vector<AssetDependency> &left, const Vector<AssetDependency> &right)
    {
        return left.size() == right.size() && std::all_of(left.begin(), left.end(), [&](const auto &edge)
        {
            return std::any_of(right.begin(), right.end(), [&](const auto &other)
                              { return edge._guid == other._guid && edge._type == other._type; });
        });
    }

    Vector<AssetDependency> PublishedDependencies(const Guid &owner)
    {
        auto &resources = ResourceMgr::Get();
        return resources.GetAssetRegistry().GetDependencies(resources.GetAssetHandle<Object>(owner));
    }

    void InitializeResources(const fs::path &root)
    {
        ResourceMgr::Init();
        ResourceMgrInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Require(ResourceMgr::Get().Initialize(config) == 0, "CPU-only ResourceMgr initialized");
    }

    void ShutdownResources()
    {
        if (ResourceMgr::TryGet() == nullptr) return;
        ResourceMgr::Get().BeginShutdown();
        ResourceMgr::Get().Drain();
        ResourceMgr::Get().ReleaseRuntimeResources();
        ResourceMgr::Shutdown();
    }

    class LockedFile
    {
    public:
        explicit LockedFile(const fs::path &path)
        {
            _handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (_handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Could not lock fixture document");
        }
        ~LockedFile() { CloseHandle(_handle); }
    private:
        HANDLE _handle = INVALID_HANDLE_VALUE;
    };
}

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    if (argc != 2) return 2;
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    const WString boundary = L"F:\\AiluEngine\\TestArtifacts\\";
    if (!root.wstring().starts_with(boundary) || fs::exists(root)) return 2;
    fs::create_directories(root / "EngineRes");
    fs::create_directories(root / "project/Assets/Scripts");
    fs::create_directories(root / "project/Library");
    fs::current_path(root);
    Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
    LogMgr::Init();
    Allocator::Init();
    TimeMgr::Init();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    String failure;
    Guid script_guid;
    Guid input_guid;
    const String uri = "project://Scripts/Dependencies.alasset";
    const fs::path document_path = root / "project/Assets/Scripts/Dependencies.alasset";
    const fs::path source_path = root / "project/Assets/Scripts/Dependencies.lua";
    try
    {
        InitializeResources(root);
        Require(ResourceMgr::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "project index initialized through public resource API");
        const auto widget = ResourceMgr::Get().Authoring().CreateAndSave("project://Widgets/Menu.alasset", MakeRef<WidgetAsset>("Menu"));
        const auto input = ResourceMgr::Get().Authoring().CreateAndSave("project://Input/Actions.alasset", MakeRef<InputActionAsset>("Actions"));
        Require(widget._success && input._success, "normal dependency target assets created through public resource API");
        const Guid skinned_mesh = RegisterMeshMetadata("project://Meshes/Skinned.alasset", Render::SkeletonMesh::StaticType());
        RegisterMeshMetadata("project://Meshes/Static.alasset", Render::Mesh::StaticType());
        Require(ResourceMgr::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "mesh metadata fixtures persist through the normal project index API");
        const fs::path mesh_source = root / "project/Assets/Scripts/TypedMesh.lua";
        const fs::path mesh_document = root / "project/Assets/Scripts/TypedMesh.alasset";
        const String mesh_declaration = "local M={}\n-- @property\nM.mesh=Mesh('project://Meshes/Skinned.alasset')\nreturn M\n";
        Write(mesh_source, mesh_declaration);
        const auto typed_mesh = ResourceMgr::Get().Authoring().CreateAndSave("project://Scripts/TypedMesh.alasset",
                                                                    MakeRef<ScriptAsset>("project://Scripts/TypedMesh.lua"));
        const Vector<AssetDependency> mesh_edges{{skinned_mesh, EAssetDependencyType::kRuntime}};
        Require(typed_mesh._success && SameDependencies(ResourceMgr::Get().GetAssetDependencies(typed_mesh._guid)._dependencies, mesh_edges),
                "Mesh source declaration accepts registered SkeletonMesh derived metadata without loading a mesh");
        AssetDocumentHeader mesh_header;
        Require(LoadAssetDocumentHeader(mesh_document.wstring(), mesh_header) && SameDependencies(mesh_header._dependencies, mesh_edges) &&
                ResourceMgr::Get().ReloadAsset(typed_mesh._guid) && SameDependencies(PublishedDependencies(typed_mesh._guid), mesh_edges),
                "derived Mesh reference survives real handler Header persistence and registry reload");
        const String before_wrong_mesh = Read(mesh_document);
        const auto mesh_cache = ResourceMgr::Get().GetRef<ScriptAsset>(typed_mesh._guid);
        Write(mesh_source, "local M={}\n-- @property\nM.mesh=SkeletonMesh('project://Meshes/Static.alasset')\nreturn M\n");
        ResourceMgr::Get().Authoring().MarkModified(typed_mesh._guid);
        Require(!ResourceMgr::Get().Authoring().Save(typed_mesh._guid) && Read(mesh_document) == before_wrong_mesh &&
                ResourceMgr::Get().GetRef<ScriptAsset>(typed_mesh._guid) == mesh_cache && SameDependencies(PublishedDependencies(typed_mesh._guid), mesh_edges),
                "SkeletonMesh declaration rejects a base Mesh while preserving the old document, cache and published edge");
        Write(mesh_source, mesh_declaration);
        Require(ResourceMgr::Get().Authoring().Save(typed_mesh._guid), "valid derived Mesh source can be saved again after reverse-type rejection");
        const Guid widget_guid = widget._guid;
        input_guid = input._guid;
        const auto source = [&](bool include_widget, bool include_input, bool duplicate_widget = false)
        {
            String text = "local M = {}\n";
            if (include_widget) text += "-- @property\nM.menu = Widget('project://Widgets/Menu.alasset')\n";
            if (include_input) text += "-- @property\nM.actions = InputAction('" + input_guid.ToString() + "')\n";
            if (duplicate_widget) text += "local same_menu = Widget('" + widget_guid.ToString() + "')\n";
            return text + "error('declaration inspection must never execute this chunk')\nreturn M\n";
        };
        Write(source_path, source(true, true));
        const Vector<AssetDependency> initial_edges{{widget_guid, EAssetDependencyType::kRuntime}, {input_guid, EAssetDependencyType::kRuntime}};
        const auto created = ResourceMgr::Get().Authoring().CreateAndSave(uri, MakeRef<ScriptAsset>("project://Scripts/Dependencies.lua"));
        Require(created._success && !created._guid.IsEmpty(), "source declarations save through the common asset API without executing Lua");
        const Guid owner = created._guid;
        script_guid = owner;
        const auto original = ResourceMgr::Get().GetRef<ScriptAsset>(owner);
        Require(original != nullptr && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, initial_edges),
                "Widget URI and InputAction GUID declarations derive typed runtime edges");
        AssetDocumentHeader header;
        Require(LoadAssetDocumentHeader(document_path.wstring(), header) && SameDependencies(header._dependencies, initial_edges),
                "initial source-derived dependencies are persisted only in Header.Dependencies");
        Require(SameDependencies(PublishedDependencies(script_guid), initial_edges), "common create publishes the source-derived dependency set");
        rapidjson::Document parsed;
        parsed.Parse(Read(document_path).c_str());
        Require(parsed.IsObject() && !parsed.HasMember("_resource_dependencies") && !parsed.HasMember("_resource_reference_mode") &&
                !parsed.HasMember("_dynamic_resource_scope"), "ordinary ScriptAsset document needs no manual declaration fields");

        const String before_reload = Read(document_path);
        const Vector<AssetDependency> widget_only{{widget_guid, EAssetDependencyType::kRuntime}};
        Write(source_path, source(true, false));
        Require(ResourceMgr::Get().ReloadAsset(owner), "source edit reloads before any document save");
        auto reloaded = ResourceMgr::Get().GetRef<ScriptAsset>(owner);
        Require(reloaded != original && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, widget_only) && original->SourceFile() == reloaded->SourceFile(),
                "reload publishes a fresh source-derived cache and retains the old snapshot");
        Require(SameDependencies(PublishedDependencies(script_guid), widget_only) && Read(document_path) == before_reload,
                "unsaved source reload updates registry dependencies without rewriting the old document Header");
        Require(owner == script_guid && ResourceMgr::Get().Database().Find(uri)->_guid == owner, "source reload preserves stable URI and GUID identity");
        ResourceMgr::Get().Authoring().MarkModified(owner);
        Require(ResourceMgr::Get().Authoring().Save(owner) && LoadAssetDocumentHeader(document_path.wstring(), header) &&
                SameDependencies(header._dependencies, widget_only), "ordinary save refreshes the persistent Header from the current source");
        Write(source_path, source(true, false, true));
        ResourceMgr::Get().Authoring().MarkModified(owner);
        Require(ResourceMgr::Get().Authoring().Save(owner) && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, widget_only) &&
                SameDependencies(PublishedDependencies(script_guid), widget_only), "repeating one resource by URI and GUID does not invent BuildAndRuntime");

        ScriptAssetDocument legacy;
        Require(LoadAssetDocumentHeader(document_path.wstring(), legacy._header), "current ordinary Header loads for the typed legacy Build fixture");
        legacy._file = "Dependencies.lua";
        const Vector<AssetDependency> with_build{{widget_guid, EAssetDependencyType::kRuntime}, {input_guid, EAssetDependencyType::kBuild}};
        legacy._header._dependencies = with_build;
        SaveTypedDocument(document_path, legacy);
        Require(ResourceMgr::Get().ReloadAsset(owner) && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, with_build),
                "legacy Build edge survives source-based reload without needing manual declaration metadata");
        ResourceMgr::Get().Authoring().MarkModified(owner);
        Require(ResourceMgr::Get().Authoring().Save(owner) && LoadAssetDocumentHeader(document_path.wstring(), header) &&
                SameDependencies(header._dependencies, with_build), "ordinary save preserves existing Build-only requirements");
        const Vector<AssetDependency> combined{{widget_guid, EAssetDependencyType::kRuntime}, {input_guid, EAssetDependencyType::kBuildAndRuntime}};
        Write(source_path, source(true, true));
        ResourceMgr::Get().Authoring().MarkModified(owner);
        Require(ResourceMgr::Get().Authoring().Save(owner) && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, combined) &&
                SameDependencies(PublishedDependencies(script_guid), combined),
                "adding a source reference to an existing Build target upgrades only that edge");
        Write(source_path, source(true, false));
        ResourceMgr::Get().Authoring().MarkModified(owner);
        Require(ResourceMgr::Get().Authoring().Save(owner) && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, with_build) &&
                SameDependencies(PublishedDependencies(script_guid), with_build), "removing the source reference downgrades BuildAndRuntime back to Build");

        const String valid_source = source(true, false);
        for (const String invalid_source : {String("local M={}\nM.menu=Widget('project://Widgets/Missing.alasset')\nreturn M\n"),
                 String("local M={}\nM.menu=Widget('project://Input/Actions.alasset')\nreturn M\n")})
        {
            const auto last_good = ResourceMgr::Get().GetRef<ScriptAsset>(owner);
            const String last_document = Read(document_path);
            Write(source_path, invalid_source);
            ResourceMgr::Get().Authoring().MarkModified(owner);
            Require(!ResourceMgr::Get().Authoring().Save(owner), "missing or wrongly typed source resource fails ordinary save");
            Require(ResourceMgr::Get().GetRef<ScriptAsset>(owner) == last_good && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, with_build) &&
                    SameDependencies(PublishedDependencies(script_guid), with_build) && Read(document_path) == last_document,
                    "invalid source declaration preserves document bytes, runtime cache and published dependencies");
            Require(!ResourceMgr::Get().ReloadAsset(owner) && ResourceMgr::Get().GetRef<ScriptAsset>(owner) == last_good && owner == script_guid &&
                    SameDependencies(PublishedDependencies(script_guid), with_build),
                    "invalid source reload retains the last known good snapshot and identity");
            Write(source_path, valid_source);
        }

        const String before_failure = Read(document_path);
        const auto before_cache = ResourceMgr::Get().GetRef<ScriptAsset>(owner);
        Write(source_path, source(false, true));
        ResourceMgr::Get().Authoring().MarkModified(owner);
        {
            LockedFile locked(document_path);
            Require(!ResourceMgr::Get().Authoring().Save(owner), "real document write/delete lock rejects the atomic source-derived save");
            Require(Read(document_path) == before_failure && ResourceMgr::Get().GetRef<ScriptAsset>(owner) == before_cache &&
                    SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, with_build) && SameDependencies(PublishedDependencies(script_guid), with_build) &&
                    ResourceMgr::Get().Authoring().EditState(owner).IsDirty(), "failed save retains old bytes, cache, registry and a dirty revision for retry");
        }
        const Vector<AssetDependency> final_edges{{input_guid, EAssetDependencyType::kBuildAndRuntime}};
        Require(ResourceMgr::Get().Authoring().Save(owner) && SameDependencies(ResourceMgr::Get().GetAssetDependencies(owner)._dependencies, final_edges) &&
                SameDependencies(PublishedDependencies(script_guid), final_edges),
                "retry commits the repaired source-derived cache and publishes only after persistence");
        Require(LoadAssetDocumentHeader(document_path.wstring(), header) && SameDependencies(header._dependencies, final_edges),
                "retry Header contains only the source InputAction plus its preserved Build requirement");
        ShutdownResources();
        InitializeResources(root);
        const auto reopened = ResourceMgr::Get().LoadSnapshot<ScriptAsset>(uri);
        Require(reopened != nullptr && ResourceMgr::Get().Database().Find(uri)->_guid == script_guid, "fresh ResourceMgr resolves the same saved URI/GUID");
        Require(SameDependencies(ResourceMgr::Get().GetAssetDependencies(script_guid)._dependencies, final_edges),
                "fresh load derives current source defaults and preserves legacy Build requirements");
        Require(SameDependencies(PublishedDependencies(script_guid), final_edges), "fresh load publishes the source-derived dependency set");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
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
    writer.Key("checks"); writer.Uint64(s_checks.size());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("script_guid"); writer.String(script_guid.ToString().c_str());
    writer.Key("scope");
    writer.String("CPU-only real handler/ResourceMgr persistence and registry publication; no Lua execution or packaging policy certification");
    writer.Key("details"); writer.StartArray();
    for (const auto &check : s_checks) writer.String(check.c_str());
    writer.EndArray(); writer.EndObject();
    Write(root / "report.json", String(buffer.GetString(), buffer.GetSize()));
    std::cout << "ScriptDependencySmoke " << (failure.empty() ? "PASS" : "FAIL") << " (" << s_checks.size() << " checks)\n";
    return failure.empty() ? 0 : 1;
}
