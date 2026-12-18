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

    private:
        friend class FoliageStagePass;
        void RecordStage(u32 stage, RDG::RenderGraph &graph, RenderPassContext &data);

        struct Impl;
        Scope<Impl> _impl;
    };
    }
}
