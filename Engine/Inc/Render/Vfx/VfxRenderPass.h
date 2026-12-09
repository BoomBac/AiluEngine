#pragma once
#include "Render/Features/RenderFeature.h"
#include "Render/Vfx/VfxRenderData.h"
#include <mutex>

namespace Ailu::Render
{
    inline constexpr u16 kVfxPassOrder = 485u;
    struct VfxRenderDiagnostics
    {
        u64 _view_id = 0u;
        u64 _particles = 0u;
        u64 _upload_bytes = 0u;
        u64 _invalid_particles = 0u;
        u64 _budget_dropped_particles = 0u;
        u64 _trail_points = 0u;
        u64 _trail_vertices = 0u;
        u64 _trail_indices = 0u;
        u64 _invalid_trail_points = 0u;
        u64 _degenerate_trail_segments = 0u;
        u64 _budget_dropped_trail_points = 0u;
        // Bounded per-View, per-draw provenance. Truncation does not change rendering or aggregate counters.
        Vector<VfxRenderDrawSource> _draw_sources;
        u32 _draw_sources_truncated = 0u;
        u32 _draws = 0u;
        u32 _culled_emitters = 0u;
        u32 _pending_materials = 0u;
        u32 _invalid_materials = 0u;
        u32 _missing_resources = 0u;
        u32 _soft_depth_unavailable = 0u;
    };
    class AILU_API VfxRenderPass : public RenderPass
    {
    public:
        VfxRenderPass();
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override;
        void Record(RDG::RenderGraph &graph, RenderPassContext &data, const Vector<Ref<const VfxCpuRenderSnapshot>> &snapshots);
        VfxRenderDiagnostics Diagnostics() const
        {
            std::lock_guard lock(_diagnostics_mutex);
            return _diagnostics;
        }

    private:
        Ref<Shader> _default_shader;
        Ref<Material> _default_material;
        mutable std::mutex _diagnostics_mutex;
        std::mutex _resource_mutex;
        VfxRenderDiagnostics _diagnostics;
    };
}// namespace Ailu::Render
