//
// Created by 22292 on 2024/12/09.
//
#pragma once
#ifndef __CLOUD_RENDERER_H__
#define __CLOUD_RENDERER_H__
#include "Assets/AssetRef.h"
#include "../Texture.h"
#include "RenderFeature.h"
#include "Framework/Core/Containers/Map.h"
#include <array>
#include "generated/VolumetricClouds.gen.h"
namespace Ailu::Render
{
    struct CloudsShaderParams
    {
        Vector3f _base_pos;
        Vector4f _params;
        Vector3f _absorption;
        Vector3f _scattering;
        float _exposure;
        float _density_multply;
        float _threshold;
        bool _is_tile_render;
        bool _is_high_quailty;
        bool _economy_quality = false;
        f32 _thickness;
        f32 _height;
        u32 _region_count = 0u;
        f32 _cloud_underside_fill = 0.0f;
        bool _unified_cloud_sun_scattering = false;
        bool _low_sun_cloud_self_shadow = false;
        Vector4f _coverage_world = Vector4f::kZero;
        Ref<Texture2D> _coverage;
        Ref<Texture2D> _coverage_paint;
        Ref<Texture3D> _structure;
        u32 _structure_mask = 0u;
        u32 _structure_slices = 1u;
        bool _coverage_advected = false;
        std::array<Vector4f, 4> _region_bounds{}; // center XZ, half extent XZ
        std::array<Vector4f, 4> _region_shape{};  // base, thickness, coverage, type
        Vector4f _region_densities{};
        Ref<Texture3D> _hero_cloud_density;
        Vector3f _cloud_wind_advection = Vector3f::kZero;
        std::array<Vector4f, 3> _hero_cloud_world_to_uvw{};
        f32 _hero_cloud_strength = 0.0f;
        f32 _hero_cloud_voxel_m = 1.0f;
        f32 _hero_cloud_base_m = 0.0f;
    };
    class VolumetricCloudsPass : public RenderPass
    {
    public:
        explicit VolumetricCloudsPass(const VolumetricCloudsPass *shared_resources = nullptr);
        ~VolumetricCloudsPass();
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
        void Setup(f32 speed);
        void RecordSolarAtlas(RDG::RenderGraph &graph, RenderPassContext &rendering_data);
        void UseCongestusReferenceWeatherMap();
        // Shared owner only: skips recording until procedural noise producers are ready.
        bool EnsureNoiseReady(bool authored);

        class SolarAtlasPass final : public RenderPass
        {
        public:
            explicit SolarAtlasPass(VolumetricCloudsPass &owner)
                : RenderPass("CloudSolarAtlas"), _owner(owner)
            {
                _event = ERenderPassEvent::kBeforeDeferedLighting;
            }
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override
            {
                _owner.RecordSolarAtlas(graph, data);
            }
        private:
            VolumetricCloudsPass &_owner;
        };
        SolarAtlasPass _solar_atlas_pass{*this};

        void RecordCloudAngularProbe(RDG::RenderGraph &, RenderPassContext &);
        class AngularProbePass final : public RenderPass
        {
        public:
            explicit AngularProbePass(VolumetricCloudsPass &o): RenderPass("CloudAngularProbe"), owner(o) { _event=ERenderPassEvent::kBeforeGbuffer; }
            void OnRecordRenderGraph(RDG::RenderGraph &g,RenderPassContext &d) override { owner.RecordCloudAngularProbe(g,d); }
        private: VolumetricCloudsPass &owner;
        };
        AngularProbePass _angular_probe_pass{*this};

    public:
        CloudsShaderParams _params{};

    private:
        friend class VolumetricClouds;
        void EnsureRenderTargets(const RenderPassContext &rendering_data);
        void UpdateShaderParams(const CloudsShaderParams &params, ComputeShader &shader);

