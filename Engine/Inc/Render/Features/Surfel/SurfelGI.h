#pragma once
#ifndef __SURFEL_GI_FEATURE_H__
#define __SURFEL_GI_FEATURE_H__

#include "Assets/AssetRef.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/Features/RenderFeature.h"
#include "Render/Features/Surfel/SurfelDebugData.h"
#include "Render/Features/Surfel/SurfelSceneGeometry.h"
#include "Render/LightTransport/SurfelReferenceFill.h"
#include "Render/LightTransport/CpuTransportJobs.h"
#include "Render/Shader.h"
#include "Render/ShaderFeatureInterop.h"

#include <cstdint>
#include <memory>
#include <span>

namespace Ailu::SceneManagement
{
    class Scene;
    struct SceneLifetimeReference;
}

namespace Ailu::Render
{
    class SurfelGIFeature;

    struct SurfelGISettings
    {
        bool _enabled = true;
        bool _debug_draw_surfels = true;
        bool _debug_show_irradiance = false;
        bool _debug_opaque_disks = false;
        f32 _debug_irradiance_exposure = 1.0f;
        u32 _debug_lighting_mode = 0u;
        bool _debug_coverage = false;
        bool _debug_draw_tile_grid = false;
        i32 _debug_cascade = -1;
    };

    // Debug-only fixture diagnostics; does not represent production GI state.
    struct SurfelDebugStats
    {
        u32 _fixture_point_count = 0u;
        u32 _fixture_buffer_bytes = 0u;
        u32 _rendered_disk_count = 0u;
        bool _coverage_active = false;
        bool _tile_grid_active = false;
    };

    struct SurfelStaticBuildStats
    {
        SurfelSceneGeometryStats _scene;
        SurfelCandidateBuildStats _candidates;
        SurfelPlacementStats _placement;
        String _message = "Not built";
        bool _has_result = false;
        bool _last_build_succeeded = false;
        u64 _build_serial = 0u;
        double _extraction_ms = 0.0;
        double _candidate_ms = 0.0;
        double _total_ms = 0.0;
    };

    class AILU_API SurfelPreparePass final : public RenderPass
    {
    public:
        explicit SurfelPreparePass(SurfelGIFeature &feature);
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

    private:
        SurfelGIFeature *_feature = nullptr;
    };

    class AILU_API SurfelDebugPass final : public RenderPass
    {
    public:
        explicit SurfelDebugPass(SurfelGIFeature &feature);
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

    private:
        SurfelGIFeature *_feature = nullptr;
    };

    // CPU static buffer producer and Debug host; lighting/reconstruction are implemented by the shader consumer.
    class AILU_API SurfelGIFeature final : public RenderFeature
    {
        friend class SurfelDebugPass;
        friend class SurfelPreparePass;

    public:
        SurfelGIFeature();
        ~SurfelGIFeature() override;
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                             const ResolvedRenderViewConfig &view_config) final;

        SurfelDebugSource &DebugSource() { return _debug_source; }
        const SurfelDebugSource &DebugSource() const { return _debug_source; }
        const SurfelDebugStats &DebugStats() const { return _debug_stats; }
        void LoadDefaultDebugFixture(const Vector3f &anchor = Vector3f::kZero);
        void ClearDebugFixture();

