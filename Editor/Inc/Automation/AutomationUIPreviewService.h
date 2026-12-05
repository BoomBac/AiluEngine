#pragma once

#include "Automation/AutomationRegistry.h"
#include <memory>

namespace Ailu::Editor
{
    class EditorApp;
    // App-owned isolated WidgetAsset clones. Registered preview widgets never enter GameUIService's live instance slots.
    class AutomationUIPreviewService final : public NonCopyable
    {
    public:
        explicit AutomationUIPreviewService(EditorApp &app);
        ~AutomationUIPreviewService();
        void Register(EditorAutomationRegistry &registry);
        // Only at the natural after-render owner hook, with this frame prepared. Active captures join submission; no frame advancement.
        void Tick();
        void Shutdown();

    private:
        struct State;
        std::unique_ptr<State> _state;
    };
}
