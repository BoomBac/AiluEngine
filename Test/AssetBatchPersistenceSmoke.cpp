#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "AssetSystemTestAccess.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/MaterialDocuments.h"
#include "Assets/MeshArtifact.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    struct Check { String _name; bool _passed; };
    struct Measurement
    {
        String _name;
        u32 _committed = 0u;
        bool _incomplete = false;
        String _code;
        std::map<std::string, u64, std::less<>> _counters;
        std::map<std::string, CpuDiagnosticCollector::Phase, std::less<>> _phases;
    };
    struct PerformanceTrial
    {
        String _mode;
        u32 _repetition = 0u;
        u64 _authoring_us = 0u;
        u64 _db_writes = 0u;
        u64 _db_entries = 0u;
        u64 _db_write_bytes = 0u;
        u64 _db_backup_bytes = 0u;
        u64 _document_bytes = 0u;
        u64 _mesh_bytes = 0u;
    };
    Vector<Check> s_checks;
    Vector<Measurement> s_measurements;
    Vector<PerformanceTrial> s_performance;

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
            throw std::runtime_error("Cannot read " + path.string());
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    void Write(const fs::path &path, StringView bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!output.good())
            throw std::runtime_error("Cannot write " + path.string());
    }

    std::map<fs::path, String> Snapshot(const fs::path &root)
    {
        std::map<fs::path, String> result;
        for (const auto &entry : fs::recursive_directory_iterator(root))
        {
            if (entry.is_regular_file())
                result.emplace(entry.path().lexically_relative(root), Read(entry.path()));
        }
        return result;
    }

    AssetSystemInitConfig Config(const fs::path &root)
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
        if (!fs::exists(config._engine_root / "assetdb.alasset"))
            Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
        return config;
    }

    void Open(const AssetSystemInitConfig &config)
    {
        AssetSystem::Init();
        Require(AssetSystem::Get().Initialize(config) == 0, "initialize real CPU-only AssetSystem");
    }

    void Close()
    {
        if (auto *system = AssetSystem::TryGet())
        {
            system->BeginShutdown();
            system->Drain();
            system->ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
    }

    Ref<Render::Mesh> MakeMesh(f32 width, const Guid &material = Guid::EmptyGuid())
    {
        auto mesh = MakeRef<Render::Mesh>("Batch CPU triangle");
        const std::array<Vector3f, 3> vertices{{{0, 0, 0}, {width, 0, 0}, {0, 1, 0}}};
        const std::array<Vector3f, 3> normals{Vector3f::kForward, Vector3f::kForward, Vector3f::kForward};
        const std::array<Vector2f, 3> uv{{{0, 0}, {1, 0}, {0, 1}}};
        const std::array<u32, 3> indices{0u, 1u, 2u};
        const std::array<AABB, 2> bounds{AABB{{0, 0, 0}, {width, 1, 0}}, AABB{{0, 0, 0}, {width, 1, 0}}};
        mesh->SetVertices(std::span<const Vector3f>(vertices));
        mesh->SetNormals(std::span<const Vector3f>(normals));
        mesh->SetUVs(std::span<const Vector2f>(uv));
        mesh->AddSubmesh(std::span<const u32>(indices));
        mesh->SetBounds(std::span<const AABB>(bounds));
        mesh->BuildDerivedData();
        if (!material.IsEmpty())
        {
            Render::Mesh::ImportedMaterialInfo info(0u, "Durable dependency");
            info._asset_guid = material;
            mesh->AddCacheMaterial(std::move(info));
        }
        return mesh;
    }

    AssetCreateRequest Request(const String &uri, f32 width = 1.0f, bool overwrite = false, const Guid &material = Guid::EmptyGuid())
    {
        AssetCreateRequest request;
        request._uri = uri;
        request._object = MakeMesh(width, material);
        request._overwrite = overwrite;
        return request;
    }

    u64 Count(const Measurement &sample, const char *name)
    {
        const auto found = sample._counters.find(name);
        return found == sample._counters.end() ? 0u : found->second;
    }

    u64 PhaseCount(const Measurement &sample, const char *name)
    {
        const auto found = sample._phases.find(name);
        return found == sample._phases.end() ? 0u : found->second._count;
    }

    struct ReadonlyIndexObservation
    {
        fs::path _database;
        fs::path _receipt;
        bool _observed = false;
        bool _valid = false;
        static void Checkpoint(void *context) noexcept
        {
            auto &observation = *static_cast<ReadonlyIndexObservation *>(context);
            const auto *collector = CpuDiagnosticCollector::Current();
            if (observation._observed || !collector || std::strcmp(collector->CurrentPhase(), "asset.batch.pre_index") != 0)
                return;
            observation._observed = true;
            try
            {
                const auto bytes = Read(fs::path(observation._database.wstring() + L".asset-batch-journal.json"));
                rapidjson::Document journal;
                journal.Parse(bytes.c_str(), bytes.size());
                if (journal.HasParseError() || !journal.IsObject() || !journal.HasMember("files") || !journal["files"].IsArray())
                    return;
                u32 matches = 0u;
                for (const auto &file : journal["files"].GetArray())
                {
                    if (!file.IsObject() || !file.HasMember("path") || !file["path"].IsString() ||
                        fs::u8path(file["path"].GetString()) != observation._database)
                        continue;
                    ++matches;
                    observation._valid = file.HasMember("read_only") && file["read_only"].IsBool() && file["read_only"].GetBool() &&
                        file.HasMember("item") && file["item"].IsUint() && file["item"].GetUint() == UINT32_MAX &&
                        file.HasMember("backup") && file["backup"].IsString() && file["backup"].GetStringLength() == 0u &&
                        file.HasMember("old") && file.HasMember("new") && file["old"].IsObject() && file["old"] == file["new"] &&
                        file["old"].HasMember("exists") && file["old"]["exists"].IsBool() && file["old"]["exists"].GetBool() &&
                        file["old"].HasMember("size") && file["old"]["size"].IsUint64() && file["old"]["size"].GetUint64() > 0u &&
                        file["old"].HasMember("sha256") && file["old"]["sha256"].IsString() && file["old"]["sha256"].GetStringLength() == 64u;
                }
                observation._valid = observation._valid && matches == 1u;
                Write(observation._receipt, bytes);
            }
            catch (...)
            {
                observation._valid = false;
            }
        }
    };

    AssetBatchSaveResult Batch(const String &name, std::span<const AssetCreateRequest> requests, AssetBatchSaveOptions options = {},
                               CpuDiagnosticCollector::Checkpoint checkpoint = nullptr, void *context = nullptr)
    {
        CpuDiagnosticCollector collector;
        collector.SetCheckpoint(checkpoint, context);
        const auto previous = CpuDiagnosticCollector::Activate(&collector);
        AssetBatchSaveResult result;
        try
        {
            result = AssetSystem::Get().Authoring().CreateAndSaveBatch(requests, options);
        }
        catch (...)
        {
            CpuDiagnosticCollector::Activate(previous);
            s_measurements.push_back({name, 0u, true, "exception", collector.Counters(), collector.Phases()});
            throw;
        }
        CpuDiagnosticCollector::Activate(previous);
        s_measurements.push_back({name, result._committed_count, result._incomplete, result._code, collector.Counters(), collector.Phases()});
        return result;
    }

    AssetOperationResult SingleSource(const String &name, const AssetCreateRequest &request)
    {
        CpuDiagnosticCollector collector;
        const auto previous = CpuDiagnosticCollector::Activate(&collector);
        AssetOperationResult result;
        try
        {
            result = AssetSystem::Get().Authoring().CreateAndSave(request);
        }
        catch (...)
        {
            CpuDiagnosticCollector::Activate(previous);
            throw;
        }
        CpuDiagnosticCollector::Activate(previous);
        s_measurements.push_back({name, result._success ? 1u : 0u, false, result._code, collector.Counters(), collector.Phases()});
        Require(PhaseCount(s_measurements.back(), "asset.single_source.save") == 1u &&
                    PhaseCount(s_measurements.back(), "asset.batch.save") == 0u,
                name + ": actual request overload follows ordinary single persistence, without a full-batch transaction");
        return result;
    }

    AssetBatchSaveResult Sequential(const String &name, std::span<const AssetCreateRequest> requests)
    {
        CpuDiagnosticCollector collector;
        const auto previous = CpuDiagnosticCollector::Activate(&collector);
        AssetBatchSaveResult result;
        try
        {
            result = AssetSystem::Get().Authoring().CreateAndSaveSequential(requests);
        }
        catch (...)
        {
            CpuDiagnosticCollector::Activate(previous);
            throw;
        }
        CpuDiagnosticCollector::Activate(previous);
        s_measurements.push_back({name, result._committed_count, result._incomplete, result._code, collector.Counters(), collector.Phases()});
        return result;
    }

    void Rejected(const String &name, std::span<const AssetCreateRequest> requests, const fs::path &project, AssetBatchSaveOptions options = {})
    {
        const auto before = Snapshot(project);
        const auto result = Batch(name, requests, options);
        Require(!result && result._committed_count == 0u && !result._incomplete && !result._code.empty() && Snapshot(project) == before,
                name + ": no publication, no disk changes, explicit recoverable failure");
    }

    bool DurableMesh(const AssetSystemInitConfig &config, const String &uri, const Guid &guid, f32 width, const Guid &material)
    {
        const auto record = AssetSystem::Get().Database().Find(uri);
        AssetDocumentHeader header;
        const auto path = config._project_asset_root / fs::path(uri.substr(String("project://").size()));
        if (!record || record->_guid != guid || record->_type != Render::Mesh::StaticType() ||
            !LoadAssetDocumentHeader(path.wstring(), header) || header._guid != guid.ToString() ||
            FindAssetType(header._asset_type) != Render::Mesh::StaticType())
            return false;
        const auto bytes = Read(fs::path(path.wstring() + L".almesh"));
        AssetArtifactKey key;
        key._artifact_version = kMeshArtifactVersion;
        MeshArtifact artifact;
        if (!DeserializeMeshArtifact(std::span<const u8>(reinterpret_cast<const u8 *>(bytes.data()), bytes.size()), key, artifact) ||
            artifact._positions.size() != 3u || std::abs(artifact._positions[1].x - width) > 1.0e-5f)
            return false;
        const auto dependencies = AssetSystem::Get().GetAssetDependencies(guid);
        if (material.IsEmpty())
            return header._dependencies.empty() && dependencies._dependencies.empty();
        return header._dependencies.size() == 1u && header._dependencies[0]._guid == material &&
               dependencies._dependencies.size() == 1u && dependencies._dependencies[0]._guid == material &&
               artifact._materials.size() == 1u && artifact._materials[0]._asset_guid == material;
    }

    void CheckIndependentAssets(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        const auto material = system.Authoring().CreateAndSave("project://Dependency.alasset", MakeRef<Render::Material>(nullptr, "CPU dependency"));
        Require(material._success, "publish and persist real CPU Material dependency before batching Mesh assets");
        const auto registry_before = system.GetAssetRegistry().OperationCounts();
        std::map<Guid, u32> events;
        Vector<String> current_uris;
        bool observer_durable = true;
        u32 groups = 0u;
        const auto listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> published)
        {
            ++groups;
            try
            {
                const auto db = Read(config._project_database_path);
                for (const auto &uri : current_uris)
                {
                    AssetDocumentHeader header;
                    const auto path = system.Storage().ResolvePath(uri);
                    observer_durable = observer_durable && LoadAssetDocumentHeader(path.wstring(), header) &&
                        fs::is_regular_file(fs::path(path.wstring() + L".almesh")) && db.find(header._guid) != String::npos;
                }
                for (const auto &event : published)
                {
                    ++events[event._guid];
                    observer_durable = observer_durable && event._new_revision == 1u && system.GetHandle<Render::Mesh>(event._guid).Resolve() != nullptr;
                }
            }
            catch (...)
            {
                observer_durable = false;
            }
        });
        std::map<String, Guid> identities;
        u64 writes = 0u, entries = 0u, write_bytes = 0u, backup_bytes = 0u;
        for (u32 group = 0u; group < 4u; ++group)
        {
            Vector<AssetCreateRequest> requests;
            current_uris.clear();
            for (u32 index = group * 32u; index < (group + 1u) * 32u; ++index)
            {
                const auto uri = "project://Meshes/M" + std::to_string(index) + ".alasset";
                requests.push_back(Request(uri, static_cast<f32>(index + 1u), false, material._guid));
                current_uris.push_back(uri);
            }
            const auto result = Batch("independent32_" + std::to_string(group), requests);
            Require(static_cast<bool>(result) && result._committed_count == 32u && result._items.size() == 32u && !result._incomplete,
                    "32-item batch commits exactly its 32 actual candidates");
            for (u32 index = 0u; index < 32u; ++index)
            {
                const auto &item = result._items[index];
                const f32 width = static_cast<f32>(group * 32u + index + 1u);
                Require(item._success && !item._guid.IsEmpty() && events[item._guid] == 1u &&
                            DurableMesh(config, requests[index]._uri, item._guid, width, material._guid) &&
                            !system.Authoring().EditState(item._guid).IsDirty(),
                        "each real Mesh has matching GUID/type/URI/document/native geometry/dependency/edit/event");
                identities.emplace(requests[index]._uri, item._guid);
            }
            const auto &sample = s_measurements.back();
            writes += PhaseCount(sample, "asset.database.write");
            entries += Count(sample, "asset.db_entries_serialized");
            write_bytes += Count(sample, "asset.db_write_bytes");
            backup_bytes += Count(sample, "asset.db_backup_bytes");
        }
        system.RemovePublishedGroupListener(listener);
        const auto registry_after = system.GetAssetRegistry().OperationCounts();
        std::set<Guid> unique;
        for (const auto &[uri, guid] : identities)
            unique.insert(guid);
        Require(writes == 4u && groups == 4u && unique.size() == 128u && observer_durable && write_bytes > 0u && backup_bytes > 0u &&
                    entries == 33u + 65u + 97u + 129u && registry_after._slot_updates - registry_before._slot_updates == 128u &&
                    registry_after._object_index_updates - registry_before._object_index_updates == 128u,
                "128 independent assets use four index commits, four deferred observer groups and 128 incremental Registry slot/object updates");
        const auto material_document_bytes = Read(config._project_asset_root / "Dependency.alasset");
        const auto database_bytes = Read(config._project_database_path);
        const auto database_time = fs::last_write_time(config._project_database_path);
        Close();
        Open(config);
        auto &reopened = AssetSystem::Get();
        JsonArchive material_archive;
        Require(material_archive.LoadFromString(Read(config._project_asset_root / "Dependency.alasset")),
                "fresh owner independently parses actual durable Material document");
        MaterialAssetDocument persisted_material;
        material_archive >> persisted_material;
        const auto material_record = reopened.Database().Find(material._guid);
        const auto material_handle = reopened.GetHandle<Render::Material>(material._guid);
        Require(material_record && material_record->_guid == material._guid && material_record->_uri == "project://Dependency.alasset" &&
                    material_record->_type == Render::Material::StaticType() && material_handle.IsValid() && !material_handle.Resolve() &&
                    persisted_material._header._format_version == kSerializedAssetDocumentVersion &&
                    persisted_material._header._guid == material._guid.ToString() &&
                    FindAssetType(persisted_material._header._asset_type) == Render::Material::StaticType() &&
                    persisted_material._header._dependencies.empty() && persisted_material._shader_guid.empty() &&
                    persisted_material._texture_properties.empty() && reopened.GetAssetDependencies(material._guid)._dependencies.empty() &&
                    Read(config._project_asset_root / "Dependency.alasset") == material_document_bytes,
                "fresh owner retains exact Material document/header/catalog/metadata handle; CPU graphics payload loading is unavailable by policy");
        for (const auto &[uri, guid] : identities)
        {
            const auto index = static_cast<u32>(std::stoul(uri.substr(String("project://Meshes/M").size())));
            Require(AssetSystem::Get().GetHandle<Render::Mesh>(guid).IsValid() &&
                        DurableMesh(config, uri, guid, static_cast<f32>(index + 1u), material._guid),
                    "fresh owner reconstructs durable Mesh identity/dependency and independent native-artifact geometry");
        }
        Require(Read(config._project_database_path) == database_bytes && fs::last_write_time(config._project_database_path) == database_time,
                "reopen oracle never recreates/saves dependency payloads or alters durable index bytes/time");
        Close();
    }

    void CheckPreflight(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        Require(system.Authoring().SaveDatabase(EAssetDomain::kProject), "initialize preflight project DB");
        Vector<AssetCreateRequest> requests{Request("project://Duplicate.alasset"), Request("project://Duplicate.alasset")};
        Rejected("duplicate URI", requests, config._project_root);
        requests = {Request("project://../Escape.alasset")};
        Rejected("escaping URI", requests, config._project_root);
        const auto material = system.Authoring().CreateAndSave("project://Material.alasset", MakeRef<Render::Material>(nullptr, "Conflict"));
        Require(material._success, "create actual occupied type identity");
        requests = {Request("project://Material.alasset", 1.0f, true)};
        Rejected("occupied URI type conflict", requests, config._project_root);
        const auto existing = system.Authoring().CreateAndSave("project://Existing.alasset", MakeMesh(1.0f));
        Require(existing._success, "publish actual baseline snapshot for stale-revision check");
        requests = {Request("project://Existing.alasset", 2.0f, true)};
        requests[0]._expected_snapshot_revision = system.GetHandle<Render::Mesh>(existing._guid).GetRevision() + 1u;
        Rejected("stale expected snapshot", requests, config._project_root);
        requests.clear();
        for (u32 index = 0u; index < 33u; ++index)
            requests.push_back(Request("project://Cap" + std::to_string(index) + ".alasset"));
        Rejected("item cap", requests, config._project_root);
        AssetBatchSaveOptions options;
        options._max_prepared_bytes = 1u;
        requests.resize(1u);
        Rejected("prepared byte cap", requests, config._project_root, options);
        options._allow_oversize_single = true;
        const auto oversize = Batch("explicit oversize single transaction", requests, options);
        Require(static_cast<bool>(oversize) && oversize._committed_count == 1u &&
                    DurableMesh(config, requests[0]._uri, oversize._items[0]._guid, 1.0f, {}),
                "explicit oversize-single option persists one complete asset without silently exceeding ordinary batch limits");
        const auto not_durable = system.Authoring().Create("project://PendingMaterial.alasset", MakeRef<Render::Material>(nullptr, "Pending"));
        Require(not_durable._success, "create published but document-less dependency");
        requests = {Request("project://Dependent.alasset", 1.0f, false, not_durable._guid)};
        Rejected("dependency not durable", requests, config._project_root);
        Close();
    }

    void CheckTrustedUpdates(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        const auto material = system.Authoring().CreateAndSave("project://Dependency.alasset", MakeRef<Render::Material>(nullptr, "CPU dependency"));
        Require(material._success, "trusted update starts from a durable/published real Material dependency");
        Vector<AssetCreateRequest> requests;
        for (u32 index = 0u; index < 32u; ++index)
            requests.push_back(Request("project://M" + std::to_string(index) + ".alasset", 1.0f, false, material._guid));
        const auto initial = Batch("trusted32 initial persistence", requests);
        Require(static_cast<bool>(initial) && initial._items.size() == 32u, "persist complete initial 32-Mesh batch before measuring durable updates");
        Vector<Ref<const Render::Mesh>> retained;
        for (u32 index = 0u; index < 32u; ++index)
        {
            retained.push_back(system.GetHandle<Render::Mesh>(initial._items[index]._guid).Resolve());
            requests[index] = Request(requests[index]._uri, static_cast<f32>(index + 2u), true, material._guid);
        }
        const auto old_database = Read(config._project_database_path);
        const auto old_database_time = fs::last_write_time(config._project_database_path);
        const auto dependency_document = Read(config._project_asset_root / "Dependency.alasset");
        const auto dependency_time = fs::last_write_time(config._project_asset_root / "Dependency.alasset");
        const auto dependency_revision = system.GetHandle<Render::Material>(material._guid).GetRevision();
        const auto old_native = Read(config._project_asset_root / "M0.alasset.almesh");
        u32 events = 0u, groups = 0u;
        bool observer_valid = true;
        const auto listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> published)
        {
            ++groups;
            events += static_cast<u32>(published.size());
            for (const auto &event : published)
                observer_valid = observer_valid && event._new_revision == 2u && system.GetHandle<Render::Mesh>(event._guid).Resolve() != nullptr;
        });
        const auto updated = Batch("trusted32 geometry update", requests);
        system.RemovePublishedGroupListener(listener);
        const auto &sample = s_measurements.back();
        Require(static_cast<bool>(updated) && updated._committed_count == 32u && updated._items.size() == 32u &&
                    Count(sample, "asset.db_backup_bytes") == 0u && Count(sample, "asset.db_write_bytes") == 0u &&
                    Count(sample, "asset.db_entries_serialized") == 0u && PhaseCount(sample, "asset.database.serialize") == 0u &&
                    PhaseCount(sample, "asset.database.write") == 0u && PhaseCount(sample, "asset.write_document") == 32u &&
                    PhaseCount(sample, "asset.write_mesh_sidecar") == 32u && Read(config._project_database_path) == old_database &&
                    fs::last_write_time(config._project_database_path) == old_database_time &&
                    Read(config._project_asset_root / "M0.alasset.almesh") != old_native && groups == 1u && events == 32u && observer_valid,
                "trusted 32-owner batch updates all documents/native sidecars and emits real revisions with zero DB backup/serialization/write");
        for (u32 index = 0u; index < 32u; ++index)
        {
            Require(updated._items[index]._guid == initial._items[index]._guid && retained[index] && retained[index]->GetVertices()[1].x == 1.0f &&
                        system.GetHandle<Render::Mesh>(initial._items[index]._guid).GetRevision() == 2u &&
                        !system.Authoring().EditState(initial._items[index]._guid).IsDirty() &&
                        DurableMesh(config, requests[index]._uri, initial._items[index]._guid, static_cast<f32>(index + 2u), material._guid),
                    "trusted update preserves owner GUID and old immutable snapshot while publishing/saving exact changed geometry and dependency");
        }
        Require(Read(config._project_asset_root / "Dependency.alasset") == dependency_document &&
                    fs::last_write_time(config._project_asset_root / "Dependency.alasset") == dependency_time &&
                    system.GetHandle<Render::Material>(material._guid).GetRevision() == dependency_revision,
                "Mesh-only update preserves shared durable dependency bytes/time/revision");
        for (u32 index = 0u; index < 32u; ++index)
            requests[index] = Request(requests[index]._uri, static_cast<f32>(index + 34u), true, material._guid);
        events = 0u;
        groups = 0u;
        observer_valid = true;
        const auto repeated_listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> published)
        {
            ++groups;
            events += static_cast<u32>(published.size());
            for (const auto &event : published)
                observer_valid = observer_valid && event._new_revision == 3u;
        });
        ReadonlyIndexObservation readonly_index;
        readonly_index._database = config._project_database_path;
        readonly_index._receipt = root / "readonly-index-journal-observed.json";
        const auto repeated = Batch("trusted32 second geometry update", requests, {}, ReadonlyIndexObservation::Checkpoint, &readonly_index);
        system.RemovePublishedGroupListener(repeated_listener);
        const auto &repeated_sample = s_measurements.back();
        Require(static_cast<bool>(repeated) && repeated._committed_count == 32u && repeated._items.size() == 32u &&
                    Count(repeated_sample, "asset.db_backup_bytes") == 0u && Count(repeated_sample, "asset.db_write_bytes") == 0u &&
                    Count(repeated_sample, "asset.db_entries_serialized") == 0u && PhaseCount(repeated_sample, "asset.database.serialize") == 0u &&
                    PhaseCount(repeated_sample, "asset.database.write") == 0u && PhaseCount(repeated_sample, "asset.write_document") == 32u &&
                    PhaseCount(repeated_sample, "asset.write_mesh_sidecar") == 32u && Read(config._project_database_path) == old_database &&
                    fs::last_write_time(config._project_database_path) == old_database_time && groups == 1u && events == 32u && observer_valid &&
                    readonly_index._observed && readonly_index._valid,
                "second trusted batch retains refreshed proof: zero DB work, full document/native writes and revision-three notifications");
        for (u32 index = 0u; index < 32u; ++index)
        {
            const auto handle = system.GetHandle<Render::Mesh>(initial._items[index]._guid);
            Require(handle.GetRevision() == 3u && handle.Resolve() && handle.Resolve()->GetVertices()[1].x == static_cast<f32>(index + 34u),
                    "second trusted update publishes the third exact snapshot rather than suppressing changed geometry");
        }
        Close();
        Open(config);
        for (u32 index = 0u; index < 32u; ++index)
            Require(DurableMesh(config, requests[index]._uri, initial._items[index]._guid, static_cast<f32>(index + 34u), material._guid),
                    "new owner reopens exact geometry of index-unchanged 32-owner update");
        Close();
    }

    class LockedFile final
    {
    public:
        explicit LockedFile(const fs::path &path)
        {
            _handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (_handle == INVALID_HANDLE_VALUE)
                throw std::runtime_error("Cannot lock " + path.string());
        }
        ~LockedFile() { CloseHandle(_handle); }
        LockedFile(const LockedFile &) = delete;
        LockedFile &operator=(const LockedFile &) = delete;
    private:
        HANDLE _handle = INVALID_HANDLE_VALUE;
    };

    void CheckFileFailures(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &editor = AssetSystem::Get().Authoring();
        const auto existing = editor.CreateAndSave("project://Existing.alasset", MakeMesh(1.0f));
        Require(existing._success, "persist baseline for real OS write failures");
        Vector<AssetCreateRequest> requests{Request("project://First.alasset"), Request("project://Existing.alasset", 2.0f, true)};
        {
            LockedFile locked(config._project_asset_root / "Existing.alasset");
            Rejected("document replacement denied", requests, config._project_root);
        }
        {
            LockedFile locked(config._project_database_path);
            Rejected("index replacement denied", requests, config._project_root);
        }
        const auto retry = Batch("retry OS failures", requests);
        Require(static_cast<bool>(retry) && retry._committed_count == 2u && !retry._incomplete,
                "same real candidates retry successfully after access is restored");
        Close();
    }

    struct StampMutation
    {
        fs::path _target;
        String _expected;
        String _changed;
        std::map<std::string, u64, std::less<>> _before_counters;
        bool _attempted = false;
        bool _written = false;
        bool _same_identity_size = false;
        bool _mtime_changed = false;

        static void Checkpoint(void *context) noexcept
        {
            auto &mutation = *static_cast<StampMutation *>(context);
            const auto *collector = CpuDiagnosticCollector::Current();
            if (mutation._attempted || !collector || std::strcmp(collector->CurrentPhase(), "asset.batch.post_index") != 0)
                return;
            mutation._attempted = true;
            try
            {
                mutation._before_counters = collector->Counters();
                mutation._expected = Read(mutation._target);
                mutation._changed = mutation._expected;
                if (mutation._changed.empty() || mutation._changed.size() > MAXDWORD)
                    return;
                mutation._changed[mutation._changed.size() / 2u] ^= 1;
                const HANDLE writer = CreateFileW(mutation._target.c_str(), GENERIC_READ | GENERIC_WRITE | FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (writer == INVALID_HANDLE_VALUE)
                    return;
                BY_HANDLE_FILE_INFORMATION before{};
                DWORD written = 0u;
                bool good = GetFileInformationByHandle(writer, &before) != FALSE;
                if (good)
                    good = WriteFile(writer, mutation._changed.data(), static_cast<DWORD>(mutation._changed.size()), &written, nullptr) != FALSE &&
                        written == mutation._changed.size() && FlushFileBuffers(writer) != FALSE;
                const u64 old_time = (static_cast<u64>(before.ftLastWriteTime.dwHighDateTime) << 32u) | before.ftLastWriteTime.dwLowDateTime;
                const u64 later = old_time + 10000000u; // Explicitly advance one second; never depend on filesystem timestamp granularity.
                const FILETIME later_time{static_cast<DWORD>(later), static_cast<DWORD>(later >> 32u)};
                if (good)
                    good = SetFileTime(writer, nullptr, nullptr, &later_time) != FALSE;
                CloseHandle(writer);
                const HANDLE reader = CreateFileW(mutation._target.c_str(), FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (reader == INVALID_HANDLE_VALUE)
                    return;
                BY_HANDLE_FILE_INFORMATION after{};
                good = good && GetFileInformationByHandle(reader, &after) != FALSE;
                CloseHandle(reader);
                mutation._same_identity_size = good && before.dwVolumeSerialNumber == after.dwVolumeSerialNumber &&
                    before.nFileIndexHigh == after.nFileIndexHigh && before.nFileIndexLow == after.nFileIndexLow &&
                    before.nFileSizeHigh == after.nFileSizeHigh && before.nFileSizeLow == after.nFileSizeLow;
                mutation._mtime_changed = good && CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime) != 0;
                mutation._written = good && Read(mutation._target) == mutation._changed;
            }
            catch (...)
            {
                mutation._written = false;
            }
        }
    };

    void CheckWithinBatchStampMutation(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        const auto existing = system.Authoring().CreateAndSave("project://Existing.alasset", MakeMesh(1.0f));
        Require(existing._success, "persist actual baseline for within-batch file-stamp invalidation");
        const auto old_assets = Snapshot(config._project_asset_root);
        const auto old_database = Read(config._project_database_path);
        const auto old_handle = system.GetHandle<Render::Mesh>(existing._guid);
        const auto old_snapshot = old_handle.Resolve();
        const auto old_revision = old_handle.GetRevision();
        u32 events = 0u;
        const auto listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> published)
        {
            events += static_cast<u32>(published.size());
        });
        StampMutation mutation;
        mutation._target = config._project_asset_root / "Existing.alasset.almesh";
        const Vector<AssetCreateRequest> requests{Request("project://Existing.alasset", 2.0f, true), Request("project://New.alasset", 3.0f)};
        const auto result = Batch("within-batch same-size external stamp mutation", requests, {}, StampMutation::Checkpoint, &mutation);
        const auto sample = s_measurements.back();
        Measurement boundary{"post-index actual cache counters before mutation", 0u, false, {}, mutation._before_counters, {}};
        const bool reuse_observed = Count(boundary, "asset.batch.hash_cache_hits") > 0u;
        boundary._code = reuse_observed ? "cache_reuse_observed" : Count(sample, "asset.batch.hash_cache_volume_unavailable") > 0u
            ? "volume_cache_unavailable_full_hash_required" : "cache_reuse_not_observed_full_hash_required";
        s_measurements.push_back(boundary);
        const auto journal = fs::path(config._project_database_path.wstring() + L".asset-batch-journal.json");
        Require(mutation._attempted && mutation._written && mutation._same_identity_size && mutation._mtime_changed &&
                    mutation._changed != mutation._expected && !result && result._committed_count == 0u && result._incomplete &&
                    fs::is_regular_file(journal) && Read(mutation._target) == mutation._changed &&
                    old_handle.Resolve() == old_snapshot && old_handle.GetRevision() == old_revision && events == 0u &&
                    !system.Database().Find("project://New.alasset"),
                "same-path/fileID/size changed bytes with advanced mtime block all publication and preserve unknown external bytes/journal");
        Require(Count(sample, "asset.batch.hash_cache_misses") > Count(boundary, "asset.batch.hash_cache_misses") &&
                    Count(sample, "asset.batch.hash_file_bytes") >= Count(boundary, "asset.batch.hash_file_bytes") + mutation._changed.size(),
                reuse_observed ? "observed within-batch cache hits fall back to an actual full hash after the owned target stamp changes"
                               : "cache unavailable/not observed is explicit; full-hash fallback still detects the actual within-batch byte mutation");
        String error;
        Require(!system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) &&
                    error.find("Existing.alasset.almesh") != String::npos && Read(mutation._target) == mutation._changed && events == 0u,
                "fresh recovery cache also rejects this unknown target by name without overwriting external bytes or notifying observers");
        Write(mutation._target, mutation._expected);
        Require(system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) &&
                    Snapshot(config._project_asset_root) == old_assets && Read(config._project_database_path) == old_database &&
                    !fs::exists(journal) && old_handle.Resolve() == old_snapshot && old_handle.GetRevision() == old_revision && events == 0u,
                "restoring expected-new bytes permits explicit recovery to restore complete old index/documents/native sources without publication");
        Require(system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) &&
                    Snapshot(config._project_asset_root) == old_assets && Read(config._project_database_path) == old_database && events == 0u,
                "stamp-mutation recovery is idempotent and never replays publication notifications");
        system.RemovePublishedGroupListener(listener);
        Close();
    }

    struct PublicationFault
    {
        AssetHandle<Render::Mesh> _target;
        Ref<Render::Mesh> _replacement;
        fs::path _rollback_path;
        HANDLE _rollback_lock = INVALID_HANDLE_VALUE;
        u32 _seen = 0u;
        bool _injected = false;
        bool _lock_rollback = false;
        bool _callback_failed = false;

        ~PublicationFault()
        {
            Unlock();
        }
        void Unlock()
        {
            if (_rollback_lock != INVALID_HANDLE_VALUE)
            {
                CloseHandle(_rollback_lock);
                _rollback_lock = INVALID_HANDLE_VALUE;
            }
        }
        static void Checkpoint(void *context) noexcept
        {
            auto &fault = *static_cast<PublicationFault *>(context);
            const auto *collector = CpuDiagnosticCollector::Current();
            if (!collector || std::strcmp(collector->CurrentPhase(), "asset.commit_candidate") != 0 || ++fault._seen != 3u)
                return;
            try
            {
                if (fault._lock_rollback)
                {
                    fault._rollback_lock = CreateFileW(fault._rollback_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (fault._rollback_lock == INVALID_HANDLE_VALUE)
                    {
                        fault._callback_failed = true;
                        return;
                    }
                }
                AssetPublishedEvent external_event;
                fault._injected = AssetSystemTestAccess::Registry(AssetSystem::Get()).Publish(
                    fault._target, fault._replacement, {}, EAssetUpdateReason::kManualReimport, 0u, &external_event);
            }
            catch (...)
            {
                fault._callback_failed = true;
            }
        }
    };

    void CheckPublicationPrefix(const fs::path &root, bool force_incomplete)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        const auto old = system.Authoring().CreateAndSave("project://Fault.alasset", MakeMesh(1.0f));
        Require(old._success, "persist third-owner baseline before controlled stale publication");
        const auto old_document = Read(config._project_asset_root / "Fault.alasset");
        const auto old_sidecar = Read(config._project_asset_root / "Fault.alasset.almesh");
        Vector<AssetCreateRequest> requests{Request("project://PrefixA.alasset", 2.0f), Request("project://PrefixB.alasset", 3.0f),
                                            Request("project://Fault.alasset", 4.0f, true), Request("project://Tail.alasset", 5.0f)};
        PublicationFault fault;
        fault._target = system.GetHandle<Render::Mesh>(old._guid);
        fault._replacement = MakeMesh(9.0f);
        fault._rollback_path = config._project_asset_root / "Fault.alasset.almesh";
        fault._lock_rollback = force_incomplete;
        u32 notified = 0u;
        const auto listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> events)
        {
            notified += static_cast<u32>(events.size());
        });
        const auto result = Batch(force_incomplete ? "publication rollback denied" : "publication stale third owner", requests, {},
                                  PublicationFault::Checkpoint, &fault);
        system.RemovePublishedGroupListener(listener);
        const auto &sample = s_measurements.back();
        Require(fault._injected && !fault._callback_failed && !result && result._committed_count == 2u && result._items.size() == 4u &&
                    result._items[0]._success && result._items[1]._success && !result._items[2]._success && !result._items[3]._success &&
                    PhaseCount(sample, "asset.commit_candidate") == 3u && PhaseCount(sample, "asset.write_document") >= 4u &&
                    Count(sample, "asset.db_write_bytes") > 0u,
                "real file/index writes and two successful owner commits precede third-owner stale revision rejection");
        Require(system.GetHandle<Render::Mesh>(result._items[0]._guid).Resolve() &&
                    system.GetHandle<Render::Mesh>(result._items[0]._guid).Resolve()->GetVertices()[1].x == 2.0f &&
                    system.GetHandle<Render::Mesh>(result._items[1]._guid).Resolve() &&
                    system.GetHandle<Render::Mesh>(result._items[1]._guid).Resolve()->GetVertices()[1].x == 3.0f &&
                    fault._target.Resolve() == fault._replacement,
                "successful Registry prefix remains live and externally advanced third-owner snapshot is never fictionally rolled back");
        const auto journal = fs::path(config._project_database_path.wstring() + L".asset-batch-journal.json");
        String error;
        if (force_incomplete)
        {
            Require(result._incomplete && fs::is_regular_file(journal) && !system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error),
                    "denied suffix restoration reports incomplete and preserves a detectable, non-successful recovery journal");
            const auto blocked = Batch("incomplete blocks following batch", std::span<const AssetCreateRequest>(requests.data() + 3u, 1u));
            Require(!blocked && blocked._committed_count == 0u && blocked._incomplete,
                    "incomplete owner refuses a later batch without reporting it committed");
            fault.Unlock();
            Require(system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error), "explicit recovery completes preserved prefix after lock release");
        }
        else
        {
            Require(!result._incomplete && notified == 2u, "partial result emits the actual successful prefix exactly once after suffix repair");
        }
        const auto database = Read(config._project_database_path);
        Require(DurableMesh(config, requests[0]._uri, result._items[0]._guid, 2.0f, {}) &&
                    DurableMesh(config, requests[1]._uri, result._items[1]._guid, 3.0f, {}) &&
                    Read(config._project_asset_root / "Fault.alasset") == old_document &&
                    Read(config._project_asset_root / "Fault.alasset.almesh") == old_sidecar &&
                    !fs::exists(config._project_asset_root / "Tail.alasset") && !fs::exists(config._project_asset_root / "Tail.alasset.almesh") &&
                    database.find(result._items[0]._guid.ToString()) != String::npos &&
                    database.find(result._items[1]._guid.ToString()) != String::npos && database.find("Tail.alasset") == String::npos && !fs::exists(journal),
                "repaired index retains complete successful prefix, restores old third-owner bytes, removes new suffix and cleans journal");
        const auto after_recovery = Snapshot(config._project_root);
        Require(system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) && Snapshot(config._project_root) == after_recovery,
                "recovery is repeatable and a completed journal never changes durable bytes again");
        Close();
        Open(config);
        Require(DurableMesh(config, requests[0]._uri, result._items[0]._guid, 2.0f, {}) &&
                    DurableMesh(config, requests[1]._uri, result._items[1]._guid, 3.0f, {}) &&
                    DurableMesh(config, "project://Fault.alasset", old._guid, 1.0f, {}),
                "fresh owner reopens exact durable prefix and original suffix geometry after publication failure");
        Close();
    }

    void CheckSourceCopies(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &editor = AssetSystem::Get().Authoring();
        Require(editor.SaveDatabase(EAssetDomain::kProject), "initialize source-copy project DB");
        const auto external = root / "external/triangle.obj";
        const String source_bytes = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
        Write(external, source_bytes);
        auto request = Request("project://Copied.alasset");
        request._source_reference = "project://Sources/triangle.obj";
        request._external_source_path = external;
        Vector<AssetCreateRequest> requests{request};
        const auto copied_sources = [&]
        {
            std::map<fs::path, String> copies;
            for (const auto &[path, bytes] : Snapshot(config._project_asset_root))
            {
                if (path.extension() == ".obj")
                    copies.emplace(path, bytes);
            }
            return copies;
        };
        {
            LockedFile locked(config._project_database_path);
            Rejected("source copy rolled back with failed index", requests, config._project_root);
        }
        Require(copied_sources().empty() && Read(external) == source_bytes,
                "failed batch removes newly owned source copy and preserves external original");
        const auto result = Batch("source copy committed", requests);
        const auto first_copies = copied_sources();
        Require(static_cast<bool>(result) && result._committed_count == 1u && first_copies.size() == 1u &&
                    first_copies.begin()->second == source_bytes && Read(external) == source_bytes,
                "successful batch durably copies source bytes within its owned transaction");
        const auto first_target = config._project_asset_root / first_copies.begin()->first;
        const auto first_time = fs::last_write_time(first_target);
        const String changed_bytes = "v 0 0 0\nv 2 0 0\nv 0 1 0\nf 1 2 3\n"; // Same size; distinct content must still receive a distinct immutable identity.
        Write(external, changed_bytes);
        auto versioned = Request("project://Versioned.alasset", 2.0f);
        versioned._source_reference = request._source_reference;
        versioned._external_source_path = external;
        requests = {versioned};
        const auto next = Batch("same seed with changed source bytes", requests);
        const auto second_copies = copied_sources();
        Require(static_cast<bool>(next) && second_copies.size() == 2u && second_copies.contains(first_copies.begin()->first) &&
                    Read(first_target) == source_bytes && fs::last_write_time(first_target) == first_time,
                "same source seed with new bytes creates an independent immutable path and preserves old bytes/time");
        u32 changed_matches = 0u;
        for (const auto &[path, bytes] : second_copies)
            changed_matches += bytes == changed_bytes ? 1u : 0u;
        Require(changed_matches == 1u && Read(external) == changed_bytes, "new content path contains exact changed source bytes");
        versioned._uri = "project://ReusedVersion.alasset";
        requests = {versioned};
        const auto reused = Batch("same source bytes reuse immutable path", requests);
        Require(static_cast<bool>(reused) && copied_sources() == second_copies && Read(first_target) == source_bytes &&
                    fs::last_write_time(first_target) == first_time && Read(external) == changed_bytes,
                "identical source bytes reuse the existing immutable copy without creating a third source path or overwriting either version");
        Close();
    }

    void CheckSingleSourceCopies(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        Require(system.Authoring().SaveDatabase(EAssetDomain::kProject), "initialize source-safe single API project index");
        const auto external = root / "external/triangle.obj";
        const String first_bytes = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
        const String second_bytes = "v 0 0 0\nv 2 0 0\nv 0 1 0\nf 1 2 3\n";
        const String orphan_bytes = "v 0 0 0\nv 3 0 0\nv 0 1 0\nf 1 2 3\n";
        const auto copies = [&]
        {
            std::map<fs::path, String> result;
            for (const auto &[path, bytes] : Snapshot(config._project_asset_root))
            {
                if (path.extension() == ".obj")
                    result.emplace(path, bytes);
            }
            return result;
        };
        Write(external, first_bytes);
        auto request = Request("project://Single.alasset");
        request._source_reference = "project://Sources/triangle.obj";
        request._external_source_path = external;
        const auto first = SingleSource("single source first copy", request);
        Require(first._success && copies().size() == 1u && copies().begin()->second == first_bytes &&
                    Count(s_measurements.back(), "asset.single_source.copy_files") == 1u,
                "single source creates one complete immutable source from exact external bytes before successful asset publication");
        const auto first_copies = copies();
        const auto first_reference = system.Database().Find(first._guid)->_source_reference;
        const auto first_target = system.Storage().ResolvePath(first_reference);
        const auto first_time = fs::last_write_time(first_target);
        const auto first_snapshot = system.GetHandle<Render::Mesh>(first._guid).Resolve();
        const auto first_revision = system.GetHandle<Render::Mesh>(first._guid).GetRevision();
        Require(first_target == config._project_asset_root / first_copies.begin()->first && Read(first_target) == first_bytes,
                "single source-backed Mesh catalog reference resolves to the unique exact owned immutable OBJ source");
        const auto before_repeat = Snapshot(config._project_root);
        Require(!SingleSource("single default overwrite rejection", request)._success && Snapshot(config._project_root) == before_repeat,
                "request overload keeps overwrite=false default and never overwrites an existing owner implicitly");
        request._uri = "project://SingleReuse.alasset";
        const auto reused = SingleSource("single source immutable reuse", request);
        Require(reused._success && copies() == first_copies && Count(s_measurements.back(), "asset.single_source.copy_files") == 0u &&
                    fs::last_write_time(first_target) == first_time && system.Database().Find(reused._guid)->_source_reference == first_reference &&
                    Read(system.Storage().ResolvePath(system.Database().Find(reused._guid)->_source_reference)) == first_bytes,
                "same bytes/seed reuse exact durable source identity without replacing or copying shared source");
        Write(external, second_bytes); // Same byte count: identity must include complete content, not only source path or size.
        request._uri = "project://SingleVersion.alasset";
        request._object = MakeMesh(2.0f);
        const auto versioned = SingleSource("single source new content identity", request);
        const auto version_copies = copies();
        const bool second_copy_present = std::any_of(version_copies.begin(), version_copies.end(), [&](const auto &entry)
            { return entry.first != first_copies.begin()->first && entry.second == second_bytes; });
        Require(versioned._success && version_copies.size() == 2u && second_copy_present &&
                    Read(first_target) == first_bytes && fs::last_write_time(first_target) == first_time &&
                    system.Database().Find(versioned._guid)->_source_reference != first_reference &&
                    system.Storage().ResolvePath(system.Database().Find(versioned._guid)->_source_reference) != first_target &&
                    Read(system.Storage().ResolvePath(system.Database().Find(versioned._guid)->_source_reference)) == second_bytes,
                "same-size changed bytes obtain a new immutable identity while existing owners retain original exact source bytes/time");
        const auto before_failure_copies = copies();
        const auto before_failure_db = Read(config._project_database_path);
        Write(external, orphan_bytes);
        request._uri = "project://SingleFailed.alasset";
        request._object = MakeMesh(3.0f);
        {
            LockedFile locked(config._project_database_path);
            const auto failed = SingleSource("single source later index failure", request);
            Require(!failed._success && !system.Database().Find(request._uri) &&
                        !fs::exists(config._project_asset_root / "SingleFailed.alasset") && Read(config._project_database_path) == before_failure_db &&
                        Count(s_measurements.back(), "asset.single_source.copy_files") == 1u && copies().size() == before_failure_copies.size() + 1u,
                    "ordinary single index failure reports no asset success and may retain only its complete unreferenced immutable source");
        }
        const auto orphan_copies = copies();
        u32 orphan_matches = 0u;
        for (const auto &[path, bytes] : orphan_copies)
        {
            orphan_matches += bytes == orphan_bytes ? 1u : 0u;
            if (const auto old = before_failure_copies.find(path); old != before_failure_copies.end())
                Require(old->second == bytes, "failed single save never changes an older shared immutable source");
        }
        const auto journal = fs::path(config._project_database_path.wstring() + L".asset-batch-journal.json");
        Require(orphan_matches == 1u && !fs::exists(journal) && Read(external) == orphan_bytes,
                "retained single-save source is exact unreferenced content, not a claimed batch journal or modified external source");
        const auto retry = SingleSource("single source orphan reuse after retry", request);
        Require(retry._success && copies() == orphan_copies && Count(s_measurements.back(), "asset.single_source.copy_files") == 0u,
                "retry safely verifies/reuses the retained immutable source without a second copy");
        Write(external, "v 0 0 0\nv 4 0 0\nv 0 1 0\nf 1 2 3\n");
        request._uri = "project://Single.alasset";
        request._object = MakeMesh(4.0f);
        request._overwrite = true;
        request._expected_snapshot_revision = first_revision + 1u;
        const auto before_stale = Snapshot(config._project_root);
        const auto stale = SingleSource("single source stale revision before copy", request);
        Require(!stale._success && stale._code == "asset_stale_revision" && Snapshot(config._project_root) == before_stale &&
                    PhaseCount(s_measurements.back(), "asset.prepare_immutable_source") == 0u &&
                    PhaseCount(s_measurements.back(), "asset.copy_external_source") == 0u &&
                    system.GetHandle<Render::Mesh>(first._guid).Resolve() == first_snapshot &&
                    system.GetHandle<Render::Mesh>(first._guid).GetRevision() == first_revision && Read(first_target) == first_bytes,
                "stale request is rejected before source hashing/copy and preserves exact owner revision/snapshot/shared source");
        Close();
    }

    void CheckSequentialSaves(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        Require(system.Authoring().SaveDatabase(EAssetDomain::kProject), "initialize ordinary sequential saves project index");
        const String first_bytes = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
        const String second_bytes = "v 0 0 0\nv 2 0 0\nv 0 1 0\nf 1 2 3\n";
        const String third_bytes = "v 0 0 0\nv 3 0 0\nv 0 1 0\nf 1 2 3\n";
        const auto external = root / "external/shared.obj";
        Write(external, first_bytes);
        const auto initial_time = fs::last_write_time(external);
        Vector<AssetCreateRequest> requests;
        for (u32 index = 0u; index < 3u; ++index)
        {
            auto request = Request("project://Sequential" + std::to_string(index) + ".alasset");
            request._source_reference = "project://SequentialSources/shared.obj";
            request._external_source_path = external;
            requests.push_back(std::move(request));
        }
        const auto before_limit = Snapshot(config._project_root);
        const Vector<AssetCreateRequest> oversized(33u, requests.front());
        const auto rejected = Sequential("sequential hard limit", oversized);
        Require(!rejected && rejected._code == "sequential_limit" && rejected._committed_count == 0u && rejected._items.empty() &&
                    Snapshot(config._project_root) == before_limit && PhaseCount(s_measurements.back(), "asset.single_source.save") == 0u,
                "oversized sequential group rejects before any single transaction or file changes");
        u32 notifications = 0u;
        bool observed_durable = true;
        const auto listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> events)
        {
            ++notifications;
            observed_durable = observed_durable && events.size() == 1u;
            for (const auto &event : events)
            {
                const auto record = system.Database().Find(event._guid);
                observed_durable = observed_durable && record.has_value();
                if (record)
                    observed_durable = observed_durable && fs::is_regular_file(system.Storage().ResolvePath(record->_uri)) &&
                        Read(system.Storage().ResolvePath(record->_source_reference)) == (notifications == 1u ? first_bytes : second_bytes);
            }
            if (notifications == 1u)
            {
                // Preserve path, file identity, size and mtime: a previous single's digest must not hide this edit.
                Write(external, second_bytes);
                fs::last_write_time(external, initial_time);
            }
        });
        const auto saved = Sequential("sequential source mutation between notifications", requests);
        system.RemovePublishedGroupListener(listener);
        Require(static_cast<bool>(saved) && saved._committed_count == 3u && notifications == 3u && observed_durable,
                "sequential saves notify each durable single immediately, including source changes before the next item");
        const auto first = system.Database().Find(saved._items[0]._guid);
        const auto second = system.Database().Find(saved._items[1]._guid);
        const auto third = system.Database().Find(saved._items[2]._guid);
        Require(first && second && third && first->_source_reference != second->_source_reference &&
                    second->_source_reference == third->_source_reference &&
                    Read(system.Storage().ResolvePath(first->_source_reference)) == first_bytes &&
                    Read(system.Storage().ResolvePath(second->_source_reference)) == second_bytes,
                "same-size same-stamp source edit gets a new immutable identity while subsequent exact bytes reuse its safe source");
        Require(PhaseCount(s_measurements.back(), "asset.batch.crypto_provider_acquire") == 1u &&
                    PhaseCount(s_measurements.back(), "asset.single_source.save") == 3u &&
                    PhaseCount(s_measurements.back(), "asset.batch.save") == 0u &&
                    Count(s_measurements.back(), "asset.batch.hash_file_bytes") == 6u * first_bytes.size(),
                "one sequential provider preserves three ordinary transactions and complete independent source/target hashing per item");
        const auto journal = fs::path(config._project_database_path.wstring() + L".asset-batch-journal.json");
        Require(!fs::exists(journal), "sequential ordinary transactions do not claim a multi-file group recovery journal");

        Vector<AssetCreateRequest> failing_requests;
        const std::array<String, 3u> failure_sources{first_bytes, second_bytes, third_bytes};
        for (u32 index = 0u; index < failure_sources.size(); ++index)
        {
            const auto source = root / "external" / ("failure" + std::to_string(index) + ".obj");
            Write(source, failure_sources[index]);
            auto request = Request("project://SequentialFailure" + std::to_string(index) + ".alasset");
            request._source_reference = "project://SequentialFailureSources/shared.obj";
            request._external_source_path = source;
            failing_requests.push_back(std::move(request));
        }
        std::unique_ptr<LockedFile> index_lock;
        String prefix_database;
        u32 prefix_notifications = 0u;
        const auto failure_listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent>)
        {
            ++prefix_notifications;
            if (prefix_notifications == 1u)
            {
                prefix_database = Read(config._project_database_path);
                index_lock = std::make_unique<LockedFile>(config._project_database_path);
            }
        });
        const auto failed = Sequential("sequential index failure after durable prefix", failing_requests);
        system.RemovePublishedGroupListener(failure_listener);
        index_lock.reset();
        Require(!failed && !failed._incomplete && failed._committed_count == 1u && failed._items.size() == 3u &&
                    failed._items[0]._success && !failed._items[1]._success && !failed._items[1]._code.empty() &&
                    !failed._items[2]._success && failed._items[2]._guid.IsEmpty() && failed._items[2]._code.empty() &&
                    prefix_notifications == 1u && Read(config._project_database_path) == prefix_database &&
                    system.Database().Find(failing_requests[0]._uri).has_value() && !system.Database().Find(failing_requests[1]._uri) &&
                    !system.Database().Find(failing_requests[2]._uri) && !fs::exists(config._project_asset_root / "SequentialFailure1.alasset") &&
                    !fs::exists(config._project_asset_root / "SequentialFailure2.alasset"),
                "real sequential index failure retains only the durable notified prefix and leaves the later item unattempted");
        std::map<fs::path, String> failure_copies;
        for (const auto &[path, bytes] : Snapshot(config._project_asset_root / "SequentialFailureSources"))
            failure_copies.emplace(path, bytes);
        Require(failure_copies.size() == 2u && PhaseCount(s_measurements.back(), "asset.single_source.save") == 2u &&
                    Count(s_measurements.back(), "asset.single_source.copy_files") == 2u && !fs::exists(journal) &&
                    std::none_of(failure_copies.begin(), failure_copies.end(), [&](const auto &entry) { return entry.second == third_bytes; }),
                "failed single may retain only its complete immutable orphan; no suffix source or group journal is created");
        const auto retried = Sequential("sequential retry uses safe orphan and processes former suffix",
                                        std::span<const AssetCreateRequest>(failing_requests).subspan(1u));
        Require(static_cast<bool>(retried) && retried._committed_count == 2u &&
                    Count(s_measurements.back(), "asset.single_source.copy_files") == 1u &&
                    Read(system.Storage().ResolvePath(system.Database().Find(retried._items[0]._guid)->_source_reference)) == second_bytes &&
                    Read(system.Storage().ResolvePath(system.Database().Find(retried._items[1]._guid)->_source_reference)) == third_bytes,
                "new sequential call verifies and reuses the orphan before normally saving the previously untouched suffix");
        Close();
    }

    void CheckNotificationFailure(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        Require(system.Authoring().SaveDatabase(EAssetDomain::kProject), "initialize notification-fault DB");
        u32 throwing_calls = 0u, healthy_events = 0u;
        bool durable_when_observed = true;
        const auto throwing = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent>)
        {
            ++throwing_calls;
            throw std::runtime_error("expected AssetBatchPersistenceSmoke observer failure");
        });
        const auto healthy = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> events)
        {
            healthy_events += static_cast<u32>(events.size());
            for (const auto &event : events)
            {
                const auto record = system.Database().Find(event._guid);
                durable_when_observed = durable_when_observed && record.has_value() &&
                    fs::is_regular_file(record ? system.Storage().ResolvePath(record->_uri) : fs::path{});
            }
        });
        const Vector<AssetCreateRequest> requests{Request("project://Notify0.alasset", 1.0f), Request("project://Notify1.alasset", 2.0f)};
        const auto result = Batch("throwing observer after durable commit", requests);
        system.RemovePublishedGroupListener(throwing);
        system.RemovePublishedGroupListener(healthy);
        Require(static_cast<bool>(result) && result._committed_count == 2u && result._items.size() == 2u &&
                    throwing_calls == 1u && healthy_events == 2u && durable_when_observed &&
                    DurableMesh(config, requests[0]._uri, result._items[0]._guid, 1.0f, {}) &&
                    DurableMesh(config, requests[1]._uri, result._items[1]._guid, 2.0f, {}),
                "real throwing observer does not suppress healthy observers or undo already durable/published assets");
        Close();
    }

    struct CleanupFault
    {
        fs::path _journal;
        fs::path _project_root;
        fs::path _backup;
        HANDLE _lock = INVALID_HANDLE_VALUE;
        bool _attempted = false;
        bool _failed = false;
        ~CleanupFault() { Unlock(); }
        void Unlock()
        {
            if (_lock != INVALID_HANDLE_VALUE)
            {
                CloseHandle(_lock);
                _lock = INVALID_HANDLE_VALUE;
            }
        }
        static void Checkpoint(void *context) noexcept
        {
            auto &fault = *static_cast<CleanupFault *>(context);
            const auto *collector = CpuDiagnosticCollector::Current();
            if (fault._attempted || !collector || std::strcmp(collector->CurrentPhase(), "asset.batch.cleanup") != 0)
                return;
            fault._attempted = true;
            try
            {
                rapidjson::Document journal;
                const auto bytes = Read(fault._journal);
                journal.Parse(bytes.c_str(), bytes.size());
                if (journal.HasParseError() || !journal.IsObject() || !journal.HasMember("committed") ||
                    !journal["committed"].IsBool() || !journal["committed"].GetBool() || !journal.HasMember("files") || !journal["files"].IsArray())
                {
                    fault._failed = true;
                    return;
                }
                for (const auto &file : journal["files"].GetArray())
                {
                    if (!file.IsObject() || !file.HasMember("backup") || !file["backup"].IsString() || file["backup"].GetStringLength() == 0u)
                        continue;
                    const auto backup = fs::u8path(file["backup"].GetString());
                    const auto relative = backup.lexically_relative(fault._project_root);
                    if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || !fs::is_regular_file(backup))
                        continue;
                    fault._backup = backup;
                    fault._lock = CreateFileW(backup.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    break;
                }
                fault._failed = fault._lock == INVALID_HANDLE_VALUE;
            }
            catch (...)
            {
                fault._failed = true;
            }
        }
    };

    void CheckCleanupFailure(const fs::path &root)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        const auto existing = system.Authoring().CreateAndSave("project://Cleanup0.alasset", MakeMesh(1.0f));
        Require(existing._success, "persist old document so completed batch has a real backup to delete");
        Vector<AssetCreateRequest> requests{Request("project://Cleanup0.alasset", 2.0f, true), Request("project://Cleanup1.alasset", 3.0f)};
        CleanupFault fault;
        fault._journal = fs::path(config._project_database_path.wstring() + L".asset-batch-journal.json");
        fault._project_root = config._project_root;
        const auto result = Batch("committed backup cleanup denied", requests, {}, CleanupFault::Checkpoint, &fault);
        Require(fault._attempted && !fault._failed && result._committed_count == 2u && result._items.size() == 2u && result._incomplete && !result &&
                    fs::is_regular_file(fault._backup) && fs::is_regular_file(fault._journal) &&
                    system.GetHandle<Render::Mesh>(existing._guid).Resolve() &&
                    system.GetHandle<Render::Mesh>(existing._guid).Resolve()->GetVertices()[1].x == 2.0f &&
                    DurableMesh(config, requests[0]._uri, result._items[0]._guid, 2.0f, {}) &&
                    DurableMesh(config, requests[1]._uri, result._items[1]._guid, 3.0f, {}),
                "real backup delete denial preserves fully committed assets and marks pending cleanup incomplete");
        const auto saved_database = Read(config._project_database_path);
        const auto saved_first = Read(config._project_asset_root / "Cleanup0.alasset.almesh");
        String error;
        Require(!system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) && !error.empty(),
                "committed journal cleanup still reports failure while owned backup remains locked");
        fault.Unlock();
        Require(system.Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) && !fs::exists(fault._journal) && !fs::exists(fault._backup) &&
                    Read(config._project_database_path) == saved_database && Read(config._project_asset_root / "Cleanup0.alasset.almesh") == saved_first,
                "cleanup retry removes retained backup/journal without rolling committed asset or index bytes back");
        Close();
        Open(config);
        Require(DurableMesh(config, requests[0]._uri, result._items[0]._guid, 2.0f, {}) &&
                    DurableMesh(config, requests[1]._uri, result._items[1]._guid, 3.0f, {}),
                "new owner reopens committed geometry after deferred backup cleanup");
        Close();
    }

    struct CrashGate
    {
        HANDLE _ready_event = nullptr;
        HANDLE _hold_event = nullptr;
        HANDLE _receipt = INVALID_HANDLE_VALUE;
        const char *_phase = nullptr;
        bool _reached = false;
        ~CrashGate()
        {
            if (_ready_event)
                CloseHandle(_ready_event);
            if (_hold_event)
                CloseHandle(_hold_event);
            if (_receipt != INVALID_HANDLE_VALUE)
                CloseHandle(_receipt);
        }
        static void Checkpoint(void *context) noexcept
        {
            auto &gate = *static_cast<CrashGate *>(context);
            const auto *collector = CpuDiagnosticCollector::Current();
            if (gate._reached || !collector || std::strcmp(collector->CurrentPhase(), gate._phase) != 0)
                return;
            gate._reached = true;
            DWORD written = 0u;
            const auto size = static_cast<DWORD>(std::strlen(gate._phase));
            if (!WriteFile(gate._receipt, gate._phase, size, &written, nullptr) || written != size || !FlushFileBuffers(gate._receipt))
                return;
            SetEvent(gate._ready_event);
            // The parent waits for this exact durable boundary, then forcibly terminates only its owned child.
            WaitForSingleObject(gate._hold_event, 120000u);
        }
    };

    int CrashChild(const fs::path &root, const String &boundary, const WString &event_name)
    {
        const auto config = Config(root);
        Open(config);
        CrashGate gate;
        gate._phase = boundary == "pre" ? "asset.batch.pre_index" : "asset.batch.post_index";
        gate._ready_event = OpenEventW(EVENT_MODIFY_STATE, FALSE, event_name.c_str());
        gate._hold_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        gate._receipt = CreateFileW((root / "crash-boundary.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(gate._ready_event && gate._hold_event && gate._receipt != INVALID_HANDLE_VALUE, "owned crash child opens handshake handles");
        Vector<AssetCreateRequest> requests{Request("project://Existing0.alasset", 2.0f, true), Request("project://Existing1.alasset", 3.0f, true),
                                            Request("project://New0.alasset", 4.0f), Request("project://New1.alasset", 5.0f)};
        requests[2]._source_reference = "project://Sources/crash.obj";
        requests[2]._external_source_path = root / "external/triangle.obj";
        Batch("crash child must not return before termination", requests, {}, CrashGate::Checkpoint, &gate);
        return 3;
    }

    WString Quote(const WString &argument)
    {
        // Paths and event names are produced by this fixture and cannot contain an embedded double quote.
        if (argument.find(L'"') != WString::npos)
            throw std::runtime_error("Unexpected quote in owned child argument");
        return L"\"" + argument + L"\"";
    }

    struct OwnedChild
    {
        PROCESS_INFORMATION _process{};
        HANDLE _ready = nullptr;
        HANDLE _log = INVALID_HANDLE_VALUE;
        ~OwnedChild()
        {
            if (_process.hProcess)
            {
                if (WaitForSingleObject(_process.hProcess, 0u) == WAIT_TIMEOUT)
                {
                    TerminateProcess(_process.hProcess, 0xba7c0002u);
                    WaitForSingleObject(_process.hProcess, 5000u);
                }
                CloseHandle(_process.hProcess);
            }
            if (_process.hThread)
                CloseHandle(_process.hThread);
            if (_ready)
                CloseHandle(_ready);
            if (_log != INVALID_HANDLE_VALUE)
                CloseHandle(_log);
        }
    };

    bool IndexPointsAtDocuments(const AssetSystemInitConfig &config)
    {
        rapidjson::Document document;
        const auto bytes = Read(config._project_database_path);
        document.Parse(bytes.c_str(), bytes.size());
        if (document.HasParseError() || !document.IsObject() || !document.HasMember("assets") || !document["assets"].IsArray())
            return false;
        for (const auto &entry : document["assets"].GetArray())
        {
            if (!entry.IsObject() || !entry.HasMember("guid") || !entry["guid"].IsString() || !entry.HasMember("path") || !entry["path"].IsString())
                return false;
            const String uri = entry["path"].GetString();
            if (!uri.starts_with("project://"))
                return false;
            AssetDocumentHeader header;
            if (!LoadAssetDocumentHeader((config._project_asset_root / fs::path(uri.substr(10u))).wstring(), header) ||
                header._guid != entry["guid"].GetString())
                return false;
        }
        return true;
    }

    void CheckCrashRecovery(const fs::path &root, const fs::path &executable, bool post_index, bool deny_recovery)
    {
        const auto config = Config(root);
        const String external_bytes = "v 0 0 0\nv 4 0 0\nv 0 1 0\nf 1 2 3\n";
        Write(root / "external/triangle.obj", external_bytes);
        Open(config);
        auto &editor = AssetSystem::Get().Authoring();
        const auto first = editor.CreateAndSave("project://Existing0.alasset", MakeMesh(1.0f));
        const auto second = editor.CreateAndSave("project://Existing1.alasset", MakeMesh(1.0f));
        Require(first._success && second._success, "persist actual old crash-fixture documents and native sidecars");
        const auto old_assets = Snapshot(config._project_asset_root);
        const auto old_database = Read(config._project_database_path);
        Close();
        OwnedChild child;
        const auto event_name = L"Local\\AiluAssetBatch_" + std::to_wstring(GetCurrentProcessId()) + (post_index ? L"_post" : L"_pre");
        child._ready = CreateEventW(nullptr, TRUE, FALSE, event_name.c_str());
        SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        child._log = CreateFileW((root / "crash-child.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &attributes, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(child._ready && child._log != INVALID_HANDLE_VALUE, "create isolated child checkpoint event and preserved log");
        WString command = Quote(executable.wstring()) + L" --crash-child " + Quote(root.wstring()) + (post_index ? L" post " : L" pre ") + Quote(event_name);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = child._log;
        startup.hStdError = child._log;
        startup.hStdInput = nullptr;
        Require(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, root.c_str(),
                               &startup, &child._process) != FALSE,
                "launch only the owned CPU crash child without a visible window");
        const std::array<HANDLE, 2> waits{child._ready, child._process.hProcess};
        const auto waited = WaitForMultipleObjects(static_cast<DWORD>(waits.size()), waits.data(), FALSE, 60000u);
        Require(waited == WAIT_OBJECT_0 && WaitForSingleObject(child._process.hProcess, 0u) == WAIT_TIMEOUT &&
                    Read(root / "crash-boundary.txt") == (post_index ? "asset.batch.post_index" : "asset.batch.pre_index"),
                "child proves the exact durable pre/post-index checkpoint while still alive");
        const auto journal = fs::path(config._project_database_path.wstring() + L".asset-batch-journal.json");
        Require(fs::is_regular_file(journal) && IndexPointsAtDocuments(config) && Snapshot(config._project_asset_root) != old_assets &&
                    (post_index ? Read(config._project_database_path) != old_database : Read(config._project_database_path) == old_database),
                "checkpoint disk facts match advertised transaction boundary and every indexed GUID has its durable document");
        Require(TerminateProcess(child._process.hProcess, 0xba7c0001u) != FALSE && WaitForSingleObject(child._process.hProcess, 5000u) == WAIT_OBJECT_0,
                "forcibly terminate owned child without running its transaction destructors");
        DWORD exit_code = 0u;
        Require(GetExitCodeProcess(child._process.hProcess, &exit_code) && exit_code == 0xba7c0001u,
                "observe requested forced-exit code rather than a natural child failure");
        if (deny_recovery)
        {
            LockedFile locked(config._project_asset_root / "Existing0.alasset.almesh");
            AssetSystem::Init();
            const int initialized = AssetSystem::Get().Initialize(config);
            String error;
            Require(initialized != 0 && AssetSystem::Get().AssetNum() == 0u && fs::is_regular_file(journal) &&
                        !AssetSystem::Get().Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) && !error.empty(),
                    "startup detects unrecoverable locked journal and refuses to load the project index as successful");
            Close();
        }
        Open(config);
        Require(Snapshot(config._project_asset_root) == old_assets && Read(config._project_database_path) == old_database &&
                    IndexPointsAtDocuments(config) && !fs::exists(journal) && Read(root / "external/triangle.obj") == external_bytes &&
                    DurableMesh(config, "project://Existing0.alasset", first._guid, 1.0f, {}) &&
                    DurableMesh(config, "project://Existing1.alasset", second._guid, 1.0f, {}) &&
                    !AssetSystem::Get().Database().Find("project://New0.alasset") && !AssetSystem::Get().Database().Find("project://New1.alasset"),
                "fresh owner restores exact pre-batch DB/doc/native bytes after forced crash and removes uncommitted candidates");
        String error;
        Require(AssetSystem::Get().Authoring().RecoverPendingBatch(EAssetDomain::kProject, error) &&
                    Snapshot(config._project_asset_root) == old_assets && Read(config._project_database_path) == old_database,
                "crash recovery is explicitly repeatable after startup repair");
        Close();
    }

    void CheckPerformanceTrial(const fs::path &root, bool batch, u32 repetition)
    {
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        const auto material = system.Authoring().CreateAndSave("project://Dependency.alasset", MakeRef<Render::Material>(nullptr, "CPU dependency"));
        Require(material._success, "performance trial starts with exactly one durable real Material outside measured API calls");
        u32 events = 0u, groups = 0u;
        const auto listener = system.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> published)
        {
            ++groups;
            events += static_cast<u32>(published.size());
        });
        CpuDiagnosticCollector collector;
        const auto previous = CpuDiagnosticCollector::Activate(&collector);
        Vector<std::pair<String, Guid>> identities;
        u64 authoring_us = 0u;
        bool all_successful = true;
        try
        {
            for (u32 first = 0u; first < 128u; first += batch ? 32u : 1u)
            {
                Vector<AssetCreateRequest> requests;
                const u32 count = batch ? 32u : 1u;
                for (u32 index = first; index < first + count; ++index)
                    requests.push_back(Request("project://Meshes/M" + std::to_string(index) + ".alasset", static_cast<f32>(index + 1u), false, material._guid));
                // Match input preparation and observer work; time the actual full API, including batch journal I/O and cleanup.
                const auto started = std::chrono::steady_clock::now();
                if (batch)
                {
                    const auto result = system.Authoring().CreateAndSaveBatch(requests);
                    authoring_us += static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - started).count());
                    all_successful = all_successful && static_cast<bool>(result) && result._committed_count == count && result._items.size() == count;
                    for (u32 index = 0u; index < std::min<size_t>(count, result._items.size()); ++index)
                        identities.emplace_back(requests[index]._uri, result._items[index]._guid);
                }
                else
                {
                    const auto result = system.Authoring().CreateAndSave(requests[0]._uri, requests[0]._object, false);
                    authoring_us += static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - started).count());
                    all_successful = all_successful && result._success;
                    identities.emplace_back(requests[0]._uri, result._guid);
                }
                if (!all_successful)
                    break;
            }
        }
        catch (...)
        {
            CpuDiagnosticCollector::Activate(previous);
            system.RemovePublishedGroupListener(listener);
            throw;
        }
        CpuDiagnosticCollector::Activate(previous);
        system.RemovePublishedGroupListener(listener);
        const String name = (batch ? "batch32_" : "single_") + std::to_string(repetition);
        Measurement sample{name, static_cast<u32>(identities.size()), false, {}, collector.Counters(), collector.Phases()};
        s_measurements.push_back(sample);
        const auto phase_bytes = [&](const char *phase)
        {
            const auto found = sample._phases.find(phase);
            return found == sample._phases.end() ? 0u : found->second._bytes;
        };
        s_performance.push_back({batch ? "batch32" : "single", repetition, authoring_us, PhaseCount(sample, "asset.database.write"),
                                 Count(sample, "asset.db_entries_serialized"), Count(sample, "asset.db_write_bytes"),
                                 Count(sample, "asset.db_backup_bytes"), phase_bytes("asset.write_document"), phase_bytes("asset.write_mesh_sidecar")});
        Require(all_successful && identities.size() == 128u && events == 128u && groups == (batch ? 4u : 128u) &&
                    PhaseCount(sample, "asset.database.write") == (batch ? 4u : 128u) &&
                    Count(sample, "asset.db_entries_serialized") == (batch ? 324u : 8384u),
                name + ": matching 128-asset workload has exact observed commit/entry/event counts");
        for (u32 index = 0u; index < identities.size(); ++index)
            Require(DurableMesh(config, identities[index].first, identities[index].second, static_cast<f32>(index + 1u), material._guid),
                    name + ": post-timing independent durable document/native/dependency oracle passes");
        Close();
    }

    void CheckPerformance(const fs::path &root)
    {
        // Interleave order to expose run-to-run variation; all four roots are fresh and use the same binary/configuration/payloads.
        CheckPerformanceTrial(root / "single0", false, 0u);
        CheckPerformanceTrial(root / "batch0", true, 0u);
        CheckPerformanceTrial(root / "batch1", true, 1u);
        CheckPerformanceTrial(root / "single1", false, 1u);
        const auto document_bytes = s_performance.front()._document_bytes;
        const auto mesh_bytes = s_performance.front()._mesh_bytes;
        Require(std::all_of(s_performance.begin(), s_performance.end(), [&](const auto &trial)
                { return trial._document_bytes == document_bytes && trial._mesh_bytes == mesh_bytes; }),
                "single/batch timing trials serialize equal document/native payload byte totals; wall speedup is measured, never asserted");
    }

    void Report(const fs::path &root, const String &failure)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("status"); writer.String(failure.empty() ? "PASS" : "FAIL");
        writer.Key("failure"); writer.String(failure.c_str());
        writer.Key("scope");
        writer.String("CPU real bounded Mesh/Material persistence, observer durability and journal crash recovery; no GPU rendering acceptance");
        writer.Key("graphics_payload_reload");
        writer.String("UNAVAILABLE in CPU-only AssetLoader for Material/Mesh/Texture; fresh-owner oracle deserializes real Material document, "
                      "Mesh native artifact and Catalog dependency identities without Create/Save or GPU payload loading");
        writer.Key("checks"); writer.StartArray();
        for (const auto &check : s_checks)
        {
            writer.StartObject(); writer.Key("name"); writer.String(check._name.c_str());
            writer.Key("passed"); writer.Bool(check._passed); writer.EndObject();
        }
        writer.EndArray();
        writer.Key("measurements"); writer.StartArray();
        for (const auto &sample : s_measurements)
        {
            writer.StartObject(); writer.Key("name"); writer.String(sample._name.c_str());
            writer.Key("committed"); writer.Uint(sample._committed);
            writer.Key("incomplete"); writer.Bool(sample._incomplete);
            writer.Key("code"); writer.String(sample._code.c_str());
            writer.Key("counters"); writer.StartObject();
            for (const auto &[name, count] : sample._counters)
            {
                writer.Key(name.c_str()); writer.Uint64(count);
            }
            writer.EndObject(); writer.Key("phases"); writer.StartObject();
            for (const auto &[name, phase] : sample._phases)
            {
                writer.Key(name.c_str()); writer.StartObject(); writer.Key("count"); writer.Uint64(phase._count);
                writer.Key("total_us"); writer.Uint64(phase._total_us); writer.Key("bytes"); writer.Uint64(phase._bytes); writer.EndObject();
            }
            writer.EndObject(); writer.EndObject();
        }
        writer.EndArray();
        writer.Key("performance_scope");
        writer.String("CPU Debug fresh independent projects, same executable/configuration/128 Mesh payloads plus one preexisting Material; "
                      "sum of complete authoring API wall time includes journal, persistence, publication and cleanup; input construction and "
                      "post-call file oracle excluded; numeric-only observers identical; no The Shed throughput claim");
        writer.Key("performance_trials"); writer.StartArray();
        for (const auto &trial : s_performance)
        {
            writer.StartObject(); writer.Key("mode"); writer.String(trial._mode.c_str());
            writer.Key("repetition"); writer.Uint(trial._repetition);
            writer.Key("authoring_us"); writer.Uint64(trial._authoring_us);
            writer.Key("db_writes"); writer.Uint64(trial._db_writes);
            writer.Key("db_entries"); writer.Uint64(trial._db_entries);
            writer.Key("db_write_bytes"); writer.Uint64(trial._db_write_bytes);
            writer.Key("db_backup_bytes"); writer.Uint64(trial._db_backup_bytes);
            writer.Key("document_bytes"); writer.Uint64(trial._document_bytes);
            writer.Key("mesh_sidecar_bytes"); writer.Uint64(trial._mesh_bytes); writer.EndObject();
        }
        writer.EndArray();
        writer.Key("performance_summary"); writer.StartObject();
        for (const char *mode : {"single", "batch32"})
        {
            Vector<u64> times;
            for (const auto &trial : s_performance)
            {
                if (trial._mode == mode)
                    times.push_back(trial._authoring_us);
            }
            if (times.empty())
                continue;
            std::sort(times.begin(), times.end());
            const f64 median = static_cast<f64>(times[(times.size() - 1u) / 2u] + times[times.size() / 2u]) * 0.5;
            writer.Key(mode); writer.StartObject(); writer.Key("trials"); writer.Uint(static_cast<u32>(times.size()));
            writer.Key("median_authoring_us"); writer.Double(median);
            writer.Key("min_authoring_us"); writer.Uint64(times.front()); writer.Key("max_authoring_us"); writer.Uint64(times.back());
            writer.EndObject();
        }
        writer.EndObject(); writer.EndObject();
        Write(root / "report.json", StringView(buffer.GetString(), buffer.GetSize()));
    }
}

