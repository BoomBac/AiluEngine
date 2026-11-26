#pragma once

#include "Render/Features/Surfel/SurfelPlacement.h"

#include <string>

namespace Ailu::SceneManagement
{
    class Scene;
}

namespace Ailu::Render
{
    struct SurfelSceneGeometryStats
    {
        u64 _instances = 0u;
        u64 _submeshes = 0u;
        u64 _source_triangles = 0u;
        u64 _invalid_indices = 0u;
        u64 _non_finite_triangles = 0u;
        u64 _degenerate_triangles = 0u;
        u64 _unsupported_submeshes = 0u;
        u64 _skipped_instances = 0u;
    };

    struct SurfelSceneGeometry
    {
        std::vector<SurfaceTriangle> _triangles;
        SurfelSceneGeometryStats _stats;
        std::string _error;
        bool _success = false;
    };

    // Owner-thread/synchronized scene snapshot only. Reads CPU mesh geometry, never creates GPU resources.
    // Opaque, enabled static mesh instances; winding determines the one-sided world-space geometric normal.
    AILU_API SurfelSceneGeometry ExtractStaticSurfelTriangles(const SceneManagement::Scene &scene, u32 max_triangles = 262144u);
}
