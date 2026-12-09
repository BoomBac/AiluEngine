#pragma once

#include "Automation/AutomationCommand.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainRuntime.h"
#include <map>
#include <memory>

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
        bool Begin(const Guid &guid, String *error = nullptr, bool reset_recipe = false);
        bool Apply(std::span<const TerrainOperation> operations, String *error = nullptr, const TerrainEditBudget &budget = {});
        bool Replay(const TerrainRecipe &recipe, String *error = nullptr, const TerrainEditBudget &budget = {});
        // Explicit user-approved import/layer change starts a new replay origin; previous edits remain Undoable.
        bool ResetBase(TerrainData data, String *error = nullptr);
        EditorCommandResult Commit();
        void Cancel();
        bool Save(String *error = nullptr);

        bool IsActive() const { return _active; }
        const Guid &AssetGuid() const { return _guid; }
        Ref<const TerrainAsset> Snapshot() const { return _snapshot; }
        const TerrainData &Working() const { return _working; }
        const TerrainRecipe &Recipe() const { return _recipe; }
        const TerrainEditResult &LastResult() const { return _last_result; }
        const TerrainCommitStatus &LastCommit() const { return _last_commit; }
        u64 HistoryBytes() const { return _history->_used_bytes; }
        u64 HistoryLimit() const { return _history->_limit_bytes; }
        u64 BaseRevision() const { return _snapshot_revision; }

    private:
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
        bool _active = false;
        bool _explicit_history_change = false;
        bool _allow_protected_commit = false; // Trusted per-session capability retained only after an explicitly authorized candidate.
    };
}
