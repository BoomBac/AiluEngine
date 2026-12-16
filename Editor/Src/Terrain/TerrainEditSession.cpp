#include "Terrain/TerrainEditSession.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/AssetSystem.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <set>
#include <utility>

namespace Ailu::Editor
{
    struct TerrainEditLineage
    {
        AssetHandle<TerrainAsset> _handle;
        u64 _edit_revision = 0u;
        u64 _snapshot_revision = 0u;
        ObjectId _snapshot_object_id = kInvalidObjectId;
        u64 _snapshot_content_hash = 0u;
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
            auto *resources = AssetSystem::TryGet();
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
            return TerrainContentHash(left) == TerrainContentHash(right);
        }

        u64 TerrainOperationRecipeBytes(const TerrainOperation &operation)
        {
            return 4096u + u64(operation._stamp._heights.size()) * 32u + u64(operation._profile.size()) * 32u +
                u64(operation._region._vertices.size()) * 64u + u64(operation._rules.size()) * 512u +
                6u * (operation._stamp._source_reference.size() + operation._mask_name.size());
        }

        u64 TerrainBrushStrokeRecipeBytes(const TerrainBrushStroke &stroke)
        {
            return 256u + u64(stroke._samples.size()) * (sizeof(TerrainStrokeSample) + 24u);
        }

        u64 TerrainSnapshotHistoryBytes(const TerrainData &data)
        {
            u64 bytes = sizeof(TerrainData) + data._heights.size() * sizeof(f32) + data._weights.size() + data._layers.size() * sizeof(TerrainLayer);
            bytes += data._import_source.size() + data._import_encoding.size();
            for (const auto &layer : data._layers)
                bytes += layer._name.size() + layer._guid.ToString().size() + layer._albedo.ToString().size() +
                         layer._normal.ToString().size() + layer._mask.ToString().size();
            for (const auto &mask : data._masks)
                bytes += sizeof(TerrainMask) + mask._name.size() + mask._guid.ToString().size() + mask._values.size();
            return bytes;
        }

        u64 TerrainRecipeHistoryBytes(const TerrainRecipe *recipe)
        {
            if (!recipe)
                return 0u;
            u64 bytes = sizeof(TerrainRecipe);
            if (recipe->_base)
                bytes += sizeof(TerrainRecipeBase) + TerrainSnapshotHistoryBytes(recipe->_base->_data);
            for (const auto &record : recipe->_records)
            {
                if (!record)
                    continue;
                bytes += sizeof(TerrainRecipeRecord) + record->_id.ToString().size() + record->_operations.size() * sizeof(TerrainOperation);
                for (const auto &operation : record->_operations)
                {
                    bytes += operation._region._vertices.size() * sizeof(Math::Vector2f) + operation._profile.size() * sizeof(f32) +
                        operation._stamp._heights.size() * sizeof(f32) + operation._stamp._source_reference.size() + operation._mask_name.size() +
                        operation._rules.size() * sizeof(TerrainPaintRule);
                }
                bytes += record->_brush_stroke._samples.size() * sizeof(TerrainStrokeSample);
            }
            return bytes;
        }

        u64 TerrainRecipeVersionBytes(const TerrainRecipe *recipe)
        {
            if (!recipe)
                return 0u;
            u64 bytes = sizeof(TerrainRecipe) + recipe->_records.capacity() * sizeof(std::shared_ptr<const TerrainRecipeRecord>);
            if (!recipe->_records.empty() && recipe->_records.back())
            {
                const auto &record = *recipe->_records.back();
                bytes += sizeof(TerrainRecipeRecord) + record._operations.capacity() * sizeof(TerrainOperation) + record._id.ToString().size();
                for (const auto &operation : record._operations)
                    bytes += operation._region._vertices.capacity() * sizeof(Math::Vector2f) + operation._profile.capacity() * sizeof(f32) +
                        operation._stamp._heights.capacity() * sizeof(f32) + operation._stamp._source_reference.capacity() +
                        operation._mask_name.capacity() + operation._rules.capacity() * sizeof(TerrainPaintRule);
                bytes += record._brush_stroke._samples.capacity() * sizeof(TerrainStrokeSample);
            }
            return bytes;
        }

        struct TerrainEditPatch
        {
            TerrainEditRect _rect;
            Vector<u8> _before;
            Vector<u8> _after;
        };

        struct TerrainMaskEditPatch
        {
            Guid _mask_guid;
            TerrainEditPatch _patch;
        };

        struct TerrainEditDelta
        {
            Vector<TerrainEditPatch> _height_patches;
            Vector<TerrainEditPatch> _weight_patches;
            Vector<TerrainMaskEditPatch> _mask_patches;
        };

        bool CapturePatch(const u8 *before, const u8 *after, u32 row_stride, u32 texel_bytes, const TerrainEditRect &rect,
                          TerrainEditPatch &patch)
        {
            if (rect.Empty())
                return false;
            const u64 row_bytes = u64(rect._maximum.x - rect._minimum.x) * texel_bytes;
            const u64 byte_count = row_bytes * (rect._maximum.y - rect._minimum.y);
            if (byte_count > std::numeric_limits<size_t>::max())
                return false;
            patch._rect = rect;
            patch._before.resize(static_cast<size_t>(byte_count));
            patch._after.resize(static_cast<size_t>(byte_count));
            const u32 width = rect._maximum.x - rect._minimum.x;
            for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
            {
                const size_t source_offset = size_t(z) * row_stride * texel_bytes + size_t(rect._minimum.x) * texel_bytes;
                const size_t row_offset = size_t(z - rect._minimum.y) * width * texel_bytes;
                std::memcpy(patch._before.data() + row_offset, before + source_offset, static_cast<size_t>(row_bytes));
                std::memcpy(patch._after.data() + row_offset, after + source_offset, static_cast<size_t>(row_bytes));
            }
            return true;
        }

        bool BuildTerrainEditDelta(const TerrainData &before, const TerrainData &after, const TerrainEditResult &result, TerrainEditDelta &delta)
        {
            if (result._mask_metadata_changed || before._masks.size() != after._masks.size())
                return false;
            for (const auto &patch_rect : result._dirty_height_blocks)
            {
                TerrainEditPatch patch;
                if (!CapturePatch(reinterpret_cast<const u8 *>(before._heights.data()), reinterpret_cast<const u8 *>(after._heights.data()),
                                  before._height_resolution.x, sizeof(f32), patch_rect, patch))
                    return false;
                delta._height_patches.push_back(std::move(patch));
            }
            for (const auto &patch_rect : result._dirty_weight_blocks)
            {
                TerrainEditPatch patch;
                if (!CapturePatch(before._weights.data(), after._weights.data(), before._weight_resolution.x, 4u, patch_rect, patch))
                    return false;
                delta._weight_patches.push_back(std::move(patch));
            }
            for (const auto &mask_block : result._dirty_mask_blocks)
            {
                const auto before_mask = std::find_if(before._masks.begin(), before._masks.end(),
                    [&](const auto &mask) { return mask._guid == mask_block._mask_guid; });
                const auto after_mask = std::find_if(after._masks.begin(), after._masks.end(),
                    [&](const auto &mask) { return mask._guid == mask_block._mask_guid; });
                if (before_mask == before._masks.end() || after_mask == after._masks.end() || before_mask->_values.size() != after_mask->_values.size())
                    return false;
                TerrainMaskEditPatch patch;
                patch._mask_guid = mask_block._mask_guid;
                if (!CapturePatch(before_mask->_values.data(), after_mask->_values.data(), before._weight_resolution.x, 1u,
                                  mask_block._rect, patch._patch))
                    return false;
                delta._mask_patches.push_back(std::move(patch));
            }
            return true;
        }

        u64 TerrainDeltaHistoryBytes(const TerrainEditDelta &delta)
        {
            u64 bytes = sizeof(TerrainEditDelta) + delta._height_patches.capacity() * sizeof(TerrainEditPatch) +
                delta._weight_patches.capacity() * sizeof(TerrainEditPatch) + delta._mask_patches.capacity() * sizeof(TerrainMaskEditPatch);
            const auto add_patch = [&](const TerrainEditPatch &patch) { bytes += patch._before.capacity() + patch._after.capacity(); };
            for (const auto &patch : delta._height_patches)
                add_patch(patch);
            for (const auto &patch : delta._weight_patches)
                add_patch(patch);
            for (const auto &patch : delta._mask_patches)
                add_patch(patch._patch);
            return bytes;
        }

