#include "Physics/3D/Physics3DSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Scene.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainInstanceQuery.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

namespace Ailu::ECS
{
    namespace
    {
        bool Finite(const Vector3f &value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }
        bool InRange(float value, float minimum, float maximum) { return std::isfinite(value) && value >= minimum && value <= maximum; }
        bool SamePosition(const Vector3f &a, const Vector3f &b) { return SqrMagnitude(a - b) < 1.0e-12f; }
        bool SameRotation(const Quaternion &a, const Quaternion &b)
        {
            const double aa = double(a.x) * a.x + double(a.y) * a.y + double(a.z) * a.z + double(a.w) * a.w;
            const double bb = double(b.x) * b.x + double(b.y) * b.y + double(b.z) * b.z + double(b.w) * b.w;
            const double dot = double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z + double(a.w) * b.w;
            return aa > 0 && bb > 0 && std::isfinite(aa) && std::isfinite(bb) && std::abs(dot) / std::sqrt(aa * bb) > 1.0 - 1.0e-12;
        }
        bool CollectTerrainCollisionTiles(const TerrainData &data, const TerrainPublishedChangeSet &change_set,
                                          Vector<Math::Vector2UInt> &tiles)
        {
            std::set<std::pair<u32, u32>> unique;
            for (const auto &block : change_set._dirty_height_blocks)
            {
                if (block.Empty())
                    continue;
                const auto affected = TerrainDirtyTiles(data, block._minimum, {block._maximum.x - 1u, block._maximum.y - 1u}, true);
                for (const auto &tile : affected)
                    unique.emplace(tile.x, tile.y);
            }
            tiles.reserve(unique.size());
            for (const auto &[x, z] : unique)
                tiles.emplace_back(x, z);
            return true;
        }
        bool SamePose(const Physics3DPose &a, const Physics3DPose &b)
        {
            return SamePosition(a._position, b._position) && SameRotation(a._rotation, b._rotation);
        }
        bool UnitRotation(const Quaternion &rotation)
        {
            const double norm = double(rotation.x) * rotation.x + double(rotation.y) * rotation.y +
                                double(rotation.z) * rotation.z + double(rotation.w) * rotation.w;
            return std::isfinite(norm) && std::abs(norm - 1.0) <= 1.0e-5;
        }
        bool VelocityInput(const Vector3f &linear, const Vector3f &angular)
        {
            return Finite(linear) && Finite(angular) && std::abs(linear.x) <= 500 && std::abs(linear.y) <= 500 &&
                   std::abs(linear.z) <= 500 && std::abs(angular.x) <= 47.12389f && std::abs(angular.y) <= 47.12389f && std::abs(angular.z) <= 47.12389f;
        }
        bool SameConfig(const Physics3DBodyDesc &a, const Physics3DBodyDesc &b)
        {
            return a._shape == b._shape && a._motion == b._motion && a._half_extents == b._half_extents && a._radius == b._radius &&
                   a._cylinder_half_height == b._cylinder_half_height && a._capsule_axis == b._capsule_axis && a._center == b._center &&
                   a._mass == b._mass && a._friction == b._friction && a._restitution == b._restitution &&
                   a._gravity_scale == b._gravity_scale && a._allow_sleeping == b._allow_sleeping && a._is_trigger == b._is_trigger &&
                   a._layer == b._layer && a._mask == b._mask && a._continuous == b._continuous;
        }
        bool SameCreationDescription(const Physics3DBodyDesc &a, const Physics3DBodyDesc &b)
        {
            return SameConfig(a, b) && a._user_data == b._user_data && a._linear_damping == b._linear_damping && a._angular_damping == b._angular_damping &&
                   a._pose._position.x == b._pose._position.x && a._pose._position.y == b._pose._position.y && a._pose._position.z == b._pose._position.z &&
                   a._pose._rotation.x == b._pose._rotation.x && a._pose._rotation.y == b._pose._rotation.y &&
                   a._pose._rotation.z == b._pose._rotation.z && a._pose._rotation.w == b._pose._rotation.w;
        }
        Physics3DResult Invalid(const char *message) { return {EPhysics3DError::kInvalidArgument, message}; }
        Physics3DResult DescribeCandidate(Register &r, Entity entity, Entity root, Physics3DBodyDesc &desc,
                                          Physics3DConfigurationDiagnostic &diagnostic, const Physics3DAuthoringConfiguration *candidate)
        {
            const auto fail = [&](const char *code, const char *path, const char *suggestion, const char *message,
                                  EPhysics3DError error = EPhysics3DError::kInvalidArgument)
            {
                diagnostic = {code, path, suggestion};
                return Physics3DResult{error, message};
            };
            if (!r.IsAlive(entity))
                return fail("entity_not_found", "", "Resolve a live entity GUID.", "Entity is not alive", EPhysics3DError::kInvalidState);
            if (!r.HasComponent<TransformComponent>(entity))
                return fail("missing_transform", "Transform", "Add Transform.", "Missing Transform", EPhysics3DError::kInvalidState);
            if (!candidate && !r.HasComponent<CCollider>(entity))
                return fail("missing_collider", "CCollider", "Add a supported Collider.", "Missing Collider", EPhysics3DError::kInvalidState);
            if (!r.IsEntityEnabled(entity) || !r.IsComponentEnabled<TransformComponent>(entity) ||
                (r.HasComponent<CCollider>(entity) && !r.IsComponentEnabled<CCollider>(entity)) ||
                (r.HasComponent<CRigidBody>(entity) && !r.IsComponentEnabled<CRigidBody>(entity)))
                return fail("disabled", "enabled", "Enable entity and physics components.", "Disabled physics configuration", EPhysics3DError::kInvalidState);
            if ((r.HasComponent<Collider2DComponent>(entity) && r.IsComponentEnabled<Collider2DComponent>(entity)) ||
                (r.HasComponent<RigidBody2DComponent>(entity) && r.IsComponentEnabled<RigidBody2DComponent>(entity)))
                return fail("dimension_conflict", "components", "Disable/remove either 2D or 3D physics.", "enabled 2D and 3D physics on the same entity");
            if (r.HasComponent<CCharacterController3D>(entity) && r.IsComponentEnabled<CCharacterController3D>(entity))
            {
                return fail("pose_owner_conflict", "components", "Disable/remove either CharacterController3D or ordinary physics.",
                            "enabled CharacterController3D conflicts with ordinary physics pose ownership");
            }
            const auto *transform = r.GetComponent<TransformComponent>(entity);
            if (const auto *hierarchy = r.GetComponent<CHierarchy>(entity); hierarchy && hierarchy->_parent != kInvalidEntity)
            {
                if (hierarchy->_parent != root || !r.IsAlive(root))
                    return fail("unsupported_parent", "CHierarchy._parent", "Use no parent or the identity scene root.",
                                "3D bodies require scene-root children or no parent");
                const auto *root_transform = r.GetComponent<TransformComponent>(root);
                if (!root_transform || !SamePosition(root_transform->GetLocalPosition(), Vector3f(0)) ||
                    !SameRotation(root_transform->GetLocalRotation(), Quaternion()) || !UnitRotation(root_transform->GetLocalRotation()) ||
                    root_transform->GetLocalScale() != Vector3f(1))
                    return fail("unsupported_parent", "CHierarchy._parent", "Use an identity scene root.",
                                "3D bodies require an identity scene-root transform");
            }
            const auto scale = transform->GetLocalScale();
            if (!Finite(scale) || scale.x <= 0 || scale.y <= 0 || scale.z <= 0)
                return fail("invalid_scale", "Transform._scale", "Use finite positive local scale.", "3D bodies require finite positive scale on every axis");
            desc._pose = {transform->GetLocalPosition(), transform->GetLocalRotation()};
            const auto &rotation = desc._pose._rotation;
            const double norm = double(rotation.x) * rotation.x + double(rotation.y) * rotation.y +
                                double(rotation.z) * rotation.z + double(rotation.w) * rotation.w;
            if (!Finite(desc._pose._position) || std::abs(desc._pose._position.x) > 1.0e6f ||
                std::abs(desc._pose._position.y) > 1.0e6f || std::abs(desc._pose._position.z) > 1.0e6f || !std::isfinite(norm) || norm == 0)
                return fail("invalid_pose", "Transform", "Use a finite bounded position and normalized rotation.", "invalid finite origin pose/quaternion");
            if (!UnitRotation(rotation))
                return fail("invalid_rotation", "Transform._rotation", "Normalize the quaternion.", "3D Transform requires a normalized quaternion");
            const auto *collider = candidate ? &candidate->_collider : r.GetComponent<CCollider>(entity);
            if (!Finite(collider->_param) || !Finite(collider->_center))
                return fail("invalid_collider", "CCollider", "Use finite local dimensions/center.", "non-finite collider dimensions/center");
            if (std::abs(collider->_center.x) > 10000 || std::abs(collider->_center.y) > 10000 || std::abs(collider->_center.z) > 10000)
                return fail("invalid_collider", "_center", "Keep local center within -10000..10000 metres.",
                            "local Collider center requires -10000..10000 metres");
            if (!InRange(collider->_param.x, 0.0001f, 10000))
                return fail("invalid_collider", "_param.x", "Use a local radius/half extent in 0.0001..10000 metres.",
                            "local Collider half extent/radius requires 0.0001..10000 metres");
            if (collider->_layer > 31)
                return fail("invalid_collider", "_layer", "Choose a layer in 0..31.", "Collider layer must be 0..31");
            desc._friction = collider->_friction;
            desc._restitution = collider->_restitution;
            desc._is_trigger = collider->_is_trigger;
            desc._layer = static_cast<uint8_t>(collider->_layer);
            desc._mask = collider->_mask;
            desc._center = collider->_center * scale;
            desc._user_data = entity;
            if (collider->_type == EColliderType::kBox)
            {
                desc._shape = EPhysics3DShape::kBox;
                if (!InRange(collider->_param.y, 0.0001f, 10000) || !InRange(collider->_param.z, 0.0001f, 10000))
                    return fail("invalid_collider", "_param", "Use local half extents in 0.0001..10000 metres.",
                                "local Box half extents require 0.0001..10000 metres");
                desc._half_extents = collider->_param * scale;
            }
            else if (collider->_type == EColliderType::kSphere)
            {
                desc._shape = EPhysics3DShape::kSphere;
                // Keep the primitive spherical, enclosing its nonuniformly scaled local sphere.
                desc._radius = collider->_param.x * std::max({scale.x, scale.y, scale.z});
            }
            else if (collider->_type == EColliderType::kCapsule)
            {
                if (collider->_param.z < 0 || collider->_param.z > 2 || std::floor(collider->_param.z) != collider->_param.z)
                    return fail("invalid_collider", "_param.z", "Choose integer axis 0/1/2.", "capsule axis must be 0 (X), 1 (Y) or 2 (Z)");
                if (!InRange(collider->_param.y, 0, 20000))
                    return fail("invalid_collider", "_param.y", "Use cylinder segment length in 0..20000 metres.",
                                "local Capsule cylinder height requires 0..20000 metres");
                desc._shape = EPhysics3DShape::kCapsule;
                const auto axis = static_cast<uint8_t>(collider->_param.z);
                desc._capsule_axis = static_cast<EPhysics3DAxis>(axis);
                desc._radius = collider->_param.x * std::max(scale[(axis + 1) % 3], scale[(axis + 2) % 3]);
                // Scale end-to-end height along the axis, retaining round caps. A too-short capsule becomes a sphere.
                // Uniform scaling uses the original segment directly, preserving exact unit-scale configuration.
                const double half_height = (double(collider->_param.y) * 0.5 + collider->_param.x) * scale[axis];
                desc._cylinder_half_height = scale.x == scale.y && scale.y == scale.z ? collider->_param.y * 0.5f * scale.x :
                    static_cast<float>(std::max(0.0, half_height - desc._radius));
            }
            else
                return fail("invalid_collider", "_type", "Choose kBox, kSphere or kCapsule.", "unknown collider type");
            if (const auto *rigid = candidate ? (candidate->_has_rigidbody ? &candidate->_rigidbody : nullptr) : r.GetComponent<CRigidBody>(entity))
            {
                if (!Finite(rigid->_velocity) || !Finite(rigid->_angular_velocity))
                    return fail("invalid_velocity", "CRigidBody._velocity", "Use finite velocities.", "non-finite Rigidbody velocity/angular velocity");
                desc._motion = rigid->_motion;
                desc._mass = rigid->_mass;
                desc._gravity_scale = rigid->_gravity_scale;
                desc._allow_sleeping = rigid->_allow_sleeping;
                desc._continuous = rigid->_continuous;
            }
            std::string property_path;
            const auto result = Physics3DWorld::ValidateDescription(desc, &property_path);
            if (!result)
                diagnostic = {"invalid_body_description", property_path, "Correct the reported authored/scaled field within Physics3D limits."};
            return result;
        }
        bool SameCharacterConfig(const Physics3DCharacterDesc &first, const Physics3DCharacterDesc &second)
        {
            return first._radius == second._radius && first._cylinder_half_height == second._cylinder_half_height && first._center == second._center &&
                   first._step_height == second._step_height && first._max_slope_degrees == second._max_slope_degrees && first._gravity == second._gravity &&
                   first._max_speed == second._max_speed && first._jump_speed == second._jump_speed && first._layer == second._layer &&
                   first._mask == second._mask;
        }
        Physics3DResult DescribeCharacterCandidate(Register &r, Entity entity, Entity root, Physics3DCharacterDesc &description,
                                                   Physics3DConfigurationDiagnostic &diagnostic, const CCharacterController3D *candidate)
        {
            const auto fail = [&](const char *code, const char *path, const char *message, EPhysics3DError error = EPhysics3DError::kInvalidArgument)
            {
                diagnostic = {code, path, "Use one enabled Y-up character with unit scale under an identity Scene root."};
                return Physics3DResult{error, message};
            };
            if (!r.IsAlive(entity) || !r.HasComponent<TransformComponent>(entity) || (!candidate && !r.HasComponent<CCharacterController3D>(entity)))
            {
                return fail("character_not_found", "components", "Character needs a live entity, Transform and CharacterController3D",
                            EPhysics3DError::kInvalidState);
            }
            if (!r.IsEntityEnabled(entity) || !r.IsComponentEnabled<TransformComponent>(entity) ||
                (r.HasComponent<CCharacterController3D>(entity) && !r.IsComponentEnabled<CCharacterController3D>(entity)))
            {
                return fail("disabled", "enabled", "Character configuration is disabled", EPhysics3DError::kInvalidState);
            }
            const auto *terrain = r.GetComponent<TerrainComponent>(entity);
            if (r.IsComponentEnabled<CCollider>(entity) || r.IsComponentEnabled<CRigidBody>(entity) || r.IsComponentEnabled<Collider2DComponent>(entity) ||
                r.IsComponentEnabled<RigidBody2DComponent>(entity) ||
                (terrain && terrain->_enable_collision && r.IsComponentEnabled<TerrainComponent>(entity)))
            {
                return fail("pose_owner_conflict", "components", "Enabled character conflicts with ordinary3D/2D or Terrain physics ownership");
            }
            if (const auto *hierarchy = r.GetComponent<CHierarchy>(entity); hierarchy && hierarchy->_parent != kInvalidEntity)
            {
                const auto *root_transform = r.IsAlive(root) ? r.GetComponent<TransformComponent>(root) : nullptr;
                if (hierarchy->_parent != root || !root_transform || !SamePosition(root_transform->GetLocalPosition(), Vector3f(0)) ||
                    !SameRotation(root_transform->GetLocalRotation(), Quaternion()) || !UnitRotation(root_transform->GetLocalRotation()) ||
                    root_transform->GetLocalScale() != Vector3f(1))
                {
                    return fail("unsupported_parent", "CHierarchy._parent", "Character requires no parent or an identity Scene root");
                }
            }
            const auto *transform = r.GetComponent<TransformComponent>(entity);
            if (transform->GetLocalScale() != Vector3f(1))
            {
                return fail("unsupported_scale", "Transform._scale", "Character requires unit local scale");
            }
            description._pose = {transform->GetLocalPosition(), transform->GetLocalRotation()};
            if (!UnitRotation(description._pose._rotation))
            {
                return fail("invalid_rotation", "Transform._rotation", "Character requires a normalized yaw rotation");
            }
            const auto &component = candidate ? *candidate : *r.GetComponent<CCharacterController3D>(entity);
            description._radius = component._radius;
            description._cylinder_half_height = component._cylinder_half_height;
            description._center = component._center;
            description._step_height = component._step_height;
            description._max_slope_degrees = component._max_slope_degrees;
            description._gravity = component._gravity;
            description._max_speed = component._max_speed;
            description._jump_speed = component._jump_speed;
            if (component._layer > 31)
            {
                return fail("invalid_layer", "_layer", "Character layer requires0..31");
            }
            description._layer = static_cast<uint8_t>(component._layer);
            description._mask = component._mask;
            description._user_data = entity;
            const auto result = Physics3DWorld::ValidateCharacterDescription(description);
            if (!result)
            {
                diagnostic = {"invalid_character", "CCharacterController3D", result._message};
            }
            return result;
        }
        Physics3DResult Describe(Register &r, Entity entity, Entity root, Physics3DBodyDesc &desc)
        {
            Physics3DConfigurationDiagnostic diagnostic;
            return Physics3DAuthoring::Describe(r, entity, root, desc, diagnostic);
        }
    }

