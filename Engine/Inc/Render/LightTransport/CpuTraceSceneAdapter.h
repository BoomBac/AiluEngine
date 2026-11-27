#pragma once

#include "Render/LightTransport/CpuTraceScene.h"
#include "Framework/Math/Guid.h"

namespace Ailu::SceneManagement
{
    class Scene;
}

namespace Ailu::Render::LightTransport
{
    struct CpuTraceSceneAdapterStats
    {
        u64 _instances = 0u;
        u64 _submeshes = 0u;
        u64 _triangles = 0u;
        u64 _lights = 0u;
        u64 _unsupported_instances = 0u;
        u64 _invalid_indices = 0u;
        u64 _degenerate_triangles = 0u;
        u64 _bvh_nodes = 0u;
        u64 _snapshot_bytes = 0u;
        double _build_ms = 0.0;
    };

    struct CpuTraceSceneSnapshot
    {
        CpuTraceScene _scene;
        Vector<Guid> _primitive_guids;
        Vector<Guid> _material_guids;
        Vector<Guid> _light_guids;
        CpuTraceSceneAdapterStats _stats;
        String _error;
        bool _success = false;
    };

    // Owner-thread/synchronized extraction. The returned scene owns every value used during tracing.
    // The default preserves the M2/M4 reference profile. Textured opaque extraction is an explicit opt-in.
    AILU_API CpuTraceSceneSnapshot BuildCpuTraceSceneSnapshot(const SceneManagement::Scene &scene,
                                                              u32 max_triangles = 262144u,
                                                              CpuTraceSceneProfile profile = CpuTraceSceneProfile::kUntexturedOpaque);
}