int wmain(int argc, wchar_t **argv)
{
    const bool child = argc == 5 && WString(argv[1]) == L"--crash-child";
    if (argc != 2 && !child)
        return 2;
    const auto root = fs::absolute(argv[child ? 2 : 1]).lexically_normal();
    if ((!child && fs::exists(root)) || !root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || (child && !fs::is_directory(root)))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init(); LogMgr::Init(); TimeMgr::Init(); Enum::InitTypeInfo(); JobSystem::Init(2u);
    Core::ThreadPool::Init(2u, "BatchPersistenceCpu");
    String failure;
    try
    {
        if (child)
        {
            const String boundary = WString(argv[3]) == L"pre" ? "pre" : "post";
            CrashChild(root, boundary, argv[4]);
            failure = "Owned crash child returned instead of being terminated at its observed checkpoint";
        }
        else
        {
            std::array<wchar_t, 32768> executable_buffer{};
            const auto length = GetModuleFileNameW(nullptr, executable_buffer.data(), static_cast<DWORD>(executable_buffer.size()));
            Require(length > 0u && length < executable_buffer.size(), "resolve actual owned crash-child executable");
            const fs::path executable(WString(executable_buffer.data(), length));
            CheckIndependentAssets(root / "independent");
            CheckTrustedUpdates(root / "trusted_updates");
            CheckPreflight(root / "preflight");
            CheckFileFailures(root / "file_failures");
            CheckWithinBatchStampMutation(root / "stamp_mutation");
            CheckPublicationPrefix(root / "prefix", false);
            CheckPublicationPrefix(root / "incomplete", true);
            CheckSourceCopies(root / "sources");
            CheckSingleSourceCopies(root / "single_sources");
            CheckSequentialSaves(root / "sequential_sources");
            CheckNotificationFailure(root / "notifications");
            CheckCleanupFailure(root / "cleanup");
            CheckCrashRecovery(root / "crash_pre", executable, false, true);
            CheckCrashRecovery(root / "crash_post", executable, true, false);
            CheckPerformance(root / "performance");
        }
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << '\n';
    }
    Close();
    Report(root, failure);
    Core::ThreadPool::Shutdown(); JobSystem::Shutdown(); TimeMgr::Shutdown(); Allocator::Shutdown(); LogMgr::Shutdown();
    std::cout << "AssetBatchPersistenceSmoke " << (failure.empty() ? "PASS " : "FAIL ") << s_checks.size() << " checks\n";
    return failure.empty() ? 0 : 1;
}
