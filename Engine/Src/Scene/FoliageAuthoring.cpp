#include "pch.h"
#include "Scene/FoliageAuthoring.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Terrain/TerrainQuery.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <unordered_map>

namespace Ailu
{
    namespace
    {
        constexpr f32 kTwoPi = 6.28318530717958647692f;
        constexpr f64 kFoliagePi = 3.14159265358979323846;
        constexpr u32 kMaxBrushCandidates = 262144u;

        u64 Mix64(u64 value)
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30u)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27u)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31u);
        }

        f32 Hash01(u64 seed, u64 index, u32 stream)
        {
            return static_cast<f32>((Mix64(seed ^ Mix64(index) ^ (static_cast<u64>(stream) * 0x9e3779b97f4a7c15ull)) >> 11u) *
                                    0x1.0p-53);
        }

        bool Fail(String *error, const char *message)
        {
            if (error)
                *error = message;
            return false;
        }

        f32 ComponentFoliageChunkSize(const FoliageComponent &component)
        {
            return std::isfinite(component._chunk_size) && component._chunk_size > 0.0f ? component._chunk_size : 32.0f;
        }

        AABB LayerLocalBounds(const FoliageLayerDesc &layer)
        {
            AABB local_box(Math::Vector3f(-0.5f, 0.0f, -0.5f), Math::Vector3f(0.5f, 1.0f, 0.5f));
            const auto lod0 = ResolveFoliageLayerLod(layer, 0u);
            if (const auto mesh = lod0._mesh.ResolveMutableSnapshot(); mesh != nullptr && !mesh->BoundBox().empty())
            {
                const u16 bound_index = lod0._submesh_index + 1u < mesh->BoundBox().size()
                    ? static_cast<u16>(lod0._submesh_index + 1u) : 0u;
                local_box = mesh->GetBoundBox(bound_index);
            }
            return local_box;
        }

        bool ComputeChunkBounds(const FoliageComponent &component, u32 layer_index, const Vector<Render::FoliageInstanceData> &instances,
                                Math::Vector3f &bounds_min, Math::Vector3f &bounds_max)
        {
            if (layer_index >= component._layers.size() || instances.empty())
                return false;
            const AABB local_box = LayerLocalBounds(component._layers[layer_index]);
            bounds_min = Math::Vector3f(std::numeric_limits<f32>::max());
            bounds_max = Math::Vector3f(std::numeric_limits<f32>::lowest());
            for (const auto &instance : instances)
                ComputeFoliageInstanceWorldBounds(local_box, instance, bounds_min, bounds_max);
            return true;
        }

        bool SetFoliageChunkInstancesInternal(FoliageComponent &component, const FoliageChunkKey &key,
                                              const Vector<Render::FoliageInstanceData> &instances, bool bump_revision, bool &changed)
        {
            changed = false;
            if (key._layer_index >= component._layers.size())
                return false;
            const f32 chunk_size = ComponentFoliageChunkSize(component);
            if (component._chunk_size != chunk_size)
                component._chunk_size = chunk_size;
            u32 existing_index = 0u;
            const bool exists = FindFoliageChunkIndex(component, key, existing_index);
            if (instances.empty())
            {
                if (!exists)
                    return true;
                auto &chunk = component._chunks[existing_index];
                const u32 old_offset = chunk._instance_offset;
                const u32 old_count = chunk._instance_count;
                if (static_cast<u64>(old_offset) + old_count > component._instances.size())
                    return Fail(nullptr, "Foliage chunk range is out of bounds");
                const auto erase_begin = component._instances.begin() + static_cast<std::ptrdiff_t>(old_offset);
                const auto erase_end = erase_begin + static_cast<std::ptrdiff_t>(old_count);
                component._instances.erase(erase_begin, erase_end);
                for (u32 index = 0u; index < component._chunks.size(); ++index)
                {
                    if (index == existing_index)
                        continue;
                    auto &other = component._chunks[index];
                    if (other._instance_offset > old_offset)
                        other._instance_offset -= old_count;
                }
                component._chunks.erase(component._chunks.begin() + static_cast<std::ptrdiff_t>(existing_index));
                changed = true;
                if (bump_revision)
                    component.MarkDirty();
                return true;
            }
            Math::Vector3f bounds_min, bounds_max;
            if (!ComputeChunkBounds(component, key._layer_index, instances, bounds_min, bounds_max))
                return false;
            const u32 old_instances = static_cast<u32>(component._instances.size());
            const u32 new_count = static_cast<u32>(instances.size());
            if (exists)
            {
                auto &chunk = component._chunks[existing_index];
                const u32 old_offset = chunk._instance_offset;
                const u32 old_count = chunk._instance_count;
                if (static_cast<u64>(old_offset) + old_count > component._instances.size())
                    return Fail(nullptr, "Foliage chunk range is out of bounds");
                const auto erase_begin = component._instances.begin() + static_cast<std::ptrdiff_t>(old_offset);
                component._instances.erase(erase_begin, erase_begin + static_cast<std::ptrdiff_t>(old_count));
                component._instances.insert(component._instances.begin() + static_cast<std::ptrdiff_t>(old_offset),
                                            instances.begin(), instances.end());
                const i64 delta = static_cast<i64>(new_count) - static_cast<i64>(old_count);
                for (u32 index = 0u; index < component._chunks.size(); ++index)
                {
                    if (index == existing_index)
                        continue;
                    auto &other = component._chunks[index];
                    if (other._instance_offset > old_offset)
                        other._instance_offset = static_cast<u32>(static_cast<i64>(other._instance_offset) + delta);
                }
                chunk._instance_count = new_count;
                chunk._bounds_min = bounds_min;
                chunk._bounds_max = bounds_max;
                changed = true;
            }
            else
            {
                FoliageChunkDesc chunk{};
                chunk._layer_index = key._layer_index;
                chunk._cell_x = key._cell_x;
                chunk._cell_z = key._cell_z;
                chunk._instance_offset = old_instances;
                chunk._instance_count = new_count;
                chunk._bounds_min = bounds_min;
                chunk._bounds_max = bounds_max;
                component._instances.insert(component._instances.end(), instances.begin(), instances.end());
                const auto position = std::lower_bound(component._chunks.begin(), component._chunks.end(), key,
                    [](const FoliageChunkDesc &desc, const FoliageChunkKey &other)
                    {
                        const FoliageChunkKey current{desc._layer_index, desc._cell_x, desc._cell_z};
                        return current < other;
                    });
                component._chunks.insert(position, chunk);
                changed = true;
            }
            if (bump_revision)
                component.MarkDirty();
            return true;
        }

        bool RebuildChunksFromLayerInstances(FoliageComponent &component, const Vector<std::pair<u32, Render::FoliageInstanceData>> &entries,
                                             bool bump_revision)
        {
            const f32 chunk_size = ComponentFoliageChunkSize(component);
            component._chunk_size = chunk_size;
            std::map<FoliageChunkKey, Vector<Render::FoliageInstanceData>> grouped;
            for (const auto &[layer_index, instance] : entries)
            {
                if (layer_index >= component._layers.size())
                    return false;
                const FoliageChunkKey key{layer_index, FoliageChunkCoord(instance._position.x, chunk_size),
                                          FoliageChunkCoord(instance._position.z, chunk_size)};
                grouped[key].push_back(instance);
            }
            Vector<FoliageChunkDesc> chunks;
            Vector<Render::FoliageInstanceData> instances;
            chunks.reserve(grouped.size());
            instances.reserve(entries.size());
            for (const auto &[key, list] : grouped)
            {
                if (list.empty())
                    continue;
                FoliageChunkDesc chunk{};
                chunk._layer_index = key._layer_index;
                chunk._cell_x = key._cell_x;
                chunk._cell_z = key._cell_z;
                chunk._instance_offset = static_cast<u32>(instances.size());
                chunk._instance_count = static_cast<u32>(list.size());
                const AABB local_box = LayerLocalBounds(component._layers[key._layer_index]);
                Math::Vector3f bounds_min(std::numeric_limits<f32>::max());
                Math::Vector3f bounds_max(std::numeric_limits<f32>::lowest());
                for (const auto &instance : list)
                {
                    instances.push_back(instance);
                    ComputeFoliageInstanceWorldBounds(local_box, instance, bounds_min, bounds_max);
                }
                chunk._bounds_min = bounds_min;
                chunk._bounds_max = bounds_max;
                chunks.push_back(chunk);
            }
            component._chunks = std::move(chunks);
            component._instances = std::move(instances);
            if (bump_revision)
                component.MarkDirty();
            return true;
        }

        Math::Matrix4x4f ResolveEntityWorldMatrix(const SceneManagement::Scene &scene, ECS::Entity entity, u32 depth = 0u)
        {
            if (depth > 256u || !scene.IsValidEntity(entity))
                return Math::Matrix4x4f::Identity();
            const auto &registry = scene.GetRegister();
            const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
            if (transform == nullptr)
                return Math::Matrix4x4f::Identity();
            if (!transform->_world_dirty)
                return transform->_world_matrix;
            const Math::Matrix4x4f local = Transform::ToMatrix(transform->_local_transform);
            const auto *hierarchy = registry.GetComponent<ECS::CHierarchy>(entity);
            if (hierarchy != nullptr && hierarchy->_parent != ECS::kInvalidEntity && hierarchy->_parent != entity)
                return local * ResolveEntityWorldMatrix(scene, hierarchy->_parent, depth + 1u);
            return local;
        }

        Math::Vector3f TransformDirection(const Math::Matrix4x4f &matrix, const Math::Vector3f &vector)
        {
            return Math::Vector3f(vector.x * matrix[0][0] + vector.y * matrix[1][0] + vector.z * matrix[2][0],
                                  vector.x * matrix[0][1] + vector.y * matrix[1][1] + vector.z * matrix[2][1],
                                  vector.x * matrix[0][2] + vector.y * matrix[1][2] + vector.z * matrix[2][2]);
        }

        bool IntersectTriangle(const Ray &ray, const Math::Vector3f &v0, const Math::Vector3f &v1, const Math::Vector3f &v2, f32 &out_t)
        {
            const Math::Vector3f edge1 = v1 - v0;
            const Math::Vector3f edge2 = v2 - v0;
            const Math::Vector3f p = Math::CrossProduct(ray._dir, edge2);
            const f32 determinant = Math::DotProduct(edge1, p);
            if (std::abs(determinant) < 1e-8f)
                return false;
            const f32 inverse_determinant = 1.0f / determinant;
            const Math::Vector3f s = ray._start - v0;
            const f32 u = Math::DotProduct(s, p) * inverse_determinant;
            if (u < -1e-5f || u > 1.0f + 1e-5f)
                return false;
            const Math::Vector3f q = Math::CrossProduct(s, edge1);
            const f32 v = Math::DotProduct(ray._dir, q) * inverse_determinant;
            if (v < -1e-5f || u + v > 1.0f + 1e-5f)
                return false;
            const f32 t = Math::DotProduct(edge2, q) * inverse_determinant;
            if (t <= 1e-5f)
                return false;
            out_t = t;
            return true;
        }

        u64 SpatialKey(i32 x, i32 z)
        {
            return (static_cast<u64>(static_cast<u32>(x)) << 32u) | static_cast<u32>(z);
        }

        i32 MinDistanceCell(f32 coordinate, f32 spacing)
        {
            const f64 value = std::floor(static_cast<f64>(coordinate) / std::max(static_cast<f64>(spacing), 1e-4));
            return static_cast<i32>(std::clamp(value, -1000000000.0, 1000000000.0));
        }

        bool ValidBrushCommon(f32 radius, f32 hardness, f32 density, String *error)
        {
            if (!std::isfinite(radius) || radius <= 0.0f || !std::isfinite(hardness) || hardness < 0.0f || hardness > 1.0f ||
                !std::isfinite(density) || density < 0.0f)
                return Fail(error, "Foliage brush parameters must be finite with positive radius and non-negative density");
            return true;
        }

        void FillInstanceFromCandidate(const Math::Vector3f &position, const Math::Vector3f &sample_normal, const FoliageBrushFilter &filter,
                                       u64 seed, u64 index, Render::FoliageInstanceData &out)
        {
            const f32 scale_min = std::min(filter._scale_range.x, filter._scale_range.y);
            const f32 scale_max = std::max(filter._scale_range.x, filter._scale_range.y);
            const f32 scale = std::isfinite(scale_min) && std::isfinite(scale_max)
                ? scale_min + (scale_max - scale_min) * Hash01(seed, index, 4u) : 1.0f;
            f32 yaw = (filter._yaw_range_deg.x + (filter._yaw_range_deg.y - filter._yaw_range_deg.x) * Hash01(seed, index, 5u)) *
                (kTwoPi / 360.0f);
            f32 tilt = 0.0f;
            const f32 align = std::clamp(filter._normal_align, 0.0f, 1.0f);
            if (align > 0.0f && std::isfinite(sample_normal.x) && std::isfinite(sample_normal.y) && std::isfinite(sample_normal.z))
            {
                Math::Vector3f up = Math::Normalize(Math::Vector3f(0.0f, 1.0f, 0.0f) * (1.0f - align) + sample_normal * align);
                if (!std::isfinite(up.y) || std::abs(up.x) + std::abs(up.y) + std::abs(up.z) < 1e-5f)
                    up = Math::Vector3f(0.0f, 1.0f, 0.0f);
                const f32 clamped_y = std::clamp(up.y, -1.0f, 1.0f);
                tilt = std::clamp(std::acos(clamped_y), -0.5f, 0.5f);
                const f32 horizontal = std::hypot(up.x, up.z);
                if (horizontal > 1e-4f)
                    yaw = std::atan2(up.x, up.z);
            }
            const f32 tilt_max = std::max(0.0f, filter._tilt_max_deg) * (kTwoPi / 360.0f);
            if (tilt_max > 0.0f)
                tilt = std::clamp(tilt + (Hash01(seed, index, 6u) * 2.0f - 1.0f) * tilt_max, -0.5f, 0.5f);
            const f32 tint_t = Hash01(seed, index, 7u);
            const Math::Vector4f tint = filter._tint_a * (1.0f - tint_t) + filter._tint_b * tint_t;
            out._position = {position.x, position.y, position.z};
            out._packed_rot_seed = PackFoliageRotationSeed(yaw, tilt, Hash01(seed, index, 8u));
            out._scale = {scale, scale, scale};
            out._packed_tint = PackFoliageTint(tint);
        }

        bool RemoveFoliageInstancesInDisc(FoliageComponent &component, u32 layer_index, Math::Vector3f center, f32 radius, f32 hardness,
                                          f32 strength, u32 seed, u32 target_remove_limit, bool limit_remove, u32 &removed_count)
        {
            removed_count = 0u;
            if (layer_index >= component._layers.size() || radius <= 0.0f || strength <= 0.0f)
                return true;
            const f32 chunk_size = ComponentFoliageChunkSize(component);
            const f32 radius_sq = radius * radius;
            struct RemovalEntry
            {
                FoliageChunkKey _key{};
                u32 _instance_index = 0u;
                f32 _priority = 0.0f;
            };
            std::map<FoliageChunkKey, Vector<std::pair<u32, f32>>> per_chunk;
            u32 total_candidates = 0u;
            const auto add_chunk = [&](const FoliageChunkDesc &chunk)
            {
                if (chunk._layer_index != layer_index || chunk._instance_count == 0u)
                    return;
                const FoliageChunkKey key{chunk._layer_index, chunk._cell_x, chunk._cell_z};
                if (static_cast<u64>(chunk._instance_offset) + chunk._instance_count > component._instances.size())
                    return;
                for (u32 local = 0u; local < chunk._instance_count; ++local)
                {
                    const auto &instance = component._instances[chunk._instance_offset + local];
                    const f32 dx = instance._position.x - center.x;
                    const f32 dz = instance._position.z - center.z;
                    const f32 distance_sq = dx * dx + dz * dz;
                    if (distance_sq > radius_sq)
                        continue;
                    const f32 normalized = std::sqrt(distance_sq) / radius;
                    f32 probability = 1.0f;
                    if (hardness < 1.0f && normalized > hardness)
                        probability = std::max(0.0f, (1.0f - normalized) / std::max(1.0f - hardness, 1e-4f));
                    if (strength < 1.0f)
                    {
                        const f32 random = Hash01(seed, static_cast<u64>(chunk._instance_offset + local),
                                                  0x2bu + (static_cast<u32>(instance._packed_rot_seed) & 0xffu));
                        if (random > probability * strength)
                            continue;
                    }
                    const f32 priority = Hash01(seed, static_cast<u64>(chunk._instance_offset + local),
                                                0x71u ^ (static_cast<u32>(instance._packed_tint) & 0xffffu));
                    per_chunk[key].emplace_back(local, priority);
                    ++total_candidates;
                }
            };
            for (const auto &chunk : component._chunks)
                add_chunk(chunk);
            if (per_chunk.empty())
                return true;
            // Deterministic selection: when limiting, keep the globally smallest priorities.
            Vector<RemovalEntry> entries;
            entries.reserve(total_candidates);
            for (const auto &[key, list] : per_chunk)
                for (const auto &[local, priority] : list)
                    entries.push_back({key, local, priority});
            const u32 remove_count = limit_remove ? std::min(target_remove_limit, total_candidates) : total_candidates;
            if (limit_remove && remove_count < total_candidates)
            {
                std::partial_sort(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(remove_count), entries.end(),
                    [](const RemovalEntry &left, const RemovalEntry &right)
                    {
                        if (left._priority != right._priority)
                            return left._priority < right._priority;
                        if (left._key._layer_index != right._key._layer_index)
                            return left._key._layer_index < right._key._layer_index;
                        if (left._key._cell_x != right._key._cell_x)
                            return left._key._cell_x < right._key._cell_x;
                        if (left._key._cell_z != right._key._cell_z)
                            return left._key._cell_z < right._key._cell_z;
                        return left._instance_index < right._instance_index;
                    });
            }
            std::map<FoliageChunkKey, std::unordered_map<u32, bool>> remove_lookup;
            for (u32 index = 0u; index < remove_count && index < entries.size(); ++index)
                remove_lookup[entries[index]._key][entries[index]._instance_index] = true;
            bool any_changed = false;
            for (const auto &[key, mask] : remove_lookup)
            {
                u32 chunk_index = 0u;
                if (!FindFoliageChunkIndex(component, key, chunk_index))
                    continue;
                const auto chunk = component._chunks[chunk_index];
                Vector<Render::FoliageInstanceData> remaining;
                remaining.reserve(chunk._instance_count);
                for (u32 local = 0u; local < chunk._instance_count; ++local)
                {
                    if (mask.contains(local))
                    {
                        ++removed_count;
                        continue;
                    }
                    remaining.push_back(component._instances[chunk._instance_offset + local]);
                }
                bool changed = false;
                SetFoliageChunkInstancesInternal(component, key, remaining, false, changed);
                any_changed = any_changed || changed;
            }
            if (any_changed)
                component.MarkDirty();
            return true;
        }
    }

    i32 FoliageChunkCoord(f32 coordinate, f32 chunk_size)
    {
        if (!std::isfinite(coordinate) || !std::isfinite(chunk_size) || chunk_size <= 0.0f)
            return 0;
        const f64 value = std::floor(static_cast<f64>(coordinate) / static_cast<f64>(chunk_size));
        return static_cast<i32>(std::clamp(value, -1000000000.0, 1000000000.0));
    }

    FoliageChunkKey FoliageChunkKeyForPosition(const FoliageComponent &component, u32 layer_index, Math::Vector3f position)
    {
        const f32 chunk_size = ComponentFoliageChunkSize(component);
        return {layer_index, FoliageChunkCoord(position.x, chunk_size), FoliageChunkCoord(position.z, chunk_size)};
    }

    bool FindFoliageChunkIndex(const FoliageComponent &component, const FoliageChunkKey &key, u32 &out_index)
    {
        for (u32 index = 0u; index < static_cast<u32>(component._chunks.size()); ++index)
        {
            const auto &chunk = component._chunks[index];
            if (chunk._layer_index == key._layer_index && chunk._cell_x == key._cell_x && chunk._cell_z == key._cell_z)
            {
                out_index = index;
                return true;
            }
        }
        return false;
    }

    bool CaptureFoliageChunkSnapshot(const FoliageComponent &component, const FoliageChunkKey &key, FoliageChunkSnapshot &out)
    {
        out._key = key;
        out._instances.clear();
        u32 chunk_index = 0u;
        if (!FindFoliageChunkIndex(component, key, chunk_index))
            return false;
        const auto &chunk = component._chunks[chunk_index];
        if (static_cast<u64>(chunk._instance_offset) + chunk._instance_count > component._instances.size())
            return false;
        out._instances.reserve(chunk._instance_count);
        for (u32 index = 0u; index < chunk._instance_count; ++index)
            out._instances.push_back(component._instances[chunk._instance_offset + index]);
        return true;
    }

    bool SetFoliageChunkInstances(FoliageComponent &component, const FoliageChunkKey &key,
                                  const Vector<Render::FoliageInstanceData> &instances)
    {
        bool changed = false;
        return SetFoliageChunkInstancesInternal(component, key, instances, true, changed);
    }

    bool ApplyFoliageChunkSnapshots(FoliageComponent &component, std::span<const FoliageChunkSnapshot> snapshots, u64 revision)
    {
        bool any_changed = false;
        for (const auto &snapshot : snapshots)
        {
            bool changed = false;
            if (!SetFoliageChunkInstancesInternal(component, snapshot._key, snapshot._instances, false, changed))
                return false;
            any_changed = any_changed || changed;
        }
        component._revision = revision;
        (void) any_changed;
        return true;
    }

    bool RebuildFoliageChunks(FoliageComponent &component, String *error)
    {
        if (!std::isfinite(component._chunk_size) || component._chunk_size <= 0.0f)
            return Fail(error, "Foliage chunk size must be finite and positive");
        Vector<std::pair<u32, Render::FoliageInstanceData>> entries;
        entries.reserve(component._instances.size());
        for (const auto &chunk : component._chunks)
        {
            if (chunk._layer_index >= component._layers.size() ||
                static_cast<u64>(chunk._instance_offset) + chunk._instance_count > component._instances.size())
                return Fail(error, "Foliage chunk range is invalid");
            for (u32 index = 0u; index < chunk._instance_count; ++index)
                entries.emplace_back(chunk._layer_index, component._instances[chunk._instance_offset + index]);
        }
        if (!RebuildChunksFromLayerInstances(component, entries, true))
            return Fail(error, "Foliage chunk layer index is invalid");
        return true;
    }

    bool RaycastFoliageSurface(SceneManagement::Scene &scene, const Ray &ray, f32 max_distance, FoliageSurfaceSample &out)
    {
        out = FoliageSurfaceSample{};
        if (!std::isfinite(max_distance) || max_distance <= 0.0f)
            return false;
        const Math::Vector3f direction_raw = Math::Normalize(ray._dir);
        if (!std::isfinite(direction_raw.x) || !std::isfinite(direction_raw.y) || !std::isfinite(direction_raw.z) ||
            std::abs(direction_raw.x) + std::abs(direction_raw.y) + std::abs(direction_raw.z) < 1e-6f)
            return false;
        const Ray normalized_ray{ray._start, direction_raw};
        f32 best_distance = max_distance;
        bool hit_any = false;
        auto &registry = scene.GetRegister();
        const auto &terrain_components = registry.View<ECS::TerrainComponent>();
        for (u64 index = 0u; index < terrain_components.size(); ++index)
        {
            const auto &component = terrain_components[index];
            const ECS::Entity entity = registry.GetEntity<ECS::TerrainComponent>(index);
            if (!scene.IsValidEntity(entity) || scene.IsEntityPendingDelete(entity) || !scene.IsEntityEnabled(entity) ||
                !registry.IsComponentEnabled<ECS::TerrainComponent>(entity) || !component._visible)
                continue;
            const auto terrain = component._terrain.Resolve();
            if (!terrain || terrain->GetData()._heights.empty())
                continue;
            Math::Vector3f translation;
            if (!ResolveTerrainTranslation(scene, entity, translation))
                continue;
            const Ray local_ray{normalized_ray._start - translation, normalized_ray._dir};
            TerrainHit hit;
            if (!RaycastTerrain(terrain->GetData(), local_ray, best_distance, hit) || !std::isfinite(hit._distance))
                continue;
            if (hit._distance > best_distance)
                continue;
            best_distance = hit._distance;
            hit_any = true;
            out._hit = true;
            out._position_ws = Math::Vector3f(hit._sample._position) + translation;
            out._normal_ws = hit._sample._normal;
            out._terrain_guid = component._terrain.GetGuid();
            out._hit_entity = entity;
            const auto &data = terrain->GetData();
            u32 dominant_index = 0u;
            for (u32 layer = 0u; layer < data._layers.size(); ++layer)
            {
                if (data._layers[layer]._guid == hit._sample._dominant_layer)
                {
                    dominant_index = layer;
                    break;
                }
            }
            out._dominant_terrain_layer = dominant_index;
            out._dominant_layer_weight = hit._sample._weights[std::min<size_t>(dominant_index, hit._sample._weights.size() - 1u)];
        }
        const auto &mesh_components = registry.View<ECS::StaticMeshComponent>();
        for (u64 index = 0u; index < mesh_components.size(); ++index)
        {
            const auto &component = mesh_components[index];
            const ECS::Entity entity = registry.GetEntity<ECS::StaticMeshComponent>(index);
            if (!scene.IsValidEntity(entity) || scene.IsEntityPendingDelete(entity) || !scene.IsEntityEnabled(entity) ||
                !registry.IsComponentEnabled<ECS::StaticMeshComponent>(entity))
                continue;
            const auto mesh = component._p_mesh;
            if (!mesh || mesh->SubmeshCount() == 0u || mesh->GetVertices().empty())
                continue;
            const Math::Matrix4x4f world = ResolveEntityWorldMatrix(scene, entity);
            const Math::Matrix4x4f inverse = Math::MatrixInverse(world);
            const Math::Vector3f local_start = Math::TransformCoord(inverse, normalized_ray._start);
            const Math::Vector3f local_dir_raw = TransformDirection(inverse, normalized_ray._dir);
            const Math::Vector3f local_dir = Math::Normalize(local_dir_raw);
            if (!std::isfinite(local_dir.x) || !std::isfinite(local_dir.y) || !std::isfinite(local_dir.z))
                continue;
            const AABB local_bounds = mesh->GetBoundBox(0);
            const AABB expanded(local_bounds._min - Math::Vector3f(1e-3f), local_bounds._max + Math::Vector3f(1e-3f));
            if (!AABB::Intersect(expanded, local_start, local_dir))
                continue;
            const auto vertices = mesh->GetVertices();
            for (u16 submesh = 0u; submesh < mesh->SubmeshCount(); ++submesh)
            {
                const auto indices = mesh->GetIndices(submesh);
                for (size_t i = 0u; i + 2u < indices.size(); i += 3u)
                {
                    if (indices[i] >= vertices.size() || indices[i + 1u] >= vertices.size() || indices[i + 2u] >= vertices.size())
                        continue;
                    const Math::Vector3f v0 = Math::TransformCoord(world, vertices[indices[i]]);
                    const Math::Vector3f v1 = Math::TransformCoord(world, vertices[indices[i + 1u]]);
                    const Math::Vector3f v2 = Math::TransformCoord(world, vertices[indices[i + 2u]]);
                    f32 distance = 0.0f;
                    if (!IntersectTriangle(normalized_ray, v0, v1, v2, distance) || distance <= 1e-4f || distance > best_distance)
                        continue;
                    Math::Vector3f normal = Math::CrossProduct(v1 - v0, v2 - v0);
                    const f32 normal_length_sq = Math::DotProduct(normal, normal);
                    if (normal_length_sq <= 1e-12f || !std::isfinite(normal_length_sq))
                        continue;
                    normal = normal / std::sqrt(normal_length_sq);
                    if (Math::DotProduct(normal, normalized_ray._dir) > 0.0f)
                        normal = normal * -1.0f;
                    best_distance = distance;
                    hit_any = true;
                    out._hit = true;
                    out._position_ws = normalized_ray._start + normalized_ray._dir * distance;
                    out._normal_ws = normal;
                    out._terrain_guid = Guid::EmptyGuid();
                    out._dominant_terrain_layer = 0u;
                    out._dominant_layer_weight = 0.0f;
                    out._hit_entity = entity;
                }
            }
        }
        return hit_any;
    }

    bool SampleFoliageSurface(SceneManagement::Scene &scene, Math::Vector2f xz, f32 center_y, f32 vertical_search, FoliageSurfaceSample &out)
    {
        out = FoliageSurfaceSample{};
        const f32 search = std::isfinite(vertical_search) && vertical_search > 0.0f ? vertical_search : 1000.0f;
        const Ray ray{Math::Vector3f(xz.x, center_y + search, xz.y), Math::Vector3f(0.0f, -1.0f, 0.0f)};
        return RaycastFoliageSurface(scene, ray, search * 2.0f, out);
    }

    FoliageSurfaceSampler MakeFoliageSceneSampler(SceneManagement::Scene &scene, f32 vertical_search)
    {
        SceneManagement::Scene *scene_pointer = &scene;
        return [scene_pointer, vertical_search](Math::Vector2f xz, f32 hint_y, FoliageSurfaceSample &out)
        {
            return scene_pointer != nullptr && SampleFoliageSurface(*scene_pointer, xz, hint_y, vertical_search, out);
        };
    }

    bool InsertFoliageInBrushDisc(FoliageComponent &component, u32 layer_index, Math::Vector3f center_ws, f32 radius, f32 hardness,
                                  f32 density, const FoliageBrushFilter &filter, const FoliageSurfaceSampler &sampler, u32 seed,
                                  FoliageBrushResult *result, String *error)
    {
        FoliageBrushResult local_result{};
        local_result._before_instances = static_cast<u32>(component._instances.size());
        local_result._after_instances = local_result._before_instances;
        if (!ValidBrushCommon(radius, hardness, density, error))
            return false;
        if (layer_index >= component._layers.size())
            return Fail(error, "Foliage brush layer index is out of range");
        if (!sampler)
            return Fail(error, "Foliage brush surface sampler is required");
        if (density <= 0.0f)
        {
            if (result)
                *result = local_result;
            return true;
        }
        const f64 area = kFoliagePi * static_cast<f64>(radius) * static_cast<f64>(radius);
        const f64 candidate_count_estimate = std::ceil(area * density);
        if (!std::isfinite(candidate_count_estimate) || candidate_count_estimate > kMaxBrushCandidates)
            return Fail(error, "Foliage brush candidate budget exceeded");
        const u32 candidate_count = static_cast<u32>(std::max<f64>(0.0, candidate_count_estimate));
        local_result._candidates = candidate_count;
        const f32 min_distance = std::max(0.0f, filter._min_distance);
        const f32 chunk_size = ComponentFoliageChunkSize(component);
        const f32 search_radius = radius + min_distance;
        const i32 min_cell_x = FoliageChunkCoord(center_ws.x - search_radius, chunk_size);
        const i32 max_cell_x = FoliageChunkCoord(center_ws.x + search_radius, chunk_size);
        const i32 min_cell_z = FoliageChunkCoord(center_ws.z - search_radius, chunk_size);
        const i32 max_cell_z = FoliageChunkCoord(center_ws.z + search_radius, chunk_size);
        std::unordered_map<u64, Vector<Math::Vector2f>> existing_points;
        double spacing = 0.0;
        if (min_distance > 0.0f)
        {
            spacing = static_cast<double>(min_distance);
            for (const auto &chunk : component._chunks)
            {
                if (chunk._cell_x < min_cell_x || chunk._cell_x > max_cell_x || chunk._cell_z < min_cell_z ||
                    chunk._cell_z > max_cell_z)
                    continue;
                if (static_cast<u64>(chunk._instance_offset) + chunk._instance_count > component._instances.size())
                    continue;
                for (u32 index = 0u; index < chunk._instance_count; ++index)
                {
                    const auto &instance = component._instances[chunk._instance_offset + index];
                    const i32 cx = MinDistanceCell(instance._position.x, min_distance);
                    const i32 cz = MinDistanceCell(instance._position.z, min_distance);
                    existing_points[SpatialKey(cx, cz)].push_back(Math::Vector2f(instance._position.x, instance._position.z));
                }
            }
        }
        Vector<Render::FoliageInstanceData> accepted;
        accepted.reserve(std::min<u32>(candidate_count, 4096u));
        for (u32 candidate = 0u; candidate < candidate_count; ++candidate)
        {
            const f32 radial_u = (static_cast<f32>(candidate) + 0.5f) / static_cast<f32>(candidate_count);
            const f32 radius_norm = std::sqrt(std::clamp(radial_u, 0.0f, 1.0f));
            const f32 angle = static_cast<f32>(candidate) * 2.39996322972865332f +
                Hash01(seed, candidate, 0u) * 0.7f;
            if (radius_norm > hardness && hardness < 1.0f)
            {
                const f32 falloff = (radius_norm - hardness) / std::max(1.0f - hardness, 1e-4f);
                if (Hash01(seed, candidate, 1u) > 1.0f - std::clamp(falloff, 0.0f, 1.0f))
                    continue;
            }
            const f32 jitter_radius = radius * radius_norm * (0.85f + 0.15f * Hash01(seed, candidate, 2u));
            const Math::Vector2f xz{center_ws.x + std::cos(angle) * jitter_radius, center_ws.z + std::sin(angle) * jitter_radius};
            FoliageSurfaceSample sample{};
            if (!sampler(xz, center_ws.y, sample) || !sample._hit)
            {
                ++local_result._rejected_filter;
                continue;
            }
            if (!std::isfinite(sample._position_ws.x) || !std::isfinite(sample._position_ws.y) || !std::isfinite(sample._position_ws.z))
            {
                ++local_result._rejected_filter;
                continue;
            }
            if (sample._position_ws.y < filter._min_height || sample._position_ws.y > filter._max_height)
            {
                ++local_result._rejected_filter;
                continue;
            }
            const f32 normal_y = std::clamp(sample._normal_ws.y, -1.0f, 1.0f);
            const f32 slope_deg = std::acos(normal_y) * (180.0f / 3.14159265358979323846f);
            if (!std::isfinite(slope_deg) || slope_deg < filter._min_slope_deg || slope_deg > filter._max_slope_deg)
            {
                ++local_result._rejected_filter;
                continue;
            }
            if (filter._filter_terrain_layer)
            {
                if (sample._terrain_guid.IsEmpty() || sample._dominant_terrain_layer != filter._terrain_layer_index ||
                    sample._dominant_layer_weight < filter._min_terrain_layer_weight)
                {
                    ++local_result._rejected_filter;
                    continue;
                }
            }
            if (min_distance > 0.0f)
            {
                const i32 cx = MinDistanceCell(sample._position_ws.x, min_distance);
                const i32 cz = MinDistanceCell(sample._position_ws.z, min_distance);
                bool conflict = false;
                for (i32 dz = -1; dz <= 1 && !conflict; ++dz)
                {
                    for (i32 dx = -1; dx <= 1 && !conflict; ++dx)
                    {
                        const auto found = existing_points.find(SpatialKey(cx + dx, cz + dz));
                        if (found == existing_points.end())
                            continue;
                        for (const auto &point : found->second)
                        {
                            if (std::hypot(static_cast<double>(point.x) - sample._position_ws.x,
                                           static_cast<double>(point.y) - sample._position_ws.z) < spacing)
                            {
                                conflict = true;
                                break;
                            }
                        }
                    }
                }
                if (conflict)
                {
                    ++local_result._rejected_distance;
                    continue;
                }
            }
            Render::FoliageInstanceData instance{};
            FillInstanceFromCandidate(sample._position_ws, sample._normal_ws, filter, seed, candidate, instance);
            accepted.push_back(instance);
            if (min_distance > 0.0f)
            {
                const i32 cx = MinDistanceCell(sample._position_ws.x, min_distance);
                const i32 cz = MinDistanceCell(sample._position_ws.z, min_distance);
                existing_points[SpatialKey(cx, cz)].push_back(Math::Vector2f(sample._position_ws.x, sample._position_ws.z));
            }
        }
        if (accepted.empty())
        {
            if (result)
                *result = local_result;
            return true;
        }
        std::map<FoliageChunkKey, Vector<Render::FoliageInstanceData>> additions;
        for (const auto &instance : accepted)
        {
            const FoliageChunkKey key = FoliageChunkKeyForPosition(component, layer_index, Math::Vector3f(instance._position));
            additions[key].push_back(instance);
        }
        bool any_changed = false;
        for (const auto &[key, list] : additions)
        {
            FoliageChunkSnapshot existing{};
            CaptureFoliageChunkSnapshot(component, key, existing);
            existing._instances.insert(existing._instances.end(), list.begin(), list.end());
            bool changed = false;
            if (!SetFoliageChunkInstancesInternal(component, key, existing._instances, false, changed))
                return Fail(error, "Failed to update Foliage chunk while inserting");
            if (changed)
            {
                any_changed = true;
                ++local_result._touched_chunks;
                local_result._inserted += static_cast<u32>(list.size());
            }
        }
        if (any_changed)
            component.MarkDirty();
        local_result._after_instances = static_cast<u32>(component._instances.size());
        if (result)
            *result = local_result;
        return true;
    }

    bool EraseFoliageInBrushDisc(FoliageComponent &component, i32 layer_index, Math::Vector3f center_ws, f32 radius, f32 hardness,
                                 f32 strength, u32 seed, FoliageBrushResult *result, String *error)
    {
        FoliageBrushResult local_result{};
        local_result._before_instances = static_cast<u32>(component._instances.size());
        local_result._after_instances = local_result._before_instances;
        if (!std::isfinite(radius) || radius <= 0.0f || !std::isfinite(hardness) || hardness < 0.0f || hardness > 1.0f ||
            !std::isfinite(strength) || strength < 0.0f)
            return Fail(error, "Foliage erase parameters must be finite and valid");
        if (layer_index < -1 || (layer_index >= 0 && static_cast<u32>(layer_index) >= component._layers.size()))
            return Fail(error, "Foliage erase layer index is out of range");
        if (strength <= 0.0f)
        {
            if (result)
                *result = local_result;
            return true;
        }
        const Vector<FoliageChunkDesc> chunk_snapshot = component._chunks;
        bool any_changed = false;
        for (const auto &chunk : chunk_snapshot)
        {
            if (layer_index >= 0 && chunk._layer_index != static_cast<u32>(layer_index))
                continue;
            const FoliageChunkKey key{chunk._layer_index, chunk._cell_x, chunk._cell_z};
            u32 current_index = 0u;
            if (!FindFoliageChunkIndex(component, key, current_index))
                continue;
            const auto &current = component._chunks[current_index];
            if (static_cast<u64>(current._instance_offset) + current._instance_count > component._instances.size())
                continue;
            Vector<Render::FoliageInstanceData> remaining;
            remaining.reserve(current._instance_count);
            u32 removed = 0u;
            for (u32 index = 0u; index < current._instance_count; ++index)
            {
                const auto &instance = component._instances[current._instance_offset + index];
                const f32 dx = instance._position.x - center_ws.x;
                const f32 dz = instance._position.z - center_ws.z;
                const f32 distance = std::sqrt(dx * dx + dz * dz);
                bool remove = false;
                if (distance <= radius)
                {
                    const f32 normalized = radius > 0.0f ? distance / radius : 0.0f;
                    f32 probability = 1.0f;
                    if (hardness < 1.0f && normalized > hardness)
                        probability = std::max(0.0f, (1.0f - normalized) / std::max(1.0f - hardness, 1e-4f));
                    probability *= std::clamp(strength, 0.0f, 1.0f);
                    remove = probability >= 0.9999f ||
                        Hash01(seed, static_cast<u64>(current._instance_offset + index),
                               0x9eu ^ (instance._packed_rot_seed & 0xffu)) < probability;
                }
                if (remove)
                    ++removed;
                else
                    remaining.push_back(instance);
            }
            if (removed == 0u)
                continue;
            bool changed = false;
            if (!SetFoliageChunkInstancesInternal(component, key, remaining, false, changed))
                return Fail(error, "Failed to update Foliage chunk while erasing");
            if (changed)
            {
                any_changed = true;
                ++local_result._touched_chunks;
                local_result._removed += removed;
            }
        }
        if (any_changed)
            component.MarkDirty();
        local_result._after_instances = static_cast<u32>(component._instances.size());
        if (result)
            *result = local_result;
        return true;
    }

    bool AdjustFoliageDensityInDisc(FoliageComponent &component, u32 layer_index, Math::Vector3f center_ws, f32 radius, f32 hardness,
                                    f32 target_density, const FoliageBrushFilter &filter, const FoliageSurfaceSampler &sampler,
                                    u32 seed, FoliageBrushResult *result, String *error)
    {
        FoliageBrushResult local_result{};
        local_result._before_instances = static_cast<u32>(component._instances.size());
        local_result._after_instances = local_result._before_instances;
        if (!std::isfinite(radius) || radius <= 0.0f || !std::isfinite(hardness) || hardness < 0.0f || hardness > 1.0f ||
            !std::isfinite(target_density) || target_density < 0.0f)
            return Fail(error, "Foliage density parameters must be finite and valid");
        if (layer_index >= component._layers.size())
            return Fail(error, "Foliage density layer index is out of range");
        const f64 area = kFoliagePi * static_cast<f64>(radius) * static_cast<f64>(radius);
        const f64 falloff_average = std::clamp<f64>(hardness + 0.5 * (1.0 - hardness), 0.05, 1.0);
        const u32 desired = static_cast<u32>(std::max<i64>(0, std::llround(area * target_density * falloff_average)));
        const f32 radius_sq = radius * radius;
        u32 current = 0u;
        for (const auto &chunk : component._chunks)
        {
            if (chunk._layer_index != layer_index)
                continue;
            for (u32 index = 0u; index < chunk._instance_count; ++index)
            {
                const auto &instance = component._instances[chunk._instance_offset + index];
                const f32 dx = instance._position.x - center_ws.x;
                const f32 dz = instance._position.z - center_ws.z;
                if (dx * dx + dz * dz <= radius_sq)
                    ++current;
            }
        }
        if (current == desired)
        {
            if (result)
                *result = local_result;
            return true;
        }
        if (current > desired)
        {
            const u32 excess = current - desired;
            u32 removed = 0u;
            if (!RemoveFoliageInstancesInDisc(component, layer_index, center_ws, radius, hardness, 1.0f, seed, excess, true, removed))
                return Fail(error, "Failed to thin Foliage density");
            local_result._removed = removed;
            local_result._adjusted = removed;
            local_result._touched_chunks = removed > 0u ? 1u : 0u;
        }
        else
        {
            const u32 needed = desired - current;
            const f32 insert_density = static_cast<f32>(static_cast<f64>(needed) / std::max(1e-6, area * falloff_average));
            FoliageBrushResult insert_result{};
            if (!InsertFoliageInBrushDisc(component, layer_index, center_ws, radius, hardness, std::max(insert_density, 1e-4f), filter,
                                          sampler, seed ^ 0x51ed270bu, &insert_result, error))
                return false;
            local_result._candidates = insert_result._candidates;
            local_result._rejected_filter = insert_result._rejected_filter;
            local_result._rejected_distance = insert_result._rejected_distance;
            local_result._inserted = insert_result._inserted;
            local_result._adjusted = insert_result._inserted;
            local_result._touched_chunks = insert_result._touched_chunks;
        }
        local_result._after_instances = static_cast<u32>(component._instances.size());
        if (result)
            *result = local_result;
        return true;
    }

    bool FindFoliageBakedRecipe(const FoliageComponent &component, const String &recipe_id, FoliageBakedRecipeDesc &out)
    {
        for (const auto &recipe : component._baked_recipes)
        {
            if (recipe._recipe_id == recipe_id)
            {
                out = recipe;
                return true;
            }
        }
        return false;
    }

    bool RemoveFoliageBakedRecipe(FoliageComponent &component, const String &recipe_id)
    {
        u32 recipe_index = static_cast<u32>(component._baked_recipes.size());
        for (u32 index = 0u; index < static_cast<u32>(component._baked_recipes.size()); ++index)
        {
            if (component._baked_recipes[index]._recipe_id == recipe_id)
            {
                recipe_index = index;
                break;
            }
        }
        if (recipe_index >= component._baked_recipes.size())
            return false;
        const FoliageBakedRecipeDesc recipe = component._baked_recipes[recipe_index];
        const u32 layer_offset = std::min(recipe._layer_offset, static_cast<u32>(component._layers.size()));
        const u32 layer_count = std::min(recipe._layer_count, static_cast<u32>(component._layers.size()) - layer_offset);
        const u32 layer_end = layer_offset + layer_count;
        Vector<std::pair<u32, Render::FoliageInstanceData>> remaining_entries;
        remaining_entries.reserve(component._instances.size());
        for (const auto &chunk : component._chunks)
        {
            if (chunk._layer_index >= layer_offset && chunk._layer_index < layer_end)
                continue;
            if (static_cast<u64>(chunk._instance_offset) + chunk._instance_count > component._instances.size())
                continue;
            const u32 new_layer = chunk._layer_index >= layer_end ? chunk._layer_index - layer_count : chunk._layer_index;
            for (u32 index = 0u; index < chunk._instance_count; ++index)
                remaining_entries.emplace_back(new_layer, component._instances[chunk._instance_offset + index]);
        }
        component._layers.erase(component._layers.begin() + static_cast<std::ptrdiff_t>(layer_offset),
                                component._layers.begin() + static_cast<std::ptrdiff_t>(layer_end));
        component._baked_recipes.erase(component._baked_recipes.begin() + static_cast<std::ptrdiff_t>(recipe_index));
        for (auto &other : component._baked_recipes)
        {
            if (other._layer_offset >= layer_end)
                other._layer_offset -= layer_count;
            else if (other._layer_offset > layer_offset)
                other._layer_offset = layer_offset;
        }
        RebuildChunksFromLayerInstances(component, remaining_entries, false);
        component.MarkDirty();
        return true;
    }

    bool BakeFoliageScatterRecipe(FoliageComponent &component, const Vector<FoliageLayerDesc> &layers,
                                  const Vector<FoliagePlacementInput> &placements, const String &recipe_id,
                                  u64 config_hash, u64 placement_hash, u32 max_instances, String *error)
    {
        if (recipe_id.empty() || recipe_id.size() > 96u)
            return Fail(error, "Foliage baked recipe requires a nonempty recipe id up to 96 characters");
        if (layers.empty() || layers.size() > 64u)
            return Fail(error, "Foliage baked recipe layer count is invalid");
        if (max_instances == 0u || max_instances > 1000000u)
            return Fail(error, "Foliage baked recipe instance cap is invalid");
        if (!std::isfinite(component._chunk_size) || component._chunk_size <= 0.0f)
            return Fail(error, "Foliage component chunk size must be finite and positive");
        for (const auto &layer : layers)
        {
            if (!std::isfinite(layer._cull_distance) || layer._cull_distance <= 0.0f ||
                !std::isfinite(layer._fade_range) || layer._fade_range < 0.0f ||
                !std::isfinite(layer._shadow_cull_distance) || layer._shadow_cull_distance < 0.0f)
                return Fail(error, "Foliage baked layer metadata is invalid");
        }
        for (const auto &placement : placements)
        {
            if (placement._layer_index >= layers.size())
                return Fail(error, "Foliage baked placement layer index is out of range");
            if (!std::isfinite(placement._position.x) || !std::isfinite(placement._position.y) || !std::isfinite(placement._position.z) ||
                !std::isfinite(placement._scale.x) || !std::isfinite(placement._scale.y) || !std::isfinite(placement._scale.z) ||
                !std::isfinite(placement._yaw_rad) || !std::isfinite(placement._tilt_rad) || !std::isfinite(placement._seed) ||
                !std::isfinite(placement._tint.x) || !std::isfinite(placement._tint.y) || !std::isfinite(placement._tint.z) ||
                !std::isfinite(placement._tint.w))
                return Fail(error, "Foliage baked placement has non-finite data");
        }
        FoliageComponent candidate = component;
        const bool has_existing = std::any_of(candidate._baked_recipes.begin(), candidate._baked_recipes.end(),
            [&](const FoliageBakedRecipeDesc &recipe) { return recipe._recipe_id == recipe_id; });
        if (has_existing)
            RemoveFoliageBakedRecipe(candidate, recipe_id);
        const u32 existing_instances = static_cast<u32>(candidate._instances.size());
        if (static_cast<u64>(existing_instances) + placements.size() > max_instances)
            return Fail(error, "Foliage baked recipe exceeds the component instance cap");
        const u32 old_layer_count = static_cast<u32>(candidate._layers.size());
        if (old_layer_count + layers.size() > 256u)
            return Fail(error, "Foliage component layer count exceeds 256");
        candidate._layers.insert(candidate._layers.end(), layers.begin(), layers.end());
        std::map<FoliageChunkKey, Vector<Render::FoliageInstanceData>> grouped;
        for (const auto &placement : placements)
        {
            Render::FoliageInstanceData instance{};
            instance._position = {placement._position.x, placement._position.y, placement._position.z};
            instance._packed_rot_seed = PackFoliageRotationSeed(placement._yaw_rad, placement._tilt_rad, placement._seed);
            instance._scale = {placement._scale.x, placement._scale.y, placement._scale.z};
            instance._packed_tint = PackFoliageTint(placement._tint);
            const u32 layer_index = old_layer_count + placement._layer_index;
            const FoliageChunkKey key = FoliageChunkKeyForPosition(candidate, layer_index, placement._position);
            grouped[key].push_back(instance);
        }
        for (const auto &[key, list] : grouped)
        {
            FoliageChunkDesc chunk{};
            chunk._layer_index = key._layer_index;
            chunk._cell_x = key._cell_x;
            chunk._cell_z = key._cell_z;
            chunk._instance_offset = static_cast<u32>(candidate._instances.size());
            chunk._instance_count = static_cast<u32>(list.size());
            const AABB local_box = LayerLocalBounds(candidate._layers[key._layer_index]);
            Math::Vector3f bounds_min(std::numeric_limits<f32>::max());
            Math::Vector3f bounds_max(std::numeric_limits<f32>::lowest());
            for (const auto &instance : list)
            {
                candidate._instances.push_back(instance);
                ComputeFoliageInstanceWorldBounds(local_box, instance, bounds_min, bounds_max);
            }
            chunk._bounds_min = bounds_min;
            chunk._bounds_max = bounds_max;
            candidate._chunks.push_back(chunk);
        }
        FoliageBakedRecipeDesc recipe{};
        recipe._recipe_id = recipe_id;
        recipe._config_hash = config_hash;
        recipe._placement_hash = placement_hash;
        recipe._layer_offset = old_layer_count;
        recipe._layer_count = static_cast<u32>(layers.size());
        recipe._instance_count = static_cast<u32>(placements.size());
        candidate._baked_recipes.push_back(std::move(recipe));
        candidate.MarkDirty();
        component = std::move(candidate);
        return true;
    }
}
