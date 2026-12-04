#pragma once
#include "Automation/AutomationRegistry.h"
namespace Ailu::Editor
{
    class AutomationAnimationService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry);
        static AutomationResult Create(EditorAutomationContext &context, const AutomationObject &arguments);
    private:
        static AutomationResult Inspect(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Patch(EditorAutomationContext &context, const AutomationObject &arguments);
    };
}