        std::shared_ptr<const TerrainPublishedChangeSet> MakeTerrainChangeSet(u64 from_revision, u64 to_revision, u64 source_hash,
                                                                               u64 target_hash, const TerrainEditDelta &delta, bool use_delta,
                                                                               bool layout_changed)
        {
            auto change_set = std::make_shared<TerrainPublishedChangeSet>();
            change_set->_from_snapshot_revision = from_revision;
            change_set->_to_snapshot_revision = to_revision;
            change_set->_source_content_hash = source_hash;
            change_set->_target_content_hash = target_hash;
            change_set->_layout_changed = layout_changed;
            change_set->_terrain_metadata_changed = !use_delta;
            change_set->_mask_metadata_changed = !use_delta;
            if (use_delta)
            {
                for (const auto &patch : delta._height_patches)
                    change_set->_dirty_height_blocks.push_back(patch._rect);
                for (const auto &patch : delta._weight_patches)
                    change_set->_dirty_weight_blocks.push_back(patch._rect);
                for (const auto &patch : delta._mask_patches)
                    change_set->_dirty_mask_blocks.push_back({patch._mask_guid, patch._patch._rect});
            }
            return change_set;
        }

        bool ApplyPatch(u8 *target, u32 row_stride, u32 texel_bytes, const TerrainEditPatch &patch, bool undo)
        {
            const u32 width = patch._rect._maximum.x - patch._rect._minimum.x;
            const u32 height = patch._rect._maximum.y - patch._rect._minimum.y;
            const size_t row_bytes = size_t(width) * texel_bytes;
            if (patch._before.size() != row_bytes * height || patch._after.size() != row_bytes * height)
                return false;
            const auto &expected = undo ? patch._after : patch._before;
            const auto &replacement = undo ? patch._before : patch._after;
            for (u32 row = 0u; row < height; ++row)
            {
                const size_t target_offset = (size_t(patch._rect._minimum.y + row) * row_stride + patch._rect._minimum.x) * texel_bytes;
                const size_t patch_offset = size_t(row) * row_bytes;
                if (std::memcmp(expected.data() + patch_offset, target + target_offset, row_bytes) != 0)
                    return false;
            }
            for (u32 row = 0u; row < height; ++row)
            {
                const size_t target_offset = (size_t(patch._rect._minimum.y + row) * row_stride + patch._rect._minimum.x) * texel_bytes;
                const size_t patch_offset = size_t(row) * row_bytes;
                std::memcpy(target + target_offset, replacement.data() + patch_offset, row_bytes);
            }
            return true;
        }

