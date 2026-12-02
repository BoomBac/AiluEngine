#pragma once

#include "Framework/Core/SmartPtr.h"

namespace Ailu::UI { class Border; }

namespace Ailu::Editor
{
    class MemoryInsightsSnapshotsPanel final
    {
    public:
        MemoryInsightsSnapshotsPanel();
        ~MemoryInsightsSnapshotsPanel();
        MemoryInsightsSnapshotsPanel(const MemoryInsightsSnapshotsPanel &) = delete;
        MemoryInsightsSnapshotsPanel &operator=(const MemoryInsightsSnapshotsPanel &) = delete;
        Ref<UI::Border> Root() const;
        // Explicit main-thread capture; shared service pause and saved history remain independent.
        void Capture();

    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
