#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Core/SmartPtr.h"

namespace Ailu
{
    namespace Render
    {
        namespace RDG
        {
            struct RenderGraphDebugSnapshot;
        }
    }
}

namespace Ailu::Render::FrameDebugger
{
// Owned immutable values survive graph EndFrame and pooled pass/resource reuse before native recording.
struct CapturePassMetadata
{
    Ref<const RDG::RenderGraphDebugSnapshot> _graph_snapshot;
    u32 _sorted_index = ~0u;
    u32 _submission_index = 0u;
    bool _allow_parallel_recording = true;
};

}
