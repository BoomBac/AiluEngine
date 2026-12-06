#include "Terrain/TerrainEditSession.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/ResourceMgr.h"
#include <algorithm>
#include <cstring>
#include <utility>

namespace Ailu::Editor
{
    struct TerrainEditLineage
    {
        AssetHandle<TerrainAsset> _handle;
        u64 _edit_revision = 0u;
        u64 _snapshot_revision = 0u;
    };

    namespace
    {
        bool Fail(String *error, const String &message)
        {
            if (error)
                *error = message;
            return false;
        }

        bool EditingAllowed(String *error)
        {
            auto *resources = ResourceMgr::TryGet();
            if (!resources || !resources->Database().IsOwnerThread())
                return Fail(error, "Terrain editing requires the active asset owner thread");
            if (!resources->IsCpuOnly() && (SceneManagement::SceneMgr::Get().IsPlaying() || SceneManagement::SceneMgr::Get().IsSimulating()))
                return Fail(error, "Terrain editing is only available in edit mode");
            return true;
        }

        bool SameLayout(const TerrainData &left, const TerrainData &right)
        {
            return left._size == right._size && left._height_resolution == right._height_resolution && left._weight_resolution == right._weight_resolution;
        }
        bool SameContent(const TerrainData &left, const TerrainData &right)
        {
            return TerrainContentHash(left) == TerrainContentHash(right) && left._recipe_json == right._recipe_json;
        }

        u64 TerrainSnapshotHistoryBytes(const TerrainData &data)
        {
            u64 bytes = sizeof(TerrainData) + data._heights.size() * sizeof(f32) + data._weights.size() + data._layers.size() * sizeof(TerrainLayer);
            bytes += data._recipe_json.size() + data._import_source.size() + data._import_encoding.size();
            for (const auto &layer : data._layers)
                bytes += layer._name.size() + layer._guid.ToString().size() + layer._albedo.ToString().size() +
                         layer._normal.ToString().size() + layer._mask.ToString().size();
            for (const auto &mask : data._masks)
                bytes += sizeof(TerrainMask) + mask._name.size() + mask._guid.ToString().size() + mask._values.size();
            return bytes;
        }

