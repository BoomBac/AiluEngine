#pragma once

#include "Render/Features/RenderFeature.h"
#include "Render/Terrain/TerrainRenderStatus.h"
#include "Framework/Core/Containers/Vector.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainRuntime.h"
#include "Framework/Math/Guid.h"
#include <span>
#include "Framework/Math/Vector.hpp"

namespace Ailu::Render
{
    struct SceneRenderData;
    class TerrainStagePass;

    // Renderer-owned derived state. Published TerrainAsset snapshots remain CPU-only.
    class AILU_API TerrainRenderer final : public RenderFeature
    {
    public:
        TerrainRenderer();
        ~TerrainRenderer();
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        void PrepareResources(const SceneRenderData &scene, u64 frame_index);
        bool QueuePreviewUpdate(TerrainRenderUpdate update);
        bool TerminatePreview(TerrainRenderUpdate terminal);
        void PrepareView(RenderPassContext &data);
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &data, const ResolvedRenderViewConfig &view_config) override;
        Vector<TerrainRenderStatus> Statuses() const;
        // Owner/stable-point diagnostic control. -1 restores projected-error production selection.
        void SetFixedLodDebug(i32 lod);
        // Editor supplies its existing ID/depth attachments; this records normal depth-tested geometry, with no Scene access.
        void RecordPicking(RDG::RenderGraph &graph, RenderPassContext &data, RenderTexture *color, RenderTexture *depth);
        void RecordSelection(RDG::RenderGraph &graph, RenderPassContext &data, RDG::RGHandle &color, RDG::RGHandle depth,
                             std::span<const u64> selected_entities);

    private:
        friend class TerrainStagePass;
        void RecordStage(u32 stage, RDG::RenderGraph &graph, RenderPassContext &data);
        struct Impl;
        Scope<Impl> _impl;
    };
}
