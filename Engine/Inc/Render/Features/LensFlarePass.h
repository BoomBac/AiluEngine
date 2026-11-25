#pragma once
#ifndef __LENS_FLARE_PASS_H__
#define __LENS_FLARE_PASS_H__

#include "Assets/AssetRef.h"
#include "Render/PostprocessSettings.h"
#include "Render/RenderGraph/RenderGraphFwd.h"

namespace Ailu::Render
{
    class GPUBuffer;
    class Material;
    class Shader;
    struct RenderPassContext;

    class LensFlarePass
    {
    public:
        LensFlarePass();

        RDG::RGHandle Record(RDG::RenderGraph &graph, RDG::RGHandle source, RDG::RGHandle visibility,
                             const RenderPassContext &rendering_data, const LensFlareSettings &settings);

    private:
        AssetRef<Shader> _shader;
        Ref<Material> _material;
        Ref<GPUBuffer> _element_buffer;
    };
}

#endif // __LENS_FLARE_PASS_H__
