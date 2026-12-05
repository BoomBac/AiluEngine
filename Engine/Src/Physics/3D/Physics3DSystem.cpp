#include "Physics/3D/Physics3DSystem.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <map>
#include "Physics/2D/Physics2DComponents.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include <cmath>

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
        Physics3DWorld _world;
        const Register *_observation_registry = nullptr;
        std::unordered_map<Entity, BodyState> _bodies;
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
        return copy;
    }
    void Physics3DSystem::Synchronize(Register &r, float fixed_delta_time)
    {
        if (!_runtime) return;
        _impl->_observation_registry = &r;
        std::unordered_map<Entity, Physics3DBodyDesc> desired;
        for (Entity entity : _entities)
        {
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
            if (desired_it == desired.end() || !SameConfig(it->second._config, desired_it->second))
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
        if (!_impl->_world.IsInitialized() && !desired.empty())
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
            return r.IsAlive(entity) && r.IsEntityEnabled(entity) && r.IsComponentEnabled<TransformComponent>(entity) &&
                r.IsComponentEnabled<CCollider>(entity) && (!r.HasComponent<CRigidBody>(entity) || r.IsComponentEnabled<CRigidBody>(entity)) &&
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
        _impl->_world.Shutdown();
        _impl->_observation_registry = nullptr;
        _simulation_failed = false;
        for (auto &transform : r.View<TransformComponent>()) transform.ResetRenderInterpolation();
    }
    void Physics3DSystem::Stop(Register &r)
    {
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
