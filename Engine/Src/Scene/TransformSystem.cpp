#include "Framework/Common/Log.h"
#include "Scene/TransformSystem.h"
#include "Framework/Common/Profiler.h"
#include "Scene/Components/CoreComponents.h"
#include "pch.h"


namespace Ailu
{
    namespace ECS
    {
        TransformSystem::TransformSystem()
        {
        }

        void TransformSystem::OnPushEntity(Entity entity)
        {
            _order_dirty = true;
        }

        void TransformSystem::AppendSubtree(Register &r, Entity entity, std::unordered_set<Entity> &visited, std::unordered_set<Entity> &visiting)
        {
            if (!_entities.contains(entity) || !r.IsAlive(entity))
                return;
            if (visited.contains(entity))
                return;
            if (visiting.contains(entity))
            {
                LOG_ERROR("TransformSystem::RebuildOrder detected hierarchy cycle at entity {}", entity);
                return;
            }

            visiting.insert(entity);
            visited.insert(entity);
            _ordered_entities.push_back(entity);

            const auto *hier = r.GetComponent<CHierarchy>(entity);
            Entity child = hier != nullptr ? hier->_first_child : kInvalidEntity;
            size_t child_count = 0u;
            while (child != kInvalidEntity)
            {
                if (++child_count > _entities.size())
                {
                    LOG_ERROR("TransformSystem::RebuildOrder sibling chain exceeded transform entity count at parent {}",
                              entity);
                    break;
                }

                const auto *child_hier = r.GetComponent<CHierarchy>(child);
                const Entity next = child_hier != nullptr ? child_hier->_next_sibling : kInvalidEntity;
                AppendSubtree(r, child, visited, visiting);
                child = next;
            }

            visiting.erase(entity);
        }

        void TransformSystem::RebuildOrder(Register &r)
        {
            CpuDiagnosticScope diagnostic_scope("scene.transform_rebuild_order");
            PROFILE_BLOCK_CPU("scene.transform_rebuild_order");
            CpuDiagnosticCollector::Count("scene.transform_order_entities", _entities.size());
            _ordered_entities.clear();
            _ordered_entities.reserve(_entities.size());

            std::unordered_set<Entity> visited;
            std::unordered_set<Entity> visiting;
            visited.reserve(_entities.size());
            visiting.reserve(_entities.size());

            for (Entity entity: _entities)
            {
                if (!r.IsAlive(entity))
                    continue;

                const auto *hier = r.GetComponent<CHierarchy>(entity);
                const bool is_root = hier == nullptr ||
                                     hier->_parent == kInvalidEntity ||
                                     !r.IsAlive(hier->_parent) ||
                                     !_entities.contains(hier->_parent);
                if (is_root)
                    AppendSubtree(r, entity, visited, visiting);
            }

            for (Entity entity: _entities)
            {
                if (r.IsAlive(entity) && !visited.contains(entity))
                {
                    LOG_ERROR("TransformSystem::RebuildOrder found unreachable or cyclic transform entity {}", entity);
                    _ordered_entities.push_back(entity);
                }
            }

            _observed_hierarchy_revision = r.HierarchyRevision();
            _order_dirty = false;
        }

        void TransformSystem::Update(Register &r, f32 delta_time)
        {
            UpdateTransforms(r, false);
        }

        void TransformSystem::UpdateFixed(Register &r)
        {
            UpdateTransforms(r, true);
        }

        void TransformSystem::UpdateTransforms(Register &r, bool fixed_update)
        {
            PROFILE_BLOCK_CPU("TransformSystem::Update")
            const bool hierarchy_changed = _order_dirty || _observed_hierarchy_revision != r.HierarchyRevision() ||
                                           _ordered_entities.size() != _entities.size();
            if (hierarchy_changed)
                RebuildOrder(r);

            for (Entity entity: _ordered_entities)
            {
                auto *transform = r.GetComponent<TransformComponent>(entity);
                if (transform == nullptr)
                    continue;

                const auto *hier = r.GetComponent<CHierarchy>(entity);
                TransformComponent *parent_transform = nullptr;
                if (hier != nullptr && hier->_parent != kInvalidEntity && r.IsAlive(hier->_parent))
                    parent_transform = r.GetComponent<TransformComponent>(hier->_parent);

                const bool parent_world_changed = parent_transform != nullptr &&
                                                  transform->_cached_parent_world_version != parent_transform->_world_version;
                if (parent_transform != nullptr && parent_transform->_reset_render_interpolation)
                    transform->ResetRenderInterpolation();
                if (!hierarchy_changed && !transform->_world_dirty && !parent_world_changed &&
                    !transform->_reset_render_interpolation)
                    continue;

                const bool has_previous_world = transform->_world_version > 0u;
                Transform::ToMatrix(transform->_local_transform, transform->_local_matrix);

                if (parent_transform != nullptr)
                {
                    transform->_world_matrix = transform->_local_matrix * parent_transform->_world_matrix;
                    transform->_cached_parent_world_version = parent_transform->_world_version;

                    Transform parent_world(parent_transform->_position,parent_transform->_rotation,parent_transform->_scale);
                    Transform world = Transform::Combine(parent_world, transform->_local_transform);
                    transform->_position = world._position;
                    transform->_rotation = world._rotation;
                    transform->_scale = world._scale;
                }
                else
                {
                    transform->_world_matrix = transform->_local_matrix;
                    transform->_cached_parent_world_version = TransformComponent::kInvalidVersion;
                    transform->_position = transform->_local_transform._position;
                    transform->_rotation = transform->_local_transform._rotation;
                    transform->_scale = transform->_local_transform._scale;
                }

                // Frame-driven edits must not interpolate against a fixed-step snapshot.
                if (!fixed_update || transform->_reset_render_interpolation)
                {
                    transform->_render_world_settled = false;
                    transform->_prev_world_matrix = transform->_world_matrix;
                    transform->_prev_position = transform->_position;
                    transform->_prev_rotation = transform->_rotation;
                    transform->_prev_scale = transform->_scale;
                }

                if (!has_previous_world)
                {
                    transform->_render_world_settled = false;
                    transform->_prev_world_matrix = transform->_world_matrix;
                    transform->_prev_position = transform->_position;
                    transform->_prev_rotation = transform->_rotation;
                    transform->_prev_scale = transform->_scale;
                    transform->_render_world_matrix = transform->_world_matrix;
                    transform->_prev_render_world_matrix = transform->_world_matrix;
                    transform->_render_position = transform->_position;
                    transform->_render_rotation = transform->_rotation;
                    transform->_render_scale = transform->_scale;
                }

                transform->_render_world_settled = false;
                ++transform->_world_version;
                transform->_local_dirty = false;
                transform->_world_dirty = false;
                transform->_world_to_local_dirty = true;
            }
        }
    }// namespace ECS
}// namespace Ailu
