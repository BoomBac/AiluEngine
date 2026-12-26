#include "pch.h"

#include "Render/Features/SSR.h"

#include "Framework/Common/AssetSystem.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>

namespace Ailu::Render
{
    namespace
    {
        constexpr f32 kCameraCutDistance = 1.0f;
        constexpr f32 kCameraCutOrientationDot = 0.5f;
        constexpr f32 kProjectionCutFovDegrees = 1.0f;
        constexpr f32 kProjectionCutRelativeRange = 0.1f;
        constexpr u64 kHistoryIdleEvictionFrames = 120u;
    }

    SSRPreparePass::SSRPreparePass() : RenderPass("SSRPrepare")
    {
        _event = ERenderPassEvent::kBeforeDeferedLighting;
    }

    void SSRPreparePass::OnRecordRenderGraph(RDG::RenderGraph &, RenderPassContext &rendering_data)
    {
        rendering_data._rg_handles._ssr_active = true;
    }

    SSRPass::SSRPass() : RenderPass("SSRPass")
    {
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforeTransparent) + 3u);
        _ssr_cs = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/ssr_cs.alasset");
        const auto snapshot = _ssr_cs.Get();
        if (snapshot != nullptr)
        {
            _trace_kernel = snapshot->FindKernel("SSRTrace");
            _spatial_kernel = snapshot->FindKernel("SSRSpatialFilter");
            _upsample_kernel = snapshot->FindKernel("SSRUpsample");
            _temporal_kernel = snapshot->FindKernel("SSRTemporalAccum");
        }
    }

    void SSRPass::EvictIdleHistory(u64 frame_index, u64 camera_hash)
    {
        std::erase_if(_history_infos, [frame_index, camera_hash](const auto &entry)
        {
            const SSRHistoryState &history = entry.second;
            return entry.first != camera_hash && frame_index > history._last_used_frame &&
                   frame_index - history._last_used_frame > kHistoryIdleEvictionFrames;
        });
    }

    void SSRPass::InvalidateCameraHistory(const Camera &camera, u64 frame_index)
    {
        const u64 camera_hash = camera.RuntimeId();
        EvictIdleHistory(frame_index, camera_hash);
        auto it = _history_infos.find(camera_hash);
        if (it == _history_infos.end())
            return;
        it->second._last_used_frame = frame_index;
        it->second._history_valid = false;
    }

    bool SSRPass::PrepareTemporalHistory(const Camera &camera, u64 frame_index, u64 view_id, u32 width, u32 height)
    {
        const u64 camera_hash = camera.RuntimeId();
        EvictIdleHistory(frame_index, camera_hash);

        SSRHistoryState &history = _history_infos[camera_hash];
        history._last_used_frame = frame_index;
        const bool has_rendered = history._has_rendered;
        const u8 exposure_mode = static_cast<u8>(camera.PhysicalSettings()._exposure_mode);
        const bool changed_exposure_mode = has_rendered && history._previous_exposure_mode != exposure_mode;
        const bool changed_dimensions = history._width != width || history._height != height;
        const bool skipped_frame = has_rendered && frame_index != history._last_render_frame + 1u;
        const bool explicit_reset = has_rendered &&
                                    history._camera_reset_revision != camera.GetTemporalHistoryResetRevision();
        const f32 near_delta = std::abs(camera.Near() - history._previous_near);
        const f32 far_delta = std::abs(camera.Far() - history._previous_far);
        const bool projection_discontinuity = has_rendered &&
            (static_cast<u8>(camera.Type()) != history._projection_type ||
             std::abs(camera.VerticalFov() - history._previous_fov) > kProjectionCutFovDegrees ||
             std::abs(camera.Aspect() - history._previous_aspect) > 1.0e-3f ||
             near_delta > std::max(history._previous_near, 1.0e-3f) * kProjectionCutRelativeRange ||
             far_delta > std::max(history._previous_far, 1.0e-3f) * kProjectionCutRelativeRange);
        const bool camera_cut = has_rendered &&
            (Math::Magnitude(camera.Position() - history._previous_position) > kCameraCutDistance ||
             Math::DotProduct(camera.Forward(), history._previous_forward) < kCameraCutOrientationDot ||
             Math::DotProduct(camera.Up(), history._previous_up) < kCameraCutOrientationDot ||
             projection_discontinuity);
        const bool view_changed = has_rendered && history._view_id != view_id;
        if (changed_dimensions || skipped_frame || camera_cut || explicit_reset || changed_exposure_mode || view_changed)
            history._history_valid = false;

        const bool texture_desc_mismatch = history._target_a == nullptr || history._target_b == nullptr ||
            history._target_a->Width() != width || history._target_a->Height() != height ||
            history._target_b->Width() != width || history._target_b->Height() != height;
        if (texture_desc_mismatch)
        {
            history._target_a = nullptr;
            history._target_b = nullptr;
            if (width > 0u && height > 0u)
            {
                const String suffix = std::format("_{}", camera_hash);
                history._target_a = RenderTexture::Create(static_cast<u16>(width), static_cast<u16>(height),
                                                          "_SSRHistoryA" + suffix, ERenderTargetFormat::kRGBAHalf, false, false,
                                                          true);
                history._target_b = RenderTexture::Create(static_cast<u16>(width), static_cast<u16>(height),
                                                          "_SSRHistoryB" + suffix, ERenderTargetFormat::kRGBAHalf, false, false,
                                                          true);
            }
            history._history_valid = false;
        }

        history._view_id = view_id;
        history._width = width;
        history._height = height;
        history._camera_reset_revision = camera.GetTemporalHistoryResetRevision();
        AL_ASSERT_MSG(history._target_a == nullptr || history._target_b == nullptr ||
                          history._target_a.get() != history._target_b.get(),
                      "SSR history read and write textures must be distinct.");
        return history._history_valid && history._target_a != nullptr && history._target_b != nullptr;
    }

    void SSRPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        const auto cs_snapshot = _ssr_cs.Get();
        if (cs_snapshot == nullptr || _trace_kernel == kInvalidComputeShaderKernelId)
            return;
        const RDG::RGHandle color_target = rendering_data._rg_handles._color_target;
        const RDG::RGHandle depth_tex = rendering_data._rg_handles._depth_tex;
        const RDG::RGHandle hzb = rendering_data._rg_handles._hzb;
        const RDG::RGHandle gbuffer0 = rendering_data._rg_handles._gbuffers[0];
        const RDG::RGHandle gbuffer1 = rendering_data._rg_handles._gbuffers[1];
        const RDG::RGHandle gbuffer2 = rendering_data._rg_handles._gbuffers[2];
        const RDG::RGHandle gbuffer3 = rendering_data._rg_handles._gbuffers[3];
        const RDG::RGHandle motion_vector_tex = rendering_data._rg_handles._motion_vector_tex;
        if (!color_target.IsValid() || !depth_tex.IsValid() || !hzb.IsValid() || !gbuffer0.IsValid() ||
            !gbuffer1.IsValid() || !gbuffer2.IsValid() || !gbuffer3.IsValid())
            return;
        const u16 full_w = static_cast<u16>(rendering_data._view._width);
        const u16 full_h = static_cast<u16>(rendering_data._view._height);
        if (full_w == 0u || full_h == 0u)
            return;
        const u16 trace_w = _half_res ? static_cast<u16>((full_w + 1u) >> 1u) : full_w;
        const u16 trace_h = _half_res ? static_cast<u16>((full_h + 1u) >> 1u) : full_h;
        const u16 half_w = static_cast<u16>((full_w + 1u) >> 1u);
        const u16 half_h = static_cast<u16>((full_h + 1u) >> 1u);
        const u16 hzb_mip_count = Texture::MaxMipmapCount(half_w, half_h);
        // HZBPass currently writes at most two 4-mip dispatches (mips 0..7).
        const u16 valid_hzb_mip_count = std::min<u16>(hzb_mip_count, 8u);
        const f32 max_hzb_mip = static_cast<f32>(valid_hzb_mip_count > 0u ? valid_hzb_mip_count - 1u : 0u);
        const Camera *camera = rendering_data._view._camera;
        const u64 frame_index = rendering_data._frame._frame_index;
        const u64 view_id = rendering_data._view._view_id;
        const bool debug_mode = _debug_mode != 0u;
        RDG::PassDesc compute_desc;
        compute_desc._type = RDG::EPassType::kCompute;

        TextureDesc scene_color_desc = rendering_data._view._camera_data._camera_color_target_desc;
        scene_color_desc._width = full_w;
        scene_color_desc._height = full_h;
        const auto scene_color = std::make_shared<RDG::RGHandle>(graph.CreateResource(scene_color_desc, "_SSRSceneColor"));
        graph.AddPass("SSR_CopyColor", RDG::PassDesc(), [&, color_target, scene_color](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(color_target);
            *scene_color = builder.Write(*scene_color, EResourceUsage::kWriteRTV);
        }, [color_target, scene_color](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->Blit(color_target, *scene_color);
        });

        TextureDesc trace_ssr_desc(trace_w, trace_h, ERenderTargetFormat::kRGBAHalf);
        trace_ssr_desc._is_random_access = true;
        trace_ssr_desc._mip_num = 1u;
        trace_ssr_desc._load = ELoadStoreAction::kNotCare;
        const RDG::RGHandle trace_tex = graph.CreateResource(trace_ssr_desc, "_SSRTraceTexture");
        const auto trace_output = std::make_shared<RDG::RGHandle>();
        const RDG::RGHandle pre_exposure_ev = rendering_data._rg_handles._pre_exposure_ev;
        const bool pre_exposure_valid = pre_exposure_ev.IsValid();
        const f32 view_pre_exposure = rendering_data._view._pre_exposure;
        const f32 pre_exposure_scalar = std::isfinite(view_pre_exposure) && view_pre_exposure > 0.0f
            ? view_pre_exposure : 1.0f;
        const f32 max_roughness = std::clamp(_max_roughness, 1e-4f, 1.0f);
        const f32 fade_start = std::clamp(_roughness_fade_start, 0.0f, max_roughness - 1e-4f);
        const f32 thickness = std::max(_thickness, 1e-4f);
        const f32 max_steps = static_cast<f32>(std::max(_max_steps, 1u));
        const Vector4f ssr_params(max_roughness, fade_start, thickness, _half_res ? 1.0f : 0.0f);
        const Vector4f trace_params(max_steps, static_cast<f32>(_debug_mode), pre_exposure_scalar,
                                    pre_exposure_valid ? 1.0f : 0.0f);
        const Vector4f screen_params(1.0f / static_cast<f32>(full_w), 1.0f / static_cast<f32>(full_h),
                                     static_cast<f32>(full_w), static_cast<f32>(full_h));
        const Vector4f hiz_params(max_hzb_mip, 0.0f, 0.0f, 0.0f);
        graph.AddPass("SSR_Trace", compute_desc, [&, scene_color, depth_tex, hzb, gbuffer0, gbuffer1, gbuffer2, gbuffer3,
                                                  pre_exposure_valid, pre_exposure_ev, trace_tex, trace_output]
            (RDG::RenderGraphBuilder &builder)
        {
            builder.Read(*scene_color);
            builder.Read(depth_tex);
            builder.Read(hzb);
            builder.Read(gbuffer0);
            builder.Read(gbuffer1);
            builder.Read(gbuffer2);
            builder.Read(gbuffer3);
            if (pre_exposure_valid)
                builder.Read(pre_exposure_ev, EResourceUsage::kReadSRV);
            *trace_output = builder.Write(trace_tex, EResourceUsage::kWriteUAV);
        }, [this, scene_color, trace_output, depth_tex, hzb, gbuffer0, gbuffer1, gbuffer2, gbuffer3, pre_exposure_ev,
            pre_exposure_valid, ssr_params, trace_params, screen_params, hiz_params, trace_w, trace_h]
            (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            const auto ssr_cs_snapshot = _ssr_cs.Get();
            if (ssr_cs_snapshot == nullptr || _trace_kernel == kInvalidComputeShaderKernelId)
                return;
            Texture *scene_color_tex = pass_graph.Resolve<Texture>(*scene_color);
            Texture *depth_texture = pass_graph.Resolve<Texture>(depth_tex);
            Texture *hzb_texture = pass_graph.Resolve<Texture>(hzb);
            Texture *gbuffer0_tex = pass_graph.Resolve<Texture>(gbuffer0);
            Texture *gbuffer1_tex = pass_graph.Resolve<Texture>(gbuffer1);
            Texture *gbuffer2_tex = pass_graph.Resolve<Texture>(gbuffer2);
            Texture *gbuffer3_tex = pass_graph.Resolve<Texture>(gbuffer3);
            Texture *ssr_texture = pass_graph.Resolve<Texture>(*trace_output);
            if (scene_color_tex == nullptr || depth_texture == nullptr || hzb_texture == nullptr ||
                gbuffer0_tex == nullptr || gbuffer1_tex == nullptr || gbuffer2_tex == nullptr ||
                gbuffer3_tex == nullptr || ssr_texture == nullptr)
                return;
            Texture *pre_exposure_texture = pre_exposure_valid
                ? pass_graph.Resolve<Texture>(pre_exposure_ev) : scene_color_tex;
            if (pre_exposure_texture == nullptr)
                pre_exposure_texture = scene_color_tex;
            ssr_cs_snapshot->SetVector("_SSRParams", ssr_params);
            ssr_cs_snapshot->SetVector("_SSRTraceParams", trace_params);
            ssr_cs_snapshot->SetVector("_SSRScreenParams", screen_params);
            ssr_cs_snapshot->SetVector("_SSRHiZParams", hiz_params);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_SSRSceneColor", scene_color_tex);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_CameraDepthTexture", depth_texture);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_HZBuffer", hzb_texture);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_GBuffer0", gbuffer0_tex);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_GBuffer1", gbuffer1_tex);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_GBuffer2", gbuffer2_tex);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_GBuffer3", gbuffer3_tex);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_CurrentPreExposureEV", pre_exposure_texture);
            ssr_cs_snapshot->SetTexture(_trace_kernel, "_SSRResult", ssr_texture);
            const auto [dispatch_x, dispatch_y, dispatch_z] =
                ssr_cs_snapshot->CalculateDispatchNum(_trace_kernel, trace_w, trace_h, 1u);
            (void) dispatch_z;
            cmd->Dispatch(ssr_cs_snapshot.get(), _trace_kernel, dispatch_x, dispatch_y);
        });
        RDG::RGHandle current_ssr = *trace_output;

        if (!debug_mode && _spatial_kernel != kInvalidComputeShaderKernelId)
        {
            const RDG::RGHandle spatial_tex = graph.CreateResource(trace_ssr_desc, "_SSRSpatialTexture");
            const auto spatial_output = std::make_shared<RDG::RGHandle>();
            const RDG::RGHandle spatial_source = current_ssr;
            graph.AddPass("SSR_SpatialDenoise", compute_desc, [&, spatial_source, spatial_tex, spatial_output, depth_tex,
                                                               gbuffer0, gbuffer1, gbuffer2, gbuffer3]
                (RDG::RenderGraphBuilder &builder)
            {
                builder.Read(spatial_source);
                builder.Read(depth_tex);
                builder.Read(gbuffer0);
                builder.Read(gbuffer1);
                builder.Read(gbuffer2);
                builder.Read(gbuffer3);
                *spatial_output = builder.Write(spatial_tex, EResourceUsage::kWriteUAV);
            }, [this, spatial_source, spatial_output, depth_tex, gbuffer0, gbuffer1, gbuffer2, gbuffer3, ssr_params,
                screen_params, trace_w, trace_h]
                (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                const auto ssr_cs_snapshot = _ssr_cs.Get();
                if (ssr_cs_snapshot == nullptr || _spatial_kernel == kInvalidComputeShaderKernelId)
                    return;
                Texture *source_texture = pass_graph.Resolve<Texture>(spatial_source);
                Texture *depth_texture = pass_graph.Resolve<Texture>(depth_tex);
                Texture *gbuffer0_tex = pass_graph.Resolve<Texture>(gbuffer0);
                Texture *gbuffer1_tex = pass_graph.Resolve<Texture>(gbuffer1);
                Texture *gbuffer2_tex = pass_graph.Resolve<Texture>(gbuffer2);
                Texture *gbuffer3_tex = pass_graph.Resolve<Texture>(gbuffer3);
                Texture *output_texture = pass_graph.Resolve<Texture>(*spatial_output);
                if (source_texture == nullptr || depth_texture == nullptr || gbuffer0_tex == nullptr ||
                    gbuffer1_tex == nullptr || gbuffer2_tex == nullptr || gbuffer3_tex == nullptr ||
                    output_texture == nullptr)
                    return;
                ssr_cs_snapshot->SetVector("_SSRParams", ssr_params);
                ssr_cs_snapshot->SetVector("_SSRScreenParams", screen_params);
                ssr_cs_snapshot->SetTexture(_spatial_kernel, "_SSRSource", source_texture);
                ssr_cs_snapshot->SetTexture(_spatial_kernel, "_CameraDepthTexture", depth_texture);
                ssr_cs_snapshot->SetTexture(_spatial_kernel, "_GBuffer0", gbuffer0_tex);
                ssr_cs_snapshot->SetTexture(_spatial_kernel, "_GBuffer1", gbuffer1_tex);
                ssr_cs_snapshot->SetTexture(_spatial_kernel, "_GBuffer2", gbuffer2_tex);
                ssr_cs_snapshot->SetTexture(_spatial_kernel, "_GBuffer3", gbuffer3_tex);
                ssr_cs_snapshot->SetTexture(_spatial_kernel, "_SSRResult", output_texture);
                const auto [dispatch_x, dispatch_y, dispatch_z] =
                    ssr_cs_snapshot->CalculateDispatchNum(_spatial_kernel, trace_w, trace_h, 1u);
                (void) dispatch_z;
                cmd->Dispatch(ssr_cs_snapshot.get(), _spatial_kernel, dispatch_x, dispatch_y);
            });
            current_ssr = *spatial_output;
        }

        if (!debug_mode && _half_res && _upsample_kernel != kInvalidComputeShaderKernelId)
        {
            TextureDesc full_ssr_desc(full_w, full_h, ERenderTargetFormat::kRGBAHalf);
            full_ssr_desc._is_random_access = true;
            full_ssr_desc._mip_num = 1u;
            full_ssr_desc._load = ELoadStoreAction::kNotCare;
            const RDG::RGHandle upsampled_tex = graph.CreateResource(full_ssr_desc, "_SSRDenoisedTexture");
            const auto upsampled_output = std::make_shared<RDG::RGHandle>();
            const RDG::RGHandle upsample_source = current_ssr;
            graph.AddPass("SSR_Upsample", compute_desc, [&, upsample_source, upsampled_tex, upsampled_output, depth_tex,
                                                          gbuffer0, gbuffer1, gbuffer2, gbuffer3]
                (RDG::RenderGraphBuilder &builder)
            {
                builder.Read(upsample_source);
                builder.Read(depth_tex);
                builder.Read(gbuffer0);
                builder.Read(gbuffer1);
                builder.Read(gbuffer2);
                builder.Read(gbuffer3);
                *upsampled_output = builder.Write(upsampled_tex, EResourceUsage::kWriteUAV);
            }, [this, upsample_source, upsampled_output, depth_tex, gbuffer0, gbuffer1, gbuffer2, gbuffer3, ssr_params,
                screen_params, full_w, full_h]
                (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                const auto ssr_cs_snapshot = _ssr_cs.Get();
                if (ssr_cs_snapshot == nullptr || _upsample_kernel == kInvalidComputeShaderKernelId)
                    return;
                Texture *source_texture = pass_graph.Resolve<Texture>(upsample_source);
                Texture *depth_texture = pass_graph.Resolve<Texture>(depth_tex);
                Texture *gbuffer0_tex = pass_graph.Resolve<Texture>(gbuffer0);
                Texture *gbuffer1_tex = pass_graph.Resolve<Texture>(gbuffer1);
                Texture *gbuffer2_tex = pass_graph.Resolve<Texture>(gbuffer2);
                Texture *gbuffer3_tex = pass_graph.Resolve<Texture>(gbuffer3);
                Texture *output_texture = pass_graph.Resolve<Texture>(*upsampled_output);
                if (source_texture == nullptr || depth_texture == nullptr || gbuffer0_tex == nullptr ||
                    gbuffer1_tex == nullptr || gbuffer2_tex == nullptr || gbuffer3_tex == nullptr ||
                    output_texture == nullptr)
                    return;
                ssr_cs_snapshot->SetVector("_SSRParams", ssr_params);
                ssr_cs_snapshot->SetVector("_SSRScreenParams", screen_params);
                ssr_cs_snapshot->SetTexture(_upsample_kernel, "_SSRSource", source_texture);
                ssr_cs_snapshot->SetTexture(_upsample_kernel, "_CameraDepthTexture", depth_texture);
                ssr_cs_snapshot->SetTexture(_upsample_kernel, "_GBuffer0", gbuffer0_tex);
                ssr_cs_snapshot->SetTexture(_upsample_kernel, "_GBuffer1", gbuffer1_tex);
                ssr_cs_snapshot->SetTexture(_upsample_kernel, "_GBuffer2", gbuffer2_tex);
                ssr_cs_snapshot->SetTexture(_upsample_kernel, "_GBuffer3", gbuffer3_tex);
                ssr_cs_snapshot->SetTexture(_upsample_kernel, "_SSRResult", output_texture);
                const auto [dispatch_x, dispatch_y, dispatch_z] =
                    ssr_cs_snapshot->CalculateDispatchNum(_upsample_kernel, full_w, full_h, 1u);
                (void) dispatch_z;
                cmd->Dispatch(ssr_cs_snapshot.get(), _upsample_kernel, dispatch_x, dispatch_y);
            });
            current_ssr = *upsampled_output;
        }

        const bool can_run_temporal = !debug_mode && _enable_temporal && _temporal_kernel != kInvalidComputeShaderKernelId &&
                                      camera != nullptr && motion_vector_tex.IsValid();
        if (can_run_temporal)
        {
            const u64 camera_hash = camera->RuntimeId();
            const bool can_reproject = PrepareTemporalHistory(*camera, frame_index, view_id, full_w, full_h);
            auto history_it = _history_infos.find(camera_hash);
            if (history_it != _history_infos.end() && history_it->second._target_a != nullptr &&
                history_it->second._target_b != nullptr)
            {
                SSRHistoryState &history = history_it->second;
                Ref<RenderTexture> history_read_texture = history._write_a ? history._target_b : history._target_a;
                Ref<RenderTexture> history_write_texture = history._write_a ? history._target_a : history._target_b;
                const Vector2f previous_uv_jitter = history._previous_uv_jitter;
                const Vector4f camera_jitter = camera->GetJitter();
                const Vector2f current_uv_jitter(camera_jitter.z, camera_jitter.w);
                const RDG::RGHandle temporal_source = current_ssr;
                const RDG::RGHandle history_read = graph.Import(history_read_texture.get());
                const RDG::RGHandle history_write = graph.Import(history_write_texture.get());
                const auto temporal_output = std::make_shared<RDG::RGHandle>();
                const Vector4f denoise_params(static_cast<f32>(std::clamp(_temporal_weight, 0.0f, 1.0f)),
                                              can_reproject ? 1.0f : 0.0f, 0.0f, 0.0f);
                const Vector4f jitter_params(previous_uv_jitter.x, previous_uv_jitter.y, current_uv_jitter.x,
                                             current_uv_jitter.y);
                const Vector3f camera_position = camera->Position();
                const Vector3f camera_forward = camera->Forward();
                const Vector3f camera_up = camera->Up();
                const f32 camera_fov = camera->VerticalFov();
                const f32 camera_near = camera->Near();
                const f32 camera_far = camera->Far();
                const f32 camera_aspect = camera->Aspect();
                const u8 projection_type = static_cast<u8>(camera->Type());
                const u8 exposure_mode = static_cast<u8>(camera->PhysicalSettings()._exposure_mode);
                graph.AddPass("SSR_TemporalAccum", compute_desc, [&, temporal_source, history_read, history_write,
                                                                  temporal_output, motion_vector_tex, depth_tex,
                                                                  gbuffer0, gbuffer1, gbuffer2, gbuffer3]
                    (RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(temporal_source);
                    builder.Read(history_read, EResourceUsage::kReadSRV);
                    builder.Read(motion_vector_tex);
                    builder.Read(depth_tex);
                    builder.Read(gbuffer0);
                    builder.Read(gbuffer1);
                    builder.Read(gbuffer2);
                    builder.Read(gbuffer3);
                    *temporal_output = builder.Write(history_write, EResourceUsage::kWriteUAV);
                }, [this, temporal_source, history_read, temporal_output, motion_vector_tex, depth_tex, gbuffer0,
                    gbuffer1, gbuffer2, gbuffer3, ssr_params, screen_params, denoise_params, jitter_params, full_w,
                    full_h, camera_hash, frame_index, current_uv_jitter, camera_position, camera_forward, camera_up,
                    camera_fov, camera_near, camera_far, camera_aspect, projection_type, exposure_mode]
                    (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
                {
                    const auto ssr_cs_snapshot = _ssr_cs.Get();
                    if (ssr_cs_snapshot == nullptr || _temporal_kernel == kInvalidComputeShaderKernelId)
                        return;
                    Texture *source_texture = pass_graph.Resolve<Texture>(temporal_source);
                    Texture *history_texture = pass_graph.Resolve<Texture>(history_read);
                    Texture *motion_texture = pass_graph.Resolve<Texture>(motion_vector_tex);
                    Texture *depth_texture = pass_graph.Resolve<Texture>(depth_tex);
                    Texture *gbuffer0_tex = pass_graph.Resolve<Texture>(gbuffer0);
                    Texture *gbuffer1_tex = pass_graph.Resolve<Texture>(gbuffer1);
                    Texture *gbuffer2_tex = pass_graph.Resolve<Texture>(gbuffer2);
                    Texture *gbuffer3_tex = pass_graph.Resolve<Texture>(gbuffer3);
                    Texture *output_texture = pass_graph.Resolve<Texture>(*temporal_output);
                    if (source_texture == nullptr || history_texture == nullptr || motion_texture == nullptr ||
                        depth_texture == nullptr || gbuffer0_tex == nullptr || gbuffer1_tex == nullptr ||
                        gbuffer2_tex == nullptr || gbuffer3_tex == nullptr || output_texture == nullptr)
                        return;
                    ssr_cs_snapshot->SetVector("_SSRParams", ssr_params);
                    ssr_cs_snapshot->SetVector("_SSRScreenParams", screen_params);
                    ssr_cs_snapshot->SetVector("_SSRDenoiseParams", denoise_params);
                    ssr_cs_snapshot->SetVector("_SSRJitter", jitter_params);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_SSRSource", source_texture);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_SSRHistory", history_texture);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_MotionVectorTexture", motion_texture);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_CameraDepthTexture", depth_texture);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_GBuffer0", gbuffer0_tex);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_GBuffer1", gbuffer1_tex);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_GBuffer2", gbuffer2_tex);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_GBuffer3", gbuffer3_tex);
                    ssr_cs_snapshot->SetTexture(_temporal_kernel, "_SSRResult", output_texture);
                    const auto [dispatch_x, dispatch_y, dispatch_z] =
                        ssr_cs_snapshot->CalculateDispatchNum(_temporal_kernel, full_w, full_h, 1u);
                    (void) dispatch_z;
                    cmd->Dispatch(ssr_cs_snapshot.get(), _temporal_kernel, dispatch_x, dispatch_y);

                    auto state_it = _history_infos.find(camera_hash);
                    if (state_it == _history_infos.end())
                        return;
                    SSRHistoryState &state = state_it->second;
                    state._history_valid = true;
                    state._previous_uv_jitter = current_uv_jitter;
                    state._last_render_frame = frame_index;
                    state._write_a = !state._write_a;
                    state._has_rendered = true;
                    state._previous_position = camera_position;
                    state._previous_forward = camera_forward;
                    state._previous_up = camera_up;
                    state._previous_fov = camera_fov;
                    state._previous_near = camera_near;
                    state._previous_far = camera_far;
                    state._previous_aspect = camera_aspect;
                    state._projection_type = projection_type;
                    state._previous_exposure_mode = exposure_mode;
                });
                current_ssr = *temporal_output;
            }
        }
        else if (camera != nullptr)
        {
            InvalidateCameraHistory(*camera, frame_index);
        }
        rendering_data._rg_handles._ssr_tex = current_ssr;
    }

    SSRResolvePass::SSRResolvePass() : RenderPass("SSR_Resolve")
    {
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforeTransparent) + 4u);
        const auto shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/ssr_resolve.alasset");
        if (shader != nullptr)
            _resolve_material = MakeRef<Material>(shader.get(), "Runtime/SSRResolve");
        _brdf_lut = AssetSystem::Get().LoadSnapshot<Texture2D>("Textures/ibl_brdf_lut.alasset");
    }

    void SSRResolvePass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (_resolve_material == nullptr)
            return;
        const RDG::RGHandle color_target = rendering_data._rg_handles._color_target;
        const RDG::RGHandle gbuffer0 = rendering_data._rg_handles._gbuffers[0];
        const RDG::RGHandle gbuffer1 = rendering_data._rg_handles._gbuffers[1];
        const RDG::RGHandle gbuffer2 = rendering_data._rg_handles._gbuffers[2];
        const RDG::RGHandle gbuffer3 = rendering_data._rg_handles._gbuffers[3];
        const RDG::RGHandle depth_tex = rendering_data._rg_handles._depth_tex;
        const RDG::RGHandle environment_specular = rendering_data._rg_handles._environment_specular;
        const RDG::RGHandle ssr_tex = rendering_data._rg_handles._ssr_tex;
        const bool has_ssr = ssr_tex.IsValid();
        if (!color_target.IsValid() || !gbuffer0.IsValid() || !gbuffer1.IsValid() || !gbuffer2.IsValid() ||
            !gbuffer3.IsValid() || !depth_tex.IsValid() || !environment_specular.IsValid())
            return;
        const RDG::RGHandle ao_tex = rendering_data._rg_handles._ao_tex;
        const RDG::RGHandle pre_exposure_ev = rendering_data._rg_handles._pre_exposure_ev;
        const auto color_output = std::make_shared<RDG::RGHandle>(color_target);
        graph.AddPass(_name, RDG::PassDesc(), [&, color_target, color_output, gbuffer0, gbuffer1, gbuffer2, gbuffer3,
                                               depth_tex, environment_specular, ssr_tex, has_ssr, ao_tex, pre_exposure_ev]
            (RDG::RenderGraphBuilder &builder)
        {
            builder.Read(gbuffer0);
            builder.Read(gbuffer1);
            builder.Read(gbuffer2);
            builder.Read(gbuffer3);
            builder.Read(depth_tex);
            builder.Read(environment_specular);
            if (has_ssr)
                builder.Read(ssr_tex);
            if (ao_tex.IsValid())
                builder.Read(ao_tex);
            if (pre_exposure_ev.IsValid())
                builder.Read(pre_exposure_ev, EResourceUsage::kReadSRV);
            // Keep the opaque scene color as additive blend destination without declaring an SRV read.
            *color_output = builder.WriteAfter(color_target, EResourceUsage::kWriteRTV);
            rendering_data._rg_handles._color_target = *color_output;
        }, [this, color_output, gbuffer0, gbuffer1, gbuffer2, gbuffer3, depth_tex, environment_specular, ssr_tex,
            has_ssr, ao_tex]
            (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            Texture *gbuffer0_tex = pass_graph.Resolve<Texture>(gbuffer0);
            Texture *gbuffer1_tex = pass_graph.Resolve<Texture>(gbuffer1);
            Texture *gbuffer2_tex = pass_graph.Resolve<Texture>(gbuffer2);
            Texture *gbuffer3_tex = pass_graph.Resolve<Texture>(gbuffer3);
            Texture *depth_texture = pass_graph.Resolve<Texture>(depth_tex);
            Texture *environment_specular_tex = pass_graph.Resolve<Texture>(environment_specular);
            if (gbuffer0_tex == nullptr || gbuffer1_tex == nullptr || gbuffer2_tex == nullptr ||
                gbuffer3_tex == nullptr || depth_texture == nullptr || environment_specular_tex == nullptr)
                return;
            Texture *ssr_texture = has_ssr ? pass_graph.Resolve<Texture>(ssr_tex) : nullptr;
            Texture *occlusion_tex = ao_tex.IsValid() ? pass_graph.Resolve<Texture>(ao_tex) : nullptr;
            _resolve_material->SetInt("_SSRValid", ssr_texture != nullptr ? 1 : 0);
            _resolve_material->SetInt("_SSRDebugMode", 0);
            _resolve_material->SetTexture("_GBuffer0", gbuffer0_tex);
            _resolve_material->SetTexture("_GBuffer1", gbuffer1_tex);
            _resolve_material->SetTexture("_GBuffer2", gbuffer2_tex);
            _resolve_material->SetTexture("_GBuffer3", gbuffer3_tex);
            _resolve_material->SetTexture("_CameraDepthTexture", depth_texture);
            _resolve_material->SetTexture("_OcclusionTex",
                                          occlusion_tex != nullptr ? occlusion_tex : Texture::s_p_default_white);
            _resolve_material->SetTexture("PrefilterEnvTex", environment_specular_tex);
            _resolve_material->SetTexture("IBLLut", _brdf_lut.get());
            _resolve_material->SetTexture("_SSRTexture",
                                          ssr_texture != nullptr ? ssr_texture : Texture::s_p_default_black);
            cmd->SetRenderTargetLoadAction(*color_output, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(*color_output);
            cmd->DrawFullScreenQuad(_resolve_material.get(), 0u);
        });
    }

    SSRDebugPass::SSRDebugPass() : RenderPass("SSR_Debug")
    {
        _event = ERenderPassEvent::kAfterPostprocess;
        const auto shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/ssr_resolve.alasset");
        if (shader != nullptr)
            _debug_material = MakeRef<Material>(shader.get(), "Runtime/SSRDebug");
    }

    void SSRDebugPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (_debug_mode == 0u || _debug_material == nullptr)
            return;
        const RDG::RGHandle ssr_tex = rendering_data._rg_handles._ssr_tex;
        if (!ssr_tex.IsValid())
            return;
        const RDG::RGHandle final_color = rendering_data.FinalColorHandle();
        const auto debug_output = std::make_shared<RDG::RGHandle>(final_color);
        graph.AddPass("SSR_Debug", RDG::PassDesc(), [&, ssr_tex, final_color, debug_output]
            (RDG::RenderGraphBuilder &builder)
        {
            builder.Read(ssr_tex);
            *debug_output = builder.WriteAfter(final_color, EResourceUsage::kWriteRTV);
            rendering_data.FinalColorHandle() = *debug_output;
        }, [this, ssr_tex, debug_output](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            Texture *ssr_texture = pass_graph.Resolve<Texture>(ssr_tex);
            RenderTexture *final_target = pass_graph.Resolve<RenderTexture>(*debug_output);
            if (ssr_texture == nullptr || final_target == nullptr)
                return;
            const auto shader = _debug_material->GetActiveShader();
            const i16 pass = shader != nullptr ? shader->FindPass("SSRDebug") : -1;
            if (pass < 0)
                return;
            _debug_material->SetVector("_SSRTexture_TexelSize",
                                       Vector4f(1.0f / static_cast<f32>(ssr_texture->Width()),
                                                1.0f / static_cast<f32>(ssr_texture->Height()),
                                                static_cast<f32>(ssr_texture->Width()),
                                                static_cast<f32>(ssr_texture->Height())));
            _debug_material->SetInt("_SSRDebugMode", static_cast<i32>(_debug_mode));
            _debug_material->SetTexture("_SSRTexture", ssr_texture);
            cmd->SetRenderTargetLoadAction(*debug_output, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(final_target);
            cmd->DrawFullScreenQuad(_debug_material.get(), static_cast<u16>(pass));
        });
    }

    SSR::SSR() : RenderFeature("SSR")
    {
    }

    bool SSR::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._purpose == ERenderPurpose::kCamera && view_config._path == ERenderPath::kDeferred &&
               view_config._is_lit && !view_config._is_cubemap && !view_config._is_debug_voxel;
    }

    void SSR::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                              const ResolvedRenderViewConfig &)
    {
        if (rendering_data._view._camera == nullptr)
            return;
        _trace_pass._max_roughness = _max_roughness;
        _trace_pass._roughness_fade_start = _roughness_fade_start;
        _trace_pass._max_steps = _max_steps;
        _trace_pass._thickness = _thickness;
        _trace_pass._half_res = _half_res;
        _trace_pass._enable_temporal = _enable_temporal;
        _trace_pass._temporal_weight = _temporal_weight;
        _trace_pass._debug_mode = _debug_mode;
        _debug_pass._debug_mode = _debug_mode;
        renderer.EnqueuePass(&_prepare_pass);
        renderer.EnqueuePass(&_trace_pass);
        renderer.EnqueuePass(&_resolve_pass);
        if (_debug_mode != 0u)
            renderer.EnqueuePass(&_debug_pass);
    }
}// namespace Ailu::Render
