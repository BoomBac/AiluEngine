#include "Render/Vfx/VfxRenderFeature.h"
#include "Render/Renderer.h"
#include "Render/RenderingData.h"
namespace Ailu::Render
{
    VfxRenderFeature::VfxRenderFeature() : RenderFeature("VfxRenderFeature"), _pass(MakeScope<VfxRenderPass>()) {}
    bool VfxRenderFeature::SupportsView(const ResolvedRenderViewConfig &config) const
    {
        return config._purpose == ERenderPurpose::kCamera && config._path != ERenderPath::kForward;
    }
    void VfxRenderFeature::AddRenderPasses(Renderer &renderer, const RenderPassContext &data, const ResolvedRenderViewConfig &)
    {
        if (IsActive() && data._scene_data._scene && data._view._camera) renderer.EnqueuePass(_pass.get());
    }
}// namespace Ailu::Render
