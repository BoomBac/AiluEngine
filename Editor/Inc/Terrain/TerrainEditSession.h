#pragma once

#include "Automation/AutomationCommand.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainRuntime.h"
#include <map>
#include <memory>
#include <optional>
#include <set>

namespace Ailu::Editor
{
    struct TerrainEditLineage;

    // Owned by an Editor editing context; commands retain it until removed from the existing Undo manager.
    struct TerrainHistoryBudget
    {
        u64 _used_bytes = 0u;
        u64 _limit_bytes = kTerrainHistoryBudgetBytes;
        std::map<Guid, std::shared_ptr<TerrainEditLineage>> _lineages;
    };

    struct TerrainCommitStatus
    {
        u64 _published_revision = 0u;
        ETerrainDerivedState _render = ETerrainDerivedState::kNotRequired;
        ETerrainDerivedState _collision = ETerrainDerivedState::kNotRequired;
        // Publication requests derivation; only the renderer/physics consumers can report actual completion.
    };

    // Owner-thread private candidate. Caller cancels on scene/asset switch, Play, capture loss and window close.
    // Every Apply batch appends replayable operations. Preview never publishes or rebuilds collision.
    class TerrainEditSession final
    {
    public:
        explicit TerrainEditSession(std::shared_ptr<TerrainHistoryBudget> history = {});
        static std::shared_ptr<TerrainHistoryBudget> SharedHistoryBudget();
        bool Begin(const Guid &guid, String *error = nullptr, bool reset_recipe = false);
        bool Apply(std::span<const TerrainOperation> operations, String *error = nullptr, const TerrainEditBudget &budget = {});
        bool BeginStroke(String *error = nullptr);
        bool BeginBrushStroke(const TerrainBrushSettings &settings, String *error = nullptr);
        bool ApplyStrokeSamples(std::span<const TerrainOperation> operations, String *error = nullptr,
                                const TerrainEditBudget &budget = {});
        bool ApplyBrushStrokeSamples(std::span<const TerrainStrokeSample> samples, String *error = nullptr,
                                     const TerrainEditBudget &budget = {});
        bool CollectPreviewUpdate(ObjectId scene_identity, u64 session_generation, TerrainRenderUpdate &update,
                                  String *error = nullptr);
        bool AcknowledgePreviewUpdate(u64 sequence);
        EditorCommandResult CommitStroke(bool allow_non_undo = false);
        bool Replay(const TerrainRecipe &recipe, String *error = nullptr, const TerrainEditBudget &budget = {});
        bool Replay(const TerrainRecipeV1 &recipe, String *error = nullptr, const TerrainEditBudget &budget = {});
        bool ConfigureLayer(const Guid &layer_guid, TerrainLayer configuration, String *error = nullptr);
        // Explicit user-approved import/layer change starts a new replay origin; previous edits remain Undoable.
        bool ResetBase(TerrainData data, String *error = nullptr);
        EditorCommandResult Commit(bool allow_non_undo = false);
        void Cancel();
        bool Save(String *error = nullptr);

        bool IsActive() const { return _active; }
        const Guid &AssetGuid() const { return _guid; }
        Ref<const TerrainAsset> Snapshot() const { return _snapshot; }
        const TerrainData &Working() const { return _working; }
        const TerrainRecipe &Recipe() const { return _recipe; }
        bool ExportRecipeV1(TerrainRecipeV1 &recipe, String *error = nullptr) const { return Ailu::ExportTerrainRecipeV1(_recipe, recipe, error); }
        const TerrainEditResult &LastResult() const { return _last_result; }
        const TerrainCommitStatus &LastCommit() const { return _last_commit; }
        u64 HistoryBytes() const { return _history->_used_bytes; }
        u64 HistoryLimit() const { return _history->_limit_bytes; }
        u64 StrokeEstimatedBytes() const { return _stroke_delta_estimate + _stroke_recipe_bytes; }
        u64 StrokeSampleCount() const { return _stroke_brush ? _stroke_brush->_samples.size() : _stroke_operations.size(); }
        u64 BaseRevision() const { return _snapshot_revision; }

    private:
        struct BlockDiffSummary
        {
            TerrainEditRect _block_rect;
            TerrainEditRect _dirty_rect;
            u64 _changed_count = 0u;
        };
        void ResetAccumulatedDiff();
        void RebuildRecipeCaches();
        void SeedAccumulatedDiffFromResult(const TerrainData &before, const TerrainData &after, const TerrainEditResult &result);
        void UpdateAccumulatedStrokeDiff(const TerrainData &before, const TerrainData &after, const TerrainEditResult &latest);
        bool CheckCurrent(String *error) const;
        std::shared_ptr<TerrainHistoryBudget> _history;
        std::shared_ptr<TerrainEditLineage> _lineage;
        Guid _guid = Guid::EmptyGuid();
        AssetResidencyPin _residency_pin;
        Ref<const TerrainAsset> _snapshot;
        TerrainData _working;
        TerrainRecipe _recipe;
        TerrainEditResult _last_result;
        TerrainCommitStatus _last_commit;
        u64 _edit_revision = 0u;
        u64 _snapshot_revision = 0u;
        u64 _snapshot_content_hash = 0u;
        std::map<std::pair<u32, u32>, BlockDiffSummary> _accumulated_height_blocks;
        std::map<std::pair<u32, u32>, BlockDiffSummary> _accumulated_weight_blocks;
        bool _active = false;
        bool _stroke_batch_active = false;
        u64 _stroke_recipe_bytes = 0u;
        u64 _stroke_delta_estimate = 0u;
        u64 _recipe_operation_count = 0u;
        u64 _recipe_sample_count = 0u;
        u64 _recipe_estimated_bytes = 0u;
        u64 _stroke_preview_sequence = 0u;
        Vector<TerrainOperation> _stroke_operations;
        std::optional<TerrainBrushStroke> _stroke_brush;
        TerrainBrushAccumulator _stroke_brush_accumulator;
        TerrainEditResult _stroke_preview_result;
        std::set<Guid> _stroke_operation_ids;
        bool _explicit_history_change = false;
        bool _allow_protected_commit = false; // Trusted per-session capability retained only after an explicitly authorized candidate.
    };

    inline std::shared_ptr<TerrainHistoryBudget> TerrainEditSession::SharedHistoryBudget()
    {
        static auto s_history = std::make_shared<TerrainHistoryBudget>();
        return s_history;
    }

    inline void ClearSharedTerrainHistory()
    {
        TerrainEditSession::SharedHistoryBudget()->_lineages.clear();
    }
}
