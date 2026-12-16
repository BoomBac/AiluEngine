#include <chrono>
#include "Framework/Common/StringConversion.h"
#include "AssetHandlerFixture.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/ScriptComponents.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/ShaderDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Common/ThreadPool.h"
#include "Assets/AssetHandlers.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/ScriptAsset.h"
#include "Assets/PrefabAsset.h"
#include "Render/2D/SpriteAtlas.h"
#include "Scene/PrefabSystem.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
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
static_assert(std::is_same_v<decltype(AssetRecord::_source_reference), String>);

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
    const Path log_directory = Path(L"F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M3_20261205_01/migration-logs") /
                               PathUtils::FromUtf8(Guid::Generate().ToString());
    std::filesystem::create_directories(log_directory);
    std::filesystem::current_path(log_directory);
    LogMgr::Init();
    ProjectManager::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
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
        AssetSystemInitConfig resource_config;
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
        AssetSystem resources;
        Require(resources.Initialize(resource_config) == 0, "CPU metadata initialize and assetdb replay");
        AssetRecord utf8_record;
        utf8_record._guid = Guid::Generate();
        utf8_record._uri = "project://中文_日本_😀.alasset";
        utf8_record._type = ScriptAsset::StaticType();
        utf8_record._source_reference = "project://源文件_😀.lua";
        const AssetRecord copied_record = utf8_record;
        Require(copied_record._uri == utf8_record._uri && copied_record._source_reference == utf8_record._source_reference,
                "UTF-8 metadata fields survive value copy without payload ownership");
        String invalid_uri;
        Require(!AssetStorage::NormalizeUri(StringView("project://\xFF"), invalid_uri), "Storage rejects malformed UTF-8 identity");
        const Guid runtime_guid("31234567-89ab-cdef-0123-456789abcdef");
        Weak<ScriptAsset> runtime_observer;
        {
            auto runtime_object = MakeRef<ScriptAsset>("owned runtime object");
            runtime_observer = runtime_object;
            Require(!resources.Database().Find(runtime_guid) && !resources.GetAssetRegistry().FindHandle(runtime_guid).IsValid() &&
                        resources.GetAssetGuid(runtime_object.get()).IsEmpty(),
                    "a nonasset consumer owns its snapshot without persistent Catalog or Registry identity");
        }
        Require(runtime_observer.expired(), "nonasset snapshot retires with its actual consumer owner");
        const Guid guid("01234567-89ab-cdef-0123-456789abcdef");
        const String uri = "project://中文_日本_😀.alasset";
        ScriptAssetHandler script_handler;
        IAssetHandler &handler = script_handler;
        AssetRecord script_record;
        script_record._guid = guid;
        script_record._uri = uri;
        script_record._name = "中文_日本_😀";
        script_record._type = ScriptAsset::StaticType();
        script_record._source_reference = "project://源文件_😀.lua";
        AssetSaveContext save;
        save._record = &script_record;
        save._storage = &resources.Storage();
        save._database = &resources.Database();
        save._registry = &resources.GetAssetRegistry();
        save._system_path = document_path;
        if (record)
        {
            save._snapshot = MakeRef<ScriptAsset>("project://源文件_😀.lua");
            const auto serialized = handler.Save(save);
            Require(static_cast<bool>(serialized), "serialize real legacy ScriptAssetDocument without IO");
            std::ofstream document(document_path, std::ios::binary);
            document << serialized._document;
            Require(document.good(), "persist exact-GUID legacy Script fixture");
        }
        const String golden_document = ReadBytes(document_path);
        if (!record)
            Require(resources.Database().Find(uri) && resources.Database().Find(uri)->_guid == guid, "old assetdb lookup");
        AssetLoadContext load;
        load._record = &script_record;
        load._storage = &resources.Storage();
        load._resource_mgr = &resources;
        load._system_path = document_path;
        auto &registry = Ailu::AssetSystemTestAccess::Registry(resources);
        AssetHandle<Object> handle;
        for (u32 iteration = 0; iteration < 2; ++iteration)
        {
            auto candidate = Test::LoadFixtureCandidate(handler, load);
            Require(candidate && candidate._document_guid == guid, "legacy document GUID");
            Require(candidate._name == "中文_日本_😀", "legacy document name");
            Require(std::dynamic_pointer_cast<ScriptAsset>(candidate._object)->SourceFile() == "project://源文件_😀.lua", "source URI");
            if (iteration == 0u)
            {
                Require(resources.Authoring().RegisterDocument(uri, ScriptAsset::StaticType())._success, "register legacy Script document identity");
                Require(resources.LoadSnapshot<ScriptAsset>(uri) != nullptr, "load registered Script document");
                handle = resources.GetHandle<Object>(guid);
            }
            else
            {
                Require(resources.ReloadAsset(guid), "reload legacy Script document");
            }
            const auto asset_record = resources.Database().Find(uri);
            Require(asset_record && asset_record->_guid == guid && resources.Database().Find(guid)->_uri == uri && resources.GuidToAssetPath(guid) == uri,
                    "URI/GUID lookup");
            Require(resources.Database().Find("project://中文_日本_😀.alasset")->_guid == guid, "direct UTF-8 URI lookup");
            const auto records = resources.Database().Query();
            const auto match = std::find_if(records.begin(), records.end(), [](const AssetRecord &entry)
            {
                return !entry._sub_asset && PathUtils::GetFileName(entry._uri).starts_with("中文_日本_");
            });
            Require(match != records.end() && match->_guid == guid, "UTF-8 filename prefix scan agrees with exact URI lookup");
            Require(handle.IsValid() && handle.Resolve() && handle.GetRevision() == iteration + 1, "stable publish");
            save._record = &*asset_record;
            save._snapshot = handle.Resolve();
            save._system_path = root / L"roundtrip.alasset";
            const auto roundtrip = handler.Save(save);
            Require(static_cast<bool>(roundtrip), "serialize loaded document");
            Require(roundtrip._document == golden_document && ReadBytes(document_path) == golden_document,
                    "byte-exact document round trip with no handler disk mutation");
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
        const auto registered = resources.Database().Find(uri);
        const String before_duplicate = ReadBytes(document_path);
        Require(!resources.Authoring().CreateAndSave(uri, MakeRef<ScriptAsset>("project://源文件_😀.lua"))._success &&
                    resources.Database().Find(uri)->_guid == guid && ReadBytes(document_path) == before_duplicate,
                "duplicate URI cannot steal another GUID or overwrite its document");
        const Guid dependency_guid("11234567-89ab-cdef-0123-456789abcdef");
        registry.SetDependencies(handle, {{dependency_guid, EAssetDependencyType::kBuildAndRuntime}});
        Require(registry.GetDependencies(handle).size() == 1, "dependency registration");
        auto atlas = MakeRef<Render::SpriteAtlas>("子资产_😀");
        atlas->Sprites().push_back(MakeRef<Render::Sprite>("子资产_😀"));
        const auto atlas_created = resources.Authoring().CreateAndSave(record ? "project://迁移图集_record_😀.alasset" : "project://迁移图集_replay_😀.alasset", atlas);
        Require(atlas_created._success && resources.Database().Children(atlas_created._guid).size() == 1u, "real atlas subasset group registration");
        const Guid child_guid = resources.Database().Children(atlas_created._guid).front();
        const auto child_handle = resources.GetHandle<Render::Sprite>(child_guid);
        Require(child_handle.Resolve() != nullptr, "child payload is owned by its Registry group");
        Require(resources.Authoring().Rename(guid, "重命名_😀"), "rename registry key");
        Require(!resources.Database().Find(uri) && resources.Database().Find("project://重命名_😀.alasset")->_guid == guid, "rename lookup coherence");
        std::filesystem::create_directories(asset_root / L"目录");
        Require(resources.Authoring().Move(guid, "project://目录/重命名_😀.alasset"), "move registry key");
        Require(!resources.Database().Find("project://重命名_😀.alasset") &&
                resources.Database().Find("project://目录/重命名_😀.alasset")->_guid == guid, "move lookup coherence");
        Require(handle.IsValid() && handle.Resolve(), "rename/move preserve handle");
        Require(registry.GetDependencies(handle).size() == 1 && handle.GetRevision() == 2, "rename/move preserve dependencies and revision");
        Require(resources.Authoring().Move(guid, uri), "restore original URI");
        Require(resources.Authoring().Delete(atlas_created._guid), "remove the transient atlas fixture document and identity after each run");
        Require(!child_handle.IsValid() && !resources.Database().Find(child_guid) && resources.Database().Find(guid),
                "explicit owner unregister retires its child identity without deleting another owner");
        Require(resources.GetHandle<ScriptAsset>(uri).ResolveMutableSnapshot().get() == handle.Resolve().get(), "UTF-8 Registry lookup");
        Require(resources.ReloadAsset(guid) && handle.GetRevision() == 3, "handler reload publishes once");
        Require(resources.GetHandle<ScriptAsset>(uri).ResolveMutableSnapshot() != nullptr, "Registry hit after reload");
        Require(!resources.Authoring().Create(String("project://\xFF"), MakeRef<ScriptAsset>("invalid"))._success &&
                    resources.Database().Find(uri)->_guid == guid, "invalid UTF-8 key leaves registry intact");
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
            AssetDocumentHeader prefab_header;
            AssetRecord prefab_record;
            prefab_record._uri = "project://旧预制_日本_😀.alprefab";
            prefab_record._type = PrefabAssetDocument::StaticType();
            prefab_load._storage = &resources.Storage();
            prefab_load._record = &prefab_record;
            const Path prefab_golden = schema_root / L"legacy-prefab.alprefab";
            prefab_load._system_path = asset_root / L"旧预制_日本_😀.alprefab";
            if (!std::filesystem::exists(prefab_load._system_path))
            {
                std::filesystem::copy_file(prefab_golden, prefab_load._system_path);
            }
            Require(ReadBytes(prefab_load._system_path) == ReadBytes(prefab_golden), "replay Prefab copy preserves golden bytes at its mounted URI");
            Require(LoadAssetDocumentHeader(prefab_load._system_path.wstring(), prefab_header), "read legacy Prefab identity");
            prefab_record._guid = Guid(prefab_header._guid);
            auto prefab_candidate = Test::LoadFixtureCandidate(prefab_loader, prefab_load);
            Require(prefab_candidate && prefab_candidate._name == "旧预制_日本_😀", "load version-1 Prefab schema");
            Require(resources.Authoring().RegisterDocument(prefab_record._uri, PrefabAssetDocument::StaticType())._success,
                    "register isolated Prefab fixture without URI conflict");
            const auto prefab_asset = resources.LoadSnapshot<PrefabAssetDocument>(prefab_record._guid);
            Require(prefab_asset != nullptr, "legacy Prefab acquires a real published snapshot");
            SceneManagement::Scene prefab_scene("Prefab encoding acceptance", false);
            const auto instance = SceneManagement::PrefabSystem::Instantiate(
                prefab_scene, *prefab_asset);
            Require(instance._root != ECS::kInvalidEntity, "instantiate legacy Prefab document");
            const auto *script_reference = prefab_scene.GetRegister().GetComponent<ECS::ScriptComponent>(instance._root);
            Require(script_reference && script_reference->_script_asset == guid &&
                    resources.Database().Find(script_reference->_script_asset).has_value(),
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
            auto imported = resources.Authoring().Import(audio_source, import_root);
            Require(imported != nullptr, "CPU audio import under Unicode native directory");
            const auto audio_asset = resources.Database().Find("project://导入_日本_😀/声音_日本_😀.alasset");
            Require(audio_asset && resources.GetHandle<AudioClip>(audio_asset->_guid).ResolveMutableSnapshot(), "import registers UTF-8 audio URI");
            const Guid audio_guid = audio_asset->_guid;
            const auto audio_handle = registry.GetOrCreateHandle<Object>(audio_guid);
            Require(resources.Authoring().Save(audio_guid), "save imported audio document");
            const Path original_document = import_root / L"声音_日本_😀.alasset";
            const Path renamed_document = import_root / L"重命名_日本_😀.alasset";
            Require(resources.Authoring().Rename(audio_guid, "重命名_日本_😀"), "rename imported audio URI");
            Require(resources.Authoring().Move(audio_guid, "project://移动_日本_😀/重命名_日本_😀.alasset"),
                    "move imported audio URI with its source");
            const auto revision = audio_handle.GetRevision();
            Require(resources.ReloadAsset(audio_guid) && resources.Database().Find(audio_guid)->_guid == audio_guid &&
                    audio_handle.GetRevision() == revision + 1, "moved audio reload preserves GUID and handle");
            Path runtime_source;
            Require(PathUtils::TryPathFromUtf8(resources.GetHandle<AudioClip>(audio_guid).ResolveMutableSnapshot()->_runtime_path, runtime_source) &&
                    std::filesystem::is_regular_file(runtime_source), "moved audio source exists");
            const String removed_uri = resources.Database().Find(audio_guid)->_uri;
            Require(resources.Authoring().Delete(audio_guid), "authoring delete removes document and registration");
            resources.Tick(0.0f);
            std::filesystem::remove(moved_root / renamed_document.filename());
            std::filesystem::remove(runtime_source);
            Require(!resources.Database().Find(removed_uri) && !audio_handle.Resolve(), "delete removes URI and object");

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
            ScriptAssetDocument unicode_script_document;
            unicode_script_document._header._guid = script_guid.ToString();
            unicode_script_document._header._asset_type = ScriptAsset::StaticType()->FullName();
            unicode_script_document._header._asset_name = "脚本_日本_😀";
            unicode_script_document._file = "脚本_日本_😀.lua";
            JsonArchive script_archive;
            for (const auto &property : unicode_script_document.GetType()->GetProperties())
            {
                property.Serialize(&unicode_script_document, script_archive);
            }
            Require(script_archive.Save(asset_root / L"脚本_日本_😀.alasset") &&
                    resources.Authoring().RegisterDocument("project://脚本_日本_😀.alasset", ScriptAsset::StaticType())._success &&
                    resources.LoadSnapshot<ScriptAsset>(script_guid) != nullptr, "register Unicode script asset");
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
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    std::filesystem::current_path(initial_directory);
    return result;
}
