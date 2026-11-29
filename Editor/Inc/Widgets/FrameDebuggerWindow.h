#pragma once

#include "Dock/DockWindow.h"

namespace Ailu::Editor
{
    class FrameDebuggerPanel;

    // Compatibility Dock host for the reusable native event/inspector panel.
    class FrameDebuggerWindow : public DockWindow
    {
    public:
        FrameDebuggerWindow();
        ~FrameDebuggerWindow() override;
        void Update(f32 dt) override;

    private:
        Scope<FrameDebuggerPanel> _panel;
    };
}// namespace Ailu::Editor