#include "Terrain/TerrainEditSession.h"
#include "Assets/AssetEditor.h"
#include "Terrain/TerrainStrokeSampler.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Common/Undo.h"
#include "Objects/Type.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <Windows.h>
#include <algorithm>
#include <chrono>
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
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only AssetSystem starts without window/device");
    }

    void StopResources()
    {
        if (auto *resources = AssetSystem::TryGet())
        {
            resources->BeginShutdown();
            resources->Drain();
            resources->ReleaseRuntimeResources();
            AssetSystem::Shutdown();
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

    class HistoryMarkerCommand final : public IEditorCommand
    {
    public:
        explicit HistoryMarkerCommand(bool &alive) : _alive(alive) { _alive = true; }
        ~HistoryMarkerCommand() override { _alive = false; }
        StringView Name() const override { return "HistoryMarker"; }
        EditorCommandResult Validate(EditorCommandContext &) override { return {true, {}, {}}; }
        EditorCommandResult Execute(EditorCommandContext &) override { return {true, {}, {}}; }
        EditorCommandResult Undo(EditorCommandContext &) override { return {true, {}, {}}; }

    private:
        bool &_alive;
    };

    bool ByteEqual(const TerrainData &a, const TerrainData &b)
    {
        return a._heights.size() == b._heights.size() && a._weights == b._weights &&
               std::memcmp(a._heights.data(), b._heights.data(), a._heights.size() * sizeof(f32)) == 0;
    }

    Vector<TerrainStrokeSample> SampleLinearStroke(u32 fps, bool &valid)
    {
        TerrainStrokeSampler sampler;
        Vector<TerrainStrokeSample> samples;
        sampler.Begin({0.0f, 0.0f});
        for (u32 frame = 1u; frame <= fps * 2u; ++frame)
        {
            const f32 x = 10.0f * frame / (fps * 2u);
            valid = sampler.AddFrame({x, 0.0f}, 1.0f / fps, 0.25f, 0u, samples) && valid;
        }
        valid = sampler.Finish({10.0f, 0.0f}, 0.25f, 0u, samples) && valid;
        return samples;
    }

    void CheckTerrainStrokeSampler()
    {
        bool valid = true;
        const auto samples_30 = SampleLinearStroke(30u, valid);
        const auto samples_60 = SampleLinearStroke(60u, valid);
        const auto samples_120 = SampleLinearStroke(120u, valid);
        const auto samples_240 = SampleLinearStroke(240u, valid);
        const auto same_path = [](const auto &a, const auto &b)
        {
            if (a.size() != b.size())
                return false;
            for (size_t index = 0u; index < a.size(); ++index)
                if (std::abs(a[index]._position.x - b[index]._position.x) > 1e-3f ||
                    std::abs(a[index]._position.y - b[index]._position.y) > 1e-3f ||
                    std::abs(a[index]._duration - b[index]._duration) > 1e-5f)
                    return false;
            return true;
        };
        const bool same_rates = same_path(samples_30, samples_60) && same_path(samples_30, samples_120) &&
            same_path(samples_30, samples_240);
        Require(valid && same_rates, std::format("30/60/120/240 Hz linear paths match within tolerance (counts {}, {}, {}, {})",
            samples_30.size(), samples_60.size(), samples_120.size(), samples_240.size()));
        f32 elapsed = 0.0f;
        for (const auto &sample : samples_60)
            elapsed += sample._duration;
        Require(std::abs(elapsed - 2.0f) <= 1e-4f, "fixed-step stroke preserves two seconds of effective time");

        TerrainStrokeSampler sampler;
        Vector<TerrainStrokeSample> samples;
        sampler.Begin({0.0f, 0.0f});
        const bool gap_valid = sampler.AddFrame({1.0f, 0.0f}, 1.0f / 60.0f, 0.25f, 0u, samples) &&
            sampler.BreakPath(samples) && sampler.AddFrame({10.0f, 0.0f}, 1.0f / 60.0f, 0.25f, 0u, samples) &&
            sampler.AddFrame({10.1f, 0.0f}, 1.0f / 60.0f, 0.25f, 0u, samples) &&
            sampler.Finish({10.1f, 0.0f}, 0.25f, 0u, samples);
        const bool no_bridge = std::none_of(samples.begin(), samples.end(), [](const auto &sample)
            { return sample._position.x > 1.0f && sample._position.x < 10.0f; });
        Require(gap_valid && no_bridge, "terrain miss flushes valid prefix and never interpolates across the gap");
    }

    String RecipeJson(const TerrainAsset &asset)
    {
        if (!asset.GetRecipe())
            return {};
        TerrainRecipeV1 legacy;
        String json;
        return ExportTerrainRecipeV1(*asset.GetRecipe(), legacy) && SerializeTerrainRecipe(legacy, json) ? json : String{};
    }

    void CheckTransactions(const Path &root)
    {
        auto &resources = AssetSystem::Get();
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
        const auto handle = resources.GetHandle<TerrainAsset>(guid);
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
        AssetPublishedEvent commit_event;
        u64 terrain_event_count = 0u;
        const u64 terrain_listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._guid == guid)
            {
                commit_event = event;
                ++terrain_event_count;
            }
        });
        Require(session.Apply(batch, &error), "multi-operation height and paint preview succeeds: " + error);
        Require(handle.GetRevision() == initial_revision && handle.Resolve() == initial && publications == 0u,
                "preview does not publish and old exact snapshot remains current");
        Require(manager.UndoCount() == 0u && session.HistoryBytes() == 0u, "preview allocates no Undo entry");
        const auto preview_hash = TerrainContentHash(session.Working());
        Vector<TerrainOperation> flattened_recipe;
        Require(preview_hash != TerrainContentHash(flat) && FlattenTerrainRecipe(session.Recipe(), flattened_recipe) && flattened_recipe.size() == 2u,
                "preview retains one ordered replayable record");
        Require(session.LastResult()._affected_tiles.size() == 2u, "sample edit across shared x=128 boundary includes both tiles");
        Require(session.Commit()._success, "one managed command commits the entire batch");
        Require(publications == 1u && manager.UndoCount() == 1u && manager.RedoCount() == 0u,
                "two-operation batch produces exactly one publication and Undo entry");
        Require(handle.GetRevision() > initial_revision && resources.Authoring().EditState(guid)._revision > initial_edit,
                "commit advances snapshot and edit revisions");
        Require(session.LastCommit()._render == ETerrainDerivedState::kPending && session.LastCommit()._collision == ETerrainDerivedState::kPending,
                "CPU publication reports derived pending rather than GPU/collision ready");
        const auto committed = handle.Resolve();
        const u64 committed_revision = handle.GetRevision();
        const auto committed_recipe = RecipeJson(*committed);
        Require(!committed_recipe.empty() && committed->GetRecipe() && committed->GetRecipe()->_records.size() == 1u &&
                committed->GetRecipe()->_records[0]->_operations.size() == 2u && TerrainContentHash(committed->GetData()) == preview_hash,
                "one two-operation brush batch persists as one grouped record alongside baked data");
        const auto commit_change = committed->GetPublishedChangeSet();
        Require(commit_change && commit_change->_from_snapshot_revision == initial_revision &&
                commit_change->_to_snapshot_revision == committed_revision && commit_change->_source_content_hash == TerrainContentHash(flat) &&
                commit_change->_target_content_hash == preview_hash && !commit_change->_layout_changed &&
                !commit_change->_terrain_metadata_changed && !commit_change->_mask_metadata_changed &&
                !commit_change->_dirty_height_blocks.empty() && !commit_change->_dirty_weight_blocks.empty() && terrain_event_count == 1u &&
                commit_event._old_revision == commit_change->_from_snapshot_revision &&
                commit_event._new_revision == commit_change->_to_snapshot_revision,
                "published Terrain change set carries exact revision/hash endpoints and sparse dirty channels");
        Require(ByteEqual(initial->GetData(), flat), "held pre-edit immutable snapshot is byte-exact after commit");
        Require(manager.Undo()._success, "Undo uses existing EditorCommandManager");
        Require(ByteEqual(handle.Resolve()->GetData(), flat) && !handle.Resolve()->GetRecipe(),
                "Undo byte-exactly restores heights, weights and prior recipe absence");
        Require(handle.GetRevision() > committed_revision, "Undo publishes a new monotonically increasing revision");
        const u64 undo_revision = handle.GetRevision();
        const auto undo_change = handle.Resolve()->GetPublishedChangeSet();
        Require(undo_change && undo_change->_from_snapshot_revision == committed_revision && undo_change->_to_snapshot_revision == undo_revision &&
                undo_change->_source_content_hash == preview_hash && undo_change->_target_content_hash == TerrainContentHash(flat),
                "Undo publishes the reverse change set with its actual source and target revision pair");
        Require(manager.Redo()._success && handle.GetRevision() > undo_revision && TerrainContentHash(handle.Resolve()->GetData()) == preview_hash &&
                RecipeJson(*handle.Resolve()) == committed_recipe, "Redo restores baked hash and exact recipe bytes with a fresh revision");
        const auto redo_change = handle.Resolve()->GetPublishedChangeSet();
        Require(redo_change && redo_change->_from_snapshot_revision == undo_revision && redo_change->_to_snapshot_revision == handle.GetRevision() &&
                redo_change->_source_content_hash == TerrainContentHash(flat) && redo_change->_target_content_hash == preview_hash,
                "Redo publishes the forward change set with an exact monotonic revision pair");
        resources.RemovePublishedListener(terrain_listener);

        TerrainEditSession sibling(history);
        Require(sibling.Begin(guid, &error), "second panel shares the same Editor history context");
        auto extra = Operation(ETerrainOperation::kAddHeight, 0.5f);
        Require(sibling.Apply(std::span(&extra, 1u), &error) && sibling.Commit()._success, "second shared session commits another command");
        const u64 twice_hash = TerrainContentHash(handle.Resolve()->GetData());
        Require(manager.Undo()._success && TerrainContentHash(handle.Resolve()->GetData()) == preview_hash, "Undo second command retains first batch");
        Require(manager.Undo()._success && ByteEqual(handle.Resolve()->GetData(), flat), "consecutive Undo crosses commands without false revision conflict");
        Require(manager.Redo()._success && manager.Redo()._success && TerrainContentHash(handle.Resolve()->GetData()) == twice_hash,
                "consecutive Redo preserves ordered results across shared sessions");

        TerrainEditSession layer_config(history);
        const auto before_layer_config = handle.Resolve();
        const auto before_layer_recipe_size = before_layer_config->GetRecipe()->_records.size();
        TerrainLayer updated_layer = before_layer_config->GetData()._layers[1];
        updated_layer._roughness = 0.37f;
        updated_layer._tile_size = 7.0f;
        Require(layer_config.Begin(guid, &error) && layer_config.ConfigureLayer(updated_layer._guid, updated_layer, &error) &&
                layer_config.Commit()._success, "LayerConfig commits through one ordinary Undo command");
        const auto configured = handle.Resolve();
        Require(configured->GetRecipe()->_records.size() == before_layer_recipe_size + 1u &&
                configured->GetRecipe()->_records.back()->_kind == TerrainRecipeRecord::EKind::kLayerConfig &&
                configured->GetData()._heights == before_layer_config->GetData()._heights &&
                configured->GetData()._weights == before_layer_config->GetData()._weights &&
                configured->GetData()._layers[1]._roughness == 0.37f && configured->GetData()._layers[1]._tile_size == 7.0f,
                "LayerConfig changes only stable layer metadata and leaves height/paint bytes unchanged");
        TerrainData configured_replay;
        TerrainEditResult configured_result;
        Vector<u8> configured_sidecar;
        TerrainRecipe decoded_config;
        Require(ReplayTerrainRecipe(*configured->GetRecipe(), configured_replay, configured_result, &error) &&
                TerrainContentHash(configured_replay) == TerrainContentHash(configured->GetData()) &&
                SerializeTerrainRecipeSidecar(*configured->GetRecipe(), configured_sidecar, &error) &&
                DeserializeTerrainRecipeSidecar(configured_sidecar, decoded_config, &error),
                "LayerConfig mixed Recipe serializes, reloads and reproduces the baked content hash");
        Require(manager.Undo()._success && handle.Resolve()->GetRecipe()->_records.size() == before_layer_recipe_size &&
                handle.Resolve()->GetData()._layers[1]._roughness == before_layer_config->GetData()._layers[1]._roughness &&
                manager.Redo()._success && handle.Resolve()->GetData()._layers[1]._roughness == 0.37f &&
                manager.Undo()._success && handle.Resolve()->GetRecipe()->_records.size() == before_layer_recipe_size,
                "LayerConfig Undo and Redo restore complete metadata while retaining prior history state");
        const u64 no_op_layer_revision = handle.GetRevision();
        const size_t no_op_layer_history = manager.UndoCount();
        TerrainEditSession no_op_layer(history);
        const TerrainLayer unchanged_layer = handle.Resolve()->GetData()._layers[1];
        Require(no_op_layer.Begin(guid, &error) && no_op_layer.ConfigureLayer(unchanged_layer._guid, unchanged_layer, &error) &&
                no_op_layer.Commit()._success && handle.GetRevision() == no_op_layer_revision && manager.UndoCount() == no_op_layer_history,
                "LayerConfig metadata no-op creates no publication or Undo command");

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
        const auto no_change_recipe = RecipeJson(*handle.Resolve());
        auto zero = Operation(ETerrainOperation::kAddHeight, 0.0f);
        Require(session.Apply(std::span(&zero, 1u), &error) && session.Commit()._success, "zero-delta batch returns successful no_change");
        Require(handle.GetRevision() == cancel_revision && manager.UndoCount() == history_count &&
                RecipeJson(*handle.Resolve()) == no_change_recipe, "no_change creates no revision, recipe entry or Undo item");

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
        Vector<TerrainOperation> legacy_flattened_recipe;
        Require(FlattenTerrainRecipe(session.Recipe(), legacy_flattened_recipe) && !legacy_flattened_recipe.empty(), "Flatten legacy operation Recipe");
        auto duplicate = legacy_flattened_recipe[0];
        duplicate._enabled = true;
        duplicate._height = 7.0f;
        Require(!session.Apply(std::span(&duplicate, 1u), &error) && TerrainContentHash(session.Working()) == private_hash &&
                handle.GetRevision() == cancel_revision, "duplicate operation ID against prior recipe fails without private or published mutation");
        TerrainRecipeV1 wrong_layout;
        Require(session.ExportRecipeV1(wrong_layout, &error), "export grouped recipe for legacy replay checks");
        Require(CreateFlatTerrain({513u, 129u}, {512.0f, 128.0f}, 0.0f, wrong_layout._base, &error), "prepare valid larger recipe replay base");
        wrong_layout._base_hash = TerrainContentHash(wrong_layout._base);
        Require(!session.Replay(wrong_layout, &error) && TerrainContentHash(session.Working()) == private_hash &&
                handle.GetRevision() == cancel_revision, "valid differently-sized recipe is rejected before dirty comparison without mutation");
        TerrainRecipeV1 missing;
        Require(session.ExportRecipeV1(missing, &error), "export grouped recipe for missing-base validation");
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
        TerrainRecipeV1 changed_recipe;
        Require(session.ExportRecipeV1(changed_recipe, &error), "export grouped recipe for compatibility edit");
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
        const auto saved_recipe = RecipeJson(*handle.Resolve());
        const auto saved_hash = TerrainContentHash(saved_data);
        const auto stale_revision = handle.GetRevision();
        extra._id = Guid::Generate();
        Require(session.Begin(guid, &error) && session.Apply(std::span(&extra, 1u), &error), "begin preview before external change");
        auto external = MakeRef<TerrainAsset>("External identical bytes");
        Require(external->SetData(saved_data, &error, handle.Resolve()->GetRecipe()), "prepare separate external snapshot with identical content");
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
        Require(stale->SetData(stale_data, &error, handle.Resolve()->GetRecipe()) && resources.Authoring().PublishEditedAsset(guid, stale,
                resources.Authoring().EditState(guid)._revision, handle.GetRevision(), error), "publish external baked change retaining old recipe");
        Require(!session.Begin(guid, &error) && error.find("stale") != String::npos, "stale recipe is explicit and never silently uses current baked as base");
        Require(session.Begin(guid, &error, true) && session.ResetBase(stale_data, &error), "explicit reset opts into a new immutable recipe origin");
        Require(session.Recipe()._records.empty() && session.Commit()._success, "explicit reset clears recipe operations through one Undoable commit");
        const auto undo_reset = manager.Undo();
        Require(undo_reset._success, "Undo reset publishes the retained stale snapshot: " + undo_reset._error_code + " " + undo_reset._message);
        Require(RecipeJson(*handle.Resolve()) == saved_recipe,
                "Undo reset restores the prior immutable recipe metadata");
        Require(handle.Resolve()->GetData()._heights[0u] == stale_data._heights[0u],
                "Undo reset restores stale baked state without guessing");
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
        const auto reopened = AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid);
        Require(reopened && TerrainContentHash(reopened->GetData()) == saved_hash && RecipeJson(*reopened) == saved_recipe &&
                ByteEqual(reopened->GetData(), saved_data), "fresh AssetSystem reopen restores exact baked data plus history from one manifest");
        TerrainData replayed;
        TerrainEditResult replayed_result;
        Require(reopened->GetRecipe() && ReplayTerrainRecipe(*reopened->GetRecipe(), replayed, replayed_result, &error) &&
                TerrainContentHash(replayed) == saved_hash,
                "reopened recipe independently replays to the saved baked hash");
        const String v3_manifest = Read(manifest);
        rapidjson::Document legacy_document;
        legacy_document.Parse(v3_manifest.c_str());
        Require(!legacy_document.HasParseError() && legacy_document.IsObject(), "read the saved V3 Terrain manifest for V1 migration coverage");
        if (!legacy_document.HasParseError() && legacy_document.IsObject())
        {
            const String sidecar_name = legacy_document["_recipe_file"].GetString();
            const Path recipe_sidecar = manifest.parent_path() / sidecar_name;
            const String recipe_sidecar_bytes = Read(recipe_sidecar);
            const auto held_v3 = AssetSystem::Get().GetHandle<TerrainAsset>(guid).Resolve();
            const u64 held_v3_revision = AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision();
            Write(recipe_sidecar, StringView(recipe_sidecar_bytes.data(), recipe_sidecar_bytes.size() - 1u));
            Require(!AssetSystem::Get().ReloadAsset(guid) &&
                    AssetSystem::Get().GetHandle<TerrainAsset>(guid).Resolve() == held_v3 &&
                    AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision() == held_v3_revision,
                    "truncated V3 Recipe sidecar fails closed and preserves the current immutable snapshot");
            Write(recipe_sidecar, recipe_sidecar_bytes);
            Require(AssetSystem::Get().ReloadAsset(guid), "restoring the exact content-addressed Recipe sidecar permits reload");
            legacy_document["_schema_version"].SetUint(1u);
            legacy_document["_recipe_json"].SetString(saved_recipe.data(), static_cast<rapidjson::SizeType>(saved_recipe.size()),
                                                        legacy_document.GetAllocator());
            rapidjson::StringBuffer legacy_buffer;
            rapidjson::Writer<rapidjson::StringBuffer> legacy_writer(legacy_buffer);
            legacy_document.Accept(legacy_writer);
            Write(manifest, String(legacy_buffer.GetString(), legacy_buffer.GetSize()));
            StopResources();
            StartResources(root);
            const auto migrated = AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid);
            TerrainData migrated_replay;
            TerrainEditResult migrated_result;
            Require(migrated && migrated->GetRecipe() && TerrainContentHash(migrated->GetData()) == saved_hash &&
                    ReplayTerrainRecipe(*migrated->GetRecipe(), migrated_replay, migrated_result, &error) &&
                    TerrainContentHash(migrated_replay) == saved_hash,
                    "legacy schema 1 inline V1 Recipe migrates to grouped runtime records without changing baked content");
            Write(manifest, v3_manifest);
            StopResources();
            StartResources(root);
        }
        Write(root / "identity.txt", "asset_guid=" + guid.ToString() + "\nbaked_hash=" + std::to_string(saved_hash) +
              "\nrecipe_bytes=" + std::to_string(saved_recipe.size()) + "\nhistory_limit_bytes=" + std::to_string(history->_limit_bytes) + "\n");
    }

    void CheckStrokeBatch(const Path &root)
    {
        auto &resources = AssetSystem::Get();
        auto &manager = EditorCommandManager::Get();
        TerrainData base;
        String error;
        Require(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, base, &error), "create isolated live-stroke fixture");
        auto asset = MakeRef<TerrainAsset>("StrokeBatch");
        Require(asset->SetData(base, &error), "seal live-stroke fixture");
        const auto created = resources.Authoring().CreateAndSave("project://Terrain/StrokeBatch.alasset", asset);
        Require(created._success, "save live-stroke fixture through the normal Terrain owner");

        auto history = std::make_shared<TerrainHistoryBudget>();
        TerrainEditSession stroke(history);
        Require(stroke.Begin(created._guid, &error) && stroke.BeginStroke(&error), "begin a dedicated private stroke batch");
        auto first = Operation(ETerrainOperation::kAddHeight, 2.0f);
        first._region._kind = ETerrainRegion::kCircle;
        first._region._center = {32.0f, 32.0f};
        first._region._radius = 5.0f;
        auto second = Operation(ETerrainOperation::kAddHeight, 3.0f);
        second._region = first._region;
        second._region._center = {96.0f, 96.0f};
        Require(stroke.ApplyStrokeSamples(std::span(&first, 1u), &error) && TerrainContentHash(stroke.Working()) != TerrainContentHash(base) &&
                stroke.Recipe()._records.empty(), "first sample batch updates Working immediately without appending a Recipe record");
        TerrainRenderUpdate first_preview;
        Require(stroke.CollectPreviewUpdate(77u, 3u, first_preview, &error) && first_preview._scene_identity == 77u &&
                first_preview._session_generation == 3u && first_preview._from_sequence == 0u && first_preview._sequence == 1u &&
                first_preview._height_patches.size() == 1u && first_preview._weight_patches.empty(),
                "first sample batch exports an owning sequenced height-only preview block");
        TerrainRenderUpdate retry_preview;
        Require(stroke.CollectPreviewUpdate(77u, 3u, retry_preview, &error) && retry_preview._sequence == first_preview._sequence &&
                retry_preview._height_patches.front()._bytes == first_preview._height_patches.front()._bytes,
                "unacknowledged preview collection preserves the exact packet for retry");
        Require(stroke.AcknowledgePreviewUpdate(first_preview._sequence), "accepted first preview advances the stroke sequence");
        const auto &first_patch = first_preview._height_patches.front();
        Require(first_patch._row_pitch == (first_patch._rect._maximum.x - first_patch._rect._minimum.x) * sizeof(f32) &&
                first_patch._bytes.size() == static_cast<size_t>(first_patch._row_pitch) *
                    (first_patch._rect._maximum.y - first_patch._rect._minimum.y),
                "preview block bytes are tightly packed with an explicit row pitch");

        Require(stroke.ApplyStrokeSamples(std::span(&second, 1u), &error) && stroke.Recipe()._records.empty(),
                "second sample batch updates cumulative Working while retaining one pending Recipe group");
        TerrainRenderUpdate second_preview;
        Require(stroke.CollectPreviewUpdate(77u, 3u, second_preview, &error) && second_preview._from_sequence == 1u &&
                second_preview._sequence == 2u && second_preview._height_patches.size() == 1u,
                "successive sample batches preserve a contiguous preview sequence");
        Require(stroke.AcknowledgePreviewUpdate(second_preview._sequence), "accepted second preview clears its accumulated patches");
        u64 preview_sequence = 2u;
        for (u32 first_index = 0u; first_index < 198u; first_index += 10u)
        {
            Vector<TerrainOperation> batch;
            const u32 batch_size = std::min<u32>(10u, 198u - first_index);
            batch.reserve(batch_size);
            for (u32 offset = 0u; offset < batch_size; ++offset)
            {
                auto dab = Operation(ETerrainOperation::kAddHeight, 0.01f);
                const u32 index = first_index + offset;
                dab._region._kind = ETerrainRegion::kCircle;
                dab._region._center = {16.0f + static_cast<f32>(index % 10u) * 8.0f,
                                       16.0f + static_cast<f32>((index / 10u) % 10u) * 8.0f};
                dab._region._radius = 5.0f;
                batch.push_back(std::move(dab));
            }
            Require(stroke.ApplyStrokeSamples(batch, &error), "live stroke batch applies the next ordered ten dabs");
            TerrainRenderUpdate preview;
            Require(stroke.CollectPreviewUpdate(77u, 3u, preview, &error) && preview._from_sequence == preview_sequence &&
                    preview._sequence == ++preview_sequence,
                    "two-hundred-dab stroke preview sequence remains contiguous across frame batches");
            Require(stroke.AcknowledgePreviewUpdate(preview._sequence), "accepted batched preview clears its pending dirty blocks");
        }
        const u64 expected_hash = TerrainContentHash(stroke.Working());
        Require(stroke.CommitStroke()._success, "commit the completed two-hundred-dab stroke batch once");
        const auto committed = resources.LoadSnapshot<TerrainAsset>(created._guid);
        Require(committed && committed->GetRecipe() && committed->GetRecipe()->_records.size() == 1u &&
                committed->GetRecipe()->_records.front()->_operations.size() == 200u &&
                TerrainContentHash(committed->GetData()) == expected_hash,
                "two hundred dabs commit as exactly one Recipe record with the final baked bytes");
        Require(manager.Undo()._success && TerrainContentHash(resources.LoadSnapshot<TerrainAsset>(created._guid)->GetData()) == TerrainContentHash(base) &&
                manager.Redo()._success && TerrainContentHash(resources.LoadSnapshot<TerrainAsset>(created._guid)->GetData()) == expected_hash,
                "the live stroke owns exactly one reversible managed command");
        manager.Clear();

        TerrainEditSession brush(history);
        TerrainBrushSettings brush_settings;
        brush_settings._radius = 2.0f;
        const TerrainStrokeSample brush_sample{{64.0f, 64.0f}, 1.0f / 60.0f, 0u};
        const size_t previous_record_count = resources.LoadSnapshot<TerrainAsset>(created._guid)->GetRecipe()->_records.size();
        Require(brush.Begin(created._guid, &error) && brush.BeginBrushStroke(brush_settings, &error) &&
                brush.ApplyBrushStrokeSamples(std::span(&brush_sample, 1u), &error) &&
                brush.Recipe()._records.size() == previous_record_count,
                "interactive BrushStroke mutates private Working while keeping one pending record");
        const u64 brush_hash = TerrainContentHash(brush.Working());
        const auto *brush_working_heights = brush.Working()._heights.data();
        Require(brush.CommitStroke()._success, "interactive BrushStroke commits through the existing managed Undo transaction");
        Require(brush.IsActive() && brush.Working()._heights.data() == brush_working_heights && brush.Begin(created._guid, &error) &&
                brush.Working()._heights.data() == brush_working_heights,
                "a same-lineage next stroke reuses its private working height allocation");
        Require(brush.BeginBrushStroke(brush_settings, &error) && brush.ApplyBrushStrokeSamples(std::span(&brush_sample, 1u), &error) &&
                brush.CommitStroke()._success && brush.Working()._heights.data() == brush_working_heights,
                "a second committed stroke appends through the cached Recipe context");
        const u64 second_brush_hash = TerrainContentHash(brush.Working());
        const auto brush_committed = resources.LoadSnapshot<TerrainAsset>(created._guid);
        Require(brush_committed && brush_committed->GetRecipe()->_records.size() == previous_record_count + 2u &&
                brush_committed->GetRecipe()->_records[previous_record_count]->_kind == TerrainRecipeRecord::EKind::kBrushStroke &&
                brush_committed->GetRecipe()->_records[previous_record_count + 1u]->_kind == TerrainRecipeRecord::EKind::kBrushStroke &&
                brush_committed->GetData()._heights.data() != brush_working_heights && TerrainContentHash(brush_committed->GetData()) == second_brush_hash,
                "consecutive BrushStrokes persist as ordered typed Recipe records and publish immutable data");
        Require(manager.Undo()._success && TerrainContentHash(resources.LoadSnapshot<TerrainAsset>(created._guid)->GetData()) == brush_hash &&
                manager.Redo()._success && TerrainContentHash(resources.LoadSnapshot<TerrainAsset>(created._guid)->GetData()) == second_brush_hash,
                "each cached BrushStroke commit owns one ordered Undo and Redo command");
        manager.Clear();

        brush_settings._strength = 0.0f;
        Require(brush.Begin(created._guid, &error) && brush.BeginBrushStroke(brush_settings, &error) &&
                brush.ApplyBrushStrokeSamples(std::span(&brush_sample, 1u), &error) && brush.CommitStroke()._success &&
                manager.UndoCount() == 0u, "no-op BrushStroke commits without creating an Undo entry");
        brush_settings._strength = 0.35f;
        const auto before_cancel = resources.LoadSnapshot<TerrainAsset>(created._guid);
        Require(brush.Begin(created._guid, &error) && brush.BeginBrushStroke(brush_settings, &error) &&
                brush.ApplyBrushStrokeSamples(std::span(&brush_sample, 1u), &error), "prepare private BrushStroke for cancellation");
        brush.Cancel();
        Require(resources.LoadSnapshot<TerrainAsset>(created._guid) == before_cancel && manager.UndoCount() == 0u,
                "cancelled BrushStroke preserves published snapshot and Undo history");

        auto tiny_history = std::make_shared<TerrainHistoryBudget>();
        tiny_history->_limit_bytes = 1u;
        TerrainEditSession limited_brush(tiny_history);
        bool marker_alive = false;
        Require(manager.ExecuteCommand(std::make_unique<HistoryMarkerCommand>(marker_alive))._success,
                "seed unrelated command before the hard Undo limit check");
        const auto limited_before = resources.LoadSnapshot<TerrainAsset>(created._guid);
        const u64 limited_revision = resources.GetHandle<TerrainAsset>(created._guid).GetRevision();
        Require(limited_brush.Begin(created._guid, &error) && limited_brush.BeginBrushStroke(brush_settings, &error) &&
                limited_brush.ApplyBrushStrokeSamples(std::span(&brush_sample, 1u), &error) &&
                TerrainContentHash(limited_brush.Working()) != TerrainContentHash(limited_before->GetData()),
                "Undo-over-budget BrushStroke remains a tracked private candidate after applying its sample");
        const auto limited_commit = limited_brush.CommitStroke();
        Require(!limited_commit._success && limited_commit._error_code == "terrain_history_budget" && marker_alive &&
                manager.UndoCount() == 1u && resources.LoadSnapshot<TerrainAsset>(created._guid) == limited_before &&
                resources.GetHandle<TerrainAsset>(created._guid).GetRevision() == limited_revision,
                "Undo hard limit preserves published Terrain and unrelated Editor history");
        limited_brush.Cancel();
        Require(!limited_brush.IsActive() && resources.LoadSnapshot<TerrainAsset>(created._guid) == limited_before && marker_alive,
                "cancelling the unpublishable BrushStroke discards its private candidate only");
        manager.Clear();
    }

    void CheckLayerConfigPersistence()
    {
        auto &resources = AssetSystem::Get();
        auto &manager = EditorCommandManager::Get();
        manager.Clear();
        TerrainData data;
        String error;
        Require(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, data, &error), "create LayerConfig persistence fixture");
        data._layers.push_back({Guid::Generate(), "Persistence Layer"});
        auto asset = MakeRef<TerrainAsset>("LayerConfigPersistence");
        Require(asset->SetData(data, &error), "seal LayerConfig persistence Terrain");
        const auto created = resources.Authoring().CreateAndSave("project://Terrain/LayerConfigPersistence.alasset", asset);
        Require(created._success, "create and save LayerConfig persistence fixture");
        auto history = std::make_shared<TerrainHistoryBudget>();
        TerrainEditSession session(history);
        auto updated = data._layers[1];
        updated._name = "Persistence Layer Updated";
        updated._tile_size = 9.0f;
        Require(session.Begin(created._guid, &error) && session.ConfigureLayer(updated._guid, updated, &error) && session.Commit()._success,
                "commit durable LayerConfig edit");
        Require(session.Save(&error), "save LayerConfig manifest and content-addressed Recipe sidecar");
        session.Cancel();
        manager.Clear();
        Require(resources.ReloadAsset(created._guid), "reload saved LayerConfig Terrain through the ordinary AssetSystem handler");
        const auto reopened = resources.LoadSnapshot<TerrainAsset>(created._guid);
        TerrainData replayed;
        TerrainEditResult result;
        Require(reopened && reopened->GetData()._layers[1]._name == "Persistence Layer Updated" &&
                reopened->GetData()._layers[1]._tile_size == 9.0f && reopened->GetRecipe() &&
                reopened->GetRecipe()->_records.back()->_kind == TerrainRecipeRecord::EKind::kLayerConfig &&
                ReplayTerrainRecipe(*reopened->GetRecipe(), replayed, result, &error) &&
                TerrainContentHash(replayed) == TerrainContentHash(reopened->GetData()),
                "save/reload restores layer metadata and ordered Recipe replay hash");
        manager.Clear();
    }

    void CheckDiscard(const Path &root)
    {
        auto &resources = AssetSystem::Get();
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
        const auto handle = resources.GetHandle<TerrainAsset>(guid);
        TerrainEditSession terrain;
        auto operation = Operation(ETerrainOperation::kAddHeight, 0.25f);
        Require(terrain.Begin(guid, &error) && terrain.Apply(std::span(&operation, 1u), &error) && terrain.Commit()._success && terrain.Save(&error),
                "save a real baked edit and Recipe before later discard");
        const auto saved = handle.Resolve()->GetData();
        const auto saved_recipe = RecipeJson(*handle.Resolve());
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
        Require(ByteEqual(handle.Resolve()->GetData(), saved) && RecipeJson(*handle.Resolve()) == saved_recipe &&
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

    void CheckLegacyMaskMigration(const Path &root)
    {
        auto &resources = AssetSystem::Get();
        TerrainData base;
        String error;
        Require(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, base, &error), "create legacy Mask migration base");
        TerrainOperation mask = Operation(ETerrainOperation::kGenerateMask);
        mask._mask = Guid::Generate();
        mask._mask_name = "legacy_mask";
        mask._mask_value = 255u;
        mask._region._kind = ETerrainRegion::kCircle;
        mask._region._center = {64.0f, 64.0f};
        mask._region._radius = 8.0f;
        TerrainData base_with_mask;
        TerrainEditResult edit_result;
        Require(ApplyTerrainOperations(base, std::span(&mask, 1u), base_with_mask, edit_result, &error),
                "prepare a Mask-bearing legacy Recipe base");
        TerrainOperation height = Operation(ETerrainOperation::kAddHeight, 1.0f);
        TerrainData baked;
        Require(ApplyTerrainOperations(base_with_mask, std::span(&height, 1u), baked, edit_result, &error),
                "prepare legacy Mask baked payload");
        TerrainRecipeV1 legacy;
        legacy._base = base_with_mask;
        legacy._base_hash = TerrainContentHash(base_with_mask);
        legacy._operations.push_back(height);
        legacy._baked_content_hash = TerrainContentHash(baked);
        String legacy_json;
        Require(SerializeTerrainRecipe(legacy, legacy_json, &error), "encode V1 inline Mask Recipe fixture");
        auto asset = MakeRef<TerrainAsset>("Legacy Mask migration");
        Require(asset->SetData(baked, &error, std::make_shared<const TerrainRecipe>(UpgradeTerrainRecipe(legacy))),
                "seal legacy Mask baked candidate with migrated in-memory Recipe");
        const auto created = resources.Authoring().CreateAndSave("project://Terrain/LegacyMask.alasset", asset);
        Require(created._success, "write initial V3 native payload for schema migration fixture");
        const Path manifest = root / "project/Assets/Terrain/LegacyMask.alasset";
        const String v3_document = Read(manifest);
        rapidjson::Document document;
        document.Parse(v3_document.c_str());
        Require(!document.HasParseError() && document.IsObject(), "read V3 fixture manifest for schema 2 migration");
        if (document.HasParseError() || !document.IsObject())
            return;
        document["_schema_version"].SetUint(2u);
        document["_recipe_json"].SetString(legacy_json.data(), static_cast<rapidjson::SizeType>(legacy_json.size()), document.GetAllocator());
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        document.Accept(writer);
        Write(manifest, String(buffer.GetString(), buffer.GetSize()));
        Require(resources.ReloadAsset(created._guid), "reload schema 2 document with masked native payload and V1 inline Recipe");
        auto migrated = resources.LoadSnapshot<TerrainAsset>(created._guid);
        TerrainData replayed;
        TerrainEditResult replayed_result;
        Require(migrated && migrated->GetRecipe() && migrated->GetData()._masks.size() == 1u &&
                ReplayTerrainRecipe(*migrated->GetRecipe(), replayed, replayed_result, &error) &&
                TerrainContentHash(replayed) == TerrainContentHash(migrated->GetData()),
                "schema 2 Mask Recipe migrates to grouped records with exact baked hash");
        Require(resources.Authoring().Save(created._guid), "first save after V1 migration writes schema 3 sidecar");
        Require(resources.ReloadAsset(created._guid), "reload the migrated V3 sidecar document");
        const auto migrated_v3 = resources.LoadSnapshot<TerrainAsset>(created._guid);
        Require(migrated_v3 && migrated_v3->GetRecipe() && migrated_v3->GetData()._masks.size() == 1u &&
                TerrainContentHash(migrated_v3->GetData()) == TerrainContentHash(baked),
                "schema 3 sidecar preserves semantic Mask identity and baked payload after migration save");
    }

    void CheckDefaultBudget(const Path &root)
    {
        auto &resources = AssetSystem::Get();
        auto &manager = EditorCommandManager::Get();
        manager.Clear();
        bool marker_alive = false;
        Require(manager.ExecuteCommand(std::make_unique<HistoryMarkerCommand>(marker_alive))._success && marker_alive,
                "older non-Terrain command enters the same ordered undo stack");
        TerrainData flat;
        String error;
        Require(CreateFlatTerrain({1025u, 1025u}, {1024.0f, 1024.0f}, 0.0f, flat, &error), "create documented default 1025-square budget fixture");
        auto asset = MakeRef<TerrainAsset>("DefaultBudget");
        Require(asset->SetData(flat, &error), "seal default-size immutable fixture");
        const auto created = resources.Authoring().Create("project://Terrain/DefaultBudget.alasset", asset, false);
        Require(created._success, "register default-size Terrain without changing other fixtures");
        const auto handle = resources.GetHandle<TerrainAsset>(created._guid);
        auto history = std::make_shared<TerrainHistoryBudget>();
        TerrainEditSession session(history);
        auto add = Operation(ETerrainOperation::kAddHeight, 1.0f);
        add._region._kind = ETerrainRegion::kCircle;
        add._region._center = {512.0f, 512.0f};
        add._region._radius = 112.0f;
        Require(session.Begin(created._guid, &error) && session.Apply(std::span(&add, 1u), &error) && session.Commit()._success,
                "default 64 MiB history admits first default-size stroke with immutable embedded replay base");
        const u64 first_bytes = history->_used_bytes;
        u64 latest_hash = TerrainContentHash(handle.Resolve()->GetData());
        bool eviction_reported = false;
        String eviction_message;
        for (u32 stroke = 1u; stroke < 200u; ++stroke)
        {
            add._id = Guid::Generate();
            Require(session.Begin(created._guid, &error) && session.Apply(std::span(&add, 1u), &error),
                    "prepare a further default-size stroke under the shared budget");
            const auto commit = session.Commit();
            Require(commit._success,
                    "shared 64 MiB history budget admits another default-size stroke after prefix eviction");
            if (commit._message.find("older undo command") != String::npos)
            {
                eviction_reported = true;
                eviction_message = commit._message;
            }
            latest_hash = TerrainContentHash(handle.Resolve()->GetData());
            Require(history->_used_bytes <= history->_limit_bytes, "retained terrain history remains within the configured byte limit");
        }
        const u64 twenty_bytes = history->_used_bytes;
        Require(!marker_alive, "oldest mixed-command prefix includes the earlier non-Terrain command");
        Require(eviction_reported, "history eviction report is visible to the caller: " + eviction_message);
        Require(manager.UndoCount() > 1u && manager.UndoCount() < 200u && manager.Undo()._success && manager.Redo()._success &&
                TerrainContentHash(handle.Resolve()->GetData()) == latest_hash,
                "bounded oldest-prefix history preserves latest Undo/Redo after two hundred default-size strokes");
        Require(manager.Undo()._success, "two-hundredth default-size stroke can be undone before a replacement edit");
        add._id = Guid::Generate();
        Require(session.Begin(created._guid, &error) && session.Apply(std::span(&add, 1u), &error) && session.Commit()._success &&
                !manager.CanRedo(), "new terrain commit clears Redo after bounded history eviction");
        manager.Clear();
        Require(history->_used_bytes == 0u, "default-size history accounting returns to zero when the manager releases retained entries");
        Write(root / "default-budget.json", "{\"resolution\":1025,\"first_history_bytes\":" + std::to_string(first_bytes) +
              ",\"final_history_bytes\":" + std::to_string(twenty_bytes) + ",\"default_limit_bytes\":67108864,\"stroke_count\":200}\n");

        TerrainData large_flat;
        Require(CreateFlatTerrain({2049u, 2049u}, {2048.0f, 2048.0f}, 0.0f, large_flat, &error), "create 2049-square Delta fixture");
        auto large_asset = MakeRef<TerrainAsset>("LargeDelta");
        Require(large_asset->SetData(std::move(large_flat), &error), "seal 2049-square immutable Terrain");
        const auto large_created = resources.Authoring().Create("project://Terrain/LargeDelta.alasset", large_asset, false);
        Require(large_created._success, "register 2049-square Delta fixture");
        const auto large_handle = resources.GetHandle<TerrainAsset>(large_created._guid);
        auto large_history = std::make_shared<TerrainHistoryBudget>();
        TerrainEditSession large_session(large_history);
        auto large_add = Operation(ETerrainOperation::kAddHeight, 2.0f);
        large_add._region._kind = ETerrainRegion::kCircle;
        large_add._region._center = {1024.0f, 1024.0f};
        large_add._region._radius = 2.0f;
        const u64 large_before_hash = TerrainContentHash(large_handle.Resolve()->GetData());
        Require(large_session.Begin(large_created._guid, &error) && large_session.Apply(std::span(&large_add, 1u), &error) &&
                large_session.Commit()._success && large_history->_used_bytes < large_history->_limit_bytes,
                "2049-square short local edit fits Delta history without a full before/after snapshot");
        const u64 large_after_hash = TerrainContentHash(large_handle.Resolve()->GetData());
        Require(large_after_hash != large_before_hash && manager.Undo()._success &&
                TerrainContentHash(large_handle.Resolve()->GetData()) == large_before_hash,
                "2049-square Delta Undo restores the exact baked hash");
        Require(manager.Redo()._success && TerrainContentHash(large_handle.Resolve()->GetData()) == large_after_hash,
                "2049-square Delta Redo restores the exact baked hash");
        manager.Clear();
        Require(large_history->_used_bytes == 0u, "2049-square Delta history releases its retained bytes on Clear");

        TerrainData bulk_data;
        Require(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, bulk_data, &error), "create explicit non-Undo bulk fixture");
        auto bulk_asset = MakeRef<TerrainAsset>("BulkWithoutUndo");
        Require(bulk_asset->SetData(std::move(bulk_data), &error), "seal explicit non-Undo fixture");
        const auto bulk_created = resources.Authoring().Create("project://Terrain/BulkWithoutUndo.alasset", bulk_asset, false);
        Require(bulk_created._success, "register explicit non-Undo fixture");
        const auto bulk_handle = resources.GetHandle<TerrainAsset>(bulk_created._guid);
        auto tiny_history = std::make_shared<TerrainHistoryBudget>();
        tiny_history->_limit_bytes = 1u;
        TerrainEditSession bulk_session(tiny_history);
        auto bulk_add = Operation(ETerrainOperation::kAddHeight, 3.0f);
        bulk_add._region._kind = ETerrainRegion::kCircle;
        bulk_add._region._center = {64.0f, 64.0f};
        bulk_add._region._radius = 4.0f;
        const auto bulk_before = bulk_handle.Resolve();
        const u64 bulk_before_revision = bulk_handle.GetRevision();
        Require(bulk_session.Begin(bulk_created._guid, &error) && bulk_session.Apply(std::span(&bulk_add, 1u), &error),
                "prepare candidate that exceeds the configured Undo budget");
        Require(bulk_session.Commit()._error_code == "terrain_history_budget" && bulk_handle.Resolve() == bulk_before &&
                bulk_handle.GetRevision() == bulk_before_revision && manager.UndoCount() == 0u,
                "over-budget bulk edit defaults to atomic rejection with no history or publication");
        bool non_undo_marker_alive = false;
        Require(manager.ExecuteCommand(std::make_unique<HistoryMarkerCommand>(non_undo_marker_alive))._success,
                "prepare older command for non-Undo clearing");
        const auto non_undo = bulk_session.Commit(true);
        Require(non_undo._success && non_undo._message.find("without Undo") != String::npos && bulk_handle.GetRevision() > bulk_before_revision &&
                manager.UndoCount() == 0u && tiny_history->_used_bytes == 0u,
                "explicit non-Undo publish succeeds and clears all command history after publication");

        TerrainEditSession cancelled_bulk(tiny_history);
        const auto cancelled_before = bulk_handle.Resolve();
        const u64 cancelled_revision = bulk_handle.GetRevision();
        bulk_add._id = Guid::Generate();
        Require(cancelled_bulk.Begin(bulk_created._guid, &error) && cancelled_bulk.Apply(std::span(&bulk_add, 1u), &error) &&
                cancelled_bulk.Commit()._error_code == "terrain_history_budget", "prepare a second over-budget candidate for explicit cancellation");
        cancelled_bulk.Cancel();
        Require(bulk_handle.Resolve() == cancelled_before && bulk_handle.GetRevision() == cancelled_revision && manager.UndoCount() == 0u,
                "cancelling an over-budget candidate leaves the published asset and history untouched");
    }

    void CheckInteractiveCpuProfile(const Path &root)
    {
        auto &resources = AssetSystem::Get();
        auto &manager = EditorCommandManager::Get();
        const auto run_profile = [&](u32 resolution, const String &name)
        {
            TerrainData data;
            String error;
            Require(CreateFlatTerrain({resolution, resolution}, {static_cast<f32>(resolution - 1u),
                    static_cast<f32>(resolution - 1u)}, 0.0f, data, &error),
                    std::format("create {}-square interactive CPU profile fixture", resolution));
            TerrainLayer paint_layer;
            paint_layer._guid = Guid::Generate();
            paint_layer._name = "Profile Paint";
            const Guid paint_layer_guid = paint_layer._guid;
            data._layers.push_back(std::move(paint_layer));
            auto asset = MakeRef<TerrainAsset>(name);
            Require(asset->SetData(std::move(data), &error), std::format("seal {}-square profile Terrain", resolution));
            const auto created = resources.Authoring().Create("project://Terrain/" + name + ".alasset", asset, false);
            Require(created._success, std::format("register {}-square profile Terrain", resolution));

            auto history = std::make_shared<TerrainHistoryBudget>();
            TerrainEditSession session(history);
            Vector<f64> stroke_milliseconds;
            Vector<f64> solver_milliseconds;
            Vector<f64> packet_milliseconds;
            Vector<f64> commit_milliseconds;
            stroke_milliseconds.reserve(100u);
            solver_milliseconds.reserve(100u);
            packet_milliseconds.reserve(100u);
            commit_milliseconds.reserve(100u);
            u32 changed_strokes = 0u;
            u32 sculpt_changes = 0u, smooth_changes = 0u, paint_changes = 0u;
            u64 history_peak_bytes = 0u;
            const f32 center = static_cast<f32>(resolution - 1u) * 0.5f;
            const f32 offset = resolution == 1025u ? 2.0f : 1.0f;
            const f32 *working_height_storage = nullptr;
            const u8 *working_weight_storage = nullptr;
            bool working_storage_stable = true;
            for (u32 stroke_index = 0u; stroke_index < 100u; ++stroke_index)
            {
                const auto stroke_start = std::chrono::steady_clock::now();
                if (!session.Begin(created._guid, &error))
                    throw std::runtime_error("profile Begin failed: " + error);
                if (!working_height_storage)
                {
                    working_height_storage = session.Working()._heights.data();
                    working_weight_storage = session.Working()._weights.data();
                }
                working_storage_stable = working_storage_stable &&
                    session.Working()._heights.data() == working_height_storage && session.Working()._weights.data() == working_weight_storage;
                TerrainBrushSettings settings;
                settings._radius = 8.0f;
                settings._strength = 0.35f;
                settings._height_rate = 12.0f;
                settings._response_rate = 8.0f;
                settings._smooth_radius = 2.0f;
                settings._layer = paint_layer_guid;
                const u32 tool_index = stroke_index % 3u;
                settings._tool = tool_index == 0u ? ETerrainBrushTool::kSculpt :
                    (tool_index == 1u ? ETerrainBrushTool::kSmooth : ETerrainBrushTool::kPaint);
                if (!session.BeginBrushStroke(settings, &error))
                    throw std::runtime_error("profile BeginBrushStroke failed: " + error);
                const f32 x = center + static_cast<f32>(stroke_index % 10u) * offset - 4.5f * offset;
                const f32 z = center + static_cast<f32>((stroke_index / 10u) % 10u) * offset - 4.5f * offset;
                const TerrainStrokeSample sample{{x, z}, 1.0f / 60.0f, 0u};
                auto phase_start = std::chrono::steady_clock::now();
                if (!session.ApplyBrushStrokeSamples(std::span(&sample, 1u), &error))
                    throw std::runtime_error("profile sample rejected: " + error);
                const auto solver_done = std::chrono::steady_clock::now();
                TerrainRenderUpdate preview;
                if (!session.CollectPreviewUpdate(91u, 1u, preview, &error))
                    throw std::runtime_error("profile preview packing failed: " + error);
                if (!preview._asset_guid.IsEmpty())
                {
                    if (!session.AcknowledgePreviewUpdate(preview._sequence))
                        throw std::runtime_error("profile preview acknowledgement failed");
                }
                const auto packet_done = std::chrono::steady_clock::now();
                solver_milliseconds.push_back(std::chrono::duration<f64, std::milli>(solver_done - phase_start).count());
                packet_milliseconds.push_back(std::chrono::duration<f64, std::milli>(packet_done - solver_done).count());
                if (session.LastResult().Changed())
                {
                    ++changed_strokes;
                    if (tool_index == 0u)
                        ++sculpt_changes;
                    else if (tool_index == 1u)
                        ++smooth_changes;
                    else
                        ++paint_changes;
                }
                phase_start = std::chrono::steady_clock::now();
                const auto commit = session.CommitStroke();
                const auto commit_done = std::chrono::steady_clock::now();
                if (!commit._success)
                    throw std::runtime_error("profile commit rejected: " + commit._message);
                commit_milliseconds.push_back(std::chrono::duration<f64, std::milli>(commit_done - phase_start).count());
                stroke_milliseconds.push_back(std::chrono::duration<f64, std::milli>(commit_done - stroke_start).count());
                history_peak_bytes = std::max(history_peak_bytes, history->_used_bytes);
            }
            const f64 first_stroke_ms = stroke_milliseconds.front();
            Vector<f64> warmed_strokes(stroke_milliseconds.begin() + 1, stroke_milliseconds.end());
            std::sort(stroke_milliseconds.begin(), stroke_milliseconds.end());
            const auto percentile = [](Vector<f64> values, f64 p)
            {
                std::sort(values.begin(), values.end());
                const size_t index = std::min(values.size() - 1u, static_cast<size_t>(std::ceil(p * values.size())) - 1u);
                return values[index];
            };
            std::sort(warmed_strokes.begin(), warmed_strokes.end());
            const u64 working_allocation_bytes = u64(resolution) * resolution * sizeof(f32) +
                u64(resolution - 1u) * (resolution - 1u) * 4u;
            Require(working_storage_stable, "100 same-lineage profile strokes retain the private height allocation");
            Require(sculpt_changes > 0u && smooth_changes > 0u && paint_changes > 0u,
                    "Sculpt, Smooth and Paint all change the profile fixture");
            Require(changed_strokes > 0u && history_peak_bytes <= history->_limit_bytes,
                    "100 mixed-tool profile strokes avoid rejection and remain within the shared history cap");
            const String report = std::format(
                "{{\"configuration\":\"DebugSmoke\",\"timing_scope\":\"TerrainEditSession CPU; no SceneView or GPU\","
                "\"resolution\":{},\"stroke_count\":100,\"tool_mix\":[\"Sculpt\",\"Smooth\",\"Paint\"],"
                "\"sample_count\":100,\"changed_strokes\":{},\"p50_ms\":{:.6f},\"p95_ms\":{:.6f},"
                "\"p99_ms\":{:.6f},\"warm_p50_ms\":{:.6f},\"warm_p95_ms\":{:.6f},\"warm_p99_ms\":{:.6f},"
                "\"solver_p95_ms\":{:.6f},\"packet_pack_p95_ms\":{:.6f},\"commit_p95_ms\":{:.6f},"
                "\"first_stroke_ms\":{:.6f},\"working_allocation_bytes\":{},\"working_storage_stable\":{},"
                "\"history_peak_bytes\":{},\"history_limit_bytes\":{}}}\n",
                resolution, changed_strokes, percentile(stroke_milliseconds, 0.50), percentile(stroke_milliseconds, 0.95),
                percentile(stroke_milliseconds, 0.99), percentile(warmed_strokes, 0.50), percentile(warmed_strokes, 0.95),
                percentile(warmed_strokes, 0.99), percentile(solver_milliseconds, 0.95), percentile(packet_milliseconds, 0.95),
                percentile(commit_milliseconds, 0.95), first_stroke_ms, working_allocation_bytes, working_storage_stable,
                history_peak_bytes, history->_limit_bytes);
            Write(root / ("interactive-cpu-profile-" + std::to_string(resolution) + ".json"), report);
            std::cout << "METRIC terrain_interactive_cpu resolution=" << resolution << " strokes=100 samples=100 p50_ms=" <<
                percentile(stroke_milliseconds, 0.50) << " p95_ms=" << percentile(stroke_milliseconds, 0.95) <<
                " p99_ms=" << percentile(stroke_milliseconds, 0.99) << " warm_p95_ms=" << percentile(warmed_strokes, 0.95) <<
                " solver_p95_ms=" << percentile(solver_milliseconds, 0.95) << " packet_p95_ms=" << percentile(packet_milliseconds, 0.95) <<
                " commit_p95_ms=" << percentile(commit_milliseconds, 0.95) << " first_ms=" << first_stroke_ms <<
                " working_bytes=" << working_allocation_bytes << " history_peak_bytes=" << history_peak_bytes <<
                " changed=" << changed_strokes << '\n';
            manager.Clear();
            Require(history->_used_bytes == 0u, "profile history releases all retained edit data on clear");
        };
        manager.Clear();
        run_profile(1025u, "InteractiveProfile1025");
        run_profile(2049u, "InteractiveProfile2049");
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
        CheckTerrainStrokeSampler();
        Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
        StartResources(root);
        CheckTransactions(root);
        CheckLayerConfigPersistence();
        CheckStrokeBatch(root);
        CheckLegacyMaskMigration(root);
        CheckDefaultBudget(root);
        CheckInteractiveCpuProfile(root);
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
