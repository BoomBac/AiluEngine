#pragma once
#include "Automation/AutomationRegistry.h"
namespace Ailu::SceneManagement { class Scene; }

namespace Ailu::Editor
{
    class AutomationAnimationService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry);
        static AutomationResult Create(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Snapshot(const SceneManagement::Scene *scene, const AutomationObject &arguments);
        static AutomationResult Assert(const SceneManagement::Scene *scene, const AutomationObject &arguments);
    private:
        static AutomationResult Inspect(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Patch(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Import(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Trim(EditorAutomationContext &context, const AutomationObject &arguments);
    };
}