    private:
        struct HighOrderState; Ref<HighOrderState> _high_order; struct AngularProbeState;
        struct TileHistoryState; Ref<TileHistoryState> _tile_history;
        Scope<AngularProbeState> _angular_probe;
        Ref<Material> _global_cloud;
        bool _shared_noise_enqueued = false;
        bool _legacy_shape_enqueued = false;
        bool _authored_shape_enqueued = false;
        Ref<Texture3D> _shape_noise;
        Ref<Texture3D> _authored_shape_noise;
        Ref<Texture3D> _detail_noise;
        Ref<Texture2D> _blue_noise;
        Ref<Texture2D> _curl_noise;
        Ref<Texture2D> _weather_map;
        AssetRef<ComputeShader> _noise_gen;
        AssetRef<ComputeShader> _cloud_gen;
        ComputeShaderKernelId _cloud_main_kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _cloud_reprojection_kernel = kInvalidComputeShaderKernelId;
        Ref<RenderTexture> _cloud_rt_a;
        Ref<RenderTexture> _cloud_rt_b;
        Ref<RenderTexture> _cloud_opacity_distance;
        RDG::RGHandle _cloud_distance_handle{};
        RDG::RGHandle _cloud_cur_handle{};
        RDG::RGHandle _cloud_history_handle{};
        RDG::RGHandle _sky_view_lut_handle{};
        bool _is_cur_a = true;
        bool _history_valid = false;
        f32 _history_weather_mode = 0.0f;
        u32 _history_region_count = 0u;
        std::array<Vector4f, 4> _history_region_bounds{};
        std::array<Vector4f, 4> _history_region_shape{};
        Vector4f _history_region_densities{};
        Ref<Texture2D> _history_coverage;
        Ref<Texture2D> _history_coverage_paint;
        Ref<Texture3D> _history_structure;
        Ref<Texture3D> _history_hero_density;
        std::array<Vector4f, 3> _history_hero_world_to_uvw{};
        f32 _history_hero_strength = 0.0f;
        bool _history_coverage_advected = false;
        Vector4f _history_coverage_world = Vector4f::kZero;
        bool _history_write_executed = false;
        bool _reprojection_executed = false;
        u64 _history_camera_hash = 0u;
        u64 _last_render_frame = 0u;
        Vector2f _previous_uv_jitter = Vector2f::kZero;
        Vector3f _previous_position = Vector3f::kZero;
        Vector3f _previous_forward = Vector3f::kZero;
        Vector3f _previous_up = Vector3f::kZero;
        f32 _previous_height = 0.0f;
        f32 _previous_thickness = 0.0f;
        f32 _previous_density_multiplier = 0.0f;
        f32 _previous_threshold = 0.0f;
        f32 _previous_type_offset = 0.0f;
        f32 _previous_speed = 0.0f;
        f32 _previous_exposure = 0.0f;
        Vector3f _previous_base_pos = Vector3f::kZero;
        Vector3f _previous_absorption = Vector3f::kZero;
        Vector3f _previous_scattering = Vector3f::kZero;
        f32 _previous_fov = 0.0f;
        f32 _previous_aspect = 0.0f;
        f32 _previous_near = 0.0f;
        f32 _previous_far = 0.0f;
        u8 _previous_projection_type = 0u;
        bool _previous_tile_render = false;
        bool _previous_high_quality = false;
        f32 _previous_cloud_underside_fill = 0.0f;
        bool _previous_unified_cloud_sun_scattering = false;
        bool _previous_low_sun_cloud_self_shadow = false;
        bool _previous_economy_quality = false;
        u32 _history_width = 0u;
        u32 _history_height = 0u;
        bool _has_rendered = false;
        Ref<Texture3D> _cloud_aerial_l, _cloud_aerial_t;
        bool _aerial_prefix_written = false;
    };
    ACLASS()
    class AILU_API VolumetricClouds : public RenderFeature
    {
        GENERATED_BODY()
    public:
        explicit VolumetricClouds(bool environment_only = false);
        ~VolumetricClouds();
        void EnableCloudFogTrial(u8 preset);
        u64 GetViewStateCount() const { return static_cast<u64>(_view_passes.size()); }
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                             const ResolvedRenderViewConfig &view_config) override;
        APROPERTY(Category = "Base")
        bool _is_tile_render = true;
        APROPERTY(Category = "Base")
        bool _is_high_quality = true;
        APROPERTY(Category = "Base"; Range(0.0f, 10000.0f))
        f32 _height = 5000.0f;
        APROPERTY(Category = "Base"; Range(100.0f, 10000.0f))
        f32 _thickness = 6000.0f;
        APROPERTY(Category = "Base")
        Color _absorbtion = Color(0.0f,0.0f,0.0f,1.0f);
        APROPERTY(Category = "Base")
        Color _scattering = Color(200.0f,200.0f,200.0f,1.0f);
        APROPERTY(Category = "Base"; Range(0.0f, 50.0f))
        f32 _speed = 6.0f;
        APROPERTY(Category = "Base"; Range(0.0f, 10.0f))
        f32 _exposure = 1.0f;
        APROPERTY(Category = "Base"; Range(-1.0f, 1.0f))
        f32 _type_offset = 0.0f; 
        APROPERTY(Category = "Base"; Range(0.0f, 4.0f))
        f32 _density_multiplier = 1.0f;
        APROPERTY(Category = "Base"; Range(0.0f, 1.0f))
        f32 _threshold = 0.0f;
    private:
        struct ViewPassEntry
        {
            Scope<VolumetricCloudsPass> _pass;
            u64 _last_used_frame = 0u;
        };
        u8 _trial_weather = 0u;
        bool _environment_only = false;
        Scope<VolumetricCloudsPass> _shared_resources;
        HashMap<u64, ViewPassEntry> _view_passes;
    };
}// namespace Ailu

#endif// !__CLOUD_RENDERER_H__
