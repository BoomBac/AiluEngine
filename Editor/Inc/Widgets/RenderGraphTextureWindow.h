#pragma once

#include "Dock/DockWindow.h"
#include "generated/RenderGraphTextureWindow.gen.h"

namespace Ailu
{
namespace Editor
{
    class RenderGraphTexturePanel;
    ACLASS()
    class RenderGraphTextureWindow final : public DockWindow
    {
        GENERATED_BODY()
    public:
        RenderGraphTextureWindow();
        ~RenderGraphTextureWindow() override;
        void Update(f32 dt) override;
        void TickBackground(f32 dt) override;
        String GetDockPersistenceId() const override { return "Ailu.RenderGraphTextureWindow"; }
        bool AutomationSelectResource(StringView resource_name);
        void AutomationSetThumbnailMode(bool all_realtime, bool capture_all = false);
        void AutomationCancelThumbnailRequests();
        void AutomationSetFrozen(bool frozen);
        const String &AutomationSelectedResource() const;
    private:
        Scope<RenderGraphTexturePanel> _panel;
    };
}
}
