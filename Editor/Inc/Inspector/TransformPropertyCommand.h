#pragma once
#include "Automation/AutomationCommand.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Transform.h"
#include "Framework/Math/Guid.h"

namespace Ailu::Editor
{
    enum class ETransformProperty { kPosition, kRotation, kScale };

    // Own values and stable entity identities, never pointers into ECS component storage.
    class TransformPropertyCommand final : public IEditorCommand
    {
    public:
        TransformPropertyCommand(const Ref<SceneManagement::Scene> &scene, const Vector<ECS::Entity> &entities,
                                 ETransformProperty property, u32 axis);
        EditorCommandResult Validate(EditorCommandContext &context) override;
        EditorCommandResult Execute(EditorCommandContext &context) override;
        EditorCommandResult Undo(EditorCommandContext &context) override;
        EditorCommandResult Execute();
        EditorCommandResult Undo();
        StringView Name() const override { return StringView(_name); }
        void Preview(f32 value);
        bool HasChanges() const;
        static Vector3f ReadValue(const ECS::TransformComponent &component, ETransformProperty property);
        static bool WriteValue(ECS::TransformComponent &component, ETransformProperty property, u32 axis, f32 value);

    private:
        struct Target
        {
            Guid _guid;
            Transform _before;
            Transform _after;
        };
        EditorCommandResult Apply(bool undo);
        Weak<SceneManagement::Scene> _scene;
        Vector<Target> _targets;
        ETransformProperty _property;
        u32 _axis;
        String _name = "Inspector Transform";
    };
}
