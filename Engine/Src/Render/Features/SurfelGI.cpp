#include "Render/Features/SurfelGI.h"

#include "Framework/Common/ResourceMgr.h"
#include "Framework/Math/MatrixMath.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kMaxCascadeCount = 5u;

        const ShaderPropertyId kCameraDepthTexturePropertyId = Shader::PropertyID("_CameraDepthTexture");
        const ShaderPropertyId kCameraNormalsTexturePropertyId = Shader::PropertyID("_CameraNormalsTexture");
        const ShaderPropertyId kDebugCascadePropertyId = Shader::PropertyID("_DebugCascade");
        const ShaderPropertyId kDebugShowIrradiancePropertyId = Shader::PropertyID("_DebugShowIrradiance");
        const ShaderPropertyId kDebugOpaqueDisksPropertyId = Shader::PropertyID("_DebugOpaqueDisks");
        const ShaderPropertyId kDebugIrradianceExposurePropertyId = Shader::PropertyID("_DebugIrradianceExposure");
        const ShaderPropertyId kDebugLightingModePropertyId = Shader::PropertyID("_DebugLightingMode");
        const ShaderPropertyId kDebugFrameIndexPropertyId = Shader::PropertyID("_DebugFrameIndex");
    }// namespace

    SurfelGIFeature::SurfelGIFeature()
        : RenderFeature("SurfelGI"), _debug_pass(*this)
    {
        _debug_disk_shader = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/surfel_debug_disk.alasset");
        _coverage_debug_shader = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/surfel_coverage_debug.alasset");
        _tile_grid_shader = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/surfel_tile_grid.alasset");
        _debug_coverage_shader = ResourceMgr::Get().LoadAssetRef<ComputeShader>(
            "Shaders/hlsl/Compute/surfel_debug_coverage.alasset");
        if (_debug_coverage_shader != nullptr)
            _debug_coverage_kernel = _debug_coverage_shader->FindKernel("SurfelDebugCoverageCS");

        if (_debug_disk_shader != nullptr)
            _debug_disk_material = MakeRef<Material>(_debug_disk_shader.get(), "Runtime/SurfelDebugDisk");
        if (_coverage_debug_shader != nullptr)
            _coverage_debug_material = MakeRef<Material>(_coverage_debug_shader.get(), "Runtime/SurfelCoverageDebug");
        if (_tile_grid_shader != nullptr)
            _tile_grid_material = MakeRef<Material>(_tile_grid_shader.get(), "Runtime/SurfelTileGrid");
    }

    bool SurfelGIFeature::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._purpose == ERenderPurpose::kCamera && !view_config._is_cubemap &&
               view_config._path == ERenderPath::kDeferred;
    }

    void SurfelGIFeature::LoadDefaultDebugFixture(const Vector3f &anchor)
    {
        const u32 current_frame = g_pGfxContext != nullptr ? static_cast<u32>(g_pGfxContext->GetFrameCount()) : 0u;
        _debug_source.LoadDefaultFixture(anchor, current_frame);
        _debug_stats._fixture_point_count = _debug_source.PointCount();
        _debug_stats._fixture_buffer_bytes = _debug_source.Capacity() * sizeof(SurfelDebugData);
    }

    void SurfelGIFeature::ClearDebugFixture()
    {
        _debug_source.Clear();
        _debug_stats._fixture_point_count = 0u;
        _debug_stats._fixture_buffer_bytes = 0u;
        _debug_stats._rendered_disk_count = 0u;
    }

    void SurfelGIFeature::SyncSceneSettings(const SceneManagement::Scene &scene)
    {
        _has_active_component = false;
        const auto &registry = scene.GetRegister();
        u32 component_index = 0u;
        for (const auto &component : registry.View<ECS::SurfelGIComponent>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::SurfelGIComponent>(component_index++);
            component._spawn_once_requested = false;
            if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::SurfelGIComponent>(entity) ||
                !component._enabled)
            {
                continue;
            }

            _settings._enabled = component._enabled;
            _settings._debug_draw_surfels = component._debug_draw_surfels;
            _settings._debug_coverage = component._debug_coverage;
            _settings._debug_draw_tile_grid = component._debug_draw_tile_grid;
            _settings._debug_show_irradiance = component._debug_show_irradiance;
            _settings._debug_lighting_mode = std::min(component._debug_lighting_mode, 3u);
            _settings._debug_opaque_disks = component._debug_opaque_disks;
            _settings._debug_irradiance_exposure = std::isfinite(component._debug_irradiance_exposure)
                ? std::max(component._debug_irradiance_exposure, 0.0f)
                : 1.0f;
            _settings._debug_cascade =
                std::clamp(component._debug_cascade, -1, static_cast<i32>(kMaxCascadeCount - 1u));
            _has_active_component = true;
            return;
        }
    }

    void SurfelGIFeature::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                          const ResolvedRenderViewConfig &view_config)
    {
        _debug_stats._fixture_point_count = _debug_source.PointCount();
        _debug_stats._fixture_buffer_bytes = _debug_source.Capacity() * sizeof(SurfelDebugData);
        _debug_stats._rendered_disk_count = 0u;
        _debug_stats._coverage_active = false;
        _debug_stats._tile_grid_active = false;

        if (view_config._purpose != ERenderPurpose::kCamera || view_config._is_cubemap)
            return;
        if (!IsActive() || rendering_data._scene_data._scene == nullptr || rendering_data._view._camera == nullptr)
            return;

        SyncSceneSettings(*rendering_data._scene_data._scene);
        if (!_has_active_component)
            return;

        if (_settings._debug_draw_surfels || _settings._debug_coverage || _settings._debug_draw_tile_grid)
            renderer.EnqueuePass(&_debug_pass);
    }

    SurfelDebugPass::SurfelDebugPass(SurfelGIFeature &feature)
        : RenderPass("Surfel Debug"), _feature(&feature)
    {
        _event = ERenderPassEvent::kAfterRender;
    }

    void SurfelDebugPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (_feature == nullptr || rendering_data._view._camera == nullptr)
            return;

        const u32 point_count = _feature->_debug_source.PointCount();
        const bool points_ready = point_count > 0u && _feature->_debug_source.UploadIfDirty();
        const bool draw_surfels = _feature->_settings._debug_draw_surfels && points_ready &&
                                  _feature->_debug_disk_material != nullptr &&
                                  rendering_data.FinalDepthHandle().IsValid();
        const bool draw_tile_grid = _feature->_settings._debug_draw_tile_grid &&
                                    _feature->_tile_grid_material != nullptr &&
                                    rendering_data._rg_handles._depth_tex.IsValid();

        auto *cov_cs = _feature->_debug_coverage_shader.get();
        const auto cov_kernel = _feature->_debug_coverage_kernel;
        const bool cov_shader_ready = cov_cs != nullptr && cov_cs->IsKernelValid(cov_kernel) &&
            cov_cs->GetKernelVariantCompilationState(cov_kernel, cov_cs->ActiveVariant(cov_kernel)) ==
                EShaderVariantState::kReady;
        const bool draw_coverage = _feature->_settings._debug_coverage &&
                                   _feature->_coverage_debug_material != nullptr && cov_shader_ready &&
                                   rendering_data._rg_handles._depth_tex.IsValid() &&
                                   rendering_data._rg_handles._gbuffers[0].IsValid() &&
                                   (point_count == 0u ? _feature->_debug_source.EnsureDummyBufferReady() : points_ready);

        _feature->_debug_stats._fixture_point_count = point_count;
        _feature->_debug_stats._fixture_buffer_bytes =
            _feature->_debug_source.Capacity() * sizeof(SurfelDebugData);
        _feature->_debug_stats._rendered_disk_count = draw_surfels ? point_count : 0u;
        _feature->_debug_stats._coverage_active = draw_coverage;
        _feature->_debug_stats._tile_grid_active = draw_tile_grid;

        if (!draw_coverage && !draw_tile_grid && !draw_surfels)
            return;

        auto coverage_handle_ptr = std::make_shared<RDG::RGHandle>();
        if (draw_coverage)
        {
            TextureDesc coverage_desc(rendering_data._view._width, rendering_data._view._height, ERenderTargetFormat::kRFloat);
            coverage_desc._is_random_access = true;
            coverage_desc._mip_num = 1u;
            RDG::RGHandle cov_points_handle = graph.Import(_feature->_debug_source.CoverageBuffer());
            graph.AddPass("Surfel Debug Coverage", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, coverage_handle_ptr, cov_points_handle, coverage_desc](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(rendering_data._rg_handles._depth_tex, EResourceUsage::kReadSRV);
                    builder.Read(rendering_data._rg_handles._gbuffers[0], EResourceUsage::kReadSRV);
                    builder.Read(cov_points_handle, EResourceUsage::kReadSRV);
                    *coverage_handle_ptr = builder.AllocTexture(coverage_desc, "SurfelGI_DebugCoverage");
                    *coverage_handle_ptr = builder.Write(*coverage_handle_ptr, EResourceUsage::kWriteUAV);
                },
                [this, coverage_handle_ptr, point_count](RDG::RenderGraph &graph, CommandBuffer *cmd,
                                                         const RenderPassContext &data)
                {
                    auto *shader = _feature->_debug_coverage_shader.get();
                    const auto kernel = _feature->_debug_coverage_kernel;
                    shader->SetBuffer(kernel, "_DebugSurfelPool", _feature->_debug_source.CoverageBuffer());
                    shader->SetMatrix("_DebugCoverageInvVP", MatrixInverse(data._view._camera->GetViewProjJittered()));
                    shader->SetVector("_DebugCoverageSize", Vector4f(
                        static_cast<f32>(data._view._width), static_cast<f32>(data._view._height),
                        1.0f / static_cast<f32>(std::max(data._view._width, 1u)),
                        1.0f / static_cast<f32>(std::max(data._view._height, 1u))));
                    shader->SetInt("_DebugSurfelCount", static_cast<i32>(point_count));
                    shader->SetTexture(kernel, kCameraDepthTexturePropertyId,
                                       graph.Resolve<Texture>(data._rg_handles._depth_tex));
                    shader->SetTexture(kernel, kCameraNormalsTexturePropertyId,
                                       graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    shader->SetTexture(kernel, "_DebugCoverageTexture",
                                       graph.Resolve<Texture>(*coverage_handle_ptr));
                    const auto [gx, gy, gz] = shader->CalculateDispatchNum(kernel, data._view._width, data._view._height, 1u);
                    cmd->Dispatch(shader, kernel, gx, gy, gz);
                });
        }

        const RDG::RGHandle coverage_handle = *coverage_handle_ptr;
        RDG::RGHandle color_target = rendering_data.FinalColorHandle();
        RDG::RGHandle depth_target = rendering_data.FinalDepthHandle();
        RDG::RGHandle tile_grid_source = rendering_data._rg_handles._depth_tex;
        RDG::RGHandle debug_points_handle;
        if (draw_surfels)
            debug_points_handle = graph.Import(_feature->_debug_source.Buffer());

        graph.AddPass("Surfel Debug Overlay", RDG::PassDesc(),
            [&, draw_coverage, draw_tile_grid, draw_surfels, coverage_handle](RDG::RenderGraphBuilder &builder)
            {
                if (draw_coverage)
                    builder.Read(coverage_handle, EResourceUsage::kReadSRV);
                if (draw_tile_grid)
                    builder.Read(tile_grid_source, EResourceUsage::kReadSRV);
                if (draw_surfels)
                {
                    builder.Read(debug_points_handle, EResourceUsage::kReadSRV);
                    builder.Read(depth_target, EResourceUsage::kDSV);
                }
                builder.Read(color_target, EResourceUsage::kWriteRTV);
                color_target = builder.Write(color_target, EResourceUsage::kWriteRTV);
                rendering_data.FinalColorHandle() = color_target;
                if (draw_surfels)
                {
                    depth_target = builder.Write(depth_target, EResourceUsage::kDSV);
                    rendering_data.FinalDepthHandle() = depth_target;
                }
            },
            [this, coverage_handle, tile_grid_source, draw_coverage, draw_tile_grid, draw_surfels, point_count]
            (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                if (draw_coverage && _feature->_coverage_debug_material != nullptr)
                {
                    cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->Blit(coverage_handle, data.FinalColorHandle(), _feature->_coverage_debug_material.get());
                }

                if (draw_surfels)
                {
                    auto *mat = _feature->_debug_disk_material.get();
                    mat->SetBuffer("_DebugSurfelPool", _feature->_debug_source.Buffer());
                    mat->SetInt(kDebugCascadePropertyId, _feature->_settings._debug_cascade);
                    mat->SetInt(kDebugShowIrradiancePropertyId,
                                _feature->_settings._debug_show_irradiance ? 1 : 0);
                    mat->SetInt(kDebugOpaqueDisksPropertyId,
                                _feature->_settings._debug_opaque_disks ? 1 : 0);
                    mat->SetFloat(kDebugIrradianceExposurePropertyId,
                                  _feature->_settings._debug_irradiance_exposure);
                    mat->SetInt(kDebugLightingModePropertyId,
                                static_cast<i32>(_feature->_settings._debug_lighting_mode));
                    mat->SetInt(kDebugFrameIndexPropertyId,
                                g_pGfxContext != nullptr ? static_cast<i32>(g_pGfxContext->GetFrameCount()) : 0);
                    cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTargetLoadAction(data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(data.FinalColorHandle(), data.FinalDepthHandle());
                    const TextureDesc color_desc = graph.GetTextureDesc(data.FinalColorHandle());
                    cmd->SetViewport(Rect(0, 0, color_desc._width, color_desc._height));
                    cmd->SetScissorRect(Rect(0, 0, color_desc._width, color_desc._height));
                    cmd->DrawProcedural(mat, 0u, 48u, point_count);
                }

                if (draw_tile_grid)
                {
                    cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->Blit(tile_grid_source, data.FinalColorHandle(), _feature->_tile_grid_material.get());
                }
            });
    }
}
