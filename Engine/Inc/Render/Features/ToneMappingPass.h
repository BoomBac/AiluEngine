#pragma once
#ifndef __TONE_MAPPING_PASS_H__
#define __TONE_MAPPING_PASS_H__

#include "Assets/AssetRef.h"
#include "Render/PostprocessSettings.h"
#include "Render/RenderGraph/RenderGraphFwd.h"

namespace Ailu::Render
{
    struct RenderPassContext;
    class Shader;
    class Material;
    class Texture2D;

    class ToneMappingPass
    {
    public:
        ToneMappingPass();

        RDG::RGHandle Record(RDG::RenderGraph &graph, RDG::RGHandle source, const RenderPassContext &rendering_data,
                             const ToneMappingSettings &settings, const ColorGradingSettings &color_grading,
                             RDG::RGHandle exposure_ev, f32 scalar_exposure);

    private:
        AssetRef<Shader> _shader;
        Ref<Material> _material;
        AssetRef<Texture2D> _filmic_desat;
        AssetRef<Texture2D> _filmic_curve;
    };
}

#endif // __TONE_MAPPING_PASS_H__
