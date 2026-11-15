#pragma warning(push)
#pragma warning(disable : 4251)

#pragma once
#ifndef __RENDERER_H__
#define __RENDERER_H__

#include "./Features/CommonPasses.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Queue.h"
#include "RendererAPI.h"
#include "Texture.h"
#include <functional>
#include <atomic>
#include <mutex>
#include "RenderingData.h"
#include "Render/Environment.h"
#include "Render/StaticDiffuseProbeSystem.h"
#include "Render/ShadowSystem.h"
#include "Scene/Scene.h"
#include "generated/Renderer.gen.h"



namespace Ailu
{
    namespace Render
    {
        AENUM()
        enum class EShadingMode : u8
        {
            kLit = 1,
            kWireframe = 2,
            kLitWireframe = 3
        };
        class PostprocessStack;
        class SSAOPass;
        class Camera;
        class FrameResource;
        class RenderPipeline;
        using SceneManagement::Scene;

        struct RenderResourceName
        {
            inline static const String kCameraColorA = "_CameraColorAttachmentA";
            inline static const String kCameraColorB = "_CameraColorAttachmentB";
            inline static const String kCameraColorTex = "_CameraColoTexture";
            inline static const String kCameraDepth = "_CameraDepthAttachment";
            inline static const String kCameraDepthTex = "_CameraDepthTexture";
            inline static const String kGBuffer0 = "_GBuffer0";
            inline static const String kGBuffer1 = "_GBuffer1";
            inline static const String kGBuffer2 = "_GBuffer2";
            inline static const String kGBuffer3 = "_GBuffer3";
            inline static const String kMainLightShadowMap = "_MainLightShadowMap";
            inline static const String kAddLightShadowMap = "_AddLightShadowMaps";
            inline static const String kPointLightShadowMap = "_PointLightShadowMaps";
            inline static const String kHZB = "_HZB";
            inline static const String kMotionVectorTex = "_CameraMotionVector";
        };

        struct DebugTexturePreviewSelection
        {
            String _resource_name;
            u32 _pass_record_index = ~0u;
            String _pass_name;
            u32 _access_index = 0u;
            bool _is_output = false;
        };

        struct DebugTexturePreviewResult
        {
            String _resource_name;
            Ref<RenderTexture> _texture;
            u64 _source_frame = 0u;
            u64 _request_generation = 0u;
        };

