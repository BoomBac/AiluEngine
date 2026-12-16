#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Physics/3D/Physics3DTypes.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Color.h"
#include "Framework/Core/ReflectionMacros.h"

namespace Ailu
{
    struct Sphere;
    struct OBB;
    struct Capsule;
}

#include "generated/Physics3DComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        using Math::Vector3f;

        // Configuration only. Physics3DSystem owns virtual-character lifetime and transient motion.
        struct CCharacterController3D
        {
            DECLARE_COMPONENT(CCharacterController3D, "Ailu.ECS.CCharacterController3D")
            f32 _radius = 0.3f;
            f32 _cylinder_half_height = 0.6f;
            Vector3f _center = Vector3f(0.0f, 0.9f, 0.0f);
            f32 _step_height = 0.3f;
            f32 _max_slope_degrees = 45.0f;
            f32 _gravity = 9.81f;
            f32 _max_speed = 6.0f;
            f32 _jump_speed = 5.0f;
            u32 _layer = 0u;
            u32 _mask = 0xffffffffu;
        };

        struct CRigidBody
        {
            DECLARE_COMPONENT(CRigidBody, "Ailu.ECS.CRigidBody")
            f32 _mass = 1.f;
            EPhysics3DMotion _motion = EPhysics3DMotion::kDynamic;
            f32 _gravity_scale = 1.0f;
            bool _allow_sleeping = true;
            bool _continuous = false; // Persisted configuration; CCD behavior is enabled in M4.
            Vector3f _velocity = Vector3f::kZero;
            Vector3f _force = Vector3f::kZero;
            Vector3f _angular_velocity = Vector3f::kZero;// 角速度
            Vector3f _torque = Vector3f::kZero;          // 力矩
            f32 _inertia = 1.0f;                         // 转动惯量，假设为常量
        };

        AENUM()
        enum class EColliderType
        {
            kBox,
            kSphere,
            kCapsule
        };

        struct CCollider
        {
            DECLARE_COMPONENT(CCollider, "Ailu.ECS.CCollider")
            EColliderType _type = EColliderType::kBox;
            bool _is_trigger = false;
            f32 _friction = 0.5f;
            f32 _restitution = 0.0f;
            u32 _layer = 0u;
            u32 _mask = 0xffffffffu; // Persisted configuration; filtering behavior is enabled in M4.
            Vector3f _center = Vector3f::kZero;
            /*
            kBox : half extents
            kSphere : radius,0,0
            kCapsule: radius,height,direction(x-axis,y-axis,z-axis)
            */
            Vector3f _param = Vector3f(0.5f);
            static Sphere AsShpere(const CCollider &c);
            static OBB AsBox(const CCollider &c);
            static Capsule AsCapsule(const CCollider &c);
        };
    }// namespace ECS
}// namespace Ailu

namespace Ailu::DebugDrawer
{
    void AILU_API DebugWireframe(const ECS::CCollider &c, const Math::Matrix4x4f &mat, Math::Color color = Math::Colors::kGreen);
}
