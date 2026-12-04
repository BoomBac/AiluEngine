#pragma once
#include "Render/Vfx/VfxRenderPass.h"
namespace Ailu::Render
{
    class AILU_API VfxRenderFeature : public RenderFeature
    {
    public:
        VfxRenderFeature();
        VfxRenderDiagnostics Diagnostics() const { return _pass ? _pass->Diagnostics() : VfxRenderDiagnostics{}; }
        bool SupportsView(const ResolvedRenderViewConfig &config) const override;
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &data, const ResolvedRenderViewConfig &config) override;

    private:
        Scope<VfxRenderPass> _pass;
    };
}// namespace Ailu::Render