        class AILU_API Renderer : public NonCopyable
        {
            friend class RenderPipeline;
        public:
            using BeforeTickEvent = std::function<void()>;
            using AfterTickEvent = std::function<void()>;
        public:
            inline static RendererAPI::ERenderAPI GetAPI() { return RendererAPI::GetAPI(); }
            // Thread-safe authoring value; render code snapshots it into each view's frame buffer.
            void SetTextureMipBias(f32 bias);
            f32 GetTextureMipBias() const { return _texture_mip_bias.load(std::memory_order_relaxed); }
            Renderer();
            ~Renderer();
            void Render(const Camera &cam, const Scene &s);
            void Render(const Camera &cam, const Scene &s, const RenderRequest &request);
            const RenderRequest &GetRenderRequest() const { return _render_request; }
            bool IsRenderingProbe() const
            {
                return _render_request._purpose == ERenderPurpose::kReflectionProbe ||
                       _render_request._purpose == ERenderPurpose::kStaticDiffuseProbe;
            }
            bool IsRenderingCubemap() const { return _is_rendering_cubemap; }
            RenderTexture *GetSunVisibilityTexture(const Camera &camera) const;
            void BeginScene(const Camera &cam, const Scene &s);
            void EndScene(const Scene &s);
            void FrameCleanup();
            void EnqueuePass(RenderPass *pass);
            void SubmitTaskPass(RenderPass *task);
            void RemoveTaskPass(RenderPass *task);
            Vector<RenderPass *> &GetRenderPasses() { return _render_passes; };
            Vector<RenderFeature *> GetFeatures();
            const Vector<ViewRenderData> &FrameViews() const { return _view_data; }
            void ResizeBuffer(u32 width, u32 height);
            void RegisterEventBeforeTick(BeforeTickEvent e);
            void RegisterEventAfterTick(AfterTickEvent e);
            void UnRegisterEventBeforeTick(BeforeTickEvent e);
            void UnRegisterEventAfterTick(AfterTickEvent e);
            RenderTexture *GetTargetTexture() const { return _presentation_texture.get(); }
            const RenderingData &GetRenderingData() const { return _rendering_data; }
            RenderTexture *TargetTexture();
            void AddFeature(RenderFeature *feature) { _features.emplace_back(feature); };
            void SetShadingMode(EShadingMode mode) { _mode = mode; }
            void SetMotionVectorDebugView(bool active) { _motion_vector_pass->SetDebugViewActive(active); }
            void SetupFrameResource(FrameResource *prev_fr, FrameResource *cur_fr);
            RDG::RenderGraph& GetRenderGraph() { return *_rd_graph; }
            Vector<RDG::RenderGraphDebugSnapshot> GetRenderGraphDebugSnapshots() const;
            void SetDebugTexturePreviewRequest(u64 camera_runtime_id, String resource_name,
                                               u32 pass_record_index = ~0u, String pass_name = {},
                                               u32 pass_ordinal = 0u, u32 access_index = 0u, bool is_output = false,
                                               u32 mip_level = 0u, u32 array_slice = 0u, u32 display_mode = 0u,
                                               u32 exposure_index = 2u, u32 color_space_mode = 0u);
            void SetDebugTexturePreviewFrozen(bool frozen);
            bool IsDebugTexturePreviewFrozen() const;
            void SetDebugTextureThumbnailRequests(u64 camera_runtime_id,
                                                  Vector<DebugTexturePreviewSelection> selections,
                                                  bool capture_all = false, bool realtime = false);
            Vector<DebugTexturePreviewResult> GetDebugTextureThumbnailResults() const;
            String GetDebugTextureThumbnailStatus() const;
            Ref<RenderTexture> GetDebugTexturePreview() const;
        public:
            bool _is_hiz_active = true;
            bool _is_use_render_graph = true;
            bool _is_use_raytracing = false;
        private:
            bool _is_rendering_cubemap = false;
            void BuildScenePrimitives(const Scene &s);
            void RefreshScenePrimitiveVertexBuffers();
            void PrepareScene(const Scene &s);
            void PrepareLight(const Scene &s);
            void PrepareSceneRenderData(const Scene &s);
            void PrepareViews(const Scene &s, const Camera &cam);
            void PrepareFrameViews(const Scene &s, const Vector<Camera *> &cameras);
            void DispatchViewCulls(const Scene &s, u32 first_view_index);
            void CullShadowSet(const Scene &s, ShadowSet &shadow_set);
            void ApplyShadowSetToLightData(const Scene &s, const ShadowSet *shadow_set);
            void PrepareCamera(const Camera &cam);
            void ApplyShadowSetToCameraData(CBufferPerCameraData &camera_data, const ShadowSet *shadow_set);
            void PrepareMaterial(const Scene& s);
            void DoRender(const Camera &cam, const Scene &s, const RenderRequest &request, const ShadowSet *shadow_set,
                          bool render_shadow_maps, RenderTexture *output_target = nullptr, i32 output_view_index = -1);
            void AppendDebugTexturePreviewPass(const Camera &cam);
            void AppendDebugTextureThumbnailPasses(const Camera &cam);
            void Cull(const SceneRenderData &scene_data, const ViewCullInput &input, CullResult &output);
            static void StableSort(Vector<RenderPass *> list);

        private:
            static inline List<RenderPass *> _p_task_render_passes{};
            GraphicsContext *_p_context = nullptr;
            RenderPipeline *_p_cur_pipeline;
            FrameResource *_cur_fs;
            FrameResource *_prev_fs;
            std::atomic<f32> _texture_mip_bias{0.0f};
            EShadingMode _mode = EShadingMode::kLit;
            RTHandle _camera_color_handle;
            RTHandle _gameview_rt_handle;
            RTHandle _camera_depth_handle;
            RTHandle _camera_depth_tex_handle;
            Vector<ScenePrimitive> _scene_primitives;
            Vector<PrimitiveData> _primitive_data;
            Vector<PrimitiveGIData> _primitive_gi_data;
            Vector<StaticDiffuseProbeGroupData> _static_diffuse_probe_groups;
            Vector<StaticDiffuseProbeSHData> _static_diffuse_probe_data;
            struct RendererGIState
            {
                SphericalHarmonicsL2 _sh;
                Vector3f _anchor = Vector3f::kZero;
                u64 _revision = 0u;
                bool _valid = false;
            };
            HashMap<ECS::Entity, RendererGIState> _gi_cache;
            SceneRenderData _scene_render_data;
            Vector<ViewRenderData> _view_data;
            ViewRenderData *_active_view_data = nullptr;
            bool _scene_render_data_valid = false;
            //CBufferPerSceneData _per_scene_cbuf_data;
            //CBufferPerCameraData _per_cam_cbuf_data;

