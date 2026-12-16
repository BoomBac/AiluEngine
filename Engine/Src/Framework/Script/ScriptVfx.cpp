#include "Framework/Script/ScriptVfx.h"
#include "Framework/Common/Application.h"
#include "Framework/Script/ScriptEntity.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Scene.h"
#include "Vfx/VfxSystem.h"
#include <cctype>
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        SceneManagement::Scene *CurrentScene()
        {
            try
            {
                return SceneManagement::SceneMgr::Get().ActiveScene();
            }
            catch (const std::logic_error &)
            {
                return nullptr;
            }
        }

        SceneManagement::Scene *Resolve(const ScriptVfx &handle)
        {
            if (std::this_thread::get_id() != handle._owner_thread || (Application::Instance() != nullptr && !Application::IsMainThread()))
                return nullptr;
            const auto reference = handle._scene_reference.lock();
            if (!reference || reference->_scene == nullptr || reference->_scene != handle._scene || CurrentScene() != reference->_scene)
                return nullptr;
            auto *scene = reference->_scene;
            return scene->IsValidEntity(handle._entity) && !scene->IsEntityPendingDelete(handle._entity) &&
                           scene->GetRegister().HasComponent<ECS::VfxComponent>(handle._entity) ? scene : nullptr;
        }

        bool StableId(const String &text, Guid &guid)
        {
            if (text.size() != 36u)
                return false;
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const bool dash = index == 8u || index == 13u || index == 18u || index == 23u;
                if (dash ? text[index] != '-' : std::isxdigit(static_cast<unsigned char>(text[index])) == 0)
                    return false;
            }
            guid = Guid(text);
            return !guid.IsEmpty();
        }

        bool Control(const ScriptVfx &handle, ECS::EVfxPlaybackAction action)
        {
            auto *scene = Resolve(handle);
            auto *system = scene != nullptr ? scene->GetRegister().GetSystem<ECS::VfxSystem>() : nullptr;
            String error;
            return system != nullptr && system->Control(scene->GetRegister(), handle._entity, action, error);
        }

        bool SetParameter(const ScriptVfx &handle, const String &parameter_id, const VfxParameterValue &value)
        {
            auto *scene = Resolve(handle);
            Guid guid;
            if (scene == nullptr || !StableId(parameter_id, guid))
                return false;
            auto *system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
            String error;
            return system != nullptr && system->SetParameter(scene->GetRegister(), handle._entity, guid, value, error);
        }
    }

    ScriptVfx ScriptVfx::FromEntity(const ScriptEntity &entity)
    {
        ScriptVfx handle;
        if (Application::Instance() != nullptr && !Application::IsMainThread())
            return handle;
        // Compare with the live current Scene before touching ScriptEntity's legacy raw pointer.
        auto *scene = CurrentScene();
        if (scene == nullptr || scene != entity._scene ||
            !scene->IsValidEntity(entity._entity) || scene->IsEntityPendingDelete(entity._entity) ||
            !scene->GetRegister().HasComponent<ECS::VfxComponent>(entity._entity))
            return handle;
        handle._scene = scene;
        handle._scene_reference = scene->LifetimeReference();
        handle._entity = entity._entity;
        handle._owner_thread = std::this_thread::get_id();
        return handle;
    }

    bool ScriptVfx::IsValid() const { return Resolve(*this) != nullptr; }
    String ScriptVfx::GetState() const
    {
        auto *scene = Resolve(*this);
        auto *system = scene != nullptr ? scene->GetRegister().GetSystem<ECS::VfxSystem>() : nullptr;
        ECS::VfxRuntimeSnapshot snapshot;
        String error;
        if (system == nullptr || !system->Inspect(scene->GetRegister(), _entity, snapshot, error))
            return "invalid";
        switch (snapshot._state)
        {
            case EVfxInstanceState::kStopped: return "stopped";
            case EVfxInstanceState::kPlaying: return "playing";
            case EVfxInstanceState::kPaused: return "paused";
            case EVfxInstanceState::kDraining: return "draining";
            case EVfxInstanceState::kFinished: return "finished";
        }
        return "invalid";
    }
    bool ScriptVfx::Play() const { return Control(*this, ECS::EVfxPlaybackAction::kPlay); }
    bool ScriptVfx::Pause() const { return Control(*this, ECS::EVfxPlaybackAction::kPause); }
    bool ScriptVfx::Resume() const { return Control(*this, ECS::EVfxPlaybackAction::kResume); }
    bool ScriptVfx::Stop() const { return Control(*this, ECS::EVfxPlaybackAction::kStopEmitting); }
    bool ScriptVfx::StopClear() const { return Control(*this, ECS::EVfxPlaybackAction::kStopAndClear); }
    bool ScriptVfx::Restart() const { return Control(*this, ECS::EVfxPlaybackAction::kRestart); }
    bool ScriptVfx::Trigger(const String &event_id) const
    {
        auto *scene = Resolve(*this);
        Guid guid;
        if (scene == nullptr || !StableId(event_id, guid))
            return false;
        auto *system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
        String error;
        return system != nullptr && system->Trigger(scene->GetRegister(), _entity, guid, error);
    }
    bool ScriptVfx::SetFloat(const String &parameter_id, f32 value) const
    {
        return SetParameter(*this, parameter_id, {EVfxParameterType::kFloat, Vector4f(value, 0.0f, 0.0f, 0.0f), false});
    }
    bool ScriptVfx::SetVector(const String &parameter_id, const Vector3f &value) const
    {
        return SetParameter(*this, parameter_id, {EVfxParameterType::kVector, Vector4f(value, 0.0f), false});
    }
    bool ScriptVfx::SetColor(const String &parameter_id, const Color &value) const
    {
        return SetParameter(*this, parameter_id, {EVfxParameterType::kColor, Vector4f(value.r, value.g, value.b, value.a), false});
    }
    bool ScriptVfx::SetBool(const String &parameter_id, bool value) const
    {
        return SetParameter(*this, parameter_id, {EVfxParameterType::kBool, Vector4f(0.0f), value});
    }
    bool ScriptVfx::ClearParameter(const String &parameter_id) const
    {
        auto *scene = Resolve(*this);
        Guid guid;
        if (scene == nullptr || !StableId(parameter_id, guid))
            return false;
        auto *system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
        String error;
        return system != nullptr && system->ClearParameter(scene->GetRegister(), _entity, guid, error);
    }
}
