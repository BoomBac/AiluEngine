#include "Render/Features/PostprocessStack.h"
#include "Render/ShaderInterop.h"

#include "Render/RenderingData.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Material.h"
#include "Render/Camera.h"
#include "Render/Buffer.h"
#include "Render/Shader.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace Ailu::Render
{
    PostprocessStack::PostprocessStack() : RenderPass("PostprocessStack")
    {
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforePostprocess) + 25u);
    }

    RenderTexture *PostprocessStack::GetPreExposureTexture(const Camera &camera, u64 view_id, u64 frame_index) const
    {
        return _auto_exposure.GetPreExposureTexture(camera, view_id, frame_index);
    }

    RenderTexture *PostprocessStack::GetPreviousPreExposureTexture(const Camera &camera, u64 view_id, u64 frame_index) const
    {
        return _auto_exposure.GetPreviousPreExposureTexture(camera, view_id, frame_index);
    }

    RenderTexture *PostprocessStack::GetSunVisibilityTexture(const Camera &camera) const
    {
        return _sun_visibility.GetOutput(camera);
    }

    RDG::RGHandle PostprocessStack::RecordScreenGlare(RDG::RenderGraph &graph, RDG::RGHandle clean_color,
        RDG::RGHandle composed_color, const RenderPassContext &data, const ScreenGlareSettings &settings)
    {
        const auto finite = [](f32 value, f32 fallback, f32 lo, f32 hi)
        {
            return std::clamp(std::isfinite(value) ? value : fallback, lo, hi);
        };
        const f32 intensity = finite(settings._intensity, 1.0f, 0.0f, 4.0f);
        const f32 regular = finite(settings._regular, 0.14f, 0.0f, 2.0f);
        const f32 reversed = finite(settings._reversed, 0.19f, 0.0f, 2.0f);
        const f32 warped = finite(settings._warped, 0.15f, 0.0f, 2.0f);
        f32 star = finite(settings._star, 0.455f, 0.0f, 1.0f) * intensity;
        f32 halo = finite(settings._wide_halo, 0.195f, 0.0f, 1.0f) * intensity;
        const f32 streak = finite(settings._streak, 0.15f, 0.0f, 2.0f) * intensity;
        if (settings._redistribute_star_halo && star + halo > 1.0f)
        {
            const f32 sum = star + halo;
            star /= sum;
            halo /= sum;
        }
        const bool ghosts = (regular + reversed + warped) * intensity > 0.0f;
        if (intensity <= 0.0f || (!ghosts && star + halo + streak <= 0.0f))
            return composed_color;
        if (_screen_glare_shader == nullptr)
        {
            _screen_glare_shader = AssetSystem::Get().LoadSnapshot<Shader>(
                "Shaders/hlsl/PostProcess/screen_hdr_glare.alasset");
            if (_screen_glare_shader == nullptr)
            {
                static bool logged_missing = false;
                if (!logged_missing) { LOG_WARNING("ScreenGlare shader load failed"); logged_missing = true; }
                return composed_color;
            }
        }

        const auto full = graph.GetTextureCreateDesc(composed_color)._key._resource._extent;
        const u32 width = std::max(1u, (full._width + 3u) / 4u);
        const u32 height = std::max(1u, (full._height + 3u) / 4u);
        const f32 inv_w = 1.0f / static_cast<f32>(width);
        const f32 inv_h = 1.0f / static_cast<f32>(height);
        const f32 inv_fw = 1.0f / static_cast<f32>(full._width);
        const f32 inv_fh = 1.0f / static_cast<f32>(full._height);
        const RDG::RGHandle pre_exposure = data._rg_handles._pre_exposure_ev;
        using Inputs = std::array<RDG::RGHandle, 6>;
        using Params = std::array<Vector4f, 6>;
        const Params defaults{
            Vector4f(inv_w, inv_h, inv_fw, inv_fh),
            Vector4f(finite(settings._threshold_scene, 0.01562f, 0.0f, 100.0f),
                     finite(settings._knee_scene, 0.01171f, 1e-6f, 100.0f), 0.0f, 0.0f),
            Vector4f(regular * intensity, reversed * intensity, warped * intensity,
                     static_cast<f32>(std::clamp(settings._ghost_count, 1, 6))),
            Vector4f(finite(settings._ghost_start, 0.55f, 0.1f, 3.0f), finite(settings._ghost_exponent, 0.7f, 0.1f, 2.0f),
                     finite(settings._ghost_dimmer, 0.6f, 0.0f, 1.0f), finite(settings._vignette, 0.65f, 0.0f, 1.0f)),
            Vector4f(finite(settings._warp_x, 1.2f, 0.1f, 4.0f), finite(settings._warp_y, 0.9f, 0.1f, 4.0f),
                     finite(settings._chromatic, 0.0045f, 0.0f, 0.05f), 0.0f),
            Vector4f(star, halo, streak, settings._redistribute_star_halo ? 1.0f : 0.0f)
        };
        u32 material_index = 0u;
        const auto record = [&](const String &name, u16 pass, const Inputs &inputs, const Params &params, bool full_size)
        {
            if (material_index >= _screen_glare_materials.size())
                _screen_glare_materials.emplace_back(MakeRef<Material>(_screen_glare_shader.get(), std::format("ScreenGlareMaterial_{}", material_index)));
            const auto material = _screen_glare_materials[material_index++];
            TextureDesc desc(full_size ? full._width : width, full_size ? full._height : height, ERenderTargetFormat::kDefaultHDR);
            desc._is_color_target = true;
            desc._load = ELoadStoreAction::kNotCare;
            const auto output = graph.CreateResource(desc, name);
            graph.AddPass(name, RDG::PassDesc(), [inputs, output, pre_exposure, pass](RDG::RenderGraphBuilder &builder)
            {
                for (const auto &input : inputs)
                {
                    if (input.IsValid())
                        builder.Read(input);
                }
                if ((pass == 0u || pass == 4u) && pre_exposure.IsValid())
                    builder.Read(pre_exposure);
                (void) builder.Write(output);
            }, [material, inputs, params, name, pass](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                cmd->SetRenderTarget(graph.GetTexture(name));
                for (u32 i = 0; i < params.size(); ++i)
                    material->SetVector(std::format("_GlareParams{}", i), params[i]);
                static const char *sNames[]{"_SourceTex", "_InputA", "_InputB", "_InputC", "_InputD", "_InputE"};
                for (u32 i = 0; i < inputs.size(); ++i)
                {
                    if (inputs[i].IsValid())
                        material->SetTexture(sNames[i], graph.Resolve<Texture>(inputs[i]));
                }
                cmd->DrawFullScreenQuad(material.get(), pass);
            });
            return graph.GetTexture(name);
        };
        const auto q = record("ScreenGlarePrefilter", 0u, Inputs{clean_color}, defaults, false);
        RDG::RGHandle ghost = q, star_a = q, star_b = q, streak_tex = q, halo_tex = q;
        const auto filter = [&](const String &name, RDG::RGHandle input, f32 dx, f32 dy, f32 decay, f32 mode)
        {
            Params params = defaults;
            params[1] = Vector4f(dx, dy, decay, mode);
            return record(name, 1u, Inputs{input}, params, false);
        };
        if (ghosts)
        {
            const auto blur_x = filter("ScreenGlareGhostPrefilterX", q, inv_w, 0.0f, 0.0f, 1.0f);
            const auto blur = filter("ScreenGlareGhostPrefilterY", blur_x, 0.0f, inv_h, 0.0f, 1.0f);
            ghost = record("ScreenGlareGhosts", 2u, Inputs{blur}, defaults, false);
        }
        if (star > 0.0f)
        {
            const f32 angle = finite(settings._star_angle, 35.0f, -180.0f, 180.0f) * 0.01745329252f;
            const f32 half_life = finite(settings._star_half_life_px, 24.0f, 1.0f, 128.0f);
            const i32 rounds = std::clamp(settings._star_rounds, 1, 3);
            star_a = q;
            star_b = q;
            for (i32 round = 0; round < rounds; ++round)
            {
                const f32 step = std::pow(4.0f, static_cast<f32>(round));
                const f32 decay = std::exp2(-4.0f * step / half_life);
                star_a = filter(std::format("ScreenGlareStarA_{}", round), star_a,
                    std::cos(angle) * inv_w * step, std::sin(angle) * inv_h * step, decay, 0.0f);
                star_b = filter(std::format("ScreenGlareStarB_{}", round), star_b,
                    -std::sin(angle) * inv_w * step, std::cos(angle) * inv_h * step, decay, 0.0f);
            }
        }
        if (streak > 0.0f)
        {
            const f32 angle = finite(settings._streak_angle, 0.0f, -180.0f, 180.0f) * 0.01745329252f;
            const f32 half_life = finite(settings._streak_length_px, 24.0f, 1.0f, 128.0f);
            streak_tex = q;
            for (i32 round = 0; round < 3; ++round)
            {
                const f32 step = std::pow(4.0f, static_cast<f32>(round));
                streak_tex = filter(std::format("ScreenGlareStreak_{}", round), streak_tex,
                    std::cos(angle) * inv_w * step, std::sin(angle) * inv_h * step, std::exp2(-4.0f * step / half_life), 0.0f);
            }
        }
        if (halo > 0.0f)
        {
            const f32 scale = finite(settings._halo_radius_px, 40.0f, 1.0f, 200.0f) / 12.0f;
            halo_tex = q;
            f32 step = std::min(1.0f, scale);
            for (u32 round = 0u; ; ++round)
            {
                const auto x = filter(std::format("ScreenGlareHaloX_{}", round), halo_tex, inv_w * step, 0.0f, 0.0f, 1.0f);
                halo_tex = filter(std::format("ScreenGlareHaloY_{}", round), x, 0.0f, inv_h * step, 0.0f, 1.0f);
                if (step >= scale)
                    break;
                step = std::min(step * 2.0f, scale);
            }
        }
        const auto layer = record("ScreenGlareLayer", 3u, Inputs{ghost, star_a, star_b, streak_tex, halo_tex}, defaults, false);
        return record("ScreenGlareCompose", 4u, Inputs{composed_color, layer, clean_color}, defaults, true);
    }

    void PostprocessStack::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        const PostprocessSettings &settings = rendering_data._view._postprocess_settings;
        RDG::RGHandle color = rendering_data._rg_handles._upscaled_color.IsValid()
            ? rendering_data._rg_handles._upscaled_color
            : rendering_data._rg_handles._taa_color.IsValid()
                ? rendering_data._rg_handles._taa_color
                : rendering_data._rg_handles._color_tex.IsValid()
                    ? rendering_data._rg_handles._color_tex
                    : rendering_data._rg_handles._color_target;
        RDG::RGHandle exposure_ev{};
        RDG::RGHandle clean_glare_color = color;
        f32 scalar_exposure = settings._tone_mapping._exposure;
        const Camera *camera = rendering_data._view._camera;
        if (camera != nullptr && camera->_postprocess_enabled)
        {
            const PhysicalCameraSettings &camera_settings = camera->PhysicalSettings();
            switch (camera_settings._exposure_mode)
            {
            case EExposureMode::kManualPhysical:
                scalar_exposure = camera->ComputeExposureMultiplier() *
                                   ResolveSceneLuminanceToCdM2(settings._auto_exposure);
                break;
            case EExposureMode::kAuto:
            case EExposureMode::kAperturePriority:
            case EExposureMode::kShutterPriority:
            case EExposureMode::kAutoISO:
                exposure_ev = _auto_exposure.Record(graph, color, rendering_data, *camera, settings._auto_exposure);
                break;
            case EExposureMode::kLegacyManual:
            default:
                break;
            }

            if (settings._depth_of_field._enabled)
                color = _depth_of_field.Record(graph, color, rendering_data._rg_handles._depth_tex, *camera,
                                               settings._depth_of_field);
            clean_glare_color = color;
            _sun_visibility.Record(graph, rendering_data);
            if (settings._lens_flare._enabled)
                color = _lens_flare.Record(graph, color, _sun_visibility.GetOutput(), rendering_data,
                                           settings._lens_flare);
        }
        if (settings._bloom._enabled)
            color = _bloom.Record(graph, color, rendering_data, settings._bloom);
        if (camera != nullptr && camera->_postprocess_enabled && settings._screen_glare._enabled)
            color = RecordScreenGlare(graph, clean_glare_color, color, rendering_data, settings._screen_glare);
        // Exposure is shared by all view transforms, including the uncompressed None mode.
        color = _tone_mapping.Record(graph, color, rendering_data, settings._tone_mapping, settings._color_grading, exposure_ev,
                                     scalar_exposure);
        // 只登记后处理链的最终输出，不改写 _color_target：注册在 PostprocessStack 之前的 Pass 会在
        // 录制阶段读取 _color_target，改写它会让这些 Pass 绑定到后处理资源上。
        rendering_data._rg_handles._final_color = color;
        const auto color_request = graph.GetTextureCreateDesc(color);
        const auto &color_desc = color_request._key._resource;
        const RDG::RGHandle scene_depth = rendering_data._rg_handles._depth_target;
        const auto depth_request = graph.GetTextureCreateDesc(scene_depth);
        const auto &depth_desc = depth_request._key._resource;
        if (color_desc._extent._width != depth_desc._extent._width || color_desc._extent._height != depth_desc._extent._height)
        {
            if (_overlay_depth_material == nullptr)
            {
                _overlay_depth_shader = Shader::Create(AssetSystem::GetResSysPath(
                    "Shaders/hlsl/postprocess_overlay_depth.hlsl"));
                if (!_overlay_depth_shader->Compile())
                    return;
                _overlay_depth_material = MakeRef<Material>(_overlay_depth_shader.get(), "PostprocessOverlayDepth");
            }
            TextureCreateDesc desc{};
            auto &physical = desc._key._resource;
            physical._extent = {color_desc._extent._width, color_desc._extent._height, 1u};
            physical._format = depth_desc._format;
            physical._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination |
                RHI::ETextureUsage::kDepthStencilAttachment;
            desc._lease._is_srgb = RHI::GetFormatInfo(physical._format)._is_srgb;
            desc._lease._attachment._load = ELoadStoreAction::kNotCare;
            const RDG::RGHandle overlay_depth = graph.CreateResource(desc, "PostprocessOverlayDepth");
            bool stable_overlay_depth = camera != nullptr && camera->_is_scene_camera && camera->IsTemporalUpscalingActive() &&
                                        rendering_data._view._cull_results != nullptr && rendering_data._view._p_per_camera_cbuf != nullptr &&
                                        rendering_data._scene_data._scene_primitive_buffer != nullptr;
            const auto get_overlay_depth_pass = [](Material *material) -> i16
            {
                auto *shader = material != nullptr ? material->GetActiveShader() : nullptr;
                if (shader == nullptr || shader->PassCount() == 0u)
                    return -1;
                const i16 depth_pass = shader->FindPass("DepthOnly");
                if (depth_pass >= 0 && shader->PipelineDepthStencilState(depth_pass)._b_depth_write)
                    return depth_pass;
                // The opaque GBuffer pass preserves custom vertex deformation/clip when no depth pass exists.
                // Its color outputs are intentionally discarded by the depth-only target binding.
                return shader->PipelineDepthStencilState(0u)._b_depth_write ? 0 : -1;
            };
            if (stable_overlay_depth)
            {
                for (const auto &[queue, objects] : *rendering_data._view._cull_results)
                {
                    if (queue >= Shader::kRenderQueueTransparent)
                        continue;
                    for (const auto &object : objects)
                        if (get_overlay_depth_pass(object._material) < 0)
                            stable_overlay_depth = false;
                }
            }
            graph.AddPass("PostprocessOverlayDepth", RDG::PassDesc(),
                [scene_depth, overlay_depth, stable_overlay_depth, &graph, &rendering_data](RDG::RenderGraphBuilder &builder)
                {
                    if (stable_overlay_depth)
                    {
                        builder.Read(builder.Import(rendering_data._scene_data._scene_primitive_buffer));
                        if (rendering_data._rg_handles._environment_sh.IsValid())
                            builder.Read(rendering_data._rg_handles._environment_sh);
                    }
                    else
                        builder.Read(scene_depth);
                    (void) builder.Write(overlay_depth, EResourceUsage::kDSV);
                }, [this, scene_depth, overlay_depth, stable_overlay_depth, get_overlay_depth_pass]
                (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                {
                    auto *depth = graph.Resolve<RenderTexture>(overlay_depth);
                    cmd->SetRenderTarget(static_cast<RenderTexture *>(nullptr), depth);
                    if (stable_overlay_depth)
                    {
                        // Re-rasterize the existing depth passes at presentation resolution. Sampling jittered low-res
                        // silhouettes cannot provide stable occlusion for the no-jitter grid and gizmos.
                        CBufferPerCameraData stable_camera = *ConstantBuffer::As<CBufferPerCameraData>(data._view._p_per_camera_cbuf);
                        stable_camera._MatrixP = data._view._camera->GetProjNoJitter();
                        stable_camera._MatrixVP = stable_camera._MatrixVP_NoJitter;
                        stable_camera._MatrixIVP = MatrixInverse(stable_camera._MatrixVP);
                        stable_camera._matrix_jitter_x = stable_camera._matrix_jitter_y = 0.0f;
                        stable_camera._uv_jitter_x = stable_camera._uv_jitter_y = 0.0f;
                        stable_camera._ScreenParams = Vector4f(1.0f / depth->Width(), 1.0f / depth->Height(), depth->Width(), depth->Height());
                        cmd->SetViewport(Rect(0, 0, depth->Width(), depth->Height()));
                        cmd->SetScissorRect(Rect(0, 0, depth->Width(), depth->Height()));
                        cmd->ClearRenderTarget(kZFar, 0u);
                        cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &stable_camera, sizeof(stable_camera));
                        for (const auto &[queue, objects] : *data._view._cull_results)
                        {
                            if (queue >= Shader::kRenderQueueTransparent)
                                continue;
                            for (const auto &object : objects)
                            {
                                const i16 pass = get_overlay_depth_pass(object._material);
                                cmd->DrawSceneMesh(object._vertex_buffer, object._index_buffer, object._material,
                                                   object._submesh_index, static_cast<u16>(pass),
                                                   CBufferPrimitiveDrawData{object._primitive_index}, 1u);
                            }
                        }
                        cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, data._view._p_per_camera_cbuf);
                        return;
                    }
                    cmd->SetGlobalTexture("_BlitSourceTex", graph.Resolve<Texture>(scene_depth));
                    cmd->DrawFullScreenQuad(_overlay_depth_material.get(), 0u);
                });
            rendering_data._rg_handles._final_depth = graph.GetTexture("PostprocessOverlayDepth");
        }
    }
}
