#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Framework/Script/ScriptPhysics3D.h"
#include "Framework/Script/ScriptEntity.h"
#include "Framework/Script/ScriptSystem.h"
#include "ScriptSystemImpl.h"
#include "Physics/3D/Physics3D.h"
#include "Scene/Scene.h"
#include <stdexcept>

namespace Ailu
{
    bool ScriptPhysics3DBody::IsValid() const
    {
        const auto reference = _scene.lock();
        const auto *scene = reference ? reference->_scene : nullptr;
        return scene && scene->IsValidEntity(_entity) && scene->GetRegister().HasComponent<ECS::CCollider>(_entity);
    }
    ScriptPhysics3DBody ScriptPhysics3DBody::FromEntity(const ScriptEntity &entity)
    {
        ScriptPhysics3DBody body;
        if (entity._scene && entity._scene->IsValidEntity(entity._entity))
        {
            body._scene = entity._scene->LifetimeReference();
            body._entity = entity._entity;
        }
        return body;
    }

    bool ScriptPhysics3DCharacter::IsValid() const
    {
        const auto reference = _scene.lock();
        const auto *scene = reference ? reference->_scene : nullptr;
        return scene && scene->IsValidEntity(_entity) && !scene->IsEntityPendingDelete(_entity) &&
               scene->GetRegister().HasComponent<ECS::CCharacterController3D>(_entity);
    }
    ScriptPhysics3DCharacter ScriptPhysics3DCharacter::FromEntity(const ScriptEntity &entity)
    {
        ScriptPhysics3DCharacter character;
        if (entity._scene && entity._scene->IsValidEntity(entity._entity))
        {
            character._scene = entity._scene->LifetimeReference();
            character._entity = entity._entity;
        }
        return character;
    }

#if AILU_ENABLE_LUA_SCRIPTING
    namespace
    {
        SceneManagement::Scene *Resolve(const ScriptPhysics3DBody &body)
        {
            const auto reference = body._scene.lock();
            if (!reference || !reference->_scene || !body.IsValid()) throw std::invalid_argument("Physics3D reference has expired or has no Collider");
            return reference->_scene; // Owner-thread call; Scene changes requested by callbacks are deferred beyond dispatch.
        }
        SceneManagement::Scene *Resolve(const ScriptPhysics3DCharacter &character)
        {
            const auto reference = character._scene.lock();
            if (!reference || !reference->_scene || !character.IsValid())
            {
                throw std::invalid_argument("Physics3D character reference expired or has no CharacterController3D");
            }
            return reference->_scene;
        }
        void Require(const Physics3DResult &result)
        {
            if (!result) throw std::invalid_argument(result._message);
        }
        ScriptPhysics3DHit MakeHit(SceneManagement::Scene *scene, const Physics3DQueryHit &hit)
        {
            return {{scene->LifetimeReference(), hit._entity}, hit._hit, hit._distance, hit._point, hit._normal, hit._initial_overlap};
        }
        void RegisterScriptPhysics3D(sol::state &lua)
        {
            lua.new_usertype<ScriptPhysics3DBody>("Physics3DBody", sol::no_constructor,
                "is_valid", &ScriptPhysics3DBody::IsValid);
            lua.new_usertype<ScriptPhysics3DHit>("Physics3DHit", sol::no_constructor,
                "body", sol::readonly(&ScriptPhysics3DHit::_body), "hit", sol::readonly(&ScriptPhysics3DHit::_hit),
                "distance", sol::readonly(&ScriptPhysics3DHit::_distance), "point", sol::readonly(&ScriptPhysics3DHit::_point),
                "normal", sol::readonly(&ScriptPhysics3DHit::_normal), "initial_overlap", sol::readonly(&ScriptPhysics3DHit::_initial_overlap));
            lua.new_usertype<ScriptPhysics3DCharacter>("Physics3DCharacter", sol::no_constructor, "is_valid", &ScriptPhysics3DCharacter::IsValid);
            auto api = lua.create_named_table("physics3d");
            api.set_function("character", &ScriptPhysics3DCharacter::FromEntity);
            api.set_function("move_character",
                             [](const ScriptPhysics3DCharacter &character, const Vector3f &horizontal_velocity, bool jump)
                             {
                                 auto *scene = Resolve(character);
                                 Require(Physics3D::SetCharacterIntent(*scene, character._entity, {horizontal_velocity, jump}));
                             });
            api.set_function("teleport_character",
                             [](const ScriptPhysics3DCharacter &character, const Vector3f &position, const Quaternion &rotation, bool clear_velocity)
                             { Require(Physics3D::TeleportCharacter(*Resolve(character), character._entity, {position, rotation}, clear_velocity)); });
            api.set_function("character_state",
                             [](const ScriptPhysics3DCharacter &character, sol::this_state state)
                             {
                                 auto *scene = Resolve(character);
                                 Physics3DCharacterSnapshot snapshot;
                                 Require(Physics3D::ReadCharacterSnapshot(*scene, character._entity, snapshot));
                                 sol::state_view view(state);
                                 auto value = view.create_table();
                                 value["position"] = snapshot._description._pose._position;
                                 value["rotation"] = snapshot._description._pose._rotation;
                                 value["velocity"] = snapshot._velocity;
                                 value["contacts_available"] = snapshot._contacts_available;
                                 value["contacts_truncated"] = snapshot._contacts_truncated;
                                 if (snapshot._contacts_available && !snapshot._contacts_truncated)
                                 {
                                     value["grounded"] = snapshot.IsGrounded();
                                     value["blocked"] = snapshot._blocked;
                                     if (snapshot._ground_state != EPhysics3DGroundState::kInAir)
                                     {
                                         value["ground_normal"] = snapshot._ground_normal;
                                     }
                                     if (snapshot._support_entity != ECS::kInvalidEntity)
                                     {
                                         value["support"] = ScriptPhysics3DBody{scene->LifetimeReference(), snapshot._support_entity};
                                     }
                                     auto triggers = view.create_table();
                                     for (const auto entity: snapshot._trigger_entities)
                                     {
                                         triggers.add(ScriptPhysics3DBody{scene->LifetimeReference(), entity});
                                     }
                                     value["triggers"] = triggers;
                                 }
                                 return value;
                             });
            api.set_function("body", &ScriptPhysics3DBody::FromEntity);
            api.set_function("add_force", [](const ScriptPhysics3DBody &body, const Vector3f &force)
            { Require(Physics3D::AddForce(*Resolve(body), body._entity, force)); });
            api.set_function("add_force_at_position", [](const ScriptPhysics3DBody &body, const Vector3f &force, const Vector3f &point)
            { Require(Physics3D::AddForceAtPosition(*Resolve(body), body._entity, force, point)); });
            api.set_function("add_impulse", [](const ScriptPhysics3DBody &body, const Vector3f &impulse)
            { Require(Physics3D::AddImpulse(*Resolve(body), body._entity, impulse)); });
            api.set_function("add_torque", [](const ScriptPhysics3DBody &body, const Vector3f &torque)
            { Require(Physics3D::AddTorque(*Resolve(body), body._entity, torque)); });
            api.set_function("set_velocity", [](const ScriptPhysics3DBody &body, const Vector3f &linear, const Vector3f &angular)
            { Require(Physics3D::SetVelocity(*Resolve(body), body._entity, linear, angular)); });
            api.set_function("get_velocity", [](const ScriptPhysics3DBody &body)
            {
                Vector3f linear(0), angular(0);
                Require(Physics3D::GetVelocity(*Resolve(body), body._entity, linear, angular));
                return std::make_tuple(linear, angular);
            });
            api.set_function("teleport", [](const ScriptPhysics3DBody &body, const Vector3f &position, const Quaternion &rotation, bool clear_velocity)
            { Require(Physics3D::Teleport(*Resolve(body), body._entity, {position, rotation}, clear_velocity)); });
            api.set_function("set_kinematic_target", [](const ScriptPhysics3DBody &body, const Vector3f &position, const Quaternion &rotation)
            { Require(Physics3D::SetKinematicTarget(*Resolve(body), body._entity, {position, rotation})); });
            api.set_function("wake", [](const ScriptPhysics3DBody &body) { Require(Physics3D::Wake(*Resolve(body), body._entity)); });
            api.set_function("set_layer_collision", [](const ScriptPhysics3DBody &body, uint32_t first, uint32_t second, bool enabled)
            {
                if (first > 31 || second > 31) throw std::invalid_argument("Physics3D layer indices require 0..31");
                Require(Physics3D::SetLayerCollision(*Resolve(body), static_cast<uint8_t>(first), static_cast<uint8_t>(second), enabled));
            });
            api.set_function("raycast", [](const ScriptPhysics3DBody &context, const Vector3f &origin, const Vector3f &direction,
                float distance, uint32_t mask, bool triggers, bool exclude_self)
            {
                auto scene = Resolve(context);
                Physics3DQueryHit hit;
                Physics3DQueryFilter filter{mask, triggers, exclude_self ? context._entity : ECS::kInvalidEntity};
                Require(Physics3D::Raycast(*scene, origin, direction, distance, filter, hit));
                return MakeHit(scene, hit);
            });
            api.set_function("sphere_cast", [](const ScriptPhysics3DBody &context, const Vector3f &origin, float radius, const Vector3f &direction,
                float distance, uint32_t mask, bool triggers, bool exclude_self)
            {
                auto scene = Resolve(context);
                Physics3DQueryHit hit;
                Physics3DQueryFilter filter{mask, triggers, exclude_self ? context._entity : ECS::kInvalidEntity};
                Require(Physics3D::SphereCast(*scene, origin, radius, direction, distance, filter, hit));
                return MakeHit(scene, hit);
            });
            api.set_function("overlap_box", [](const ScriptPhysics3DBody &context, const Vector3f &center, const Quaternion &rotation,
                const Vector3f &half_extents, uint32_t mask, bool triggers, bool exclude_self)
            {
                auto scene = Resolve(context);
                std::vector<uint64_t> entities;
                Physics3DQueryFilter filter{mask, triggers, exclude_self ? context._entity : ECS::kInvalidEntity};
                Require(Physics3D::OverlapBox(*scene, {center, rotation}, half_extents, filter, entities));
                std::vector<ScriptPhysics3DBody> bodies;
                for (const auto entity : entities) bodies.push_back({scene->LifetimeReference(), entity});
                return sol::as_table(bodies);
            });
            api.set_function("on_contact", [](const ScriptPhysics3DBody &body, sol::protected_function callback)
            { return ScriptSystem::Get().BindPhysics3DContact(*Resolve(body), body._entity, std::move(callback)); });
            api.set_function("unsubscribe", [](ScriptSubscriptionHandle token) { return ScriptSystem::Get().Unsubscribe(token); });
        }
        ScriptLuaBindingRegister s_physics3d_bindings(RegisterScriptPhysics3D);
    }

