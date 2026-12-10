#pragma once

#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Physics/3D/Physics3DRuntime.h"
#include <memory>
#include <span>

namespace Ailu
{
    struct TerrainData;
    struct Physics3DTerrainBuildStats
    {
        u32 _tile_count = 0u;
        u32 _rebuilt_tiles = 0u;
        u32 _reused_tiles = 0u;
        u64 _source_bytes_copied = 0u;
        u32 _compound_rebuilds = 0u;
        f32 _max_height_error = 0.0f;
    };

    // The caller owns world lifetime. Operations on one world are serialized by the runtime;
    // overlapping operations (including Step on another world) return kBusy. Shutdown/count queries wait.
    // Initialize/Shutdown and object destruction require caller-owned lifetime synchronization.
    class AILU_API Physics3DWorld final
    {
    public:
        Physics3DWorld();
        ~Physics3DWorld();
        Physics3DWorld(const Physics3DWorld &) = delete;
        Physics3DWorld &operator=(const Physics3DWorld &) = delete;

        Physics3DResult Initialize(Physics3DRuntime &runtime, const Physics3DWorldDesc &desc = {});
        void Shutdown();
        // Numeric validation only; no SDK registration, allocation, World mutation or body creation.
        static Physics3DResult ValidateDescription(const Physics3DBodyDesc &desc, std::string *property_path = nullptr);
        Physics3DResult CreateBody(const Physics3DBodyDesc &desc, Physics3DBodyHandle &handle);
        // Builds an immutable tile compound, then atomically installs it at this serialized world boundary.
        // A valid input handle is updated in place; failure preserves its prior shape/pose and the output statistics.
        Physics3DResult SynchronizeTerrain(const TerrainData &data, const Math::Vector3f &translation, u64 owner,
                                          Physics3DBodyHandle &handle, Physics3DTerrainBuildStats &stats,
                                          std::span<const Math::Vector2UInt> dirty_tiles = {}, bool incremental = false);
        Physics3DResult DestroyBody(Physics3DBodyHandle handle);
        Physics3DResult Step(float fixed_delta_time); // kCapacity/kSdk may follow an advanced step; never automatically retry the same dt.
        Physics3DResult ReadPose(Physics3DBodyHandle handle, Physics3DPose &pose) const;
        // activate=true also wakes moving bodies overlapping a Static body's old/new contact bounds.
        Physics3DResult SetPose(Physics3DBodyHandle handle, const Physics3DPose &pose, bool activate = true);
        // Kinematic origin target reached through velocity during the next fixed step, rather than teleporting.
        Physics3DResult MoveKinematic(Physics3DBodyHandle handle, const Physics3DPose &target_pose, float fixed_delta_time);
        // Dynamic-only world-space force (N) at the center of mass and torque (N*m), consumed by the next Step.
        // Input and accumulated component magnitudes must be <= 1e12; applying force wakes the body.
        Physics3DResult AddForce(Physics3DBodyHandle handle, const Math::Vector3f &force, const Math::Vector3f &torque);
        // Velocities are world-space center-of-mass m/s and angular rad/s.
        Physics3DResult ReadVelocity(Physics3DBodyHandle handle, Math::Vector3f &linear, Math::Vector3f &angular) const;
        // activate=false preserves the current sleep state; SDK speed magnitude limits still apply (500 m/s, 15*pi rad/s).
        Physics3DResult SetVelocity(Physics3DBodyHandle handle, const Math::Vector3f &linear, const Math::Vector3f &angular, bool activate = true);
        Physics3DResult IsSleeping(Physics3DBodyHandle handle, bool &sleeping) const;
        Physics3DResult AddImpulse(Physics3DBodyHandle handle, const Math::Vector3f &impulse); // N*s, applied once, no dt factor.
        Physics3DResult Wake(Physics3DBodyHandle handle);
        // Owner-thread queries serialize with Step. Direction is normalized; distance is metres, range 0..1e6.
        // Ray inside reports distance=0, initial_overlap=true and zero normal. Sphere initial overlap has the same contract.
        Physics3DResult Raycast(const Math::Vector3f &origin, const Math::Vector3f &direction, float max_distance,
                                const Physics3DQueryFilter &filter, Physics3DQueryHit &hit) const;
        Physics3DResult OverlapBox(const Physics3DPose &pose, const Math::Vector3f &half_extents, const Physics3DQueryFilter &filter,
                                   std::vector<uint64_t> &entities) const;
        Physics3DResult SphereCast(const Math::Vector3f &center, float radius, const Math::Vector3f &direction, float max_distance,
                                   const Physics3DQueryFilter &filter, Physics3DQueryHit &hit) const;
        // Virtual characters share this World/SDK lifetime and mutex, with no hidden rigid body or independent simulation loop.
        // Capacity from WorldDesc: default64, maximum128; callers must reject multiple pose owners. All output values remain unchanged on failure.
        static Physics3DResult ValidateCharacterDescription(const Physics3DCharacterDesc &description);
        Physics3DResult CreateCharacter(const Physics3DCharacterDesc &description, Physics3DCharacterHandle &handle);
        Physics3DResult DestroyCharacter(Physics3DCharacterHandle handle);
        Physics3DResult UpdateCharacter(Physics3DCharacterHandle handle, const Physics3DCharacterIntent &intent, float fixed_delta_time);
        Physics3DResult TeleportCharacter(Physics3DCharacterHandle handle, const Physics3DPose &pose, bool clear_velocity = true);
        Physics3DResult ReadCharacterSnapshot(Physics3DCharacterHandle handle, Physics3DCharacterSnapshot &snapshot) const;
        uint32_t GetCharacterCount() const;
        static Physics3DResult ValidateCollisionConfig(const Physics3DCollisionConfig &configuration);
        Physics3DResult ReadLayerCollisionMasks(std::array<uint32_t, 32> &masks) const;
        Physics3DResult SetLayerCollisionMasks(const std::array<uint32_t, 32> &masks);  // Atomic validation/publication, symmetric only.
        Physics3DResult SetLayerCollision(uint8_t first, uint8_t second, bool enabled); // Symmetric; refreshed at next Step.
        Physics3DResult DrainEvents(std::vector<Physics3DContactEvent> &events);
        void CancelEvents(); // Teardown cancellation, never calls user code.
        uint32_t GetBodyCount() const;
        bool IsInitialized() const;
        uint64_t GetEpoch() const;// Owner-thread identity; zero before initialization/after shutdown.

    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}
