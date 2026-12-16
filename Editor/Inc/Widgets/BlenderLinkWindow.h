#pragma once

#include "Dock/DockWindow.h"
#include "generated/BlenderLinkWindow.gen.h"

namespace Ailu::Editor
{
    // The Editor owns all widgets; the optional plugin supplies Automation values only.
    ACLASS()
    class BlenderLinkWindow final : public DockWindow
    {
        GENERATED_BODY()
    public:
        BlenderLinkWindow();
        ~BlenderLinkWindow() override;
        void Update(f32 dt) override;
        String GetDockPersistenceId() const override { return "Ailu.BlenderLinkWindow"; }

    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
