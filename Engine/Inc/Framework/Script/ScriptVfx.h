#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Math/ALMath.hpp"
#include "Scene/EntityTypes.h"
#include "Scene/SceneLifetimeReference.h"
#include <memory>
#include <thread>
#include "generated/ScriptVfx.gen.h"

namespace Ailu
{
    struct ScriptEntity;

    // Ephemeral runtime handle: no serialized simulation state or ownership of its Scene/asset.
    ASTRUCT(Script)
    struct AILU_API ScriptVfx
    {
        GENERATED_BODY()
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_reference;
        SceneManagement::Scene *_scene = nullptr;
        ECS::Entity _entity = ECS::kInvalidEntity;
        std::thread::id _owner_thread;

        static ScriptVfx FromEntity(const ScriptEntity &entity);
        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        String GetState() const;
        AFUNCTION(Script)
        bool Play() const;
        AFUNCTION(Script)
        bool Pause() const;
        AFUNCTION(Script)
        bool Resume() const;
        AFUNCTION(Script)
        bool Stop() const;
        AFUNCTION(Script)
        bool StopClear() const;
        AFUNCTION(Script)
        bool Restart() const;
        AFUNCTION(Script)
        bool Trigger(const String &event_id) const;
        // Parameter IDs are stable asset GUIDs, not arbitrary property paths or per-particle memory access.
        AFUNCTION(Script)
        bool SetFloat(const String &parameter_id, f32 value) const;
        AFUNCTION(Script)
        bool SetVector(const String &parameter_id, const Vector3f &value) const;
        AFUNCTION(Script)
        bool SetColor(const String &parameter_id, const Color &value) const;
        AFUNCTION(Script)
        bool SetBool(const String &parameter_id, bool value) const;
        AFUNCTION(Script)
        bool ClearParameter(const String &parameter_id) const;
    };
}