        // Caller joins pending render recording before these owner-thread operations (Inspector/automation).
        SurfelPlacementConfig &StaticPlacementConfig() { return _static_config; }
        const SurfelPlacementConfig &StaticPlacementConfig() const { return _static_config; }
        const SurfelStaticBuildStats &StaticBuildStats() const { return _static_stats; }
        bool RebuildStatic(const SceneManagement::Scene &scene);
        void SynchronizeStaticScene(const SceneManagement::Scene &scene);
        bool SetStaticDebugDiskRadius(f32 radius);
        f32 StaticDebugDiskRadius() const { return _static_debug_disk_radius; }
        u64 StaticGeometryChecksum() const;
        u64 ReferenceLightingHash() const;
        std::span<const Surfel> StaticSurfelData() const { return _gpu_surfels; }
        LightTransport::SurfelReferenceSettings &ReferenceConfig() { return _reference_config; }
        const LightTransport::SurfelReferenceSettings &ReferenceConfig() const { return _reference_config; }
        const LightTransport::SurfelReferenceFillResult &ReferenceStats() const { return _reference_result; }
        const String &ReferenceLastMessage() const { return _reference_last_message; }
        bool ReferenceLastSucceeded() const
        {
            return _reference_last_succeeded && !_reference_stale &&
                   (!_reference_result._success ||
                    (_reference_result._point_revision == _debug_source.PointRevision() &&
                     _reference_result._settings._mode == _reference_config._mode));
        }
        using ReferenceCompletionCallback = std::function<void(u64, bool, const String &)>;
        // Progress is worker-safe state notification only; callbacks must not access UI/Scene/Feature objects.
        using ReferenceProgressCallback = std::function<void(u64, u64)>;
        // True means accepted. Scene extraction stays on the owner thread; tracing and filling finish asynchronously.
        bool FillReference(const SceneManagement::Scene *scene, String &error,
                           ReferenceCompletionCallback completion = {}, ReferenceProgressCallback progress = {});
        bool ReferencePending() const { return _reference_job.IsValid(); }
        u64 ReferenceRequestId() const { return _reference_request_id; }
        u64 ReferenceCompletedSamples() const;
        u64 ReferenceTotalSamples() const;
        // Nonblocking unless a ready result needs the existing main/render publication synchronization.
        void PollReferenceFill();
        void CancelReferenceFill();
        void ResetReference();
        bool ExportReference(const String &path, String &error) const;
        // Runtime 48B records. Count stays zero while a rebuilt snapshot is waiting for its upload.
        GPUBuffer *SurfelBuffer() const { return _surfel_buffer.get(); }
        u32 SurfelCount() const
        {
            return _surfel_buffer != nullptr && !_surfel_buffer_dirty && _surfel_buffer->IsReady()
                ? static_cast<u32>(_gpu_surfels.size()) : 0u;
        }
        u32 SurfelBufferCapacity() const { return _surfel_buffer_capacity; }

    private:
        struct ReferenceCompletionOwner;
        bool PublishReferenceResult(LightTransport::SurfelReferenceFillResult candidate, const SceneManagement::Scene *scene, String &error);
        void NotifyReferenceCompletion(u64 request_id, bool success, const String &message);
        void SyncSceneSettings(const SceneManagement::Scene &scene);
        void PrepareDeferredLighting(RDG::RenderGraph &graph, RenderPassContext &rendering_data);
        bool UploadSurfelsIfDirty();

        SurfelGISettings _settings;
        SurfelDebugStats _debug_stats;
        bool _has_active_component = false;
        SurfelPlacementConfig _static_config;
        SurfelStaticBuildStats _static_stats;
        LightTransport::SurfelReferenceSettings _reference_config;
        LightTransport::SurfelReferenceFillResult _reference_result;
        LightTransport::CpuSurfelFillJob _reference_job;
        std::shared_ptr<ReferenceCompletionOwner> _reference_completion_owner;
        ReferenceCompletionCallback _reference_completion;
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _pending_reference_scene;
        u64 _reference_request_id = 0u;
        u64 _reference_completed_samples = 0u;
        u64 _reference_total_samples = 0u;
        double _reference_prepare_ms = 0.0;
        u64 _pending_reference_scene_edit_revision = 0u;
        u64 _pending_reference_point_revision = 0u;
        bool _pending_reference_scene_bound = false;
        bool _reference_stopping = false;
        String _reference_last_message = "Not filled";
        bool _reference_last_succeeded = false;
        bool _reference_scene_bound = false;
        bool _reference_stale = false;
        u64 _reference_scene_edit_revision = 0u;
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _reference_scene;
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _static_scene;
        std::vector<SurfelCandidate> _static_surfels;
        f32 _static_debug_disk_radius = 0.1f;
        Vector<Surfel> _gpu_surfels;
        Ref<GPUBuffer> _surfel_buffer;
        u32 _surfel_buffer_capacity = 0u;
        bool _surfel_buffer_dirty = false;

        AssetRef<Shader> _debug_disk_shader;
        AssetRef<Shader> _coverage_debug_shader;
        AssetRef<Shader> _tile_grid_shader;
        AssetRef<ComputeShader> _debug_coverage_shader;
        ComputeShaderKernelId _debug_coverage_kernel = kInvalidComputeShaderKernelId;
        Ref<Material> _debug_disk_material;
        Ref<Material> _coverage_debug_material;
        Ref<Material> _tile_grid_material;
        SurfelDebugSource _debug_source;
        SurfelPreparePass _prepare_pass;
        SurfelDebugPass _debug_pass;
    };
}

#endif // __SURFEL_GI_FEATURE_H__
