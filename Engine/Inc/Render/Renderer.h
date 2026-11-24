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
#include "Framework/Core/Containers/Queue.h"
#include "RendererAPI.h"
#include "Texture.h"
#include <functional>
#include <atomic>
#include "Render/RenderGraph/DebugTexturePreviewTypes.h"
#include "RenderingData.h"
#include "Render/Environment.h"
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
        class RenderGraphTextureDebugger;
        class SceneRenderPreparation;
        class RayTraceGI;
        struct CBufferPerCameraData;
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
            Vector<RenderFeature *> GetFeatures() const;
            RenderFeature *FindFeature(const String &id) const;
            bool IsFeatureRequested(const RenderFeature &feature) const;
            const Vector<ViewRenderData> &FrameViews() const { return _view_data; }
            void ResizeBuffer(u32 width, u32 height);
            void RegisterEventBeforeTick(BeforeTickEvent e);
            void RegisterEventAfterTick(AfterTickEvent e);
            void UnRegisterEventBeforeTick(BeforeTickEvent e);
            void UnRegisterEventAfterTick(AfterTickEvent e);
            RenderTexture *GetTargetTexture() const { return _presentation_texture.get(); }
            const RenderingData &GetRenderingData() const { return _rendering_data; }
            RenderTexture *TargetTexture();
            // External features are borrowed. Attach and detach while render recording is idle.
            bool AddFeature(RenderFeature *feature);
            bool RemoveFeature(RenderFeature *feature);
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
            std::atomic<bool> _is_use_raytracing{false};
        private:
            bool _is_rendering_cubemap = false;
            void PrepareSceneRenderData(const Scene &s);
            void PrepareViews(const Scene &s, const Camera &cam);
            void PrepareFrameViews(const Scene &s, const Vector<Camera *> &cameras);
            void DispatchViewCulls(const Scene &s, u32 first_view_index);
            void CullShadowSet(const Scene &s, ShadowSet &shadow_set);
            void PrepareViewTargets(const Camera &cam, u32 pixel_width, u32 pixel_height);
            void PrepareViewSettings(const Camera &cam, const Scene &s);
            void CollectViewPasses(const Camera &cam);
            void BindViewGlobals(const Camera &cam, const Scene &s);
            void RecordViewGraph(const Scene &s);
            void PrepareCamera(const Camera &cam);
            void ApplyShadowSetToCameraData(CBufferPerCameraData &camera_data, const ShadowSet *shadow_set);
            void DoRender(const Camera &cam, const Scene &s, const RenderRequest &request, const ShadowSet *shadow_set,
                          bool render_shadow_maps, RenderTexture *output_target = nullptr, i32 output_view_index = -1);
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
            Scope<SceneRenderPreparation> _scene_preparation;
            Vector<ViewRenderData> _view_data;
            struct ViewSizeState
            {
                Vector2D<u32> _size{};
                u64 _last_used_frame = 0u;
            };
            inline static constexpr u32 kMaxCachedViewSizes = 64u;
            HashMap<u64, ViewSizeState> _view_sizes;
            ViewRenderData *_active_view_data = nullptr;

            RDG::RenderGraph* _rd_graph;
            Scope<RenderGraphTextureDebugger> _texture_debugger;

            EnvironmentSystem _environment_system;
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
            RayTraceGI *_raytrace_gi = nullptr;
            u64 _active_camera_hash;

            RenderingData _rendering_data;
            RenderRequest _render_request;

            enum class EFeatureViewPolicy : u8
            {
                kAnyView,
                kRaster,
                kPerspectiveRaster,
                kPathTracing,
                kOptionalPathTracing
            };

            struct RenderFeatureDeleter
            {
                void operator()(RenderFeature *feature) const;
            };

            struct RenderFeatureEntry
            {
                String _id;
                RenderFeature *_feature;
                std::unique_ptr<RenderFeature, RenderFeatureDeleter> _owner;
                EFeatureViewPolicy _policy = EFeatureViewPolicy::kAnyView;
            };

            Vector<RenderFeatureEntry> _features;
            bool _b_init = false;
            Camera *_active_cam;
            Queue<Vector2f> _resize_events;
            List<BeforeTickEvent> _events_before_tick;
            List<AfterTickEvent> _events_after_tick;
            Ref<RenderTexture> _presentation_texture;
            Vector<Ref<RenderTexture>> _presentation_texture_cache;
            RenderTexture *_target_tex;
        };
    }
}// namespace Ailu
#pragma warning(pop)
#endif// !RENDERER_H__
