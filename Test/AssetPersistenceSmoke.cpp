#include "Framework/Common/ThreadPool.h"
#include "Objects/Type.h"
#include "Objects/Object.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "AssetHandlerFixture.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetHandlers.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Mesh.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Interface/ImportSettings.h"
#include "Input/InputActionAsset.h"
#include "Project/ProjectTemplate.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"

#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

using Ailu::Render::Mesh;

namespace
{
    namespace fs = std::filesystem;
    using namespace Ailu;

    struct Check
    {
        String _name;
        bool _passed = false;
    };

    Vector<Check> s_checks;

    void Require(bool condition, const String &message)
    {
        s_checks.push_back({message, condition});
        if (!condition) throw std::runtime_error(message);
    }

    String Read(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot read fixture: " + path.string());
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    void Write(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output.good()) throw std::runtime_error("Cannot write fixture: " + path.string());
    }

    void WriteWav(const fs::path &path, u16 sample = 0u)
    {
        String bytes = "RIFF";
        auto append_u16 = [&bytes](u16 value)
        {
            bytes.push_back(static_cast<char>(value & 255u));
            bytes.push_back(static_cast<char>((value >> 8u) & 255u));
        };
        auto append_u32 = [&append_u16](u32 value)
        {
            append_u16(static_cast<u16>(value & 65535u));
            append_u16(static_cast<u16>(value >> 16u));
        };
        append_u32(44u);
        bytes += "WAVEfmt ";
        append_u32(16u);
        append_u16(1u); // PCM, mono, 8 kHz, 16-bit, four frames.
        append_u16(1u);
        append_u32(8000u);
        append_u32(16000u);
        append_u16(2u);
        append_u16(16u);
        bytes += "data";
        append_u32(8u);
        for (u32 frame = 0u; frame < 4u; ++frame) append_u16(sample);
        Write(path, bytes);
    }

    std::map<fs::path, String> Snapshot(const fs::path &root)
    {
        std::map<fs::path, String> files;
        for (const auto &entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file()) files.emplace(entry.path().lexically_relative(root), Read(entry.path()));
        return files;
    }

    class LockedFile
    {
    public:
        explicit LockedFile(const fs::path &path)
        {
            // Sharing reads keeps the oracle available, while disallowing both writes and rename/delete replacement.
            _handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (_handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot lock fixture: " + path.string());
        }
        ~LockedFile() { CloseHandle(_handle); }
        LockedFile(const LockedFile &) = delete;
        LockedFile &operator=(const LockedFile &) = delete;

    private:
        HANDLE _handle = INVALID_HANDLE_VALUE;
    };

    void InitializeResources(const fs::path &root, bool read_only = false, bool mount_editor = false)
    {
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._editor_root = root / "EditorRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = mount_editor;
        config._cpu_only = true;
        config._read_only = read_only;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only ResourceMgr initialized");
    }

    void ShutdownResources()
    {
        if (AssetSystem::TryGet() == nullptr) return;
        AssetSystem::Get().BeginShutdown();
        AssetSystem::Get().Drain();
        AssetSystem::Get().ReleaseRuntimeResources();
        AssetSystem::Shutdown();
    }

    Ref<InputActionAsset> MakeInput(const String &map_name)
    {
        auto input = MakeRef<InputActionAsset>("Input");
        input->AddActionMap(InputActionMap(map_name));
        return input;
    }

    void WriteInputDocument(const String &uri, const Guid &guid, EAssetDomain domain = EAssetDomain::kProject)
    {
        AssetRecord candidate;
        candidate._guid = guid;
        candidate._uri = uri;
        candidate._type = InputActionAsset::StaticType();
        candidate._domain = domain;
        InputActionAssetHandler typed_handler;
        IAssetHandler &handler = typed_handler;
        AssetSaveContext context;
        context._record = &candidate;
        context._snapshot = MakeInput("Imported");
        context._storage = &AssetSystem::Get().Storage();
        context._database = &AssetSystem::Get().Database();
        context._registry = &AssetSystem::Get().GetAssetRegistry();
        context._system_path = AssetSystem::GetResSysPath(uri);
        Require(Test::WriteFixtureDocument(context._system_path, handler.Save(context)), "existing unregistered Input document produced by the normal handler");
    }

    bool HasDependency(const Guid &owner, const Guid &target)
    {
        auto &resources = AssetSystem::Get();
        const auto dependencies = resources.GetAssetRegistry().GetDependencies(resources.GetHandle<Object>(owner));
        return std::any_of(dependencies.begin(), dependencies.end(), [&](const AssetDependency &dependency)
                           { return dependency._guid == target && dependency._type == EAssetDependencyType::kRuntime; });
    }

