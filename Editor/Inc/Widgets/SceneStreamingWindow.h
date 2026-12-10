#pragma once

#include "Dock/DockWindow.h"
#include "generated/SceneStreamingWindow.gen.h"

namespace Ailu::Editor
{
    ACLASS()
    class SceneStreamingWindow : public DockWindow
    {
        GENERATED_BODY()
    public:
        struct Metrics
        {
            u64 _refresh_count = 0u;
            u64 _hidden_skip_count = 0u;
            u64 _row_created_count = 0u;
            u64 _row_destroyed_count = 0u;
            u64 _asset_diagnostic_query_count = 0u;
        };

        SceneStreamingWindow();
        ~SceneStreamingWindow() override;
        void Update(f32 dt) override;
        String GetDockPersistenceId() const override { return "Ailu.SceneStreamingWindow"; }
        const Metrics &GetMetrics() const;

    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
