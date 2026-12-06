#include "Physics/3D/Physics3DSystem.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"
#include "Terrain/TerrainInstanceQuery.h"
#include <algorithm>
#include <map>
#include <set>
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
        Physics3DResult Invalid(const char *message) { return {EPhysics3DError::kInvalidArgument, message}; }
        Physics3DResult Describe(Register &r, Entity entity, Entity root, Physics3DBodyDesc &desc)
        {
            if (!r.IsAlive(entity) || !r.IsEntityEnabled(entity) || !r.IsComponentEnabled<TransformComponent>(entity) ||
                !r.IsComponentEnabled<CCollider>(entity) || (r.HasComponent<CRigidBody>(entity) && !r.IsComponentEnabled<CRigidBody>(entity)))
                return {EPhysics3DError::kInvalidState, "inactive entity or missing/disabled 3D component"};
            if ((r.HasComponent<Collider2DComponent>(entity) && r.IsComponentEnabled<Collider2DComponent>(entity)) ||
                (r.HasComponent<RigidBody2DComponent>(entity) && r.IsComponentEnabled<RigidBody2DComponent>(entity)))
                return Invalid("enabled 2D and 3D physics on the same entity");
            const auto *transform = r.GetComponent<TransformComponent>(entity);
            if (const auto *hierarchy = r.GetComponent<CHierarchy>(entity); hierarchy && hierarchy->_parent != kInvalidEntity)
            {
                if (hierarchy->_parent != root || !r.IsAlive(root)) return Invalid("3D bodies require scene-root children or no parent");
                const auto *root_transform = r.GetComponent<TransformComponent>(root);
                if (!root_transform || !SamePosition(root_transform->GetLocalPosition(), Vector3f(0)) ||
                    !SameRotation(root_transform->GetLocalRotation(), Quaternion()) || !UnitRotation(root_transform->GetLocalRotation()) ||
                    root_transform->GetLocalScale() != Vector3f(1))
                    return Invalid("3D bodies require an identity scene-root transform");
            }
            const auto scale = transform->GetLocalScale();
            if (!Finite(scale) || scale.x <= 0 || scale.y <= 0 || scale.z <= 0)
                return Invalid("3D bodies require finite positive scale on every axis");
            desc._pose = {transform->GetLocalPosition(), transform->GetLocalRotation()};
            const auto &rotation = desc._pose._rotation;
            const double norm = double(rotation.x) * rotation.x + double(rotation.y) * rotation.y +
                                double(rotation.z) * rotation.z + double(rotation.w) * rotation.w;
            if (!Finite(desc._pose._position) || std::abs(desc._pose._position.x) > 1.0e6f ||
                std::abs(desc._pose._position.y) > 1.0e6f || std::abs(desc._pose._position.z) > 1.0e6f || !std::isfinite(norm) || norm == 0)
                return Invalid("invalid finite origin pose/quaternion");
            if (!UnitRotation(rotation)) return Invalid("3D Transform requires a normalized quaternion");
            const auto *collider = r.GetComponent<CCollider>(entity);
            if (!Finite(collider->_param) || !Finite(collider->_center)) return Invalid("non-finite collider dimensions/center");
            if (std::abs(collider->_center.x) > 10000 || std::abs(collider->_center.y) > 10000 || std::abs(collider->_center.z) > 10000)
                return Invalid("local Collider center requires -10000..10000 metres");
            if (!InRange(collider->_param.x, 0.0001f, 10000)) return Invalid("local Collider half extent/radius requires 0.0001..10000 metres");
            if (collider->_layer > 31) return Invalid("Collider layer must be 0..31");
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
                    return Invalid("local Box half extents require 0.0001..10000 metres");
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
                    return Invalid("capsule axis must be 0 (X), 1 (Y) or 2 (Z)");
                if (!InRange(collider->_param.y, 0, 20000)) return Invalid("local Capsule cylinder height requires 0..20000 metres");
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
            else return Invalid("unknown collider type");
            if (const auto *rigid = r.GetComponent<CRigidBody>(entity))
            {
                if (!Finite(rigid->_velocity) || !Finite(rigid->_angular_velocity)) return Invalid("non-finite Rigidbody velocity/angular velocity");
                desc._motion = rigid->_motion;
                desc._mass = rigid->_mass;
                desc._gravity_scale = rigid->_gravity_scale;
                desc._allow_sleeping = rigid->_allow_sleeping;
                desc._continuous = rigid->_continuous;
            }
            return {};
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
        Physics3DWorld _world;
        std::unordered_map<Entity, BodyState> _bodies;
        std::unordered_map<Entity, TerrainState> _terrains;
        std::unordered_map<Entity, Vector<ForceCommand>> _commands;
        std::unordered_map<Entity, String> _diagnostics;
        struct Subscription { Entity _entity; Physics3DContactHandler _handler; };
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
        std::unordered_map<Entity, Physics3DBodyDesc> desired;
        for (Entity entity : _entities)
        {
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
        if (!_impl->_world.IsInitialized() && !desired.empty())
        {
            const auto result = _impl->_world.Initialize(*_runtime);
            if (!result) { _impl->Report(kInvalidEntity, result, _diagnostic_count); return; }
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
                        _impl->_world.DestroyBody(state._handle);
                        _impl->_commands.erase(entity);
                        continue;
                    }
                    state._last_velocity = rigid->_velocity;
                    state._last_angular = rigid->_angular_velocity;
                }
                _impl->_bodies.emplace(entity, state);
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
            Vector3f translation = Vector3f(0);
            String input_error;
            if (snapshot && (source_changed || status._cpu_hash == 0u))
            {
                Vector<u8> bytes;
                if (!SerializeTerrainPayload(snapshot->GetData(), bytes, &input_error))
                    status._cpu_hash = 0u;
                else
                    status._cpu_hash = TerrainPayloadHash(bytes);
            }
            else if (!snapshot)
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
                         (r.HasComponent<RigidBody2DComponent>(entity) && r.IsComponentEnabled<RigidBody2DComponent>(entity)))
                    input_error = "Terrain collision conflicts with enabled Collider/Rigidbody/2D physics on the same Entity";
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
                result = _impl->_world.SynchronizeTerrain(snapshot->GetData(), translation, entity, body->second._handle, tiles);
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
            if (!r.IsAlive(it->second._entity)) it = _impl->_subscriptions.erase(it); else ++it;
    }
    void Physics3DSystem::Clear(Register &r)
    {
        Stop(r);
        _impl->_subscriptions.clear(); // World rebuild invalidates tokens and releases script captures before Lua teardown.
        _impl->_bodies.clear();
        _impl->_terrains.clear();
        _impl->_world.Shutdown();
        _simulation_failed = false;
        for (auto &transform : r.View<TransformComponent>()) transform.ResetRenderInterpolation();
    }
    void Physics3DSystem::Stop(Register &r)
    {
        _impl->_commands.clear();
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
