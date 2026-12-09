#pragma once

#include "Physics/3D/Physics3DWorld.h"
#include "Scene/Entity.h"
#include "Terrain/TerrainRuntime.h"
#include "Framework/Math/Guid.h"
#include <unordered_map>
#include <functional>

namespace Ailu
{
    struct TerrainPhysicsStatus
    {
        u64 _scene_id = 0u;
        ECS::Entity _entity = ECS::kInvalidEntity;
        Guid _asset_guid = Guid::EmptyGuid();
        u64 _asset_revision = 0u;
        u64 _applied_revision = 0u;
        u64 _instance_epoch = 0u;
        Math::Vector3f _translation = Math::Vector3f(0);
        bool _active = false;
        u64 _applied_epoch = 0u;
        u64 _cpu_hash = 0u;
        ETerrainDerivedState _state = ETerrainDerivedState::kNotRequired;
        String _error;
        Physics3DTerrainBuildStats _tiles;
    };
    namespace SceneManagement { class Scene; }
    // Normal points from self to other. Per-entity subscriptions are directed; ObserveContacts uses a canonical full-Entity pair.
    struct Physics3DEntityContact
    {
        uint64_t _world_epoch = 0;
        EPhysics3DContactType _type = EPhysics3DContactType::kBegin;
        ECS::Entity _self = ECS::kInvalidEntity;
        ECS::Entity _other = ECS::kInvalidEntity;
        Math::Vector3f _point = Math::Vector3f(0);
        Math::Vector3f _normal = Math::Vector3f(0);
        bool _is_trigger = false;
    };
    using Physics3DContactHandler = std::function<void(const Physics3DEntityContact &)>;
}

