#pragma once

#include "Automation/AutomationRegistry.h"

namespace Ailu
{
    class GameplayRunSession;
    class WidgetAsset;
    namespace UI { class Widget; struct WidgetLayoutObservation; }
    namespace SceneManagement { class Scene; }
}

namespace Ailu::Editor
{
    class AutomationUIService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry, GameplayRunSession *session = nullptr);
        static AutomationResult Snapshot(EditorAutomationContext &context, const AutomationObject &arguments,
                                         const SceneManagement::Scene *trusted_runtime_scene);
        static AutomationValue LayoutValue(const UI::WidgetLayoutObservation &layout);
        static AutomationResult PreparePreview(const WidgetAsset &asset, const AutomationObject &profile, Ref<UI::Widget> &widget,
                                               bool execute_isolated_layout);
        static AutomationResult AssertOne(EditorAutomationContext &context, const AutomationObject &assertion,
                                          const GameplayRunSession &session);

    private:
        static AutomationResult Describe(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult InspectAsset(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Validate(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Patch(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult InspectStyle(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult CopyTemplate(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult ApplyStyle(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Reuse(EditorAutomationContext &context, const AutomationObject &arguments, bool copy_template);
        static AutomationResult InspectRuntime(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult ValidateLayout(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Interact(EditorAutomationContext &context, const AutomationObject &arguments, GameplayRunSession *session);
    };
}