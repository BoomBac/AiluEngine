#include "Assets/Asset.h"
#include "Assets/AssetDocument.h"
#include "Assets/AssetHandlers.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/Mesh.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Interface/IParser.h"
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
        ResourceMgr::Init();
        ResourceMgrInitConfig config;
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

    Ref<InputActionAsset> MakeInput(const String &map_name)
    {
        auto input = MakeRef<InputActionAsset>("Input");
        input->AddActionMap(InputActionMap(map_name));
        return input;
    }

    void WriteInputDocument(const String &uri, const Guid &guid, EAssetDomain domain = EAssetDomain::kProject)
    {
        Asset candidate(guid, InputActionAsset::StaticType(), uri);
        candidate.CandidateRecord()._domain = domain;
        candidate._p_obj = MakeInput("Imported");
        InputActionAssetHandler typed_handler;
        IAssetHandler &handler = typed_handler;
        AssetSaveContext context{&ResourceMgr::Get(), uri, ResourceMgr::GetResSysPath(uri), &candidate};
        Require(handler.Save(context), "existing unregistered Input document produced by the normal handler");
    }

    bool HasDependency(const Guid &owner, const Guid &target)
    {
        auto &resources = ResourceMgr::Get();
        const auto dependencies = resources.GetAssetRegistry().GetDependencies(resources.GetOrCreateAssetHandle<Object>(owner));
        return std::any_of(dependencies.begin(), dependencies.end(), [&](const AssetDependency &dependency)
                           { return dependency._guid == target && dependency._type == EAssetDependencyType::kRuntime; });
    }

    void CheckReentrantDocumentReuse(ResourceMgr &resources)
    {
        const String uri = "project://Imports/ReentrantInput.alasset";
        const Guid guid = Guid::Generate();
        WriteInputDocument(uri, guid);
        Asset *original = resources.RegisterAsset(MakeScope<Asset>(guid, InputActionAsset::StaticType(), uri));
        Require(original != nullptr, "reentrant registration fixture starts with an unloaded adapter");
        auto replacement = MakeScope<Asset>(guid, InputActionAsset::StaticType(), uri);
        replacement->_p_obj = MakeInput("ObserverReplacement");
        Asset *replacement_address = replacement.get();
        const auto handle = resources.GetOrCreateAssetHandle<InputActionAsset>(guid);
        Asset *survivor = nullptr;
        u32 notifications = 0u;
        const auto listener = resources.GetMutableAssetRegistry().AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._asset._index != handle._index || event._asset._slot_generation != handle._slot_generation)
            {
                return;
            }
            ++notifications;
            resources.UnRegisterAsset(resources.GetAsset(guid));
            survivor = resources.RegisterAsset(std::move(replacement));
        });
        const auto result = resources.RegisterAssetDocument(uri, InputActionAsset::StaticType());
        resources.GetMutableAssetRegistry().RemovePublishedListener(listener);
        Require(notifications == 1u && survivor == replacement_address && result._success && result._reused && result._asset == survivor &&
                    result._asset == resources.GetAsset(guid) && result._asset->Record()._uri == uri &&
                    result._asset->Record()._type == InputActionAsset::StaticType(),
                "document reuse returns the current adapter after a load observer replaces the original owner");
        resources.UnRegisterAsset(survivor);
        fs::remove(ResourceMgr::GetResSysPath(uri));
        Require(resources.SaveAssetDB(EAssetDomain::kProject), "reentrant registration fixture cleans its persisted index");
    }

    void CheckAtlasSaveFailure(ResourceMgr &resources)
    {
        const String uri = "project://Imports/AtlasSaveFailure.alasset";
        auto atlas = MakeRef<Render::SpriteAtlas>("Save failure atlas");
        auto first = MakeRef<Render::Sprite>("Saved sprite");
        atlas->Sprites().push_back(first);
        const auto created = resources.CreateAndSaveAsset(uri, atlas);
        Require(created._success && created._asset != nullptr, "Atlas save failure fixture commits its original child");
        const Guid owner = created._asset->GetGuid(), first_guid = resources.GetAssetGuid(first.get());
        const auto children = resources.Database().Children(owner);
        const u64 record_count = resources.AssetNum();
        const Path path = ResourceMgr::GetResSysPath(uri);
        const String saved_document = Read(path);
        auto added = MakeRef<Render::Sprite>("Unsaved sprite");
        atlas->Sprites().push_back(added);
        created._asset->MarkModified();
        {
            LockedFile locked_document(path);
            Require(!resources.SaveAsset(created._asset) && resources.Database().Children(owner) == children &&
                        resources.AssetNum() == record_count && resources.GetAssetGuid(added.get()).IsEmpty() &&
                        resources.GetAssetGuid(first.get()) == first_guid && Read(path) == saved_document && created._asset->IsDirty(),
                    "failed Atlas document replacement preserves child metadata, payload reverse ownership and saved bytes");
        }
        Require(resources.SaveAsset(created._asset) && resources.Database().Children(owner).size() == children.size() + 1u &&
                    !resources.GetAssetGuid(added.get()).IsEmpty() && resources.GetAssetGuid(first.get()) == first_guid,
                "Atlas save retry commits the new child only after the document write succeeds");
        const auto committed_children = resources.Database().Children(owner);
        const String committed_document = Read(path);
        atlas->Sprites().push_back(first);
        created._asset->MarkModified();
        Require(!resources.SaveAsset(created._asset) && resources.Database().Children(owner) == committed_children &&
                    Read(path) == committed_document, "duplicate Atlas child identity fails before changing the document or catalog");
        atlas->Sprites().pop_back();
        resources.UnRegisterAsset(created._asset);
        fs::remove(path);
        Require(resources.SaveAssetDB(EAssetDomain::kProject), "Atlas save failure fixture cleans its persisted index");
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
    try
    {
        const auto project = CreateProjectFromTemplate(template_root, "empty", root.wstring(), "project");
        Require(project._succeeded, "Empty project created through the public template API");
        fs::create_directories(project_root / "Library");
        fs::create_directories(project_root / "Assets/Imports");
        fs::create_directories(project_root / "Assets/Scripts");
        Write(project_root / "Assets/Scripts/Controller.lua", "local script = {}\nreturn script\n");
        InitializeResources(root);
        auto &resources = ResourceMgr::Get();
        Require(resources.SaveAssetDB(EAssetDomain::kProject), "project index initialized through public resource API");
        CheckReentrantDocumentReuse(resources);
        CheckAtlasSaveFailure(resources);

        for (const char *uri : {"project://NUL.alasset", "project://CON/Child.alasset", "engine://Wrong.alasset", "project://../Escape.alasset"})
        {
            const auto before = Snapshot(project_root);
            const auto rejected = resources.CreateAndSaveAsset(uri, MakeInput("Invalid"));
            Require(!rejected._success && !rejected._code.empty() && Snapshot(project_root) == before,
                    String("generic path rejection preserves the project: ") + uri);
        }

        const std::map<String, Ref<Object>> objects = {
            {"project://Widgets/HUD.alasset", MakeRef<WidgetAsset>("HUD")},
            {"project://Input/Controls.alasset", MakeInput("Gameplay")},
            {"project://Scripts/Controller.alasset", MakeRef<ScriptAsset>("project://Scripts/Controller.lua")}};
        for (const auto &[uri, object] : objects)
        {
            const auto created = resources.CreateAndSaveAsset(uri, object);
            Require(created._success && created._asset && !created._reused && fs::is_regular_file(ResourceMgr::GetResSysPath(uri)),
                    "generic create saves and registers: " + uri);
            identities.emplace(uri, created._asset->GetGuid());
            Require(resources.GetAsset(uri) == created._asset && resources.GuidToAssetPath(created._asset->GetGuid()) == uri,
                    "generic create publishes one stable owner: " + uri);
            const auto before_repeat = Snapshot(project_root);
            const auto repeated = resources.CreateAndSaveAsset(uri, object);
            Require(!repeated._success && Snapshot(project_root) == before_repeat && resources.GetAsset(uri)->GetGuid() == identities.at(uri),
                    "generic create rejects an existing URI without overwriting: " + uri);
        }

        const String input_uri = "project://Input/Controls.alasset";
        const fs::path input_path = ResourceMgr::GetResSysPath(input_uri);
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
            Asset *moving = resources.GetAsset(input_uri);
            const auto handle = resources.GetOrCreateAssetHandle<InputActionAsset>(moving->GetGuid());
            const auto snapshot = handle.Resolve();
            const auto revision = handle.GetRevision();
            const auto edit_revision = moving->MarkModified();
            const Guid guid = moving->GetGuid();
            const auto before_move_failure = Snapshot(project_root);
            {
                LockedFile locked_document(input_path);
                Require(!resources.RenameAsset(moving, "Locked") && Snapshot(project_root) == before_move_failure && handle.Resolve() == snapshot,
                        "locked source file prevents rename without changing bytes or snapshot");
            }
            {
                LockedFile locked_database(database);
                Require(!resources.RenameAsset(moving, "DatabaseLocked") && Snapshot(project_root) == before_move_failure &&
                            resources.GuidToAssetPath(guid) == input_uri && handle.GetRevision() == revision,
                        "rename database failure restores original document bytes, URI and runtime revision");
            }
            Require(!resources.MoveAsset(moving, "project://Widgets/HUD.alasset") &&
                        !resources.MoveAsset(moving, "project://../../Escape.alasset") &&
                        !resources.MoveAsset(moving, "project://MissingDirectory/Controls.alasset") &&
                        Snapshot(project_root) == before_move_failure,
                    "move rejects collisions, traversal and unavailable target directories without mutations");
            const String renamed_uri = "project://Input/重命名_😀.alasset";
            Require(resources.RenameAsset(moving, "重命名_😀") && resources.GetAsset(renamed_uri) == moving && !fs::exists(input_path),
                    "Unicode rename commits file and catalog together");
            fs::create_directories(project_root / L"Assets/移动_😀");
            const String moved_uri = "project://移动_😀/重命名_😀.alasset";
            Require(resources.MoveAsset(moving, moved_uri) && handle.Resolve() == snapshot && handle.GetRevision() == revision &&
                        moving->GetGuid() == guid && moving->GetRevision() == edit_revision && moving->IsDirty() &&
                        fs::is_regular_file(ResourceMgr::GetResSysPath(moved_uri)),
                    "move retains GUID, handle generation, published snapshot, revision and unsaved edit revision");
            Require(resources.MoveAsset(moving, input_uri), "restore original identity path through the same filesystem transaction");
            moving->RestoreRevision(0u);
        }
        {
            const String old_prefix = "project://FolderMove/";
            const String new_prefix = "project://目录重命名_😀/";
            fs::create_directories(project_root / "Assets/FolderMove");
            Write(project_root / "Assets/FolderMove/Shared.lua", "local script = {}\nreturn script\n");
            const auto first = resources.CreateAndSaveAsset(old_prefix + "First.alasset", MakeInput("FolderInput"));
            const auto script_object = MakeRef<ScriptAsset>(old_prefix + "Shared.lua");
            const auto script = resources.CreateAndSaveAsset(old_prefix + "Script.alasset", script_object);
            const auto outside_object = MakeRef<ScriptAsset>(old_prefix + "Shared.lua");
            const auto outside = resources.CreateAndSaveAsset("project://Scripts/OutsideAlias.alasset", outside_object);
            Require(first._success && script._success && outside._success,
                    "directory transaction fixture has two assets and a shared external source reference");
            const auto first_handle = resources.GetOrCreateAssetHandle<InputActionAsset>(first._asset->GetGuid());
            const auto first_snapshot = first_handle.Resolve();
            const auto first_revision = first_handle.GetRevision();
            const auto before_directory_failure = Snapshot(project_root);
            {
                LockedFile locked_database(database);
                Require(!resources.MoveAssetDirectory("project://FolderMove", "project://目录重命名_😀") &&
                            Snapshot(project_root) == before_directory_failure && script_object->SourceFile() == old_prefix + "Shared.lua" &&
                            outside_object->SourceFile() == old_prefix + "Shared.lua" && first_handle.Resolve() == first_snapshot,
                        "directory database failure restores every document, shared source locator and catalog path");
            }
            Require(resources.MoveAssetDirectory("project://FolderMove", "project://目录重命名_😀") &&
                        resources.GetAsset(new_prefix + "First.alasset") == first._asset && first_handle.Resolve() == first_snapshot &&
                        first_handle.GetRevision() == first_revision && script_object->SourceFile() == new_prefix + "Shared.lua" &&
                        outside_object->SourceFile() == new_prefix + "Shared.lua" &&
                        fs::is_regular_file(project_root / L"Assets/目录重命名_😀/Shared.lua"),
                    "directory move commits all identities and internal/external source locators while keeping runtime versions");
            Require(resources.SaveAsset(outside._asset) && Read(project_root / "Assets/Scripts/OutsideAlias.alasset").find(new_prefix) != String::npos,
                    "saving a moved cross-directory source preserves the explicit URI");
            const auto before_referenced_delete = Snapshot(project_root);
            Require(!resources.DeleteAssetDirectory("project://目录重命名_😀") && Snapshot(project_root) == before_referenced_delete,
                    "directory deletion refuses sources still referenced by an outside asset");
            {
                LockedFile locked_database(database);
                Require(!resources.DeleteAsset(outside._asset) && Snapshot(project_root) == before_referenced_delete &&
                            resources.GetAsset("project://Scripts/OutsideAlias.alasset") == outside._asset,
                        "delete database failure restores staged files and does not unregister identity");
            }
            Require(resources.DeleteAsset(outside._asset) && resources.DeleteAssetDirectory("project://目录重命名_😀") &&
                        !first_handle.IsValid() && first_snapshot && !fs::exists(project_root / L"Assets/目录重命名_😀"),
                    "authoring delete removes the requested directory only after index commit; external old snapshots remain owned");
        }
        {
            const Guid durable_guid = Guid::Generate();
            const String durable_uri = "project://Imports/Durable.alasset";
            const fs::path durable_path = ResourceMgr::GetResSysPath(durable_uri);
            const fs::path sidecar_path = ResourceMgr::GetResSysPath(durable_uri + ".almesh");
            Write(durable_path, "{\"_header\":{\"_guid\":\"" + durable_guid.ToString() +
                "\",\"_asset_type\":\"Ailu::Render::Mesh\",\"_asset_name\":\"Durable\",\"_dependencies\":[]}," +
                "\"_file\":\"Durable.alasset.almesh\",\"_material_identity_version\":1,\"_embedded_materials\":[]}");
            Write(sidecar_path, "durable-sidecar-payload");
            const u64 handler_count = resources.HandlerLoadCount();
            Asset *durable = resources.RegisterAsset(MakeScope<Asset>(durable_guid, Render::Mesh::StaticType(), durable_uri));
            Require(durable != nullptr && durable->_p_obj == nullptr && resources.HandlerLoadCount() == handler_count,
                    "durable native mesh metadata registers without loading the mesh payload");
            const auto before_sidecar_failure = Snapshot(project_root);
            {
                LockedFile locked_sidecar(sidecar_path);
                Require(!resources.RenameAsset(durable, "Native_😀") && Snapshot(project_root) == before_sidecar_failure,
                        "locked durable sidecar rolls back the document move and identity");
            }
            const String moved_durable_uri = "project://Imports/Native_😀.alasset";
            Require(resources.RenameAsset(durable, "Native_😀") && !fs::exists(sidecar_path) &&
                        Read(ResourceMgr::GetResSysPath(moved_durable_uri + ".almesh")) == "durable-sidecar-payload" &&
                        durable->GetGuid() == durable_guid,
                    "durable sidecar moves with its document and retains bytes and GUID");
            Require(resources.DeleteAsset(durable) && !fs::exists(ResourceMgr::GetResSysPath(moved_durable_uri)) &&
                        !fs::exists(ResourceMgr::GetResSysPath(moved_durable_uri + ".almesh")),
                    "delete cleans an explicitly owned, unshared durable sidecar");
        }
        const auto before_type_conflict = Snapshot(project_root);
        Require(!resources.CreateAndSaveAsset(input_uri, MakeRef<WidgetAsset>("Wrong type"))._success &&
                    Snapshot(project_root) == before_type_conflict, "different asset type cannot replace an occupied URI");
        Require(!resources.RegisterAssetDocument(input_uri, WidgetAsset::StaticType())._success &&
                    Snapshot(project_root) == before_type_conflict, "register validates the expected asset type");

        const String imported_uri = "project://Imports/ExistingInput.alasset";
        const Guid imported_guid = Guid::Generate();
        WriteInputDocument(imported_uri, imported_guid);
        const String imported_bytes = Read(ResourceMgr::GetResSysPath(imported_uri));
        Require(resources.GetAsset(imported_uri) == nullptr, "existing Input document begins unregistered");
        const auto before_existing_file = Snapshot(project_root);
        Require(!resources.CreateAndSaveAsset(imported_uri, MakeInput("Replacement"))._success &&
                    Snapshot(project_root) == before_existing_file, "new creation cannot overwrite an existing unregistered document");
        const auto registered = resources.RegisterAssetDocument(imported_uri, InputActionAsset::StaticType());
        Require(registered._success && registered._asset && registered._asset->GetGuid() == imported_guid &&
                    Read(ResourceMgr::GetResSysPath(imported_uri)) == imported_bytes, "non-Widget registration preserves original GUID and document");
        identities.emplace(imported_uri, imported_guid);
        const auto registered_again = resources.RegisterAssetDocument(imported_uri, InputActionAsset::StaticType());
        Require(registered_again._success && registered_again._reused && registered_again._asset == registered._asset,
                "repeated document registration reuses the same owner");
        const String conflict_uri = "project://Imports/ConflictingGuid.alasset";
        WriteInputDocument(conflict_uri, imported_guid);
        const auto before_guid_conflict = Snapshot(project_root);
        Require(!resources.RegisterAssetDocument(conflict_uri, InputActionAsset::StaticType())._success &&
                    resources.GetAsset(conflict_uri) == nullptr && Snapshot(project_root) == before_guid_conflict,
                "cross-path GUID conflict is rejected without changing the document or index");

        const String retry_uri = "project://Input/Retry.alasset";
        const auto before_database_failure = Snapshot(project_root);
        const u64 count_before_database_failure = resources.AssetNum();
        {
            LockedFile lock(database);
            const auto rejected = resources.CreateAndSaveAsset(retry_uri, MakeInput("Retry"));
            Require(!rejected._success && resources.GetAsset(retry_uri) == nullptr && resources.AssetNum() == count_before_database_failure,
                    "locked database prevents publication of a new candidate");
            Require(Snapshot(project_root) == before_database_failure, "failed database commit restores all original bytes and removes temporary files");
        }
        const auto retried = resources.CreateAndSaveAsset(retry_uri, MakeInput("Retry"));
        Require(retried._success && retried._asset, "new asset can retry after database write access returns");
        identities.emplace(retry_uri, retried._asset->GetGuid());

        const String register_retry_uri = "project://Imports/RegisterRetry.alasset";
        const Guid register_retry_guid = Guid::Generate();
        WriteInputDocument(register_retry_uri, register_retry_guid);
        const auto before_registration_failure = Snapshot(project_root);
        {
            LockedFile lock(database);
            Require(!resources.RegisterAssetDocument(register_retry_uri)._success && resources.GetAsset(register_retry_uri) == nullptr &&
                        Snapshot(project_root) == before_registration_failure, "registration database failure preserves source file and live index");
        }
        const auto register_retry = resources.RegisterAssetDocument(register_retry_uri);
        Require(register_retry._success && register_retry._asset->GetGuid() == register_retry_guid, "registration retries without changing GUID");
        identities.emplace(register_retry_uri, register_retry_guid);

        Asset *input = resources.GetAsset(input_uri);
        input->As<InputActionAsset>()->GetActionMaps().front().SetName("Updated");
        input->MarkDirty();
        const auto before_save_failure = Snapshot(project_root);
        {
            LockedFile lock(input_path);
            Require(!resources.SaveAsset(input) && input->IsDirty(), "locked document save fails and leaves the asset dirty");
            Require(Snapshot(project_root) == before_save_failure, "failed save preserves original document and cleans temporary files");
        }
        Require(resources.SaveAsset(input) && !input->IsDirty() && resources.ReloadAsset(input) &&
                    input->As<InputActionAsset>()->FindActionMap("Updated") != nullptr, "save retry persists the changed Input document with stable owner");

        Asset *pending = resources.CreateAsset(input_uri, MakeInput("PendingRetry"), true);
        Require(pending && pending->GetGuid() == identities.at(input_uri), "legacy overwrite preserves its existing asset identity");
        const auto before_pending_failure = Snapshot(project_root);
        {
            LockedFile lock(input_path);
            Require(!resources.SaveAllUnsavedAssets(), "legacy pending save propagates a document failure");
            Require(Snapshot(project_root) == before_pending_failure, "failed pending save preserves all project files");
        }
        Require(resources.SaveAllUnsavedAssets() && resources.ReloadAsset(pending) &&
                    pending->As<InputActionAsset>()->FindActionMap("PendingRetry") != nullptr, "legacy pending save remains retryable after failure");
        const String discarded_uri = "project://Input/DiscardedPending.alasset";
        Asset *discarded = resources.CreateAsset(discarded_uri, MakeInput("Discarded"), false);
        Require(discarded != nullptr, "legacy creation can enqueue a pending asset");
        resources.UnRegisterAsset(discarded);
        Require(resources.SaveAllUnsavedAssets() && !fs::exists(ResourceMgr::GetResSysPath(discarded_uri)),
                "unregister removes pending raw pointers without saving a deleted owner");
        resources.Finalize();
        Require(resources.GetAsset(discarded_uri) == nullptr, "Finalize does not resurrect or access an unregistered pending asset");

        const Guid texture_guid = Guid::Generate();
        auto sprite = MakeRef<Render::Sprite>("Dependency metadata");
        sprite->_texture.SetGuid(texture_guid);
        const String sprite_uri = "project://Sprites/Dependency.alasset";
        const auto sprite_result = resources.CreateAndSaveAsset(sprite_uri, sprite);
        Require(sprite_result._success && sprite_result._asset, "Sprite uses the same generic creation path without a GPU");
        const Guid sprite_guid = sprite_result._asset->GetGuid();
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
        const auto imported_audio = resources.ImportResource(audio_source, audio_root);
        Asset *audio_entry = resources.GetAsset(audio_uri);
        Require(imported_audio && audio_entry && audio_entry->Record()._type == AudioClip::StaticType(),
                "single-output WAV import commits a registered AudioClip without an AudioDevice");
        const Guid audio_guid = audio_entry->GetGuid();
        identities.emplace(audio_uri, audio_guid);
        auto *audio_clip = audio_entry->As<AudioClip>();
        Require(audio_clip && audio_entry->Record()._source_reference == "Tone.wav" &&
                    fs::equivalent(PathUtils::FromUtf8(audio_clip->_runtime_path), copied_audio) && Read(copied_audio) == Read(audio_source),
                "Audio import persists source metadata before publishing the candidate");
        resources.SetImportSetting(audio_uri, ImportSetting("preserve_existing_import_metadata"));
        const auto before_duplicate_import = Snapshot(project_root);
        WriteWav(audio_source, 123u);
        Require(!resources.ImportResource(audio_source, audio_root, ImportSetting("must_not_replace_metadata")) &&
                    resources.GetAsset(audio_uri)->GetGuid() == audio_guid && Snapshot(project_root) == before_duplicate_import &&
                    resources.GetImportSetting(audio_uri)->_name_id == "preserve_existing_import_metadata",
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
            Require(!resources.ImportResource(retry_audio_source, audio_root) && resources.GetAsset(retry_audio_uri) == nullptr &&
                        resources.AssetNum() == owners_before_audio_failure && !fs::exists(ResourceMgr::GetResSysPath(retry_audio_uri)) &&
                        Read(database) == database_before_audio_failure,
                    "failed Audio import keeps the old index and leaves no registered owner or asset document");
        }
        // Source copying precedes document/index commit and is explicitly outside the single-file atomicity guarantee.
        Require(fs::is_regular_file(retry_audio_copy) && Read(retry_audio_copy) == Read(retry_audio_source),
                "failed import may retain its copied source sidecar without claiming a committed asset");
        auto after_audio_import_failure = Snapshot(project_root);
        after_audio_import_failure.erase(fs::path("Assets") / "Audio" / "RetryTone.wav");
        Require(after_audio_import_failure == before_audio_import_failure, "failed Audio import cleans candidate document/index temporary files");
        Require(resources.ImportResource(retry_audio_source, audio_root) != nullptr && resources.GetAsset(retry_audio_uri) != nullptr,
                "Audio import retries successfully after database access returns");
        identities.emplace(retry_audio_uri, resources.GetAsset(retry_audio_uri)->GetGuid());
        ShutdownResources();
        InitializeResources(root);
        for (const auto &[uri, guid] : identities)
        {
            Asset *entry = ResourceMgr::Get().GetAsset(uri);
            Require(entry && entry->GetGuid() == guid && ResourceMgr::Get().GuidToAssetPath(guid) == uri,
                    "restart resolves the same URI/GUID owner: " + uri);
        }
        Require(ResourceMgr::Get().Load<WidgetAsset>("project://Widgets/HUD.alasset") != nullptr, "reopened Widget loads through its normal handler");
        auto reopened_input = ResourceMgr::Get().Load<InputActionAsset>(input_uri);
        Require(reopened_input && reopened_input->FindActionMap("PendingRetry"), "reopened Input retains the last successful pending save");
        auto reopened_script = ResourceMgr::Get().Load<ScriptAsset>("project://Scripts/Controller.alasset");
        Require(reopened_script && reopened_script->SourceFile() == "project://Scripts/Controller.lua",
                "Script source reference survives generic save/restart");
        Require(ResourceMgr::Get().Load<Render::Sprite>(sprite_uri) != nullptr && HasDependency(sprite_guid, texture_guid),
                "reopened Sprite retains its unresolved dependency metadata without forcing texture loading success");
        const auto reopened_audio = ResourceMgr::Get().Load<AudioClip>(audio_uri);
        Require(reopened_audio && ResourceMgr::Get().GetAsset(audio_uri)->GetGuid() == audio_guid &&
                    ResourceMgr::Get().GetAsset(audio_uri)->Record()._source_reference == "Tone.wav" &&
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
            auto &read_only_resources = ResourceMgr::Get();
            Asset *asset = nullptr;
            if (domain == EAssetDomain::kProject)
            {
                Require(read_only_resources.Load<InputActionAsset>(uri) != nullptr, "read-only project payload loads without authoring writes");
                asset = read_only_resources.GetAsset(uri);
            }
            else
            {
                const Guid guid = Guid::Generate();
                // Fixture serialization deliberately bypasses the authoring facade under test.
                WriteInputDocument(uri, guid, domain);
                auto candidate = MakeScope<Asset>(guid, InputActionAsset::StaticType(), uri);
                candidate->CandidateRecord()._domain = domain;
                candidate->_p_obj = MakeInput("ReadOnlyBuiltin");
                asset = read_only_resources.RegisterAsset(std::move(candidate));
            }
            Require(asset != nullptr && read_only_resources.Storage().IsReadOnly(domain), "read-only fixture has a registered loaded payload: " + uri);
            asset->MarkModified();
            const auto before_record = asset->Record();
            const auto before_edit = asset->EditState();
            const auto handle = read_only_resources.GetOrCreateAssetHandle<InputActionAsset>(asset->GetGuid());
            const auto before_published = handle.Resolve();
            const auto before_revision = handle.GetRevision();
            const Path snapshot_root = domain == EAssetDomain::kProject ? project_root : read_only_resources.Storage().Root(domain);
            const auto before_files = Snapshot(snapshot_root);
            Require(!read_only_resources.SaveAsset(asset) && !read_only_resources.SaveAssetDB(domain) && Snapshot(snapshot_root) == before_files,
                    "production save and index save reject read-only domain without changing disk bytes: " + uri);
            const auto after_record = asset->Record();
            const auto after_edit = asset->EditState();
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
                        after_edit._next_revision == before_edit._next_revision && asset->IsDirty() &&
                        handle.IsValid() && handle.Resolve() == before_published && handle.GetRevision() == before_revision,
                    "read-only save rejection preserves metadata, published snapshot, revision and dirty edit state: " + uri);
        }
        const auto before_read_only = Snapshot(project_root);
        Require(!ResourceMgr::Get().CreateAndSaveAsset("project://Input/ReadOnly.alasset", MakeInput("ReadOnly"))._success &&
                    Snapshot(project_root) == before_read_only, "read-only project rejects creation without changing files");
        Asset *read_only_asset = ResourceMgr::Get().GetAsset(input_uri);
        Require(read_only_asset && !ResourceMgr::Get().RenameAsset(read_only_asset, "ReadOnly") &&
                    !ResourceMgr::Get().MoveAsset(read_only_asset, "project://ReadOnly.alasset") &&
                    !ResourceMgr::Get().DeleteAsset(read_only_asset) &&
                    !ResourceMgr::Get().MoveAssetDirectory("project://Input", "project://ReadOnlyInput") &&
                    !ResourceMgr::Get().DeleteAssetDirectory("project://Input") && Snapshot(project_root) == before_read_only,
                "read-only project rejects rename, move and disk delete at both file and directory boundaries");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << '\n';
    }
    ShutdownResources();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    WriteReport(root / "report.json", identities, failure);
    std::cout << (failure.empty() ? "PASS" : "FAIL") << ": " << s_checks.size() << " generic persistence checks\n";
    return failure.empty() ? 0 : 1;
}
