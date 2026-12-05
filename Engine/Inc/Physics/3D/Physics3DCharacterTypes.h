#pragma once

#include "Physics/3D/Physics3DTypes.h"
#include <array>

namespace Ailu
{
    struct Physics3DCharacterHandle
    {
        uint64_t _world = 0;
        uint64_t _generation = 0;
        uint32_t _slot = 0;
        bool IsValid() const { return _world != 0 && _generation != 0; }
    };

    // Y-up entity/public origin (default capsule puts feet at origin), yaw only. Total height = 2 * (radius + cylinder_half_height).
    struct Physics3DCharacterDesc
    {
        Physics3DPose _pose;
        Math::Vector3f _center = Math::Vector3f(0, 0.9f, 0);
        float _radius = 0.3f;
        float _cylinder_half_height = 0.6f;
        float _step_height = 0.3f;
        float _max_slope_degrees = 45.0f;
        float _gravity = 9.81f;// Positive downward m/s2; integrated once by UpdateCharacter.
        float _max_speed = 6.0f;
        float _jump_speed = 5.0f;
        uint64_t _user_data = 0;
        uint8_t _layer = 0;
        uint32_t _mask = ~0u;
    };

    struct Physics3DCharacterIntent
    {
        Math::Vector3f _horizontal_velocity = Math::Vector3f(0);// World XZ m/s; Y must be zero. One fixed step, not sticky.
        bool _jump = false;                                     // Applied only on native walkable ground; no buffered/coyote jump.
    };

    enum class EPhysics3DGroundState : uint8_t
    {
        kOnGround,
        kOnSteepGround,
        kNotSupported,
        kInAir
    };

    struct Physics3DCharacterSnapshot
    {
        Physics3DCharacterDesc _description;
        Math::Vector3f _velocity = Math::Vector3f(0);
        Math::Vector3f _ground_normal = Math::Vector3f(0);
        EPhysics3DGroundState _ground_state = EPhysics3DGroundState::kInAir;
        uint64_t _support_entity = 0;// Full Entity identity; zero is the engine empty-Entity sentinel, not a missing native hit ID.
        uint64_t _world_epoch = 0;
        uint64_t _updates = 0;           // Native update count, not a second Scene/gameplay clock.
        bool _contacts_available = false;// False after teleport, partial native failure or lost support; never prove absence from it.
        bool _blocked = false;           // Actual opposing non-sensor collision contact for the latest nonzero intent.
        bool _contacts_truncated = false;
        std::vector<uint64_t> _trigger_entities;// Current overlapping native sensors, bounded to128; no invented Begin/Stay/End stream.
        bool IsGrounded() const { return _contacts_available && _ground_state == EPhysics3DGroundState::kOnGround; }
    };

    struct Physics3DCollisionConfig
    {
        std::array<std::string, 32> _names = []
        {
            std::array<std::string, 32> names;
            for (uint32_t index = 0; index < names.size(); ++index)
            {
                names[index] = "Layer" + std::to_string(index);
            }
            return names;
        }();
        std::array<uint32_t, 32> _masks = []
        {
            std::array<uint32_t, 32> masks;
            masks.fill(~0u);
            return masks;
        }();
    };
}// namespace Ailu
