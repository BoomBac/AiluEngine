#include "Render/Features/ToneMappingPass.h"

#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace Ailu::Render
{
    namespace
    {
        f32 GradingValue(f32 value, f32 neutral, f32 minimum, f32 maximum)
        {
            return std::isfinite(value) ? std::clamp(value, minimum, maximum) : neutral;
        }

        Vector4f GradingVector(const Vector3f &value, f32 neutral, f32 minimum, f32 maximum)
        {
            return Vector4f(GradingValue(value.x, neutral, minimum, maximum), GradingValue(value.y, neutral, minimum, maximum),
                            GradingValue(value.z, neutral, minimum, maximum), 0.0f);
        }

        Vector4f GradingWhiteBalance(const ColorGradingSettings &settings)
        {
            const f32 temperature = GradingValue(settings._temperature, 0.0f, -100.0f, 100.0f);
            const f32 tint = GradingValue(settings._tint, 0.0f, -100.0f, 100.0f);
            if (!settings._enabled || (temperature == 0.0f && tint == 0.0f))
                return Vector4f(1.0f, 1.0f, 1.0f, 0.0f);

            // Artistic white shift around D65: positive temperature warms, positive tint moves towards magenta.
            // Follow the daylight-locus slope locally, preserving the exact D65 anchor (not a Kelvin calibration).
            constexpr f32 kWhiteX = 0.3127f;
            constexpr f32 kWhiteY = 0.3290f;
            const auto daylight_y = [](f32 x) { return 2.87f * x - 3.0f * x * x - 0.27509507f; };
            const f32 x = kWhiteX + temperature * 0.0005f;
            const f32 y = kWhiteY + daylight_y(x) - daylight_y(kWhiteX) - tint * 0.0003f;
            const auto white_lms = [](f32 white_x, f32 white_y)
            {
                const f32 xyz_x = white_x / white_y;
                const f32 xyz_z = (1.0f - white_x - white_y) / white_y;
                // Linear Bradford cone transform, XYZ with Y=1. See color_grading.hlsli for the RGB matrices.
                return Vector3f(0.8951f * xyz_x + 0.2664f - 0.1614f * xyz_z,
                                -0.7502f * xyz_x + 1.7135f + 0.0367f * xyz_z,
                                0.0389f * xyz_x - 0.0685f + 1.0296f * xyz_z);
            };
            const Vector3f source = white_lms(kWhiteX, kWhiteY);
            const Vector3f target = white_lms(x, y);
            // D65 -> artist white, rather than an illuminant-removal camera correction. Calculated once per draw.
            return Vector4f(target.x / source.x, target.y / source.y, target.z / source.z, 1.0f);
        }
    }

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
                                          const ToneMappingSettings &settings, const ColorGradingSettings &color_grading, RDG::RGHandle exposure_ev,
                                          f32 scalar_exposure)
    {
        if (settings._mode == EToneMappingMode::kFilmic && (!_filmic_desat || !_filmic_curve))
        {
            // Fixed Blender OCIO data; no runtime OCIO dependency or per-source texture processing.
            _filmic_desat = AssetSystem::Get().Load<Texture2D>("engine://Textures/Filmic/filmic_desat.alasset");
            _filmic_curve = AssetSystem::Get().Load<Texture2D>("engine://Textures/Filmic/filmic_curve.alasset");
            if (!_filmic_desat || !_filmic_curve)
                throw std::runtime_error("Filmic display LUT assets are unavailable");
        }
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
        const auto filmic_desat = _filmic_desat.Get();
        const auto filmic_curve = _filmic_curve.Get();
        const auto desat_handle = filmic_desat ? graph.Import(filmic_desat.get()) : RDG::RGHandle{};
        const auto curve_handle = filmic_curve ? graph.Import(filmic_curve.get()) : RDG::RGHandle{};
        graph.AddPass("ToneMapping", RDG::PassDesc(), [source, output, exposure_ev, pre_exposure_ev, desat_handle, curve_handle]
                      (RDG::RenderGraphBuilder &builder)
        {
            builder.Read(source, EResourceUsage::kReadSRV);
            if (exposure_ev.IsValid())
                builder.Read(exposure_ev, EResourceUsage::kReadSRV);
            if (pre_exposure_ev.IsValid())
                builder.Read(pre_exposure_ev, EResourceUsage::kReadSRV);
            if (desat_handle.IsValid())
                builder.Read(desat_handle);
            if (curve_handle.IsValid())
                builder.Read(curve_handle);
            (void) builder.Write(output);
        }, [this, source, output, exposure_ev, settings, color_grading, scalar_exposure, filmic_desat, filmic_curve]
           (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->SetRenderTarget(graph.GetTexture("ToneMappedColor"));
            _material->SetFloat("_Exposure", scalar_exposure);
            _material->SetFloat("_Gamma", settings._gamma);
            _material->SetInt("_ToneMappingMode", static_cast<i32>(settings._mode));
            _material->SetInt("_UseAutoExposureEV", exposure_ev.IsValid() ? 1 : 0);
            // Copy settings into the graph callback: no borrowed ECS component or Editor state crosses recording.
            _material->SetVector("_GradingWhiteBalance", GradingWhiteBalance(color_grading));
            _material->SetVector("_GradingControls", Vector4f(GradingValue(color_grading._saturation, 1.0f, 0.0f, 2.0f),
                GradingValue(color_grading._contrast, 1.0f, 0.0f, 2.0f), color_grading._enabled ? 1.0f : 0.0f, 0.0f));
            _material->SetVector("_GradingFilter", GradingVector(color_grading._color_filter, 1.0f, 0.0f, 4.0f));
            _material->SetVector("_GradingLift", GradingVector(color_grading._lift, 0.0f, -1.0f, 1.0f));
            _material->SetVector("_GradingGamma", GradingVector(color_grading._gamma, 1.0f, 0.2f, 3.0f));
            _material->SetVector("_GradingGain", GradingVector(color_grading._gain, 1.0f, 0.0f, 4.0f));
            _material->SetTexture("_SourceTex", graph.Resolve<Texture>(source));
            _material->SetTexture("_FilmicDesat", filmic_desat.get());
            _material->SetTexture("_FilmicCurve", filmic_curve.get());
            _material->SetTexture("_AutoExposureEVTex", exposure_ev.IsValid()
                ? graph.Resolve<Texture>(exposure_ev) : graph.Resolve<Texture>(source));
            cmd->DrawFullScreenQuad(_material.get(), 0);
        });
        return graph.GetTexture("ToneMappedColor");
    }
}
