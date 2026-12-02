#pragma once

#include "Dock/DockWindow.h"
#include "generated/MemoryInsightsWindow.gen.h"

namespace Ailu
{
    namespace Editor
    {
        ACLASS()
        class MemoryInsightsWindow : public DockWindow
        {
            GENERATED_BODY()
        public:
            MemoryInsightsWindow();
            ~MemoryInsightsWindow() override;
            void Update(f32 dt) override;
            String GetDockPersistenceId() const override { return "Ailu.MemoryInsightsWindow"; }

        private:
            struct Impl;
            Scope<Impl> _impl;
        };
    }// namespace Editor
}// namespace Ailu
