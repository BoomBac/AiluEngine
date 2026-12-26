#include "Render/RenderingData.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Render/Features/TemporalAA.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "pch.h"

#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Camera.h"
#include "Render/Renderer.h"
#include "Render/Shader.h"
#include "Render/RenderGraph/RenderGraph.h"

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

    TemporalAA::TemporalAA() : RenderFeature("TemporalAA")
    {
        _execute_pass._event = ERenderPassEvent::kBeforePostprocess;
    }

    bool TemporalAA::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._purpose == ERenderPurpose::kCamera && view_config._path == ERenderPath::kDeferred &&
               !view_config._is_cubemap;
    }

    void TemporalAA::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                     const ResolvedRenderViewConfig &)
    {
        if (rendering_data._view._camera == nullptr)
            return;

        const Camera &camera = *rendering_data._view._camera;
        if (camera.IsTemporalUpscalingActive())
        {
            _execute_pass.InvalidateHistory(camera.RuntimeId());
            return;
        }
        const u64 camera_hash = camera.RuntimeId();
        if (camera._anti_aliasing != EAntiAliasing::kTAA)
        {
            _execute_pass.InvalidateHistory(camera_hash);
            return;
        }

        const Vector4f &camera_jitter = camera.GetJitter();
        const Vector2f current_uv_jitter(camera_jitter.z, camera_jitter.w);
        const Vector4f quality{_clamp_quality, _history_quality, _motion_quality, 0.0f};
        const Vector4f params{_variance_clip_scale, _sharpness, _history_factor, 0.0f};
        const u64 frame_index = rendering_data._frame._frame_index;
        _execute_pass.Setup(camera, frame_index, rendering_data._view._width, rendering_data._view._height, current_uv_jitter,
                            rendering_data._view._camera_data._camera_color_target_desc, params, quality,
                            rendering_data._view._pre_exposure);
        renderer.EnqueuePass(&_prepare_pass);
        renderer.EnqueuePass(&_execute_pass);
    }

    TAAReactivePreparePass::TAAReactivePreparePass() : RenderPass("TAAOpaqueSnapshot")
    {
        // Include Cloud composition at455, while keeping the snapshot before Sprite460 and transparency475.
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kAfterMotionVector) + 1u);
    }

    void TAAReactivePreparePass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        const auto source = rendering_data._rg_handles._color_target;
        if (!source.IsValid())
            return;
        TextureDesc desc = rendering_data._view._camera_data._camera_color_target_desc;
        desc._width = static_cast<u16>(rendering_data._view._width);
        desc._height = static_cast<u16>(rendering_data._view._height);
        const auto snapshot = graph.CreateResource(desc, "_TAAOpaqueSnapshot");
        auto output = std::make_shared<RDG::RGHandle>();
        graph.AddPass("TAAOpaqueSnapshot", {}, [source, snapshot, output](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(source);
            *output = builder.Write(snapshot);
        }, [source, output](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->Blit(source, *output);
        });
        rendering_data._rg_handles._taa_opaque_color = *output;
    }

    TAAExecutePass::TAAExecutePass() : RenderPass("TAAExecutePass")
    {
        _taa_gen = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/taa.alasset");
        if (_taa_gen)
        {
            const auto taa_gen_snapshot = _taa_gen.Get();
            _taa_kernel = taa_gen_snapshot->FindKernel("CSMain");
            _stabilize_kernel = taa_gen_snapshot->FindKernel("CSStabilize");
        }
    }

    void TAAExecutePass::InvalidateHistory(u64 camera_hash)
    {
        auto it = _infos.find(camera_hash);
        if (it != _infos.end())
            it->second._history_valid = false;
    }

    void TAAExecutePass::InvalidateAllHistory()
    {
        for (auto &[camera_hash, history] : _infos)
            history._history_valid = false;
    }

    void TAAExecutePass::Setup(const Camera &camera, u64 frame_index, u32 width, u32 height,
                               Vector2f current_uv_jitter, Vector4f params, Vector4f quality)
    {
        const TextureDesc color_desc(static_cast<u16>(width), static_cast<u16>(height), ERenderTargetFormat::kDefaultHDR);
        Setup(camera, frame_index, width, height, current_uv_jitter, color_desc, params, quality);
    }

    void TAAExecutePass::Setup(const Camera &camera, u64 frame_index, u32 width, u32 height,
                               Vector2f current_uv_jitter, const TextureDesc &color_desc,
                               Vector4f params, Vector4f quality)
    {
        Setup(camera, frame_index, width, height, current_uv_jitter, color_desc, params, quality, 1.0f);
    }

    void TAAExecutePass::Setup(const Camera &camera, u64 frame_index, u32 width, u32 height,
                               Vector2f current_uv_jitter, const TextureDesc &color_desc,
                               Vector4f params, Vector4f quality, f32 pre_exposure)
    {
        AL_ASSERT_MSG(camera._anti_aliasing == EAntiAliasing::kTAA, "TAA history setup requires a TAA camera.");
        AL_ASSERT_MSG(std::isfinite(current_uv_jitter.x) && std::isfinite(current_uv_jitter.y),
                      "TAA camera jitter must be finite.");
        _cur_camera_hash = camera.RuntimeId();
        _current_camera = &camera;
        _current_frame_index = frame_index;
        _current_uv_jitter = current_uv_jitter;
        _params = params;
        _quality = quality;
        _current_pre_exposure = std::isfinite(pre_exposure) && pre_exposure > 0.0f ? pre_exposure : 1.0f;
        _current_exposure_mode = static_cast<u8>(camera.PhysicalSettings()._exposure_mode);

        std::erase_if(_infos, [frame_index, current_camera_hash = _cur_camera_hash](const auto &entry)
        {
            const TAAHistoryState &history = entry.second;
            return entry.first != current_camera_hash && frame_index > history._last_used_frame &&
                   frame_index - history._last_used_frame > kHistoryIdleEvictionFrames;
        });

        TAAHistoryState &history = _infos[_cur_camera_hash];
        history._last_used_frame = frame_index;
        const Vector3f current_position = camera.Position();
        const Vector3f current_forward = camera.Forward();
        const Vector3f current_up = camera.Up();
        const bool changed_exposure_mode = history._has_rendered &&
            history._previous_exposure_mode != _current_exposure_mode;
        const bool changed_dimensions = history._width != width || history._height != height;
        const bool skipped_frame = history._has_rendered && frame_index != history._last_render_frame + 1u;
        const bool explicit_reset = history._camera_reset_revision != camera.GetTemporalHistoryResetRevision();
        const f32 near_delta = std::abs(camera.Near() - history._previous_near);
        const f32 far_delta = std::abs(camera.Far() - history._previous_far);
        const bool projection_discontinuity =
            static_cast<u8>(camera.Type()) != history._projection_type ||
            std::abs(camera.VerticalFov() - history._previous_fov) > kProjectionCutFovDegrees ||
            std::abs(camera.Aspect() - history._previous_aspect) > 1.0e-3f ||
            near_delta > std::max(history._previous_near, 1.0e-3f) * kProjectionCutRelativeRange ||
            far_delta > std::max(history._previous_far, 1.0e-3f) * kProjectionCutRelativeRange;
        const bool camera_cut = history._has_rendered &&
            (Math::Magnitude(current_position - history._previous_position) > kCameraCutDistance ||
             Math::DotProduct(current_forward, history._previous_forward) < kCameraCutOrientationDot ||
             Math::DotProduct(current_up, history._previous_up) < kCameraCutOrientationDot ||
             projection_discontinuity);

        // Remember only a translation-only cut for the optional sky-cloud history. Geometry still resets below.
        _cloud_translation_cut_distance = history._history_valid && history._has_rendered && camera_cut &&
            !changed_dimensions && !skipped_frame && !explicit_reset && !changed_exposure_mode && !projection_discontinuity &&
            Math::DotProduct(current_forward, history._previous_forward) >= kCameraCutOrientationDot &&
            Math::DotProduct(current_up, history._previous_up) >= kCameraCutOrientationDot
            ? Math::Magnitude(current_position - history._previous_position) : 0.0f;
        if (changed_dimensions || skipped_frame || camera_cut || explicit_reset ||
            changed_exposure_mode)
            history._history_valid = false;

        const bool texture_desc_mismatch = history._target_a &&
            (history._target_a->Width() != width || history._target_a->Height() != height ||
             history._format != color_desc._format);
        if (!history._target_a || !history._target_b || texture_desc_mismatch)
        {
            _cloud_translation_cut_distance = 0.0f;
            history._target_a = nullptr;
            history._target_b = nullptr;
            history._reactive_a = nullptr;
            history._reactive_b = nullptr;
            history._stable_target = nullptr;
            if (width > 0u && height > 0u)
            {
                TextureDesc desc = color_desc;
                desc._width = static_cast<u16>(width);
                desc._height = static_cast<u16>(height);
                desc._is_random_access = true;
                history._target_a = RenderTexture::Create(desc, "_TemporalAA_TargetA");
                history._target_b = RenderTexture::Create(desc, "_TemporalAA_TargetB");
                history._format = desc._format;
                desc._format = EALGFormat::kALGFormatR8_UNORM;
                desc._is_color_target = false;
                history._reactive_a = RenderTexture::Create(desc, "_TemporalAA_ReactiveA");
                history._reactive_b = RenderTexture::Create(desc, "_TemporalAA_ReactiveB");
            }
            history._history_valid = false;
        }

        AL_ASSERT_MSG(history._target_a == nullptr || history._target_b == nullptr ||
                          history._target_a.get() != history._target_b.get(),
                      "TAA history read and write textures must be distinct.");
        AL_ASSERT_MSG(!history._history_valid ||
                          (history._has_rendered && frame_index == history._last_render_frame + 1u),
                      "TAA history may only be sampled on a contiguous rendered frame.");
        AL_ASSERT_MSG(!history._target_a || !history._target_b ||
                          (history._target_a->Width() == width && history._target_a->Height() == height &&
                           history._target_b->Width() == width && history._target_b->Height() == height),
                      "TAA history dimensions must match the current render dimensions.");

        history._width = width;
        history._height = height;
        history._camera_reset_revision = camera.GetTemporalHistoryResetRevision();
    }

    void TAAExecutePass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (rendering_data._view._camera == nullptr || !_taa_gen || _taa_kernel == kInvalidComputeShaderKernelId ||
            _stabilize_kernel == kInvalidComputeShaderKernelId)
            return;

        const RDG::RGHandle current_color = rendering_data._rg_handles._color_tex;
        const RDG::RGHandle depth = rendering_data._rg_handles._depth_tex;
        const RDG::RGHandle motion = rendering_data._rg_handles._motion_vector_tex;
        AL_ASSERT_MSG(current_color.IsValid() && depth.IsValid() && motion.IsValid(),
                      "TAA RenderGraph inputs must be valid.");
        if (!current_color.IsValid() || !depth.IsValid() || !motion.IsValid())
            return;

        auto history_it = _infos.find(_cur_camera_hash);
        if (history_it == _infos.end() || !history_it->second._target_a || !history_it->second._target_b)
            return;

        TAAHistoryState &history = history_it->second;
        const bool changed_view = history._view_id != rendering_data._view._view_id;
        if (changed_view) history._history_valid = false;
        history._view_id = rendering_data._view._view_id;
        const auto *env = rendering_data._scene_data._environment;
        const auto cloud_color = rendering_data._rg_handles._cloud_layer_color;
        const auto cloud_distance = rendering_data._rg_handles._cloud_layer_distance;
        const auto &wind = rendering_data._scene_data._wind_field;
        // Experimental scope of the validated fixture: stationary, authored single-region clouds, normal atmosphere.
        // M4/hero/multi-region/wind/unavailable phase history fall back to the standard TAA contract.
        const bool cloud_requested = env && env->_clouds._cloud_aware_taa && env->_clouds._cloud_tile_reprojection &&
            env->_clouds._region_count == 1u && !env->_clouds._m4_airlight && !env->_is_texture_source &&
            rendering_data._view._camera->Type() == ECameraType::kPerspective && !rendering_data._view._is_cubemap &&
            (!env->_hero_cloud_density || env->_hero_cloud_strength <= 0.0f) &&
            Math::Magnitude(wind._cloud_advection) < 1e-5f &&
            (!wind._has_global_wind || std::abs(wind._speed * wind._cloud_speed_scale) < 1e-5f) &&
            cloud_color.IsValid() && cloud_distance.IsValid();
        const bool cloud_mode_changed = history._cloud_aware_active != cloud_requested;
        if (cloud_mode_changed) history._history_valid = false;
        const bool cloud_motion = cloud_requested && !changed_view && !cloud_mode_changed &&
            rendering_data._rg_handles._cloud_tile_history_compatible;
        const bool cloud_translation = cloud_motion && _cloud_translation_cut_distance > 0.0f &&
            _cloud_translation_cut_distance <= std::max(1.0f, .25f * std::abs(env->_clouds._region1._thickness));
        const bool can_reproject = history._history_valid;
        const Vector2f previous_uv_jitter = history._previous_uv_jitter;
        const Vector2f current_uv_jitter = _current_uv_jitter;
        const f32 current_pre_exposure = _current_pre_exposure;
        const f32 previous_pre_exposure = history._previous_pre_exposure;
        const bool current_pre_exposure_texture_valid = rendering_data._rg_handles._pre_exposure_ev.IsValid();
        const bool previous_pre_exposure_texture_valid =
            rendering_data._rg_handles._previous_pre_exposure_ev.IsValid();
        const RDG::RGHandle current_pre_exposure_ev = rendering_data._rg_handles._pre_exposure_ev;
        const RDG::RGHandle previous_pre_exposure_ev = rendering_data._rg_handles._previous_pre_exposure_ev;
        const Vector4f jitter(previous_uv_jitter.x, previous_uv_jitter.y,
                              current_uv_jitter.x, current_uv_jitter.y);
        const u64 camera_hash = _cur_camera_hash;
        const u64 frame_index = _current_frame_index;
        const Camera *camera = _current_camera;
        if (camera == nullptr)
            return;
        const Vector4f params = _params;
        const Vector4f quality = _quality;
        const u32 width = rendering_data._view._width;
        const u32 height = rendering_data._view._height;
        const Vector3f camera_position = camera->Position();
        const Vector3f camera_forward = camera->Forward();
        const Vector3f camera_up = camera->Up();
        const f32 camera_fov = camera->VerticalFov();
        const f32 camera_near = camera->Near();
        const f32 camera_far = camera->Far();
        const f32 camera_aspect = camera->Aspect();
        const u8 projection_type = static_cast<u8>(camera->Type());
        Ref<RenderTexture> output_texture = history._write_a ? history._target_a : history._target_b;
        Ref<RenderTexture> history_texture = history._write_a ? history._target_b : history._target_a;
        AL_ASSERT_MSG(output_texture.get() != history_texture.get(),
                      "TAA history read and write textures must be distinct.");
        const RDG::RGHandle history_read = graph.Import(history_texture.get());
        const RDG::RGHandle history_write = graph.Import(output_texture.get());
        const auto reactive_read =
            graph.Import(history._write_a ? history._reactive_b.get() : history._reactive_a.get());
        const auto reactive_write =
            graph.Import(history._write_a ? history._reactive_a.get() : history._reactive_b.get());
        const auto opaque_color = rendering_data._rg_handles._taa_opaque_color;
        auto taa_output = std::make_shared<RDG::RGHandle>();
        auto reactive_output = std::make_shared<RDG::RGHandle>();
        RDG::PassDesc pass_desc;
        pass_desc._type = RDG::EPassType::kCompute;

        graph.AddPass("TemporalAA", pass_desc,
            [current_color, depth, motion, history_read, history_write, taa_output, opaque_color, cloud_motion, cloud_color, cloud_distance,
             reactive_read, reactive_write, reactive_output, current_pre_exposure_ev, previous_pre_exposure_ev,
             current_pre_exposure_texture_valid, previous_pre_exposure_texture_valid](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(current_color, EResourceUsage::kReadSRV);
                builder.Read(depth, EResourceUsage::kReadSRV);
                builder.Read(motion, EResourceUsage::kReadSRV);
                if (cloud_motion)
                {
                    builder.Read(cloud_color, EResourceUsage::kReadSRV);
                    builder.Read(cloud_distance, EResourceUsage::kReadSRV);
                }
                builder.Read(history_read, EResourceUsage::kReadSRV);
                builder.Read(reactive_read, EResourceUsage::kReadSRV);
                if (current_pre_exposure_texture_valid)
                    builder.Read(current_pre_exposure_ev, EResourceUsage::kReadSRV);
                if (previous_pre_exposure_texture_valid)
                    builder.Read(previous_pre_exposure_ev, EResourceUsage::kReadSRV);
                if (opaque_color.IsValid())
                    builder.Read(opaque_color, EResourceUsage::kReadSRV);
                *taa_output = builder.Write(history_write, EResourceUsage::kWriteUAV);
                *reactive_output = builder.Write(reactive_write, EResourceUsage::kWriteUAV);
            },
            [this, current_color, depth, motion, history_read, taa_output, camera_hash, frame_index, cloud_requested, cloud_motion, cloud_translation, cloud_color, cloud_distance,
             current_uv_jitter, jitter, params, quality, width, height, can_reproject, camera_position,
             camera_forward, camera_up, camera_fov, camera_near, camera_far, camera_aspect, projection_type,
             opaque_color, reactive_read, reactive_output, current_pre_exposure_ev, previous_pre_exposure_ev,
             current_pre_exposure_texture_valid, previous_pre_exposure_texture_valid,
             current_pre_exposure, previous_pre_exposure, exposure_mode = _current_exposure_mode]
            (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                const auto taa_gen_snapshot = _taa_gen.Get();
                Texture *current_color_texture = pass_graph.Resolve<Texture>(current_color);
                Texture *depth_texture = pass_graph.Resolve<Texture>(depth);
                Texture *motion_texture = pass_graph.Resolve<Texture>(motion);
                Texture *history_color_texture = pass_graph.Resolve<Texture>(history_read);
                Texture *output = pass_graph.Resolve<Texture>(*taa_output);
                Texture *previous_reactive = pass_graph.Resolve<Texture>(reactive_read);
                Texture *current_reactive = pass_graph.Resolve<Texture>(*reactive_output);
                if (current_color_texture == nullptr || depth_texture == nullptr || motion_texture == nullptr ||
                    history_color_texture == nullptr || output == nullptr ||
                    previous_reactive == nullptr || current_reactive == nullptr)
                    return;

                taa_gen_snapshot->SetVector("_SourceTex_TexelSize", Vector4f(1.0f / width, 1.0f / height,
                                                                     static_cast<f32>(width), static_cast<f32>(height)));
                taa_gen_snapshot->SetVector("_Jitter", jitter);
                taa_gen_snapshot->SetFloat("_HistoryValid", can_reproject ? 1.0f : 0.0f);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_CurrentColor", current_color_texture);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_HistoryColor", history_color_texture);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_CurrentTarget", output);
                taa_gen_snapshot->SetFloat("_ReactiveValid", opaque_color.IsValid() ? 1.0f : 0.0f);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_OpaqueColor", opaque_color.IsValid()
                    ? pass_graph.Resolve<Texture>(opaque_color) : current_color_texture);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_PreviousReactive", previous_reactive);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_CurrentReactive", current_reactive);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_CameraDepthTexture", depth_texture);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_MotionVectorTexture", motion_texture);
                taa_gen_snapshot->SetFloat("_CloudMotionAvailable", cloud_motion ? 1.0f : 0.0f);
                taa_gen_snapshot->SetFloat("_CloudTranslationHistory", cloud_translation ? 1.0f : 0.0f);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_TAACloudColor", cloud_motion ? pass_graph.Resolve<Texture>(cloud_color) : current_color_texture);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_TAACloudDistance", cloud_motion ? pass_graph.Resolve<Texture>(cloud_distance) : depth_texture);
                taa_gen_snapshot->SetFloat("_ClampQuality", quality.x);
                taa_gen_snapshot->SetFloat("_HistoryQuality", quality.y);
                taa_gen_snapshot->SetFloat("_MotionQuality", quality.z);
                taa_gen_snapshot->SetFloat("_VarianceClampScale", params.x);
                taa_gen_snapshot->SetFloat("_Sharpness", params.y);
                taa_gen_snapshot->SetFloat("_HistoryFactor", params.z);
                taa_gen_snapshot->SetFloat("_CurrentPreExposureTextureValid",
                                   current_pre_exposure_texture_valid ? 1.0f : 0.0f);
                taa_gen_snapshot->SetFloat("_PreviousPreExposureTextureValid",
                                   previous_pre_exposure_texture_valid ? 1.0f : 0.0f);
                taa_gen_snapshot->SetFloat("_CurrentPreExposure", current_pre_exposure);
                taa_gen_snapshot->SetFloat("_PreviousPreExposure", previous_pre_exposure);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_CurrentPreExposureEV", current_pre_exposure_texture_valid
                    ? pass_graph.Resolve<Texture>(current_pre_exposure_ev) : current_color_texture);
                taa_gen_snapshot->SetTexture(_taa_kernel, "_PreviousPreExposureEV", previous_pre_exposure_texture_valid
                    ? pass_graph.Resolve<Texture>(previous_pre_exposure_ev) : current_color_texture);

                const auto [dispatch_x, dispatch_y, dispatch_z] =
                    taa_gen_snapshot->CalculateDispatchNum(_taa_kernel, width, height, 1u);
                cmd->Dispatch(taa_gen_snapshot.get(), _taa_kernel, dispatch_x, dispatch_y);

                auto state_it = _infos.find(camera_hash);
                if (state_it == _infos.end())
                    return;
                TAAHistoryState &state = state_it->second;
                state._history_valid = true;
                state._cloud_aware_active = cloud_requested;
                state._previous_pre_exposure = current_pre_exposure;
                state._previous_exposure_mode = exposure_mode;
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
            });

        TextureDesc stable_desc = rendering_data._view._camera_data._camera_color_target_desc;
        stable_desc._width = static_cast<u16>(width);
        stable_desc._height = static_cast<u16>(height);
        stable_desc._format = history._format;
        stable_desc._is_random_access = true;
        // The stabilization dispatch fully initializes this target. Preserve its result when later bound as an RTV.
        stable_desc._load = ELoadStoreAction::kNotCare;
        const auto stable_target = graph.CreateResource(stable_desc, "_TemporalAA_Stable");
        const auto resolved_color = *taa_output;
        const auto resolved_reactive = *reactive_output;
        auto stable_output = std::make_shared<RDG::RGHandle>();
        graph.AddPass("TemporalAAStabilize", pass_desc,
            [resolved_color, resolved_reactive, stable_target, stable_output, reactive_read, depth, motion]
            (RDG::RenderGraphBuilder &builder)
            {
                builder.Read(resolved_color, EResourceUsage::kReadSRV);
                builder.Read(resolved_reactive, EResourceUsage::kReadSRV);
                builder.Read(reactive_read, EResourceUsage::kReadSRV);
                builder.Read(depth, EResourceUsage::kReadSRV);
                builder.Read(motion, EResourceUsage::kReadSRV);
                *stable_output = builder.Write(stable_target, EResourceUsage::kWriteUAV);
            },
            [this, resolved_color, resolved_reactive, stable_output, jitter, params, width, height, opaque_color,
             reactive_read, depth, motion, can_reproject]
            (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                const auto taa_gen_snapshot = _taa_gen.Get();
                taa_gen_snapshot->SetVector("_SourceTex_TexelSize", Vector4f(1.0f / width, 1.0f / height,
                    static_cast<f32>(width), static_cast<f32>(height)));
                taa_gen_snapshot->SetVector("_Jitter", jitter);
                taa_gen_snapshot->SetFloat("_ReactiveValid", opaque_color.IsValid() ? 1.0f : 0.0f);
                taa_gen_snapshot->SetFloat("_HistoryValid", can_reproject ? 1.0f : 0.0f);
                taa_gen_snapshot->SetFloat("_Sharpness", params.y);
                taa_gen_snapshot->SetTexture(_stabilize_kernel, "_ResolvedColor", pass_graph.Resolve<Texture>(resolved_color));
                taa_gen_snapshot->SetTexture(_stabilize_kernel, "_ResolvedReactive",
                    pass_graph.Resolve<Texture>(resolved_reactive));
                taa_gen_snapshot->SetTexture(_stabilize_kernel, "_PreviousReactive",
                    pass_graph.Resolve<Texture>(reactive_read));
                taa_gen_snapshot->SetTexture(_stabilize_kernel, "_CameraDepthTexture", pass_graph.Resolve<Texture>(depth));
                taa_gen_snapshot->SetTexture(_stabilize_kernel, "_MotionVectorTexture", pass_graph.Resolve<Texture>(motion));
                taa_gen_snapshot->SetTexture(_stabilize_kernel, "_StableTarget", pass_graph.Resolve<Texture>(*stable_output));
                const auto [dispatch_x, dispatch_y, dispatch_z] =
                    taa_gen_snapshot->CalculateDispatchNum(_stabilize_kernel, width, height, 1u);
                cmd->Dispatch(taa_gen_snapshot.get(), _stabilize_kernel, dispatch_x, dispatch_y);
            });
        rendering_data._rg_handles._taa_color = *stable_output;
        rendering_data._rg_handles._taa_history_color = *taa_output;
        rendering_data._rg_handles._taa_reactive = *reactive_output;
    }


}
