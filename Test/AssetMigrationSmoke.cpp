#include "Assets/AssetHandlers.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/ScriptAsset.h"
#include "Assets/PrefabAsset.h"
#include "Scene/PrefabSystem.h"
#include "Objects/JsonArchive.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/FileWatcher.h"
#include "Framework/Script/ScriptSystem.h"
#include "Project/ProjectManager.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <type_traits>

using namespace Ailu;
static_assert(std::is_same_v<decltype(AssetRecord::_uri), String>);
static_assert(!std::is_base_of_v<Object, AssetRecord>);
static_assert(std::is_same_v<decltype(Asset::_addi_info), String>);

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    String ReadBytes(const Path &path)
    {
        std::ifstream input(path, std::ios::binary);
        Require(input.good(), "read fixture");
        return String(std::istreambuf_iterator<char>(input), {});
    }
}

int main(int argc, char **argv)
{
    const Path initial_directory = std::filesystem::current_path();
    const Path log_directory = std::filesystem::temp_directory_path() / L"AiluAssetMigrationSmokeLogs";
    std::filesystem::create_directories(log_directory);
    std::filesystem::current_path(log_directory);
    LogMgr::Init();
    ProjectManager::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        Require(argc == 3, "usage: AssetMigrationSmoke record|replay <isolated fixture root>");
        const bool record = String(argv[1]) == "record";
        Require(record || String(argv[1]) == "replay", "unknown mode");
        Path root;
        Require(PathUtils::TryPathFromUtf8(argv[2], root) && root.is_absolute(), "absolute UTF-8 root required");
        const Path schema_root = root.parent_path();
        if (!record)
        {
            const auto ticks = std::stoll(ReadBytes(root / L"source-time.txt"));
            const Path replay_root = log_directory / ToWChar(Guid::Generate().ToString());
            std::filesystem::copy(root, replay_root, std::filesystem::copy_options::recursive);
            root = replay_root;
            using FileTime = std::filesystem::file_time_type;
            std::filesystem::last_write_time(root / L"旧工程_😀/Assets/源文件_😀.lua",
                                            FileTime(FileTime::duration(ticks)));
        }
        if (record)
        {
            Require(!std::filesystem::exists(root), "record refuses to overwrite an existing fixture");
            std::filesystem::create_directories(root);
            Require(ProjectManager::Get().CreateProject(root.wstring(), "旧工程_😀"), "create legacy project");
        }
        else
        {
            Require(ProjectManager::Get().OpenProject((root / L"旧工程_😀/旧工程_😀.ailuproject").wstring()),
                    "reopen legacy project descriptor");
        }
        auto &project = ProjectManager::Get().CurrentProject();
        const Path asset_root(project.AssetDirectory());
        const Path document_path = asset_root / L"中文_日本_😀.alasset";
        if (record)
        {
            std::ofstream source(asset_root / L"源文件_😀.lua", std::ios::binary);
            source << "return { name = '中文_日本_😀' }\n";
            Require(source.good(), "write source");
        }
        std::filesystem::create_directories(root / L"Engine");
        std::filesystem::create_directories(root / L"Editor");
        ResourceMgrInitConfig resource_config;
        resource_config._engine_root = root / L"Engine";
        resource_config._editor_root = root / L"Editor";
        resource_config._project_root = project.RootDirectory();
        resource_config._project_asset_root = project.AssetDirectory();
        resource_config._project_library_root = project.LibraryDirectory();
        resource_config._project_database_path = resource_config._project_library_root / "AssetDatabase.json";
        resource_config._cache_root = resource_config._project_library_root;
        resource_config._mount_project = true;
        resource_config._cpu_only = true;
        resource_config._validate_builtin_roots = false;
        ResourceMgr resources;
        Require(resources.Initialize(resource_config) == 0, "CPU metadata initialize and assetdb replay");
        Asset utf8_asset(ScriptAsset::StaticType(), StringView("project://中文_日本_😀.alasset"));
        utf8_asset._addi_info = "子网格_日本_😀";
        Asset copied_asset;
        copied_asset.CopyFrom(utf8_asset);
        Require(copied_asset.Record()._uri == "project://中文_日本_😀.alasset" &&
                copied_asset._addi_info == utf8_asset._addi_info, "UTF-8 fields survive copy");
        bool invalid_utf8_rejected = false;
        try
        {
            Asset invalid_utf8(ScriptAsset::StaticType(), StringView("project://\xFF"));
        }
        catch (const std::invalid_argument &)
        {
            invalid_utf8_rejected = true;
        }
        Require(invalid_utf8_rejected, "Asset constructor rejects malformed UTF-8");
        const Guid runtime_guid("31234567-89ab-cdef-0123-456789abcdef");
        const String metadata_runtime_id = "runtime://migration/script_中文_😀";
        const auto metadata_runtime_object = MakeRef<ScriptAsset>("runtime");
        const auto metadata_runtime = resources.RegisterRuntimeResource(metadata_runtime_id, metadata_runtime_object, runtime_guid);
        Require(metadata_runtime._success && !resources.Database().Find(runtime_guid) &&
                    resources.GetAsset(metadata_runtime_id) == nullptr && resources.GuidToAssetPath(runtime_guid) == metadata_runtime_id &&
                    resources.GetRef<ScriptAsset>(runtime_guid) == metadata_runtime_object,
                "explicit runtime identity resolves without entering the persistent catalog");
        Require(resources.ReleaseRuntimeResource(runtime_guid), "release explicit runtime identity");
        const Guid guid("01234567-89ab-cdef-0123-456789abcdef");
        const String uri = "project://中文_日本_😀.alasset";
        ScriptAssetHandler script_handler;
        IAssetHandler &handler = script_handler;
        AssetSaveContext save;
        save._resource_mgr = &resources;
        save._asset_path = uri;
        save._system_path = document_path;
        if (record)
        {
            Asset asset(guid, ScriptAsset::StaticType(), uri);
            asset._p_obj = MakeRef<ScriptAsset>("project://源文件_😀.lua");
            asset.Name("中文_日本_😀");
            save._asset = &asset;
            Require(handler.Save(save), "save real legacy ScriptAssetDocument");
        }
        const String golden_document = ReadBytes(document_path);
        if (!record)
            Require(resources.GetAsset(uri) && resources.GetAsset(uri)->GetGuid() == guid, "old assetdb lookup");
        AssetLoadContext load;
        load._resource_mgr = &resources;
        load._asset_path = uri;
        load._system_path = document_path;
        auto &registry = resources.GetMutableAssetRegistry();
        const auto handle = registry.GetOrCreateHandle<Object>(guid);
        for (u32 iteration = 0; iteration < 2; ++iteration)
        {
            auto candidate = handler.Load(load);
            Require(candidate && candidate->GetGuid() == guid, "legacy document GUID");
            Require(candidate->Name() == "中文_日本_😀", "legacy document name");
            Require(candidate->As<ScriptAsset>()->SourceFile() == "project://源文件_😀.lua", "source URI");
            auto *asset = resources.RegisterAsset(std::move(candidate));
            Require(asset && resources.GetAsset(uri) == asset && resources.GetAsset(guid) == asset && resources.GuidToAssetPath(guid) == uri,
                    "URI/GUID lookup");
            Require(resources.GetAsset("project://中文_日本_😀.alasset") == asset, "direct UTF-8 URI lookup");
            const ResourceMgr &database = resources;
            const auto records = database.Database().Query();
            const auto match = std::find_if(records.begin(), records.end(), [](const AssetRecord &record)
            {
                return !record._sub_asset && PathUtils::GetFileName(record._uri).starts_with("中文_日本_");
            });
            Require(match != records.end() && match->_guid == database.GetAsset(uri)->GetGuid(),
                    "UTF-8 filename prefix scan agrees with exact URI lookup");
            Require(handle.IsValid() && handle.Resolve() && handle.GetRevision() == iteration + 1, "stable publish");
            save._asset = asset;
            // Re-save to a separate file: replay never overwrites the legacy golden document.
            save._system_path = root / L"roundtrip.alasset";
            Require(handler.Save(save), "save loaded document");
            Require(ReadBytes(root / L"roundtrip.alasset") == golden_document, "byte-exact document round trip");
        }
        SourceFingerprint fingerprint;
        Require(CalculateSourceFingerprint((asset_root / L"源文件_😀.lua").wstring(), fingerprint), "source fingerprint");
        if (record)
        {
            std::ofstream timestamp(root / L"source-time.txt");
            timestamp << fingerprint._last_write_time;
            Require(timestamp.good(), "save source timestamp for cross-checkout replay");
        }
        AssetArtifactKey key;
        key._source_hash = fingerprint._content_hash;
        key._dependency_hash = HashArtifactDependency("project://源文件_😀.lua", fingerprint);
        key._artifact_version = kMeshArtifactVersion;
        DerivedDataCache cache((root / L"Library").wstring());
        const Vector<u8> payload = {1, 2, 3, 4};
        AssetArtifactWriter writer;
        writer.AddSection(1, payload);
        Vector<u8> artifact;
        Require(writer.Serialize(EAssetArtifactType::kMesh, kMeshArtifactVersion, key, artifact), "artifact serialize");
        if (record)
            Require(cache.Store(guid, key, artifact), "store baseline DDC");
        Vector<u8> cached;
        Require(cache.TryLoad(guid, key, cached) && cached == artifact, "warm baseline DDC exact hit");
        const String observation = std::format("{}\n{}\n{}\n{}\n{}\n", guid.ToString(),
            uri, fingerprint._content_hash, key.Hash(), handle.GetRevision());
        if (record)
        {
            std::ofstream output(root / L"observed.txt", std::ios::binary);
            output << observation;
            Require(output.good(), "write baseline observations");
        }
        Require(ReadBytes(root / L"observed.txt") == observation, "record/replay observation equality");
        auto *registered = resources.GetAsset(uri);
        auto duplicate = MakeScope<Asset>(Guid("21234567-89ab-cdef-0123-456789abcdef"),
                                          ScriptAsset::StaticType(), uri);
        Require(resources.RegisterAsset(std::move(duplicate)) == nullptr && resources.GetAsset(uri) == registered,
                "duplicate URI cannot steal another GUID");
        const Guid dependency_guid("11234567-89ab-cdef-0123-456789abcdef");
        registry.SetDependencies(handle, {{dependency_guid, EAssetDependencyType::kBuildAndRuntime}});
        Require(registry.GetDependencies(handle).size() == 1, "dependency registration");
        resources.RegisterSubAsset(registered, dependency_guid, MakeRef<ScriptAsset>("project://源文件_😀.lua"),
                                   "子资产_😀");
        Require(resources.GetSubAssets(ScriptAsset::StaticType()).size() == 1, "subasset registration");
        Require(resources.RenameAsset(registered, "重命名_😀"), "rename registry key");
        Require(resources.GetAsset(uri) == nullptr && resources.GetAsset("project://重命名_😀.alasset") == registered,
                "rename lookup coherence");
        std::filesystem::create_directories(asset_root / L"目录");
        Require(resources.MoveAsset(registered, "project://目录/重命名_😀.alasset"), "move registry key");
        Require(resources.GetAsset("project://重命名_😀.alasset") == nullptr &&
                resources.GetAsset("project://目录/重命名_😀.alasset") == registered, "move lookup coherence");
        Require(handle.IsValid() && handle.Resolve(), "rename/move preserve handle");
        Require(registry.GetDependencies(handle).size() == 1 && handle.GetRevision() == 2,
                "rename/move preserve dependencies and revision");
        Require(resources.MoveAsset(registered, uri), "restore original URI");
        registered->Name("中文_日本_😀");
        resources.ReleaseSubAssetPayloads(guid);
        Require(resources.GetSubAssets(ScriptAsset::StaticType()).size() == 1u && resources.Database().Find(dependency_guid).has_value(),
                "releasing a child payload preserves its catalog identity");
        resources.UnregisterSubAsset(dependency_guid);
        Require(resources.GetSubAssets(ScriptAsset::StaticType()).empty() && !resources.Database().Find(dependency_guid),
                "explicit subasset unregister removes identity without deleting its owner");
        Require(resources.GetRef<ScriptAsset>(uri) == registered->AsRef<ScriptAsset>(), "UTF-8 resource pool lookup");
        Require(resources.ReloadAsset(registered) && handle.GetRevision() == 3, "handler reload publishes once");
        Require(resources.GetRef<ScriptAsset>(uri) != nullptr, "pool hit after reload");
        auto runtime_object = MakeRef<ScriptAsset>("runtime");
        const String runtime_id = "runtime://migration/中文_😀";
        const auto runtime_registration = resources.RegisterRuntimeResource(runtime_id, runtime_object);
        Require(runtime_registration._success && resources.GetRef<ScriptAsset>(runtime_id) == runtime_object, "runtime identity cache hit");
        Require(resources.ReleaseRuntimeResource(runtime_registration._guid), "runtime identity releases through its registration owner");
        Require(!resources.GetRef<ScriptAsset>(runtime_id), "runtime identity cache release");
        bool rejected = false;
        try
        {
            auto invalid = MakeScope<Asset>(ScriptAsset::StaticType(), String("\xFF"));
            resources.RegisterAsset(std::move(invalid));
        }
        catch (const std::invalid_argument &)
        {
            rejected = true;
        }
        Require(rejected && resources.GetAsset(uri) == registered, "invalid UTF-8 key leaves registry intact");
        if (!record)
        {
            JsonArchive legacy_scene_archive;
            legacy_scene_archive.Load(schema_root / L"legacy-scene.almap");
            Require(legacy_scene_archive.IsLoaded(), "open unchanged HEAD Scene document");
            SceneAssetDocument legacy_scene;
            legacy_scene.Deserialize(legacy_scene_archive);
            Require(legacy_scene._header._guid == "6abca545-d271-4c76-b214-913472735574" &&
                    !legacy_scene._entities.empty(), "legacy Scene GUID and entities");
            JsonArchive scene_output;
            legacy_scene.Serialize(scene_output);
            JsonArchive scene_input;
            Require(scene_input.LoadFromString(scene_output.SaveToString()), "Scene document reserialization");
            SceneAssetDocument restored_scene;
            restored_scene.Deserialize(scene_input);
            Require(restored_scene._header._guid == legacy_scene._header._guid &&
                    restored_scene._entities.size() == legacy_scene._entities.size(), "Scene identity round trip");
            for (size_t index = 0; index < legacy_scene._entities.size(); ++index)
                Require(restored_scene._entities[index]._entity_guid == legacy_scene._entities[index]._entity_guid,
                        "Scene persistent entity GUID round trip");
            PrefabAssetHandler prefab_handler;
            IAssetHandler &prefab_loader = prefab_handler;
            AssetLoadContext prefab_load;
            prefab_load._resource_mgr = &resources;
            prefab_load._asset_path = "project://旧预制_日本_😀.alprefab";
            const Path prefab_golden = schema_root / L"legacy-prefab.alprefab";
            prefab_load._system_path = asset_root / L"旧预制_日本_😀.alprefab";
            if (!std::filesystem::exists(prefab_load._system_path))
            {
                std::filesystem::copy_file(prefab_golden, prefab_load._system_path);
            }
            Require(ReadBytes(prefab_load._system_path) == ReadBytes(prefab_golden), "replay Prefab copy preserves golden bytes at its mounted URI");
            auto prefab_candidate = prefab_loader.Load(prefab_load);
            Require(prefab_candidate && prefab_candidate->Name() == "旧预制_日本_😀", "load version-1 Prefab schema");
            auto *prefab_asset = resources.RegisterAsset(std::move(prefab_candidate));
            Require(prefab_asset != nullptr, "register isolated Prefab fixture without URI conflict");
            SceneManagement::Scene prefab_scene("Prefab encoding acceptance", false);
            const auto instance = SceneManagement::PrefabSystem::Instantiate(
                prefab_scene, *prefab_asset->As<PrefabAssetDocument>());
            Require(instance._root != ECS::kInvalidEntity, "instantiate legacy Prefab document");
            const auto *script_reference = prefab_scene.GetRegister().GetComponent<ECS::ScriptComponent>(instance._root);
            Require(script_reference && script_reference->_script_asset == guid &&
                    resources.GetAsset(resources.GuidToAssetPath(script_reference->_script_asset)) != nullptr,
                    "legacy Prefab script GUID resolves through migrated URI index");
            // Exercise real CPU import and document/source disk operations only in the replay copy.
            const Path import_root = asset_root / L"导入_日本_😀";
            const Path moved_root = asset_root / L"移动_日本_😀";
            std::filesystem::create_directories(import_root);
            std::filesystem::create_directories(moved_root);
            const Path audio_source = root / L"声音_日本_😀.wav";
            const unsigned char wave[] = {
                'R','I','F','F',38,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
                1,0,1,0,0x40,0x1f,0,0,0x80,0x3e,0,0,2,0,16,0,'d','a','t','a',2,0,0,0,0,0};
            {
                std::ofstream output(audio_source, std::ios::binary);
                output.write(reinterpret_cast<const char *>(wave), sizeof(wave));
                Require(output.good(), "write PCM source");
            }
            auto imported = resources.ImportResource(audio_source, import_root);
            Require(imported != nullptr, "CPU audio import under Unicode native directory");
            auto *audio_asset = resources.GetAsset("project://导入_日本_😀/声音_日本_😀.alasset");
            Require(audio_asset && audio_asset->As<AudioClip>(), "import registers UTF-8 audio URI");
            const Guid audio_guid = audio_asset->GetGuid();
            const auto audio_handle = registry.GetOrCreateHandle<Object>(audio_guid);
            Require(resources.SaveAsset(audio_asset), "save imported audio document");
            const Path original_document = import_root / L"声音_日本_😀.alasset";
            const Path renamed_document = import_root / L"重命名_日本_😀.alasset";
            Require(resources.RenameAsset(audio_asset, "重命名_日本_😀"), "rename imported audio URI");
            Require(resources.MoveAsset(audio_asset, "project://移动_日本_😀/重命名_日本_😀.alasset"),
                    "move imported audio URI with its source");
            const auto revision = audio_handle.GetRevision();
            Require(resources.ReloadAsset(audio_asset) && audio_asset->GetGuid() == audio_guid &&
                    audio_handle.GetRevision() == revision + 1, "moved audio reload preserves GUID and handle");
            Path runtime_source;
            Require(PathUtils::TryPathFromUtf8(audio_asset->As<AudioClip>()->_runtime_path, runtime_source) &&
                    std::filesystem::is_regular_file(runtime_source), "moved audio source exists");
            const String removed_uri = audio_asset->Record()._uri;
            Require(resources.DeleteAsset(audio_asset), "authoring delete removes document and registration");
            resources.Tick(0.0f);
            std::filesystem::remove(moved_root / renamed_document.filename());
            std::filesystem::remove(runtime_source);
            Require(!resources.GetAsset(removed_uri) && !audio_handle.Resolve(), "delete removes URI and object");

            ScriptSystem scripts;
            Require(scripts.Initialize() == 0, "initialize standalone ScriptSystem");
            SceneManagement::Scene script_scene("Unicode script scene", false);
            const Path script_path = asset_root / L"脚本_日本_😀.lua";
            const String source = "\xEF\xBB\xBF#!/usr/bin/lua\nencoding_run_file = 73\nreturn { "
                "on_create = function(self) encoding_created = 1 end, "
                "on_reload = function(self) encoding_reloads = (encoding_reloads or 0) + 1 end }\n";
            const auto write_script = [&]()
            {
                std::ofstream output(script_path, std::ios::binary);
                output << source;
                Require(output.good(), "write Unicode Lua source");
            };
            write_script();
            String utf8_script_path;
            Require(PathUtils::TryPathToUtf8(script_path, utf8_script_path), "encode native script path");
            Require(scripts.RunFile(utf8_script_path) && scripts.GetGlobalInt("encoding_run_file", 0) == 73,
                    "RunFile reads Unicode native path with BOM and interpreter line");
            const Guid script_guid("41234567-89ab-cdef-0123-456789abcdef");
            auto script_asset = MakeScope<Asset>(script_guid, ScriptAsset::StaticType(),
                                                StringView("project://脚本_日本_😀.alasset"));
            script_asset->_p_obj = MakeRef<ScriptAsset>("project://脚本_日本_😀.lua");
            Require(resources.RegisterAsset(std::move(script_asset)) != nullptr, "register Unicode script asset");
            const auto entity = script_scene.AddObject("脚本实体_😀");
            auto &component = script_scene.GetRegister().AddComponent<ECS::ScriptComponent>(entity, script_guid);
            scripts.FixedUpdateComponent(&script_scene, entity, component, 0.02f);
            Require(scripts.GetGlobalInt("encoding_created", 0) == 1, "GUID-bound Unicode prototype executes");
            FileWatchService watcher;
            watcher.AddFile(script_path);
            watcher.Snapshot();
            ResourceReloadService reload_service;
            FileChangeDispatcher dispatcher;
            dispatcher.SetReloadService(&reload_service);
            const auto dispatch_one = [&](FileChangeType expected)
            {
                const auto events = watcher.PollChanges();
                Require(events.size() == 1 && events.front()._type == expected, "one native watcher event");
                dispatcher.Dispatch(events.front());
                scripts.Tick(0.016f);
            };
            const auto original_time = std::filesystem::last_write_time(script_path);
            write_script();
            std::filesystem::last_write_time(script_path, original_time + std::chrono::seconds(2));
            dispatch_one(FileChangeType::kModified);
            Require(scripts.GetGlobalInt("encoding_reloads", 0) == 1, "watcher reload executes once");
            std::filesystem::remove(script_path);
            dispatch_one(FileChangeType::kRemoved);
            Require(scripts.GetGlobalInt("encoding_reloads", 0) == 1, "delete preserves last good prototype");
            write_script();
            dispatch_one(FileChangeType::kAdded);
            Require(scripts.GetGlobalInt("encoding_reloads", 0) == 2, "restore reload executes once");
            scripts.DestroyComponent(&script_scene, entity, component);
            scripts.Finalize();
        }
        if (record)
            resources.Finalize();
        resources.BeginShutdown();
        resources.Drain();
        resources.ReleaseRuntimeResources();
        std::cout << observation << "AssetMigrationSmoke passed\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    ProjectManager::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    std::filesystem::current_path(initial_directory);
    return result;
}
