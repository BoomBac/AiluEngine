#include "AssetSystemTestAccess.h"
#include "Objects/Type.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/ScriptAsset.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Input/InputActionAsset.h"
#include "Render/2D/Sprite.h"
#include "Render/Mesh.h"
#include "Render/Material.h"
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Windows.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <span>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    struct Check { String _name; bool _passed; };
    struct Measurement
    {
        String _name;
        bool _success = false;
        std::map<std::string, u64, std::less<>> _counters;
        std::map<std::string, CpuDiagnosticCollector::Phase, std::less<>> _phases;
    };
    Vector<Check> s_checks;
    Vector<Measurement> s_measurements;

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

    u64 Count(const Measurement &sample, const char *counter)
    {
        const auto found = sample._counters.find(counter);
        return found == sample._counters.end() ? 0u : found->second;
    }

    u64 PhaseCount(const Measurement &sample, const char *phase)
    {
        const auto found = sample._phases.find(phase);
        return found == sample._phases.end() ? 0u : found->second._count;
    }

    template<typename Operation>
    Measurement Measure(const String &name, Operation operation, CpuDiagnosticCollector::Checkpoint checkpoint = nullptr, void *context = nullptr)
    {
        CpuDiagnosticCollector collector;
        collector.SetCheckpoint(checkpoint, context);
        const auto previous = CpuDiagnosticCollector::Activate(&collector);
        bool success = false;
        try
        {
            success = operation();
        }
        catch (...)
        {
            CpuDiagnosticCollector::Activate(previous);
            s_measurements.push_back({name, false, collector.Counters(), collector.Phases()});
            throw;
        }
        CpuDiagnosticCollector::Activate(previous);
        Measurement result{name, success, collector.Counters(), collector.Phases()};
        s_measurements.push_back(result);
        return result;
    }

    void Required(const Measurement &sample)
    {
        Require(sample._success && Count(sample, "asset.index_write_required") == 1u && Count(sample, "asset.index_write_skipped") == 0u &&
                    Count(sample, "asset.db_entries_serialized") > 0u && Count(sample, "asset.db_write_bytes") > 0u,
                sample._name + ": actual save requires and writes the durable index");
    }

    template<typename Operation>
    Measurement Skipped(const String &name, const fs::path &database, Operation operation)
    {
        const auto before = Read(database);
        const auto before_time = fs::last_write_time(database);
        const auto sample = Measure(name, operation);
        Require(sample._success && Count(sample, "asset.index_write_skipped") == 1u && Count(sample, "asset.index_write_required") == 0u &&
                    Count(sample, "asset.db_backup_bytes") == 0u && Count(sample, "asset.db_entries_serialized") == 0u &&
                    Count(sample, "asset.db_write_bytes") == 0u && PhaseCount(sample, "asset.write_document") == 1u &&
                    Read(database) == before && fs::last_write_time(database) == before_time,
                name + ": document saved with zero DB backup/serialization/write and unchanged DB bytes/time");
        return sample;
    }

    Ref<InputActionAsset> MakeInput(const String &name)
    {
        auto input = MakeRef<InputActionAsset>("Input");
        input->AddActionMap(InputActionMap(name));
        return input;
    }

    Ref<Render::Mesh> MakeMesh(f32 width)
    {
        auto mesh = MakeRef<Render::Mesh>("Durable CPU triangle");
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
        mesh->BuildDerivedData(); // CPU derivation only; this fixture never creates a Scene or GPU context.
        return mesh;
    }

    AssetSystemInitConfig Config(const fs::path &root, const String &project = "project")
    {
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / project;
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        return config;
    }

    void Open(const AssetSystemInitConfig &config)
    {
        AssetSystem::Init();
        Require(AssetSystem::Get().Initialize(config) == 0, "initialize new real CPU-only AssetSystem owner");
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

    void CheckPayloads(const fs::path &root, const fs::path &database)
    {
        auto &system = AssetSystem::Get();
        auto &editor = system.Authoring();
        const String script_uri = "project://Code/Script.alasset";
        const auto source = root / "project/Assets/Code/Script.lua";
        Write(source, "return {}\n");
        const auto script = editor.CreateAndSave(script_uri, MakeRef<ScriptAsset>("project://Code/Script.lua"));
        Require(script._success, "create source-backed Script through actual typed handler");
        const auto source_time = fs::last_write_time(source);
        const auto source_bytes = Read(source);
        const auto source_reference = system.Database().Find(script._guid)->_source_reference;
        Skipped("source-backed update", database, [&] { return editor.Save(script._guid); });
        Require(Read(source) == source_bytes && fs::last_write_time(source) == source_time &&
                    system.Database().Find(script._guid)->_source_reference == source_reference,
                "skipping index preserves source bytes/time/reference");

        const Guid old_dependency = Guid::Generate(), next_dependency = Guid::Generate();
        auto sprite = MakeRef<Render::Sprite>("Dependencies");
        sprite->SetTexture(old_dependency, {});
        const auto created = editor.CreateAndSave("project://Sprite.alasset", sprite);
        Require(created._success, "create real Sprite with unresolved dependency metadata");
        const auto handle = system.GetHandle<Render::Sprite>(created._guid);
        const auto revision = handle.GetRevision();
        u32 publications = 0u;
        const auto listener = system.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._guid == created._guid)
                ++publications;
        });
        auto next_sprite = MakeRef<Render::Sprite>("Updated dependencies");
        next_sprite->SetTexture(next_dependency, {});
        Skipped("dependency publication", database, [&] { return editor.CreateAndSave("project://Sprite.alasset", next_sprite, true)._success; });
        system.RemovePublishedListener(listener);
        const auto dependencies = system.GetAssetRegistry().GetDependencies(handle);
        AssetDocumentHeader header;
        Require(LoadAssetDocumentHeader((root / "project/Assets/Sprite.alasset").wstring(), header) && header._dependencies.size() == 1u &&
                    header._dependencies.front()._guid == next_dependency && dependencies.size() == 1u && dependencies.front()._guid == next_dependency &&
                    handle.GetRevision() == revision + 1u && publications == 1u && !editor.EditState(created._guid).IsDirty(),
                "index skip retains real document/Registry dependency update, revision, saved edit state and notification");

        const String mesh_uri = "project://Triangle.alasset";
        const auto mesh = editor.CreateAndSave(mesh_uri, MakeMesh(1.0f));
        Require(mesh._success, "persist real procedural Mesh document and native almesh sidecar");
        const auto sidecar = root / "project/Assets/Triangle.alasset.almesh";
        const auto before_sidecar = Read(sidecar);
        const auto mesh_sample = Skipped("mesh sidecar update", database,
            [&] { return editor.CreateAndSave(mesh_uri, MakeMesh(2.0f), true)._success; });
        Require(Read(sidecar) != before_sidecar && PhaseCount(mesh_sample, "asset.write_mesh_sidecar") == 1u &&
                    system.Database().Find(mesh._guid)->_source_reference == mesh_uri + ".almesh",
                "index skip still serializes and replaces changed native Mesh sidecar");

        // A tiny valid PCM file exercises the existing source-copy/import path without an AudioDevice.
        const unsigned char wav[] = {82,73,70,70,44,0,0,0,87,65,86,69,102,109,116,32,16,0,0,0,1,0,1,0,64,31,0,0,128,62,0,0,2,0,16,0,
                                     100,97,116,97,8,0,0,0,0,0,0,0,0,0,0,0};
        const auto audio_source = root / "source/Tone.wav";
        Write(audio_source, StringView(reinterpret_cast<const char *>(wav), sizeof(wav)));
        const auto audio_root = root / "project/Assets/Audio";
        fs::create_directories(audio_root);
        Require(editor.Import(audio_source, audio_root) != nullptr, "import real WAV source without audio playback");
        const auto audio = system.Database().Find("project://Audio/Tone.alasset");
        Require(audio.has_value(), "imported audio owns durable document identity");
        const auto native = audio_root / "Tone.wav";
        const auto native_before = Read(native);
        const auto native_time = fs::last_write_time(native);
        Skipped("native audio source update", database, [&] { return editor.Save(audio->_guid); });
        Require(Read(native) == native_before && fs::last_write_time(native) == native_time && native_before == Read(audio_source) &&
                    system.Database().Find(audio->_guid)->_source_reference == audio->_source_reference,
                "existing native source sidecar remains durable and byte-identical on index skip");
    }

    struct PublicationFault
    {
        bool _triggered = false;
        static void Checkpoint(void *context) noexcept
        {
            auto &fault = *static_cast<PublicationFault *>(context);
            auto *collector = CpuDiagnosticCollector::Current();
            if (!fault._triggered && collector && std::strcmp(collector->CurrentPhase(), "asset.commit_candidate") == 0)
            {
                fault._triggered = true;
                AssetSystemTestAccess::Registry(AssetSystem::Get()).Stop();
            }
        }
    };

    void Run(const fs::path &root)
    {
        const auto config = Config(root);
        const auto database = config._project_database_path;
        const auto document = config._project_asset_root / "Input.alasset";
        Open(config);
        auto &system = AssetSystem::Get();
        auto &editor = system.Authoring();
        Require(editor.SaveDatabase(EAssetDomain::kProject), "initialize actual project index");
        Guid input_guid;
        Required(Measure("new asset", [&]
        {
            const auto created = editor.CreateAndSave("project://Input.alasset", MakeInput("Initial"));
            input_guid = created._guid;
            return created._success;
        }));
        const auto input = system.GetHandle<InputActionAsset>(input_guid);
        const auto old_revision = input.GetRevision();
        const auto old_edit = editor.EditState(input_guid);
        const auto old_document = Read(document);
        Skipped("durable update", database, [&] { return editor.CreateAndSave("project://Input.alasset", MakeInput("Updated"), true)._success; });
        Require(Read(document) != old_document && input.Resolve()->FindActionMap("Updated") && input.GetRevision() == old_revision + 1u &&
                    editor.EditState(input_guid)._revision > old_edit._revision && !editor.EditState(input_guid).IsDirty(),
                "actual payload update still advances snapshot/edit revisions and marks the exact saved revision");
        const auto before_identity_rejection = Read(database);
        Require(!editor.CreateAndSave("project://Input.alasset", MakeRef<ScriptAsset>("project://Other.lua"), true)._success &&
                    !editor.CreateAndSave("engine://Input.alasset", MakeInput("WrongDomain"), true)._success &&
                    Read(database) == before_identity_rejection && system.Database().Find(input_guid)->_type == InputActionAsset::StaticType(),
                "registered type and writable-domain constraints reject identity changes without touching durable index");
        const auto pending = editor.Create("project://Pending.alasset", MakeInput("Pending"));
        Require(pending._success && !fs::exists(config._project_asset_root / "Pending.alasset"), "Create-only owns no durable document");
        Required(Measure("unrelated whole index writer", [&]
        {
            return editor.CreateAndSave("project://Other.alasset", MakeInput("Other"))._success;
        }));
        Require(Read(database).find(pending._guid.ToString()) != String::npos, "whole index writer really included the document-less Create-only row");
        Required(Measure("Create-only first save", [&] { return editor.Save(pending._guid); }));
        Skipped("Create-only subsequent save", database, [&] { return editor.Save(pending._guid); });
        const auto before_locked_db = Read(database);
        const auto failed_path = config._project_asset_root / "LockedDatabase.alasset";
        {
            LockedFile locked(database);
            const auto failed = Measure("database write rejected", [&]
            {
                return editor.CreateAndSave("project://LockedDatabase.alasset", MakeInput("Locked"))._success;
            });
            Require(!failed._success && Count(failed, "asset.index_write_required") == 1u && Count(failed, "asset.db_write_bytes") == 0u &&
                        Read(database) == before_locked_db && !fs::exists(failed_path) && !system.Database().Find("project://LockedDatabase.alasset"),
                    "real DB access failure rolls back new document and prevents catalog/publication or speculative durable proof");
        }
        Required(Measure("retry after database failure", [&]
        {
            return editor.CreateAndSave("project://LockedDatabase.alasset", MakeInput("Unlocked"))._success;
        }));
        CheckPayloads(root, database);

        const auto before_move = Read(database);
        const auto moved = Measure("move actual identity", [&] { return editor.Move(input_guid, "project://Moved.alasset"); });
        Require(moved._success && Count(moved, "asset.db_write_bytes") > 0u && Read(database) != before_move && !fs::exists(document) &&
                    fs::exists(config._project_asset_root / "Moved.alasset") && system.Database().Find(input_guid)->_uri == "project://Moved.alasset",
                "move writes actual new index identity and moves document without losing GUID");
        const auto removed = Measure("delete actual identity", [&] { return editor.Delete(pending._guid); });
        Require(removed._success && Count(removed, "asset.db_write_bytes") > 0u && !system.Database().Find(pending._guid) &&
                    Read(database).find(pending._guid.ToString()) == String::npos,
                "delete removes durable index membership and document");

        Write(database, Read(database) + "\n");
        Required(Measure("external DB modification", [&] { return editor.Save(input_guid); }));
        fs::remove(database);
        Required(Measure("external DB deletion", [&] { return editor.Save(input_guid); }));
        const auto moved_document = config._project_asset_root / "Moved.alasset";
        Write(moved_document, Read(moved_document) + "\n");
        Required(Measure("external document modification", [&] { return editor.Save(input_guid); }));
        const auto retry = editor.BeginEdit(input_guid);
        const auto retry_input = retry ? std::dynamic_pointer_cast<InputActionAsset>(retry->_working) : nullptr;
        Require(retry_input != nullptr, "begin real isolated authoring edit");
        retry_input->AddActionMap(InputActionMap("Retry"));
        const auto before_failure = Read(moved_document);
        const auto before_db_failure = Read(database);
        const auto before_revision = input.GetRevision();
        {
            LockedFile locked(moved_document);
            const auto failed = Measure("document write rejected", [&] { return editor.Save(*retry); });
            Require(!failed._success && Read(moved_document) == before_failure && Read(database) == before_db_failure &&
                        input.GetRevision() == before_revision && input.Resolve()->FindActionMap("Updated"),
                    "real file-access failure preserves document, index and published snapshot/revision");
        }
        Skipped("retry after document failure", database, [&] { return editor.Save(*retry); });
        Require(input.Resolve()->FindActionMap("Retry"), "real edit retry persists the working payload");
        const auto only_row = editor.Create("project://Unwritten.alasset", MakeInput("Unwritten"));
        Require(only_row._success && editor.SaveDatabase(EAssetDomain::kProject), "persist Create-only index row before owner destruction");
        Close();
        Open(config); // A new owner reconstructs proof from actual mounted DB and document headers, not old in-memory edits.
        auto &reopened = AssetSystem::Get();
        const auto reopened_record = reopened.Database().Find(input_guid);
        const auto reopened_input = reopened.LoadSnapshot<InputActionAsset>(input_guid);
        Require(reopened_record && reopened_record->_uri == "project://Moved.alasset" && reopened_input &&
                    reopened_input->FindActionMap("Retry") && !reopened.Database().Find(pending._guid),
                "new AssetSystem object reopens latest payload, moved GUID and deleted identity");
        Skipped("valid DB/document reopen", database, [&] { return reopened.Authoring().Save(input_guid); });
        Required(Measure("document-less row after reopen", [&]
        {
            return reopened.Authoring().CreateAndSave("project://Unwritten.alasset", MakeInput("NowDurable"), true)._success;
        }));

        const auto other_config = Config(root, "other_project");
        reopened.UnmountProject(root / "fallback");
        Require(!reopened.Database().Find(input_guid), "unmount resets project membership and durable proof owner");
        AssetSystemProjectMountConfig mount;
        mount._project_root = other_config._project_root;
        mount._project_asset_root = other_config._project_asset_root;
        mount._project_library_root = other_config._project_library_root;
        mount._project_database_path = other_config._project_database_path;
        mount._cache_root = other_config._cache_root;
        Require(reopened.MountProject(mount) == 0, "mount independent project through actual owner boundary");
        Required(Measure("same URI in different project", [&]
        {
            return reopened.Authoring().CreateAndSave("project://Moved.alasset", MakeInput("DifferentProject"))._success;
        }));
        reopened.UnmountProject(root / "fallback");
        mount._project_root = config._project_root;
        mount._project_asset_root = config._project_asset_root;
        mount._project_library_root = config._project_library_root;
        mount._project_database_path = config._project_database_path;
        mount._cache_root = config._cache_root;
        Require(reopened.MountProject(mount) == 0, "remount original project through actual owner boundary");
        const auto remounted_input = reopened.LoadSnapshot<InputActionAsset>(input_guid);
        Require(remounted_input && remounted_input->FindActionMap("Retry"),
                "remount restores original durable identity without cross-project proof");
        Skipped("valid remount", database, [&] { return reopened.Authoring().Save(input_guid); });

        // Force index participation, then reject publication only after the real document/index writes have happened.
        Write(database, Read(database) + "\n");
        const auto rollback_db = Read(database), rollback_document = Read(moved_document);
        const auto rollback_record = *reopened.Database().Find(input_guid);
        const auto rollback_edit = reopened.Authoring().EditState(input_guid);
        const auto retained = reopened.GetHandle<InputActionAsset>(input_guid).Resolve();
        PublicationFault fault;
        const auto rejected = Measure("publication rejected after real writes", [&]
        {
            return reopened.Authoring().CreateAndSave("project://Moved.alasset", MakeInput("MustRollback"), true)._success;
        }, PublicationFault::Checkpoint, &fault);
        Require(fault._triggered && !rejected._success && Count(rejected, "asset.db_write_bytes") > 0u &&
                    PhaseCount(rejected, "asset.write_document") == 1u && PhaseCount(rejected, "asset.commit_candidate") == 1u &&
                    Read(database) == rollback_db && Read(moved_document) == rollback_document &&
                    reopened.Database().Find(input_guid)->_uri == rollback_record._uri &&
                    reopened.Authoring().EditState(input_guid)._revision == rollback_edit._revision && retained->FindActionMap("Retry"),
                "real publication rejection rolls back already-written DB/document and retains catalog/edit/payload state");
        Close(); // Registry.Stop is a deliberately terminal lifecycle fault; do not revive a stopped registry in place.
        Open(config);
        auto &recovered = AssetSystem::Get();
        const auto recovered_input = recovered.LoadSnapshot<InputActionAsset>(input_guid);
        Require(recovered_input && recovered_input->FindActionMap("Retry") && !recovered_input->FindActionMap("MustRollback"),
                "new owner loads real restored bytes after publication failure");
        Skipped("proof reconstructed after rollback", database, [&] { return recovered.Authoring().Save(input_guid); });
        Close();
    }

    void CheckSavedAssetReuseObservation(const fs::path &root)
    {
        Write(root / "Engine/assetdb.alasset", "{\"assets\":[]}");
        const auto config = Config(root);
        Open(config);
        auto &system = AssetSystem::Get();
        auto &editor = system.Authoring();
        const String uri = "project://ReusableMaterial.alasset";
        const Path document = config._project_asset_root / "ReusableMaterial.alasset";
        const auto created = editor.CreateAndSave(uri, MakeRef<Render::Material>(nullptr, "Reusable CPU material"));
        Require(created._success, "reuse observation starts with an actual durable Material save");
        const auto handle = system.GetHandle<Render::Material>(created._guid);
        String saved_semantic;
        const auto saved_revision = handle.GetRevision();
        const auto database_bytes = Read(config._project_database_path), document_bytes = Read(document);
        const auto document_time = fs::last_write_time(document), database_time = fs::last_write_time(config._project_database_path);
        const auto observed = Measure("saved asset reuse observation", [&]
        {
            return editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), saved_revision, &saved_semantic);
        });
        Require(observed._success && !saved_semantic.empty() && PhaseCount(observed, "asset.save_candidate") == 0u &&
                    Count(observed, "asset.file_write.bytes") == 0u && Read(config._project_database_path) == database_bytes &&
                    Read(document) == document_bytes && fs::last_write_time(document) == document_time &&
                    fs::last_write_time(config._project_database_path) == database_time,
                "clean current durable material can be observed without saving or changing document/index bytes or times");
        String rejected_document = "must clear";
        Require(!editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), saved_revision + 1u, &rejected_document) &&
                    rejected_document.empty(), "reuse observation rejects a mismatched expected snapshot revision and clears output");
        Require(!editor.CanReuseSavedAsset(created._guid, "project://Other.alasset", Render::Material::StaticType(), saved_revision) &&
                    !editor.CanReuseSavedAsset(created._guid, uri, Render::Mesh::StaticType(), saved_revision),
                "reuse observation rejects URI and registered-type mismatches");
        const auto pending = editor.Create("project://PendingMaterial.alasset", MakeRef<Render::Material>(nullptr, "Unsaved CPU material"));
        Require(pending._success && !editor.CanReuseSavedAsset(pending._guid, "project://PendingMaterial.alasset", Render::Material::StaticType(),
                    system.GetHandle<Render::Material>(pending._guid).GetRevision()), "Create-only current identity is not a reusable durable asset");
        const auto edit = editor.BeginEdit(created._guid);
        const auto working = edit ? std::dynamic_pointer_cast<Render::Material>(edit->_working) : nullptr;
        Require(working != nullptr, "reuse fixture begins an actual Material authoring edit");
        working->SavedKeyworkds().insert("CPU_AUTHORING_EDIT");
        String edit_error;
        Require(editor.PublishEdit(*edit, edit_error) && editor.EditState(created._guid).IsDirty(), "actual authoring edit publishes a dirty current version");
        Require(!editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), saved_revision) &&
                    !editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), handle.GetRevision()),
                "both old expected revision and current unsaved dirty material reject reuse");
        Require(editor.Save(*edit) && editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), handle.GetRevision(), &saved_semantic),
                "saving the real authoring edit establishes a new reusable durable current version");

        // Public payload mutation can bypass authoring dirty/revision tracking. The plugin must compare these returned current semantics.
        auto mutable_snapshot = handle.ResolveMutableSnapshot();
        const auto unchanged_revision = handle.GetRevision();
        const auto durable_bytes = Read(document);
        mutable_snapshot->SavedKeyworkds().insert("CPU_UNTRACKED_MUTATION");
        String changed_semantic;
        Require(editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), unchanged_revision, &changed_semantic) &&
                    changed_semantic != saved_semantic && handle.GetRevision() == unchanged_revision && !editor.EditState(created._guid).IsDirty() &&
                    Read(document) == durable_bytes,
                "metadata-only current description exposes untracked material mutation without publishing or writing files");
        mutable_snapshot->SavedKeyworkds().erase("CPU_UNTRACKED_MUTATION");
        fs::rename(document, root / "missing-document.backup");
        Require(!editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), handle.GetRevision()),
                "missing durable document rejects reuse despite a live clean current snapshot");
        fs::rename(root / "missing-document.backup", document);
        Require(editor.Save(created._guid), "ordinary save can reestablish proof after document loss");
        Require(editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), handle.GetRevision()),
                "repaired saved document reestablishes reusable identity");
        Write(document, Read(document) + "\n");
        Require(!editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), handle.GetRevision()),
                "external document edit invalidates durable reuse proof");
        Require(editor.Save(created._guid), "ordinary save repairs proof after external document edit");
        Require(editor.Delete(created._guid) && mutable_snapshot &&
                    !editor.CanReuseSavedAsset(created._guid, uri, Render::Material::StaticType(), unchanged_revision),
                "asset deletion rejects reuse even while an old runtime snapshot is strongly retained by another owner");

        const auto mounted = editor.CreateAndSave(uri, MakeRef<Render::Material>(nullptr, "Before unmount"));
        Require(mounted._success, "mount-reset fixture has a fresh durable material identity");
        const auto mounted_revision = system.GetHandle<Render::Material>(mounted._guid).GetRevision();
        const auto mount_epoch = system.Storage().MountEpoch();
        Require(editor.CanReuseSavedAsset(mounted._guid, uri, Render::Material::StaticType(), mounted_revision), "fresh mounted material is reusable");
        system.UnmountProject(root / "fallback");
        Require(system.Storage().MountEpoch() != mount_epoch &&
                    !editor.CanReuseSavedAsset(mounted._guid, uri, Render::Material::StaticType(), mounted_revision),
                "unmount changes the storage identity and rejects old reusable project facts");
        Close();
    }

    void Report(const fs::path &root, const String &failure)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("status"); writer.String(failure.empty() ? "PASS" : "FAIL");
        writer.Key("failure"); writer.String(failure.c_str());
        writer.Key("scope"); writer.String("CPU real saves/index proof/rollback/reopen/mount reset and M4 saved-current reuse observation; no GPU acceptance");
        writer.Key("checks"); writer.StartArray();
        for (const auto &check : s_checks)
        {
            writer.StartObject();
            writer.Key("name"); writer.String(check._name.c_str());
            writer.Key("passed"); writer.Bool(check._passed);
            writer.EndObject();
        }
        writer.EndArray();
        writer.Key("measurements"); writer.StartArray();
        for (const auto &sample : s_measurements)
        {
            writer.StartObject();
            writer.Key("name"); writer.String(sample._name.c_str());
            writer.Key("success"); writer.Bool(sample._success);
            writer.Key("counters"); writer.StartObject();
            for (const auto &[name, count] : sample._counters)
            {
                writer.Key(name.c_str()); writer.Uint64(count);
            }
            writer.EndObject();
            writer.Key("phases"); writer.StartObject();
            for (const auto &[name, phase] : sample._phases)
            {
                writer.Key(name.c_str()); writer.StartObject();
                writer.Key("count"); writer.Uint64(phase._count);
                writer.Key("total_us"); writer.Uint64(phase._total_us);
                writer.Key("bytes"); writer.Uint64(phase._bytes);
                writer.EndObject();
            }
            writer.EndObject(); writer.EndObject();
        }
        writer.EndArray(); writer.EndObject();
        Write(root / "report.json", StringView(buffer.GetString(), buffer.GetSize()));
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
    Core::ThreadPool::Init(2u, "PersistedIndexCpu");
    String failure;
    try
    {
        Write(root / "Engine/assetdb.alasset", "{\"assets\":[]}");
        Run(root);
        CheckSavedAssetReuseObservation(root / "reuse-observation");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << '\n';
    }
    Close();
    Report(root, failure);
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    std::cout << "AssetPersistedIndexSmoke " << (failure.empty() ? "PASS " : "FAIL ") << s_checks.size() << " checks\n";
    return failure.empty() ? 0 : 1;
}
