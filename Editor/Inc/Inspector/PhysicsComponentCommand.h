#pragma once
#include "Scene/Scene.h"
#include "Common/Undo.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include <optional>

namespace Ailu::Editor
{
    // Configuration only: undo never resurrects a SDK handle or an instantaneous velocity/force.
    template<typename TComponent> class PhysicsComponentCommand final : public ICommand
    {
    public:
        PhysicsComponentCommand(const Ref<SceneManagement::Scene> &scene, ECS::Entity entity, bool add)
            : _scene(scene), _add(add), _name(add ? "Add Physics Component" : "Remove Physics Component")
        {
            if (const auto *guid = scene->FindEntityGuid(entity)) _guid = *guid;
            if (const auto *component = scene->GetRegister().GetComponent<TComponent>(entity))
            {
                _before = *component;
                _enabled = scene->GetRegister().IsComponentEnabled<TComponent>(entity);
                if constexpr (std::is_same_v<TComponent, ECS::CRigidBody>)
                {
                    _before->_velocity = _before->_angular_velocity = Vector3f::kZero;
                    _before->_force = _before->_torque = Vector3f::kZero;
                    _before->_inertia = 1.0f;
                }
            }
        }
        void Execute() override { Apply(_add); }
        void Undo() override { Apply(!_add); }
        const String &ToString() const override { return _name; }
    private:
        void Apply(bool present)
        {
            const auto scene = _scene.lock();
            if (!scene || _guid.IsEmpty()) return;
            const auto entity = scene->FindEntity(_guid);
            if (!scene->IsValidEntity(entity)) return;
            auto &registry = scene->GetRegister();
            if (present)
            {
                if (registry.HasComponent<TComponent>(entity)) return;
                registry.AddComponent<TComponent>(entity);
                if (_before) *registry.GetComponent<TComponent>(entity) = *_before;
                registry.SetComponentEnabled<TComponent>(entity, _enabled);
            }
            else
            {
                if (!registry.HasComponent<TComponent>(entity)) return;
                registry.RemoveComponent<TComponent>(entity);
            }
            scene->MarkStructureChanged();
        }
        Weak<SceneManagement::Scene> _scene;
        Guid _guid;
        std::optional<TComponent> _before;
        bool _add;
        bool _enabled = true;
        String _name;
    };
}
