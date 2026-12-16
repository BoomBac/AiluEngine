#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Scene/EntityTypes.h"
#include "Framework/Core/String.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Transform.h"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Common/Assert.h"
#include <limits>
#include <utility>

namespace Ailu
{
    namespace ECS
    {
        using Math::Matrix4x4f;
        using Math::Quaternion;
        using Math::Vector3f;

        struct AILU_API TagComponent
        {
            DECLARE_COMPONENT(TagComponent, "Ailu.ECS.TagComponent")
            String _name;
            String _tag = "Untagged";
            u32 _layer_mask = 1u;
            Guid _prefab_entity = Guid::EmptyGuid();
            bool _is_transient = false;
            String _source_scene_guid;
            String _source_object_guid;
        };

        struct AILU_API PersistentIdComponent
        {
            DECLARE_COMPONENT(PersistentIdComponent, "Ailu.ECS.PersistentIdComponent")
            Guid _guid;

            PersistentIdComponent() : _guid(Guid::Generate()) {}
            explicit PersistentIdComponent(Guid guid) : _guid(std::move(guid)) {}
        };

        struct AILU_API TransformComponent
        {
            DECLARE_COMPONENT(TransformComponent, "Ailu.ECS.TransformComponent")
            inline static u64 kInvalidVersion = std::numeric_limits<u64>::max();
            Transform _local_transform;

            Matrix4x4f _local_matrix = Matrix4x4f::Identity();
            Matrix4x4f _world_matrix = Matrix4x4f::Identity();
            Matrix4x4f _prev_world_matrix = Matrix4x4f::Identity();
            Matrix4x4f _render_world_matrix = Matrix4x4f::Identity();
            Matrix4x4f _prev_render_world_matrix = Matrix4x4f::Identity();
            Vector3f _position = Vector3f::kZero;
            Vector3f _prev_position = Vector3f::kZero;
            Vector3f _render_position = Vector3f::kZero;
            Vector3f _scale = Vector3f::kOne;
            Vector3f _prev_scale = Vector3f::kOne;
            Vector3f _render_scale = Vector3f::kOne;
            Quaternion _rotation = Quaternion::Identity();
            Quaternion _prev_rotation = Quaternion::Identity();
            Quaternion _render_rotation = Quaternion::Identity();

            u64 _local_version = 0u;
            u64 _world_version = 0u;
            u64 _cached_parent_world_version = kInvalidVersion;
            u64 _render_world_version = 1u;

            bool _local_dirty = true;
            bool _world_dirty = true;
            bool _world_to_local_dirty = true;
            bool _reset_render_interpolation = false;
            bool _render_world_settled = false;

            void ResetRenderInterpolation()
            {
                _reset_render_interpolation = true;
                _render_world_settled = false;
            }

            bool SetLocalPosition(const Vector3f &position)
            {
                if (_local_transform._position == position)
                    return false;

                _local_transform._position = position;
                MarkLocalDirty();
                return true;
            }

            Vector3f GetLocalPosition() const
            {
                return _local_transform._position;
            }

            bool SetLocalRotation(const Quaternion &rotation)
            {
                if (_local_transform._rotation == rotation)
                    return false;

                _local_transform._rotation = rotation;
                MarkLocalDirty();
                return true;
            }

            Quaternion GetLocalRotation() const
            {
                return _local_transform._rotation;
            }

            bool SetLocalScale(const Vector3f &scale)
            {
                if (_local_transform._scale == scale)
                    return false;

                _local_transform._scale = scale;
                MarkLocalDirty();
                return true;
            }

            bool SetLocalTransform(const Transform &transform)
            {
                if (_local_transform._position == transform._position && _local_transform._rotation == transform._rotation &&
                    _local_transform._scale == transform._scale)
                    return false;

                _local_transform = transform;
                MarkLocalDirty();
                return true;
            }

            Vector3f GetLocalScale() const
            {
                return _local_transform._scale;
            }

            const Matrix4x4f &GetWorldMatrix() const
            {
                AL_ASSERT(!_world_dirty);
                return _world_matrix;
            }

            u64 GetWorldVersion() const
            {
                AL_ASSERT(!_world_dirty);
                return _world_version;
            }

            const Matrix4x4f &GetRenderWorldMatrix() const
            {
                AL_ASSERT(!_world_dirty);
                return _render_world_matrix;
            }

            u64 GetRenderWorldVersion() const
            {
                AL_ASSERT(!_world_dirty);
                return _render_world_version;
            }
            //world space
            Vector3f GetPosition() const
            {
                AL_ASSERT(!_world_dirty);
                return _position;
            }

            Vector3f GetScale() const
            {
                AL_ASSERT(!_world_dirty);
                return _scale;
            }

            Quaternion GetRotation() const
            {
                AL_ASSERT(!_world_dirty);
                return _rotation;
            }

            Vector3f GetRenderPosition() const
            {
                AL_ASSERT(!_world_dirty);
                return _render_position;
            }

            Vector3f GetRenderScale() const
            {
                AL_ASSERT(!_world_dirty);
                return _render_scale;
            }

            Quaternion GetRenderRotation() const
            {
                AL_ASSERT(!_world_dirty);
                return _render_rotation;
            }

        private:
            void MarkLocalDirty()
            {
                _local_dirty = true;
                _world_dirty = true;
                _render_world_settled = false;
                ++_local_version;
            }
        };

        struct AILU_API CHierarchy
        {
            DECLARE_COMPONENT(CHierarchy, "Ailu.ECS.CHierarchy")
            ECS::Entity _first_child = ECS::kInvalidEntity;
            ECS::Entity _last_child = ECS::kInvalidEntity;
            ECS::Entity _prev_sibling = ECS::kInvalidEntity;
            ECS::Entity _next_sibling = ECS::kInvalidEntity;
            ECS::Entity _parent = ECS::kInvalidEntity;
            u32 _children_num = 0;
            Matrix4x4f _inv_matrix_attach;
            bool _enabled = true;
            bool _enabled_in_hierarchy = true;
        };
    }// namespace ECS
}// namespace Ailu
