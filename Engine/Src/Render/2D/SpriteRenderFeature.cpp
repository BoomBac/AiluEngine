#include "Render/2D/SpriteRenderFeature.h"
#include "Render/Renderer.h"
#include "pch.h"

namespace Ailu::Render
{
    SpriteRenderFeature::SpriteRenderFeature()
        : RenderFeature("SpriteRenderFeature")
    {
        _sprite_render_pass = MakeScope<SpriteRenderPass>();
    }

    bool SpriteRenderFeature::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._purpose == ERenderPurpose::kCamera && view_config._path != ERenderPath::kForward;
    }

    void SpriteRenderFeature::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                              const ResolvedRenderViewConfig &)
    {
        if (!IsActive() || !rendering_data._scene_data._scene || !rendering_data._view._camera)
            return;

        renderer.EnqueuePass(_sprite_render_pass.get());
    }

}// namespace Ailu::Render
