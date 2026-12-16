#include "Widgets/RenderGraphTextureWindow.h"
#include "Widgets/RenderGraphTexturePanel.h"
#include "Widgets/GraphicsAnalyzerPreviewState.h"
#include "UI/Basic.h"
#include "UI/UISlot.h"
#include "UI/Widget.h"

namespace Ailu::Editor
{
    RenderGraphTextureWindow::RenderGraphTextureWindow() : DockWindow("Render Graph Textures", {820.0f, 520.0f})
    {
        _panel = MakeScope<RenderGraphTexturePanel>(GetGraphicsAnalyzerPreviewState());
        _content_root->AddChild(_panel->Root());
        _panel->Root()->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _content_widget->SetUpdateMode(UI::EWidgetUpdateMode::kEveryFrame);
        _content_widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kGeometry);
    }

    RenderGraphTextureWindow::~RenderGraphTextureWindow() = default;

    void RenderGraphTextureWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        _panel->SetActive(_content_widget->_visibility == UI::EVisibility::kVisible);
        _panel->SetFocused(IsFocus());
        _panel->Update(dt);
    }

    void RenderGraphTextureWindow::TickBackground(f32 dt)
    {
        (void) dt;
        _panel->SetActive(_content_widget->_visibility == UI::EVisibility::kVisible);
    }

    bool RenderGraphTextureWindow::AutomationSelectResource(StringView resource_name)
    {
        _panel->SetActive(_content_widget->_visibility == UI::EVisibility::kVisible);
        return _panel->AutomationSelectResource(resource_name);
    }

    void RenderGraphTextureWindow::AutomationSetThumbnailMode(bool all_realtime, bool capture_all)
    {
        _panel->SetActive(_content_widget->_visibility == UI::EVisibility::kVisible);
        _panel->AutomationSetThumbnailMode(all_realtime, capture_all);
    }

    void RenderGraphTextureWindow::AutomationCancelThumbnailRequests() { _panel->AutomationCancelThumbnailRequests(); }
    void RenderGraphTextureWindow::AutomationSetFrozen(bool frozen)
    {
        _panel->SetActive(_content_widget->_visibility == UI::EVisibility::kVisible);
        _panel->AutomationSetFrozen(frozen);
    }
    const String &RenderGraphTextureWindow::AutomationSelectedResource() const { return _panel->AutomationSelectedResource(); }
}
