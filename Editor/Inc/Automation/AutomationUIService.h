#pragma once

#include "Automation/AutomationRegistry.h"

namespace Ailu::Editor
{
    class AutomationUIService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry);

    private:
        static AutomationResult Describe(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult InspectAsset(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Validate(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Patch(EditorAutomationContext &context, const AutomationObject &arguments);
    };
}