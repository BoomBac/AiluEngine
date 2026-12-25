#pragma once
#ifndef __WATER_RENDER_PASS_H__
#define __WATER_RENDER_PASS_H__

#include "Framework/Core/Containers/Vector.h"
#include "Render/Features/RenderFeature.h"

namespace Ailu::Render
{
    class CommandBuffer;

    class AILU_API WaterRenderPass : public RenderPass
    {
    public:
        WaterRenderPass();
        ~WaterRenderPass() override = default;
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

    private:
        bool EnsureResources();
        void BindWaterTextures(CommandBuffer *cmd) const;
        Material *AcquireInstanceMaterial(u32 index);

        Ref<Shader> _shader;
        Ref<Material> _base_material;
        Vector<Ref<Material>> _instance_materials;
        Ref<Texture2D> _brdf_lut;
        Ref<Texture2D> _water_normal_map;
        Ref<Texture2D> _water_foam_map;
        Ref<Texture2D> _water_caustics_map;
        Ref<RenderTexture> _dummy_main_light_shadow_map;
        bool _water_texture_fallback_warned = false;
    };
}// namespace Ailu::Render

#endif// __WATER_RENDER_PASS_H__
