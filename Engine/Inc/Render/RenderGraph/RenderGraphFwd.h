#ifndef __RENDER_GRAPH_FWD_h__
#define __RENDER_GRAPH_FWD_h__
#include "Framework/Core/CoreMinimal.h"

namespace Ailu::Render::RDG
{
    struct RGHandle
    {
    public:
        bool operator==(const RGHandle &other) const
        {
            return _id == other._id && _version == other._version;
        }
        bool IsValid() const { return _id != 0u; }
    public:
        u32 _id;
        u32 _version;
    };

    struct RenderGraphDebugSnapshot;
    struct RenderGraphCompileStats;

    enum class EPassType : u8
    {
        kGraphics,
        kCompute,
        kAsyncCompute,
        kCopy,
        kRayTracing
    };
    struct AILU_API PassDesc
    {
        EPassType _type = EPassType::kGraphics;
        bool _is_debugger_internal = false;
    };

    class RenderGraph;
    class RenderGraphBuilder;
}
#endif
