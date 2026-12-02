#pragma once
#include "Framework/Core/CoreMinimal.h"

namespace Ailu
{
    struct EngineMemoryInventorySnapshot;
    namespace UI { class Border; }
}

namespace Ailu::Editor
{
    class MemoryInsightsGpuPanel final
    {
    public:
        MemoryInsightsGpuPanel();
        ~MemoryInsightsGpuPanel();
        MemoryInsightsGpuPanel(const MemoryInsightsGpuPanel &) = delete;
        MemoryInsightsGpuPanel &operator=(const MemoryInsightsGpuPanel &) = delete;
        Ref<UI::Border> Root() const;
        void SetInventory(EngineMemoryInventorySnapshot inventory);

    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
