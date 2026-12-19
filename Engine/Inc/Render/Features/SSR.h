#pragma once
#ifndef __SSR_H__
#define __SSR_H__
#include "Assets/AssetRef.h"
#include "RenderFeature.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/CoreType.h"
#include "Render/Texture.h"
#include "generated/SSR.gen.h"

namespace Ailu::Render
{
    class Camera;

    class SSRPreparePass : public RenderPass
    {
    public:
        SSRPreparePass();
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) override;
    };

    class SSRPass : public RenderPass
    {
        struct SSRHistoryState
        {
            Ref<RenderTexture> _target_a;
            Ref<RenderTexture> _target_b;
            Vector2f _previous_uv_jitter = Vector2f::kZero;
            Vector3f _previous_position = Vector3f::kZero;
            Vector3f _previous_forward = Vector3f::kZero;
            Vector3f _previous_up = Vector3f::kZero;
            f32 _previous_fov = 0.0f;
            f32 _previous_near = 0.0f;
            f32 _previous_far = 0.0f;
            f32 _previous_aspect = 0.0f;
            u8 _projection_type = 0u;
            u32 _width = 0u;
            u32 _height = 0u;
            u64 _last_used_frame = 0u;
            u64 _last_render_frame = 0u;
            u64 _view_id = 0u;
            u64 _camera_reset_revision = 0u;
            u8 _previous_exposure_mode = 0u;
            bool _write_a = true;
            bool _history_valid = false;
            bool _has_rendered = false;
        };

    public:
        SSRPass();
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) override;

        f32 _max_roughness = 0.5f;
        f32 _roughness_fade_start = 0.2f;
        u32 _max_steps = 64u;
        f32 _thickness = 0.2f;
        bool _half_res = true;
        bool _enable_temporal = true;
        f32 _temporal_weight = 0.9f;
        u32 _debug_mode = 0u;

    private:
        void EvictIdleHistory(u64 frame_index, u64 camera_hash);
        void InvalidateCameraHistory(const Camera &camera, u64 frame_index);
        bool PrepareTemporalHistory(const Camera &camera, u64 frame_index, u64 view_id, u32 width, u32 height);

        Map<u64, SSRHistoryState> _history_infos;
        AssetRef<ComputeShader> _ssr_cs;
        ComputeShaderKernelId _trace_kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _spatial_kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _upsample_kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _temporal_kernel = kInvalidComputeShaderKernelId;
    };

    class SSRResolvePass : public RenderPass
    {
    public:
        SSRResolvePass();
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) override;

    private:
        Ref<Material> _resolve_material;
        Ref<Texture2D> _brdf_lut;
    };

    class SSRDebugPass : public RenderPass
    {
    public:
        SSRDebugPass();
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) override;

        u32 _debug_mode = 0u;

    private:
        Ref<Material> _debug_material;
    };

    ACLASS()
    class SSR : public RenderFeature
    {
        GENERATED_BODY()
    public:
        SSR();
        ~SSR() override = default;
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                             const ResolvedRenderViewConfig &view_config) override;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _max_roughness = 0.5f;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _roughness_fade_start = 0.2f;
        APROPERTY(Range(1, 128))
        u32 _max_steps = 64u;
        APROPERTY(Range(0.0f, 10.0f))
        f32 _thickness = 0.2f;
        APROPERTY()
        bool _half_res = true;
        APROPERTY()
        bool _enable_temporal = true;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _temporal_weight = 0.9f;
        APROPERTY(Range(0, 3))
        u32 _debug_mode = 0u;
    private:
        SSRPreparePass _prepare_pass;
        SSRPass _trace_pass;
        SSRResolvePass _resolve_pass;
        SSRDebugPass _debug_pass;
    };
}// namespace Ailu::Render

#endif// __SSR_H__