        bool SameRecipeIdentity(const std::shared_ptr<const TerrainRecipe> &left, const std::shared_ptr<const TerrainRecipe> &right)
        {
            if (left == right)
                return true;
            if (!left || !right || left->_version != right->_version || left->_algorithm_version != right->_algorithm_version ||
                left->_baked_content_hash != right->_baked_content_hash || left->_base != right->_base || left->_records.size() != right->_records.size())
                return false;
            return std::equal(left->_records.begin(), left->_records.end(), right->_records.begin());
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

        TerrainEditResult DifferenceBlocks(const TerrainData &before, const TerrainData &after, const TerrainEditResult &previous,
                                           const TerrainEditResult &latest)
        {
            TerrainEditResult result;
            const auto include = [](TerrainEditRect &rect, u32 x, u32 z)
            {
                if (rect.Empty())
                    rect = {{x, z}, {x + 1u, z + 1u}};
                else
                {
                    rect._minimum.x = std::min(rect._minimum.x, x);
                    rect._minimum.y = std::min(rect._minimum.y, z);
                    rect._maximum.x = std::max(rect._maximum.x, x + 1u);
                    rect._maximum.y = std::max(rect._maximum.y, z + 1u);
                }
            };
            std::set<std::pair<u32, u32>> height_blocks, weight_blocks;
            std::set<std::pair<Guid, std::pair<u32, u32>>> mask_blocks;
            const auto add_rects = [](const Vector<TerrainEditRect> &rects, std::set<std::pair<u32, u32>> &blocks)
            {
                for (const auto &rect : rects)
                    blocks.emplace(rect._minimum.x / kTerrainEditBlockSize, rect._minimum.y / kTerrainEditBlockSize);
            };
            add_rects(previous._dirty_height_blocks, height_blocks);
            add_rects(latest._dirty_height_blocks, height_blocks);
            add_rects(previous._dirty_weight_blocks, weight_blocks);
            add_rects(latest._dirty_weight_blocks, weight_blocks);
            const auto add_mask_blocks = [&](const Vector<TerrainMaskEditBlock> &blocks)
            {
                for (const auto &block : blocks)
                    mask_blocks.emplace(block._mask_guid, std::pair{block._rect._minimum.x / kTerrainEditBlockSize,
                                                                    block._rect._minimum.y / kTerrainEditBlockSize});
            };
            add_mask_blocks(previous._dirty_mask_blocks);
            add_mask_blocks(latest._dirty_mask_blocks);
            auto block_rect = [](u32 x, u32 z, Math::Vector2UInt resolution)
            {
                const Math::Vector2UInt minimum{x * kTerrainEditBlockSize, z * kTerrainEditBlockSize};
                return TerrainEditRect{minimum, {std::min(resolution.x, minimum.x + kTerrainEditBlockSize),
                                                 std::min(resolution.y, minimum.y + kTerrainEditBlockSize)}};
            };
            std::set<std::pair<u32, u32>> tiles;
            const auto add_tiles = [&](const TerrainEditRect &rect, bool heights)
            {
                if (rect.Empty())
                    return;
                for (const auto tile : TerrainDirtyTiles(after, rect._minimum, {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights))
                    tiles.emplace(tile.x, tile.y);
            };
            for (const auto &[block_x, block_z] : height_blocks)
            {
                const auto rect = block_rect(block_x, block_z, after._height_resolution);
                bool changed = false;
                for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
                {
                    for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                    {
                        const size_t index = size_t(z) * after._height_resolution.x + x;
                        if (std::bit_cast<u32>(before._heights[index]) == std::bit_cast<u32>(after._heights[index]))
                            continue;
                        ++result._changed_samples;
                        include(result._dirty_height_samples, x, z);
                        changed = true;
                    }
                }
                if (changed)
                {
                    result._dirty_height_blocks.push_back(rect);
                    add_tiles(rect, true);
                }
            }
            for (const auto &[block_x, block_z] : weight_blocks)
            {
                const auto rect = block_rect(block_x, block_z, after._weight_resolution);
                bool changed = false;
                for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
                {
                    for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                    {
                        const size_t index = (size_t(z) * after._weight_resolution.x + x) * 4u;
                        if (std::equal(before._weights.begin() + index, before._weights.begin() + index + 4u, after._weights.begin() + index))
                            continue;
                        ++result._changed_weight_texels;
                        include(result._dirty_weight_texels, x, z);
                        changed = true;
                    }
                }
                if (changed)
                {
                    result._dirty_weight_blocks.push_back(rect);
                    add_tiles(rect, false);
                }
            }
            result._mask_metadata_changed = before._masks.size() != after._masks.size() ||
                !std::equal(before._masks.begin(), before._masks.end(), after._masks.begin(), after._masks.end(),
                    [](const TerrainMask &left, const TerrainMask &right)
                    { return left._guid == right._guid && left._name == right._name && left._protected == right._protected; });
            for (const auto &[mask_guid, block] : mask_blocks)
            {
                const auto rect = block_rect(block.first, block.second, after._weight_resolution);
                const auto old = std::find_if(before._masks.begin(), before._masks.end(), [&](const auto &mask) { return mask._guid == mask_guid; });
                const auto current = std::find_if(after._masks.begin(), after._masks.end(), [&](const auto &mask) { return mask._guid == mask_guid; });
                bool changed = false;
                for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
                {
                    for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                    {
                        const size_t index = size_t(z) * after._weight_resolution.x + x;
                        const u8 old_value = old == before._masks.end() ? 0u : old->_values[index];
                        const u8 new_value = current == after._masks.end() ? 0u : current->_values[index];
                        if (old_value == new_value)
                            continue;
                        ++result._changed_mask_texels;
                        include(result._dirty_mask_texels, x, z);
                        changed = true;
                    }
                }
                if (changed)
                {
                    result._dirty_mask_blocks.push_back({mask_guid, rect});
                    add_tiles(rect, false);
                }
            }
            for (const auto &[x, z] : tiles)
                result._affected_tiles.push_back({x, z});
            return result;
        }

        class TerrainEditCommand final : public IEditorCommand
        {
        public:
            TerrainEditCommand(Guid guid, Ref<const TerrainAsset> before, Ref<const TerrainAsset> after, u64 before_hash, u64 after_hash,
                               TerrainEditDelta delta, bool use_delta, std::shared_ptr<TerrainEditLineage> lineage,
                               std::shared_ptr<TerrainHistoryBudget> history, u64 bytes, AssetResidencyPin pin)
                : _guid(std::move(guid)), _before_hash(before_hash), _after_hash(after_hash),
                  _before_recipe(before->GetRecipe()), _after_recipe(after->GetRecipe()), _delta(std::move(delta)), _use_delta(use_delta),
                  _name(before->Name()), _before(use_delta ? nullptr : std::move(before)),
                  _after(use_delta ? nullptr : after), _pending_initial_after(std::move(after)),
                  _lineage(std::move(lineage)), _history(std::move(history)), _bytes(bytes), _pin(std::move(pin))
            {
                _history->_used_bytes += _bytes;
            }

            ~TerrainEditCommand() override { _history->_used_bytes -= _bytes; }
            StringView Name() const override { return "TerrainEdit"; }
            u64 HistoryCostBytes() const override { return _bytes; }
            EditorCommandResult Validate(EditorCommandContext &) override
            {
                auto result = Check(false);
                _execute_validated = result._success;
                return result;
            }
            EditorCommandResult Execute(EditorCommandContext &) override
            {
                return Publish(false, std::exchange(_execute_validated, false));
            }
            EditorCommandResult Undo(EditorCommandContext &) override { return Publish(true); }

        private:
            u64 CurrentSnapshotHash(const Ref<const TerrainAsset> &current) const
            {
                if (_lineage->_snapshot_object_id == current->ID() && _lineage->_snapshot_content_hash != 0u)
                    return _lineage->_snapshot_content_hash;
                return TerrainContentHash(current->GetData());
            }

            EditorCommandResult Check(bool undo) const
            {
                String error;
                if (!EditingAllowed(&error))
                    return {false, "terrain_edit_unavailable", error};
                auto &resources = AssetSystem::Get();
                const auto record = resources.Database().Find(_guid);
                if (!record || record->_type != TerrainAsset::StaticType() || record->_sub_asset || resources.Storage().IsReadOnly(record->_domain))
                    return {false, "terrain_not_writable", "Terrain asset is missing or not writable"};
                const auto current = _lineage->_handle.Resolve();
                if (!_pin || !_lineage->_handle.IsValid() || !current)
                    return {false, "terrain_revision_conflict", "Terrain asset handle or residency pin is no longer valid"};
                const u64 edit_revision = resources.Authoring().EditState(_guid)._revision;
                const u64 snapshot_revision = _lineage->_handle.GetRevision();
                const u64 expected_hash = undo ? _after_hash : _before_hash;
                const auto &expected_recipe = undo ? _after_recipe : _before_recipe;
                const u64 current_hash = CurrentSnapshotHash(current);
                if (edit_revision != _lineage->_edit_revision || snapshot_revision != _lineage->_snapshot_revision ||
                    current_hash != expected_hash || !SameRecipeIdentity(current->GetRecipe(), expected_recipe))
                    return {false, "terrain_revision_conflict", std::format(
                        "Terrain asset changed outside this editing history (edit {} expected {}, snapshot {} expected {}, content match {}); "
                        "Undo/Redo did not overwrite it", edit_revision, _lineage->_edit_revision, snapshot_revision,
                        _lineage->_snapshot_revision, current_hash == expected_hash)};
                return {true, {}, {}};
            }

            EditorCommandResult Publish(bool undo, bool already_checked = false)
            {
                if (!already_checked)
                {
                    auto checked = Check(undo);
                    if (!checked._success)
                        return checked;
                }
                const u64 replacement_hash = undo ? _before_hash : _after_hash;
                Ref<TerrainAsset> candidate;
                auto prebuilt = !undo ? std::exchange(_pending_initial_after, nullptr) : nullptr;
                if (prebuilt && (!prebuilt->GetPublishedChangeSet() ||
                    prebuilt->GetPublishedChangeSet()->_from_snapshot_revision == _lineage->_snapshot_revision))
                {
                    candidate = std::const_pointer_cast<TerrainAsset>(std::move(prebuilt));
                }
                else
                {
                    const auto current = _lineage->_handle.Resolve();
                    TerrainData data;
                    if (!_use_delta)
                        data = undo ? _before->GetData() : _after->GetData();
                    else
                    {
                        data = current->GetData();
                        for (const auto &patch : _delta._height_patches)
                        {
                            if (!ApplyPatch(reinterpret_cast<u8 *>(data._heights.data()), data._height_resolution.x, sizeof(f32), patch, undo))
                                return {false, "terrain_delta_conflict", "Terrain height patch no longer matches the expected version"};
                        }
                        for (const auto &patch : _delta._weight_patches)
                        {
                            if (!ApplyPatch(data._weights.data(), data._weight_resolution.x, 4u, patch, undo))
                                return {false, "terrain_delta_conflict", "Terrain weight patch no longer matches the expected version"};
                        }
                        for (const auto &mask_patch : _delta._mask_patches)
                        {
                            const auto mask = std::find_if(data._masks.begin(), data._masks.end(),
                                [&](const auto &item) { return item._guid == mask_patch._mask_guid; });
                            if (mask == data._masks.end() || !ApplyPatch(mask->_values.data(), data._weight_resolution.x, 1u, mask_patch._patch, undo))
                                return {false, "terrain_delta_conflict", "Terrain mask patch no longer matches the expected version"};
                        }
                    }
                    if (TerrainContentHash(data) != replacement_hash)
                        return {false, "terrain_delta_invalid", "Terrain patch result hash differs from the retained authoring state"};
                    const u64 source_hash = undo ? _after_hash : _before_hash;
                    const auto &replacement_recipe = undo ? _before_recipe : _after_recipe;
                    const bool layout_changed = !SameLayout(current->GetData(), data);
                    // Always construct a new sealed object. Undo restores exact bytes but never reuses an old revision or mutates a published snapshot.
                    candidate = MakeRef<TerrainAsset>(_name);
                    String error;
                    if (!candidate->SetData(std::move(data), &error, replacement_recipe,
                        MakeTerrainChangeSet(_lineage->_snapshot_revision, _lineage->_snapshot_revision + 1u, source_hash, replacement_hash,
                                             _delta, _use_delta, layout_changed)))
                        return {false, "terrain_candidate_invalid", error};
                }
                String error;
                AssetEditPublication publication;
                if (!AssetSystem::Get().Authoring().PublishEditedAsset(_guid, candidate, _lineage->_edit_revision,
                    _lineage->_snapshot_revision, error, {}, &publication))
                    return {false, "terrain_publish_failed", error};
                _lineage->_edit_revision = publication._revision;
                _lineage->_snapshot_revision = publication._snapshot_revision;
                _lineage->_snapshot_object_id = candidate->ID();
                _lineage->_snapshot_content_hash = replacement_hash;
                return {true, {}, {}};
            }

            Guid _guid;
            u64 _before_hash = 0u;
            u64 _after_hash = 0u;
            std::shared_ptr<const TerrainRecipe> _before_recipe;
            std::shared_ptr<const TerrainRecipe> _after_recipe;
            TerrainEditDelta _delta;
            bool _use_delta = false;
            bool _execute_validated = false;
            String _name;
            Ref<const TerrainAsset> _before;
            Ref<const TerrainAsset> _after;
            Ref<const TerrainAsset> _pending_initial_after;
            std::shared_ptr<TerrainEditLineage> _lineage;
            std::shared_ptr<TerrainHistoryBudget> _history;
            u64 _bytes = 0u;
            AssetResidencyPin _pin;
        };
    }

    TerrainEditSession::TerrainEditSession(std::shared_ptr<TerrainHistoryBudget> history)
        : _history(history ? std::move(history) : SharedHistoryBudget()) {}

    std::shared_ptr<TerrainHistoryBudget> TerrainEditSession::SharedHistoryBudget()
    {
        static auto s_history = std::make_shared<TerrainHistoryBudget>();
        return s_history;
    }

    void ClearSharedTerrainHistory()
    {
        TerrainEditSession::SharedHistoryBudget()->_lineages.clear();
    }

    void TerrainEditSession::ResetAccumulatedDiff()
    {
        _accumulated_height_blocks.clear();
        _accumulated_weight_blocks.clear();
    }

    void TerrainEditSession::SeedAccumulatedDiffFromResult(const TerrainData &before, const TerrainData &after, const TerrainEditResult &result)
    {
        ResetAccumulatedDiff();
        _last_result = result;
        if (!result._dirty_mask_blocks.empty() || result._mask_metadata_changed)
            return;
        UpdateAccumulatedStrokeDiff(before, after, result);
    }

    void TerrainEditSession::UpdateAccumulatedStrokeDiff(const TerrainData &before, const TerrainData &after, const TerrainEditResult &latest)
    {
        if (!latest._dirty_mask_blocks.empty() || latest._mask_metadata_changed ||
            !_last_result._dirty_mask_blocks.empty() || _last_result._mask_metadata_changed)
        {
            _last_result = DifferenceBlocks(before, after, _last_result, latest);
            ResetAccumulatedDiff();
            return;
        }
        const auto include_rect = [](TerrainEditRect &target, const TerrainEditRect &source)
        {
            if (source.Empty())
                return;
            if (target.Empty())
                target = source;
            else
            {
                target._minimum.x = std::min(target._minimum.x, source._minimum.x);
                target._minimum.y = std::min(target._minimum.y, source._minimum.y);
                target._maximum.x = std::max(target._maximum.x, source._maximum.x);
                target._maximum.y = std::max(target._maximum.y, source._maximum.y);
            }
        };
        const auto include_point = [](TerrainEditRect &rect, u32 x, u32 z)
        {
            if (rect.Empty())
                rect = {{x, z}, {x + 1u, z + 1u}};
            else
            {
                rect._minimum.x = std::min(rect._minimum.x, x);
                rect._minimum.y = std::min(rect._minimum.y, z);
                rect._maximum.x = std::max(rect._maximum.x, x + 1u);
                rect._maximum.y = std::max(rect._maximum.y, z + 1u);
            }
        };
        const f32 *before_heights = before._heights.data();
        const f32 *after_heights = after._heights.data();
        for (const auto &rect : latest._dirty_height_blocks)
        {
            if (rect.Empty())
                continue;
            const std::pair<u32, u32> key{rect._minimum.x / kTerrainEditBlockSize, rect._minimum.y / kTerrainEditBlockSize};
            BlockDiffSummary summary;
            summary._block_rect = rect;
            for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
            {
                const size_t row_base = size_t(z) * after._height_resolution.x;
                for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                {
                    const size_t index = row_base + x;
                    if (std::bit_cast<u32>(before_heights[index]) == std::bit_cast<u32>(after_heights[index]))
                        continue;
                    ++summary._changed_count;
                    include_point(summary._dirty_rect, x, z);
                }
            }
            if (summary._changed_count == 0u)
                _accumulated_height_blocks.erase(key);
            else
                _accumulated_height_blocks[key] = summary;
        }
        const u8 *before_weights = before._weights.data();
        const u8 *after_weights = after._weights.data();
        for (const auto &rect : latest._dirty_weight_blocks)
        {
            if (rect.Empty())
                continue;
            const std::pair<u32, u32> key{rect._minimum.x / kTerrainEditBlockSize, rect._minimum.y / kTerrainEditBlockSize};
            BlockDiffSummary summary;
            summary._block_rect = rect;
            for (u32 z = rect._minimum.y; z < rect._maximum.y; ++z)
            {
                const size_t row_base = size_t(z) * after._weight_resolution.x;
                for (u32 x = rect._minimum.x; x < rect._maximum.x; ++x)
                {
                    const size_t index = (row_base + x) * 4u;
                    if (std::memcmp(before_weights + index, after_weights + index, 4u) == 0)
                        continue;
                    ++summary._changed_count;
                    include_point(summary._dirty_rect, x, z);
                }
            }
            if (summary._changed_count == 0u)
                _accumulated_weight_blocks.erase(key);
            else
                _accumulated_weight_blocks[key] = summary;
        }

        TerrainEditResult accumulated;
        std::set<std::pair<u32, u32>> tiles;
        const auto add_tiles = [&](const TerrainEditRect &rect, bool heights)
        {
            if (rect.Empty())
                return;
            for (const auto tile : TerrainDirtyTiles(after, rect._minimum, {rect._maximum.x - 1u, rect._maximum.y - 1u}, heights))
                tiles.emplace(tile.x, tile.y);
        };
        accumulated._dirty_height_blocks.reserve(_accumulated_height_blocks.size());
        for (const auto &[key, summary] : _accumulated_height_blocks)
        {
            (void) key;
            accumulated._changed_samples += summary._changed_count;
            include_rect(accumulated._dirty_height_samples, summary._dirty_rect);
            accumulated._dirty_height_blocks.push_back(summary._block_rect);
            add_tiles(summary._block_rect, true);
        }
        accumulated._dirty_weight_blocks.reserve(_accumulated_weight_blocks.size());
        for (const auto &[key, summary] : _accumulated_weight_blocks)
        {
            (void) key;
            accumulated._changed_weight_texels += summary._changed_count;
            include_rect(accumulated._dirty_weight_texels, summary._dirty_rect);
            accumulated._dirty_weight_blocks.push_back(summary._block_rect);
            add_tiles(summary._block_rect, false);
        }
        accumulated._affected_tiles.reserve(tiles.size());
        for (const auto &[x, z] : tiles)
            accumulated._affected_tiles.push_back({x, z});
        _last_result = std::move(accumulated);
    }

    void TerrainEditSession::RebuildRecipeCaches()
    {
        _stroke_operation_ids.clear();
        _recipe_operation_count = 0u;
        _recipe_sample_count = 0u;
        _recipe_estimated_bytes = 1024u;
        for (const auto &record : _recipe._records)
        {
            if (!record)
                continue;
            if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
            {
                _recipe_sample_count += record->_brush_stroke._samples.size();
                _recipe_estimated_bytes += TerrainBrushStrokeRecipeBytes(record->_brush_stroke);
                continue;
            }
            if (record->_kind == TerrainRecipeRecord::EKind::kLayerConfig)
            {
                _recipe_estimated_bytes += 1024u + record->_layer_config._name.size();
                continue;
            }
            _recipe_operation_count += record->_operations.size();
            _recipe_estimated_bytes += 128u;
            for (const auto &operation : record->_operations)
            {
                _stroke_operation_ids.insert(operation._id);
                _recipe_estimated_bytes += TerrainOperationRecipeBytes(operation);
            }
        }
    }

    bool TerrainEditSession::Begin(const Guid &guid, String *error, bool reset_recipe)
    {
        if (!reset_recipe && _active && !_stroke_batch_active && !_explicit_history_change && _guid == guid)
        {
            if (CheckCurrent(error))
                return true;
            Cancel();
        }
        Cancel();
        if (!EditingAllowed(error))
            return false;
        auto &resources = AssetSystem::Get();
        const auto record = resources.Database().Find(guid);
        if (!record || record->_type != TerrainAsset::StaticType() || record->_sub_asset || resources.Storage().IsReadOnly(record->_domain))
            return Fail(error, "Terrain asset is missing or read-only");
        auto snapshot = resources.LoadSnapshot<TerrainAsset>(guid);
        auto pin = resources.PinAsset(guid, EAssetPinReason::kEditSession);
        if (!snapshot || !pin)
            return Fail(error, "Terrain asset could not be retained for editing");
        const auto handle = resources.GetHandle<TerrainAsset>(guid);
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
        const u64 snapshot_hash = (lineage->_snapshot_object_id == snapshot->ID() && lineage->_snapshot_content_hash != 0u)
            ? lineage->_snapshot_content_hash
            : TerrainContentHash(snapshot->GetData());
        TerrainRecipe recipe;
        if (reset_recipe || !snapshot->GetRecipe())
        {
            auto base = std::make_shared<TerrainRecipeBase>();
            base->_data = snapshot->GetData();
            base->_content_hash = snapshot_hash;
            recipe._base = std::move(base);
            recipe._baked_content_hash = snapshot_hash;
        }
        else
            recipe = *snapshot->GetRecipe();
        if (!recipe._base || !SameLayout(recipe._base->_data, snapshot->GetData()))
            return Fail(error, "Terrain recipe base layout differs from baked layout; resize is not supported");
        if (recipe._baked_content_hash != snapshot_hash)
            return Fail(error, "Terrain recipe is stale: baked content differs; explicitly reset/rebase before editing");
        lineage->_snapshot_object_id = snapshot->ID();
        lineage->_snapshot_content_hash = snapshot_hash;
        _guid = guid;
        _snapshot = std::move(snapshot);
        _residency_pin = std::move(pin);
        _working = _snapshot->GetData();
        _recipe = std::move(recipe);
        RebuildRecipeCaches();
        _lineage = lineage;
        _edit_revision = edit_revision;
        _snapshot_revision = handle.GetRevision();
        _snapshot_content_hash = snapshot_hash;
        _last_result = {};
        _last_commit = {};
        ResetAccumulatedDiff();
        _stroke_batch_active = false;
        _stroke_recipe_bytes = 0u;
        _stroke_delta_estimate = 0u;
        _stroke_preview_sequence = 0u;
        _stroke_operations.clear();
        _stroke_brush.reset();
        _stroke_brush_accumulator = {};
        _stroke_preview_result = {};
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
        const auto &resources = AssetSystem::Get();
        if (!_lineage->_handle.IsValid() || _lineage->_handle.GetRevision() != _snapshot_revision ||
            resources.Authoring().EditState(_guid)._revision != _edit_revision)
            return Fail(error, "Terrain snapshot or editing revision changed during preview");
        return true;
    }

    bool TerrainEditSession::Apply(std::span<const TerrainOperation> operations, String *error, const TerrainEditBudget &budget)
    {
        if (!CheckCurrent(error))
            return false;
        if (_stroke_batch_active)
            return Fail(error, "Use ApplyStrokeSamples while a stroke batch is active");
        if (operations.empty())
        {
            if (error)
                error->clear();
            return true;
        }
        if (operations.size() > budget._max_operations || _recipe._records.size() >= 16384u)
            return Fail(error, "Terrain request operation or recipe record limit exceeded");
        if (_recipe_estimated_bytes > 32ull * 1024ull * 1024ull || _recipe_operation_count > 1'000'000u ||
            _recipe_sample_count > 1'000'000u - _recipe_operation_count ||
            operations.size() > 1'000'000u - _recipe_operation_count - _recipe_sample_count)
            return Fail(error, "Terrain recipe cumulative operation limit exceeded");
        if (_recipe_estimated_bytes > 32ull * 1024ull * 1024ull - 128u)
            return Fail(error, "Terrain recipe record metadata exceeds 32 MiB");
        u64 estimated_recipe_bytes = _recipe_estimated_bytes + 128u;
        std::set<Guid> batch_ids;
        for (const auto &operation : operations)
        {
            if (operation._id.IsEmpty() || _stroke_operation_ids.contains(operation._id) || !batch_ids.insert(operation._id).second)
                return Fail(error, "Terrain recipe operation ID already exists in an earlier record");
            const u64 estimate = TerrainOperationRecipeBytes(operation);
            if (estimate > 32ull * 1024ull * 1024ull - estimated_recipe_bytes)
                return Fail(error, "Terrain recipe record metadata exceeds 32 MiB");
            estimated_recipe_bytes += estimate;
        }
        TerrainData candidate;
        TerrainEditResult result;
        if (!ApplyTerrainOperations(_working, operations, candidate, result, error, budget))
            return false;
        if (!result.Changed())
        {
            if (error)
                error->clear();
            return true; // No change adds neither recipe entries, publication nor Undo history.
        }
        auto recipe = _recipe;
        auto record = std::make_shared<TerrainRecipeRecord>();
        record->_id = Guid::Generate();
        record->_operations.assign(operations.begin(), operations.end());
        recipe._records.push_back(std::move(record));
        recipe._baked_content_hash = TerrainContentHash(candidate);
        UpdateAccumulatedStrokeDiff(_snapshot->GetData(), candidate, result);
        _allow_protected_commit = _allow_protected_commit || budget._allow_protected;
        _working = std::move(candidate);
        _recipe = std::move(recipe);
        _stroke_operation_ids.insert(batch_ids.begin(), batch_ids.end());
        _recipe_operation_count += operations.size();
        _recipe_estimated_bytes = estimated_recipe_bytes;
        return true;
    }

    bool TerrainEditSession::BeginStroke(String *error)
    {
        if (!CheckCurrent(error))
            return false;
        if (_stroke_batch_active || _explicit_history_change)
            return Fail(error, "A stroke batch cannot start during another Terrain edit mode");
        _stroke_operations.clear();
        _stroke_brush.reset();
        _stroke_brush_accumulator = {};
        _stroke_recipe_bytes = 128u;
        _stroke_delta_estimate = 0u;
        _stroke_batch_active = true;
        if (error)
            error->clear();
        return true;
    }

    bool TerrainEditSession::BeginBrushStroke(const TerrainBrushSettings &settings, String *error)
    {
        if (!CheckCurrent(error) || !ValidateTerrainBrushSettings(settings, _working, error))
            return false;
        if (!BeginStroke(error))
            return false;
        _stroke_brush.emplace();
        _stroke_brush->_settings = settings;
        _stroke_recipe_bytes = TerrainBrushStrokeRecipeBytes(*_stroke_brush);
        return true;
    }

    bool TerrainEditSession::ApplyStrokeSamples(std::span<const TerrainOperation> operations, String *error,
                                                const TerrainEditBudget &budget)
    {
        if (!CheckCurrent(error))
            return false;
        if (!_stroke_batch_active || _stroke_brush)
            return Fail(error, "No active Terrain stroke batch");
        if (operations.empty())
        {
            if (error)
                error->clear();
            return true;
        }
        if (_stroke_operations.size() > 4096u || operations.size() > 4096u - _stroke_operations.size() ||
            operations.size() > budget._max_operations || _recipe._records.size() >= 16384u || _stroke_operation_ids.size() > 1'000'000u ||
            _recipe_sample_count > 1'000'000u - _stroke_operation_ids.size() ||
            operations.size() > 1'000'000u - _stroke_operation_ids.size() - _recipe_sample_count)
            return Fail(error, "Terrain stroke exceeds its explicit 4096 operation or Recipe record limit");
        std::set<Guid> batch_ids;
        u64 stroke_recipe_bytes = _stroke_recipe_bytes;
        if (_recipe_estimated_bytes > 32ull * 1024ull * 1024ull ||
            stroke_recipe_bytes > 32ull * 1024ull * 1024ull - _recipe_estimated_bytes)
            return Fail(error, "Terrain stroke Recipe record exceeds 32 MiB");
        for (const auto &operation : operations)
        {
            if (operation._id.IsEmpty() || _stroke_operation_ids.contains(operation._id) || !batch_ids.insert(operation._id).second)
                return Fail(error, "Terrain stroke operation ID is empty or already used");
            const u64 estimate = 4096u + u64(operation._stamp._heights.size()) * 32u + u64(operation._profile.size()) * 32u +
                u64(operation._region._vertices.size()) * 64u + u64(operation._rules.size()) * 512u +
                6u * (operation._stamp._source_reference.size() + operation._mask_name.size());
            if (estimate > 32ull * 1024ull * 1024ull - _recipe_estimated_bytes - stroke_recipe_bytes)
                return Fail(error, "Terrain stroke Recipe record exceeds 32 MiB");
            stroke_recipe_bytes += estimate;
        }
        const u64 recipe_bytes = _recipe_estimated_bytes + stroke_recipe_bytes;
        const auto compute_delta_estimate = [](const TerrainEditResult &accumulated)
        {
            u64 delta_estimate = sizeof(TerrainEditCommand);
            const auto add_bytes = [&delta_estimate](const Vector<TerrainEditRect> &rects, u32 bytes_per_sample)
            {
                for (const auto &rect : rects)
                {
                    const u64 width = rect._maximum.x - rect._minimum.x;
                    const u64 height = rect._maximum.y - rect._minimum.y;
                    delta_estimate += width * height * bytes_per_sample * 2u + sizeof(TerrainEditRect);
                }
            };
            add_bytes(accumulated._dirty_height_blocks, sizeof(f32));
            add_bytes(accumulated._dirty_weight_blocks, 4u);
            return delta_estimate;
        };

        // Guard Undo budget before mutating _working in-place when already near the limit.
        const u64 max_block_bytes = u64(kTerrainEditBlockSize) * kTerrainEditBlockSize * 4u * 2u + sizeof(TerrainEditRect);
        const u64 potential_extra = u64(operations.size()) * 4u * max_block_bytes;
        const bool check_budget_with_copy = _stroke_delta_estimate + recipe_bytes + potential_extra > _history->_limit_bytes;

        TerrainEditResult result;
        if (check_budget_with_copy)
        {
            TerrainData candidate;
            if (!ApplyTerrainOperations(_working, operations, candidate, result, error, budget))
                return false;
            if (!result.Changed())
            {
                if (error)
                    error->clear();
                return true;
            }
            TerrainEditResult accumulated = DifferenceBlocks(_snapshot->GetData(), candidate, _last_result, result);
            const u64 delta_estimate = compute_delta_estimate(accumulated);
            if (delta_estimate + recipe_bytes > _history->_limit_bytes)
                return Fail(error, "Terrain stroke Delta and Recipe estimate exceed the shared Undo budget");
            _last_result = std::move(accumulated);
            _stroke_delta_estimate = delta_estimate;
            _working = std::move(candidate);
            SeedAccumulatedDiffFromResult(_snapshot->GetData(), _working, _last_result);
        }
        else
        {
            if (!ApplyTerrainOperationsIncremental(_working, operations, result, error, budget))
                return false;
            if (!result.Changed())
            {
                if (error)
                    error->clear();
                return true;
            }
            UpdateAccumulatedStrokeDiff(_snapshot->GetData(), _working, result);
            _stroke_delta_estimate = compute_delta_estimate(_last_result);
        }

        const auto append_preview_blocks = [](const Vector<TerrainEditRect> &source, Vector<TerrainEditRect> &target)
        {
            for (const auto &rect : source)
            {
                if (std::none_of(target.begin(), target.end(), [&](const TerrainEditRect &existing)
                    { return existing._minimum == rect._minimum; }))
                    target.push_back(rect);
            }
        };
        append_preview_blocks(result._dirty_height_blocks, _stroke_preview_result._dirty_height_blocks);
        append_preview_blocks(result._dirty_weight_blocks, _stroke_preview_result._dirty_weight_blocks);

        _stroke_operations.insert(_stroke_operations.end(), operations.begin(), operations.end());
        _stroke_operation_ids.insert(batch_ids.begin(), batch_ids.end());
        _stroke_recipe_bytes = stroke_recipe_bytes;
        _allow_protected_commit = _allow_protected_commit || budget._allow_protected;
        if (error)
            error->clear();
        return true;
    }

    bool TerrainEditSession::ApplyBrushStrokeSamples(std::span<const TerrainStrokeSample> samples, String *error,
                                                      const TerrainEditBudget &budget)
    {
        if (!CheckCurrent(error))
            return false;
        if (!_stroke_batch_active || !_stroke_brush)
            return Fail(error, "No active Terrain BrushStroke record");
        if (samples.empty())
        {
            if (error)
                error->clear();
            return true;
        }
        const u64 current_stroke_samples = _stroke_brush->_samples.size();
        if (current_stroke_samples > 65536u || samples.size() > 65536u - current_stroke_samples || _recipe._records.size() >= 16384u)
            return Fail(error, "Terrain brush stroke exceeds its 65536 sample or Recipe record limit");
        const u64 total_samples = _recipe_sample_count + current_stroke_samples;
        if (_recipe_estimated_bytes > 32ull * 1024ull * 1024ull || total_samples > 1'000'000u ||
            samples.size() > 1'000'000u - total_samples ||
            _recipe_operation_count > 1'000'000u - total_samples - samples.size())
            return Fail(error, "Terrain recipe cumulative operation and brush sample limit exceeded");
        const u64 recipe_bytes = _recipe_estimated_bytes + _stroke_recipe_bytes;
        if (recipe_bytes > 32ull * 1024ull * 1024ull)
            return Fail(error, "Terrain brush Recipe record exceeds 32 MiB");
        const u64 sample_bytes = u64(samples.size()) * (sizeof(TerrainStrokeSample) + 24u);
        if (sample_bytes > 32ull * 1024ull * 1024ull - recipe_bytes)
            return Fail(error, "Terrain brush Recipe record exceeds 32 MiB");
        TerrainEditResult result;
        if (!ApplyTerrainBrushSamplesIncremental(_working, _stroke_brush->_settings, samples, _stroke_brush_accumulator,
                                                  result, error, budget))
            return false;
        if (result.Changed())
        {
            UpdateAccumulatedStrokeDiff(_snapshot->GetData(), _working, result);
            const auto estimate_delta = [](const TerrainEditResult &accumulated)
            {
                u64 bytes = sizeof(TerrainEditCommand);
                const auto add_bytes = [&bytes](const Vector<TerrainEditRect> &rects, u32 sample_bytes)
                {
                    for (const auto &rect : rects)
                        bytes += u64(rect._maximum.x - rect._minimum.x) * (rect._maximum.y - rect._minimum.y) *
                            sample_bytes * 2u + sizeof(TerrainEditRect);
                };
                add_bytes(accumulated._dirty_height_blocks, sizeof(f32));
                add_bytes(accumulated._dirty_weight_blocks, 4u);
                return bytes;
            };
            _stroke_delta_estimate = estimate_delta(_last_result);
            const auto append_blocks = [](const Vector<TerrainEditRect> &source, Vector<TerrainEditRect> &target)
            {
                for (const auto &rect : source)
                {
                    if (std::none_of(target.begin(), target.end(), [&](const TerrainEditRect &existing)
                        { return existing._minimum == rect._minimum; }))
                        target.push_back(rect);
                }
            };
            append_blocks(result._dirty_height_blocks, _stroke_preview_result._dirty_height_blocks);
            append_blocks(result._dirty_weight_blocks, _stroke_preview_result._dirty_weight_blocks);
        }
        _stroke_brush->_samples.insert(_stroke_brush->_samples.end(), samples.begin(), samples.end());
        _stroke_recipe_bytes = TerrainBrushStrokeRecipeBytes(*_stroke_brush);
        if (error)
            error->clear();
        return true;
    }

    bool TerrainEditSession::CollectPreviewUpdate(ObjectId scene_identity, u64 session_generation, TerrainRenderUpdate &update,
                                                  String *error)
    {
        if (!CheckCurrent(error))
            return false;
        if (!_stroke_batch_active)
            return Fail(error, "No active Terrain stroke preview");
        if (_stroke_preview_result._dirty_height_blocks.empty() && _stroke_preview_result._dirty_weight_blocks.empty())
        {
            update = {};
            if (error)
                error->clear();
            return true;
        }
        update = {};
        update._asset_guid = _guid;
        update._scene_identity = scene_identity;
        update._base_revision = _snapshot_revision;
        update._session_generation = session_generation;
        update._from_sequence = _stroke_preview_sequence;
        update._sequence = _stroke_preview_sequence + 1u;
        update._signal = ETerrainPreviewSignal::kUpdate;
        const auto copy_patches = [&](const Vector<TerrainEditRect> &rects, u32 bytes_per_sample, u32 resolution_x,
                                      const u8 *source, Vector<TerrainPreviewPatch> &patches)
        {
            for (const auto &rect : rects)
            {
                TerrainPreviewPatch patch;
                patch._rect = rect;
                const u32 width = rect._maximum.x - rect._minimum.x;
                const u32 height = rect._maximum.y - rect._minimum.y;
                patch._row_pitch = width * bytes_per_sample;
                patch._bytes.resize(static_cast<size_t>(patch._row_pitch) * height);
                const size_t row_bytes = patch._row_pitch;
                for (u32 row = 0u; row < height; ++row)
                {
                    const size_t source_offset = (static_cast<size_t>(rect._minimum.y + row) * resolution_x + rect._minimum.x) * bytes_per_sample;
                    std::memcpy(patch._bytes.data() + static_cast<size_t>(row) * row_bytes, source + source_offset, row_bytes);
                }
                patches.push_back(std::move(patch));
            }
        };
        copy_patches(_stroke_preview_result._dirty_height_blocks, sizeof(f32), _working._height_resolution.x,
                     reinterpret_cast<const u8 *>(_working._heights.data()), update._height_patches);
        copy_patches(_stroke_preview_result._dirty_weight_blocks, 4u, _working._weight_resolution.x,
                     _working._weights.data(), update._weight_patches);
        if (error)
            error->clear();
        return true;
    }

    bool TerrainEditSession::AcknowledgePreviewUpdate(u64 sequence)
    {
        if (!CheckCurrent(nullptr) || !_stroke_batch_active || sequence != _stroke_preview_sequence + 1u ||
            (_stroke_preview_result._dirty_height_blocks.empty() && _stroke_preview_result._dirty_weight_blocks.empty()))
            return false;
        _stroke_preview_sequence = sequence;
        _stroke_preview_result = {};
        return true;
    }

    bool TerrainEditSession::Replay(const TerrainRecipe &recipe, String *error, const TerrainEditBudget &budget)
    {
        if (!CheckCurrent(error))
            return false;
        TerrainRecipe requested = recipe;
        TerrainRecipe current_recipe = _recipe;
        requested._baked_content_hash = 0u;
        current_recipe._baked_content_hash = 0u;
        Vector<u8> requested_bytes, current_bytes;
        if (SerializeTerrainRecipeSidecar(requested, requested_bytes, nullptr) &&
            SerializeTerrainRecipeSidecar(current_recipe, current_bytes, nullptr) && requested_bytes == current_bytes &&
            TerrainContentHash(_working) == _recipe._baked_content_hash)
        {
            if (error)
                error->clear();
            return true;
        }
        TerrainData candidate;
        TerrainEditResult result;
        if (!recipe._base || !SameLayout(recipe._base->_data, _snapshot->GetData()))
            return Fail(error, "Terrain recipe replay cannot resize the existing baked terrain");
        if (!ReplayTerrainRecipe(recipe, candidate, result, error, budget))
            return false;
        if (!ValidateTerrainProtectedChanges(_working, candidate, budget._allow_protected, error))
            return false;
        auto updated_recipe = recipe;
        updated_recipe._baked_content_hash = TerrainContentHash(candidate);
        _last_result = Difference(_snapshot->GetData(), candidate);
        ResetAccumulatedDiff();
        _working = std::move(candidate);
        _recipe = std::move(updated_recipe);
        RebuildRecipeCaches();
        _allow_protected_commit = _allow_protected_commit || budget._allow_protected;
        _explicit_history_change = true;
        return true;
    }

    bool TerrainEditSession::Replay(const TerrainRecipeV1 &recipe, String *error, const TerrainEditBudget &budget)
    {
        TerrainRecipeV1 requested = recipe;
        TerrainRecipeV1 current;
        if (ExportTerrainRecipeV1(_recipe, current, error))
        {
            requested._baked_content_hash = 0u;
            current._baked_content_hash = 0u;
            String requested_json, current_json;
            if (SerializeTerrainRecipe(requested, requested_json, error) && SerializeTerrainRecipe(current, current_json, error) &&
                requested_json == current_json && TerrainContentHash(_working) == _recipe._baked_content_hash)
            {
                if (error)
                    error->clear();
                return true;
            }
        }
        auto candidate = std::move(requested);
        candidate._baked_content_hash = 0u;
        return Replay(UpgradeTerrainRecipe(candidate), error, budget);
    }

    bool TerrainEditSession::ConfigureLayer(const Guid &layer_guid, TerrainLayer configuration, String *error)
    {
        if (!CheckCurrent(error) || _stroke_batch_active)
            return Fail(error, "Terrain layer configuration requires an idle edit session");
        auto layer = std::find_if(_working._layers.begin(), _working._layers.end(),
            [&](const TerrainLayer &item) { return item._guid == layer_guid; });
        if (layer == _working._layers.end() || configuration._guid != layer_guid)
            return Fail(error, "Terrain layer configuration target identity is invalid");
        if (layer->_name == configuration._name && layer->_albedo == configuration._albedo && layer->_normal == configuration._normal &&
            layer->_mask == configuration._mask && layer->_tile_size == configuration._tile_size &&
            layer->_roughness == configuration._roughness && layer->_normal_strength == configuration._normal_strength)
        {
            if (error)
                error->clear();
            return true;
        }
        TerrainData checked = _working;
        auto checked_layer = std::find_if(checked._layers.begin(), checked._layers.end(),
            [&](const TerrainLayer &item) { return item._guid == layer_guid; });
        *checked_layer = configuration;
        if (!ValidateTerrainMetadata(checked, error))
            return false;
        auto record = std::make_shared<TerrainRecipeRecord>();
        record->_id = Guid::Generate();
        record->_kind = TerrainRecipeRecord::EKind::kLayerConfig;
        record->_layer_guid = layer_guid;
        record->_layer_config = configuration;
        *layer = std::move(configuration);
        _recipe._records.push_back(std::move(record));
        _recipe._baked_content_hash = TerrainContentHash(_working);
        _last_result = {};
        _last_result._layer_metadata_changed = true;
        _explicit_history_change = true;
        RebuildRecipeCaches();
        if (error)
            error->clear();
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
        TerrainRecipeV1 legacy;
        legacy._base = data;
        legacy._base_hash = TerrainContentHash(data);
        legacy._baked_content_hash = legacy._base_hash;
        auto recipe = UpgradeTerrainRecipe(legacy);
        _last_result = Difference(_snapshot->GetData(), data);
        ResetAccumulatedDiff();
        _working = std::move(data);
        _recipe = std::move(recipe);
        RebuildRecipeCaches();
        _explicit_history_change = true;
        return true;
    }

    EditorCommandResult TerrainEditSession::CommitStroke(bool allow_non_undo)
    {
        String error;
        if (!CheckCurrent(&error))
            return {false, "terrain_revision_conflict", error};
        if (!_stroke_batch_active)
            return {false, "terrain_stroke_inactive", "No active Terrain stroke batch to commit"};
        return Commit(allow_non_undo);
    }

    EditorCommandResult TerrainEditSession::Commit(bool allow_non_undo)
    {
        String error;
        if (!CheckCurrent(&error))
            return {false, "terrain_revision_conflict", error};
        if (!_explicit_history_change && !_last_result.Changed())
        {
            _last_commit = {};
            _stroke_batch_active = false;
            _stroke_operations.clear();
            _stroke_brush.reset();
            _stroke_brush_accumulator = {};
            _stroke_preview_result = {};
            _stroke_preview_sequence = 0u;
            _stroke_recipe_bytes = 0u;
            _stroke_delta_estimate = 0u;
            _last_result = {};
            _allow_protected_commit = false;
            ResetAccumulatedDiff();
            return {true, {}, "no_change"};
        }
        const u64 before_hash = _snapshot_content_hash != 0u ? _snapshot_content_hash : TerrainContentHash(_snapshot->GetData());
        const u64 after_hash = TerrainContentHash(_working);
        if (!_explicit_history_change && after_hash == before_hash)
        {
            _last_commit = {};
            _stroke_batch_active = false;
            _stroke_operations.clear();
            _stroke_brush.reset();
            _stroke_brush_accumulator = {};
            _stroke_preview_result = {};
            _stroke_preview_sequence = 0u;
            _stroke_recipe_bytes = 0u;
            _stroke_delta_estimate = 0u;
            _last_result = {};
            _allow_protected_commit = false;
            ResetAccumulatedDiff();
            return {true, {}, "no_change"};
        }
        const bool has_protected_masks = !_allow_protected_commit &&
            std::any_of(_snapshot->GetData()._masks.begin(), _snapshot->GetData()._masks.end(),
                        [](const auto &mask) { return mask._protected; });
        if (has_protected_masks && !ValidateTerrainProtectedChanges(_snapshot->GetData(), _working, _allow_protected_commit, &error))
            return {false, "terrain_protected_conflict", error};
        TerrainRecipe commit_recipe = _recipe;
        if (_stroke_batch_active && _stroke_brush && !_stroke_brush->_samples.empty())
        {
            auto record = std::make_shared<TerrainRecipeRecord>();
            record->_id = Guid::Generate();
            record->_kind = TerrainRecipeRecord::EKind::kBrushStroke;
            record->_brush_stroke = *_stroke_brush;
            commit_recipe._records.push_back(std::move(record));
        }
        else if (_stroke_batch_active && !_stroke_operations.empty())
        {
            auto record = std::make_shared<TerrainRecipeRecord>();
            record->_id = Guid::Generate();
            record->_operations = _stroke_operations;
            commit_recipe._records.push_back(std::move(record));
        }
        TerrainEditDelta delta;
        const bool use_delta = !_explicit_history_change && SameLayout(_snapshot->GetData(), _working) &&
            BuildTerrainEditDelta(_snapshot->GetData(), _working, _last_result, delta);
        u64 bytes = sizeof(TerrainEditCommand);
        if (use_delta)
        {
            bytes += TerrainDeltaHistoryBytes(delta) + TerrainRecipeVersionBytes(&commit_recipe);
            const auto before_recipe = _snapshot->GetRecipe();
            if (!before_recipe || before_recipe->_base != commit_recipe._base)
                bytes += sizeof(TerrainRecipeBase) + TerrainSnapshotHistoryBytes(commit_recipe._base->_data);
        }
        else
        {
            bytes += TerrainSnapshotHistoryBytes(_snapshot->GetData()) + TerrainSnapshotHistoryBytes(_working) +
                TerrainRecipeHistoryBytes(_snapshot->GetRecipe().get()) + TerrainRecipeHistoryBytes(&commit_recipe);
        }
        const bool needs_non_undo = bytes > _history->_limit_bytes;
        if (needs_non_undo && !allow_non_undo)
            return {false, "terrain_history_budget", "Terrain Undo command exceeds the shared history budget; the published snapshot was preserved"};
        auto after = MakeRef<TerrainAsset>(_snapshot->Name());
        TerrainData baked = _working;
        commit_recipe._baked_content_hash = after_hash;
        if (!after->SetData(std::move(baked), &error, std::make_shared<const TerrainRecipe>(commit_recipe),
            MakeTerrainChangeSet(_snapshot_revision, _snapshot_revision + 1u, before_hash, after_hash, delta, use_delta,
                                 !SameLayout(_snapshot->GetData(), _working))))
            return {false, "terrain_candidate_invalid", error};
        if (needs_non_undo)
        {
            AssetEditPublication publication;
            if (!AssetSystem::Get().Authoring().PublishEditedAsset(_guid, after, _lineage->_edit_revision, _lineage->_snapshot_revision,
                error, {}, &publication))
                return {false, "terrain_publish_failed", error};
            EditorCommandManager::Get().Clear();
            _lineage->_edit_revision = publication._revision;
            _lineage->_snapshot_revision = publication._snapshot_revision;
            _lineage->_snapshot_object_id = after->ID();
            _lineage->_snapshot_content_hash = after_hash;
            _last_commit = {_lineage->_snapshot_revision, ETerrainDerivedState::kPending, ETerrainDerivedState::kPending};
            _snapshot = _lineage->_handle.Resolve();
            _snapshot_revision = _lineage->_snapshot_revision;
            _edit_revision = _lineage->_edit_revision;
            _snapshot_content_hash = after_hash;
            _active = false;
            _working = {};
            _recipe = {};
            _recipe_operation_count = _recipe_sample_count = _recipe_estimated_bytes = 0u;
            ResetAccumulatedDiff();
            _stroke_batch_active = false;
            _stroke_operations.clear();
            _stroke_brush.reset();
            _stroke_brush_accumulator = {};
            _stroke_operation_ids.clear();
            _stroke_preview_result = {};
            return {true, {}, "Published without Undo; all Editor command history was cleared"};
        }
        auto command = std::make_unique<TerrainEditCommand>(_guid, _snapshot, after, before_hash, after_hash, std::move(delta), use_delta,
            _lineage, _history, bytes, _residency_pin);
        auto result = EditorCommandManager::Get().ExecuteCommand(std::move(command));
        if (result._success)
        {
            _last_commit = {_lineage->_snapshot_revision, ETerrainDerivedState::kPending, ETerrainDerivedState::kPending};
            _snapshot = _lineage->_handle.Resolve();
            _snapshot_revision = _lineage->_snapshot_revision;
            _edit_revision = _lineage->_edit_revision;
            _snapshot_content_hash = after_hash;
            _recipe = std::move(commit_recipe);
            if (_stroke_brush)
                _recipe_sample_count += _stroke_brush->_samples.size();
            else
                _recipe_operation_count += _stroke_operations.size();
            _recipe_estimated_bytes += _stroke_recipe_bytes;
            _active = true;
            _explicit_history_change = false;
            _allow_protected_commit = false;
            ResetAccumulatedDiff();
            _stroke_batch_active = false;
            _stroke_operations.clear();
            _stroke_brush.reset();
            _stroke_brush_accumulator = {};
            _stroke_preview_result = {};
            _stroke_preview_sequence = 0u;
            _stroke_recipe_bytes = 0u;
            _stroke_delta_estimate = 0u;
            _last_result = {};
        }
        return result;
    }

    void TerrainEditSession::Cancel()
    {
        _allow_protected_commit = false;
        _active = false;
        _stroke_batch_active = false;
        _stroke_operations.clear();
        _stroke_brush.reset();
        _stroke_brush_accumulator = {};
        _stroke_operation_ids.clear();
        _recipe_operation_count = _recipe_sample_count = _recipe_estimated_bytes = 0u;
        _stroke_preview_result = {};
        _stroke_preview_sequence = 0u;
        _stroke_recipe_bytes = 0u;
        _stroke_delta_estimate = 0u;
        _snapshot_content_hash = 0u;
        _working = {};
        _recipe = {};
        _snapshot.reset();
        _residency_pin.Reset();
        _last_result = {};
        ResetAccumulatedDiff();
    }

    bool TerrainEditSession::Save(String *error)
    {
        if (!EditingAllowed(error))
            return false;
        if (_stroke_batch_active || _explicit_history_change || _last_result.Changed())
            return Fail(error, "Commit or cancel the Terrain preview before saving");
        if (_guid.IsEmpty() || !_lineage || !_lineage->_handle.IsValid() ||
            _lineage->_handle.GetRevision() != _lineage->_snapshot_revision ||
            AssetSystem::Get().Authoring().EditState(_guid)._revision != _lineage->_edit_revision)
            return Fail(error, "Terrain asset changed before save");
        if (!AssetSystem::Get().Authoring().Save(_guid))
            return Fail(error, "Terrain save failed; the dirty published snapshot remains available for retry");
        _lineage->_snapshot_revision = _lineage->_handle.GetRevision();
        _lineage->_edit_revision = AssetSystem::Get().Authoring().EditState(_guid)._revision;
        if (error)
            error->clear();
        return true;
    }
}
