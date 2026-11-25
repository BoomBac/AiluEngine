//
// Created by 22292 on 2024/11/13.
//

#ifndef AILU_VOXELGI_H
#define AILU_VOXELGI_H

#include "Assets/AssetRef.h"
#include "../Buffer.h"
#include "../RenderingData.h"
#include "RenderFeature.h"

namespace Ailu::Render
{
    class VoxelGI : public RenderFeature
    {
    public:
        VoxelGI();
        ~VoxelGI() final;
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;


    public:
        bool _is_draw_debug_voxel = false;
        VoxelGIData _voxelize_data;

    };
}// namespace Ailu


#endif//AILU_VOXELGI_H
