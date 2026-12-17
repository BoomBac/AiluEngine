#include "Assets/AssetEditor.h"
#include "Assets/AssetDatabase.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Objects/Type.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <Ext/rapidjson/inc/document.h>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void Run(const fs::path &root)
    {
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        fs::create_directories(config._engine_root);
        std::ofstream(config._engine_root / "assetdb.alasset") << "{\"assets\":[]}";
        AssetSystem::Init();
        auto &system = AssetSystem::Get();
        Require(system.Initialize(config) == 0, "Initialize");
        auto &editor = system.Authoring();

        auto material = MakeRef<Render::Material>(nullptr, "Deferred material");
        AssetCreateRequest material_request;
        material_request._uri = "project://Materials/Test.alasset";
        material_request._object = material;
        const auto material_result = editor.CreateDeferred(material_request);
        Require(material_result._success, "Deferred material");

        auto mesh = MakeRef<Render::Mesh>("Deferred mesh");
        const std::array<Vector3f, 3> vertices{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
        const std::array<Vector3f, 3> normals{Vector3f::kForward, Vector3f::kForward, Vector3f::kForward};
        const std::array<Vector2f, 3> uv{{{0, 0}, {1, 0}, {0, 1}}};
        const std::array<u32, 3> indices{0u, 1u, 2u};
        const std::array<AABB, 2> bounds{AABB{{0, 0, 0}, {1, 1, 0}}, AABB{{0, 0, 0}, {1, 1, 0}}};
        mesh->SetVertices(std::span<const Vector3f>(vertices));
        mesh->SetNormals(std::span<const Vector3f>(normals));
        mesh->SetUVs(std::span<const Vector2f>(uv));
        mesh->AddSubmesh(std::span<const u32>(indices));
        mesh->SetBounds(std::span<const AABB>(bounds));
        mesh->BuildDerivedData();
        Render::Mesh::ImportedMaterialInfo imported_material(0u, "Deferred material");
        imported_material._asset_guid = material_result._guid;
        mesh->AddCacheMaterial(std::move(imported_material));

        AssetCreateRequest mesh_request;
        mesh_request._uri = "project://Meshes/Test.alasset";
        mesh_request._object = mesh;
        const std::array<AssetDependency, 1> dependencies{{{material_result._guid, EAssetDependencyType::kRuntime}}};
        const auto mesh_result = editor.CreateDeferred(mesh_request, dependencies);
        Require(mesh_result._success, "Deferred mesh");
        Require(system.GetHandle<Render::Mesh>(mesh_result._guid).ResolveMutableSnapshot() == mesh, "Runtime mesh identity");
        Require(!fs::exists(config._project_asset_root / "Meshes/Test.alasset")
            && !fs::exists(config._project_asset_root / "Meshes/Test.alasset.almesh")
            && !fs::exists(config._project_asset_root / "Materials/Test.alasset"), "Deferred assets must not write files");
        const auto record = system.Database().Find(mesh_result._guid);
        Require(record && record->_dependencies.size() == 1u && record->_dependencies[0]._guid == material_result._guid,
                "Deferred dependency retained");

        mesh_request._overwrite = true;
        mesh_request._expected_snapshot_revision = system.GetHandle<Render::Mesh>(mesh_result._guid).GetRevision() + 1u;
        const auto stale = editor.CreateDeferred(mesh_request, dependencies);
        Require(!stale._success && stale._code == "asset_stale_revision", "Stale revision rejected");
        Require(system.GetHandle<Render::Mesh>(mesh_result._guid).ResolveMutableSnapshot() == mesh, "Stale publication unchanged");

        auto disposable = MakeRef<Render::Material>(nullptr, "Disposable");
        AssetCreateRequest disposable_request;
        disposable_request._uri = "project://Materials/Disposable.alasset";
        disposable_request._object = disposable;
        const auto disposable_result = editor.CreateDeferred(disposable_request);
        Require(disposable_result._success, "Create disposable deferred asset");
        const auto disposable_revision = system.GetHandle<Render::Material>(disposable_result._guid).GetRevision();
        Require(!editor.DiscardDeferred(disposable_result._guid, disposable_revision + 1u), "Reject stale discard");
        {
            const auto binding = system.BindAssetReference(disposable_result._guid);
            Require(binding._pin && !editor.DiscardDeferred(disposable_result._guid, disposable_revision), "Reject pinned discard");
        }
        Require(editor.DiscardDeferred(disposable_result._guid, disposable_revision), "Discard unreferenced deferred asset");
        Require(!system.Database().Find(disposable_result._guid) && !editor.IsDeferred(disposable_result._guid)
            && !fs::exists(config._project_asset_root / "Materials/Disposable.alasset"), "Discard has no file or catalog entry");

        auto scene = MakeRef<SceneAssetDocument>();
        scene->_scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        SceneEntityDocument entity;
        entity._entity_guid = Guid::Generate();
        entity._has_transform_component = true;
        entity._has_hierarchy_component = true;
        entity._has_static_mesh_component = true;
        entity._static_mesh_component._mesh_guid = mesh_result._guid.ToString();
        scene->_entities.push_back(entity);
        Require(!editor.CreateAndSave("project://Scenes/Test.alasset", scene)._success
            && !fs::exists(config._project_asset_root / "Scenes/Test.alasset"), "Scene cannot save deferred references");
        Require(!editor.Save(mesh_result._guid) && editor.IsDeferred(mesh_result._guid)
            && !fs::exists(config._project_asset_root / "Meshes/Test.alasset"), "Mesh cannot save a deferred material dependency");

        const auto saved_material = editor.CreateAndSave(AssetCreateRequest{._uri = material_request._uri,
            ._object = material, ._overwrite = true});
        Require(saved_material._success && saved_material._guid == material_result._guid, "Material save retains GUID");
        {
            std::ifstream database(config._project_database_path, std::ios::binary);
            Require(database.good(), "Read saved asset index");
            const std::string index{std::istreambuf_iterator<char>(database), std::istreambuf_iterator<char>()};
            Require(index.find(material_result._guid.ToString()) != std::string::npos
                && index.find(mesh_result._guid.ToString()) == std::string::npos, "Index excludes unsaved deferred mesh");
        }
        Require(!editor.IsDeferred(material_result._guid) && editor.IsDeferred(mesh_result._guid), "Only saved owner leaves deferred state");
        Require(!editor.DiscardDeferred(material_result._guid, system.GetHandle<Render::Material>(material_result._guid).GetRevision()),
                "Saved asset cannot be discarded");
        mesh_request._expected_snapshot_revision.reset();
        const auto saved_mesh = editor.CreateAndSave(mesh_request);
        Require(saved_mesh._success && saved_mesh._guid == mesh_result._guid, "Mesh save retains GUID");
        Require(fs::exists(config._project_asset_root / "Meshes/Test.alasset")
            && fs::exists(config._project_asset_root / "Meshes/Test.alasset.almesh")
            && fs::exists(config._project_asset_root / "Materials/Test.alasset"), "Explicit save writes files");
        std::ifstream saved_document(config._project_asset_root / "Meshes/Test.alasset", std::ios::binary);
        const std::string saved_bytes{std::istreambuf_iterator<char>(saved_document), std::istreambuf_iterator<char>()};
        rapidjson::Document saved_json;
        saved_json.Parse(saved_bytes.data(), saved_bytes.size());
        Require(saved_json.IsObject() && saved_json.HasMember("_file") && saved_json["_file"].IsString()
            && std::string_view(saved_json["_file"].GetString(), saved_json["_file"].GetStringLength()) == "Test.alasset.almesh",
            "Saved document references its exact durable sidecar");
        const auto saved_record = system.Database().Find(mesh_result._guid);
        Require(saved_record && std::any_of(saved_record->_dependencies.begin(), saved_record->_dependencies.end(),
            [&](const auto &dependency) { return dependency._guid == material_result._guid; }), "Saved mesh dependency retained");

        const auto source_path = root / "external.bin";
        std::ofstream(source_path, std::ios::binary) << "abc";
        auto source_material = MakeRef<Render::Material>(nullptr, "Source material");
        AssetCreateRequest source_request;
        source_request._uri = "project://Materials/Source.alasset";
        source_request._object = source_material;
        source_request._source_reference = "project://Materials/Source.bin";
        source_request._external_source_path = source_path;
        source_request._expected_source_hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        const auto source_result = editor.CreateDeferred(source_request);
        Require(source_result._success, "Register deferred source");
        std::ofstream(source_path, std::ios::binary | std::ios::trunc) << "abd";
        Require(!editor.Save(source_result._guid) && editor.IsDeferred(source_result._guid), "Changed source cannot be saved");
        std::ofstream(source_path, std::ios::binary | std::ios::trunc) << "abc";
        Require(editor.Save(source_result._guid) && !editor.IsDeferred(source_result._guid), "Save restores source from provenance");

        const auto cold_source_path = root / "cold-external.bin";
        std::ofstream(cold_source_path, std::ios::binary) << "abc";
        auto cold_material = MakeRef<Render::Material>(nullptr, "Cold source material");
        AssetCreateRequest cold_request;
        cold_request._uri = "project://Materials/ColdSource.alasset";
        cold_request._object = cold_material;
        cold_request._source_reference = "project://Materials/ColdSource.bin";
        cold_request._external_source_path = cold_source_path;
        Require(!editor.CreateDeferred(cold_request), "Unverified external source requires explicit opt-in");
        cold_request._allow_unverified_external_source = true;
        const auto cold_result = editor.CreateDeferred(cold_request);
        Require(cold_result._success && editor.IsDeferred(cold_result._guid), "Opt-in unverified source can be deferred");
        Require(!editor.Save(cold_result._guid) && editor.IsDeferred(cold_result._guid)
            && !fs::exists(config._project_asset_root / "Materials/ColdSource.alasset"), "Unverified source cannot be saved");
        cold_request._overwrite = true;
        cold_request._allow_unverified_external_source = false;
        cold_request._expected_source_hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        const auto verified_result = editor.CreateDeferred(cold_request);
        Require(verified_result._success && verified_result._guid == cold_result._guid, "Verified deferred source retains identity");
        Require(editor.Save(cold_result._guid) && !editor.IsDeferred(cold_result._guid), "Verified source can be saved");
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
        return 2;
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if (fs::exists(root) || !root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/"))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    Core::ThreadPool::Init(2u, "DeferredAssetCpu");
    bool success = false;
    try
    {
        Run(root);
        success = true;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
    }
    if (auto *system = AssetSystem::TryGet())
    {
        system->BeginShutdown();
        system->Drain();
        system->ReleaseRuntimeResources();
        AssetSystem::Shutdown();
    }
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    std::cout << (success ? "PASS" : "FAIL") << '\n';
    return success ? 0 : 1;
}
