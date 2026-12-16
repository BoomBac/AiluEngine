#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Common/Log.h"
#include "Physics/3D/Physics3DWorld.h"
#include <algorithm>
#include <cmath>

namespace Ailu
{
    namespace
    {
        Physics3DResult Invalid(const char *message) { return {EPhysics3DError::kInvalidArgument, message}; }
        bool Range(float value, float minimum, float maximum) { return std::isfinite(value) && value >= minimum && value <= maximum; }
        bool Center(const Vector3f &value) { return Range(value.x, -10000, 10000) && Range(value.y, -10000, 10000) && Range(value.z, -10000, 10000); }
    }// namespace

    void SceneRigidBodyComponentDocument::CaptureFrom(const ECS::CRigidBody &component)
    {
        _physics_schema_version = 1u;
        _mass = component._mass;
        _motion = component._motion == EPhysics3DMotion::kStatic      ? "kStatic"
                  : component._motion == EPhysics3DMotion::kDynamic   ? "kDynamic"
                  : component._motion == EPhysics3DMotion::kKinematic ? "kKinematic"
                                                                      : "invalid";
        _gravity_scale = component._gravity_scale;
        _allow_sleeping = component._allow_sleeping;
        _continuous = component._continuous;
    }
    Physics3DResult SceneRigidBodyComponentDocument::ApplyTo(ECS::CRigidBody &component) const
    {
        if (_physics_schema_version > 1) return Invalid("Rigidbody: unsupported physics schema version");
        ECS::CRigidBody candidate;
        candidate._mass = _mass;
        if (_physics_schema_version == 1)
        {
            if (_motion == "kStatic") candidate._motion = EPhysics3DMotion::kStatic;
            else if (_motion == "kDynamic")
                candidate._motion = EPhysics3DMotion::kDynamic;
            else if (_motion == "kKinematic")
                candidate._motion = EPhysics3DMotion::kKinematic;
            else
                return Invalid("Rigidbody: unknown motion type");
            candidate._gravity_scale = _gravity_scale;
            candidate._allow_sleeping = _allow_sleeping;
            candidate._continuous = _continuous;
        }
        if (!Range(candidate._mass, candidate._motion == EPhysics3DMotion::kStatic ? 0.0f : 0.0001f, 1.0e8f))
            return Invalid("Rigidbody: mass outside supported range");
        if (!Range(candidate._gravity_scale, -100, 100)) return Invalid("Rigidbody: gravity scale must be finite and within -100..100");
        component = candidate;// Runtime velocities, forces and legacy inertia never come from asset data.
        return {};
    }
    void SceneColliderComponentDocument::CaptureFrom(const ECS::CCollider &component)
    {
        _physics_schema_version = 1u;
        _type = component._type == ECS::EColliderType::kBox       ? "kBox"
                : component._type == ECS::EColliderType::kSphere  ? "kSphere"
                : component._type == ECS::EColliderType::kCapsule ? "kCapsule"
                                                                  : "invalid";
        _is_trigger = component._is_trigger;
        _center = component._center;
        _param = component._param;
        _friction = component._friction;
        _restitution = component._restitution;
        _layer = component._layer;
        _mask = component._mask;
    }
    Physics3DResult SceneColliderComponentDocument::ApplyTo(ECS::CCollider &component) const
    {
        if (_physics_schema_version > 1) return Invalid("Collider: unsupported physics schema version");
        ECS::CCollider candidate;
        if (_type == "kBox" || (_physics_schema_version == 0 && _type.empty())) candidate._type = ECS::EColliderType::kBox;
        else if (_type == "kSphere")
            candidate._type = ECS::EColliderType::kSphere;
        else if (_type == "kCapsule")
            candidate._type = ECS::EColliderType::kCapsule;
        else
            return Invalid("Collider: unknown shape type");
        candidate._center = _center;
        candidate._param = _param;
        if (_physics_schema_version == 1)
        {
            candidate._is_trigger = _is_trigger;
            candidate._friction = _friction;
            candidate._restitution = _restitution;
            candidate._layer = _layer;
            candidate._mask = _mask;
        }
        if (!Center(_center)) return Invalid("Collider: center must be finite and within -10000..10000 metres");
        if (!std::isfinite(_param.x) || !std::isfinite(_param.y) || !std::isfinite(_param.z)) return Invalid("Collider: nonfinite dimensions");
        if (!Range(_param.x, 0.0001f, 10000)) return Invalid("Collider: half extent/radius outside supported range");
        if (candidate._type == ECS::EColliderType::kBox && (!Range(_param.y, 0.0001f, 10000) || !Range(_param.z, 0.0001f, 10000)))
            return Invalid("Collider: Box half extents outside supported range");
        if (candidate._type == ECS::EColliderType::kCapsule && (!Range(_param.y, 0, 20000) || !Range(_param.z, 0, 2) || std::floor(_param.z) != _param.z))
            return Invalid("Collider: Capsule requires cylinder length 0..20000 metres and axis 0/1/2");
        if (!Range(candidate._friction, 0, 10) || !Range(candidate._restitution, 0, 1) || candidate._layer > 31)
            return Invalid("Collider: invalid friction/restitution/layer");
        component = candidate;
        return {};
    }
    void SceneCharacterController3DComponentDocument::CaptureFrom(const ECS::CCharacterController3D &component)
    {
        _character_schema_version = 1;
        _radius = component._radius;
        _cylinder_half_height = component._cylinder_half_height;
        _center = component._center;
        _step_height = component._step_height;
        _max_slope_degrees = component._max_slope_degrees;
        _gravity = component._gravity;
        _max_speed = component._max_speed;
        _jump_speed = component._jump_speed;
        _layer = component._layer;
        _mask = component._mask;
    }
    Physics3DResult SceneCharacterController3DComponentDocument::ApplyTo(ECS::CCharacterController3D &component) const
    {
        if (_character_schema_version != 1 || _layer > 31)
        {
            return Invalid("Character: unsupported schema or layer outside0..31");
        }
        Physics3DCharacterDesc description;
        description._radius = _radius;
        description._cylinder_half_height = _cylinder_half_height;
        description._center = _center;
        description._step_height = _step_height;
        description._max_slope_degrees = _max_slope_degrees;
        description._gravity = _gravity;
        description._max_speed = _max_speed;
        description._jump_speed = _jump_speed;
        description._layer = static_cast<uint8_t>(_layer);
        description._mask = _mask;
        const auto result = Physics3DWorld::ValidateCharacterDescription(description);
        if (!result)
        {
            return result;
        }
        ECS::CCharacterController3D candidate;
        candidate._radius = _radius;
        candidate._cylinder_half_height = _cylinder_half_height;
        candidate._center = _center;
        candidate._step_height = _step_height;
        candidate._max_slope_degrees = _max_slope_degrees;
        candidate._gravity = _gravity;
        candidate._max_speed = _max_speed;
        candidate._jump_speed = _jump_speed;
        candidate._layer = _layer;
        candidate._mask = _mask;
        component = candidate;
        return {};
    }
    bool ValidateScenePhysics3DDocument(const SceneEntityDocument &document, bool supported_character_parent, bool entity_enabled_in_hierarchy)
    {
        ECS::CRigidBody rigid_body;
        ECS::CCollider collider;
        auto result = document._has_rigidbody_component ? document._rigidbody_component.ApplyTo(rigid_body) : Physics3DResult{};
        if (result && document._has_collider_component) result = document._collider_component.ApplyTo(collider);
        ECS::CCharacterController3D character;
        if (result && document._has_character_controller_3d_component)
        {
            result = document._character_controller_3d_component.ApplyTo(character);
        }
        const auto enabled = [&](const char *name)
        { return std::find(document._disabled_components.begin(), document._disabled_components.end(), name) == document._disabled_components.end(); };
        if (result && entity_enabled_in_hierarchy && (!document._has_hierarchy_component || document._hierarchy_component._enabled) &&
            enabled("TransformComponent") && document._has_character_controller_3d_component && enabled("CCharacterController3D"))
        {
            if (!supported_character_parent)
            {
                result = Invalid("Character: unsupported_parent; use the identity Scene root or a supported top-level document");
            }
            else if ((document._has_collider_component && enabled("CCollider")) || (document._has_rigidbody_component && enabled("CRigidBody")) ||
                     (document._has_collider_2d_component && enabled("Collider2DComponent")) ||
                     (document._has_rigidbody_2d_component && enabled("RigidBody2DComponent")) ||
                     (document._has_terrain_component && document._terrain_component._enable_collision && enabled("TerrainComponent")))
            {
                result = Invalid("Character: enabled ordinary3D/2D or Terrain collision conflicts with character pose ownership");
            }
            else if (!document._has_transform_component || document._transform_component._scale != Vector3f(1))
            {
                result = Invalid("Character: requires Transform with unit local scale");
            }
            else
            {
                Physics3DCharacterDesc pose;
                pose._pose = {document._transform_component._position, document._transform_component._rotation};
                const auto &rotation = pose._pose._rotation;
                const double norm =
                        double(rotation.x) * rotation.x + double(rotation.y) * rotation.y + double(rotation.z) * rotation.z + double(rotation.w) * rotation.w;
                result = Physics3DWorld::ValidateCharacterDescription(pose);
                if (result && std::abs(norm - 1) > 1e-5)
                {
                    result = Invalid("Character: Transform rotation must be normalized yaw");
                }
            }
        }
        if (!result)
        {
            LOG_ERROR("Physics3D document entity '{}' guid {}: {}", document._tag_component._name, document._entity_guid.ToString(), result._message);
            return false;
        }
        if (document._has_collider_component && document._collider_component._physics_schema_version == 0 && document._collider_component._is_trigger)
            LOG_WARNING("Physics3D legacy entity '{}' guid {}: stored trigger=true migrated to solid to preserve historical response",
                        document._tag_component._name, document._entity_guid.ToString());
        return true;
    }
}// namespace Ailu
