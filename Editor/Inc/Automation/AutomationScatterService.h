#pragma once
#include "Automation/AutomationRegistry.h"

namespace Ailu::Editor
{
    class AutomationScatterService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry);
    };
}
