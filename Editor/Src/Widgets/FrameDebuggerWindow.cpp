#include "Widgets/FrameDebuggerWindow.h"
#include "UI/Basic.h"
#include "UI/UISlot.h"
#include "Widgets/FrameDebuggerPanel.h"

namespace Ailu::Editor
{
    FrameDebuggerWindow::FrameDebuggerWindow() : DockWindow("Frame Debugger"), _panel(MakeScope<FrameDebuggerPanel>())
    {
        auto root = _panel->Root();
        _content_root->AddChild(root);
        root->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _content_root->InvalidateLayout();
    }

    FrameDebuggerWindow::~FrameDebuggerWindow() = default;

    void FrameDebuggerWindow::Update(f32 dt)
    {
        _panel->Update(dt);
        DockWindow::Update(dt);
    }
}// namespace Ailu::Editor