#include "Render/Features/ToneMappingPass.h"

#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"

namespace Ailu::Render
{
    ToneMappingPass::ToneMappingPass()
    {
        _shader = AssetSystem::Get().Load<Shader>("Shaders/hlsl/PostProcess/tone_mapping.alasset");
        const auto shader_snapshot = _shader.Get();
        if (_shader != nullptr)
            shader_snapshot->Compile();
        _material = MakeRef<Material>(shader_snapshot.get(), "ToneMapping");
    }

    RDG::RGHandle ToneMappingPass::Record(RDG::RenderGraph &graph, RDG::RGHandle source,
                                          const RenderPassContext &rendering_data,
                                          const ToneMappingSettings &settings, RDG::RGHandle exposure_ev,
                                          f32 scalar_exposure)
    {
        const auto source_request = graph.GetTextureCreateDesc(source);
        const auto &source_desc = source_request._key._resource;
        const RDG::RGHandle pre_exposure_ev = rendering_data._rg_handles._pre_exposure_ev;
        TextureCreateDesc desc{};
        auto &physical = desc._key._resource;
        physical._extent = {source_desc._extent._width, source_desc._extent._height, 1u};
        physical._format = RHI::EPixelFormat::kR11G11B10Float;
        physical._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination |
            RHI::ETextureUsage::kColorAttachment;
        desc._lease._is_srgb = RHI::GetFormatInfo(physical._format)._is_srgb;
        desc._lease._attachment._load = ELoadStoreAction::kNotCare;
        const RDG::RGHandle output = graph.CreateResource(desc, "ToneMappedColor");
        graph.AddPass("ToneMapping", RDG::PassDesc(), [source, output, exposure_ev, pre_exposure_ev]
                      (RDG::RenderGraphBuilder &builder)
        {
            builder.Read(source, EResourceUsage::kReadSRV);
            if (exposure_ev.IsValid())
                builder.Read(exposure_ev, EResourceUsage::kReadSRV);
            if (pre_exposure_ev.IsValid())
                builder.Read(pre_exposure_ev, EResourceUsage::kReadSRV);
            (void) builder.Write(output);
        }, [this, source, output, exposure_ev, settings, scalar_exposure]
           (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->SetRenderTarget(graph.GetTexture("ToneMappedColor"));
            _material->SetFloat("_Exposure", scalar_exposure);
            _material->SetFloat("_Gamma", settings._gamma);
            _material->SetInt("_ToneMappingMode", static_cast<i32>(settings._mode));
            _material->SetInt("_UseAutoExposureEV", exposure_ev.IsValid() ? 1 : 0);
            _material->SetTexture("_SourceTex", graph.Resolve<Texture>(source));
            _material->SetTexture("_AutoExposureEVTex", exposure_ev.IsValid()
                ? graph.Resolve<Texture>(exposure_ev) : graph.Resolve<Texture>(source));
            cmd->DrawFullScreenQuad(_material.get(), 0);
        });
        return graph.GetTexture("ToneMappedColor");
    }
}
