#pragma once

#include "Framework/Math/Quaternion.h"
#include <cstdint>
#include <string>
#include <vector>

namespace Ailu
{
    enum class EPhysics3DMotion : uint8_t { kStatic, kDynamic, kKinematic };
    enum class EPhysics3DShape : uint8_t { kBox, kSphere, kCapsule, kTerrain };
    enum class EPhysics3DAxis : uint8_t { kX, kY, kZ };
    enum class EPhysics3DError : uint8_t { kNone, kInvalidArgument, kInvalidHandle, kInvalidState, kBusy, kCapacity, kSdk };

    struct Physics3DResult
    {
        EPhysics3DError _error = EPhysics3DError::kNone;
        std::string _message;
        explicit operator bool() const { return _error == EPhysics3DError::kNone; }
    };

    struct Physics3DPose
    {
        Math::Vector3f _position = Math::Vector3f(0.0f);
        Math::Quaternion _rotation;
    };

    struct Physics3DBodyHandle
    {
        uint64_t _world = 0;
        uint64_t _generation = 0;
        uint32_t _slot = 0;
        bool IsValid() const { return _world != 0 && _generation != 0; }
    };

    struct Physics3DBodyDesc
    {
        Physics3DPose _pose;
        EPhysics3DShape _shape = EPhysics3DShape::kBox;
        Math::Vector3f _half_extents = Math::Vector3f(0.5f);
        float _radius = 0.5f;
        float _cylinder_half_height = 0.5f; // Capsule total height = 2 * (cylinder_half_height + radius).
        EPhysics3DAxis _capsule_axis = EPhysics3DAxis::kY;
        Math::Vector3f _center = Math::Vector3f(0.0f); // Collider center in body origin coordinates, in metres.
        EPhysics3DMotion _motion = EPhysics3DMotion::kStatic;
        float _mass = 1.0f; // kg; used only for Dynamic, inertia is calculated from the shape.
        float _friction = 0.5f;
        float _restitution = 0.0f;
        float _gravity_scale = 1.0f;
        bool _allow_sleeping = true;
        bool _is_trigger = false; // Sensor response only; events and query filtering are a separate layer.
        uint64_t _user_data = 0; // Full Entity for scene worlds; caller identity in standalone worlds.
        uint8_t _layer = 0;
        uint32_t _mask = ~0u;
        bool _continuous = false; // LinearCast is supported only on Dynamic solid bodies.
        float _linear_damping = 0.05f;
        float _angular_damping = 0.05f;
    };

    // Owner-thread value copy of the applied SDK state, with no implicit synchronization.
    struct Physics3DBodySnapshot
    {
        Physics3DBodyDesc _description;
        Math::Vector3f _linear_velocity = Math::Vector3f(0);
        Math::Vector3f _angular_velocity = Math::Vector3f(0);
        bool _sleeping = false;
        uint64_t _world_epoch = 0;
    };

    enum class EPhysics3DContactType : uint8_t { kBegin, kStay, kEnd };
    struct Physics3DQueryFilter
    {
        uint32_t _layer_mask = ~0u;
        bool _include_triggers = false;
        uint64_t _exclude_entity = UINT64_MAX;
    };
    struct Physics3DQueryHit
    {
        bool _hit = false;
        uint64_t _entity = UINT64_MAX;
        float _distance = 0;
        Math::Vector3f _point = Math::Vector3f(0);
        Math::Vector3f _normal = Math::Vector3f(0); // Outward target normal; zero for initial overlap.
        bool _initial_overlap = false;
    };
    struct Physics3DContactEvent
    {
        uint64_t _world_epoch = 0;
        uint64_t _entity_a = UINT64_MAX;
        uint64_t _entity_b = UINT64_MAX;
        EPhysics3DContactType _type = EPhysics3DContactType::kBegin;
        Math::Vector3f _normal = Math::Vector3f(0); // A to B; events are ordered by full Entity.
        Math::Vector3f _point = Math::Vector3f(0); // First manifold point, not an impulse estimate.
        bool _is_trigger = false;
    };

    struct Physics3DRuntimeDesc
    {
        uint32_t _worker_count = 0; // Only zero is supported until SDK thread-start rollback is made exception-safe.
        uint32_t _scratch_bytes = 10 * 1024 * 1024;
    };

    struct Physics3DWorldDesc
    {
        Math::Vector3f _gravity = Math::Vector3f(0.0f, -9.8f, 0.0f);
        uint32_t _max_bodies = 1024;
        uint32_t _max_body_pairs = 1024;
        uint32_t _max_contact_constraints = 1024;
        uint32_t _max_characters = 64;// Separate virtual capacity, 1..128; no hidden body allocation.
    };
}
