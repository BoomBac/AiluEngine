#include "Render/Features/GpuTerrain.h"
#include "Render/RenderingData.h"

namespace Ailu::Render
{
    GpuTerrain::GpuTerrain() : RenderFeature("GpuTerrain") {}
    GpuTerrain::~GpuTerrain() = default;

    bool GpuTerrain::SupportsView(const ResolvedRenderViewConfig &) const
    {
        // The former command-buffer prototype never participated in the Graph-only renderer.
        // Keep the reflected authoring type and properties; a resource-declared implementation is a separate feature task.
        return false;
    }
}
