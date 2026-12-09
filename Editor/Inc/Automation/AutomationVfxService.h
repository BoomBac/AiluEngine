#pragma once

#include "Automation/AutomationRegistry.h"
#include "Framework/Math/Guid.h"

namespace Ailu
{

    namespace Editor
    {
        class AutomationVfxService final : public NonCopyable
        {
        public:
            static void Register(EditorAutomationRegistry &registry, AutomationHandler preview_inspector = {});
            static AutomationResult Create(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult Inspect(const Guid &guid, bool load_if_missing = true);

        private:
            static AutomationResult HandleDescribe(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleValidate(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandlePatch(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleControl(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleInspectRuntime(EditorAutomationContext &context, const AutomationObject &arguments);
        };
    }// namespace Editor
}// namespace Ailu
