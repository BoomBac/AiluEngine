#pragma once
#ifndef __SPRITE_RENDER_FEATURE_H__
#define __SPRITE_RENDER_FEATURE_H__

#include "Render/Features/RenderFeature.h"
#include "SpriteRenderPass.h"

namespace Ailu::Render
{
    class AILU_API SpriteRenderFeature : public RenderFeature
    {
    public:
        SpriteRenderFeature();
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;

        void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                             const ResolvedRenderViewConfig &view_config) override;

    private:
        Scope<SpriteRenderPass> _sprite_render_pass;
    };
}// namespace Ailu::Render

#endif// !__SPRITE_RENDER_FEATURE_H__