    struct Physics3DSystem::Impl
    {
        struct BodyState
        {
            Physics3DBodyHandle _handle;
            Physics3DBodyDesc _config;
            Physics3DPose _last_pose;
            Vector3f _last_velocity = Vector3f(0);
            Vector3f _last_angular = Vector3f(0);
            bool _is_terrain = false;
        };
        struct TerrainState
        {
            TerrainPhysicsStatus _status;
            Ref<const TerrainAsset> _requested_snapshot;
            u64 _applied_content_hash = 0u;
            Vector3f _translation = Vector3f(0);
            String _input_error;
            u64 _attempted_epoch = 0u;
            bool _observed = false;
            bool _active = false;
        };
        enum class ECommand { kForce, kImpulse, kVelocity, kWake, kTeleport };
        struct ForceCommand
        {
            Vector3f _force;
            Vector3f _torque;
            Vector3f _position;
            bool _at_position = false;
            ECommand _kind = ECommand::kForce;
            Physics3DPose _pose;
            bool _clear_velocity = false;
        };
        struct CharacterState
        {
            Physics3DCharacterHandle _handle;
            Physics3DCharacterDesc _config;
            Physics3DPose _last_pose;
        };
        struct CharacterCommand
        {
            Physics3DCharacterIntent _intent;
            std::optional<Physics3DPose> _teleport;
            bool _clear_velocity = true;
        };
        Physics3DWorld _world;
        std::unordered_map<Entity, CharacterState> _characters;
        std::unordered_map<Entity, CharacterCommand> _character_commands;
        Physics3DCollisionConfig _authored_config;
        std::optional<Physics3DCollisionConfig> _applied_authored_config;
        bool _authored_config_pending = true;
        const Register *_observation_registry = nullptr;
        std::unordered_map<Entity, BodyState> _bodies;
        std::unordered_map<Entity, TerrainState> _terrains;
        std::unordered_map<Entity, Vector<ForceCommand>> _commands;
        std::unordered_map<Entity, String> _diagnostics;
        struct CreationFailure
        {
            const Register *_registry = nullptr; // Identity comparison only; never dereferenced.
            Physics3DBodyDesc _description;
            Physics3DResult _result;
            Vector3f _linear_velocity = Vector3f(0);
            Vector3f _angular_velocity = Vector3f(0);
        };
        std::unordered_map<Entity, CreationFailure> _creation_failures;
        struct Subscription
        {
            Entity _entity;
            Physics3DContactHandler _handler;
            bool _all_entities = false;
        };
        std::map<uint64_t, Subscription> _subscriptions;
        uint64_t _next_subscription = 1;
        uint64_t _dispatch_generation = 1;
        bool _dispatching = false;
        bool _updating = false;
        Physics3DResult Enqueue(Entity entity, const ForceCommand &command)
        {
            constexpr size_t kMaxCommands = 4096;
            size_t count = 0;
            for (const auto &[target, commands] : _commands) count += commands.size();
            if (count >= kMaxCommands) return {EPhysics3DError::kCapacity, "Physics3D command queue capacity exceeded"};
            try { _commands[entity].push_back(command); }
            catch (const std::bad_alloc &) { return {EPhysics3DError::kCapacity, "Physics3D command queue allocation failed"}; }
            return {};
        }
        void RecordCreationFailure(Register &r, Entity entity, const Physics3DBodyDesc &description, const Physics3DResult &result)
        {
            CreationFailure failure{&r, description, result};
            if (description._motion == EPhysics3DMotion::kDynamic)
            {
                if (const auto *rigid = r.GetComponent<CRigidBody>(entity))
                {
                    failure._linear_velocity = rigid->_velocity;
                    failure._angular_velocity = rigid->_angular_velocity;
                }
            }
            _creation_failures[entity] = std::move(failure);
        }
        void Report(Entity entity, const Physics3DResult &result, uint64_t &count)
        {
            if (result || result._error == EPhysics3DError::kInvalidState) return;
            auto &previous = _diagnostics[entity];
            if (previous == result._message) return;
            previous = result._message;
            ++count;
            LOG_WARNING("Physics3D entity {}: {}", entity, result._message);
        }
    };