        TerrainEditResult Difference(const TerrainData &before, const TerrainData &after)
        {
            TerrainEditResult result;
            auto include = [](TerrainEditRect &rect, u32 x, u32 z)
            {
                if (rect.Empty())
                {
                    rect._minimum = {x, z};
                    rect._maximum = {x + 1u, z + 1u};
                }
                else
                {
                    rect._minimum.x = std::min(rect._minimum.x, x);
                    rect._minimum.y = std::min(rect._minimum.y, z);
                    rect._maximum.x = std::max(rect._maximum.x, x + 1u);
                    rect._maximum.y = std::max(rect._maximum.y, z + 1u);
                }
            };
            for (u32 z = 0u; z < after._height_resolution.y; ++z)
            {
                for (u32 x = 0u; x < after._height_resolution.x; ++x)
                {
                    const size_t index = static_cast<size_t>(z) * after._height_resolution.x + x;
                    if (before._heights[index] != after._heights[index])
                    {
                        include(result._dirty_height_samples, x, z);
                        ++result._changed_samples;
                    }
                }
            }
            for (u32 z = 0u; z < after._weight_resolution.y; ++z)
            {
                for (u32 x = 0u; x < after._weight_resolution.x; ++x)
                {
                    const size_t index = (static_cast<size_t>(z) * after._weight_resolution.x + x) * 4u;
                    if (std::memcmp(before._weights.data() + index, after._weights.data() + index, 4u) != 0)
                    {
                        include(result._dirty_weight_texels, x, z);
                        ++result._changed_weight_texels;
                    }
                }
            }
            // Metadata changes (including protection) are edits even when every cell byte is identical.
            result._mask_metadata_changed = before._masks.size() != after._masks.size() ||
                !std::equal(before._masks.begin(), before._masks.end(), after._masks.begin(), after._masks.end(),
                    [](const TerrainMask &left, const TerrainMask &right)
                    { return left._guid == right._guid && left._name == right._name && left._protected == right._protected; });
            for (u32 z = 0u; z < after._weight_resolution.y; ++z)
            {
                for (u32 x = 0u; x < after._weight_resolution.x; ++x)
                {
                    const size_t index = static_cast<size_t>(z) * after._weight_resolution.x + x;
                    bool changed = false;
                    for (const auto &mask : after._masks)
                    {
                        const auto old = std::find_if(before._masks.begin(), before._masks.end(),
                            [&](const TerrainMask &item) { return item._guid == mask._guid; });
                        changed = changed || (old == before._masks.end() ? mask._values[index] != 0u : old->_values[index] != mask._values[index]);
                    }
                    for (const auto &mask : before._masks)
                    {
                        const auto current = std::find_if(after._masks.begin(), after._masks.end(),
                            [&](const TerrainMask &item) { return item._guid == mask._guid; });
                        changed = changed || (current == after._masks.end() && mask._values[index] != 0u);
                    }
                    if (changed)
                    {
                        include(result._dirty_mask_texels, x, z);
                        ++result._changed_mask_texels;
                    }
                }
            }
            auto append_tiles = [&](const TerrainEditRect &rect, bool heights)
            {
                if (rect.Empty())
                    return;
                auto tiles = TerrainDirtyTiles(after, rect._minimum, {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights);
                for (const auto &tile : tiles)
                {
                    if (std::find(result._affected_tiles.begin(), result._affected_tiles.end(), tile) == result._affected_tiles.end())
                        result._affected_tiles.push_back(tile);
                }
            };
            append_tiles(result._dirty_height_samples, true);
            append_tiles(result._dirty_weight_texels, false);
            append_tiles(result._dirty_mask_texels, false);
            return result;
        }

        class TerrainEditCommand final : public IEditorCommand
        {
        public:
            TerrainEditCommand(Guid guid, Ref<const TerrainAsset> before, Ref<const TerrainAsset> after,
                               std::shared_ptr<TerrainEditLineage> lineage, std::shared_ptr<TerrainHistoryBudget> history, u64 bytes,
                               AssetResidencyPin pin)
                : _guid(std::move(guid)), _before(std::move(before)), _after(std::move(after)), _lineage(std::move(lineage)),
                  _history(std::move(history)), _bytes(bytes), _pin(std::move(pin))
            {
                _history->_used_bytes += _bytes;
            }

            ~TerrainEditCommand() override { _history->_used_bytes -= _bytes; }
            StringView Name() const override { return "TerrainEdit"; }
            EditorCommandResult Validate(EditorCommandContext &) override { return Check(_before); }
            EditorCommandResult Execute(EditorCommandContext &) override { return Publish(_before, _after); }
            EditorCommandResult Undo(EditorCommandContext &) override { return Publish(_after, _before); }

        private:
            EditorCommandResult Check(const Ref<const TerrainAsset> &expected) const
            {
                String error;
                if (!EditingAllowed(&error))
                    return {false, "terrain_edit_unavailable", error};
                auto &resources = ResourceMgr::Get();
                const auto record = resources.Database().Find(_guid);
                if (!record || record->_type != TerrainAsset::StaticType() || record->_sub_asset || resources.Storage().IsReadOnly(record->_domain))
                    return {false, "terrain_not_writable", "Terrain asset is missing or not writable"};
                const auto current = _lineage->_handle.Resolve();
                if (!_pin || !_lineage->_handle.IsValid() || !current ||
                    resources.Authoring().EditState(_guid)._revision != _lineage->_edit_revision ||
                    _lineage->_handle.GetRevision() != _lineage->_snapshot_revision || !SameContent(current->GetData(), expected->GetData()))
                    return {false, "terrain_revision_conflict", "Terrain asset was changed outside this editing history; Undo/Redo did not overwrite it"};
                return {true, {}, {}};
            }

            EditorCommandResult Publish(const Ref<const TerrainAsset> &expected, const Ref<const TerrainAsset> &replacement)
            {
                auto checked = Check(expected);
                if (!checked._success)
                    return checked;
                // Always construct a new sealed object. Undo restores exact bytes but never reuses an old revision or mutates a published snapshot.
                auto candidate = MakeRef<TerrainAsset>(replacement->Name());
                String error;
                if (!candidate->SetData(replacement->GetData(), &error))
                    return {false, "terrain_candidate_invalid", error};
                AssetEditPublication publication;
                if (!ResourceMgr::Get().Authoring().PublishEditedAsset(_guid, candidate, _lineage->_edit_revision,
                    _lineage->_snapshot_revision, error, {}, &publication))
                    return {false, "terrain_publish_failed", error};
                _lineage->_edit_revision = publication._revision;
                _lineage->_snapshot_revision = publication._snapshot_revision;
                return {true, {}, {}};
            }

            Guid _guid;
            Ref<const TerrainAsset> _before;
            Ref<const TerrainAsset> _after;
            std::shared_ptr<TerrainEditLineage> _lineage;
            std::shared_ptr<TerrainHistoryBudget> _history;
            u64 _bytes = 0u;
            AssetResidencyPin _pin;
        };
    }

    TerrainEditSession::TerrainEditSession(std::shared_ptr<TerrainHistoryBudget> history)
        : _history(history ? std::move(history) : std::make_shared<TerrainHistoryBudget>()) {}

