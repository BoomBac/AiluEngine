#pragma once

#include "Dock/DockWindow.h"
#include "generated/SceneSettingsWindow.gen.h"

namespace Ailu::Editor
{
    ACLASS()
    class SceneSettingsWindow : public DockWindow
    {
        GENERATED_BODY()

    public:
        struct Metrics
        {
            u64 _refresh_count = 0u;
            u64 _hidden_skip_count = 0u;
            u64 _authoring_capture_count = 0u;
            u64 _describe_roots_count = 0u;
            f64 _last_describe_roots_ms = 0.0;
        };

        SceneSettingsWindow();
        ~SceneSettingsWindow() override;
        void Update(f32 dt) override;
        String GetDockPersistenceId() const override { return "Ailu.SceneSettingsWindow"; }
        const Metrics &GetMetrics() const;

    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
