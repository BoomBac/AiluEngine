#pragma once

#include "Automation/AutomationRegistry.h"

#include <memory>

namespace Ailu::Editor
{
    class AutomationAssetPreviewService final : public NonCopyable
    {
    public:
        AutomationAssetPreviewService();
        ~AutomationAssetPreviewService();
        void Register(EditorAutomationRegistry &registry);
        void Tick();
        void BeforeRender();
        void Shutdown();

    private:
        struct State;
        std::unique_ptr<State> _state;
        AutomationResult Request(const AutomationObject &arguments);
        AutomationResult Query(const AutomationObject &arguments, bool read, bool cancel);
    };
}