    bool TerrainEditSession::Begin(const Guid &guid, String *error, bool reset_recipe)
    {
        Cancel();
        if (!EditingAllowed(error))
            return false;
        auto &resources = ResourceMgr::Get();
        const auto record = resources.Database().Find(guid);
        if (!record || record->_type != TerrainAsset::StaticType() || record->_sub_asset || resources.Storage().IsReadOnly(record->_domain))
            return Fail(error, "Terrain asset is missing or read-only");
        auto snapshot = resources.LoadSnapshot<TerrainAsset>(guid);
        auto pin = resources.PinAsset(guid, EAssetPinReason::kEditSession);
        if (!snapshot || !pin)
            return Fail(error, "Terrain asset could not be retained for editing");
        TerrainRecipe recipe;
        if (reset_recipe || snapshot->GetData()._recipe_json.empty())
        {
            recipe._base = snapshot->GetData();
            recipe._base._recipe_json.clear();
            recipe._base_hash = TerrainContentHash(recipe._base);
            recipe._baked_content_hash = recipe._base_hash;
        }
        else if (!DeserializeTerrainRecipe(snapshot->GetData()._recipe_json, recipe, error))
            return false;
        if (!SameLayout(recipe._base, snapshot->GetData()))
            return Fail(error, "Terrain recipe base layout differs from baked layout; resize is not supported");
        if (recipe._baked_content_hash != TerrainContentHash(snapshot->GetData()))
            return Fail(error, "Terrain recipe is stale: baked content differs; explicitly reset/rebase before editing");
        const auto handle = resources.GetAssetHandle<TerrainAsset>(guid);
        const u64 edit_revision = resources.Authoring().EditState(guid)._revision;
        auto &lineage = _history->_lineages[guid];
        if (!lineage || !lineage->_handle.IsValid() || lineage->_handle.GetRevision() != lineage->_snapshot_revision ||
            lineage->_edit_revision != edit_revision)
        {
            lineage = std::make_shared<TerrainEditLineage>();
            lineage->_handle = handle;
            lineage->_edit_revision = edit_revision;
            lineage->_snapshot_revision = handle.GetRevision();
        }
        _guid = guid;
        _snapshot = std::move(snapshot);
        _residency_pin = std::move(pin);
        _working = _snapshot->GetData();
        _recipe = std::move(recipe);
        _lineage = lineage;
        _edit_revision = edit_revision;
        _snapshot_revision = handle.GetRevision();
        _last_result = {};
        _last_commit = {};
        _active = true;
        _explicit_history_change = false;
        if (error)
            error->clear();
        return true;
    }

    bool TerrainEditSession::CheckCurrent(String *error) const
    {
        if (!EditingAllowed(error))
            return false;
        if (!_active || !_snapshot || !_lineage || !_residency_pin)
            return Fail(error, "No active Terrain editing candidate");
        const auto &resources = ResourceMgr::Get();
        if (!_lineage->_handle.IsValid() || _lineage->_handle.GetRevision() != _snapshot_revision ||
            resources.Authoring().EditState(_guid)._revision != _edit_revision)
            return Fail(error, "Terrain snapshot or editing revision changed during preview");
        return true;
    }

    bool TerrainEditSession::Apply(std::span<const TerrainOperation> operations, String *error, const TerrainEditBudget &budget)
    {
        if (!CheckCurrent(error))
            return false;
        if (operations.size() > budget._max_operations || _recipe._operations.size() > budget._max_operations - operations.size())
            return Fail(error, "Terrain recipe operation budget exceeded");
        TerrainData candidate;
        TerrainEditResult result;
        if (!ApplyTerrainOperations(_working, operations, candidate, result, error, budget))
            return false;
        if (TerrainContentHash(candidate) == TerrainContentHash(_working))
        {
            if (error)
                error->clear();
            return true; // No change adds neither recipe entries, publication nor Undo history.
        }
        auto recipe = _recipe;
        recipe._operations.insert(recipe._operations.end(), operations.begin(), operations.end());
        recipe._baked_content_hash = TerrainContentHash(candidate);
        if (!SerializeTerrainRecipe(recipe, candidate._recipe_json, error))
            return false;
        _last_result = Difference(_snapshot->GetData(), candidate);
        _allow_protected_commit = _allow_protected_commit || budget._allow_protected;
        _working = std::move(candidate);
        _recipe = std::move(recipe);
        return true;
    }

