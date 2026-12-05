#pragma once

#include "Physics/3D/Physics3DSystem.h"

namespace Ailu
{
    // Explicit Scene facade; calls stay on its owner thread. Forces/impulses are consumed once before the next Step.
    // FixedScripts/PrePhysics commands affect that step; contact/PostPhysics commands affect the following step.
    // Control fails outside simulation. Queries also work in edit mode and return Result separately from hit/no-hit.
    // Queries during contact dispatch observe the completed Step snapshot: pending deletion/config edits synchronize next fixed step.
    class AILU_API Physics3D final
    {
    public:
        static Physics3DResult SetCharacterIntent(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DCharacterIntent &intent);
        static Physics3DResult TeleportCharacter(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DPose &pose, bool clear_velocity = true);
        static Physics3DResult ReadCharacterSnapshot(SceneManagement::Scene &scene, ECS::Entity entity, Physics3DCharacterSnapshot &snapshot);
        static Physics3DResult AddForce(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &force);
        static Physics3DResult AddForceAtPosition(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &force,
                                                 const Math::Vector3f &world_position);
        static Physics3DResult AddTorque(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &torque);
        static Physics3DResult AddImpulse(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &impulse);
        static Physics3DResult SetVelocity(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &linear,
                                           const Math::Vector3f &angular = Math::Vector3f(0));
        static Physics3DResult GetVelocity(SceneManagement::Scene &scene, ECS::Entity entity, Math::Vector3f &linear, Math::Vector3f &angular);
        static Physics3DResult SetKinematicTarget(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DPose &pose);
        static Physics3DResult Teleport(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DPose &pose, bool clear_velocity = false);
        static Physics3DResult Wake(SceneManagement::Scene &scene, ECS::Entity entity);
        static Physics3DResult Raycast(SceneManagement::Scene &scene, const Math::Vector3f &origin, const Math::Vector3f &direction,
                                       float max_distance, const Physics3DQueryFilter &filter, Physics3DQueryHit &hit);
        static Physics3DResult OverlapBox(SceneManagement::Scene &scene, const Physics3DPose &pose, const Math::Vector3f &half_extents,
                                          const Physics3DQueryFilter &filter, std::vector<uint64_t> &entities);
        static Physics3DResult SphereCast(SceneManagement::Scene &scene, const Math::Vector3f &center, float radius, const Math::Vector3f &direction,
                                          float max_distance, const Physics3DQueryFilter &filter, Physics3DQueryHit &hit);
        static Physics3DResult SetLayerCollision(SceneManagement::Scene &scene, uint8_t layer_a, uint8_t layer_b, bool enabled);
        static Physics3DResult Subscribe(SceneManagement::Scene &scene, ECS::Entity entity, Physics3DContactHandler handler, uint64_t &token);
        static void Unsubscribe(SceneManagement::Scene &scene, uint64_t token);
    };
}