namespace Ailu::ECS
{
    // Scene-owned, calling-thread ECS bridge. Clone carries configuration/candidates only.
    class AILU_API Physics3DSystem final : public System
    {
        DECLARE_SYSTEM(Physics3DSystem)
    public:
        Physics3DSystem();
        ~Physics3DSystem();
        void Initialize(Physics3DRuntime &runtime, Entity scene_root, SceneManagement::Scene *scene = nullptr);
        void Synchronize(Register &r, float fixed_delta_time = 0.0f);
        void Update(Register &r, float fixed_delta_time) override;
        void Clear(Register &r);
        void Stop(Register &r); // Retired scenes keep their world until the render borrowing boundary is joined.
        void SetSimulating(bool simulating) { if (!simulating || !_simulation_failed) _simulating = simulating; }
        bool IsSimulating() const { return _simulating; }
        bool HasSimulationFailed() const { return _simulation_failed; }
        void SetPaused(bool paused) { _paused = paused; }
        void RequestSingleStep() { if (_paused) _single_step = true; }
        // Queued once-per-fixed-step input. No implicit character creation/synchronization; full entity/config validation on enqueue and consume.
        Physics3DResult SetCharacterIntent(Register &r, Entity entity, const Physics3DCharacterIntent &intent);
        Physics3DResult TeleportCharacter(Register &r, Entity entity, const Physics3DPose &pose, bool clear_velocity = true);
        Physics3DResult ReadCharacterSnapshot(Register &r, Entity entity, Physics3DCharacterSnapshot &snapshot) const;
        bool HasCharacter(Entity entity) const;
        uint32_t GetCharacterCount() const;
        Physics3DResult SetAuthoredCollisionConfig(const Physics3DCollisionConfig &configuration);// Queues only actual authored changes.
        const Physics3DCollisionConfig &GetAuthoredCollisionConfig() const;
        Physics3DResult ReadLayerCollisionMasks(std::array<uint32_t, 32> &masks) const;
        Physics3DResult Teleport(Register &r, Entity entity, const Physics3DPose &pose, bool clear_velocity = false);
        Physics3DResult AddForce(Register &r, Entity entity, const Math::Vector3f &force, const Math::Vector3f &torque = Math::Vector3f(0));
        Physics3DResult AddForceAtPosition(Register &r, Entity entity, const Math::Vector3f &force, const Math::Vector3f &position);
        Physics3DResult AddImpulse(Register &r, Entity entity, const Math::Vector3f &impulse);
        Physics3DResult SetVelocity(Register &r, Entity entity, const Math::Vector3f &linear, const Math::Vector3f &angular);
        Physics3DResult GetVelocity(Register &r, Entity entity, Math::Vector3f &linear, Math::Vector3f &angular) const;
        Physics3DResult SetKinematicTarget(Register &r, Entity entity, const Physics3DPose &pose);
        Physics3DResult Wake(Register &r, Entity entity);
        Physics3DResult Subscribe(Register &r, Entity entity, Physics3DContactHandler handler, uint64_t &token);
        // Opt-in whole-world observation, once per native event in canonical Entity order, including newly synchronized bodies.
        // End may retain a dead full Entity identity. Owner-thread only; Stop/Clear invalidate these observer tokens.
        Physics3DResult ObserveContacts(Physics3DContactHandler handler, uint64_t &token);
        bool IsContactObserverActive(uint64_t token) const;// Read-only token proof; per-entity tokens return false.
        void Unsubscribe(uint64_t token);
        Physics3DResult Raycast(Register &r, const Math::Vector3f &origin, const Math::Vector3f &direction, float max_distance,
                                const Physics3DQueryFilter &filter, Physics3DQueryHit &hit);
        Physics3DResult OverlapBox(Register &r, const Physics3DPose &pose, const Math::Vector3f &half_extents,
                                   const Physics3DQueryFilter &filter, std::vector<uint64_t> &entities);
        Physics3DResult SphereCast(Register &r, const Math::Vector3f &center, float radius, const Math::Vector3f &direction, float max_distance,
                                   const Physics3DQueryFilter &filter, Physics3DQueryHit &hit);
        Physics3DResult SetLayerCollision(uint8_t layer_a, uint8_t layer_b, bool enabled);
        bool IsDispatching() const;
        bool HasBody(Entity entity) const;
        uint32_t GetBodyCount() const;
        uint64_t GetStepCount() const { return _step_count; }
        uint64_t GetDiagnosticCount() const { return _diagnostic_count; }
        String GetDiagnostic(Entity entity) const;
        // Owner-thread observation of a failed creation attempt for this live Entity/current configuration; never synchronizes.
        // A miss leaves failure unchanged. Clone, Stop and Clear do not carry creation failures.
        bool ReadCreationFailure(Register &r, Entity entity, Physics3DResult &failure) const;
        bool ReadTerrainStatus(Entity entity, TerrainPhysicsStatus &status) const;
        // Read-only applied configuration and current collision pose; never synchronizes or rebuilds on the render thread.
        Physics3DResult ReadBodyDescription(Entity entity, Physics3DBodyDesc &description) const;
        // Runtime observation only: no World creation, configuration consumption or command draining.
        Physics3DResult ReadBodySnapshot(Register &r, Entity entity, Physics3DBodySnapshot &snapshot) const;
        uint64_t GetWorldEpoch() const;
        Physics3DResult ReadRaycast(const Math::Vector3f &origin, const Math::Vector3f &direction, float max_distance, const Physics3DQueryFilter &filter,
                                    Physics3DQueryHit &hit) const;
        Physics3DResult ReadOverlapBox(const Physics3DPose &pose, const Math::Vector3f &half_extents, const Physics3DQueryFilter &filter,
                                       std::vector<uint64_t> &entities) const;
        Physics3DResult ReadSphereCast(const Math::Vector3f &center, float radius, const Math::Vector3f &direction, float max_distance,
                                       const Physics3DQueryFilter &filter, Physics3DQueryHit &hit) const;
        ESystemPhase GetPhase() const override { return ESystemPhase::kPhysics; }
        Ref<System> Clone() override;
    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
        void DispatchEvents(Register &r);
        void SynchronizeTerrains(Register &r);
        Physics3DRuntime *_runtime = nullptr;
        SceneManagement::Scene *_scene = nullptr;
        Entity _scene_root = kInvalidEntity;
        bool _simulating = false;
        bool _simulation_failed = false;
        bool _paused = false;
        bool _single_step = false;
        uint64_t _step_count = 0;
        uint64_t _diagnostic_count = 0;
    };
}