    void CheckReentrantDocumentReuse(AssetSystem &resources)
    {
        const String uri = "project://Imports/ReentrantInput.alasset";
        const Guid guid = Guid::Generate();
        WriteInputDocument(uri, guid);
        const auto original = resources.Authoring().RegisterDocument(uri, InputActionAsset::StaticType());
        Require(original._success && !resources.GetHandle<InputActionAsset>(guid).ResolveMutableSnapshot(), "document registration is metadata-only");
        const auto handle = resources.GetHandle<InputActionAsset>(guid);
        u32 notifications = 0u;
        bool coherent = false;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._asset._index != handle._index || event._asset._slot_generation != handle._slot_generation)
                return;
            ++notifications;
            coherent = resources.Database().Find(guid)->_uri == uri && handle.Resolve() != nullptr;
        });
        const auto reused = resources.Authoring().RegisterDocument(uri, InputActionAsset::StaticType());
        Require(reused._success && reused._reused && reused._guid == guid && notifications == 0u && !handle.Resolve(),
                "repeated metadata registration neither loads nor emits publication events");
        Require(resources.LoadSnapshot<InputActionAsset>(guid) != nullptr && notifications == 1u && coherent,
                "explicit load emits exactly one event after metadata and snapshot are queryable");
        resources.RemovePublishedListener(listener);
        resources.Unregister(guid);
        fs::remove(AssetSystem::GetResSysPath(uri));
        Require(resources.Authoring().SaveDatabase(EAssetDomain::kProject), "metadata reuse fixture cleans its persisted index");
    }

    void CheckAtlasSaveFailure(AssetSystem &resources)
    {
        const String uri = "project://Imports/AtlasSaveFailure.alasset";
        auto atlas = MakeRef<Render::SpriteAtlas>("Save failure atlas");
        auto first = MakeRef<Render::Sprite>("Saved sprite");
        atlas->Sprites().push_back(first);
        const auto created = resources.Authoring().CreateAndSave(uri, atlas);
        Require(created._success && !created._guid.IsEmpty(), "Atlas save failure fixture commits its original child");
        const Guid owner = created._guid, first_guid = resources.GetAssetGuid(first.get());
        const auto children = resources.Database().Children(owner);
        const u64 record_count = resources.AssetNum();
        const Path path = AssetSystem::GetResSysPath(uri);
        const String saved_document = Read(path);
        auto session = resources.Authoring().BeginEdit(owner);
        auto working = std::dynamic_pointer_cast<Render::SpriteAtlas>(session->_working);
        auto added = MakeRef<Render::Sprite>("Unsaved sprite");
        working->Sprites().push_back(added);
        const auto old_snapshot = resources.GetHandle<Render::SpriteAtlas>(owner).ResolveMutableSnapshot();
        {
            LockedFile locked_document(path);
            Require(!resources.Authoring().Save(*session) && resources.Database().Children(owner) == children &&
                        resources.AssetNum() == record_count && resources.GetAssetGuid(added.get()).IsEmpty() &&
                        resources.GetAssetGuid(first.get()) == first_guid && Read(path) == saved_document && session->_working == working && old_snapshot->Sprites().size() == 1u,
                    "failed Atlas document replacement preserves child metadata, payload reverse ownership and saved bytes");
        }
        Require(resources.Authoring().Save(*session) && resources.Database().Children(owner).size() == children.size() + 1u &&
                    resources.GetHandle<Render::SpriteAtlas>(owner).ResolveMutableSnapshot()->Sprites().size() == 2u &&
                    resources.Database().Find(first_guid).has_value() && old_snapshot->Sprites().size() == 1u,
                "Atlas save retry commits the new child only after the document write succeeds");
        const auto committed_children = resources.Database().Children(owner);
        const String committed_document = Read(path);
        working = std::dynamic_pointer_cast<Render::SpriteAtlas>(session->_working);
        working->Sprites().push_back(working->Sprites().front());
        Require(!resources.Authoring().Save(*session) && resources.Database().Children(owner) == committed_children &&
                    Read(path) == committed_document, "duplicate Atlas child identity fails before changing the document or catalog");
        working->Sprites().pop_back();
        session.reset();
        resources.Unregister(created._guid);
        Require(!resources.Database().Find(owner), "Atlas fixture releases its edit-session demand and unregisters metadata before deleting its document");
        fs::remove(path);
        Require(resources.Authoring().SaveDatabase(EAssetDomain::kProject), "Atlas save failure fixture cleans its persisted index");
    }

    void WriteReport(const fs::path &path, const std::map<String, Guid> &identities, const String &failure)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("passed"); writer.Bool(failure.empty());
        writer.Key("failure"); writer.String(failure.c_str());
        writer.Key("mode"); writer.String("CPU-only generic persistence; no GPU, Editor GUI or script execution");
        writer.Key("checks"); writer.StartArray();
        for (const auto &check : s_checks)
        {
            writer.StartObject();
            writer.Key("name"); writer.String(check._name.c_str());
            writer.Key("passed"); writer.Bool(check._passed);
            writer.EndObject();
        }
        writer.EndArray();
        writer.Key("asset_guids"); writer.StartObject();
        for (const auto &[uri, guid] : identities)
        {
            writer.Key(uri.c_str()); writer.String(guid.ToString().c_str());
        }
        writer.EndObject(); writer.EndObject();
        Write(path, String(buffer.GetString(), buffer.GetSize()));
    }
}

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    if (argc != 3)
    {
        std::cerr << "usage: AssetPersistenceSmoke <new-artifact-directory> <template-root>\n";
        return 2;
    }
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    const fs::path template_root = fs::absolute(argv[2]).lexically_normal();
    if (fs::exists(root) || !root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/")) return 2;
    fs::create_directories(root / "EngineRes");
    fs::current_path(root);
    Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
    const fs::path project_root = root / "project";
    const fs::path database = project_root / "Library/AssetDatabase.json";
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
        Require(project._succeeded, "Empty project created through the public template API");
        fs::create_directories(project_root / "Library");
        fs::create_directories(project_root / "Assets/Imports");
        fs::create_directories(project_root / "Assets/Scripts");
        Write(project_root / "Assets/Scripts/Controller.lua", "local script = {}\nreturn script\n");
        InitializeResources(root);
        auto &resources = AssetSystem::Get();
        Require(resources.Authoring().SaveDatabase(EAssetDomain::kProject), "project index initialized through public resource API");
        CheckReentrantDocumentReuse(resources);
        CheckAtlasSaveFailure(resources);

        for (const char *uri : {"project://NUL.alasset", "project://CON/Child.alasset", "engine://Wrong.alasset", "project://../Escape.alasset"})
        {
            const auto before = Snapshot(project_root);
            const auto rejected = resources.Authoring().CreateAndSave(uri, MakeInput("Invalid"));
            Require(!rejected._success && !rejected._code.empty() && Snapshot(project_root) == before,
                    String("generic path rejection preserves the project: ") + uri);
        }

        const std::map<String, Ref<Object>> objects = {
            {"project://Widgets/HUD.alasset", MakeRef<WidgetAsset>("HUD")},
            {"project://Input/Controls.alasset", MakeInput("Gameplay")},
            {"project://Scripts/Controller.alasset", MakeRef<ScriptAsset>("project://Scripts/Controller.lua")}};
        for (const auto &[uri, object] : objects)
        {
            const auto created = resources.Authoring().CreateAndSave(uri, object);
            Require(created._success && !created._guid.IsEmpty() && !created._reused && fs::is_regular_file(AssetSystem::GetResSysPath(uri)),
                    "generic create saves and registers: " + uri);
            identities.emplace(uri, created._guid);
            Require(resources.Database().Find(uri)->_guid == created._guid && resources.GuidToAssetPath(created._guid) == uri,
                    "generic create publishes one stable owner: " + uri);
            const auto before_repeat = Snapshot(project_root);
            const auto repeated = resources.Authoring().CreateAndSave(uri, object);
            Require(!repeated._success && Snapshot(project_root) == before_repeat && resources.Database().Find(uri)->_guid == identities.at(uri),
                    "generic create rejects an existing URI without overwriting: " + uri);
        }

        const String input_uri = "project://Input/Controls.alasset";
        const fs::path input_path = AssetSystem::GetResSysPath(input_uri);
        String crlf_document;
        for (const char character : Read(input_path))
        {
            if (character == '\n')
            {
                crlf_document += '\r';
            }
            crlf_document += character;
        }
        Write(input_path, crlf_document);
        Require(!crlf_document.empty() && crlf_document.back() == '}' && crlf_document.find("\r\n") != String::npos,
                "rollback fixture has CRLF bytes without an EOF newline");
        {
            const Guid moving = resources.Database().Find(input_uri)->_guid;
            const auto handle = resources.GetHandle<InputActionAsset>(moving);
            const auto snapshot = handle.Resolve();
            const auto revision = handle.GetRevision();
            const auto edit_revision = resources.Authoring().MarkModified(moving);
            const Guid guid = moving;
            const auto before_move_failure = Snapshot(project_root);
            {
                LockedFile locked_document(input_path);
                Require(!resources.Authoring().Rename(moving, "Locked") && Snapshot(project_root) == before_move_failure && handle.Resolve() == snapshot,
                        "locked source file prevents rename without changing bytes or snapshot");
            }
            {
                LockedFile locked_database(database);
                Require(!resources.Authoring().Rename(moving, "DatabaseLocked") && Snapshot(project_root) == before_move_failure &&
                            resources.GuidToAssetPath(guid) == input_uri && handle.GetRevision() == revision,
                        "rename database failure restores original document bytes, URI and runtime revision");
            }
            Require(!resources.Authoring().Move(moving, "project://Widgets/HUD.alasset") &&
                        !resources.Authoring().Move(moving, "project://../../Escape.alasset") &&
                        !resources.Authoring().Move(moving, "project://MissingDirectory/Controls.alasset") &&
                        Snapshot(project_root) == before_move_failure,
                    "move rejects collisions, traversal and unavailable target directories without mutations");
            const String renamed_uri = "project://Input/重命名_😀.alasset";
            Require(resources.Authoring().Rename(moving, "重命名_😀") && resources.Database().Find(renamed_uri)->_guid == moving && !fs::exists(input_path),
                    "Unicode rename commits file and catalog together");
            fs::create_directories(project_root / L"Assets/移动_😀");
            const String moved_uri = "project://移动_😀/重命名_😀.alasset";
            Require(resources.Authoring().Move(moving, moved_uri) && handle.Resolve() == snapshot && handle.GetRevision() == revision &&
                        moving == guid && resources.Authoring().EditState(moving)._revision == edit_revision && resources.Authoring().EditState(moving).IsDirty() &&
                        fs::is_regular_file(AssetSystem::GetResSysPath(moved_uri)),
                    "move retains GUID, handle generation, published snapshot, revision and unsaved edit revision");
            Require(resources.Authoring().Move(moving, input_uri), "restore original identity path through the same filesystem transaction");
            resources.Authoring().RestoreRevision(moving, 0u);
        }
        {
            const String old_prefix = "project://FolderMove/";
            const String new_prefix = "project://目录重命名_😀/";
            fs::create_directories(project_root / "Assets/FolderMove");
            Write(project_root / "Assets/FolderMove/Shared.lua", "local script = {}\nreturn script\n");
            const auto first = resources.Authoring().CreateAndSave(old_prefix + "First.alasset", MakeInput("FolderInput"));
            const auto script_object = MakeRef<ScriptAsset>(old_prefix + "Shared.lua");
            const auto script = resources.Authoring().CreateAndSave(old_prefix + "Script.alasset", script_object);
            const auto outside_object = MakeRef<ScriptAsset>(old_prefix + "Shared.lua");
            const auto outside = resources.Authoring().CreateAndSave("project://Scripts/OutsideAlias.alasset", outside_object);
            Require(first._success && script._success && outside._success,
                    "directory transaction fixture has two assets and a shared external source reference");
            const auto first_handle = resources.GetHandle<InputActionAsset>(first._guid);
            const auto first_snapshot = first_handle.Resolve();
            const auto first_revision = first_handle.GetRevision();
            const auto before_directory_failure = Snapshot(project_root);
            {
                LockedFile locked_database(database);
                Require(!resources.Authoring().MoveDirectory("project://FolderMove", "project://目录重命名_😀") &&
                            Snapshot(project_root) == before_directory_failure && script_object->SourceFile() == old_prefix + "Shared.lua" &&
                            outside_object->SourceFile() == old_prefix + "Shared.lua" && first_handle.Resolve() == first_snapshot,
                        "directory database failure restores every document, shared source locator and catalog path");
            }
            Require(resources.Authoring().MoveDirectory("project://FolderMove", "project://目录重命名_😀") &&
                        resources.Database().Find(new_prefix + "First.alasset")->_guid == first._guid && first_handle.Resolve() == first_snapshot &&
                        first_handle.GetRevision() == first_revision && script_object->SourceFile() == old_prefix + "Shared.lua" &&
                        outside_object->SourceFile() == old_prefix + "Shared.lua" &&
                        resources.GetHandle<ScriptAsset>(script._guid).ResolveMutableSnapshot()->SourceFile() == new_prefix + "Shared.lua" &&
                        resources.GetHandle<ScriptAsset>(outside._guid).ResolveMutableSnapshot()->SourceFile() == new_prefix + "Shared.lua" &&
                        resources.GetHandle<ScriptAsset>(script._guid).ResolveMutableSnapshot() != script_object && resources.GetHandle<ScriptAsset>(outside._guid).ResolveMutableSnapshot() != outside_object &&
                        fs::is_regular_file(project_root / L"Assets/目录重命名_😀/Shared.lua"),
                    "directory move preserves exact old snapshots and publishes updated internal/external source locators");
            Require(resources.Authoring().Save(outside._guid) && Read(project_root / "Assets/Scripts/OutsideAlias.alasset").find(new_prefix) != String::npos,
                    "saving a moved cross-directory source preserves the explicit URI");
            const auto before_referenced_delete = Snapshot(project_root);
            Require(!resources.Authoring().DeleteDirectory("project://目录重命名_😀") && Snapshot(project_root) == before_referenced_delete,
                    "directory deletion refuses sources still referenced by an outside asset");
            {
                LockedFile locked_database(database);
                Require(!resources.Authoring().Delete(outside._guid) && Snapshot(project_root) == before_referenced_delete &&
                            resources.Database().Find("project://Scripts/OutsideAlias.alasset")->_guid == outside._guid,
                        "delete database failure restores staged files and does not unregister identity");
            }
            Require(resources.Authoring().Delete(outside._guid) && resources.Authoring().DeleteDirectory("project://目录重命名_😀") &&
                        !first_handle.IsValid() && first_snapshot && !fs::exists(project_root / L"Assets/目录重命名_😀"),
                    "authoring delete removes the requested directory only after index commit; external old snapshots remain owned");
        }
        {
            const Guid durable_guid = Guid::Generate();
            const String durable_uri = "project://Imports/Durable.alasset";
            const fs::path durable_path = AssetSystem::GetResSysPath(durable_uri);
            const fs::path sidecar_path = AssetSystem::GetResSysPath(durable_uri + ".almesh");
            Write(durable_path, "{\"_header\":{\"_guid\":\"" + durable_guid.ToString() +
                "\",\"_asset_type\":\"Ailu::Render::Mesh\",\"_asset_name\":\"Durable\",\"_dependencies\":[]}," +
                "\"_file\":\"Durable.alasset.almesh\",\"_material_identity_version\":1,\"_embedded_materials\":[]}");
            Write(sidecar_path, "durable-sidecar-payload");
            const u64 handler_count = resources.HandlerLoadCount();
            const auto durable_result = resources.Authoring().RegisterDocument(durable_uri, Render::Mesh::StaticType());
            const Guid durable = durable_result._guid;
            Require(durable_result._success && !resources.GetHandle<Render::Mesh>(durable).ResolveMutableSnapshot() && resources.HandlerLoadCount() == handler_count,
                    "durable native mesh metadata registers without loading the mesh payload");
            const auto before_sidecar_failure = Snapshot(project_root);
            {
                LockedFile locked_sidecar(sidecar_path);
                Require(!resources.Authoring().Rename(durable, "Native_😀") && Snapshot(project_root) == before_sidecar_failure,
                        "locked durable sidecar rolls back the document move and identity");
            }
            const String moved_durable_uri = "project://Imports/Native_😀.alasset";
            Require(resources.Authoring().Rename(durable, "Native_😀") && !fs::exists(sidecar_path) &&
                        Read(AssetSystem::GetResSysPath(moved_durable_uri + ".almesh")) == "durable-sidecar-payload" &&
                        durable == durable_guid,
                    "durable sidecar moves with its document and retains bytes and GUID");
            Require(resources.Authoring().Delete(durable) && !fs::exists(AssetSystem::GetResSysPath(moved_durable_uri)) &&
                        !fs::exists(AssetSystem::GetResSysPath(moved_durable_uri + ".almesh")),
                    "delete cleans an explicitly owned, unshared durable sidecar");
        }
        {
            const auto batch_a = resources.Authoring().CreateAndSave("project://Imports/BatchA.alasset", MakeInput("BatchA"));
            const auto batch_b = resources.Authoring().CreateAndSave("project://Imports/BatchB.alasset", MakeInput("BatchB"));
            const Guid batch_mesh_guid = Guid::Generate();
            const String batch_mesh_uri = "project://Imports/BatchMesh.alasset";
            const fs::path batch_mesh_path = AssetSystem::GetResSysPath(batch_mesh_uri);
            const fs::path batch_mesh_sidecar = AssetSystem::GetResSysPath(batch_mesh_uri + ".almesh");
            Write(batch_mesh_path, "{\"_header\":{\"_guid\":\"" + batch_mesh_guid.ToString() +
                "\",\"_asset_type\":\"Ailu::Render::Mesh\",\"_asset_name\":\"BatchMesh\",\"_dependencies\":[]}," +
                "\"_file\":\"BatchMesh.alasset.almesh\",\"_material_identity_version\":1,\"_embedded_materials\":[]}");
            Write(batch_mesh_sidecar, "batch-sidecar");
            const auto batch_mesh = resources.Authoring().RegisterDocument(batch_mesh_uri, Render::Mesh::StaticType());

            const Guid shared_mesh_a_guid = Guid::Generate();
            const String shared_mesh_a_uri = "project://Imports/SharedMeshA.alasset";
            const fs::path shared_mesh_a_path = AssetSystem::GetResSysPath(shared_mesh_a_uri);
            const fs::path shared_mesh_sidecar = AssetSystem::GetResSysPath(shared_mesh_a_uri + ".almesh");
            Write(shared_mesh_a_path, "{\"_header\":{\"_guid\":\"" + shared_mesh_a_guid.ToString() +
                "\",\"_asset_type\":\"Ailu::Render::Mesh\",\"_asset_name\":\"SharedMeshA\",\"_dependencies\":[]}," +
                "\"_file\":\"SharedMeshA.alasset.almesh\",\"_material_identity_version\":1,\"_embedded_materials\":[]}");
            Write(shared_mesh_sidecar, "shared-sidecar");
            const auto shared_mesh_a = resources.Authoring().RegisterDocument(shared_mesh_a_uri, Render::Mesh::StaticType());

            const Guid shared_mesh_b_guid = Guid::Generate();
            const String shared_mesh_b_uri = "project://Imports/SharedMeshB.alasset";
            Write(AssetSystem::GetResSysPath(shared_mesh_b_uri), "{\"_header\":{\"_guid\":\"" + shared_mesh_b_guid.ToString() +
                "\",\"_asset_type\":\"Ailu::Render::Mesh\",\"_asset_name\":\"SharedMeshB\",\"_dependencies\":[]}," +
                "\"_file\":\"SharedMeshA.alasset.almesh\",\"_material_identity_version\":1,\"_embedded_materials\":[]}");
            const auto shared_mesh_b = resources.Authoring().RegisterDocument(shared_mesh_b_uri, Render::Mesh::StaticType());

            Require(batch_a._success && batch_b._success && batch_mesh._success && shared_mesh_a._success && shared_mesh_b._success,
                    "batch delete fixture creates inputs and durable/shared mesh documents");
            const Vector<Guid> batch_guids{batch_a._guid, batch_b._guid, batch_mesh._guid, shared_mesh_a._guid};
            const auto before_batch_failure = Snapshot(project_root);
            {
                LockedFile locked_database(database);
                Require(!resources.Authoring().Delete(batch_guids) && Snapshot(project_root) == before_batch_failure &&
                            resources.Database().Find(batch_a._guid).has_value() &&
                            resources.Database().Find(batch_mesh._guid).has_value(),
                        "batch delete database failure restores all staged documents and sidecars");
            }
            Require(resources.Authoring().Delete(batch_guids) && !resources.Database().Find(batch_a._guid) &&
                        !resources.Database().Find(batch_b._guid) && !resources.Database().Find(batch_mesh._guid) &&
                        !resources.Database().Find(shared_mesh_a._guid) &&
                        !fs::exists(AssetSystem::GetResSysPath("project://Imports/BatchA.alasset")) &&
                        !fs::exists(AssetSystem::GetResSysPath("project://Imports/BatchB.alasset")) &&
                        !fs::exists(batch_mesh_path) && !fs::exists(batch_mesh_sidecar) &&
                        !fs::exists(shared_mesh_a_path) && fs::exists(shared_mesh_sidecar) &&
                        resources.Authoring().Delete(shared_mesh_b._guid) &&
                        !fs::exists(AssetSystem::GetResSysPath(shared_mesh_b_uri)),
                    "batch delete removes selected documents and unshared sidecars while preserving shared sidecars");
            fs::remove(shared_mesh_sidecar);
        }
        {
            const fs::path ddc_root = root / "DdcIndexSmoke";
            DerivedDataCache ddc(ddc_root.wstring());
            AssetArtifactKey key;
            key._source_hash = 0x1122334455667788ull;
            key._importer_version = 1u;
            key._artifact_version = kTextureArtifactVersion;
            AssetArtifactWriter writer;
            const Vector<u8> payload{1u, 2u, 3u, 4u};
            writer.AddSection(1u, payload, static_cast<u32>(payload.size()), sizeof(u8));
            Vector<u8> bytes;
            Require(writer.Serialize(EAssetArtifactType::kTexture, kTextureArtifactVersion, key, bytes),
                    "DDC batch delete fixture serializes artifact");
            const Guid guid_a = Guid::Generate();
            const Guid guid_b = Guid::Generate();
            const Guid guid_keep = Guid::Generate();
            Require(ddc.Store(guid_a, key, bytes) && ddc.Store(guid_b, key, bytes) && ddc.Store(guid_keep, key, bytes),
                    "DDC batch delete fixture stores three artifacts");
            const Vector<Guid> remove_first{guid_a, guid_b};
            Require(ddc.RemoveArtifacts(remove_first) && !fs::exists(ddc.GetArtifactPath(guid_a, key)) &&
                        !fs::exists(ddc.GetArtifactPath(guid_b, key)) && fs::exists(ddc.GetArtifactPath(guid_keep, key)),
                    "DDC RemoveArtifacts batch removes targeted artifacts via lazy index while keeping others");
            Require(ddc.RemoveOrphanArtifacts(Vector<Guid>{guid_keep}) && fs::exists(ddc.GetArtifactPath(guid_keep, key)) &&
                        ddc.Store(guid_a, key, bytes) && fs::exists(ddc.GetArtifactPath(guid_a, key)) &&
                        ddc.RemoveArtifacts(guid_a) && !fs::exists(ddc.GetArtifactPath(guid_a, key)) &&
                        fs::exists(ddc.GetArtifactPath(guid_keep, key)),
                    "DDC index remains synchronized across RemoveOrphanArtifacts, Store and RemoveArtifacts");
        }
        const auto before_type_conflict = Snapshot(project_root);
        Require(!resources.Authoring().CreateAndSave(input_uri, MakeRef<WidgetAsset>("Wrong type"))._success &&
                    Snapshot(project_root) == before_type_conflict, "different asset type cannot replace an occupied URI");
        Require(!resources.Authoring().RegisterDocument(input_uri, WidgetAsset::StaticType())._success &&
                    Snapshot(project_root) == before_type_conflict, "register validates the expected asset type");

        const String imported_uri = "project://Imports/ExistingInput.alasset";
        const Guid imported_guid = Guid::Generate();
        WriteInputDocument(imported_uri, imported_guid);
        const String imported_bytes = Read(AssetSystem::GetResSysPath(imported_uri));
        Require(!resources.Database().Find(imported_uri), "existing Input document begins unregistered");
        const auto before_existing_file = Snapshot(project_root);
        Require(!resources.Authoring().CreateAndSave(imported_uri, MakeInput("Replacement"))._success &&
                    Snapshot(project_root) == before_existing_file, "new creation cannot overwrite an existing unregistered document");
        const auto registered = resources.Authoring().RegisterDocument(imported_uri, InputActionAsset::StaticType());
        Require(registered._success && !registered._guid.IsEmpty() && registered._guid == imported_guid &&
                    Read(AssetSystem::GetResSysPath(imported_uri)) == imported_bytes, "non-Widget registration preserves original GUID and document");
        identities.emplace(imported_uri, imported_guid);
        const auto registered_again = resources.Authoring().RegisterDocument(imported_uri, InputActionAsset::StaticType());
        Require(registered_again._success && registered_again._reused && registered_again._guid == registered._guid,
                "repeated document registration reuses the same owner");
        const String conflict_uri = "project://Imports/ConflictingGuid.alasset";
        WriteInputDocument(conflict_uri, imported_guid);
        const auto before_guid_conflict = Snapshot(project_root);
        Require(!resources.Authoring().RegisterDocument(conflict_uri, InputActionAsset::StaticType())._success &&
                    !resources.Database().Find(conflict_uri) && Snapshot(project_root) == before_guid_conflict,
                "cross-path GUID conflict is rejected without changing the document or index");

        const String retry_uri = "project://Input/Retry.alasset";
        const auto before_database_failure = Snapshot(project_root);
        const u64 count_before_database_failure = resources.AssetNum();
        {
            LockedFile lock(database);
            const auto rejected = resources.Authoring().CreateAndSave(retry_uri, MakeInput("Retry"));
            Require(!rejected._success && !resources.Database().Find(retry_uri) && resources.AssetNum() == count_before_database_failure,
                    "locked database prevents publication of a new candidate");
            Require(Snapshot(project_root) == before_database_failure, "failed database commit restores all original bytes and removes temporary files");
        }
        const auto retried = resources.Authoring().CreateAndSave(retry_uri, MakeInput("Retry"));
        Require(retried._success && !retried._guid.IsEmpty(), "new asset can retry after database write access returns");
        identities.emplace(retry_uri, retried._guid);

        const String register_retry_uri = "project://Imports/RegisterRetry.alasset";
        const Guid register_retry_guid = Guid::Generate();
        WriteInputDocument(register_retry_uri, register_retry_guid);
        const auto before_registration_failure = Snapshot(project_root);
        {
            LockedFile lock(database);
            Require(!resources.Authoring().RegisterDocument(register_retry_uri)._success && !resources.Database().Find(register_retry_uri) &&
                        Snapshot(project_root) == before_registration_failure, "registration database failure preserves source file and live index");
        }
        const auto register_retry = resources.Authoring().RegisterDocument(register_retry_uri);
        Require(register_retry._success && register_retry._guid == register_retry_guid, "registration retries without changing GUID");
        identities.emplace(register_retry_uri, register_retry_guid);

        const Guid input_guid = resources.Database().Find(input_uri)->_guid;
        auto input = resources.Authoring().BeginEdit(input_guid);
        std::dynamic_pointer_cast<InputActionAsset>(input->_working)->GetActionMaps().front().SetName("Updated");
        const auto before_save_failure = Snapshot(project_root);
        {
            LockedFile lock(input_path);
            Require(!resources.Authoring().Save(*input) && input->_working != input->_snapshot &&
                        resources.GetHandle<InputActionAsset>(input_guid).ResolveMutableSnapshot()->FindActionMap("Updated") == nullptr, "locked document save fails and leaves the asset dirty");
            Require(Snapshot(project_root) == before_save_failure, "failed save preserves original document and cleans temporary files");
        }
        const bool input_saved = resources.Authoring().Save(*input);
        const auto input_saved_revision = input->_edit_revision;
        input.reset(); // Release the clean edit session before requesting a normal reload of its saved owner.
        Require(input_saved && input_saved_revision == resources.Authoring().EditState(input_guid)._saved_revision && resources.ReloadAsset(input_guid) &&
                    resources.GetHandle<InputActionAsset>(input_guid).ResolveMutableSnapshot().get()->FindActionMap("Updated") != nullptr, "save retry persists the changed Input document with stable owner");

        const auto pending = resources.Authoring().Create(input_uri, MakeInput("PendingRetry"), true);
        Require(pending._success && pending._guid == identities.at(input_uri), "legacy overwrite preserves its existing asset identity");
        const auto before_pending_failure = Snapshot(project_root);
        {
            LockedFile lock(input_path);
            Require(!resources.Authoring().SaveAllUnsaved(), "legacy pending save propagates a document failure");
            Require(Snapshot(project_root) == before_pending_failure, "failed pending save preserves all project files");
        }
        Require(resources.Authoring().SaveAllUnsaved() && resources.ReloadAsset(pending._guid) &&
                    resources.GetHandle<InputActionAsset>(pending._guid).ResolveMutableSnapshot().get()->FindActionMap("PendingRetry") != nullptr, "legacy pending save remains retryable after failure");
        const String discarded_uri = "project://Input/DiscardedPending.alasset";
        const auto discarded = resources.Authoring().Create(discarded_uri, MakeInput("Discarded"), false);
        Require(discarded._success, "legacy creation can enqueue a pending asset");
        resources.Unregister(discarded._guid, true); // This fixture explicitly discards its unsaved pending publication.
        Require(resources.Authoring().SaveAllUnsaved() && !fs::exists(AssetSystem::GetResSysPath(discarded_uri)),
                "unregister removes pending raw pointers without saving a deleted owner");
        resources.Finalize();
        Require(!resources.Database().Find(discarded_uri), "Finalize does not resurrect or access an unregistered pending asset");

        const Guid texture_guid = Guid::Generate();
        auto sprite = MakeRef<Render::Sprite>("Dependency metadata");
        sprite->SetTexture(texture_guid, {});
        const String sprite_uri = "project://Sprites/Dependency.alasset";
        const auto sprite_result = resources.Authoring().CreateAndSave(sprite_uri, sprite);
        Require(sprite_result._success && !sprite_result._guid.IsEmpty(), "Sprite uses the same generic creation path without a GPU");
        const Guid sprite_guid = sprite_result._guid;
        identities.emplace(sprite_uri, sprite_guid);
        Require(HasDependency(sprite_guid, texture_guid), "generic publication installs persisted handler dependencies in AssetRegistry");

        const fs::path source_root = root / "ImportSources";
        const fs::path audio_root = project_root / "Assets/Audio";
        fs::create_directories(source_root);
        fs::create_directories(audio_root);
        const fs::path audio_source = source_root / "Tone.wav";
        const fs::path copied_audio = audio_root / "Tone.wav";
        const String audio_uri = "project://Audio/Tone.alasset";
        WriteWav(audio_source);
        const auto imported_audio = resources.Authoring().Import(audio_source, audio_root);
        const auto audio_entry = resources.Database().Find(audio_uri);
        Require(imported_audio && audio_entry && audio_entry->_type == AudioClip::StaticType(),
                "single-output WAV import commits a registered AudioClip without an AudioDevice");
        const Guid audio_guid = audio_entry->_guid;
        identities.emplace(audio_uri, audio_guid);
        auto *audio_clip = resources.GetHandle<AudioClip>(audio_entry->_guid).ResolveMutableSnapshot().get();
        Require(audio_clip && audio_entry->_source_reference == "Tone.wav" &&
                    fs::equivalent(PathUtils::FromUtf8(audio_clip->_runtime_path), copied_audio) && Read(copied_audio) == Read(audio_source),
                "Audio import persists source metadata before publishing the candidate");
        resources.Authoring().SetImportSetting(audio_uri, ImportSetting("preserve_existing_import_metadata"));
        const auto before_duplicate_import = Snapshot(project_root);
        WriteWav(audio_source, 123u);
        Require(!resources.Authoring().Import(audio_source, audio_root, ImportSetting("must_not_replace_metadata")) &&
                    resources.Database().Find(audio_uri)->_guid == audio_guid && Snapshot(project_root) == before_duplicate_import &&
                    resources.Authoring().GetImportSetting(audio_uri)->_name_id == "preserve_existing_import_metadata",
                "duplicate import rejects before overwriting the source sidecar, owner or import metadata");

        const fs::path retry_audio_source = source_root / "RetryTone.wav";
        const fs::path retry_audio_copy = audio_root / "RetryTone.wav";
        const String retry_audio_uri = "project://Audio/RetryTone.alasset";
        WriteWav(retry_audio_source, 456u);
        const auto before_audio_import_failure = Snapshot(project_root);
        const String database_before_audio_failure = Read(database);
        const u64 owners_before_audio_failure = resources.AssetNum();
        {
            LockedFile lock(database);
            Require(!resources.Authoring().Import(retry_audio_source, audio_root) && !resources.Database().Find(retry_audio_uri) &&
                        resources.AssetNum() == owners_before_audio_failure && !fs::exists(AssetSystem::GetResSysPath(retry_audio_uri)) &&
                        Read(database) == database_before_audio_failure,
                    "failed Audio import keeps the old index and leaves no registered owner or asset document");
        }
        // Source copying precedes document/index commit and is explicitly outside the single-file atomicity guarantee.
        Require(fs::is_regular_file(retry_audio_copy) && Read(retry_audio_copy) == Read(retry_audio_source),
                "failed import may retain its copied source sidecar without claiming a committed asset");
        auto after_audio_import_failure = Snapshot(project_root);
        after_audio_import_failure.erase(fs::path("Assets") / "Audio" / "RetryTone.wav");
        Require(after_audio_import_failure == before_audio_import_failure, "failed Audio import cleans candidate document/index temporary files");
        Require(resources.Authoring().Import(retry_audio_source, audio_root) != nullptr && resources.Database().Find(retry_audio_uri).has_value(),
                "Audio import retries successfully after database access returns");
        identities.emplace(retry_audio_uri, resources.Database().Find(retry_audio_uri)->_guid);
        ShutdownResources();
        InitializeResources(root);
        for (const auto &[uri, guid] : identities)
        {
            const auto entry = AssetSystem::Get().Database().Find(uri);
            Require(entry && entry->_guid == guid && AssetSystem::Get().GuidToAssetPath(guid) == uri,
                    "restart resolves the same URI/GUID owner: " + uri);
        }
        Require(AssetSystem::Get().LoadSnapshot<WidgetAsset>("project://Widgets/HUD.alasset") != nullptr, "reopened Widget loads through its normal handler");
        auto reopened_input = AssetSystem::Get().LoadSnapshot<InputActionAsset>(input_uri);
        Require(reopened_input && reopened_input->FindActionMap("PendingRetry"), "reopened Input retains the last successful pending save");
        auto reopened_script = AssetSystem::Get().LoadSnapshot<ScriptAsset>("project://Scripts/Controller.alasset");
        Require(reopened_script && reopened_script->SourceFile() == "project://Scripts/Controller.lua",
                "Script source reference survives generic save/restart");
        Require(AssetSystem::Get().LoadSnapshot<Render::Sprite>(sprite_uri) != nullptr && HasDependency(sprite_guid, texture_guid),
                "reopened Sprite retains its unresolved dependency metadata without forcing texture loading success");
        const auto reopened_audio = AssetSystem::Get().LoadSnapshot<AudioClip>(audio_uri);
        Require(reopened_audio && AssetSystem::Get().Database().Find(audio_uri)->_guid == audio_guid &&
                    AssetSystem::Get().Database().Find(audio_uri)->_source_reference == "Tone.wav" &&
                    fs::equivalent(PathUtils::FromUtf8(reopened_audio->_runtime_path), copied_audio),
                "reopened imported AudioClip retains its GUID and original runtime source path; decoding/playback are not exercised");
        ShutdownResources();
        fs::create_directories(root / "EditorRes");
        Write(root / "EditorRes/assetdb.alasset", "{\"assets\":[]}");
        InitializeResources(root, true, true);
        for (const auto &[domain, uri] : std::map<EAssetDomain, String>{
                 {EAssetDomain::kEngine, "engine://ReadOnly.alasset"},
                 {EAssetDomain::kEditor, "editor://ReadOnly.alasset"},
                 {EAssetDomain::kProject, input_uri}})
        {
            auto &read_only_resources = AssetSystem::Get();
            Guid asset;
            if (domain == EAssetDomain::kProject)
            {
                Require(read_only_resources.LoadSnapshot<InputActionAsset>(uri) != nullptr, "read-only project payload loads without authoring writes");
                asset = read_only_resources.Database().Find(uri)->_guid;
            }
            else
            {
                const Guid guid = Guid::Generate();
                // Fixture serialization deliberately bypasses the authoring facade under test.
                WriteInputDocument(uri, guid, domain);
                Require(read_only_resources.LoadSnapshot<InputActionAsset>(uri) != nullptr, "readonly fixture runtime load needs no authoring write");
                asset = guid;
            }
            Require(!asset.IsEmpty() && read_only_resources.Storage().IsReadOnly(domain), "read-only fixture has a registered loaded payload: " + uri);
            read_only_resources.Authoring().MarkModified(asset);
            const auto before_record = *read_only_resources.Database().Find(asset);
            const auto before_edit = read_only_resources.Authoring().EditState(asset);
            const auto handle = read_only_resources.GetHandle<InputActionAsset>(asset);
            const auto before_published = handle.Resolve();
            const auto before_revision = handle.GetRevision();
            const Path snapshot_root = domain == EAssetDomain::kProject ? project_root : read_only_resources.Storage().Root(domain);
            const auto before_files = Snapshot(snapshot_root);
            Require(!read_only_resources.Authoring().Save(asset) && !read_only_resources.Authoring().SaveDatabase(domain) && Snapshot(snapshot_root) == before_files,
                    "production save and index save reject read-only domain without changing disk bytes: " + uri);
            const auto after_record = *read_only_resources.Database().Find(asset);
            const auto after_edit = read_only_resources.Authoring().EditState(asset);
            Require(after_record._guid == before_record._guid && after_record._uri == before_record._uri &&
                        after_record._name == before_record._name && after_record._type == before_record._type &&
                        after_record._domain == before_record._domain && after_record._source_reference == before_record._source_reference &&
                        after_record._dependency_state == before_record._dependency_state &&
                        after_record._dependency_error == before_record._dependency_error &&
                        !after_record._sub_asset && !before_record._sub_asset &&
                        after_record._dependencies.size() == before_record._dependencies.size() &&
                        std::equal(after_record._dependencies.begin(), after_record._dependencies.end(), before_record._dependencies.begin(),
                            [](const AssetDependency &left, const AssetDependency &right)
                            {
                                return left._guid == right._guid && left._type == right._type;
                            }) &&
                        after_edit._revision == before_edit._revision && after_edit._saved_revision == before_edit._saved_revision &&
                        after_edit._next_revision == before_edit._next_revision && read_only_resources.Authoring().EditState(asset).IsDirty() &&
                        handle.IsValid() && handle.Resolve() == before_published && handle.GetRevision() == before_revision,
                    "read-only save rejection preserves metadata, published snapshot, revision and dirty edit state: " + uri);
        }
        const auto before_read_only = Snapshot(project_root);
        Require(!AssetSystem::Get().Authoring().CreateAndSave("project://Input/ReadOnly.alasset", MakeInput("ReadOnly"))._success &&
                    Snapshot(project_root) == before_read_only, "read-only project rejects creation without changing files");
        const Guid read_only_asset = AssetSystem::Get().Database().Find(input_uri)->_guid;
        Require(!read_only_asset.IsEmpty() && !AssetSystem::Get().Authoring().Rename(read_only_asset, "ReadOnly") &&
                    !AssetSystem::Get().Authoring().Move(read_only_asset, "project://ReadOnly.alasset") &&
                    !AssetSystem::Get().Authoring().Delete(read_only_asset) &&
                    !AssetSystem::Get().Authoring().MoveDirectory("project://Input", "project://ReadOnlyInput") &&
                    !AssetSystem::Get().Authoring().DeleteDirectory("project://Input") && Snapshot(project_root) == before_read_only,
                "read-only project rejects rename, move and disk delete at both file and directory boundaries");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << '\n';
    }
    ShutdownResources();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    WriteReport(root / "report.json", identities, failure);
    std::cout << (failure.empty() ? "PASS" : "FAIL") << ": " << s_checks.size() << " generic persistence checks\n";
    return failure.empty() ? 0 : 1;
}
