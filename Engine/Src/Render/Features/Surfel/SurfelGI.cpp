#include "Render/Features/Surfel/SurfelGI.h"

#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Log.h"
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
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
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
        : RenderFeature("SurfelGI"), _prepare_pass(*this), _debug_pass(*this)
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
        ClearDebugFixture();
        const u32 current_frame = g_pGfxContext != nullptr ? static_cast<u32>(g_pGfxContext->GetFrameCount()) : 0u;
        _debug_source.LoadDefaultFixture(anchor, current_frame);
        _debug_stats._fixture_point_count = _debug_source.PointCount();
        _debug_stats._fixture_buffer_bytes = _debug_source.Capacity() * sizeof(SurfelDebugData);
    }

    void SurfelGIFeature::ClearDebugFixture()
    {
        _debug_source.Clear();
        _static_scene.reset();
        _static_surfels.clear();
        _gpu_surfels.clear();
        _surfel_buffer.reset();
        _surfel_buffer_capacity = 0u;
        _surfel_buffer_dirty = false;
        const u64 build_serial = _static_stats._build_serial;
        _static_stats = {};
        _static_stats._build_serial = build_serial;
        _debug_stats._fixture_point_count = 0u;
        _debug_stats._fixture_buffer_bytes = 0u;
        _debug_stats._rendered_disk_count = 0u;
    }

    void SurfelGIFeature::SynchronizeStaticScene(const SceneManagement::Scene &scene)
    {
        if (!_static_stats._has_result)
            return;
        const auto owner = _static_scene.lock();
        const auto current = scene.LifetimeReference().lock();
        if (!owner || owner != current || owner->_scene != &scene)
        {
            ClearDebugFixture();
            _static_stats._message = "Scene changed; rebuild";
        }
    }

    bool SurfelGIFeature::RebuildStatic(const SceneManagement::Scene &scene)
    {
        using Clock = std::chrono::steady_clock;
        SynchronizeStaticScene(scene);
        const auto start = Clock::now();
        SurfelStaticBuildStats attempt;
        attempt._build_serial = _static_stats._build_serial + 1u;
        auto fail = [&](const String &message)
        {
            attempt._message = message;
            attempt._has_result = _static_stats._has_result;
            attempt._total_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            _static_stats = std::move(attempt);
            LOG_WARNING("CPU Surfel build failed: {} (previous snapshot retained: {})", message, _static_stats._has_result);
            return false;
        };
        try
        {
            const auto scene_reference = scene.LifetimeReference();
            if (!std::isfinite(_static_config._sample_spacing) || _static_config._sample_spacing < 1e-6f ||
                _static_config._max_candidate_count == 0u || _static_config._max_candidate_count > std::numeric_limits<u32>::max() ||
                _static_config._max_surfel_count == 0u || _static_config._max_surfel_count > std::numeric_limits<u32>::max())
                return fail("Invalid spacing or budget");

            auto geometry = ExtractStaticSurfelTriangles(scene);
            attempt._scene = geometry._stats;
            attempt._extraction_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            if (!geometry._success)
                return fail(geometry._error);
            if (geometry._triangles.empty())
                return fail("No opaque static geometry");

            SurfelCandidateConfig candidate_config;
            candidate_config._sample_spacing = _static_config._sample_spacing;
            candidate_config._max_candidate_count = _static_config._max_candidate_count;
            const auto candidate_start = Clock::now();
            auto candidates = GenerateSurfelCandidates(geometry._triangles, candidate_config);
            attempt._candidates = candidates._stats;
            attempt._candidate_ms = std::chrono::duration<double, std::milli>(Clock::now() - candidate_start).count();
            if (!candidates.Succeeded())
                return fail(SurfelCandidateBuildErrorToString(candidates._error));

            auto placement_config = _static_config;
            placement_config._max_surfel_count = std::min(placement_config._max_surfel_count, size_t(SurfelDebugSource::kMaxDebugSurfels));
            auto placement = PlaceStaticSurfels(candidates._candidates, placement_config);
            attempt._placement = std::move(placement._stats);
            if (!placement.Succeeded())
                return fail(SurfelPlacementErrorToString(placement._error));

            Vector<SurfelDebugData> points;
            points.reserve(placement._surfels.size());
            Vector<Surfel> gpu_surfels;
            gpu_surfels.reserve(placement._surfels.size());
            for (const auto &surfel : placement._surfels)
            {
                SurfelDebugData point{};
                point._position = surfel._position;
                point._normal = surfel._normal;
                point._radius = _static_debug_disk_radius; // Debug support only; never controls placement spacing.
                points.push_back(point); // Zeroed lighting history belongs to this new stable index.
                Surfel gpu_surfel{};
                gpu_surfel._position = surfel._position;
                gpu_surfel._spacing = placement_config._sample_spacing;
                gpu_surfel._normal = surfel._normal;
                gpu_surfel._surface_id = surfel._surface_id;
                gpu_surfel._irradiance = Vector3f::kZero;
                gpu_surfel._sample_count = 0u;
                gpu_surfels.push_back(gpu_surfel);
            }
            attempt._message = "Ready (static snapshot)";
            attempt._has_result = true;
            attempt._last_build_succeeded = true;
            attempt._total_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            // All CPU validation/allocation precedes replacement. SetPoints cannot clamp this capacity-checked result.
            _debug_source.SetPoints(points);
            _static_surfels = std::move(placement._surfels);
            _gpu_surfels = std::move(gpu_surfels);
            _surfel_buffer_dirty = true;
            _static_scene = scene_reference;
            _static_stats = std::move(attempt);
            _debug_stats._fixture_point_count = _debug_source.PointCount();
            LOG_INFO("CPU Surfel build: {} triangles, {} candidates, {} surfels, {} ms", _static_stats._scene._source_triangles,
                     _static_stats._candidates._candidate_count, _debug_source.PointCount(), _static_stats._total_ms);
            return true;
        }
        catch (const std::bad_alloc &)
        {
            return fail("CPU allocation failed");
        }
        catch (const std::exception &error)
        {
            LOG_WARNING("CPU Surfel exception: {}", error.what());
            return fail("CPU build exception");
        }
    }

    bool SurfelGIFeature::SetStaticDebugDiskRadius(f32 radius)
    {
        if (!std::isfinite(radius) || radius <= 0.0f)
            return false;
        _static_debug_disk_radius = radius;
        if (_static_stats._has_result)
            _debug_source.SetDiskRadius(radius);
        return true;
    }

    u64 SurfelGIFeature::StaticGeometryChecksum() const
    {
        if (!_static_stats._has_result)
            return 0u;
        u64 hash = 14695981039346656037ull;
        auto append = [&hash](u32 value)
        {
            for (u32 byte = 0u; byte < 4u; ++byte)
            {
                hash ^= (value >> (byte * 8u)) & 255u;
                hash *= 1099511628211ull;
            }
        };
        append(_debug_source.PointCount());
        u32 index = 0u;
        for (const auto &point : _debug_source.Points())
        {
            append(index++);
            for (const f32 value : {point._position.x, point._position.y, point._position.z, point._normal.x, point._normal.y, point._normal.z})
                append(std::bit_cast<u32>(value));
        }
        for (const auto &surfel : _static_surfels)
        {
            append(surfel._surface_id);
            append(surfel._source_triangle);
        }
        return hash;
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

        SynchronizeStaticScene(*rendering_data._scene_data._scene);
        SyncSceneSettings(*rendering_data._scene_data._scene);
        if (!_has_active_component)
            return;

        renderer.EnqueuePass(&_prepare_pass);
        if (_settings._debug_draw_surfels || _settings._debug_coverage || _settings._debug_draw_tile_grid)
            renderer.EnqueuePass(&_debug_pass);
    }

    bool SurfelGIFeature::UploadSurfelsIfDirty()
    {
        if (_gpu_surfels.empty())
            return false;
        const u32 count = static_cast<u32>(_gpu_surfels.size());
        if (_surfel_buffer == nullptr || _surfel_buffer_capacity < count)
        {
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(Surfel);
            desc._element_num = count;
            desc._size = count * desc._element_size;
            desc._is_readable = false;
            desc._is_random_write = true;
            desc._is_create_srv = true;
            desc._is_create_uav = true; // Future lighting writers must declare their UAV access in RenderGraph.
            auto buffer = GPUBuffer::Create(desc, "SurfelGI_Surfels");
            if (buffer == nullptr)
                return false;
            _surfel_buffer = std::move(buffer);
            _surfel_buffer_capacity = count;
            _surfel_buffer_dirty = true;
        }
        if (_surfel_buffer_dirty)
        {
            Vector<Surfel> upload(_surfel_buffer_capacity);
            std::copy(_gpu_surfels.begin(), _gpu_surfels.end(), upload.begin());
            _surfel_buffer->SetPersistentData(reinterpret_cast<const u8 *>(upload.data()), static_cast<u32>(upload.size() * sizeof(Surfel)));
            _surfel_buffer_dirty = false;
        }
        return _surfel_buffer->IsReady();
    }

    void SurfelGIFeature::PrepareDeferredLighting(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        auto &lighting = rendering_data._rg_handles._surfel_lighting;
        lighting = {};
        if (!_static_stats._has_result || !UploadSurfelsIfDirty())
            return;
        lighting._buffer = _surfel_buffer;
        lighting._buffer_handle = graph.Import(_surfel_buffer.get());
        lighting._surfel_count = static_cast<u32>(_gpu_surfels.size());
    }

    SurfelPreparePass::SurfelPreparePass(SurfelGIFeature &feature)
        : RenderPass("Surfel Prepare"), _feature(&feature)
    {
        _event = ERenderPassEvent::kBeforeDeferedLighting;
    }

    void SurfelPreparePass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        _feature->PrepareDeferredLighting(graph, rendering_data);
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
