#pragma once
#ifndef __COMMON_PASSES_H__
#define __COMMON_PASSES_H__

#include "Assets/AssetRef.h"
#include "RenderFeature.h"
#include "Render/RenderingData.h"
#include <unordered_map>

namespace Ailu
{
    namespace Render
    {
        class ShadowSystem;

        // Editor-created materials retained by their render consumers; no asset/runtime-ID registration.
        struct BillboardMaterials
        {
            Ref<Material> _point_light;
            Ref<Material> _directional_light;
            Ref<Material> _spot_light;
            Ref<Material> _area_light;
            Ref<Material> _camera;
            Ref<Material> _light_probe;
        };

        class ForwardPass : public RenderPass
        {
        public:
            ForwardPass();
            ~ForwardPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

        private:
            Ref<Material> shader_state_mat;
            u16 _error_shader_pass_id, _compiling_shader_pass_id;
            Map<u32, Ref<Material>> _transparent_replacement_materials;
            Shader *_forward_lit_shader;
            Ref<Texture2D> _brdf_lut;
            Ref<RenderTexture> _dummy_main_light_shadow_map;
            Ref<RenderTexture> _dummy_add_light_shadow_maps;
            Ref<RenderTexture> _dummy_point_light_shadow_maps;
        };

        class CopyColorPass : public RenderPass
        {
        public:
            CopyColorPass();
            ~CopyColorPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

        };

        class CopyDepthPass : public RenderPass
        {
        public:
            CopyDepthPass();
            ~CopyDepthPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

        };

        class ShadowCastPass : public RenderPass
        {
        public:
            explicit ShadowCastPass(ShadowSystem *shadow_system);
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

        private:
            ShadowSystem *_shadow_system = nullptr;
        };

        class AILU_API CubeMapGenPass : public RenderPass
        {
        public:
            CubeMapGenPass(Texture *src_tex, u16 size = 512u);
            CubeMapGenPass(Material *source_material, u16 size = 512u);
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data);
            Ref<RenderTexture> _src_cubemap;
            Ref<RenderTexture> _prefilter_cubemap;
            Ref<RenderTexture> _radiance_map;
            bool IsSourceCubemap() const { return _is_src_cubemap; }

        private:
            void Initialize(Texture *src_tex, Material *source_material, u16 size);
            u16 ResolveSourcePassIndex() const;
            bool _is_src_cubemap = false;
            bool _is_procedural_source = false;
            Ref<Texture> _source_texture;
            Ref<Mesh> _cube_mesh;
            Ref<ConstantBuffer> _per_camera_cb[6];
            Ref<ConstantBuffer> _per_obj_cb;
            Matrix4x4f _world_mat;
            Rect _cubemap_rect;
            Rect _ibl_rect;
            Vector<Ref<Material>> _reflection_prefilter_mateirals;
            Material *_p_gen_material;
            Material *_p_filter_material;
        };
        // 32-bit: standard gbuffer layout
        //ds 24-8
        //g0 lighting-accumulation24 intensity8
        //g1 normalx 16 normaly 16
        //g2 motion vector xy 16 spec-power/intensity 8
        //g3 diffuse-albedo 24 sun-occlusiton 8
        class DeferredGeometryPass : public RenderPass
        {
        public:
            DeferredGeometryPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data);

        private:

        };

        class DeferredLightingPass : public RenderPass
        {
        public:
            DeferredLightingPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
            Ref<Material> _p_lighting_material;

        private:
            Ref<Texture2D> _brdf_lut;
            AssetRef<ComputeShader> _brdflut_gen;
            Ref<RenderTexture> _dummy_main_light_shadow_map;
            Ref<RenderTexture> _dummy_add_light_shadow_maps;
            Ref<RenderTexture> _dummy_point_light_shadow_map;
            Ref<GPUBuffer> _dummy_surfel_buffer;
        };

        class SkyPass : public RenderPass
        {
        public:
            SkyPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
            void Setup(bool clear_first) { _is_clear = clear_first; }

        private:
            Ref<Material> _p_skybox_material;
            Ref<Material> _p_procedural_material;
            Ref<Material> _p_texture_material;
            Ref<ConstantBuffer> _p_cbuffer;
            bool _is_clear = false;
        };

        class AILU_API GizmoPass : public RenderPass
        {
        public:
            GizmoPass();
            void SetBillboardMaterials(BillboardMaterials materials) { _billboard_materials = std::move(materials); }
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

        private:
            BillboardMaterials _billboard_materials;
        };

        class WireFramePass : public RenderPass
        {
        public:
            WireFramePass();
            ~WireFramePass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

        private:
            std::unordered_map<String, Ref<Shader>> _wireframe_shaders;
            std::unordered_map<String, Ref<Material>> _wireframe_mats;
        };

        class MotionVectorPass : public RenderPass
        {
        public:
            MotionVectorPass();
            ~MotionVectorPass();
            void SetDebugViewActive(bool active) { _is_debug_view_active = active; }
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
        private:
            Ref<Material> _motion_vector_mat;
            Ref<Material> _motion_vector_debug_mat;
            bool _is_debug_view_active = false;
        };

        class HZBPass : public RenderPass
        {
        public:
            HZBPass();
            ~HZBPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
        private:
            AssetRef<ComputeShader> _hzb_gen;
            ComputeShaderKernelId _hzb_kernel = kInvalidComputeShaderKernelId;
        };

        class DepthOnlyPass : public RenderPass
        {
        public:
            DepthOnlyPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
        };
    }
}

#endif//
