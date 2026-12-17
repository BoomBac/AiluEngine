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
            _sun_visibility.Record(graph, rendering_data);
            if (settings._lens_flare._enabled)
                color = _lens_flare.Record(graph, color, _sun_visibility.GetOutput(), rendering_data,
                                           settings._lens_flare);
        }
        if (settings._bloom._enabled)
            color = _bloom.Record(graph, color, rendering_data, settings._bloom);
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
