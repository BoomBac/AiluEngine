#pragma once

#include "Assets/AssetDiagnostics.h"
#include "Framework/Core/SmartPtr.h"

namespace Ailu::UI { class Border; }

namespace Ailu::Editor
{
    class MemoryInsightsAssetsPanel final
    {
    public:
        MemoryInsightsAssetsPanel();
        ~MemoryInsightsAssetsPanel();
        MemoryInsightsAssetsPanel(const MemoryInsightsAssetsPanel &) = delete;
        MemoryInsightsAssetsPanel &operator=(const MemoryInsightsAssetsPanel &) = delete;
        Ref<UI::Border> Root() const;
        void Refresh();
        void Update();

    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
