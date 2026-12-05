#pragma once

#include "Automation/AutomationRegistry.h"

#include <memory>

namespace Ailu::Editor
{
    class AutomationAnimationPreviewService final : public NonCopyable
    {
    public:
        AutomationAnimationPreviewService();
        ~AutomationAnimationPreviewService();
        void Register(EditorAutomationRegistry &registry);
        void Tick();
        void BeforeRender();
        void Shutdown();

    private:
        struct State;
        std::unique_ptr<State> _state;
        AutomationResult Preview(const AutomationObject &arguments);
        AutomationResult Query(const AutomationObject &arguments, bool read, bool cancel);
    };
}
