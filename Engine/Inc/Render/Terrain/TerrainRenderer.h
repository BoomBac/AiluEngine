#pragma once

#include "Render/Features/RenderFeature.h"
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

    struct TerrainRenderStatus
    {
        ObjectId _scene_identity = kInvalidObjectId;
        u64 _entity_identity = 0u;
        Guid _asset_guid = Guid::EmptyGuid();
        u64 _asset_revision = 0u;
        u64 _cpu_hash = 0u;
        u64 _instance_epoch = 0u;
        Math::Vector3f _translation = Math::Vector3f(0);
        f32 _lod_error = 0.0f;
        u32 _layer_mask = 0u;
        bool _cast_shadow = false;
        u64 _uploaded_revision = 0u;
        u64 _ready_revision = 0u;
        u64 _recorded_revision = 0u;
        u64 _recorded_view_id = 0u;
        u64 _frame_index = 0u;
        u32 _visible_patches = 0u;
        u32 _triangles = 0u;
        u32 _shadow_patches = 0u;
        u32 _incremental_updates = 0u;
        u32 _height_region_uploads = 0u;
        u32 _weight_region_uploads = 0u;
        u32 _texture_generations = 0u;
        u32 _preview_promotions = 0u;
        u64 _preview_generation = 0u;
        u64 _preview_sequence = 0u;
        u64 _preview_queued_sequence = 0u;
        u64 _preview_consumed_sequence = 0u;
        u64 _preview_recorded_sequence = 0u;
        u64 _preview_completed_sequence = 0u;
        bool _preview_active = false;
        ETerrainDerivedState _state = ETerrainDerivedState::kPending;
        String _error;
    };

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
