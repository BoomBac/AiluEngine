#pragma once
#ifndef __POSTPROCESS_STACK_H__
#define __POSTPROCESS_STACK_H__

#include "Render/Features/BloomPass.h"
#include "Render/Features/DepthOfFieldPass.h"
#include "Render/Features/AutoExposurePass.h"
#include "Render/Features/LensFlarePass.h"
#include "Render/Features/RenderFeature.h"
#include "Render/Features/SunVisibilityPass.h"
#include "Render/Features/ToneMappingPass.h"

namespace Ailu::Render
{
    class Camera;

    class AILU_API PostprocessStack final : public RenderPass
    {
    public:
        PostprocessStack();

        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
        RenderTexture *GetPreExposureTexture(const Camera &camera, u64 view_id, u64 frame_index) const;
        RenderTexture *GetPreviousPreExposureTexture(const Camera &camera, u64 view_id, u64 frame_index) const;
        RenderTexture *GetSunVisibilityTexture(const Camera &camera) const;

    private:
        AutoExposurePass _auto_exposure;
        DepthOfFieldPass _depth_of_field;
        SunVisibilityPass _sun_visibility;
        LensFlarePass _lens_flare;
        // Independent glare records transient targets and uses no persistent history.
        RDG::RGHandle RecordScreenGlare(RDG::RenderGraph &graph, RDG::RGHandle clean_color,
            RDG::RGHandle composed_color, const RenderPassContext &data, const ScreenGlareSettings &settings);
        Ref<Shader> _screen_glare_shader;
        Vector<Ref<Material>> _screen_glare_materials;
        BloomPass _bloom;
        ToneMappingPass _tone_mapping;
        Ref<Shader> _overlay_depth_shader;
        Ref<Material> _overlay_depth_material;
    };
}

#endif // __POSTPROCESS_STACK_H__
