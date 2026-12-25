#pragma once
#include "Assets/AssetRef.h"
#include "Render/Texture.h"
#include "Render/Features/RenderFeature.h"
#include "Framework/Core/Containers/Map.h"
namespace Ailu::Render
{
    // Independent atmosphere; no weather/noise dependency. Per-view transport resources.
    class AtmosphereTransportPass final : public RenderPass
    {
    public:
        AtmosphereTransportPass();
        bool Prepare();
        void OnRecordRenderGraph(RDG::RenderGraph&, RenderPassContext&) override;
    private:
        AssetRef<ComputeShader> _compute;
        Ref<Material> _compose;
        Ref<Texture3D> _l, _t, _empty_fog;
        bool _written = false;
    };
    class AtmosphereTransport final : public RenderFeature
    {
    public:
        AtmosphereTransport() : RenderFeature("AtmosphereTransport") {}
        bool SupportsView(const ResolvedRenderViewConfig&) const override;
        void AddRenderPasses(Renderer&, const RenderPassContext&, const ResolvedRenderViewConfig&) override;
    private:
        struct Entry { Scope<AtmosphereTransportPass> _pass; u64 _frame = 0; };
        HashMap<u64, Entry> _views;
    };

}
