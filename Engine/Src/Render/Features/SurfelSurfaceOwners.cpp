#include "Render/Features/SurfelSurfaceOwners.h"
#include <cmath>
#include <cstring>
#include <limits>

namespace Ailu::Render
{
    bool SurfelSurfaceOwners::Update(const std::weak_ptr<SceneManagement::SceneLifetimeReference> &scene,
                                    std::span<const SurfelSurfaceInput> inputs, u32 primitive_count)
    {
        bool changed = false;
        const bool same_scene = !_scene.owner_before(scene) && !scene.owner_before(_scene);
        if (!same_scene || scene.expired())
        {
            for (const auto &[key, entry] : _entries)
            {
                _owners[entry._slot]._valid = 0u;
                if (_owners[entry._slot]._generation != std::numeric_limits<u32>::max())
                    _free_slots.push_back(entry._slot);
            }
            _entries.clear();
            _scene = scene;
            changed = true;
        }
        const auto previous_mapping = _primitive_owners;
        _primitive_owners.assign(std::max(primitive_count, 1u), Vector2UInt(0u, 0u));
        for (auto &[key, entry] : _entries)
            entry._seen = false;
        if (!scene.expired()) for (const auto &input : inputs)
        {
            if (input._primitive_index >= primitive_count)
                continue;
            const auto key = std::make_pair(input._entity, (static_cast<u64>(input._surface_kind) << 32u) | input._submesh);
            auto [it, inserted] = _entries.try_emplace(key);
            auto &entry = it->second;
            if (inserted)
            {
                if (_free_slots.empty())
                {
                    entry._slot = static_cast<u32>(_owners.size());
                    _owners.emplace_back();
                }
                else
                {
                    entry._slot = _free_slots.back();
                    _free_slots.pop_back();
                }
            }
            entry._seen = true;
            auto *owner = &_owners[entry._slot];
            bool finite = true;
            f32 scale_squared = 0.0f;
            for (u32 row = 0u; row < 4u; ++row) for (u32 column = 0u; column < 4u; ++column)
            {
                const f32 value = input._local_to_world[row][column];
                finite &= std::isfinite(value);
                if (row < 3u && column < 3u) scale_squared += value * value;
            }
            // Mirror/degenerate transforms are explicitly unsupported in this stage: invalidate, never keep stale geometry.
            const f32 determinant = finite ? MatrixDeterminat(input._local_to_world) : 0.0f;
            const bool valid = finite && std::isfinite(scale_squared) && std::isfinite(determinant) && determinant > 1e-8f && scale_squared > 1e-12f;
            const bool geometry_changed = inserted || entry._geometry_revision != input._geometry_revision || owner->_valid != static_cast<u32>(valid);
            const bool transform_changed = std::memcmp(&owner->_local_to_world, &input._local_to_world, sizeof(Matrix4x4f)) != 0;
            if (geometry_changed || (transform_changed && owner->_transform_revision == std::numeric_limits<u32>::max()))
            {
                if (owner->_generation == std::numeric_limits<u32>::max())
                {
                    owner->_valid = 0u; // Exhausted slots are never reused.
                    entry._slot = static_cast<u32>(_owners.size());
                    _owners.emplace_back();
                    owner = &_owners.back();
                }
                ++owner->_generation;
                owner->_transform_revision = 0u;
            }
            if (geometry_changed || transform_changed)
            {
                owner->_local_to_world = input._local_to_world;
                owner->_world_to_local = valid ? MatrixInverse(input._local_to_world) : Matrix4x4f{};
                owner->_valid = valid ? 1u : 0u;
                owner->_radius_scale = std::sqrt(scale_squared);
                owner->_entity_index = static_cast<u32>(input._entity);
                owner->_entity_generation = static_cast<u32>(input._entity >> 32u);
                owner->_submesh = input._submesh;
                ++owner->_transform_revision;
                changed = true;
            }
            entry._geometry_revision = input._geometry_revision;
            if (valid) _primitive_owners[input._primitive_index] = Vector2UInt(entry._slot, owner->_generation);
        }
        for (auto it = _entries.begin(); it != _entries.end();)
        {
            if (it->second._seen) { ++it; continue; }
            auto &owner = _owners[it->second._slot];
            owner._valid = 0u;
            if (owner._generation != std::numeric_limits<u32>::max()) _free_slots.push_back(it->second._slot);
            it = _entries.erase(it);
            changed = true;
        }
        return changed || previous_mapping != _primitive_owners;
    }
}