    ScriptSubscriptionHandle ScriptSystem::BindPhysics3DContact(SceneManagement::Scene &scene, ECS::Entity entity, sol::protected_function callback)
    {
        if (!_is_initialized || !_impl->_currently_invoking_instance || !callback.valid())
        {
            return 0;
        }
        const auto owner = FindInstanceKey(_impl->_currently_invoking_instance);
        const auto weak_scene = scene.LifetimeReference();
        if (!owner || weak_scene.expired() || owner->_scene != &scene) return 0;
        uint64_t token = 0;
        const auto result = Physics3D::Subscribe(scene, entity, [this, owner = *owner, weak_scene, callback = std::move(callback)]
            (const Physics3DEntityContact &contact) mutable
        {
            const auto reference = weak_scene.lock();
            auto *live_scene = reference ? reference->_scene : nullptr;
            if (!_is_initialized || !live_scene || !live_scene->IsValidEntity(owner._entity)) return;
            auto *component = live_scene->GetRegister().GetComponent<ECS::ScriptComponent>(owner._entity);
            auto instance = _impl->_instances.find(owner);
            if (!component || instance == _impl->_instances.end() || component->_script_asset != instance->second._script_asset ||
                !live_scene->GetRegister().IsComponentEnabled<ECS::ScriptComponent>(owner._entity) ||
                !live_scene->IsEntityEnabled(owner._entity) || instance->second._faulted || !instance->second._is_enabled)
            {
                return;
            }
            const ScriptPhysics3DBody other{weak_scene, contact._other};
            const char *type = contact._type == EPhysics3DContactType::kBegin ? "begin" : contact._type == EPhysics3DContactType::kStay ? "stay" : "end";
            InvokeLuaCallback(instance->second, callback, type, other, contact._normal, contact._point, contact._is_trigger);
        }, token);
        if (!result) return 0;
        return RegisterSubscription(*owner, [weak_scene, token]
        {
            if (const auto reference = weak_scene.lock(); reference && reference->_scene) Physics3D::Unsubscribe(*reference->_scene, token);
        });
    }
#endif
}
