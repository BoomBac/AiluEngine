#pragma once
#ifndef __WATER_RENDER_FEATURE_H__
#define __WATER_RENDER_FEATURE_H__

#include "Render/Water/WaterRenderPass.h"

namespace Ailu::Render
{
    class AILU_API WaterRenderFeature : public RenderFeature
    {
    public:
        WaterRenderFeature();
        ~WaterRenderFeature() override = default;
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                             const ResolvedRenderViewConfig &view_config) override;

    private:
        Scope<WaterRenderPass> _pass;
    };
}// namespace Ailu::Render

#endif// __WATER_RENDER_FEATURE_H__
