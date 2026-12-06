#include "Terrain/TerrainEditSession.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Common/Undo.h"
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    namespace fs = std::filesystem;
    Vector<String> s_checks;

    void Require(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
        s_checks.push_back(message);
        std::cout << "PASS " << message << '\n';
    }

    void Write(const Path &path, StringView text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!stream.good())
            throw std::runtime_error("Evidence write failed");
    }

    String Read(const Path &path)
    {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), {}};
    }

    void StartResources(const Path &root)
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
        Require(ResourceMgr::Get().Initialize(config) == 0, "CPU-only ResourceMgr starts without window/device");
    }

    void StopResources()
    {
        if (auto *resources = ResourceMgr::TryGet())
        {
            resources->BeginShutdown();
            resources->Drain();
            resources->ReleaseRuntimeResources();
            ResourceMgr::Shutdown();
        }
    }

    TerrainOperation Operation(ETerrainOperation kind, f32 height = 0.0f)
    {
        TerrainOperation operation;
        operation._id = Guid::Generate();
        operation._kind = kind;
        operation._height = height;
        return operation;
    }

    bool ByteEqual(const TerrainData &a, const TerrainData &b)
    {
        return a._heights.size() == b._heights.size() && a._weights == b._weights &&
               std::memcmp(a._heights.data(), b._heights.data(), a._heights.size() * sizeof(f32)) == 0;
    }

    void CheckTransactions(const Path &root)
    {
        auto &resources = ResourceMgr::Get();
        auto &manager = EditorCommandManager::Get();
        TerrainData flat;
        String error;
        Require(CreateFlatTerrain({257u, 129u}, {256.0f, 128.0f}, -3.0f, flat, &error), "create valid non-square multi-tile Terrain");
        flat._layers.push_back({Guid::Generate(), "Rock"});
        auto object = MakeRef<TerrainAsset>("TerrainEditSmoke");
        Require(object->SetData(flat, &error), "seal initial snapshot");
        const auto created = resources.Authoring().CreateAndSave("project://Terrain/Edit.alasset", object);
        Require(created._success, "create durable Terrain using existing non-Undo authoring API");
        const auto guid = created._guid;
        const auto handle = resources.GetAssetHandle<TerrainAsset>(guid);
        const auto initial = handle.Resolve();
        const u64 initial_revision = handle.GetRevision();
        const u64 initial_edit = resources.Authoring().EditState(guid)._revision;
        auto history = std::make_shared<TerrainHistoryBudget>();
        TerrainEditSession session(history);
        Require(session.Begin(guid, &error), "begin private Terrain edit");
        auto add = Operation(ETerrainOperation::kAddHeight, 2.0f);
        add._region._kind = ETerrainRegion::kCircle;
        add._region._center = {128.0f, 64.0f};
        add._region._radius = 3.0f;
        add._region._falloff = 2.0f;
        auto paint = Operation(ETerrainOperation::kPaintLayer);
        paint._region = add._region;
        paint._layer = flat._layers[1]._guid;
        const std::array batch = {add, paint};
        u64 publications = 0u;
        const u64 listener = resources.AddAssetReloadedListener([&](const Guid &changed)
        {
            if (changed == guid)
                ++publications;
        });
        Require(session.Apply(batch, &error), "multi-operation height and paint preview succeeds: " + error);
        Require(handle.GetRevision() == initial_revision && handle.Resolve() == initial && publications == 0u,
                "preview does not publish and old exact snapshot remains current");
        Require(manager.UndoCount() == 0u && session.HistoryBytes() == 0u, "preview allocates no Undo entry");
        const auto preview_hash = TerrainContentHash(session.Working());
        Require(preview_hash != TerrainContentHash(flat) && session.Recipe()._operations.size() == 2u, "preview retains one ordered replayable batch");
        Require(session.LastResult()._affected_tiles.size() == 2u, "sample edit across shared x=128 boundary includes both tiles");
        Require(session.Commit()._success, "one managed command commits the entire batch");
        Require(publications == 1u && manager.UndoCount() == 1u && manager.RedoCount() == 0u,
                "two-operation batch produces exactly one publication and Undo entry");
        Require(handle.GetRevision() > initial_revision && resources.Authoring().EditState(guid)._revision > initial_edit,
                "commit advances snapshot and edit revisions");
        Require(session.LastCommit()._render == ETerrainDerivedState::kPending && session.LastCommit()._collision == ETerrainDerivedState::kPending,
                "CPU publication reports derived pending rather than GPU/collision ready");
        const auto committed = handle.Resolve();
        const auto committed_recipe = committed->GetData()._recipe_json;
        Require(!committed_recipe.empty() && TerrainContentHash(committed->GetData()) == preview_hash, "published baked data and recipe match candidate");
        Require(ByteEqual(initial->GetData(), flat), "held pre-edit immutable snapshot is byte-exact after commit");
        const u64 committed_revision = handle.GetRevision();
        Require(manager.Undo()._success, "Undo uses existing EditorCommandManager");
        Require(ByteEqual(handle.Resolve()->GetData(), flat) && handle.Resolve()->GetData()._recipe_json.empty(),
                "Undo byte-exactly restores heights, weights and prior recipe absence");
        Require(handle.GetRevision() > committed_revision, "Undo publishes a new monotonically increasing revision");
        const u64 undo_revision = handle.GetRevision();
        Require(manager.Redo()._success && handle.GetRevision() > undo_revision && TerrainContentHash(handle.Resolve()->GetData()) == preview_hash &&
                handle.Resolve()->GetData()._recipe_json == committed_recipe, "Redo restores baked hash and exact recipe bytes with a fresh revision");

        TerrainEditSession sibling(history);
        Require(sibling.Begin(guid, &error), "second panel shares the same Editor history context");
        auto extra = Operation(ETerrainOperation::kAddHeight, 0.5f);
        Require(sibling.Apply(std::span(&extra, 1u), &error) && sibling.Commit()._success, "second shared session commits another command");
        const u64 twice_hash = TerrainContentHash(handle.Resolve()->GetData());
        Require(manager.Undo()._success && TerrainContentHash(handle.Resolve()->GetData()) == preview_hash, "Undo second command retains first batch");
        Require(manager.Undo()._success && ByteEqual(handle.Resolve()->GetData(), flat), "consecutive Undo crosses commands without false revision conflict");
        Require(manager.Redo()._success && manager.Redo()._success && TerrainContentHash(handle.Resolve()->GetData()) == twice_hash,
                "consecutive Redo preserves ordered results across shared sessions");

        Require(session.Begin(guid, &error), "begin cancellation preview");
        auto cancel_op = Operation(ETerrainOperation::kAddHeight, 3.0f);
        const auto cancel_before = handle.Resolve();
        const auto cancel_revision = handle.GetRevision();
        Require(session.Apply(std::span(&cancel_op, 1u), &error), "cancellation candidate has changes");
        session.Cancel();
        Require(!session.IsActive() && handle.Resolve() == cancel_before && handle.GetRevision() == cancel_revision,
                "cancel discards private changes with no publication");

        Require(session.Begin(guid, &error), "begin no-change batch");
        const size_t history_count = manager.UndoCount();
        const auto no_change_recipe = handle.Resolve()->GetData()._recipe_json;
        auto zero = Operation(ETerrainOperation::kAddHeight, 0.0f);
        Require(session.Apply(std::span(&zero, 1u), &error) && session.Commit()._success, "zero-delta batch returns successful no_change");
        Require(handle.GetRevision() == cancel_revision && manager.UndoCount() == history_count &&
                handle.Resolve()->GetData()._recipe_json == no_change_recipe, "no_change creates no revision, recipe entry or Undo item");

        Require(session.Begin(guid, &error), "begin cancelling incremental batches");
        auto positive = Operation(ETerrainOperation::kAddHeight, 1.0f);
        auto negative = Operation(ETerrainOperation::kAddHeight, -1.0f);
        Require(session.Apply(std::span(&positive, 1u), &error) && session.Apply(std::span(&negative, 1u), &error) && session.Commit()._success &&
                handle.GetRevision() == cancel_revision && manager.UndoCount() == history_count,
                "incremental batches with zero net baked change do not add an accidental history-only version");

        Require(session.Begin(guid, &error), "begin invalid-parameter preview");
        auto invalid = Operation(ETerrainOperation::kAddHeight, std::numeric_limits<f32>::quiet_NaN());
        const auto private_hash = TerrainContentHash(session.Working());
        Require(!session.Apply(std::span(&invalid, 1u), &error) && TerrainContentHash(session.Working()) == private_hash &&
                handle.GetRevision() == cancel_revision, "invalid operation preserves private and published state");
        auto duplicate = session.Recipe()._operations[0];
        duplicate._enabled = true;
        duplicate._height = 7.0f;
        Require(!session.Apply(std::span(&duplicate, 1u), &error) && TerrainContentHash(session.Working()) == private_hash &&
                handle.GetRevision() == cancel_revision, "duplicate operation ID against prior recipe fails without private or published mutation");
        TerrainRecipe wrong_layout = session.Recipe();
        Require(CreateFlatTerrain({513u, 129u}, {512.0f, 128.0f}, 0.0f, wrong_layout._base, &error), "prepare valid larger recipe replay base");
        wrong_layout._base_hash = TerrainContentHash(wrong_layout._base);
        Require(!session.Replay(wrong_layout, &error) && TerrainContentHash(session.Working()) == private_hash &&
                handle.GetRevision() == cancel_revision, "valid differently-sized recipe is rejected before dirty comparison without mutation");
        TerrainRecipe missing = session.Recipe();
        missing._base._heights.clear();
        Require(!session.Replay(missing, &error) && TerrainContentHash(session.Working()) == private_hash,
                "missing immutable recipe base fails without candidate mutation");
        session.Cancel();

        Require(session.Begin(guid, &error), "begin candidate with invalid typed texture dependency");
        auto bad_dependency = session.Working();
        bad_dependency._layers[0]._albedo = Guid::Generate();
        Require(session.ResetBase(bad_dependency, &error), "private metadata candidate does not access or publish a texture");
        const u64 bytes_before_failed_publication = session.HistoryBytes();
        Require(!session.Commit()._success && session.IsActive() && handle.GetRevision() == cancel_revision &&
                session.HistoryBytes() == bytes_before_failed_publication && manager.UndoCount() == history_count,
                "actual Registry publication dependency failure preserves snapshot, candidate and Undo memory accounting");
        session.Cancel();

        auto tiny_budget = std::make_shared<TerrainHistoryBudget>();
        tiny_budget->_limit_bytes = 128u;
        TerrainEditSession limited(tiny_budget);
        extra._id = Guid::Generate();
        Require(limited.Begin(guid, &error) && limited.Apply(std::span(&extra, 1u), &error), "prepare bounded-budget candidate");
        const auto denied = limited.Commit();
        Require(!denied._success && denied._error_code == "terrain_history_budget" && limited.IsActive() && limited.HistoryBytes() == 0u &&
                handle.GetRevision() == cancel_revision && manager.UndoCount() == history_count,
                "insufficient history budget preserves existing Undo and published version; candidate remains retryable");
        limited.Cancel();

        Require(session.Begin(guid, &error), "begin recipe modification from explicit origin");
        auto changed_recipe = session.Recipe();
        changed_recipe._operations[0]._enabled = false;
        Require(session.Replay(changed_recipe, &error), "disable early add and replay from immutable base");
        Require(session.Working()._heights[64u * 257u + 128u] == -2.5f, "recipe replay does not reapply to the previous baked height");
        const auto replay_hash = TerrainContentHash(session.Working());
        Require(session.Commit()._success, "history enable change commits with baked result");
        Require(manager.Undo()._success && TerrainContentHash(handle.Resolve()->GetData()) == twice_hash && manager.Redo()._success &&
                TerrainContentHash(handle.Resolve()->GetData()) == replay_hash, "Undo/Redo restores recipe state along with baked arrays");

        const Path manifest = root / "project/Assets/Terrain/Edit.alasset";
        const String old_file = Read(manifest);
        HANDLE lock = CreateFileW(manifest.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(lock != INVALID_HANDLE_VALUE, "hold manifest write/replace lock for actual save failure");
        const bool saved_locked = session.Save(&error);
        CloseHandle(lock);
        Require(!saved_locked && resources.Authoring().EditState(guid).IsDirty() && Read(manifest) == old_file &&
                TerrainContentHash(handle.Resolve()->GetData()) == replay_hash, "save failure retains dirty CPU publication and prior manifest bytes");
        Require(session.Save(&error) && !resources.Authoring().EditState(guid).IsDirty(), "explicit retry persists baked terrain and recipe together");
        Require(manager.Undo()._success && manager.Redo()._success && TerrainContentHash(handle.Resolve()->GetData()) == replay_hash,
                "own explicit Save does not invalidate managed Undo/Redo lineage");
        Require(session.Save(&error), "persist final replayed version after Undo/Redo");
        const auto saved_data = handle.Resolve()->GetData();
        const auto saved_recipe = saved_data._recipe_json;
        const auto saved_hash = TerrainContentHash(saved_data);
        const auto stale_revision = handle.GetRevision();
        extra._id = Guid::Generate();
        Require(session.Begin(guid, &error) && session.Apply(std::span(&extra, 1u), &error), "begin preview before external change");
        auto external = MakeRef<TerrainAsset>("External identical bytes");
        Require(external->SetData(saved_data, &error), "prepare separate external snapshot with identical content");
        Require(resources.Authoring().PublishEditedAsset(guid, external, resources.Authoring().EditState(guid)._revision,
                handle.GetRevision(), error), "external publisher advances revision even for identical bytes");
        const auto external_revision = handle.GetRevision();
        Require(external_revision > stale_revision && !session.Commit()._success && handle.GetRevision() == external_revision,
                "concurrent preview commit detects actual revision conflict without overwriting external data");
        Require(!manager.Undo()._success && handle.GetRevision() == external_revision && manager.UndoCount() == history_count + 1u,
                "Undo detects external publication and preserves the command on existing stack");
        session.Cancel();

        auto stale_data = saved_data;
        stale_data._heights[0u] += 1.0f;
        auto stale = MakeRef<TerrainAsset>("Externally stale recipe");
        Require(stale->SetData(stale_data, &error) && resources.Authoring().PublishEditedAsset(guid, stale,
                resources.Authoring().EditState(guid)._revision, handle.GetRevision(), error), "publish external baked change retaining old recipe");
        Require(!session.Begin(guid, &error) && error.find("stale") != String::npos, "stale recipe is explicit and never silently uses current baked as base");
        Require(session.Begin(guid, &error, true) && session.ResetBase(stale_data, &error), "explicit reset opts into a new immutable recipe origin");
        Require(session.Recipe()._operations.empty() && session.Commit()._success, "explicit reset clears recipe operations through one Undoable commit");
        Require(manager.Undo()._success && handle.Resolve()->GetData()._recipe_json == saved_recipe &&
                handle.Resolve()->GetData()._heights[0u] == stale_data._heights[0u],
                "Undo reset restores exact stale metadata and baked state without guessing");
        resources.RemoveAssetReloadedListener(listener);
        manager.Clear();
        Require(history->_used_bytes == 0u, "clearing existing Undo manager releases all Terrain history memory leases");
        bool worker_rejected = false;
        std::thread worker([&]
        {
            TerrainEditSession worker_session;
            String worker_error;
            worker_rejected = !worker_session.Begin(guid, &worker_error);
        });
        worker.join();
        Require(worker_rejected, "worker cannot begin a main/asset-owner-only editing session");

        // Last successful explicit save is independently reopened; subsequent external edits were intentionally not saved.
        StopResources();
        StartResources(root);
        const auto reopened = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(guid);
        Require(reopened && TerrainContentHash(reopened->GetData()) == saved_hash && reopened->GetData()._recipe_json == saved_recipe &&
                ByteEqual(reopened->GetData(), saved_data), "fresh ResourceMgr reopen restores exact baked data plus history from one manifest");
        TerrainRecipe restored;
        TerrainData replayed;
        TerrainEditResult replayed_result;
        Require(DeserializeTerrainRecipe(reopened->GetData()._recipe_json, restored, &error) &&
                ReplayTerrainRecipe(restored, replayed, replayed_result, &error) && TerrainContentHash(replayed) == saved_hash,
                "reopened recipe independently replays to the saved baked hash");
        Write(root / "identity.txt", "asset_guid=" + guid.ToString() + "\nbaked_hash=" + std::to_string(saved_hash) +
              "\nrecipe_bytes=" + std::to_string(saved_recipe.size()) + "\nhistory_limit_bytes=" + std::to_string(history->_limit_bytes) + "\n");
    }
    void CheckDiscard(const Path &root)
    {
        auto &resources = ResourceMgr::Get();
        auto &authoring = resources.Authoring();
        auto &manager = EditorCommandManager::Get();
        TerrainData flat;
        String error;
        Require(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, flat, &error), "create isolated durable discard fixture");
        auto object = MakeRef<TerrainAsset>("Discard");
        Require(object->SetData(flat, &error), "seal discard fixture");
        const auto created = authoring.CreateAndSave("project://Terrain/Discard.alasset", object);
        Require(created._success, "save discard fixture through ordinary handler");
        const Guid guid = created._guid;
        const auto handle = resources.GetAssetHandle<TerrainAsset>(guid);
        TerrainEditSession terrain;
        auto operation = Operation(ETerrainOperation::kAddHeight, 0.25f);
        Require(terrain.Begin(guid, &error) && terrain.Apply(std::span(&operation, 1u), &error) && terrain.Commit()._success && terrain.Save(&error),
                "save a real baked edit and Recipe before later discard");
        const auto saved = handle.Resolve()->GetData();
        const Path manifest = root / "project/Assets/Terrain/Discard.alasset";
        const String saved_file = Read(manifest);
        const auto stale = authoring.BeginEdit(guid);
        operation._id = Guid::Generate();
        Require(stale && terrain.Begin(guid, &error) && terrain.Apply(std::span(&operation, 1u), &error) && terrain.Commit()._success,
                "publish unsaved Terrain edit while retaining stale owner session");
        const auto edited = handle.Resolve();
        const u64 edited_revision = handle.GetRevision();
        const auto current = authoring.BeginEdit(guid);
        Require(current && !authoring.DiscardChanges(*stale, error) && handle.GetRevision() == edited_revision && authoring.EditState(guid).IsDirty(),
                "stale explicit discard cannot replace current snapshot or clear dirty");
        Require(!resources.ReloadAsset(guid) && handle.GetRevision() == edited_revision && authoring.EditState(guid).IsDirty(),
                "ordinary reload still refuses dirty and pinned editing state");
        Write(manifest, "invalid terrain document");
        const bool corrupt_discard = authoring.DiscardChanges(*current, error);
        Write(manifest, saved_file);
        Require(!corrupt_discard && handle.GetRevision() == edited_revision && handle.Resolve() == edited && authoring.EditState(guid).IsDirty() &&
                    current->_residency_pin,
                "failed disk discard retains exact published snapshot, dirty state and edit pin");
        bool clean_in_notification = false, nested_rejected = false;
        const auto listener = resources.AddAssetReloadedListener([&](const Guid &changed)
        {
            if (changed != guid)
                return;
            clean_in_notification = !authoring.EditState(guid).IsDirty() && ByteEqual(handle.Resolve()->GetData(), saved);
            const auto nested = authoring.BeginEdit(guid);
            nested_rejected = nested && !authoring.DiscardChanges(*nested, error);
        });
        const bool discarded = authoring.DiscardChanges(*current, error);
        resources.RemoveAssetReloadedListener(listener);
        Require(discarded && handle.GetRevision() > edited_revision && !authoring.EditState(guid).IsDirty(),
                "explicit authorized discard publishes a fresh disk version and only then marks it clean");
        Require(ByteEqual(handle.Resolve()->GetData(), saved) && handle.Resolve()->GetData()._recipe_json == saved._recipe_json &&
                    Read(manifest) == saved_file && TerrainContentHash(edited->GetData()) != TerrainContentHash(saved),
                "discard restores durable baked bytes plus Recipe without disk write or mutation of held edited snapshot");
        Require(clean_in_notification && nested_rejected, "discard notification observes restored clean state and rejects reentrant discard without throwing");
        const u32 undo_count = manager.UndoCount();
        const u64 restored_revision = handle.GetRevision();
        Require(!manager.Undo()._success && manager.UndoCount() == undo_count && handle.GetRevision() == restored_revision,
                "pre-discard Undo conflicts rather than resurrecting discarded edits");
        Require(!resources.ReloadAsset(guid) && handle.GetRevision() == restored_revision,
                "ordinary reload still refuses a clean active edit pin after explicit discard");
        manager.Clear();
    }

    void CheckDefaultBudget(const Path &root)
    {
        auto &resources = ResourceMgr::Get();
        auto &manager = EditorCommandManager::Get();
        TerrainData flat;
        String error;
        Require(CreateFlatTerrain({1025u, 1025u}, {1024.0f, 1024.0f}, 0.0f, flat, &error), "create documented default 1025-square budget fixture");
        auto asset = MakeRef<TerrainAsset>("DefaultBudget");
        Require(asset->SetData(flat, &error), "seal default-size immutable fixture");
        const auto created = resources.Authoring().Create("project://Terrain/DefaultBudget.alasset", asset, false);
        Require(created._success, "register default-size Terrain without changing other fixtures");
        const auto handle = resources.GetAssetHandle<TerrainAsset>(created._guid);
        auto history = std::make_shared<TerrainHistoryBudget>();
        TerrainEditSession session(history);
        auto add = Operation(ETerrainOperation::kAddHeight, 1.0f);
        add._region._kind = ETerrainRegion::kCircle;
        add._region._center = {512.0f, 512.0f};
        add._region._radius = 2.0f;
        Require(session.Begin(created._guid, &error) && session.Apply(std::span(&add, 1u), &error) && session.Commit()._success,
                "default 64 MiB history admits first default-size stroke with immutable embedded replay base");
        const u64 first_bytes = history->_used_bytes;
        const u64 first_hash = TerrainContentHash(handle.Resolve()->GetData());
        const u64 first_revision = handle.GetRevision();
        const size_t count = manager.UndoCount();
        add._id = Guid::Generate();
        Require(session.Begin(created._guid, &error) && session.Apply(std::span(&add, 1u), &error), "prepare second default-size stroke");
        auto committed = session.Commit();
        Require(!committed._success && committed._error_code == "terrain_history_budget" && session.IsActive() &&
                history->_used_bytes == first_bytes && handle.GetRevision() == first_revision && manager.UndoCount() == count,
                "default-size history budget rejects excess without evicting Undo or publishing a partial edit");
        history->_limit_bytes = 128ull * 1024ull * 1024ull;
        Require(session.Commit()._success && manager.UndoCount() == count + 1u,
                "explicitly increased visible history budget allows exact same candidate retry");
        const u64 two_bytes = history->_used_bytes;
        Require(manager.Undo()._success && TerrainContentHash(handle.Resolve()->GetData()) == first_hash &&
                manager.Undo()._success && ByteEqual(handle.Resolve()->GetData(), flat), "default-size two-stroke Undo restores exact original bytes");
        manager.Clear();
        Require(history->_used_bytes == 0u, "default-size history accounting returns to zero when existing manager releases entries");
        Write(root / "default-budget.json", "{\"resolution\":1025,\"first_history_bytes\":" + std::to_string(first_bytes) +
              ",\"two_history_bytes\":" + std::to_string(two_bytes) + ",\"default_limit_bytes\":67108864,\"configured_limit_bytes\":134217728}\n");
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    if (argc != 2)
    {
        std::cerr << "usage: TerrainEditSmoke <fresh-F-artifact-directory>\n";
        return 2;
    }
    const auto root = std::filesystem::absolute(argv[1]).lexically_normal();
    const auto relative = root.lexically_relative("F:/AiluEngine/TestArtifacts");
    if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || std::filesystem::exists(root))
        return 2;
    std::filesystem::create_directories(root / "project/Assets");
    std::filesystem::create_directories(root / "project/Library");
    std::filesystem::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "TerrainEditSmokeBackground");
    JobSystem::Init(2u);
    SceneManagement::SceneMgr::Init();
    String failure;
    try
    {
        Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
        StartResources(root);
        CheckTransactions(root);
        CheckDefaultBudget(root);
        CheckDiscard(root);
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "FAIL " << failure << '\n';
    }
    EditorCommandManager::Get().Clear();
    StopResources();
    SceneManagement::SceneMgr::Shutdown();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(failure.empty());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("checks"); writer.Uint64(s_checks.size());
    writer.Key("scope");
    writer.String("Terrain private candidate, actual Registry/Undo manager, revision conflicts, bounded history and durable recipe reopen");
    writer.Key("details"); writer.StartArray();
    for (const auto &check : s_checks)
        writer.String(check.c_str());
    writer.EndArray();
    writer.EndObject();
    Write(root / "result.json", {buffer.GetString(), buffer.GetSize()});
    std::cout << "TerrainEditSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks.size() << '\n';
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return failure.empty() ? 0 : 1;
}
