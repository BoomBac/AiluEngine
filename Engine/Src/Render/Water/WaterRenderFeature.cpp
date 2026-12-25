#include "Render/Water/WaterRenderFeature.h"
#include "Render/Renderer.h"
#include "Render/RenderingData.h"

namespace Ailu::Render
{
    WaterRenderFeature::WaterRenderFeature()
        : RenderFeature("WaterRenderFeature"), _pass(MakeScope<WaterRenderPass>())
    {
    }

    bool WaterRenderFeature::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._purpose == ERenderPurpose::kCamera && view_config._path != ERenderPath::kForward;
    }

    void WaterRenderFeature::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                             const ResolvedRenderViewConfig &)
    {
        if (!IsActive() || rendering_data._scene_data._waters == nullptr || rendering_data._scene_data._waters->empty())
            return;
        if (rendering_data._view._camera == nullptr)
            return;
        renderer.EnqueuePass(_pass.get());
    }
}// namespace Ailu::Render
