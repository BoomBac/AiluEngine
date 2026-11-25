#pragma once
#ifndef __SURFEL_GI_FEATURE_H__
#define __SURFEL_GI_FEATURE_H__

#include "Assets/AssetRef.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/Features/RenderFeature.h"
#include "Render/Features/SurfelDebugData.h"
#include "Render/Shader.h"

#include <cstdint>

namespace Ailu::SceneManagement
{
    class Scene;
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

    class AILU_API SurfelDebugPass final : public RenderPass
    {
    public:
        explicit SurfelDebugPass(SurfelGIFeature &feature);
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

    private:
        SurfelGIFeature *_feature = nullptr;
    };

    // Debug host & future extension point for Surfel GI; production GI algorithm has been removed.
    class AILU_API SurfelGIFeature final : public RenderFeature
    {
        friend class SurfelDebugPass;

    public:
        SurfelGIFeature();
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                             const ResolvedRenderViewConfig &view_config) final;

        SurfelDebugSource &DebugSource() { return _debug_source; }
        const SurfelDebugSource &DebugSource() const { return _debug_source; }
        const SurfelDebugStats &DebugStats() const { return _debug_stats; }
        void LoadDefaultDebugFixture(const Vector3f &anchor = Vector3f::kZero);
        void ClearDebugFixture();

    private:
        void SyncSceneSettings(const SceneManagement::Scene &scene);

        SurfelGISettings _settings;
        SurfelDebugStats _debug_stats;
        bool _has_active_component = false;

        AssetRef<Shader> _debug_disk_shader;
        AssetRef<Shader> _coverage_debug_shader;
        AssetRef<Shader> _tile_grid_shader;
        AssetRef<ComputeShader> _debug_coverage_shader;
        ComputeShaderKernelId _debug_coverage_kernel = kInvalidComputeShaderKernelId;
        Ref<Material> _debug_disk_material;
        Ref<Material> _coverage_debug_material;
        Ref<Material> _tile_grid_material;
        SurfelDebugSource _debug_source;
        SurfelDebugPass _debug_pass;
    };
}

#endif // __SURFEL_GI_FEATURE_H__
