#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Scene/EntityTypes.h"
#include <memory>

namespace Ailu
{
    namespace SceneManagement { class Scene; struct SceneLifetimeReference; }
    struct ScriptEntity;

    // Runtime reference: weak Scene ownership plus the full Entity generation. Never resolves into another Scene/Play clone.
    struct AILU_API ScriptPhysics3DBody
    {
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
        ECS::Entity _entity = ECS::kInvalidEntity;
        bool IsValid() const;
        static ScriptPhysics3DBody FromEntity(const ScriptEntity &entity);
    };

    struct AILU_API ScriptPhysics3DCharacter
    {
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
        ECS::Entity _entity = ECS::kInvalidEntity;
        bool IsValid() const;
        static ScriptPhysics3DCharacter FromEntity(const ScriptEntity &entity);
    };

    struct AILU_API ScriptPhysics3DHit
    {
        ScriptPhysics3DBody _body;
        bool _hit = false;
        float _distance = 0;
        Math::Vector3f _point = Math::Vector3f(0), _normal = Math::Vector3f(0);
        bool _initial_overlap = false;
    };
}
