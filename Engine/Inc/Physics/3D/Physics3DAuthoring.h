#pragma once

#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Framework/Math/Vector.hpp"
#include "Scene/Components/Physics3DComponents.h"

namespace Ailu
{
    namespace ECS
    {
        class Register;
    }

    struct Physics3DConfigurationDiagnostic
    {
        String _code;
        String _property_path;
        String _suggestion;
    };

    // A working copy of authored values, never SDK handles or borrowed ECS storage.
    struct Physics3DAuthoringConfiguration
    {
        ECS::CCollider _collider;
        bool _has_rigidbody = false;
        ECS::CRigidBody _rigidbody;
    };

    class AILU_API Physics3DAuthoring final
    {
    public:
        // Owner-thread, read-only. Uses the same validation/scale path as Scene synchronization, without creating a World or body.
        // A candidate permits validation before adding/replacing components. Output is published only on success.
        static Physics3DResult Describe(ECS::Register &registry, ECS::Entity entity, ECS::Entity scene_root, Physics3DBodyDesc &description,
                                        Physics3DConfigurationDiagnostic &diagnostic, const Physics3DAuthoringConfiguration *candidate = nullptr);
        static Physics3DResult DescribeCharacter(ECS::Register &registry, ECS::Entity entity, ECS::Entity scene_root, Physics3DCharacterDesc &description,
                                                 Physics3DConfigurationDiagnostic &diagnostic, const ECS::CCharacterController3D *candidate = nullptr);
        // Local metres; longest axis when axis=-1. Capsule cylinder covers the full axial bounds (conservative, not optimal).
        // Does not apply Transform scale. Keeps material/layer/trigger values in collider; failure leaves it unchanged.
        static Physics3DResult FitCollider(const Math::Vector3f &minimum, const Math::Vector3f &maximum, ECS::EColliderType shape, float padding, int axis,
                                           ECS::CCollider &collider);
    };
}// namespace Ailu