            RDG::RenderGraph* _rd_graph;
            mutable std::mutex _debug_texture_preview_mutex;
            bool _debug_texture_preview_frozen = false;
            u64 _debug_texture_thumbnail_camera_id = 0u;
            u64 _debug_texture_thumbnail_generation = 0u;
            Vector<DebugTexturePreviewSelection> _debug_texture_thumbnail_selections;
            Vector<DebugTexturePreviewResult> _debug_texture_thumbnail_results;
            HashMap<String, Ref<RenderTexture>> _debug_texture_thumbnail_targets;
            bool _debug_texture_thumbnail_capture_pending = false;
            bool _debug_texture_thumbnail_realtime = false;
            String _debug_texture_thumbnail_status;
            u64 _debug_texture_preview_request_generation = 0u;
            u64 _debug_texture_preview_camera_id = 0u;
            String _debug_texture_preview_resource_name;
            u32 _debug_texture_preview_pass_record_index = ~0u;
            String _debug_texture_preview_pass_name;
            u32 _debug_texture_preview_pass_ordinal = 0u;
            u32 _debug_texture_preview_access_index = 0u;
            bool _debug_texture_preview_is_output = false;
            u32 _debug_texture_preview_mip_level = 0u;
            u32 _debug_texture_preview_array_slice = 0u;
            u32 _debug_texture_preview_display_mode = 0u;
            u32 _debug_texture_preview_exposure_index = 2u;
            u32 _debug_texture_preview_color_space_mode = 0u;
            bool _debug_texture_preview_valid = false;
            Ref<RenderTexture> _debug_texture_preview_texture;

            EnvironmentSystem _environment_system;
            StaticDiffuseProbeSystem _static_probe_system;
            ShadowSystem _shadow_system;
            Scope<ShadowCastPass> _shadowcast_pass;
            Scope<DeferredGeometryPass> _gbuffer_pass;
            Scope<CopyDepthPass> _coptdepth_pass;
            Scope<DeferredLightingPass> _lighting_pass;
            Scope<SkyPass> _sky_pass;
            Scope<MotionVectorPass> _motion_vector_pass;
            Scope<ForwardPass> _forward_pass;
            Scope<CopyColorPass> _copycolor_pass;
            Scope<PostprocessStack> _postprocess_stack;
            Scope<GizmoPass> _gizmo_pass;
            Scope<GUIPass> _gui_pass;
            Scope<WireFramePass> _wireframe_pass;
            Scope<HZBPass> _hzb_pass;
            Scope<DepthOnlyPass> _depth_only_pass;
            Vector<RenderPass *> _render_passes;
            RenderFeature *_vxgi;
            RenderFeature *_cloud;
            RenderFeature *_taa;
            RenderFeature *_ssao;
            RenderFeature *_gpu_terrain;
            RenderFeature *_raytrace_gi;
            RenderFeature *_rtxdi;
            RenderFeature *_fog;
            RenderFeature *_ddgi;
            RenderFeature *_surfel_gi;
            RenderFeature *_sprite;
            RenderFeature *_streamline_sr;
            u64 _active_camera_hash;

            RenderingData _rendering_data;
            RenderRequest _render_request;

            Vector<RenderFeature *> _owned_features;
            //存储一份当前renderer使用的所有feature，不对元素的生命周期负责
            Vector<RenderFeature *> _features;
            bool _b_init = false;
            Camera *_active_cam;
            Queue<Vector2f> _resize_events;
            List<BeforeTickEvent> _events_before_tick;
            List<AfterTickEvent> _events_after_tick;
            Ref<RenderTexture> _presentation_texture;
            Vector<Ref<RenderTexture>> _presentation_texture_cache;
            RenderTexture *_target_tex;
            Vector<ShaderArealLightData> _raster_area_lights;
            u32 _fixed_light_warning_mask = 0u;
            Vector<MaterialData> _material_data_cache;
            Map<u64, u32> _material_data_lut;
        };
    }
}// namespace Ailu
#pragma warning(pop)
#endif// !RENDERER_H__
