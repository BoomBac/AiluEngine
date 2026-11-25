#include "Render/Features/VoxelGI.h"

namespace Ailu::Render
{
    VoxelGI::VoxelGI() : RenderFeature("VoxelGI")
    {
        _voxelize_data._grid_num = {32, 32, 32};
    }

    VoxelGI::~VoxelGI() = default;

    bool VoxelGI::SupportsView(const ResolvedRenderViewConfig &) const
    {
        // This prototype had no OnRecordRenderGraph implementation and produced no Graph-only view output.
        return false;
    }
}
