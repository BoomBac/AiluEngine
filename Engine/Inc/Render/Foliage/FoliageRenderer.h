#pragma once

#include "Render/Features/RenderFeature.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu
{
    namespace Render
    {
    struct SceneRenderData;
    class FoliageStagePass;

    struct FoliageViewStats
    {
        u32 _total_chunks = 0u;
        u32 _visible_chunks = 0u;
        u32 _visible_instances = 0u;
        u32 _shadow_chunks = 0u;
        u32 _shadow_instances = 0u;
        u32 _indirect_buckets = 0u;
        bool _gpu_driven = false;
    };

    struct FoliageViewGpuCullStats
    {
        u32 _input_instances = 0u;
        u32 _frustum_culled = 0u;
        u32 _distance_culled = 0u;
        u32 _hzb_culled = 0u;
        u32 _visible_instances = 0u;
        u32 _bucket_count = 0u;
        u32 _item_count = 0u;
        u32 _reserved = 0u;
    };

    struct FoliageGpuBucketReadback
    {
        u32 _lod_index = 0u;
        u32 _visible_offset = 0u;
        u32 _args_index = 0u;
        u32 _index_count = 0u;
        u32 _instance_count = 0u;
        u32 _start_index = 0u;
        i32 _base_vertex = 0;
        u32 _start_instance = 0u;
    };

    // Renderer-owned derived state for large-scale foliage chunks.
    // FoliageComponent snapshots remain CPU-side; GPU instance buffers upload only on revision changes.
    class AILU_API FoliageRenderer final : public RenderFeature
    {
    public:
        FoliageRenderer();
        ~FoliageRenderer();

        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        void PrepareResources(const SceneRenderData &scene, u64 frame_index);
        void PrepareView(RenderPassContext &data);
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &data,
                             const ResolvedRenderViewConfig &view_config) override;
        FoliageViewStats GetViewStats(u64 view_id) const;
        // Toggles the M3 GPU-driven indirect path; disabling keeps the M1 CPU chunk DrawIndexedInstanced path.
        void SetGpuDrivenEnabled(bool enabled);
        bool IsGpuDrivenEnabled() const;
        // Toggles historical HZB occlusion culling inside the GPU-driven path.
        void SetHistoryHzbEnabled(bool enabled);
        bool IsHistoryHzbEnabled() const;
        // Blocking GPU readback of the last submitted main-view cull stats/indirect arguments (test/inspection).
        bool ReadBackViewGpuStats(u64 view_id, FoliageViewGpuCullStats &out_stats,
                                  Vector<FoliageGpuBucketReadback> *out_buckets = nullptr);

    private:
        friend class FoliageStagePass;
        void RecordStage(u32 stage, RDG::RenderGraph &graph, RenderPassContext &data);

        struct Impl;
        Scope<Impl> _impl;
    };
    }
}