    Physics3DSystem::Physics3DSystem() : _impl(std::make_unique<Impl>()) {}
    Physics3DSystem::~Physics3DSystem() = default;
    void Physics3DSystem::Initialize(Physics3DRuntime &runtime, Entity scene_root, SceneManagement::Scene *scene)
    {
        if (_runtime != &runtime || _scene_root != scene_root || _scene != scene)
        {
            _impl->_creation_failures.clear();
            _impl->_observation_registry = nullptr;
            _impl->_authored_config_pending = true;
            _impl->_applied_authored_config.reset();
            if (scene)
            {
                const auto result = SetAuthoredCollisionConfig(scene->GetPhysics3DCollisionConfig());
                _impl->Report(kInvalidEntity, result, _diagnostic_count);
            }
        }
        _runtime = &runtime;
        _scene_root = scene_root;
        _scene = scene;
    }
    Ref<System> Physics3DSystem::Clone()
    {
        auto copy = MakeRef<Physics3DSystem>();
        copy->_entities = _entities;
        copy->_runtime = _runtime;
        copy->_scene_root = _scene_root;
        copy->_impl->_authored_config = _impl->_authored_config;
        return copy;
    }
    void Physics3DSystem::Synchronize(Register &r, float fixed_delta_time)
    {
        if (!_runtime) return;
        _impl->_observation_registry = &r;
        std::unordered_map<Entity, Physics3DBodyDesc> desired;
        std::unordered_map<Entity, Physics3DCharacterDesc> desired_characters;
        for (Entity entity : _entities)
        {
            if (_scene && _scene->IsEntityPendingDelete(entity))
            {
                continue;
            }
            if (r.IsComponentEnabled<CCharacterController3D>(entity))
            {
                Physics3DCharacterDesc description;
                Physics3DConfigurationDiagnostic diagnostic;
                const auto result = Physics3DAuthoring::DescribeCharacter(r, entity, _scene_root, description, diagnostic);
                if (result)
                {
                    desired_characters.emplace(entity, description);
                }
                else
                {
                    _impl->Report(entity, result, _diagnostic_count);
                }
                continue;
            }
            if (!r.HasComponent<CCollider>(entity))
            {
                continue;
            }
            if (const auto *terrain = r.GetComponent<TerrainComponent>(entity);
                terrain && terrain->_enable_collision && r.IsComponentEnabled<TerrainComponent>(entity))
                continue; // Terrain validation reports explicit Collider/Rigidbody conflicts below.
            Physics3DBodyDesc desc;
            auto result = Describe(r, entity, _scene_root, desc);
            if (result && desc._motion == EPhysics3DMotion::kDynamic)
            {
                const auto *rigid = r.GetComponent<CRigidBody>(entity);
                const auto previous = _impl->_bodies.find(entity);
                const bool own_readback = previous != _impl->_bodies.end() && rigid &&
                    rigid->_velocity == previous->second._last_velocity && rigid->_angular_velocity == previous->second._last_angular;
                if (rigid && !own_readback && !VelocityInput(rigid->_velocity, rigid->_angular_velocity))
                    result = Invalid("invalid external Rigidbody velocity/angular velocity");
            }
            if (result) desired.emplace(entity, desc);
            else
            {
                _impl->Report(entity, result, _diagnostic_count);
                if (auto *rigid = r.GetComponent<CRigidBody>(entity)) rigid->_force = rigid->_torque = Vector3f(0);
            }
        }
        // Apply structural differences only after the complete ECS scan.
        for (auto it = _impl->_bodies.begin(); it != _impl->_bodies.end();)
        {
            const auto desired_it = desired.find(it->first);
            if (it->second._is_terrain && desired_it == desired.end())
            {
                ++it;
                continue;
            }
            if (it->second._is_terrain || desired_it == desired.end() || !SameConfig(it->second._config, desired_it->second))
            {
                _impl->_world.DestroyBody(it->second._handle);
                if (desired_it != desired.end() && it->second._config._motion != desired_it->second._motion)
                {
                    _impl->_commands.erase(it->first);
                    if (auto *rigid = r.GetComponent<CRigidBody>(it->first))
                        rigid->_velocity = rigid->_angular_velocity = rigid->_force = rigid->_torque = Vector3f(0);
                }
                if (desired_it == desired.end())
                {
                    _impl->_commands.erase(it->first);
                    if (auto *rigid = r.GetComponent<CRigidBody>(it->first)) rigid->_force = rigid->_torque = Vector3f(0);
                }
                it = _impl->_bodies.erase(it);
            }
            else ++it;
        }
        for (auto it = _impl->_commands.begin(); it != _impl->_commands.end();)
            if (!desired.contains(it->first)) it = _impl->_commands.erase(it); else ++it;
        for (auto it = _impl->_diagnostics.begin(); it != _impl->_diagnostics.end();)
            if (it->first != kInvalidEntity && !r.IsAlive(it->first)) it = _impl->_diagnostics.erase(it); else ++it;
        for (auto it = _impl->_creation_failures.begin(); it != _impl->_creation_failures.end();)
        {
            const auto current = desired.find(it->first);
            if (current == desired.end() || !SameCreationDescription(it->second._description, current->second))
            {
                it = _impl->_creation_failures.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (auto it = _impl->_characters.begin(); it != _impl->_characters.end();)
        {
            const auto desired_it = desired_characters.find(it->first);
            if (desired_it == desired_characters.end() || !SameCharacterConfig(it->second._config, desired_it->second))
            {
                _impl->_world.DestroyCharacter(it->second._handle);
                _impl->_character_commands.erase(it->first);
                it = _impl->_characters.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (auto it = _impl->_character_commands.begin(); it != _impl->_character_commands.end();)
        {
            if (!desired_characters.contains(it->first))
            {
                it = _impl->_character_commands.erase(it);
            }
            else
            {
                ++it;
            }
        }
        if (!_impl->_world.IsInitialized() && (!desired.empty() || !desired_characters.empty()))
        {
            const auto result = _impl->_world.Initialize(*_runtime);
            if (!result)
            {
                _impl->Report(kInvalidEntity, result, _diagnostic_count);
                for (const auto &[entity, desc]: desired)
                {
                    _impl->RecordCreationFailure(r, entity, desc, result);
                }
                return;
            }
        }
        if (_impl->_world.IsInitialized() && _impl->_authored_config_pending)
        {
            std::optional<Physics3DCollisionConfig> staged;
            try
            {
                staged = _impl->_authored_config;
            }
            catch (const std::bad_alloc &)
            {
                _impl->Report(kInvalidEntity, {EPhysics3DError::kCapacity, "Collision config safe-sync allocation failed"}, _diagnostic_count);
                return;
            }
            const auto result = _impl->_world.SetLayerCollisionMasks(_impl->_authored_config._masks);
            if (!result)
            {
                _impl->Report(kInvalidEntity, result, _diagnostic_count);
                return;
            }
            _impl->_applied_authored_config.swap(staged);
            _impl->_authored_config_pending = false;
        }
        for (const auto &[entity, desc] : desired)
        {
            auto it = _impl->_bodies.find(entity);
            auto *transform = r.GetComponent<TransformComponent>(entity);
            auto *rigid = r.GetComponent<CRigidBody>(entity);
            if (it == _impl->_bodies.end())
            {
                Impl::BodyState state;
                const auto result = _impl->_world.CreateBody(desc, state._handle);
                if (!result)
                {
                    _impl->Report(entity, result, _diagnostic_count);
                    _impl->RecordCreationFailure(r, entity, desc, result);
                    _impl->_commands.erase(entity);
                    if (rigid) rigid->_force = rigid->_torque = Vector3f(0);
                    continue;
                }
                state._config = desc;
                _impl->_world.ReadPose(state._handle, state._last_pose);
                if (rigid && desc._motion == EPhysics3DMotion::kDynamic)
                {
                    const auto velocity_result = _impl->_world.SetVelocity(state._handle, rigid->_velocity, rigid->_angular_velocity);
                    if (!velocity_result)
                    {
                        _impl->Report(entity, velocity_result, _diagnostic_count);
                        _impl->RecordCreationFailure(r, entity, desc, velocity_result);
                        _impl->_world.DestroyBody(state._handle);
                        _impl->_commands.erase(entity);
                        continue;
                    }
                    state._last_velocity = rigid->_velocity;
                    state._last_angular = rigid->_angular_velocity;
                }
                _impl->_bodies.emplace(entity, state);
                _impl->_creation_failures.erase(entity);
                _impl->_diagnostics.erase(entity);
                transform->ResetRenderInterpolation();
                continue;
            }
            auto &state = it->second;
            Physics3DResult result;
            if (desc._motion == EPhysics3DMotion::kKinematic)
            {
                if (fixed_delta_time > 0) result = _impl->_world.MoveKinematic(state._handle, desc._pose, fixed_delta_time);
                else if (!_simulating && !SamePose(desc._pose, state._last_pose))
                {
                    result = _impl->_world.SetPose(state._handle, desc._pose);
                    if (result) _impl->_world.ReadPose(state._handle, state._last_pose);
                }
            }
            else if (!SamePose(desc._pose, state._last_pose))
            {
                result = _impl->_world.SetPose(state._handle, desc._pose);
                if (desc._motion == EPhysics3DMotion::kDynamic) transform->ResetRenderInterpolation();
                if (result) _impl->_world.ReadPose(state._handle, state._last_pose);
            }
            _impl->Report(entity, result, _diagnostic_count);
            bool synchronized = bool(result);
            if (rigid && desc._motion == EPhysics3DMotion::kDynamic &&
                (rigid->_velocity != state._last_velocity || rigid->_angular_velocity != state._last_angular))
            {
                result = _impl->_world.SetVelocity(state._handle, rigid->_velocity, rigid->_angular_velocity);
                _impl->Report(entity, result, _diagnostic_count);
                synchronized &= bool(result);
                if (result)
                {
                    state._last_velocity = rigid->_velocity;
                    state._last_angular = rigid->_angular_velocity;
                }
            }
            if (synchronized) _impl->_diagnostics.erase(entity);
        }
        for (const auto &[entity, description]: desired_characters)
        {
            auto *transform = r.GetComponent<TransformComponent>(entity);
            auto it = _impl->_characters.find(entity);
            if (it == _impl->_characters.end())
            {
                Impl::CharacterState state;
                const auto result = _impl->_world.CreateCharacter(description, state._handle);
                if (!result)
                {
                    _impl->Report(entity, result, _diagnostic_count);
                    _impl->_character_commands.erase(entity);
                    continue;
                }
                state._config = description;
                state._last_pose = description._pose;
                try
                {
                    _impl->_characters.emplace(entity, state);
                }
                catch (const std::bad_alloc &)
                {
                    _impl->_world.DestroyCharacter(state._handle);
                    _impl->_character_commands.erase(entity);
                    _impl->Report(entity, {EPhysics3DError::kCapacity, "Character bridge allocation failed"}, _diagnostic_count);
                    continue;
                }
                _impl->_diagnostics.erase(entity);
                transform->ResetRenderInterpolation();
            }
            else if (!SamePose(description._pose, it->second._last_pose))
            {
                const auto result = _impl->_world.TeleportCharacter(it->second._handle, description._pose);
                _impl->Report(entity, result, _diagnostic_count);
                if (result)
                {
                    it->second._last_pose = description._pose;
                    transform->ResetRenderInterpolation();
                }
            }
        }
        SynchronizeTerrains(r);
    }

    void Physics3DSystem::SynchronizeTerrains(Register &r)
    {
        std::set<Entity> seen;
        u32 index = 0u;
        for (const auto &component : r.View<TerrainComponent>())
        {
            const Entity entity = r.GetEntity<TerrainComponent>(index++);
            seen.insert(entity);
            auto &state = _impl->_terrains[entity];
            auto &status = state._status;
            const bool active = r.IsAlive(entity) && r.IsEntityEnabled(entity) && r.IsComponentEnabled<TerrainComponent>(entity) &&
                                component._enable_collision && (!_scene || !_scene->IsEntityPendingDelete(entity));
            const auto snapshot = component._terrain.Resolve();
            const u64 revision = component._terrain.Handle().GetRevision();
            const bool source_changed = state._requested_snapshot != snapshot;
            const auto change_set = snapshot ? snapshot->GetPublishedChangeSet() : nullptr;
            Vector3f translation = Vector3f(0);
            String input_error;
            if (!snapshot)
                status._cpu_hash = 0u;
            if (active)
            {
                if (!r.IsComponentEnabled<TransformComponent>(entity) || !_scene ||
                    !ResolveTerrainTranslation(*_scene, entity, translation, &input_error))
                {
                    if (input_error.empty())
                        input_error = "Terrain collision requires an enabled Transform and its owning Scene";
                }
                else if ((r.HasComponent<CCollider>(entity) && r.IsComponentEnabled<CCollider>(entity)) ||
                         (r.HasComponent<CRigidBody>(entity) && r.IsComponentEnabled<CRigidBody>(entity)) ||
                         (r.HasComponent<Collider2DComponent>(entity) && r.IsComponentEnabled<Collider2DComponent>(entity)) ||
                         (r.HasComponent<RigidBody2DComponent>(entity) && r.IsComponentEnabled<RigidBody2DComponent>(entity)) ||
                         r.IsComponentEnabled<CCharacterController3D>(entity))
                    input_error = "Terrain collision conflicts with enabled Collider/Rigidbody/2D/Character physics on the same Entity";
                else if (!snapshot)
                    input_error = "Terrain collision asset is missing";
            }
            const bool changed = !state._observed || state._active != active || status._asset_guid != component._terrain.GetGuid() ||
                                 status._asset_revision != revision || state._requested_snapshot != snapshot || state._translation != translation ||
                                 state._input_error != input_error;
            if (changed)
                ++status._instance_epoch;
            status._scene_id = _scene ? _scene->ID() : 0u;
            status._entity = entity;
            status._asset_guid = component._terrain.GetGuid();
            status._asset_revision = revision;
            state._observed = true;
            state._active = active;
            state._translation = translation;
            status._translation = translation;
            status._active = active;
            state._input_error = input_error;
            state._requested_snapshot = snapshot;
            auto body = _impl->_bodies.find(entity);
            const bool exact_collision_chain = snapshot && change_set && body != _impl->_bodies.end() && body->second._is_terrain &&
                status._applied_revision != 0u && change_set->_from_snapshot_revision == status._applied_revision &&
                change_set->_to_snapshot_revision == revision && change_set->_source_content_hash == state._applied_content_hash &&
                change_set->_target_content_hash != 0u && !change_set->_layout_changed &&
                (!change_set->_terrain_metadata_changed || change_set->_dirty_height_blocks.empty());
            Vector<Math::Vector2UInt> dirty_tiles;
            bool incremental_collision = false;
            bool no_geometry_change = false;
            if (exact_collision_chain)
            {
                if (change_set->_dirty_height_blocks.empty())
                    no_geometry_change = true;
                else if (CollectTerrainCollisionTiles(snapshot->GetData(), *change_set, dirty_tiles) && !dirty_tiles.empty())
                    incremental_collision = true;
            }
            if (snapshot && (source_changed || (status._cpu_hash == 0u && status._applied_revision == 0u)))
            {
                if (exact_collision_chain)
                    status._cpu_hash = 0u; // Serialized payload diagnostics are unavailable without a full snapshot scan.
                else
                {
                    Vector<u8> bytes;
                    if (!SerializeTerrainPayload(snapshot->GetData(), bytes, &input_error))
                        status._cpu_hash = 0u;
                    else
                        status._cpu_hash = TerrainPayloadHash(bytes);
                }
            }
            if (!active)
            {
                if (body != _impl->_bodies.end() && body->second._is_terrain)
                {
                    const auto removed = _impl->_world.DestroyBody(body->second._handle);
                    if (!removed)
                    {
                        status._state = ETerrainDerivedState::kStale;
                        status._error = removed._message;
                        _impl->Report(entity, removed, _diagnostic_count);
                        continue;
                    }
                    _impl->_bodies.erase(body);
                }
                status._state = ETerrainDerivedState::kNotRequired;
                status._applied_revision = status._applied_epoch = 0u;
                status._tiles = {};
                status._error.clear();
                _impl->_diagnostics.erase(entity);
                continue;
            }
            if (!input_error.empty())
            {
                status._state = body != _impl->_bodies.end() && body->second._is_terrain ? ETerrainDerivedState::kStale : ETerrainDerivedState::kFailed;
                status._error = input_error;
                _impl->Report(entity, {EPhysics3DError::kInvalidArgument, input_error}, _diagnostic_count);
                continue;
            }
            if (state._attempted_epoch == status._instance_epoch)
                continue;
            state._attempted_epoch = status._instance_epoch;
            status._state = ETerrainDerivedState::kPending;
            if (no_geometry_change && body != _impl->_bodies.end() && body->second._is_terrain)
            {
                state._applied_content_hash = change_set->_target_content_hash;
                status._applied_revision = revision;
                status._applied_epoch = status._instance_epoch;
                status._tiles._reused_tiles = status._tiles._tile_count;
                status._tiles._rebuilt_tiles = 0u;
                status._tiles._source_bytes_copied = 0u;
                status._tiles._compound_rebuilds = 0u;
                status._state = ETerrainDerivedState::kReady;
                status._error.clear();
                _impl->_diagnostics.erase(entity);
                continue;
            }
            Physics3DResult result;
            if (!_impl->_world.IsInitialized())
                result = _impl->_world.Initialize(*_runtime);
            bool inserted = false;
            if (result && body == _impl->_bodies.end())
            {
                auto entry = _impl->_bodies.try_emplace(entity);
                body = entry.first;
                inserted = entry.second;
            }
            Physics3DTerrainBuildStats tiles;
            if (result)
                result = _impl->_world.SynchronizeTerrain(snapshot->GetData(), translation, entity, body->second._handle, tiles,
                                                          std::span<const Math::Vector2UInt>(dirty_tiles.data(), dirty_tiles.size()),
                                                          incremental_collision);
            if (!result)
            {
                if (inserted)
                    _impl->_bodies.erase(body);
                status._state = !inserted && body != _impl->_bodies.end() && body->second._is_terrain ?
                                    ETerrainDerivedState::kStale : ETerrainDerivedState::kFailed;
                status._error = result._message;
                _impl->Report(entity, result, _diagnostic_count);
                continue;
            }
            body->second._is_terrain = true;
            body->second._config = {};
            body->second._config._shape = EPhysics3DShape::kTerrain;
            body->second._config._pose._position = translation;
            body->second._config._user_data = entity;
            body->second._last_pose = body->second._config._pose;
            state._applied_content_hash = change_set && change_set->_to_snapshot_revision == revision ?
                                              change_set->_target_content_hash : TerrainContentHash(snapshot->GetData());
            status._applied_revision = revision;
            status._applied_epoch = status._instance_epoch;
            status._tiles = tiles;
            status._state = ETerrainDerivedState::kReady;
            status._error.clear();
            _impl->_diagnostics.erase(entity);
        }
        for (auto it = _impl->_terrains.begin(); it != _impl->_terrains.end();)
        {
            if (seen.contains(it->first))
            {
                ++it;
                continue;
            }
            const auto body = _impl->_bodies.find(it->first);
            if (body != _impl->_bodies.end() && body->second._is_terrain)
            {
                const auto result = _impl->_world.DestroyBody(body->second._handle);
                if (!result)
                {
                    _impl->Report(it->first, result, _diagnostic_count);
                    ++it;
                    continue;
                }
                _impl->_bodies.erase(body);
            }
            _impl->_diagnostics.erase(it->first);
            it = _impl->_terrains.erase(it);
        }
    }
    void Physics3DSystem::Update(Register &r, float fixed_delta_time)
    {
        if (!_simulating || _impl->_updating) return;
        _impl->_updating = true;
        struct UpdateGuard { bool &_flag; ~UpdateGuard() { _flag = false; } } update_guard{_impl->_updating};
        const bool single_step = std::exchange(_single_step, false);
        const float delta = single_step ? fixed_delta_time : fixed_delta_time * TimeMgr::s_time_scale;
        const bool advance = (!_paused || single_step) && std::isfinite(delta) && delta >= 1.0e-6f && delta <= 1;
        if ((!_paused || single_step) && delta != 0 && (!std::isfinite(delta) || delta < 1.0e-6f || delta > 1))
            _impl->Report(kInvalidEntity, Invalid("scaled 3D dt must be zero (freeze) or 0.000001..1 seconds"), _diagnostic_count);
        Synchronize(r, advance ? delta : 0.0f);
        if (!advance || !_impl->_world.IsInitialized()) { DispatchEvents(r); return; }
        for (auto &[entity, state] : _impl->_bodies)
        {
            auto *rigid = r.GetComponent<CRigidBody>(entity);
            Vector3f force = rigid ? rigid->_force : Vector3f(0), torque = rigid ? rigid->_torque : Vector3f(0);
            if (const auto it = _impl->_commands.find(entity); it != _impl->_commands.end())
            {
                for (const auto &command : it->second)
                {
                    Physics3DResult command_result;
                    if (command._kind == Impl::ECommand::kImpulse)
                        command_result = _impl->_world.AddImpulse(state._handle, command._force);
                    else if (command._kind == Impl::ECommand::kVelocity)
                        command_result = _impl->_world.SetVelocity(state._handle, command._force, command._torque);
                    else if (command._kind == Impl::ECommand::kWake)
                        command_result = _impl->_world.Wake(state._handle);
                    else if (command._kind == Impl::ECommand::kTeleport)
                    {
                        command_result = _impl->_world.SetPose(state._handle, command._pose);
                        if (command_result && command._clear_velocity)
                            command_result = _impl->_world.SetVelocity(state._handle, Vector3f(0), Vector3f(0));
                        if (command_result)
                        {
                            auto *transform = r.GetComponent<TransformComponent>(entity);
                            transform->SetLocalPosition(command._pose._position);
                            transform->SetLocalRotation(command._pose._rotation);
                            transform->ResetRenderInterpolation();
                        }
                    }
                    else { force += command._force; torque += command._torque; }
                    _impl->Report(entity, command_result, _diagnostic_count);
                    if (command._at_position)
                    {
                        Physics3DPose pose;
                        _impl->_world.ReadPose(state._handle, pose);
                        const auto center = pose._position + pose._rotation * state._config._center;
                        torque += CrossProduct(command._position - center, command._force);
                    }
                }
            }
            if (state._config._motion == EPhysics3DMotion::kDynamic && (force != Vector3f(0) || torque != Vector3f(0)))
                _impl->Report(entity, _impl->_world.AddForce(state._handle, force, torque), _diagnostic_count);
            if (rigid) rigid->_force = rigid->_torque = Vector3f(0);
        }
        _impl->_commands.clear();
        const auto result = _impl->_world.Step(delta);
        if (result || result._error == EPhysics3DError::kCapacity || result._error == EPhysics3DError::kSdk) ++_step_count;
        _impl->Report(kInvalidEntity, result, _diagnostic_count);
        if (result) _impl->_diagnostics.erase(kInvalidEntity);
        for (auto &[entity, state] : _impl->_bodies)
        {
            if (!r.IsAlive(entity)) continue;
            _impl->_world.ReadPose(state._handle, state._last_pose);
            if (state._config._motion == EPhysics3DMotion::kDynamic)
            {
                auto *transform = r.GetComponent<TransformComponent>(entity);
                transform->SetLocalPosition(state._last_pose._position);
                transform->SetLocalRotation(state._last_pose._rotation);
                // Component setters may retain an epsilon-equivalent value; compare future edits with what ECS actually accepted.
                state._last_pose = {transform->GetLocalPosition(), transform->GetLocalRotation()};
            }
            if (auto *rigid = r.GetComponent<CRigidBody>(entity))
            {
                _impl->_world.ReadVelocity(state._handle, rigid->_velocity, rigid->_angular_velocity);
                state._last_velocity = rigid->_velocity;
                state._last_angular = rigid->_angular_velocity;
            }
        }
        // Capacity/SDK failures can follow an advanced step: preserve pose readback, then cancel callbacks and require a rebuild.
        if (!result && (result._error == EPhysics3DError::kCapacity || result._error == EPhysics3DError::kSdk))
        {
            _simulation_failed = true;
            Stop(r);
            return;
        }
        if (!result && !_impl->_characters.empty())
        {
            return; // A busy/unadvanced World cannot be followed by a character advance under the same fixed-step label.
        }
        for (auto &[entity, state]: _impl->_characters)
        {
            Physics3DCharacterIntent intent;
            if (const auto command = _impl->_character_commands.find(entity); command != _impl->_character_commands.end())
            {
                intent = command->second._intent;
                if (command->second._teleport)
                {
                    const auto result = _impl->_world.TeleportCharacter(state._handle, *command->second._teleport, command->second._clear_velocity);
                    _impl->Report(entity, result, _diagnostic_count);
                    r.GetComponent<TransformComponent>(entity)->ResetRenderInterpolation();
                }
            }
            const auto result = _impl->_world.UpdateCharacter(state._handle, intent, delta);
            _impl->Report(entity, result, _diagnostic_count);
            Physics3DCharacterSnapshot snapshot;
            if (_impl->_world.ReadCharacterSnapshot(state._handle, snapshot))
            {
                auto *transform = r.GetComponent<TransformComponent>(entity);
                transform->SetLocalPosition(snapshot._description._pose._position);
                transform->SetLocalRotation(snapshot._description._pose._rotation);
                state._last_pose = {transform->GetLocalPosition(), transform->GetLocalRotation()};
            }
            if (!result)
            {
                _simulation_failed = true;
                Stop(r);
                return;
            }
        }
        _impl->_character_commands.clear();
        DispatchEvents(r);
    }
    void Physics3DSystem::DispatchEvents(Register &r)
    {
        if (_impl->_dispatching || !_simulating) return;
        std::vector<Physics3DContactEvent> events;
        const auto result = _impl->_world.DrainEvents(events);
        if (!result)
        {
            _impl->Report(kInvalidEntity, result, _diagnostic_count);
            if (result._error == EPhysics3DError::kCapacity || result._error == EPhysics3DError::kSdk)
            {
                _simulation_failed = true;
                Stop(r);
            }
            return;
        }
        const auto generation = _impl->_dispatch_generation;
        _impl->_dispatching = true;
        struct DispatchGuard { bool &_flag; ~DispatchGuard() { _flag = false; } } guard{_impl->_dispatching};
        const auto valid = [&](Entity entity)
        {
            const auto *terrain = r.GetComponent<TerrainComponent>(entity);
            const bool terrain_body = terrain && terrain->_enable_collision && r.IsComponentEnabled<TerrainComponent>(entity) && HasBody(entity);
            return r.IsAlive(entity) && r.IsEntityEnabled(entity) && r.IsComponentEnabled<TransformComponent>(entity) &&
                (terrain_body || (r.IsComponentEnabled<CCollider>(entity) &&
                (!r.HasComponent<CRigidBody>(entity) || r.IsComponentEnabled<CRigidBody>(entity)))) &&
                (!_scene || !_scene->IsEntityPendingDelete(entity));
        };
        for (const auto &event : events)
        {
            if (!_simulating || generation != _impl->_dispatch_generation) break;
            if (event._type == EPhysics3DContactType::kEnd || (valid(event._entity_a) && valid(event._entity_b)))
            {
                Physics3DEntityContact observed{event._world_epoch, event._type,   event._entity_a,  event._entity_b,
                                                event._point,       event._normal, event._is_trigger};
                if (observed._self > observed._other)
                {
                    std::swap(observed._self, observed._other);
                    observed._normal = -observed._normal;
                }
                Vector<uint64_t> observers;
                try
                {
                    for (const auto &[token, subscription]: _impl->_subscriptions)
                    {
                        if (subscription._all_entities)
                        {
                            observers.push_back(token);
                        }
                    }
                    for (const auto token: observers)
                    {
                        if (!_simulating || generation != _impl->_dispatch_generation)
                        {
                            break;
                        }
                        const auto found = _impl->_subscriptions.find(token);
                        if (found != _impl->_subscriptions.end())
                        {
                            try
                            {
                                auto handler = found->second._handler;
                                handler(observed);
                            }
                            catch (const std::bad_alloc &)
                            {
                                throw;// Existing outer capacity path stops simulation and invalidates observers.
                            }
                            catch (const std::exception &error)
                            {
                                _impl->Report(observed._self, {EPhysics3DError::kSdk, error.what()}, _diagnostic_count);
                            }
                            catch (...)
                            {
                                _impl->Report(observed._self, {EPhysics3DError::kSdk, "contact observer exception"}, _diagnostic_count);
                            }
                        }
                    }
                }
                catch (const std::bad_alloc &)
                {
                    _impl->Report(kInvalidEntity, {EPhysics3DError::kCapacity, "contact observer allocation failed; simulation stopped"}, _diagnostic_count);
                    _simulation_failed = true;
                    Stop(r);
                    return;
                }
            }
            for (int side = 0; side != 2; ++side)
            {
                if (!_simulating || generation != _impl->_dispatch_generation) break;
                const Entity self = side == 0 ? event._entity_a : event._entity_b;
                const Entity other = side == 0 ? event._entity_b : event._entity_a;
                if (!valid(self) || (event._type != EPhysics3DContactType::kEnd && !valid(other))) continue;
                Physics3DEntityContact contact{event._world_epoch, event._type, self, other, event._point,
                                               side == 0 ? event._normal : -event._normal, event._is_trigger};
                Vector<uint64_t> tokens;
                try
                {
                    for (const auto &[token, subscription] : _impl->_subscriptions)
                        if (subscription._entity == self) tokens.push_back(token);
                }
                catch (const std::bad_alloc &)
                {
                    _impl->Report(kInvalidEntity, {EPhysics3DError::kCapacity, "contact dispatch allocation failed; simulation stopped"}, _diagnostic_count);
                    _simulation_failed = true;
                    Stop(r);
                    return;
                }
                for (const auto token : tokens)
                {
                    if (!_simulating || generation != _impl->_dispatch_generation || !valid(self)) break;
                    if (event._type != EPhysics3DContactType::kEnd && !valid(other)) break;
                    const auto it = _impl->_subscriptions.find(token);
                    if (it == _impl->_subscriptions.end()) continue;
                    // Copy before invocation: unsubscribe/self-unsubscribe may erase the stored function.
                    try
                    {
                        auto handler = it->second._handler;
                        handler(contact);
                    }
                    catch (const std::bad_alloc &)
                    {
                        _impl->Report(kInvalidEntity, {EPhysics3DError::kCapacity, "contact handler allocation failed; simulation stopped"}, _diagnostic_count);
                        _simulation_failed = true;
                        Stop(r);
                        return;
                    }
                    catch (const std::exception &error) { _impl->Report(self, {EPhysics3DError::kSdk, error.what()}, _diagnostic_count); }
                    catch (...) { _impl->Report(self, {EPhysics3DError::kSdk, "contact handler exception"}, _diagnostic_count); }
                }
            }
        }
        for (auto it = _impl->_subscriptions.begin(); it != _impl->_subscriptions.end();)
            if (!it->second._all_entities && !r.IsAlive(it->second._entity))
                it = _impl->_subscriptions.erase(it);
            else
                ++it;
    }
    void Physics3DSystem::Clear(Register &r)
    {
        Stop(r);
        _impl->_subscriptions.clear(); // World rebuild invalidates tokens and releases script captures before Lua teardown.
        _impl->_bodies.clear();
        _impl->_terrains.clear();
        _impl->_world.Shutdown();
        _impl->_authored_config_pending = true;
        _impl->_applied_authored_config.reset();
        _impl->_observation_registry = nullptr;
        _simulation_failed = false;
        for (auto &transform : r.View<TransformComponent>()) transform.ResetRenderInterpolation();
    }
    void Physics3DSystem::Stop(Register &r)
    {
        for (const auto &[entity, state]: _impl->_characters)
        {
            _impl->_world.DestroyCharacter(state._handle);
        }
        _impl->_characters.clear();
        _impl->_character_commands.clear();
        _impl->_creation_failures.clear();
        _impl->_commands.clear();
        for (auto it = _impl->_subscriptions.begin(); it != _impl->_subscriptions.end();)
        {
            if (it->second._all_entities)
            {
                it = _impl->_subscriptions.erase(it);
            }
            else
            {
                ++it;
            }
        }
        ++_impl->_dispatch_generation;
        _impl->_world.CancelEvents();
        _single_step = false;
        _simulating = false;
        for (const auto &[entity, state] : _impl->_bodies)
            if (state._config._motion != EPhysics3DMotion::kStatic) _impl->_world.SetVelocity(state._handle, Vector3f(0), Vector3f(0), false);
        for (auto &rigid : r.View<CRigidBody>())
        {
            rigid._velocity = rigid._angular_velocity = rigid._force = rigid._torque = Vector3f(0);
        }
    }
    Physics3DResult Physics3DSystem::SetCharacterIntent(Register &r, Entity entity, const Physics3DCharacterIntent &intent)
    {
        if (!_simulating || _simulation_failed)
        {
            return {EPhysics3DError::kInvalidState, "Character input requires active simulation"};
        }
        Physics3DCharacterDesc description;
        Physics3DConfigurationDiagnostic diagnostic;
        const auto result = Physics3DAuthoring::DescribeCharacter(r, entity, _scene_root, description, diagnostic);
        if (!result)
        {
            return result;
        }
        const auto &velocity = intent._horizontal_velocity;
        if (!Finite(velocity) || velocity.y != 0 ||
            double(velocity.x) * velocity.x + double(velocity.z) * velocity.z > double(description._max_speed) * description._max_speed)
        {
            return Invalid("Character input requires bounded world XZ velocity within max_speed");
        }
        if (!_impl->_character_commands.contains(entity) && _impl->_character_commands.size() >= 128)
        {
            return {EPhysics3DError::kCapacity, "Character input capacity128 exhausted"};
        }
        try
        {
            _impl->_character_commands[entity]._intent = intent;
            return {};
        }
        catch (const std::bad_alloc &)
        {
            return {EPhysics3DError::kCapacity, "Character input allocation failed"};
        }
    }
    Physics3DResult Physics3DSystem::TeleportCharacter(Register &r, Entity entity, const Physics3DPose &pose, bool clear_velocity)
    {
        if (!_simulating || _simulation_failed)
        {
            return {EPhysics3DError::kInvalidState, "Character teleport requires active simulation"};
        }
        Physics3DCharacterDesc description;
        Physics3DConfigurationDiagnostic diagnostic;
        auto result = Physics3DAuthoring::DescribeCharacter(r, entity, _scene_root, description, diagnostic);
        if (!result)
        {
            return result;
        }
        description._pose = pose;
        result = Physics3DWorld::ValidateCharacterDescription(description);
        if (!result || !UnitRotation(pose._rotation))
        {
            return result ? Invalid("Character teleport requires normalized yaw rotation") : result;
        }
        if (!_impl->_character_commands.contains(entity) && _impl->_character_commands.size() >= 128)
        {
            return {EPhysics3DError::kCapacity, "Character input capacity128 exhausted"};
        }
        try
        {
            auto &command = _impl->_character_commands[entity];
            command._teleport = pose;
            command._clear_velocity = clear_velocity;
            if (clear_velocity)
            {
                command._intent = {};// Teleport clears earlier queued movement; a later explicit intent may replace it.
            }
            return {};
        }
        catch (const std::bad_alloc &)
        {
            return {EPhysics3DError::kCapacity, "Character teleport allocation failed"};
        }
    }
    Physics3DResult Physics3DSystem::ReadCharacterSnapshot(Register &r, Entity entity, Physics3DCharacterSnapshot &snapshot) const
    {
        if (_impl->_observation_registry != &r || (_scene && _scene->IsEntityPendingDelete(entity)))
        {
            return {EPhysics3DError::kInvalidState, "Character observation owner is unavailable"};
        }
        Physics3DCharacterDesc description;
        Physics3DConfigurationDiagnostic diagnostic;
        const auto result = Physics3DAuthoring::DescribeCharacter(r, entity, _scene_root, description, diagnostic);
        if (!result)
        {
            return result;
        }
        const auto found = _impl->_characters.find(entity);
        if (found == _impl->_characters.end() || !SameCharacterConfig(description, found->second._config))
        {
            return {EPhysics3DError::kInvalidState, "Character configuration has not been synchronized"};
        }
        Physics3DCharacterSnapshot value;
        const auto observed = _impl->_world.ReadCharacterSnapshot(found->second._handle, value);
        if (!observed)
        {
            return observed;
        }
        const auto live_other = [&](Entity other) { return r.IsAlive(other) && (!_scene || !_scene->IsEntityPendingDelete(other)); };
        if ((value._support_entity != kInvalidEntity && !live_other(value._support_entity)) ||
            std::any_of(value._trigger_entities.begin(), value._trigger_entities.end(), [&](Entity other) { return !live_other(other); }))
        {
            value._contacts_available = false;
        }
        snapshot = std::move(value);
        return {};
    }
    bool Physics3DSystem::HasCharacter(Entity entity) const { return _impl->_characters.contains(entity); }
    uint32_t Physics3DSystem::GetCharacterCount() const { return _impl->_world.GetCharacterCount(); }
    Physics3DResult Physics3DSystem::SetAuthoredCollisionConfig(const Physics3DCollisionConfig &configuration)
    {
        const auto result = Physics3DWorld::ValidateCollisionConfig(configuration);
        if (!result)
        {
            return result;
        }
        if (configuration._names == _impl->_authored_config._names && configuration._masks == _impl->_authored_config._masks)
        {
            return {};
        }
        try
        {
            auto proposed = configuration;// Stage all potentially allocating names before changing desired state.
            using std::swap;
            swap(_impl->_authored_config, proposed);
            // A transaction rollback/Undo before safe sync cancels the staged edit rather than erasing unrelated runtime Lua overrides.
            _impl->_authored_config_pending = !_impl->_applied_authored_config || _impl->_authored_config._names != _impl->_applied_authored_config->_names ||
                                              _impl->_authored_config._masks != _impl->_applied_authored_config->_masks;
            return {};
        }
        catch (const std::bad_alloc &)
        {
            return {EPhysics3DError::kCapacity, "Authored collision configuration allocation failed"};
        }
    }
    const Physics3DCollisionConfig &Physics3DSystem::GetAuthoredCollisionConfig() const { return _impl->_authored_config; }
    Physics3DResult Physics3DSystem::ReadLayerCollisionMasks(std::array<uint32_t, 32> &masks) const { return _impl->_world.ReadLayerCollisionMasks(masks); }
    Physics3DResult Physics3DSystem::Teleport(Register &r, Entity entity, const Physics3DPose &pose, bool clear_velocity)
    {
        if (_impl->_dispatching)
        {
            if (!_simulating || !r.IsAlive(entity) || !HasBody(entity)) return {EPhysics3DError::kInvalidState, "teleport needs an active simulation body"};
            Physics3DBodyDesc desc;
            auto result = Describe(r, entity, _scene_root, desc);
            if (!result) return result;
            if (!Finite(pose._position) || std::abs(pose._position.x) > 1e6f || std::abs(pose._position.y) > 1e6f ||
                std::abs(pose._position.z) > 1e6f || !UnitRotation(pose._rotation)) return Invalid("invalid teleport pose");
            Impl::ForceCommand command{};
            command._kind = Impl::ECommand::kTeleport;
            command._pose = pose;
            command._clear_velocity = clear_velocity;
            return _impl->Enqueue(entity, command);
        }
        if (!HasBody(entity) || !r.IsAlive(entity)) return {EPhysics3DError::kInvalidHandle, "No live body for teleport"};
        Physics3DBodyDesc desc;
        const auto description_result = Describe(r, entity, _scene_root, desc);
        if (!description_result) return description_result;
        auto &state = _impl->_bodies.at(entity);
        auto result = _impl->_world.SetPose(state._handle, pose);
        if (!result) return result;
        _impl->_world.ReadPose(state._handle, state._last_pose);
        auto *transform = r.GetComponent<TransformComponent>(entity);
        transform->SetLocalPosition(state._last_pose._position);
        transform->SetLocalRotation(state._last_pose._rotation);
        transform->ResetRenderInterpolation();
        if (clear_velocity && state._config._motion != EPhysics3DMotion::kStatic)
        {
            _impl->_world.SetVelocity(state._handle, Vector3f(0), Vector3f(0));
            if (auto *rigid = r.GetComponent<CRigidBody>(entity)) rigid->_velocity = rigid->_angular_velocity = Vector3f(0);
            state._last_velocity = state._last_angular = Vector3f(0);
        }
        return {};
    }
    Physics3DResult Physics3DSystem::AddForce(Register &r, Entity entity, const Vector3f &force, const Vector3f &torque)
    {
        if (!_simulating) return {EPhysics3DError::kInvalidState, "force requires active simulation"};
        if (!r.IsAlive(entity) || !r.HasComponent<CCollider>(entity) || !r.HasComponent<CRigidBody>(entity))
            return {EPhysics3DError::kInvalidHandle, "Force target needs live Collider and Rigidbody"};
        if (!Finite(force) || !Finite(torque) || std::abs(force.x) > 1e12f || std::abs(force.y) > 1e12f || std::abs(force.z) > 1e12f ||
            std::abs(torque.x) > 1e12f || std::abs(torque.y) > 1e12f || std::abs(torque.z) > 1e12f) return Invalid("invalid force/torque");
        Physics3DBodyDesc desc;
        auto description_result = Describe(r, entity, _scene_root, desc);
        if (!description_result) return description_result;
        if (desc._motion != EPhysics3DMotion::kDynamic) return Invalid("force requires an enabled Dynamic Rigidbody");
        return _impl->Enqueue(entity, {force, torque, Vector3f(0), false});
    }
    Physics3DResult Physics3DSystem::AddForceAtPosition(Register &r, Entity entity, const Vector3f &force, const Vector3f &position)
    {
        if (!Finite(position)) return Invalid("non-finite force position");
        auto result = AddForce(r, entity, force);
        if (result)
        {
            auto &command = _impl->_commands.at(entity).back();
            command._position = position;
            command._at_position = true;
        }
        return result;
    }
    Physics3DResult Physics3DSystem::AddImpulse(Register &r, Entity entity, const Vector3f &impulse)
    {
        auto result = AddForce(r, entity, impulse);
        if (result) _impl->_commands.at(entity).back()._kind = Impl::ECommand::kImpulse;
        return result;
    }
    Physics3DResult Physics3DSystem::SetVelocity(Register &r, Entity entity, const Vector3f &linear, const Vector3f &angular)
    {
        if (!VelocityInput(linear, angular)) return Invalid("invalid velocity/angular velocity");
        Physics3DBodyDesc desc;
        auto result = Describe(r, entity, _scene_root, desc);
        if (!result) return result;
        if (!_simulating) return {EPhysics3DError::kInvalidState, "velocity requires active simulation"};
        if (desc._motion != EPhysics3DMotion::kDynamic) return Invalid("velocity setter requires Dynamic; use kinematic target");
        Impl::ForceCommand command{};
        command._kind = Impl::ECommand::kVelocity;
        command._force = linear;
        command._torque = angular;
        return _impl->Enqueue(entity, command);
    }
    Physics3DResult Physics3DSystem::GetVelocity(Register &r, Entity entity, Vector3f &linear, Vector3f &angular) const
    {
        Physics3DBodyDesc desc;
        auto result = Describe(r, entity, _scene_root, desc);
        if (!result) return result;
        const auto it = _impl->_bodies.find(entity);
        if (it == _impl->_bodies.end()) return {EPhysics3DError::kInvalidHandle, "no synchronized body for velocity"};
        return _impl->_world.ReadVelocity(it->second._handle, linear, angular);
    }
    Physics3DResult Physics3DSystem::SetKinematicTarget(Register &r, Entity entity, const Physics3DPose &pose)
    {
        Physics3DBodyDesc desc;
        auto result = Describe(r, entity, _scene_root, desc);
        if (!result) return result;
        if (!_simulating) return {EPhysics3DError::kInvalidState, "kinematic target requires active simulation"};
        if (desc._motion != EPhysics3DMotion::kKinematic) return Invalid("target requires Kinematic Rigidbody");
        if (!Finite(pose._position) || std::abs(pose._position.x) > 1e6f || std::abs(pose._position.y) > 1e6f ||
            std::abs(pose._position.z) > 1e6f || !UnitRotation(pose._rotation)) return Invalid("invalid kinematic target pose");
        auto *transform = r.GetComponent<TransformComponent>(entity);
        transform->SetLocalPosition(pose._position);
        transform->SetLocalRotation(pose._rotation);
        return {};
    }
    Physics3DResult Physics3DSystem::Wake(Register &r, Entity entity)
    {
        Physics3DBodyDesc desc;
        auto result = Describe(r, entity, _scene_root, desc);
        if (!result) return result;
        if (!_simulating) return {EPhysics3DError::kInvalidState, "wake requires active simulation"};
        if (desc._motion == EPhysics3DMotion::kStatic) return Invalid("cannot wake Static body");
        Impl::ForceCommand command{};
        command._kind = Impl::ECommand::kWake;
        return _impl->Enqueue(entity, command);
    }
    Physics3DResult Physics3DSystem::Subscribe(Register &r, Entity entity, Physics3DContactHandler handler, uint64_t &token)
    {
        token = 0;
        if (!r.IsAlive(entity)) return {EPhysics3DError::kInvalidHandle, "contact subscription needs a live Entity"};
        if (!handler) return Invalid("empty contact handler");
        if (_impl->_next_subscription == 0) return {EPhysics3DError::kCapacity, "contact subscription tokens exhausted"};
        constexpr size_t kMaxSubscriptions = 4096;
        if (_impl->_subscriptions.size() >= kMaxSubscriptions) return {EPhysics3DError::kCapacity, "contact subscription capacity exceeded"};
        const auto next = _impl->_next_subscription++;
        try { _impl->_subscriptions.emplace(next, Impl::Subscription{entity, std::move(handler)}); }
        catch (const std::bad_alloc &) { return {EPhysics3DError::kCapacity, "contact subscription allocation failed"}; }
        token = next;
        return {};
    }
    Physics3DResult Physics3DSystem::ObserveContacts(Physics3DContactHandler handler, uint64_t &token)
    {
        token = 0;
        if (!handler)
        {
            return Invalid("empty contact observer");
        }
        if (_impl->_next_subscription == 0 || _impl->_subscriptions.size() >= 4096)
        {
            return {EPhysics3DError::kCapacity, "contact subscription capacity exceeded"};
        }
        const auto next = _impl->_next_subscription++;
        try
        {
            _impl->_subscriptions.emplace(next, Impl::Subscription{kInvalidEntity, std::move(handler), true});
        }
        catch (const std::bad_alloc &)
        {
            return {EPhysics3DError::kCapacity, "contact observer allocation failed"};
        }
        token = next;
        return {};
    }
    bool Physics3DSystem::IsContactObserverActive(uint64_t token) const
    {
        const auto found = _impl->_subscriptions.find(token);
        return found != _impl->_subscriptions.end() && found->second._all_entities;
    }
    void Physics3DSystem::Unsubscribe(uint64_t token) { _impl->_subscriptions.erase(token); }
    bool Physics3DSystem::IsDispatching() const { return _impl->_dispatching; }
    Physics3DResult Physics3DSystem::Raycast(Register &r, const Vector3f &origin, const Vector3f &direction, float max_distance,
                                           const Physics3DQueryFilter &filter, Physics3DQueryHit &hit)
    {
        if (!_impl->_dispatching) Synchronize(r);
        if (!_impl->_world.IsInitialized())
        {
            if (!_runtime) return {EPhysics3DError::kInvalidState, "no Physics3D runtime"};
            auto result = _impl->_world.Initialize(*_runtime);
            if (!result) return result;
        }
        return _impl->_world.Raycast(origin, direction, max_distance, filter, hit);
    }
    Physics3DResult Physics3DSystem::OverlapBox(Register &r, const Physics3DPose &pose, const Vector3f &half_extents,
                                              const Physics3DQueryFilter &filter, std::vector<uint64_t> &entities)
    {
        if (!_impl->_dispatching) Synchronize(r);
        if (!_impl->_world.IsInitialized())
        {
            if (!_runtime) return {EPhysics3DError::kInvalidState, "no Physics3D runtime"};
            auto result = _impl->_world.Initialize(*_runtime);
            if (!result) return result;
        }
        return _impl->_world.OverlapBox(pose, half_extents, filter, entities);
    }
    Physics3DResult Physics3DSystem::SphereCast(Register &r, const Vector3f &center, float radius, const Vector3f &direction, float max_distance,
                                              const Physics3DQueryFilter &filter, Physics3DQueryHit &hit)
    {
        if (!_impl->_dispatching) Synchronize(r);
        if (!_impl->_world.IsInitialized())
        {
            if (!_runtime) return {EPhysics3DError::kInvalidState, "no Physics3D runtime"};
            auto result = _impl->_world.Initialize(*_runtime);
            if (!result) return result;
        }
        return _impl->_world.SphereCast(center, radius, direction, max_distance, filter, hit);
    }
    Physics3DResult Physics3DSystem::SetLayerCollision(uint8_t layer_a, uint8_t layer_b, bool enabled)
    {
        if (!_impl->_world.IsInitialized())
        {
            if (!_runtime) return {EPhysics3DError::kInvalidState, "no Physics3D runtime"};
            auto result = _impl->_world.Initialize(*_runtime);
            if (!result) return result;
        }
        return _impl->_world.SetLayerCollision(layer_a, layer_b, enabled);
    }
    bool Physics3DSystem::HasBody(Entity entity) const { return _impl->_bodies.contains(entity); }
    uint32_t Physics3DSystem::GetBodyCount() const { return _impl->_world.GetBodyCount(); }
    String Physics3DSystem::GetDiagnostic(Entity entity) const
    {
        const auto it = _impl->_diagnostics.find(entity);
        return it == _impl->_diagnostics.end() ? String() : it->second;
    }
    bool Physics3DSystem::ReadCreationFailure(Register &r, Entity entity, Physics3DResult &failure) const
    {
        const auto found = _impl->_creation_failures.find(entity);
        if (found == _impl->_creation_failures.end() || found->second._registry != &r || !r.IsAlive(entity) || HasBody(entity) ||
            (_scene != nullptr && _scene->IsEntityPendingDelete(entity)))
        {
            return false;
        }
        Physics3DBodyDesc current;
        if (!Describe(r, entity, _scene_root, current) || !SameCreationDescription(found->second._description, current))
        {
            return false;
        }
        if (current._motion == EPhysics3DMotion::kDynamic)
        {
            const auto *rigid = r.GetComponent<CRigidBody>(entity);
            if (rigid == nullptr || rigid->_velocity != found->second._linear_velocity || rigid->_angular_velocity != found->second._angular_velocity)
            {
                return false;
            }
        }
        failure = found->second._result;
        return true;
    }
    uint64_t Physics3DSystem::GetWorldEpoch() const { return _impl->_world.GetEpoch(); }
    Physics3DResult Physics3DSystem::ReadBodySnapshot(Register &r, Entity entity, Physics3DBodySnapshot &snapshot) const
    {
        if (_impl->_observation_registry != &r || (_scene != nullptr && &_scene->GetRegister() != &r) || !r.IsAlive(entity) ||
            (_scene != nullptr && _scene->IsEntityPendingDelete(entity)) || !r.IsEntityEnabled(entity) || !r.IsComponentEnabled<TransformComponent>(entity) ||
            !r.IsComponentEnabled<CCollider>(entity) || (r.HasComponent<CRigidBody>(entity) && !r.IsComponentEnabled<CRigidBody>(entity)))
        {
            return {EPhysics3DError::kInvalidState, "Body target is missing, pending deletion, disabled or belongs to another Scene"};
        }
        const auto found = _impl->_bodies.find(entity);
        if (found == _impl->_bodies.end())
        {
            return {EPhysics3DError::kInvalidHandle, "Body has not been synchronized"};
        }
        Physics3DBodySnapshot value;
        value._description = found->second._config;
        auto result = _impl->_world.ReadPose(found->second._handle, value._description._pose);
        if (result)
        {
            result = _impl->_world.ReadVelocity(found->second._handle, value._linear_velocity, value._angular_velocity);
        }
        if (result)
        {
            result = _impl->_world.IsSleeping(found->second._handle, value._sleeping);
        }
        if (result)
        {
            value._world_epoch = found->second._handle._world;
            snapshot = value;
        }
        return result;
    }
    Physics3DResult Physics3DSystem::ReadRaycast(const Vector3f &origin, const Vector3f &direction, float max_distance, const Physics3DQueryFilter &filter,
                                                 Physics3DQueryHit &hit) const
    {
        return _impl->_world.Raycast(origin, direction, max_distance, filter, hit);
    }
    Physics3DResult Physics3DSystem::ReadOverlapBox(const Physics3DPose &pose, const Vector3f &half_extents, const Physics3DQueryFilter &filter,
                                                    std::vector<uint64_t> &entities) const
    {
        return _impl->_world.OverlapBox(pose, half_extents, filter, entities);
    }
    Physics3DResult Physics3DSystem::ReadSphereCast(const Vector3f &center, float radius, const Vector3f &direction, float max_distance,
                                                    const Physics3DQueryFilter &filter, Physics3DQueryHit &hit) const
    {
        return _impl->_world.SphereCast(center, radius, direction, max_distance, filter, hit);
    }
    bool Physics3DSystem::ReadTerrainStatus(Entity entity, TerrainPhysicsStatus &status) const
    {
        const auto found = _impl->_terrains.find(entity);
        if (found == _impl->_terrains.end())
            return false;
        status = found->second._status;
        return true;
    }
    Physics3DResult Physics3DSystem::ReadBodyDescription(Entity entity, Physics3DBodyDesc &description) const
    {
        description = {};
        const auto it = _impl->_bodies.find(entity);
        if (it == _impl->_bodies.end())
        {
            const auto diagnostic = GetDiagnostic(entity);
            return {EPhysics3DError::kInvalidState, diagnostic.empty() ? "3D body has not been created" : diagnostic};
        }
        auto applied = it->second._config;
        const auto result = _impl->_world.ReadPose(it->second._handle, applied._pose);
        if (result) description = applied;
        return result;
    }
}

namespace Ailu
{
    Physics3DResult Physics3DAuthoring::Describe(ECS::Register &registry, ECS::Entity entity, ECS::Entity scene_root,
                                               Physics3DBodyDesc &description, Physics3DConfigurationDiagnostic &diagnostic,
                                               const Physics3DAuthoringConfiguration *candidate)
    {
        diagnostic = {};
        Physics3DBodyDesc proposed;
        const auto result = ECS::DescribeCandidate(registry, entity, scene_root, proposed, diagnostic, candidate);
        if (result)
            description = proposed;
        return result;
    }

    Physics3DResult Physics3DAuthoring::DescribeCharacter(ECS::Register &registry, ECS::Entity entity, ECS::Entity scene_root,
                                                          Physics3DCharacterDesc &description, Physics3DConfigurationDiagnostic &diagnostic,
                                                          const ECS::CCharacterController3D *candidate)
    {
        diagnostic = {};
        Physics3DCharacterDesc proposed;
        const auto result = ECS::DescribeCharacterCandidate(registry, entity, scene_root, proposed, diagnostic, candidate);
        if (result)
        {
            description = proposed;
        }
        return result;
    }

    Physics3DResult Physics3DAuthoring::FitCollider(const Vector3f &minimum, const Vector3f &maximum, ECS::EColliderType shape,
                                                  float padding, int axis, ECS::CCollider &collider)
    {
        const auto invalid = [](const char *message) { return Physics3DResult{EPhysics3DError::kInvalidArgument, message}; };
        if (!ECS::Finite(minimum) || !ECS::Finite(maximum) || !std::isfinite(padding) || padding < 0 || axis < -1 || axis > 2)
            return invalid("Fit requires finite local bounds, nonnegative padding and axis -1/0/1/2");
        Vector3f half_extents;
        Vector3f center;
        bool nonempty = false;
        for (int component = 0; component < 3; ++component)
        {
            if (minimum[component] > maximum[component])
                return invalid("Fit bounds are inverted");
            nonempty |= minimum[component] < maximum[component];
            center[component] = static_cast<float>((double(minimum[component]) + maximum[component]) * 0.5);
            half_extents[component] = static_cast<float>((double(maximum[component]) - minimum[component]) * 0.5 + padding);
            // Flat mesh bounds are useful; preserve them conservatively within the native minimum dimension.
            half_extents[component] = std::max(half_extents[component], 0.0001f);
        }
        if (!nonempty)
            return invalid("Fit requires nonempty local geometry bounds");
        ECS::CCollider proposed = collider;
        proposed._type = shape;
        proposed._center = center;
        if (shape == ECS::EColliderType::kBox)
            proposed._param = half_extents;
        else if (shape == ECS::EColliderType::kSphere)
            proposed._param = Vector3f(static_cast<float>(std::sqrt(double(half_extents.x) * half_extents.x +
                double(half_extents.y) * half_extents.y + double(half_extents.z) * half_extents.z)), 0, 0);
        else if (shape == ECS::EColliderType::kCapsule)
        {
            if (axis == -1)
            {
                axis = 0;
                for (int component = 1; component < 3; ++component)
                {
                    if (half_extents[component] > half_extents[axis])
                        axis = component;
                }
            }
            const double first = half_extents[(axis + 1) % 3];
            const double second = half_extents[(axis + 2) % 3];
            proposed._param = Vector3f(static_cast<float>(std::sqrt(first * first + second * second)), 2 * half_extents[axis], float(axis));
        }
        else
            return invalid("Fit shape must be Box, Sphere or Capsule");
        Physics3DBodyDesc local;
        local._center = proposed._center;
        local._friction = proposed._friction;
        local._restitution = proposed._restitution;
        if (proposed._layer > 31)
            return invalid("Collider layer must be 0..31");
        local._layer = static_cast<uint8_t>(proposed._layer);
        local._shape = shape == ECS::EColliderType::kBox ? EPhysics3DShape::kBox :
                       shape == ECS::EColliderType::kSphere ? EPhysics3DShape::kSphere : EPhysics3DShape::kCapsule;
        local._half_extents = proposed._param;
        local._radius = proposed._param.x;
        local._cylinder_half_height = shape == ECS::EColliderType::kCapsule ? proposed._param.y * 0.5f : 0;
        local._capsule_axis = shape == ECS::EColliderType::kCapsule ? static_cast<EPhysics3DAxis>(int(proposed._param.z)) : EPhysics3DAxis::kY;
        const auto result = Physics3DWorld::ValidateDescription(local);
        if (result)
            collider = proposed;
        return result;
    }
}
