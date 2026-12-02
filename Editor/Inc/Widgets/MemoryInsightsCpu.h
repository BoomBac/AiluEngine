#pragma once

#include "Framework/Core/SmartPtr.h"

namespace Ailu::UI
{
    class Border;
}
namespace Ailu::Editor
{
    class MemoryInsightsCpuPanel
    {
    public:
        MemoryInsightsCpuPanel();
        ~MemoryInsightsCpuPanel();
        Ref<UI::Border> Root() const;
        void Refresh();

    private:
        class Impl;
        Scope<Impl> _impl;
    };
}// namespace Ailu::Editor