    bool TerrainEditSession::Replay(const TerrainRecipe &recipe, String *error, const TerrainEditBudget &budget)
    {
        if (!CheckCurrent(error))
            return false;
        TerrainData candidate;
        TerrainEditResult result;
        if (!SameLayout(recipe._base, _snapshot->GetData()))
            return Fail(error, "Terrain recipe replay cannot resize the existing baked terrain");
        if (!ReplayTerrainRecipe(recipe, candidate, result, error, budget))
            return false;
        if (!ValidateTerrainProtectedChanges(_working, candidate, budget._allow_protected, error))
            return false;
        auto updated_recipe = recipe;
        updated_recipe._baked_content_hash = TerrainContentHash(candidate);
        if (!SerializeTerrainRecipe(updated_recipe, candidate._recipe_json, error))
            return false;
        _last_result = Difference(_snapshot->GetData(), candidate);
        _working = std::move(candidate);
        _recipe = std::move(updated_recipe);
        _allow_protected_commit = _allow_protected_commit || budget._allow_protected;
        _explicit_history_change = true;
        return true;
    }

    bool TerrainEditSession::ResetBase(TerrainData data, String *error)
    {
        if (!CheckCurrent(error))
            return false;
        if (data._size != _snapshot->GetData()._size || data._height_resolution != _snapshot->GetData()._height_resolution ||
            data._weight_resolution != _snapshot->GetData()._weight_resolution)
            return Fail(error, "Terrain resize is outside the M3 editing contract");
        if (!ValidateTerrainData(data, error))
            return false;
        if (!ValidateTerrainProtectedChanges(_working, data, false, error))
            return false;
        data._recipe_json.clear();
        TerrainRecipe recipe;
        recipe._base = data;
        recipe._base_hash = TerrainContentHash(data);
        recipe._baked_content_hash = recipe._base_hash;
        if (!SerializeTerrainRecipe(recipe, data._recipe_json, error))
            return false;
        _last_result = Difference(_snapshot->GetData(), data);
        _working = std::move(data);
        _recipe = std::move(recipe);
        _explicit_history_change = true;
        return true;
    }

    EditorCommandResult TerrainEditSession::Commit()
    {
        String error;
        if (!CheckCurrent(&error))
            return {false, "terrain_revision_conflict", error};
        if (SameContent(_snapshot->GetData(), _working) ||
            (!_explicit_history_change && TerrainContentHash(_snapshot->GetData()) == TerrainContentHash(_working)))
        {
            _last_commit = {};
            Cancel();
            return {true, {}, "no_change"};
        }
        if (!ValidateTerrainData(_working, &error))
            return {false, "terrain_candidate_invalid", error};
        if (!ValidateTerrainProtectedChanges(_snapshot->GetData(), _working, _allow_protected_commit, &error))
            return {false, "terrain_protected_conflict", error};
        const u64 bytes = TerrainSnapshotHistoryBytes(_snapshot->GetData()) + TerrainSnapshotHistoryBytes(_working);
        if (bytes > _history->_limit_bytes || _history->_used_bytes > _history->_limit_bytes - bytes)
            return {false, "terrain_history_budget", "Terrain Undo history budget exceeded; current history and published snapshot were preserved"};
        auto after = MakeRef<TerrainAsset>(_snapshot->Name());
        if (!after->SetData(_working, &error))
            return {false, "terrain_candidate_invalid", error};
        auto command = std::make_unique<TerrainEditCommand>(_guid, _snapshot, after, _lineage, _history, bytes, _residency_pin);
        auto result = EditorCommandManager::Get().ExecuteCommand(std::move(command));
        if (result._success)
        {
            _last_commit = {_lineage->_snapshot_revision, ETerrainDerivedState::kPending, ETerrainDerivedState::kPending};
            _snapshot = _lineage->_handle.Resolve();
            _snapshot_revision = _lineage->_snapshot_revision;
            _edit_revision = _lineage->_edit_revision;
            _active = false;
            _working = {};
            _recipe = {};
        }
        return result;
    }

    void TerrainEditSession::Cancel()
    {
        _allow_protected_commit = false;
        _active = false;
        _working = {};
        _recipe = {};
        _snapshot.reset();
        _residency_pin.Reset();
        _last_result = {};
    }

    bool TerrainEditSession::Save(String *error)
    {
        if (!EditingAllowed(error))
            return false;
        if (_active)
            return Fail(error, "Commit or cancel the Terrain preview before saving");
        if (_guid.IsEmpty() || !_lineage || !_lineage->_handle.IsValid() ||
            _lineage->_handle.GetRevision() != _lineage->_snapshot_revision ||
            ResourceMgr::Get().Authoring().EditState(_guid)._revision != _lineage->_edit_revision)
            return Fail(error, "Terrain asset changed before save");
        if (!ResourceMgr::Get().Authoring().Save(_guid))
            return Fail(error, "Terrain save failed; the dirty published snapshot remains available for retry");
        _lineage->_snapshot_revision = _lineage->_handle.GetRevision();
        _lineage->_edit_revision = ResourceMgr::Get().Authoring().EditState(_guid)._revision;
        if (error)
            error->clear();
        return true;
    }
}
