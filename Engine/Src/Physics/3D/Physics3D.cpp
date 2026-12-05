#include "Physics/3D/Physics3D.h"
#include "Scene/Scene.h"

namespace Ailu
{
    namespace
    {
        ECS::Physics3DSystem *SystemOf(SceneManagement::Scene &scene) { return scene.GetRegister().GetSystem<ECS::Physics3DSystem>(); }
        Physics3DResult Missing() { return {EPhysics3DError::kInvalidState, "Scene has no Physics3D system"}; }
    }
    Physics3DResult Physics3D::SetCharacterIntent(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DCharacterIntent &intent)
    {
        auto *system = SystemOf(scene);
        return system ? system->SetCharacterIntent(scene.GetRegister(), entity, intent) : Missing();
    }
    Physics3DResult Physics3D::TeleportCharacter(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DPose &pose, bool clear_velocity)
    {
        auto *system = SystemOf(scene);
        return system ? system->TeleportCharacter(scene.GetRegister(), entity, pose, clear_velocity) : Missing();
    }
    Physics3DResult Physics3D::ReadCharacterSnapshot(SceneManagement::Scene &scene, ECS::Entity entity, Physics3DCharacterSnapshot &snapshot)
    {
        auto *system = SystemOf(scene);
        return system ? system->ReadCharacterSnapshot(scene.GetRegister(), entity, snapshot) : Missing();
    }
    Physics3DResult Physics3D::AddForce(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &force)
    {
        auto *system = SystemOf(scene);
        return system ? system->AddForce(scene.GetRegister(), entity, force) : Missing();
    }
    Physics3DResult Physics3D::AddForceAtPosition(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &force,
                                                const Math::Vector3f &world_position)
    {
        auto *system = SystemOf(scene);
        return system ? system->AddForceAtPosition(scene.GetRegister(), entity, force, world_position) : Missing();
    }
    Physics3DResult Physics3D::AddTorque(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &torque)
    {
        auto *system = SystemOf(scene);
        return system ? system->AddForce(scene.GetRegister(), entity, Math::Vector3f(0), torque) : Missing();
    }
    Physics3DResult Physics3D::AddImpulse(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &impulse)
    {
        auto *system = SystemOf(scene);
        return system ? system->AddImpulse(scene.GetRegister(), entity, impulse) : Missing();
    }
    Physics3DResult Physics3D::SetVelocity(SceneManagement::Scene &scene, ECS::Entity entity, const Math::Vector3f &linear, const Math::Vector3f &angular)
    {
        auto *system = SystemOf(scene);
        return system ? system->SetVelocity(scene.GetRegister(), entity, linear, angular) : Missing();
    }
    Physics3DResult Physics3D::GetVelocity(SceneManagement::Scene &scene, ECS::Entity entity, Math::Vector3f &linear, Math::Vector3f &angular)
    {
        auto *system = SystemOf(scene);
        return system ? system->GetVelocity(scene.GetRegister(), entity, linear, angular) : Missing();
    }
    Physics3DResult Physics3D::SetKinematicTarget(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DPose &pose)
    {
        auto *system = SystemOf(scene);
        return system ? system->SetKinematicTarget(scene.GetRegister(), entity, pose) : Missing();
    }
    Physics3DResult Physics3D::Teleport(SceneManagement::Scene &scene, ECS::Entity entity, const Physics3DPose &pose, bool clear_velocity)
    {
        auto *system = SystemOf(scene);
        if (!system) return Missing();
        if (!system->IsSimulating()) return {EPhysics3DError::kInvalidState, "teleport control requires active simulation"};
        return system->Teleport(scene.GetRegister(), entity, pose, clear_velocity);
    }
    Physics3DResult Physics3D::Wake(SceneManagement::Scene &scene, ECS::Entity entity)
    {
        auto *system = SystemOf(scene);
        return system ? system->Wake(scene.GetRegister(), entity) : Missing();
    }
    Physics3DResult Physics3D::Raycast(SceneManagement::Scene &scene, const Math::Vector3f &origin, const Math::Vector3f &direction, float max_distance,
                                      const Physics3DQueryFilter &filter, Physics3DQueryHit &hit)
    {
        auto *system = SystemOf(scene);
        return system ? system->Raycast(scene.GetRegister(), origin, direction, max_distance, filter, hit) : Missing();
    }
    Physics3DResult Physics3D::OverlapBox(SceneManagement::Scene &scene, const Physics3DPose &pose, const Math::Vector3f &half_extents,
                                         const Physics3DQueryFilter &filter, std::vector<uint64_t> &entities)
    {
        auto *system = SystemOf(scene);
        return system ? system->OverlapBox(scene.GetRegister(), pose, half_extents, filter, entities) : Missing();
    }
    Physics3DResult Physics3D::SphereCast(SceneManagement::Scene &scene, const Math::Vector3f &center, float radius, const Math::Vector3f &direction,
                                         float max_distance, const Physics3DQueryFilter &filter, Physics3DQueryHit &hit)
    {
        auto *system = SystemOf(scene);
        return system ? system->SphereCast(scene.GetRegister(), center, radius, direction, max_distance, filter, hit) : Missing();
    }
    Physics3DResult Physics3D::SetLayerCollision(SceneManagement::Scene &scene, uint8_t layer_a, uint8_t layer_b, bool enabled)
    {
        auto *system = SystemOf(scene);
        return system ? system->SetLayerCollision(layer_a, layer_b, enabled) : Missing();
    }
    Physics3DResult Physics3D::Subscribe(SceneManagement::Scene &scene, ECS::Entity entity, Physics3DContactHandler handler, uint64_t &token)
    {
        auto *system = SystemOf(scene);
        if (!system) { token = 0; return Missing(); }
        return system->Subscribe(scene.GetRegister(), entity, std::move(handler), token);
    }
    void Physics3D::Unsubscribe(SceneManagement::Scene &scene, uint64_t token)
    {
        if (auto *system = SystemOf(scene)) system->Unsubscribe(token);
    }
}
