#include "Foliage/FoliagePaintSession.h"
#include "Common/Undo.h"
#include "Framework/Common/Log.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace Ailu::Editor
{
    namespace
    {
        bool SameInstanceSlice(const Vector<Render::FoliageInstanceData> &left, const Vector<Render::FoliageInstanceData> &right)
        {
            if (left.size() != right.size())
                return false;
            if (left.empty())
                return true;
            return std::memcmp(left.data(), right.data(), left.size() * sizeof(Render::FoliageInstanceData)) == 0;
        }

        i32 ChunkCoordFloor(f32 coordinate, f32 chunk_size)
        {
            return static_cast<i32>(std::floor(static_cast<f64>(coordinate) / static_cast<f64>(chunk_size)));
        }
    }

    bool FoliagePaintSession::ResolveTarget(SceneManagement::Scene &scene, ECS::Entity &entity, ECS::FoliageComponent *&component) const
    {
        if (_scene != &scene || !scene.IsValidEntity(_entity) || scene.IsEntityPendingDelete(_entity) ||
            !scene.IsEntityEnabled(_entity))
            return false;
        const Guid *entity_guid = scene.FindEntityGuid(_entity);
        if (entity_guid == nullptr || *entity_guid != _entity_guid)
            return false;
        component = scene.GetRegister().GetComponent<ECS::FoliageComponent>(_entity);
        if (component == nullptr || !scene.GetRegister().IsComponentEnabled<ECS::FoliageComponent>(_entity))
            return false;
        entity = _entity;
        return true;
    }

    void FoliagePaintSession::CaptureChunkRange(const ECS::FoliageComponent &component, Math::Vector3f center_ws, f32 radius,
                                                i32 layer_index, std::map<FoliageChunkKey, FoliageChunkSnapshot> &target)
    {
        if (layer_index < 0 || static_cast<u32>(layer_index) >= component._layers.size())
            return;
        const f32 chunk_size = std::isfinite(component._chunk_size) && component._chunk_size > 0.0f ? component._chunk_size : 32.0f;
        const f32 margin = radius + 0.5f;
        const i32 min_cell_x = ChunkCoordFloor(center_ws.x - margin, chunk_size);
        const i32 max_cell_x = ChunkCoordFloor(center_ws.x + margin, chunk_size);
        const i32 min_cell_z = ChunkCoordFloor(center_ws.z - margin, chunk_size);
        const i32 max_cell_z = ChunkCoordFloor(center_ws.z + margin, chunk_size);
        for (i32 cell_x = min_cell_x; cell_x <= max_cell_x; ++cell_x)
        {
            for (i32 cell_z = min_cell_z; cell_z <= max_cell_z; ++cell_z)
            {
                const FoliageChunkKey key{static_cast<u32>(layer_index), cell_x, cell_z};
                if (target.contains(key))
                    continue;
                FoliageChunkSnapshot snapshot{};
                snapshot._key = key;
                CaptureFoliageChunkSnapshot(component, key, snapshot);
                target.emplace(key, std::move(snapshot));
                _touched_keys[key] = true;
            }
        }
    }

    bool FoliagePaintSession::BeginStroke(SceneManagement::Scene &scene, ECS::Entity entity, Math::Vector3f center_ws,
                                         Math::Vector3f normal_ws)
    {
        (void) center_ws;
        (void) normal_ws;
        if (_stroke_active)
            CancelStroke(scene);
        if (!scene.IsValidEntity(entity) || scene.IsEntityPendingDelete(entity) || !scene.IsEntityEnabled(entity))
            return false;
        auto *component = scene.GetRegister().GetComponent<ECS::FoliageComponent>(entity);
        const Guid *entity_guid = scene.FindEntityGuid(entity);
        if (component == nullptr || entity_guid == nullptr ||
            !scene.GetRegister().IsComponentEnabled<ECS::FoliageComponent>(entity))
            return false;
        _scene = &scene;
        _entity = entity;
        _entity_guid = *entity_guid;
        _before_revision = component->_revision;
        _before.clear();
        _after.clear();
        _touched_keys.clear();
        _changed_keys.clear();
        _sample_count = 0u;
        _seed_sequence = 0u;
        _stroke_active = true;
        _last_message.clear();
        return true;
    }

    bool FoliagePaintSession::ApplySample(SceneManagement::Scene &scene, Math::Vector3f center_ws, Math::Vector3f normal_ws,
                                          bool erase_override)
    {
        (void) normal_ws;
        if (!_stroke_active)
            return false;
        ECS::Entity entity = ECS::kInvalidEntity;
        ECS::FoliageComponent *component = nullptr;
        if (!ResolveTarget(scene, entity, component))
        {
            _last_message = "Foliage target is no longer editable";
            return false;
        }
        const f32 radius = _settings._radius;
        const f32 hardness = std::clamp(_settings._hardness, 0.0f, 1.0f);
        if (!std::isfinite(radius) || radius <= 0.0f)
        {
            _last_message = "Foliage brush radius must be positive";
            return false;
        }
        const EFoliageBrushMode mode = erase_override ? EFoliageBrushMode::kErase : _settings._mode;
        const bool erase_all = mode == EFoliageBrushMode::kErase && _settings._erase_all_layers;
        if (!erase_all && _settings._layer_index >= component->_layers.size())
        {
            _last_message = "Foliage brush layer index is out of range";
            return false;
        }
        // Capture the affected chunk range before modifying anything so Undo remains exact.
        if (erase_all)
        {
            for (u32 layer = 0u; layer < component->_layers.size(); ++layer)
                CaptureChunkRange(*component, center_ws, radius, static_cast<i32>(layer), _before);
        }
        else
        {
            CaptureChunkRange(*component, center_ws, radius, static_cast<i32>(_settings._layer_index), _before);
        }
        ++_seed_sequence;
        const u32 seed = _settings._seed + _seed_sequence * 0x9e3779b1u;
        FoliageBrushResult result{};
        String error;
        bool ok = false;
        if (mode == EFoliageBrushMode::kErase)
        {
            const i32 layer = erase_all ? -1 : static_cast<i32>(_settings._layer_index);
            ok = EraseFoliageInBrushDisc(*component, layer, center_ws, radius, hardness, std::clamp(_settings._strength, 0.0f, 1.0f),
                                         seed, &result, &error);
        }
        else if (mode == EFoliageBrushMode::kDensity)
        {
            const FoliageSurfaceSampler sampler = MakeFoliageSceneSampler(scene, std::max(8.0f, radius * 3.0f));
            ok = AdjustFoliageDensityInDisc(*component, _settings._layer_index, center_ws, radius, hardness, _settings._density,
                                            _settings._filter, sampler, seed, &result, &error);
        }
        else
        {
            const FoliageSurfaceSampler sampler = MakeFoliageSceneSampler(scene, std::max(8.0f, radius * 3.0f));
            ok = InsertFoliageInBrushDisc(*component, _settings._layer_index, center_ws, radius, hardness, _settings._density,
                                          _settings._filter, sampler, seed, &result, &error);
        }
        if (!ok)
        {
            _last_message = error.empty() ? "Foliage brush sample failed" : error;
            return false;
        }
        ++_sample_count;
        if (erase_all)
        {
            const f32 chunk_size = std::isfinite(component->_chunk_size) && component->_chunk_size > 0.0f ? component->_chunk_size : 32.0f;
            const f32 margin = radius + 0.5f;
            for (u32 layer = 0u; layer < component->_layers.size(); ++layer)
            {
                for (i32 cx = ChunkCoordFloor(center_ws.x - margin, chunk_size); cx <= ChunkCoordFloor(center_ws.x + margin, chunk_size); ++cx)
                {
                    for (i32 cz = ChunkCoordFloor(center_ws.z - margin, chunk_size); cz <= ChunkCoordFloor(center_ws.z + margin, chunk_size); ++cz)
                    {
                        const FoliageChunkKey key{layer, cx, cz};
                        FoliageChunkSnapshot snapshot{};
                        snapshot._key = key;
                        CaptureFoliageChunkSnapshot(*component, key, snapshot);
                        _after[key] = std::move(snapshot);
                    }
                }
            }
        }
        else
        {
            const f32 chunk_size = std::isfinite(component->_chunk_size) && component->_chunk_size > 0.0f ? component->_chunk_size : 32.0f;
            const f32 margin = radius + 0.5f;
            for (i32 cx = ChunkCoordFloor(center_ws.x - margin, chunk_size); cx <= ChunkCoordFloor(center_ws.x + margin, chunk_size); ++cx)
            {
                for (i32 cz = ChunkCoordFloor(center_ws.z - margin, chunk_size); cz <= ChunkCoordFloor(center_ws.z + margin, chunk_size); ++cz)
                {
                    const FoliageChunkKey key{_settings._layer_index, cx, cz};
                    FoliageChunkSnapshot snapshot{};
                    snapshot._key = key;
                    CaptureFoliageChunkSnapshot(*component, key, snapshot);
                    _after[key] = std::move(snapshot);
                }
            }
        }
        _last_message = std::format("Foliage brush: +{} -{}", result._inserted, result._removed);
        return true;
    }

    std::unique_ptr<FoliageStrokeCommand> FoliagePaintSession::EndStroke(SceneManagement::Scene &scene, bool submit_to_manager)
    {
        if (!_stroke_active)
            return nullptr;
        ECS::Entity entity = ECS::kInvalidEntity;
        ECS::FoliageComponent *component = nullptr;
        if (!ResolveTarget(scene, entity, component))
        {
            ResetStroke();
            return nullptr;
        }
        Vector<FoliageChunkSnapshot> before_snapshots;
        Vector<FoliageChunkSnapshot> after_snapshots;
        for (const auto &[key, touched] : _touched_keys)
        {
            (void) touched;
            const auto before_it = _before.find(key);
            const auto after_it = _after.find(key);
            Vector<Render::FoliageInstanceData> empty;
            const auto &before_instances = before_it != _before.end() ? before_it->second._instances : empty;
            const auto &after_instances = after_it != _after.end() ? after_it->second._instances : empty;
            if (SameInstanceSlice(before_instances, after_instances))
                continue;
            FoliageChunkSnapshot before{};
            before._key = key;
            before._instances = before_instances;
            FoliageChunkSnapshot after{};
            after._key = key;
            after._instances = after_instances;
            before_snapshots.push_back(std::move(before));
            after_snapshots.push_back(std::move(after));
        }
        const u64 after_revision = component->_revision;
        if (before_snapshots.empty())
        {
            ResetStroke();
            return nullptr;
        }
        auto command = std::make_unique<FoliageStrokeCommand>(&scene, entity, _entity_guid, std::move(before_snapshots),
                                                              std::move(after_snapshots), _before_revision, after_revision);
        _last_committed_revision = after_revision;
        ResetStroke();
        if (submit_to_manager && g_pCommandMgr != nullptr)
        {
            g_pCommandMgr->ExecuteCommand(std::move(command));
            return nullptr;
        }
        return command;
    }

    void FoliagePaintSession::CancelStroke(SceneManagement::Scene &scene)
    {
        if (!_stroke_active)
            return;
        ECS::Entity entity = ECS::kInvalidEntity;
        ECS::FoliageComponent *component = nullptr;
        if (ResolveTarget(scene, entity, component))
        {
            Vector<FoliageChunkSnapshot> snapshots;
            snapshots.reserve(_before.size());
            for (const auto &[key, snapshot] : _before)
                snapshots.push_back(snapshot);
            ApplyFoliageChunkSnapshots(*component, snapshots, _before_revision);
        }
        ResetStroke();
    }

    void FoliagePaintSession::ResetStroke()
    {
        _before.clear();
        _after.clear();
        _touched_keys.clear();
        _changed_keys.clear();
        _sample_count = 0u;
        _seed_sequence = 0u;
        _stroke_active = false;
        _scene = nullptr;
        _entity = ECS::kInvalidEntity;
        _entity_guid = Guid::EmptyGuid();
        _before_revision = 0u;
    }
}
