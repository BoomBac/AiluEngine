#pragma warning(push)
#pragma warning(disable : 4251)

#pragma once
#ifndef __RENDERER_H__
#define __RENDERER_H__

#include "Render/BillboardMaterials.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Queue.h"
#include "RendererAPI.h"
#include <functional>
#include <atomic>
#include "Render/RenderGraph/DebugTexturePreviewTypes.h"
#include "RenderingData.h"
#include "Render/RenderFrameContext.h"
#include "RenderViewRequest.h"
#include "Render/ShadowSystem.h"
#include "Render/Terrain/TerrainRenderStatus.h"
#include "generated/Renderer.gen.h"



namespace Ailu
{
    namespace SceneManagement
    {
        class Scene;
    }
}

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
        class GraphicsContext;
        class RenderTexture;
        class Texture2D;
        class TerrainRenderer;
        class FoliageRenderer;
        class RenderPass;
        class RenderFeature;
        class ShadowCastPass;
        class DeferredGeometryPass;
        class CopyDepthPass;
        class DeferredLightingPass;
        class SkyPass;
        class MotionVectorPass;
        class ForwardPass;
        class CopyColorPass;
        class GizmoPass;
        class WireFramePass;
        class HZBPass;
        class DepthOnlyPass;
        class PostprocessStack;
        class SSAOPass;
        class Camera;
        class FrameResource;
        class RenderPipeline;
        class RenderGraphTextureDebugger;
        class SceneRenderPreparation;
        class EnvironmentSystem;
        class RayTraceGI;
        class RTXDI;
        class DDGIFeature;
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
        public:
            inline static RendererAPI::ERenderAPI GetAPI() { return RendererAPI::GetAPI(); }
            // Thread-safe authoring value; render code snapshots it into each view's frame buffer.
            void SetTextureMipBias(f32 bias);
            f32 GetTextureMipBias() const { return _texture_mip_bias.load(std::memory_order_relaxed); }
            Renderer();
            ~Renderer();
            RenderTexture *RenderView(const RenderViewRequest &request, const Scene &scene, const ShadowSet *shared_shadows = nullptr,
                                      bool render_shadow_maps = true, const CaptureGraphCompletion &completion = {});
            RenderTexture *GetSunVisibilityTexture(const Camera &camera) const;
            void BeginScene(const Camera &cam, const Scene &s, RenderPassContext &rendering_data);
            void EndScene();
            void FrameCleanup();
            void EnqueuePass(RenderPass *pass);
            Vector<RenderPass *> &GetRenderPasses() { return _render_passes; };
            Vector<RenderFeature *> GetFeatures() const;
            void SetBillboardMaterials(BillboardMaterials materials);
            const BillboardMaterials &GetBillboardMaterials() const { return _billboard_materials; }
            RenderFeature *FindFeature(const String &id) const;
            bool IsFeatureRequested(const RenderFeature &feature) const;
            bool IsFeatureScheduled(const RenderFeature &feature) const;
            const ResolvedRenderViewConfig &LastResolvedViewConfig() const { return _last_resolved_view_config; }
            const Vector<ViewRenderData> &FrameViews() const { return _view_data; }
            Vector<TerrainRenderStatus> GetTerrainRuntimeStatuses() const;
            FoliageRenderer *GetFoliageRenderer() const { return _foliage_renderer; }
        struct FrameScenePreparationStats
        {
            u64 _frame_index = 0u;
            u32 _primitive_count = 0u;
            u32 _prepare_count = 0u;
            bool _available = false;
        };
        void SetFrameScenePreparationStatsEnabled(bool enabled) { _frame_scene_preparation_stats_enabled = enabled; }
        FrameScenePreparationStats GetFrameScenePreparationStats(const Scene &scene, u64 frame_index) const;
            RenderTexture *GetTargetTexture() const { return _presentation_texture.get(); }
            // External features are borrowed. Attach and detach while render recording is idle.
            bool AddFeature(RenderFeature *feature);
            bool RemoveFeature(RenderFeature *feature);
            void SetShadingMode(EShadingMode mode) { _mode = mode; }
            void SetMotionVectorDebugView(bool active);
            void SetupFrameResource(FrameResource *prev_fr, const RenderFrameContext &frame);
            void SetRenderGraphDebugEnabled(bool enabled);
            void SetRenderGraphLifetimeDebugEnabled(bool enabled);
            RDG::RenderGraphCompileStats GetRenderGraphCompileStats() const;
            Vector<RDG::RenderGraphDebugSnapshot> GetRenderGraphDebugSnapshots() const;
            void SetDebugTexturePreviewRequest(u64 view_id, String resource_name,
                                               u32 pass_record_index = ~0u, String pass_name = {},
                                               u32 pass_ordinal = 0u, u32 access_index = 0u, bool is_output = false,
                                               u32 mip_level = 0u, u32 array_slice = 0u, u32 display_mode = 0u,
                                               u32 exposure_index = 2u, u32 color_space_mode = 0u);
            void SetDebugTexturePreviewFrozen(bool frozen);
            void SetDebugTextureVolumeView(const DebugTextureVolumeView &view);
            String GetDebugTexturePreviewStatus() const;
            u64 GetDebugTexturePreviewSourceFrame() const;
            bool IsDebugTexturePreviewFrozen() const;
            void SetDebugTextureThumbnailRequests(u64 view_id,
                                                  Vector<DebugTexturePreviewSelection> selections,
                                                  bool capture_all = false, bool realtime = false);
            Vector<DebugTexturePreviewResult> GetDebugTextureThumbnailResults() const;
            String GetDebugTextureThumbnailStatus() const;
            Ref<RenderTexture> GetDebugTexturePreview() const;
        public:
            bool _is_hiz_active = true;
            std::atomic<bool> _is_use_raytracing{false};
        private:
            SceneRenderPreparation &PrepareSceneRenderData(const Scene &s);
            bool RequiresSoftwareRayTracing(const Scene &s) const;
            ViewRenderData &PrepareViews(const Scene &s, const Camera &cam, const RenderPassContext &rendering_data);
            void PrepareFrameViews(const Scene &s, const Vector<Camera *> &cameras);
            void DispatchViewCulls(const Scene &s, u32 first_view_index, SceneRenderPreparation &preparation);
            void CullShadowSet(const Scene &s, ShadowSet &shadow_set, SceneRenderPreparation &preparation);
            void PrepareViewTargets(const Camera &cam, u32 pixel_width, u32 pixel_height, RenderPassContext &rendering_data);
            void PrepareViewSettings(const Camera &cam, const Scene &s, RenderPassContext &rendering_data);
            void CollectViewPasses(const Camera &cam, RenderPassContext &rendering_data);
            ResolvedRenderViewConfig ResolveViewConfig(const Camera &cam, const RenderRequest &request, const RenderPassContext &rendering_data);
            void BuildDeferredPasses(const Camera &cam, const ResolvedRenderViewConfig &view_config, const RenderPassContext &rendering_data);
            void BuildPathTracingPasses(const ResolvedRenderViewConfig &view_config);
            void BuildProbePasses(const Camera &cam, const ResolvedRenderViewConfig &view_config, const RenderPassContext &rendering_data);
            void BuildOverlayPasses(const Camera &cam, const ResolvedRenderViewConfig &view_config);
            void BindViewGlobals(const Camera &cam, const Scene &s, const RenderPassContext &rendering_data);
            void RecordViewGraph(const Scene &s, RenderPassContext &rendering_data);
            void PrepareCamera(const Camera &cam, RenderPassContext &rendering_data, const ViewRenderData &view);
            void ApplyShadowSetToCameraData(CBufferPerCameraData &camera_data, const ShadowSet *shadow_set);
            void PrepareShadowSet(const Camera &camera, const Scene &scene, const RenderRequest &request, ShadowSet &shadow_set);
            void Cull(const SceneRenderData &scene_data, const ViewCullInput &input, CullResult &output);

        private:
            GraphicsContext *_p_context = nullptr;
            FrameResource *_cur_fs;
            FrameResource *_prev_fs;
            RenderFrameContext _frame_context{};
            std::atomic<f32> _texture_mip_bias{0.0f};
            EShadingMode _mode = EShadingMode::kLit;
            struct ScenePreparationEntry
            {
                Scope<SceneRenderPreparation> _preparation;
                u64 _last_used_frame = 0u;
            };
            HashMap<u64, ScenePreparationEntry> _scene_preparations;
            HashMap<u64, FrameScenePreparationStats> _frame_scene_preparation_stats;
            bool _frame_scene_preparation_stats_enabled = false;
            Vector<ViewRenderData> _view_data;
            struct ViewSizeState
            {
                Vector2D<u32> _size{};
                u64 _last_used_frame = 0u;
            };
            inline static constexpr u32 kMaxCachedViewSizes = 64u;
            HashMap<u64, ViewSizeState> _view_sizes;
            struct HzbHistoryEntry
            {
                Ref<Texture2D> _texture;
                u16 _width = 0u;
                u16 _height = 0u;
                u64 _last_frame = 0u;
                bool _has_rendered = false;
            };
            HashMap<u64, HzbHistoryEntry> _hzb_history;

            RDG::RenderGraph* _rd_graph;
            Scope<RenderGraphTextureDebugger> _texture_debugger;

            Scope<EnvironmentSystem> _environment_system;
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
            BillboardMaterials _billboard_materials;
            Scope<WireFramePass> _wireframe_pass;
            Scope<HZBPass> _hzb_pass;
            Scope<DepthOnlyPass> _depth_only_pass;
            Vector<RenderPass *> _render_passes;
            RayTraceGI *_raytrace_gi = nullptr;
            RTXDI *_rtxdi = nullptr;
            DDGIFeature *_ddgi = nullptr;
            TerrainRenderer *_terrain_renderer = nullptr;
            FoliageRenderer *_foliage_renderer = nullptr;

            ResolvedRenderViewConfig _last_resolved_view_config{};

            struct RenderFeatureDeleter
            {
                void operator()(RenderFeature *feature) const;
            };

            struct RenderFeatureEntry
            {
                String _id;
                RenderFeature *_feature;
                std::unique_ptr<RenderFeature, RenderFeatureDeleter> _owner;
                bool _default_active = true;
            };

            Vector<RenderFeatureEntry> _features;
            Ref<RenderTexture> _presentation_texture;
            HashMap<u64, Ref<RenderTexture>> _presentation_texture_cache;
        };
    }
}// namespace Ailu
#pragma warning(pop)
#endif// !RENDERER_H__
