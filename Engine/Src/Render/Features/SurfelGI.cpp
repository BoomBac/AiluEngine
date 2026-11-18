#include "Render/Features/SurfelGI.h"
#include "Animation/SkinningSystem.h"

#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Math/MatrixMath.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/ShaderInterop.h"
#include "Render/Texture.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kMaxCascadeCount = 5u;
        constexpr u32 kMaxNeighborCells = 27u;
        constexpr u32 kScanBlockSize = 1024u;
        constexpr u32 kScanFinalizeThreadCount = 256u;
        constexpr u32 kMaxScanBlockCount = 2048u;
        constexpr f32 kPi = 3.14159265358979323846f;

        const ShaderPropertyId kGridInfoPropertyId = Shader::PropertyID("_GridInfo");
        const ShaderPropertyId kSurfelParamsPropertyId = Shader::PropertyID("_SurfelParams");
        const ShaderPropertyId kSpawnParamsPropertyId = Shader::PropertyID("_SpawnParams");
        const ShaderPropertyId kCameraParamsPropertyId = Shader::PropertyID("_CameraParams");
        const ShaderPropertyId kGridResolutionPropertyId = Shader::PropertyID("_GridResolution");
        const ShaderPropertyId kCascadeCountPropertyId = Shader::PropertyID("_CascadeCount");
        const ShaderPropertyId kMaxSurfelCountPropertyId = Shader::PropertyID("_MaxSurfelCount");
        const ShaderPropertyId kMaxSpawnPerFramePropertyId = Shader::PropertyID("_MaxSpawnPerFrame");
        const ShaderPropertyId kCandidateCapacityPropertyId = Shader::PropertyID("_CandidateCapacity");
        const ShaderPropertyId kSurfelPoolPropertyId = Shader::PropertyID("_SurfelPool");
        const ShaderPropertyId kSurfelLightingPropertyId = Shader::PropertyID("_SurfelLighting");
        const ShaderPropertyId kSurfelLightingWritePropertyId = Shader::PropertyID("_SurfelLightingWrite");
        const ShaderPropertyId kSurfelPoolWritePropertyId = Shader::PropertyID("_SurfelPoolWrite");
        const ShaderPropertyId kSurfelStateReadPropertyId = Shader::PropertyID("_SurfelStateRead");
        const ShaderPropertyId kSurfelStatePropertyId = Shader::PropertyID("_SurfelState");
        const ShaderPropertyId kSurfelFreeListPropertyId = Shader::PropertyID("_SurfelFreeList");
        const ShaderPropertyId kSurfelDeferredFreeListPropertyId = Shader::PropertyID("_SurfelDeferredFreeList");
        const ShaderPropertyId kSurfelDeferredFreeListReadPropertyId =
            Shader::PropertyID("_SurfelDeferredFreeListRead");
        const ShaderPropertyId kSurfelFrameStatePropertyId = Shader::PropertyID("_SurfelFrameState");
        const ShaderPropertyId kSurfelCandidatesPropertyId = Shader::PropertyID("_SurfelCandidates");
        const ShaderPropertyId kCandidateStatePropertyId = Shader::PropertyID("_CandidateState");
        const ShaderPropertyId kSpawnOccupancyPropertyId = Shader::PropertyID("_SpawnOccupancy");
        const ShaderPropertyId kGridCellsPropertyId = Shader::PropertyID("_GridCells");
        const ShaderPropertyId kGridCellsReadPropertyId = Shader::PropertyID("_GridCellsRead");
        const ShaderPropertyId kGridWriteCountersPropertyId = Shader::PropertyID("_GridWriteCounters");
        const ShaderPropertyId kGridIndicesPropertyId = Shader::PropertyID("_GridIndices");
        const ShaderPropertyId kGridIndicesReadPropertyId = Shader::PropertyID("_GridIndicesRead");
        const ShaderPropertyId kGridBlockPrefixPropertyId = Shader::PropertyID("_GridBlockPrefix");
        const ShaderPropertyId kQueryGridCellsPropertyId = Shader::PropertyID("_QueryGridCells");
        const ShaderPropertyId kQueryGridWriteCountersPropertyId = Shader::PropertyID("_QueryGridWriteCounters");
        const ShaderPropertyId kQueryGridIndicesPropertyId = Shader::PropertyID("_QueryGridIndices");
        const ShaderPropertyId kQueryGridBlockPrefixPropertyId = Shader::PropertyID("_QueryGridBlockPrefix");
        const ShaderPropertyId kQueryDebugCountersPropertyId = Shader::PropertyID("_SurfelQueryDebugCounters");
        const ShaderPropertyId kSurfelDispatchArgsPropertyId = Shader::PropertyID("_SurfelDispatchArgs");
        const ShaderPropertyId kDrawArgsPropertyId = Shader::PropertyID("_DrawArgs");
        const ShaderPropertyId kCameraDepthTexturePropertyId = Shader::PropertyID("_CameraDepthTexture");
        const ShaderPropertyId kCameraNormalsTexturePropertyId = Shader::PropertyID("_CameraNormalsTexture");
        const ShaderPropertyId kCoverageTexturePropertyId = Shader::PropertyID("_CoverageTexture");
        const ShaderPropertyId kBlueNoiseTexturePropertyId = Shader::PropertyID("_BlueNoiseTexture");
        const ShaderPropertyId kDebugCascadePropertyId = Shader::PropertyID("_DebugCascade");
        const ShaderPropertyId kDebugShowIrradiancePropertyId = Shader::PropertyID("_DebugShowIrradiance");
        const ShaderPropertyId kDebugOpaqueDisksPropertyId = Shader::PropertyID("_DebugOpaqueDisks");
        const ShaderPropertyId kDebugIrradianceExposurePropertyId = Shader::PropertyID("_DebugIrradianceExposure");
        const ShaderPropertyId kDebugLightingModePropertyId = Shader::PropertyID("_DebugLightingMode");

        struct SurfelGridCellData
        {
            u32 _offset = 0u;
            u32 _count = 0u;
        };

        struct SurfelDispatchArguments
        {
            u32 _thread_group_num_x = 1u;
            u32 _thread_group_num_y = 1u;
            u32 _thread_group_num_z = 1u;
        };

        struct SurfelDrawArguments
        {
            u32 _vertex_count_per_instance = 48u;
            u32 _instance_count = 0u;
            u32 _start_vertex_location = 0u;
            u32 _start_instance_location = 0u;
        };

        void AddVisibilityMeshReads(RDG::RenderGraphBuilder &builder, const Vector<ScenePrimitive> *primitives)
        {
            if (primitives == nullptr) return;
            std::unordered_set<GpuResource *> resources;
            for (const auto &primitive : *primitives)
            {
                if (primitive._vertex_buffer != nullptr)
                    for (const auto &element : primitive._vertex_buffer->GetLayout().GetBufferDesc())
                    {
                        if (element._semantic != EVertexSemantic::kPosition) continue;
                        auto *stream = primitive._vertex_buffer->GetGpuStream(element.Stream);
                        if (stream != nullptr && resources.emplace(stream).second)
                            builder.Read(builder.Import(stream), EResourceUsage::kReadSRV);
                    }
                if (primitive._index_buffer != nullptr && resources.emplace(primitive._index_buffer).second)
                    builder.Read(builder.Import(primitive._index_buffer), EResourceUsage::kReadSRV);
            }
        }

        u32 CalculateDispatchCount(u32 value, u32 group_size)
        {
            return (value + group_size - 1u) / group_size;
        }

        u32 ClampGridResolution(u32 value)
        {
            return std::clamp(value, 8u, 128u);
        }

        u32 ClampCascadeCount(u32 value)
        {
            return std::clamp(value, 1u, kMaxCascadeCount);
        }

        u32 ClampMaxSurfelCount(u32 value)
        {
            return std::clamp(value, 1u, 1u << 20u);
        }

        template<typename T>
        void HashLightingValue(u64 &hash, const T &value)
        {
            const auto *bytes = reinterpret_cast<const u8 *>(&value);
            for (size_t i = 0u; i < sizeof(T); ++i)
                hash = (hash ^ bytes[i]) * 1099511628211ull;
        }

        u64 EnvironmentSignature(const RenderingData &data)
        {
            u64 hash = 14695981039346656037ull;
            if (data._environment != nullptr)
            {
                const auto &environment = *data._environment;
                HashLightingValue(hash, environment._sky_cubemap.get());
                HashLightingValue(hash, environment._source_revision);
                HashLightingValue(hash, environment._intensity);
                HashLightingValue(hash, environment._rotation);
                HashLightingValue(hash, environment._enable_ibl);
                HashLightingValue(hash, environment._sky_color);
                HashLightingValue(hash, environment._ground_color);
            }
            return hash;
        }

    }

    SurfelGIFeature::SurfelGIFeature()
        : RenderFeature("SurfelGI"), _placement_pass(*this), _lighting_pass(*this), _debug_pass(*this)
    {
        _is_active = true;
        _use_inline_ray_tracing = g_pGfxContext != nullptr && g_pGfxContext->IsInlineRayTracingSupported();
        _scene_rt_proxy = MakeScope<SceneRayTracingProxy>();
        _compute_shader = ResourceMgr::Get().LoadAssetRef<ComputeShader>(
            "Shaders/hlsl/Compute/surfel_placement.alasset");
        if (_compute_shader != nullptr)
        {
            _grid_clear_kernel = _compute_shader->FindKernel("SurfelGridClearCS");
            _frame_state_clear_kernel = _compute_shader->FindKernel("SurfelFrameStateClearCS");
            _prepare_dispatch_kernel = _compute_shader->FindKernel("SurfelPrepareDispatchCS");
            _flush_deferred_free_list_kernel = _compute_shader->FindKernel("SurfelFlushDeferredFreeListCS");
            _reset_deferred_free_count_kernel = _compute_shader->FindKernel("SurfelResetDeferredFreeCountCS");
            _active_list_remove_kernel = _compute_shader->FindKernel("SurfelActiveListRemoveCS");
            _maintenance_kernel = _compute_shader->FindKernel("SurfelMaintenanceCS");
            _owner_update_kernel = _compute_shader->FindKernel("SurfelOwnerUpdateCS");
            _grid_count_kernel = _compute_shader->FindKernel("SurfelGridCountCS");
            _grid_prefix_local_kernel = _compute_shader->FindKernel("SurfelGridPrefixLocalCS");
            _grid_prefix_blocks_kernel = _compute_shader->FindKernel("SurfelGridPrefixBlocksCS");
            _grid_prefix_finalize_kernel = _compute_shader->FindKernel("SurfelGridPrefixFinalizeCS");
            _grid_fill_kernel = _compute_shader->FindKernel("SurfelGridFillCS");
            _query_grid_clear_kernel = _compute_shader->FindKernel("SurfelQueryGridClearCS");
            _query_grid_count_kernel = _compute_shader->FindKernel("SurfelQueryGridCountCS");
            _query_grid_prefix_local_kernel = _compute_shader->FindKernel("SurfelQueryGridPrefixLocalCS");
            _query_grid_prefix_blocks_kernel = _compute_shader->FindKernel("SurfelQueryGridPrefixBlocksCS");
            _query_grid_prefix_finalize_kernel = _compute_shader->FindKernel("SurfelQueryGridPrefixFinalizeCS");
            _query_grid_fill_kernel = _compute_shader->FindKernel("SurfelQueryGridFillCS");
            _migration_resolve_kernel = _compute_shader->FindKernel("SurfelMigrationResolveCS");
            _migration_recycle_kernel = _compute_shader->FindKernel("SurfelMigrationRecycleCS");
            _coverage_kernel = _compute_shader->FindKernel("SurfelCoverageCS");
            _candidate_clear_kernel = _compute_shader->FindKernel("SurfelCandidateClearCS");
            _candidate_kernel = _compute_shader->FindKernel("SurfelCandidateCS");
            _hit_candidate_kernel = _compute_shader->FindKernel("SurfelHitCandidateCS");
            _candidate_claim_kernel = _compute_shader->FindKernel("SurfelCandidateClaimCS");
            _candidate_claim_no_history_kernel = _compute_shader->FindKernel("SurfelCandidateClaimNoHistoryCS");
            if (_use_inline_ray_tracing) _compute_shader->EnableKeyword("AL_RAY_QUERY_DXR_INLINE");
            _candidate_commit_kernel = _compute_shader->FindKernel("SurfelCandidateCommitCS");
            _migration_finalize_kernel = _compute_shader->FindKernel("SurfelMigrationFinalizeCS");
            _prepare_draw_args_kernel = _compute_shader->FindKernel("SurfelPrepareDrawArgsCS");
        }
        _blue_noise_texture = ResourceMgr::Get().LoadAssetRef<Texture2D>(EnginePath::kEngineTexturePath +
                                                                         "blue_noise.alasset");

        _lighting_compute_shader = ResourceMgr::Get().LoadAssetRef<ComputeShader>(
            "Shaders/hlsl/ray_trace/surfel_lighting.alasset");
        if (_lighting_compute_shader != nullptr)
        {
            _lighting_update_kernel = _lighting_compute_shader->FindKernel("SurfelLightingUpdateCS");
            _lighting_snapshot_kernel = _lighting_compute_shader->FindKernel("SurfelLightingSnapshotCS");
            _lighting_compose_kernel = _lighting_compute_shader->FindKernel("SurfelLightingComposeCS");
            _lighting_schedule_prepare_kernel = _lighting_compute_shader->FindKernel("SurfelLightingSchedulePrepareCS");
            _lighting_schedule_kernel = _lighting_compute_shader->FindKernel("SurfelLightingScheduleCS");
            _lighting_reset_kernel = _lighting_compute_shader->FindKernel("SurfelLightingResetCS");
            _lighting_invalidate_kernel = _lighting_compute_shader->FindKernel("SurfelLightingInvalidateCS");
            if (_use_inline_ray_tracing)
                _lighting_compute_shader->EnableKeyword("AL_RAY_QUERY_DXR_INLINE");
            else
                _lighting_compute_shader->DisableKeyword("AL_RAY_QUERY_DXR_INLINE");
        }

        _visibility_bounds_shader = ResourceMgr::Get().LoadAssetRef<ComputeShader>("Shaders/hlsl/Compute/surfel_visibility_bounds.alasset");
        if (_visibility_bounds_shader != nullptr)
        {
            _visibility_bounds_kernel = _visibility_bounds_shader->FindKernel("SurfelVisibilityBoundsCS");
            _visibility_reduce_kernel = _visibility_bounds_shader->FindKernel("SurfelVisibilityReduceCS");
        }
        _gather_compute_shader = ResourceMgr::Get().LoadAssetRef<ComputeShader>("Shaders/hlsl/Compute/surfel_gather.alasset");
        if (_gather_compute_shader != nullptr)
        {
            _gather_kernel = _gather_compute_shader->FindKernel("SurfelGatherCS");
            if (_use_inline_ray_tracing) _gather_compute_shader->EnableKeyword("AL_RAY_QUERY_DXR_INLINE");
        }

        _disk_shader = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/surfel_disk.alasset");
        _coverage_debug_shader = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/surfel_coverage_debug.alasset");
        _tile_grid_shader = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/surfel_tile_grid.alasset");
        if (_disk_shader != nullptr)
            _disk_material = MakeRef<Material>(_disk_shader.get(), "Runtime/SurfelDisk");
        if (_coverage_debug_shader != nullptr)
            _coverage_debug_material = MakeRef<Material>(_coverage_debug_shader.get(), "Runtime/SurfelCoverageDebug");
        if (_tile_grid_shader != nullptr)
            _tile_grid_material = MakeRef<Material>(_tile_grid_shader.get(), "Runtime/SurfelTileGrid");
    }

    void SurfelGIFeature::SyncSceneSettings(const SceneManagement::Scene &scene)
    {
        const bool spawn_once_pending = _lighting_scene == &scene && _spawn_once_pending;
        _has_active_component = false;
        _spawn_once_pending = false;
        const auto &registry = scene.GetRegister();
        u32 component_index = 0u;
        for (const auto &component : registry.View<ECS::SurfelGIComponent>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::SurfelGIComponent>(component_index++);
            if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::SurfelGIComponent>(entity) ||
                !component._enabled)
            {
                component._spawn_once_requested = false;
                continue;
            }

            _settings._enabled = component._enabled;
            _settings._debug_draw_surfels = component._debug_draw_surfels;
            _settings._debug_coverage = component._debug_coverage;
            _settings._debug_draw_tile_grid = component._debug_draw_tile_grid;
            _settings._manual_spawn = component._manual_spawn;
            _settings._base_cell_size = std::clamp(component._base_cell_size, 0.001f, 10.0f);
            _settings._cascade_count = ClampCascadeCount(component._cascade_count);
            _settings._grid_resolution = ClampGridResolution(component._grid_resolution);
            _settings._target_pixel_radius = std::clamp(component._target_pixel_radius, 1.0f, 64.0f);
            _settings._spawn_coverage_threshold = std::clamp(component._spawn_coverage_threshold, 0.0f, 1.0f);
            _settings._spawn_spacing_scale = std::clamp(component._spawn_spacing_scale, 0.5f, 3.0f);
            _settings._max_spawn_per_frame = std::clamp(component._max_spawn_per_frame, 1u, 4096u);
            _settings._lighting_enabled = component._lighting_enabled;
            _settings._two_bounce = component._two_bounce;
            if (_lighting_compute_shader != nullptr)
            {
                if (_settings._two_bounce) _lighting_compute_shader->EnableKeyword("AL_SURFEL_TWO_BOUNCE");
                else _lighting_compute_shader->DisableKeyword("AL_SURFEL_TWO_BOUNCE");
            }
            _settings._rays_per_surfel = std::clamp(component._rays_per_surfel, 1u, 8u);
            _settings._max_lighting_updates_per_frame =
                std::clamp(component._max_lighting_updates_per_frame, 1u, 4096u);
            _settings._lighting_max_ray_distance = std::isfinite(component._lighting_max_ray_distance)
                ? std::max(component._lighting_max_ray_distance, 0.01f) : 50.0f;
            _settings._debug_show_irradiance = component._debug_show_irradiance;
            _settings._debug_lighting_mode = std::min(component._debug_lighting_mode, 3u);
            _settings._debug_opaque_disks = component._debug_opaque_disks;
            _settings._debug_irradiance_exposure = std::isfinite(component._debug_irradiance_exposure)
                ? std::max(component._debug_irradiance_exposure, 0.0f) : 1.0f;
            _settings._spawn_normal_threshold = std::clamp(component._spawn_normal_threshold, 0.0f, 1.0f);
            _settings._blue_noise_strength = std::clamp(component._blue_noise_strength, 0.0f, 1.0f);
            _settings._max_surfel_count = ClampMaxSurfelCount(component._max_surfel_count);
            _settings._debug_cascade =
                std::clamp(component._debug_cascade, -1, static_cast<i32>(kMaxCascadeCount - 1u));
            _spawn_once_pending = (spawn_once_pending || component._spawn_once_requested) && _settings._manual_spawn;
            component._spawn_once_requested = false;
            _has_active_component = true;
            return;
        }
    }

    void SurfelGIFeature::EnsureGpuResources()
    {
        if (_compute_shader == nullptr)
            return;

        const u32 max_surfel_count = ClampMaxSurfelCount(_settings._max_surfel_count);
        const u32 grid_resolution = ClampGridResolution(_settings._grid_resolution);
        const u32 cascade_count = ClampCascadeCount(_settings._cascade_count);
        if (_surfel_pool != nullptr && _resource_max_surfel_count == max_surfel_count &&
            _surfel_lighting != nullptr && _resource_grid_resolution == grid_resolution &&
            _resource_cascade_count == cascade_count && _resource_two_bounce == _settings._two_bounce)
            return;

        _first_lighting_snapshot.reset();
        _geometry_snapshot.reset();
        _second_lighting.reset();
        _combined_lighting.reset();
        _resource_two_bounce = _settings._two_bounce;
        _surfel_pool.reset();
        _surfel_lighting.reset();
        _surfel_state.reset();
        _surfel_free_list.reset();
        _surfel_deferred_free_list.reset();
        _active_surfel_indices.reset();
        _surfel_active_list_indices.reset();
        _surfel_frame_state.reset();
        _grid_cells.reset();
        _grid_write_counters.reset();
        _grid_indices.reset();
        _grid_block_prefix.reset();
        _query_grid_cells.reset();
        _query_grid_write_counters.reset();
        _query_grid_indices.reset();
        _query_grid_block_prefix.reset();
        _query_debug_counters.reset();
        _surfel_candidates.reset();
        _candidate_state.reset();
        _spawn_occupancy.reset();
        _resource_candidate_capacity = 0u;
        _surfel_dispatch_args.reset();
        _draw_args.reset();
        _lighting_schedule.reset();
        _lighting_schedule_state.reset();
        _time = {};
        _last_maintenance_frame = ~u64(0);
        _last_hit_consume_frame = ~u64(0);
        _last_lighting_update_frame = ~u64(0);
        _hit_candidate_count = 0u;
        _placement_cleanup_pending = true;
        _lighting_reset_pending = true;
        _lighting_reset_reasons |= kSurfelChangeResources;
        _grid_dirty = true;

        const u64 cell_count64 = static_cast<u64>(grid_resolution) * grid_resolution * grid_resolution * cascade_count;
        const u64 block_count64 = (cell_count64 + kScanBlockSize - 1u) / kScanBlockSize;
        const u64 grid_index_count64 = static_cast<u64>(max_surfel_count) * kMaxNeighborCells;
        const u64 query_grid_index_count64 = static_cast<u64>(max_surfel_count);
        if (cell_count64 > std::numeric_limits<u32>::max() || block_count64 > kMaxScanBlockCount ||
            grid_index_count64 > std::numeric_limits<u32>::max() ||
            query_grid_index_count64 > std::numeric_limits<u32>::max())
        {
            LOG_ERROR("SurfelGI: unsupported resource dimensions, resolution={}, cascades={}, surfels={}, blocks={}",
                      grid_resolution, cascade_count, max_surfel_count, block_count64);
            return;
        }

        auto create_buffer = [](EGPUBufferTarget target, u32 element_size, u32 element_num, const String &name)
        {
            BufferDesc desc;
            desc._target = target;
            desc._element_size = element_size;
            desc._element_num = element_num;
            desc._size = element_size * element_num;
            desc._is_random_write = true;
            desc._is_readable = false;
            desc._is_create_srv = true;
            desc._is_create_uav = true;
            return GPUBuffer::Create(desc, name);
        };

        _hit_candidates = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelHitCandidate), 4096u, "SurfelGI_HitCandidates");
        _hit_candidates->SetData(Vector<SurfelHitCandidate>(4096u));
        _spawn_budget = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), 5u, "SurfelGI_SpawnBudget");
        _spawn_budget->SetData(Vector<u32>{0xffffffffu, 0u, 0u, 0u, 0u});
        _surfel_pool = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelData), max_surfel_count,
                                     "SurfelGI_Pool");
        _surfel_lighting = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelLightingData), max_surfel_count,
                                         "SurfelGI_Lighting");
        if (_resource_two_bounce)
        {
            _first_lighting_snapshot = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelLightingData), max_surfel_count,
                                                     "SurfelGI_FirstLightingSnapshot");
            _geometry_snapshot = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelData), max_surfel_count, "SurfelGI_GeometrySnapshot");
            _second_lighting = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelSecondLightingData), max_surfel_count, "SurfelGI_SecondLighting");
            _combined_lighting = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelLightingData), max_surfel_count, "SurfelGI_CombinedLighting");
            _geometry_snapshot->SetData(Vector<SurfelData>(max_surfel_count));
            _second_lighting->SetData(Vector<SurfelSecondLightingData>(max_surfel_count));
        }
        _lighting_schedule = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), max_surfel_count * 3u, "SurfelGI_LightingSchedule");
        _lighting_schedule_state = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), 6u, "SurfelGI_LightingScheduleState");
        _surfel_state = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), 6u, "SurfelGI_State");
        _surfel_free_list = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), max_surfel_count,
                                          "SurfelGI_FreeList");
        _surfel_deferred_free_list = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), max_surfel_count,
                                                   "SurfelGI_DeferredFreeList");
        _active_surfel_indices = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), max_surfel_count,
                                               "SurfelGI_ActiveSurfelIndices");
        _surfel_active_list_indices = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), max_surfel_count,
                                                    "SurfelGI_SurfelActiveListIndices");
        _surfel_frame_state = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), 64u,
                                            "SurfelGI_FrameState");
        _grid_cells = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelGridCellData),
                                    static_cast<u32>(cell_count64), "SurfelGI_GridCells");
        _grid_write_counters = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), static_cast<u32>(cell_count64),
                                             "SurfelGI_GridWriteCounters");
        _grid_indices = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), static_cast<u32>(grid_index_count64),
                                      "SurfelGI_GridIndices");
        _grid_block_prefix = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), static_cast<u32>(block_count64),
                                            "SurfelGI_GridBlockPrefix");
        _query_grid_cells = create_buffer(EGPUBufferTarget::kStructured, sizeof(SurfelGridCellData),
                                          static_cast<u32>(cell_count64), "SurfelGI_QueryGridCells");
        _query_grid_write_counters = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32),
                                                   static_cast<u32>(cell_count64), "SurfelGI_QueryGridWriteCounters");
        _query_grid_indices = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32),
                                            static_cast<u32>(query_grid_index_count64), "SurfelGI_QueryGridIndices");
        _query_grid_block_prefix = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32),
                                                 static_cast<u32>(block_count64), "SurfelGI_QueryGridBlockPrefix");
        _query_debug_counters = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), 8u,
                                              "SurfelGI_QueryDebugCounters");
        _candidate_state = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), 6u, "SurfelGI_CandidateState");
        _spawn_occupancy = create_buffer(EGPUBufferTarget::kStructured, sizeof(u32), static_cast<u32>(cell_count64),
                                         "SurfelGI_SpawnOccupancy");
        _surfel_dispatch_args = create_buffer(EGPUBufferTarget::kIndirectArguments, sizeof(SurfelDispatchArguments), 1u,
                                              "SurfelGI_DispatchArgs");
        _draw_args = create_buffer(EGPUBufferTarget::kIndirectArguments, sizeof(SurfelDrawArguments), 1u,
                                   "SurfelGI_DrawArgs");

        Vector<SurfelData> surfel_zeroes(max_surfel_count);
        Vector<SurfelLightingData> lighting_zeroes(max_surfel_count);
        Vector<u32> state_zeroes(6u);
        Vector<u32> free_list_zeroes(max_surfel_count);
        Vector<u32> deferred_free_list_zeroes(max_surfel_count);
        Vector<u32> active_surfel_indices_zeroes(max_surfel_count);
        Vector<u32> surfel_active_list_indices(max_surfel_count, 0xffffffffu);
        Vector<u32> frame_state_zeroes(64u);
        Vector<SurfelGridCellData> cell_zeroes(static_cast<u32>(cell_count64));
        _surfel_pool->SetData(surfel_zeroes);
        _surfel_lighting->SetData(lighting_zeroes);
        _surfel_state->SetData(state_zeroes);
        _lighting_schedule_state->SetData(Vector<u32>(6u));
        _surfel_free_list->SetData(free_list_zeroes);
        _surfel_deferred_free_list->SetData(deferred_free_list_zeroes);
        _active_surfel_indices->SetData(active_surfel_indices_zeroes);
        _surfel_active_list_indices->SetData(surfel_active_list_indices);
        _surfel_frame_state->SetData(frame_state_zeroes);
        _grid_cells->SetData(cell_zeroes);
        _grid_write_counters->SetData(Vector<u32>(static_cast<u32>(cell_count64)));
        _grid_block_prefix->SetData(Vector<u32>(static_cast<u32>(block_count64)));
        _query_grid_cells->SetData(cell_zeroes);
        _query_grid_write_counters->SetData(Vector<u32>(static_cast<u32>(cell_count64)));
        _query_grid_indices->SetData(Vector<u32>(static_cast<u32>(query_grid_index_count64)));
        _query_grid_block_prefix->SetData(Vector<u32>(static_cast<u32>(block_count64)));
        _query_debug_counters->SetData(Vector<u32>(8u));
        _candidate_state->SetData(Vector<u32>(6u));
        _spawn_occupancy->SetData(Vector<u32>(static_cast<u32>(cell_count64)));
        SurfelDispatchArguments dispatch_args;
        _surfel_dispatch_args->SetData(reinterpret_cast<const u8 *>(&dispatch_args), sizeof(dispatch_args));
        SurfelDrawArguments draw_args;
        _draw_args->SetData(reinterpret_cast<const u8 *>(&draw_args), sizeof(draw_args));

        _resource_max_surfel_count = max_surfel_count;
        _resource_grid_resolution = grid_resolution;
        _resource_cascade_count = cascade_count;
        _resource_grid_block_count = static_cast<u32>(block_count64);
        _grid_info.resize(cascade_count);
    }

    void SurfelGIFeature::EnsureCandidateResources(u32 width, u32 height)
    {
        const u64 tile_count = ((static_cast<u64>(width) + 15u) / 16u) *
                               ((static_cast<u64>(height) + 15u) / 16u);
        if (tile_count == 0u || tile_count > std::numeric_limits<u32>::max() / sizeof(SurfelCandidate) - 4096u)
        {
            LOG_ERROR("SurfelGI: unsupported candidate dimensions {}x{}", width, height);
            return;
        }

        const u32 candidate_capacity = static_cast<u32>(tile_count) + 4096u;
        if (_surfel_candidates != nullptr && _resource_candidate_capacity == candidate_capacity)
            return;

        _surfel_candidates.reset();
        BufferDesc desc;
        desc._target = EGPUBufferTarget::kStructured;
        desc._element_size = sizeof(SurfelCandidate);
        desc._element_num = candidate_capacity;
        desc._size = desc._element_size * desc._element_num;
        desc._is_random_write = true;
        desc._is_readable = false;
        desc._is_create_srv = true;
        desc._is_create_uav = true;
        _surfel_candidates = GPUBuffer::Create(desc, "SurfelGI_Candidates");
        _surfel_candidates->SetData(Vector<SurfelCandidate>(candidate_capacity));
        _resource_candidate_capacity = candidate_capacity;
    }

    void SurfelGIFeature::SetComputeParameters(const RenderingData &rendering_data)
    {
        if (_compute_shader == nullptr || rendering_data._camera == nullptr)
            return;

        const f32 tan_half_fov = std::tan(rendering_data._camera->FovH() * kPi / 360.0f);
        _compute_shader->SetVectorArray(kGridInfoPropertyId, _grid_info);
        _compute_shader->SetInt("_SurfelViewCount", static_cast<i32>(_view_positions.size()));
        _compute_shader->SetVectorArray("_SurfelViewPositions", _view_positions);
        _compute_shader->SetVectorArray("_SurfelViewParams", _view_params);
        _compute_shader->SetMatrixArray("_SurfelViewVP", _view_matrices);
        _compute_shader->SetVector("_SurfelGridCenter", Vector4f(_grid_center, 0.0f));
        _compute_shader->SetBuffer("_SurfelSpawnBudget", _spawn_budget.get());
        _compute_shader->SetBuffer("_SurfelHitCandidates", _hit_candidates.get());
        _compute_shader->SetVector(kSurfelParamsPropertyId, Vector4f(_settings._base_cell_size,
                                                                     _settings._target_pixel_radius, 0.2f, 0.7f));
        _compute_shader->SetVector(kSpawnParamsPropertyId,
                                   Vector4f(_settings._spawn_spacing_scale, _settings._spawn_normal_threshold,
                                            _settings._blue_noise_strength, 0.0f));
        _compute_shader->SetVector(kCameraParamsPropertyId, Vector4f(tan_half_fov,
                                                                     static_cast<f32>(rendering_data._height),
                                                                     _settings._spawn_coverage_threshold, 0.0f));
        _compute_shader->SetInt(kGridResolutionPropertyId, static_cast<i32>(_resource_grid_resolution));
        _compute_shader->SetInt(kCascadeCountPropertyId, static_cast<i32>(_resource_cascade_count));
        _compute_shader->SetInt(kMaxSurfelCountPropertyId, static_cast<i32>(_resource_max_surfel_count));
        _compute_shader->SetInt(kMaxSpawnPerFramePropertyId, static_cast<i32>(_settings._max_spawn_per_frame));
        _compute_shader->SetInt(kCandidateCapacityPropertyId, static_cast<i32>(_resource_candidate_capacity));
        _compute_shader->SetInt("_SurfelTimeTick", static_cast<i32>(_time.Tick()));
        _compute_shader->SetInt("_SurfelOwnerCount", static_cast<i32>(_surface_owners.Owners().size()));
        _compute_shader->SetInt("_SurfelPrimitiveCount", static_cast<i32>(_surface_owners.PrimitiveOwners().size()));
        _compute_shader->SetBuffer("_SurfelOwners", _owner_buffer.get());
        _compute_shader->SetBuffer("_SurfelPrimitiveOwners", _primitive_owner_buffer.get());
        _compute_shader->SetBuffer(kSurfelPoolPropertyId, _surfel_pool.get());
        _compute_shader->SetBuffer(kSurfelPoolWritePropertyId, _surfel_pool.get());
        if (_surfel_lighting != nullptr)
        {
            _compute_shader->SetBuffer(kSurfelLightingWritePropertyId, _surfel_lighting.get());
            _compute_shader->SetBuffer(kSurfelLightingPropertyId, _surfel_lighting.get());
        }
        _compute_shader->SetBuffer(kSurfelStateReadPropertyId, _surfel_state.get());
        _compute_shader->SetBuffer(kSurfelStatePropertyId, _surfel_state.get());
        _compute_shader->SetBuffer(kSurfelFreeListPropertyId, _surfel_free_list.get());
        _compute_shader->SetBuffer(kSurfelDeferredFreeListPropertyId, _surfel_deferred_free_list.get());
        _compute_shader->SetBuffer(kSurfelDeferredFreeListReadPropertyId, _surfel_deferred_free_list.get());
        _compute_shader->SetBuffer(Shader::PropertyID("_ActiveSurfelIndices"), _active_surfel_indices.get());
        _compute_shader->SetBuffer(Shader::PropertyID("_SurfelActiveListIndices"),
                                   _surfel_active_list_indices.get());
        _compute_shader->SetBuffer(kSurfelFrameStatePropertyId, _surfel_frame_state.get());
        if (_surfel_candidates != nullptr)
            _compute_shader->SetBuffer(kSurfelCandidatesPropertyId, _surfel_candidates.get());
        if (_candidate_state != nullptr)
            _compute_shader->SetBuffer(kCandidateStatePropertyId, _candidate_state.get());
        if (_spawn_occupancy != nullptr)
            _compute_shader->SetBuffer(kSpawnOccupancyPropertyId, _spawn_occupancy.get());
        _compute_shader->SetBuffer(kGridCellsPropertyId, _grid_cells.get());
        _compute_shader->SetBuffer(kGridCellsReadPropertyId, _grid_cells.get());
        _compute_shader->SetBuffer(kGridWriteCountersPropertyId, _grid_write_counters.get());
        _compute_shader->SetBuffer(kGridIndicesPropertyId, _grid_indices.get());
        _compute_shader->SetBuffer(kGridIndicesReadPropertyId, _grid_indices.get());
        _compute_shader->SetBuffer(kGridBlockPrefixPropertyId, _grid_block_prefix.get());
        _compute_shader->SetBuffer(kQueryGridCellsPropertyId, _query_grid_cells.get());
        _compute_shader->SetBuffer(kQueryGridWriteCountersPropertyId, _query_grid_write_counters.get());
        _compute_shader->SetBuffer(kQueryGridIndicesPropertyId, _query_grid_indices.get());
        _compute_shader->SetBuffer(kQueryGridBlockPrefixPropertyId, _query_grid_block_prefix.get());
        _compute_shader->SetBuffer(kQueryDebugCountersPropertyId, _query_debug_counters.get());
        _compute_shader->SetBuffer(kSurfelDispatchArgsPropertyId, _surfel_dispatch_args.get());
        _compute_shader->SetBuffer(kDrawArgsPropertyId, _draw_args.get());
    }

    void SurfelGIFeature::SyncSurfaceOwners(const RenderingData &data)
    {
        const u64 frame = g_pGfxContext->GetFrameCount();
        if (_owner_frame == frame)
            return;
        _owner_frame = frame;
        std::vector<SurfelSurfaceInput> inputs;
        _lighting_surfaces.clear();
        const u32 primitive_count = data._primitive_data != nullptr ? static_cast<u32>(data._primitive_data->size()) : 0u;
        if (data._scene_primitives != nullptr && data._primitive_data != nullptr)
        {
            inputs.reserve(data._scene_primitives->size());
            for (const auto &primitive : *data._scene_primitives)
            {
                if (primitive._primitive_index >= primitive_count || primitive._mesh == nullptr || primitive._vertex_buffer == nullptr ||
                    primitive._index_buffer == nullptr || !primitive._vertex_buffer->IsReady() || !primitive._index_buffer->IsReady())
                    continue;
                u64 revision = 14695981039346656037ull;
                HashLightingValue(revision, primitive._mesh->ID());
                HashLightingValue(revision, primitive._geometry_id);
                HashLightingValue(revision, primitive._vertex_buffer->ContentRevision());
                HashLightingValue(revision, primitive._index_buffer->ContentRevision());
                SurfelLightingSurface lighting_surface;
                lighting_surface._entity = primitive._entity_identity;
                lighting_surface._part = (static_cast<u64>(primitive._flags & kPrimitiveSkinned) << 32u) | primitive._submesh_index;
                lighting_surface._geometry = revision;
                lighting_surface._bounds = primitive._world_bounds;
                lighting_surface._transform = (*data._primitive_data)[primitive._primitive_index]._local_to_world;
                if ((primitive._flags & kPrimitiveSkinned) != 0u)
                    HashLightingValue(lighting_surface._geometry, ECS::SkinningSystem::ResolveSkinVersion(primitive._mesh, primitive._entity_id));
                if (auto *material = primitive._material)
                {
                    HashLightingValue(lighting_surface._geometry, material->GetShader());
                    HashLightingValue(lighting_surface._geometry, material->GetCullMode());
                    HashLightingValue(lighting_surface._geometry, material->SurfaceType());
                    for (const auto &keyword : material->SavedKeyworkds())
                        for (const auto character : keyword) HashLightingValue(lighting_surface._geometry, character);
                    // Unknown/custom or alpha-tested surfaces may change visibility through arbitrary properties.
                    if (material->SavedKeyworkds().contains("ALPHA_TEST") || !material->IsStandardLit())
                    {
                        HashLightingValue(lighting_surface._geometry, material->ID());
                        HashLightingValue(lighting_surface._geometry, material->PropertyVersion());
                    }
                    HashLightingValue(lighting_surface._material, material->ID());
                    HashLightingValue(lighting_surface._material, material->PropertyVersion());
                }
                _lighting_surfaces.push_back(lighting_surface);
                SurfelSurfaceInput input{};
                input._entity = primitive._entity_identity;
                input._submesh = primitive._submesh_index;
                input._surface_kind = primitive._flags & kPrimitiveSkinned;
                input._primitive_index = primitive._primitive_index;
                input._geometry_revision = lighting_surface._geometry;
                input._local_to_world = (*data._primitive_data)[primitive._primitive_index]._local_to_world;
                inputs.push_back(input);
            }
        }
        const bool changed = _surface_owners.Update(_owner_scene, inputs, primitive_count);
        _owner_update_pending |= changed;
        _grid_dirty |= changed;
        auto upload = [changed](Ref<GPUBuffer> &buffer, const auto &values, const char *name)
        {
            using Value = typename std::remove_reference_t<decltype(values)>::value_type;
            const u32 size = static_cast<u32>(values.size() * sizeof(Value));
            const bool recreate = buffer == nullptr || buffer->GetRequestedSize() < size;
            if (recreate)
            {
                BufferDesc desc{};
                desc._target = EGPUBufferTarget::kStructured;
                desc._element_size = sizeof(Value);
                desc._element_num = std::max(static_cast<u32>(values.size()) * 2u, 16u);
                desc._size = desc._element_num * desc._element_size;
                desc._is_random_write = false;
                desc._is_create_uav = false;
                buffer = GPUBuffer::Create(desc, name);
            }
            // Unchanged tables survive frame-slot resets; use retained upload storage, not a frame arena version.
            // Publish once more after asynchronous creation, which consumes the initial bytes without creating a data version.
            if (changed || recreate || (buffer->IsReady() && !buffer->CurrentDataVersion().IsValid()))
                buffer->SetPersistentData(reinterpret_cast<const u8 *>(values.data()), size);
        };
        upload(_owner_buffer, _surface_owners.Owners(), "SurfelGI_Owners");
        upload(_primitive_owner_buffer, _surface_owners.PrimitiveOwners(), "SurfelGI_PrimitiveOwners");
    }

    void SurfelGIFeature::AddRenderPasses(Renderer &renderer, const RenderingData &rendering_data)
    {
        _migration_finalize_pending = false;
        _ready_for_current_view = false;
        _coverage_handle = {};
        // Probe captures have no copied camera depth and must not update the camera-dependent pool.
        if (renderer.IsRenderingProbe() || renderer.IsRenderingCubemap())
            return;
        if (!_is_active) { _lighting_was_enabled = false; _lighting_reset_pending = true; }
        if (!_is_active || rendering_data._scene == nullptr || rendering_data._camera == nullptr)
            return;

        SyncSceneSettings(*rendering_data._scene);
        if (!_has_active_component || !_is_active)
        {
            _lighting_was_enabled = false;
            _lighting_reset_pending = true;
            return;
        }
        if (!_settings._lighting_enabled) _lighting_was_enabled = false;
        if (_settings._lighting_enabled && !_lighting_was_enabled)
        {
            _lighting_reset_pending = true;
            _lighting_changes.Reset();
            _lighting_was_enabled = true;
            _lighting_reset_reasons |= kSurfelChangeEnable;
        }

        // Snapshot the prepared camera set while recording. No Camera pointer survives into a GPU callback.
        // Stable ordering also makes the explicit four-view bound independent of submission order.
        Vector<const Camera *> cameras;
        for (const auto &view : renderer.FrameViews())
            if (view._camera != nullptr && (view._camera->TargetTexture() == nullptr ||
                view._camera->TargetTexture()->Dimension() == ETextureDimension::kTex2D)) cameras.push_back(view._camera);
        if (cameras.empty()) cameras.push_back(rendering_data._camera);
        std::sort(cameras.begin(), cameras.end(), [](const Camera *a, const Camera *b) { return a->RuntimeId() < b->RuntimeId(); });
        if (cameras.size() > 4u) return;
        _view_positions.clear(); _view_params.clear(); _view_matrices.clear();
        Vector3f bounds_min = cameras.front()->Position(), bounds_max = bounds_min;
        for (const auto *camera : cameras)
        {
            const auto position = camera->Position();
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                bounds_min[axis] = std::min(bounds_min[axis], position[axis]);
                bounds_max[axis] = std::max(bounds_max[axis], position[axis]);
            }
            _view_positions.emplace_back(position, 0.0f);
            _view_params.emplace_back(std::tan(camera->FovH() * kPi / 360.0f), static_cast<f32>(camera->RenderSize().y), 0.0f, 0.0f);
            _view_matrices.push_back(camera->GetViewProj());
        }
        _grid_center = (bounds_min + bounds_max) * 0.5f;

        const auto scene_identity = rendering_data._scene->LifetimeReference();
        if (_owner_scene.owner_before(scene_identity) || scene_identity.owner_before(_owner_scene))
        {
            _surfel_pool.reset();
            _lighting_scene = rendering_data._scene;
            _owner_scene = scene_identity;
            _owner_frame = ~u64(0);
            _last_rt_build_frame = ~u64(0);
            _lighting_changes.Reset();
            _lighting_domain = {};
            _lighting_reset_reasons |= kSurfelChangeScene;
        }
        SyncSurfaceOwners(rendering_data);
        if (_owner_update_pending && (_compute_shader == nullptr || !_compute_shader->IsKernelValid(_owner_update_kernel) ||
            _compute_shader->GetKernelVariantCompilationState(_owner_update_kernel, _compute_shader->ActiveVariant(_owner_update_kernel)) !=
                EShaderVariantState::kReady))
            return;

        // Candidate generation rejects every pixel at zero coverage threshold; maintenance still runs independently.
        const bool run_spawn = (!_settings._manual_spawn || _spawn_once_pending) && _settings._spawn_coverage_threshold > 0.0f;
        const bool run_migration = (!_settings._manual_spawn || _spawn_once_pending) &&
                                   _last_maintenance_frame != g_pGfxContext->GetFrameCount();
        EnsureGpuResources();
        const auto *scene_data = ConstantBuffer::As<CBufferPerSceneData>(rendering_data._p_per_scene_cbuf);
        _time.Advance(g_pGfxContext->GetFrameCount(), scene_data != nullptr ? scene_data->_DeltaTime.x : 0.0f);
        if (run_spawn && _surfel_pool != nullptr)
            EnsureCandidateResources(rendering_data._width, rendering_data._height);

        // Resource creation is asynchronous, including candidate-buffer recreation after a resize.
        // Keep pending spawn/grid work intact until every buffer used by these passes is ready.
        for (auto *buffer : {_surfel_pool.get(), _surfel_lighting.get(), _surfel_state.get(),
                             _surfel_free_list.get(), _surfel_deferred_free_list.get(),
                             _active_surfel_indices.get(), _surfel_active_list_indices.get(),
                             _surfel_frame_state.get(), _grid_cells.get(), _grid_write_counters.get(),
                             _grid_indices.get(), _grid_block_prefix.get(), _query_grid_cells.get(),
                             _query_grid_write_counters.get(), _query_grid_indices.get(),
                             _query_grid_block_prefix.get(), _candidate_state.get(),
                             _spawn_occupancy.get(), _surfel_dispatch_args.get(), _draw_args.get(),
                             _query_debug_counters.get(), _owner_buffer.get(), _primitive_owner_buffer.get(),
                             _lighting_schedule.get(), _lighting_schedule_state.get(), _hit_candidates.get(), _spawn_budget.get()})
        {
            if (buffer == nullptr || !buffer->IsReady())
                return;
        }
        if (_resource_two_bounce)
            for (auto *buffer : {_first_lighting_snapshot.get(), _geometry_snapshot.get(), _second_lighting.get(), _combined_lighting.get()})
                if (buffer == nullptr || !buffer->IsReady()) return;
        if (run_spawn && (_surfel_candidates == nullptr || !_surfel_candidates->IsReady() ||
                          _blue_noise_texture == nullptr || !_blue_noise_texture->IsReady()))
            return;
        _ready_for_current_view = true;
        if (_surfel_pool != nullptr)
        {
            const Vector3f camera_position = _grid_center;
            bool grid_origin_changed = false;
            for (u32 level = 0u; level < _resource_cascade_count; ++level)
            {
                const f32 cell_size = _settings._base_cell_size * static_cast<f32>(1u << level);
                const Vector3f center(std::floor(camera_position.x / cell_size) * cell_size,
                                      std::floor(camera_position.y / cell_size) * cell_size,
                                      std::floor(camera_position.z / cell_size) * cell_size);
                const f32 world_size = cell_size * static_cast<f32>(_resource_grid_resolution);
                const Vector4f next_grid_info(center - Vector3f(world_size * 0.5f), cell_size);
                const Vector4f previous_grid_info = _grid_info[level];
                grid_origin_changed |= previous_grid_info.x != next_grid_info.x ||
                                       previous_grid_info.y != next_grid_info.y ||
                                       previous_grid_info.z != next_grid_info.z ||
                                       previous_grid_info.w != next_grid_info.w;
                _grid_info[level] = next_grid_info;
            }

            const bool query_enabled = _settings._enabled && _settings._lighting_enabled;
            const bool run_grid = !_settings._manual_spawn || _spawn_once_pending || _settings._debug_coverage ||
                                  (query_enabled && (_grid_dirty || grid_origin_changed));
            _placement_pass.SetGridEnabled(run_grid);
            _placement_pass.SetMigrationEnabled(run_migration);
            _placement_pass.SetSpawnEnabled(run_spawn);
            _migration_finalize_pending = run_grid && run_migration;
            if (run_grid)
                _grid_dirty = run_spawn;
            else if (grid_origin_changed)
                _grid_dirty = true;
            if (_settings._debug_draw_surfels || _settings._debug_coverage)
            {
                ++_debug_stats_frame_counter;
                if (_debug_stats_frame_counter >= 300u)
                {
                    _debug_stats_frame_counter = 0u;
                    _debug_readback_pending = true;
                    _query_debug_readback_pending = true;
                }
            }
            renderer.EnqueuePass(&_placement_pass);
            _spawn_once_pending = false;
        }

        const u64 frame = g_pGfxContext != nullptr ? g_pGfxContext->GetFrameCount() : 0u;
        if (_settings._lighting_enabled && (_lighting_compute_shader == nullptr ||
            !_lighting_compute_shader->IsKernelValid(_lighting_update_kernel)))
        {
            _ready_for_current_view = false;
            return;
        }
        if (_settings._lighting_enabled && _surfel_pool != nullptr && _surfel_lighting != nullptr &&
            _lighting_compute_shader != nullptr && _lighting_update_kernel != kInvalidComputeShaderKernelId &&
            _last_lighting_update_frame != frame)
        {
            if (_scene_rt_proxy != nullptr)
            {
                if (_use_inline_ray_tracing)
                {
                    _scene_rt_proxy->Sync(rendering_data._scene, rendering_data._primitive_data,
                                          rendering_data._scene_primitive_buffer, rendering_data._scene_primitives);
                }
                else
                {
                    _scene_rt_proxy->SyncLightCache(rendering_data._scene);
                }
                PsoKey fingerprint{};
                const auto variant = _lighting_compute_shader->ActiveVariant(_lighting_update_kernel);
                if (_lighting_compute_shader->GetKernelVariantCompilationState(_lighting_update_kernel, variant) != EShaderVariantState::kReady ||
                    !_lighting_compute_shader->GetKernelVariantArtifactFingerprint(_lighting_update_kernel, variant, fingerprint))
                {
                    _ready_for_current_view = false;
                    return;
                }
                u64 compatibility = 14695981039346656037ull;
                HashLightingValue(compatibility, fingerprint);
                // Donor seeds are lighting history too; a changed claim artifact must not keep an old inherited estimate.
                const bool claim_ready = _compute_shader->IsKernelValid(_candidate_claim_kernel) &&
                    _compute_shader->GetKernelVariantCompilationState(_candidate_claim_kernel,
                        _compute_shader->ActiveVariant(_candidate_claim_kernel)) == EShaderVariantState::kReady;
                const auto seed_kernel = claim_ready ? _candidate_claim_kernel : _candidate_claim_no_history_kernel;
                PsoKey seed_fingerprint{};
                if (_compute_shader->IsKernelValid(seed_kernel) && _compute_shader->GetKernelVariantArtifactFingerprint(
                    seed_kernel, _compute_shader->ActiveVariant(seed_kernel), seed_fingerprint))
                    HashLightingValue(compatibility, seed_fingerprint);
                HashLightingValue(compatibility, _settings._lighting_max_ray_distance);
                HashLightingValue(compatibility, _settings._two_bounce);
                HashLightingValue(compatibility, _use_inline_ray_tracing);
                if (compatibility != _lighting_compatibility)
                {
                    _lighting_compatibility = compatibility;
                    _lighting_reset_pending = true;
                    _lighting_reset_reasons |= kSurfelChangeCompatibility;
                    _lighting_changes.Reset();
                }
                _lighting_domain.Merge(_lighting_changes.Update(_lighting_surfaces, _scene_rt_proxy->GetUnifiedLights(),
                                                               EnvironmentSignature(rendering_data), _settings._lighting_max_ray_distance));
            }
            renderer.EnqueuePass(&_lighting_pass);
            _last_lighting_update_frame = frame;
        }
        if (_settings._debug_draw_surfels || _settings._debug_coverage || _settings._debug_draw_tile_grid ||
            _migration_finalize_pending)
            renderer.EnqueuePass(&_debug_pass);
    }

    void SurfelGIFeature::RecordRayTracingUpdates(RDG::RenderGraph &graph)
    {
        const auto frame = g_pGfxContext->GetFrameCount();
        if (!_use_inline_ray_tracing || _scene_rt_proxy == nullptr || _last_rt_build_frame == frame) return;
        _scene_rt_proxy->AddBLASUpdatePass(graph); _scene_rt_proxy->AddTLASUpdatePass(graph);
        _last_rt_build_frame = frame;
    }

    RDG::RGHandle SurfelGIFeature::RecordVisibilityBounds(RDG::RenderGraph &graph, const RenderingData &data, u32 &leaf_count)
    {
        // Reuse only within this graph: lighting and gather must consume the same current geometry certificate.
        if (const auto existing = graph.GetBuffer("SurfelGI_VisibilityBounds"); existing.IsValid())
        {
            const auto primitive_count = data._primitive_data != nullptr ? data._primitive_data->size() : 0u;
            leaf_count = 1u;
            while (leaf_count < primitive_count && leaf_count <= (1u << 24u)) leaf_count <<= 1u;
            return existing;
        }
        auto *bounds_shader = _visibility_bounds_shader.get();
        if (bounds_shader == nullptr || data._primitive_data == nullptr || data._scene_primitive_buffer == nullptr ||
            !bounds_shader->IsKernelValid(_visibility_bounds_kernel) || !bounds_shader->IsKernelValid(_visibility_reduce_kernel)) return {};
        for (const auto kernel : {_visibility_bounds_kernel, _visibility_reduce_kernel})
            if (bounds_shader->GetKernelVariantCompilationState(kernel, bounds_shader->ActiveVariant(kernel)) != EShaderVariantState::kReady) return {};
        bool bounds_supported = data._scene_primitives != nullptr && data._scene_primitives->size() == data._primitive_data->size();
        if (data._scene_primitives != nullptr)
            for (const auto &primitive : *data._scene_primitives)
            {
                if (primitive._vertex_buffer == nullptr || primitive._index_buffer == nullptr ||
                    !primitive._vertex_buffer->IsReady() || !primitive._index_buffer->IsReady()) return {};
                bool packed_position = false;
                if (primitive._mesh != nullptr && primitive._mesh->GetVertexBuffer() != nullptr)
                    for (const auto &element : primitive._mesh->GetVertexBuffer()->GetLayout().GetBufferDesc())
                        if (element._semantic == EVertexSemantic::kPosition)
                            packed_position = element.Type == EShaderDateType::kFloat3 && element.Stream == 0u && element.Offset == 0u &&
                                              element.Stream < primitive._vertex_buffer->GetLayout().GetStreamCount() &&
                                              primitive._mesh->GetVertexBuffer()->GetLayout().GetStride(element.Stream) == sizeof(Vector3f) &&
                                              primitive._vertex_buffer->GetLayout().GetStride(element.Stream) == sizeof(Vector3f);
                if (primitive._primitive_index >= data._primitive_data->size()) { bounds_supported = false; continue; }
                const auto &gpu_primitive = (*data._primitive_data)[primitive._primitive_index];
                bounds_supported &= packed_position && gpu_primitive._submesh_triangle_offset == 0u &&
                                    gpu_primitive._submesh_triangle_count <= std::numeric_limits<u32>::max() / 3u &&
                                    gpu_primitive._submesh_triangle_count * 3u == primitive._index_buffer->GetCount();
            }
        // Extraction rebuilds dense primitive data each frame. Every current primitive is bounded, including offscreen occluders.
        const u32 primitive_count = static_cast<u32>(data._primitive_data->size());
        leaf_count = 1u;
        while (leaf_count < primitive_count && leaf_count <= (1u << 24u)) leaf_count <<= 1u;
        if (leaf_count < primitive_count || leaf_count > std::numeric_limits<u32>::max() / (4u * sizeof(Vector4f))) return {};
        BufferDesc bounds_desc{};
        bounds_desc._target = EGPUBufferTarget::kStructured; bounds_desc._element_size = sizeof(Vector4f);
        bounds_desc._element_num = leaf_count * 4u; bounds_desc._size = bounds_desc._element_num * bounds_desc._element_size;
        bounds_desc._is_random_write = true; bounds_desc._is_create_srv = true; bounds_desc._is_create_uav = true;
        const auto bounds_storage = graph.CreateResource(bounds_desc, "SurfelGI_VisibilityBounds");
        RDG::RGHandle bounds;
        graph.AddPass("Surfel Visibility Bounds", RDG::PassDesc(RDG::EPassType::kCompute),
            [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(builder.Import(data._scene_primitive_buffer), EResourceUsage::kReadSRV);
                AddVisibilityMeshReads(builder, data._scene_primitives);
                bounds = builder.Write(bounds_storage, EResourceUsage::kWriteUAV);
            },
            [this, bounds_storage, primitive_count, leaf_count, bounds_supported](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &data)
            {
                auto *shader = _visibility_bounds_shader.get(); auto *buffer = graph.Resolve<GPUBuffer>(bounds_storage);
                shader->SetBuffer(_visibility_bounds_kernel, "_VisibilityPrimitives", data._scene_primitive_buffer);
                shader->SetBuffer(_visibility_bounds_kernel, "_VisibilityBoundsWrite", buffer);
                shader->SetBuffer(_visibility_reduce_kernel, "_VisibilityBoundsWrite", buffer);
                shader->SetInt("_VisibilityPrimitiveCount", static_cast<i32>(primitive_count));
                shader->SetInt("_VisibilityLeafCount", static_cast<i32>(leaf_count));
                // Unknown layouts never certify a clear segment; they retain the bounded exact-ray fallback.
                shader->SetInt("_VisibilityBoundsSupported", bounds_supported ? 1 : 0);
                cmd->Dispatch(shader, _visibility_bounds_kernel, std::min(leaf_count, 65535u), CalculateDispatchCount(leaf_count, 65535u), 1u);
                for (u32 width = leaf_count / 2u; width > 0u; width >>= 1u)
                {
                    cmd->UavBarrier(buffer);
                    shader->SetInt("_VisibilityBuildOffset", static_cast<i32>(width));
                    shader->SetInt("_VisibilityBuildCount", static_cast<i32>(width));
                    const u32 groups = CalculateDispatchCount(width, 64u);
                    cmd->Dispatch(shader, _visibility_reduce_kernel, std::min(groups, 65535u), CalculateDispatchCount(groups, 65535u), 1u);
                }
            });
        return bounds;
    }

    RDG::RGHandle SurfelGIFeature::RecordGather(RDG::RenderGraph &graph, const RenderingData &data)
    {
        auto *shader = _gather_compute_shader.get();
        if (!_ready_for_current_view || _lighting_reset_pending || shader == nullptr || !shader->IsKernelValid(_gather_kernel) ||
            shader->GetKernelVariantCompilationState(_gather_kernel, shader->ActiveVariant(_gather_kernel)) != EShaderVariantState::kReady ||
            _scene_rt_proxy == nullptr || data._camera == nullptr || data._scene == nullptr)
            return {};
        auto *rt_scene = _use_inline_ray_tracing ? _scene_rt_proxy->GetScene() : nullptr;
        if (_use_inline_ray_tracing && (!_scene_rt_proxy->HasRenderableScene() || rt_scene == nullptr || !rt_scene->IsReady())) return {};
        auto *triangles = _use_inline_ray_tracing ? nullptr : data._scene->GetSceneMeshDataBuffer();
        auto *tlas = _use_inline_ray_tracing ? nullptr : data._scene->GetTLASBuffer();
        auto *blas = _use_inline_ray_tracing ? nullptr : data._scene->GetBLASBuffer();
        if (!_use_inline_ray_tracing && (triangles == nullptr || tlas == nullptr || blas == nullptr)) return {};
        u32 leaf_count = 0u;
        const auto bounds = RecordVisibilityBounds(graph, data, leaf_count);
        if (!bounds.IsValid()) return {};
        const auto bounds_storage = bounds;
        const bool read_stats = _lighting_stats->_query_requested.exchange(false);
        auto *display_lighting = _resource_two_bounce ? _combined_lighting.get() : _surfel_lighting.get();
        const auto pool = graph.Import(_surfel_pool.get()), lighting = graph.Import(display_lighting);
        const auto state = graph.Import(_surfel_state.get()), cells = graph.Import(_query_grid_cells.get());
        const auto indices = graph.Import(_query_grid_indices.get()), counters = graph.Import(_query_debug_counters.get());
        RDG::RGHandle result;
        TextureDesc desc(data._width, data._height, ERenderTargetFormat::kRGBAHalf);
        desc._is_random_access = true; desc._mip_num = 1u;
        const auto texture = graph.CreateResource(desc, "SurfelGI_VisibleIrradiance");
        graph.AddPass("Surfel Visibility Gather", RDG::PassDesc(RDG::EPassType::kCompute),
            [&](RDG::RenderGraphBuilder &builder)
            {
                if (_use_inline_ray_tracing)
                {
                    builder.Read(builder.Import(rt_scene), EResourceUsage::kAccelStructRead);
                    for (u64 i = 0u; i < rt_scene->InstanceCount(); ++i)
                    {
                        const auto *instance = rt_scene->GetInstance(i);
                        if (instance != nullptr && instance->_geometry != nullptr)
                            builder.Read(builder.Import(instance->_geometry), EResourceUsage::kAccelStructRead);
                    }
                }
                else
                {
                    builder.Read(builder.Import(triangles), EResourceUsage::kReadSRV);
                    builder.Read(builder.Import(tlas), EResourceUsage::kReadSRV);
                    builder.Read(builder.Import(blas), EResourceUsage::kReadSRV);
                    builder.Read(builder.Import(data._scene_primitive_buffer), EResourceUsage::kReadSRV);
                    AddVisibilityMeshReads(builder, data._scene_primitives);
                }
                builder.Read(bounds, EResourceUsage::kReadSRV);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kReadSRV);
                builder.Read(data._rg_handles._gbuffers[0], EResourceUsage::kReadSRV);
                for (const auto input : {pool, lighting, state, cells, indices}) builder.Read(input, EResourceUsage::kReadSRV);
                (void)builder.WriteAfter(counters, EResourceUsage::kWriteUAV);
                result = builder.Write(texture, EResourceUsage::kWriteUAV);
            },
            [this, rt_scene, triangles, tlas, blas, texture, read_stats, bounds_storage, leaf_count](RDG::RenderGraph &graph, CommandBuffer *cmd,
                                                                                               const RenderingData &data)
            {
                auto *shader = _gather_compute_shader.get(); const auto kernel = _gather_kernel;
                if (_use_inline_ray_tracing)
                {
                    shader->SetAccelerationStructure(kernel, "g_ray_tracing_scene", rt_scene);
                }
                else
                {
                    shader->SetBuffer(kernel, "g_scene", triangles); shader->SetBuffer(kernel, "g_tlas_buffer", tlas);
                    shader->SetBuffer(kernel, "g_blas_buffer", blas); shader->SetBuffer(kernel, "g_primitive_data", data._scene_primitive_buffer);
                }
                shader->SetBuffer(kernel, "_VisibilityBounds", graph.Resolve<GPUBuffer>(bounds_storage));
                shader->SetInt("_VisibilityLeafCount", static_cast<i32>(leaf_count));
                shader->SetTexture(kernel, "_CameraDepthTexture", graph.Resolve<Texture>(data._rg_handles._depth_target));
                shader->SetTexture(kernel, "_CameraNormalsTexture", graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                shader->SetTexture(kernel, "_SurfelIrradianceOutput", graph.Resolve<Texture>(texture));
                shader->SetBuffer(kernel, "_SurfelPool", _surfel_pool.get());
                shader->SetBuffer(kernel, "_SurfelLighting", _resource_two_bounce ? _combined_lighting.get() : _surfel_lighting.get());
                shader->SetBuffer(kernel, "_SurfelState", _surfel_state.get()); shader->SetBuffer(kernel, "_SurfelQueryGridCells", _query_grid_cells.get());
                shader->SetBuffer(kernel, "_SurfelQueryGridIndices", _query_grid_indices.get());
                shader->SetBuffer(kernel, "_SurfelQueryDebugCounters", _query_debug_counters.get());
                shader->SetMatrix("_GatherInverseVP", MatrixInverse(data._camera->GetViewProjJittered()));
                shader->SetVector("_GatherSize", Vector4f(static_cast<f32>(data._width), static_cast<f32>(data._height), 0, 0));
                shader->SetVector("_GatherSupportScale", _resource_two_bounce ? Vector4f(1.0f, 1.5f, 0, 0) : Vector4f(4.0f, 5.0f, 0, 0));
                shader->SetVector("_SurfelGridCenter", Vector4f(_grid_center, 0));
                shader->SetInt("_SurfelQueryEnabled", 1); shader->SetInt("_SurfelGridResolution", static_cast<i32>(_resource_grid_resolution));
                shader->SetInt("_SurfelCascadeCount", static_cast<i32>(_resource_cascade_count));
                shader->SetInt("_SurfelMaxCount", static_cast<i32>(_resource_max_surfel_count));
                shader->SetInt("_SurfelTimeTick", static_cast<i32>(_time.Tick()));
                shader->SetFloat("_SurfelBaseCellSize", _settings._base_cell_size);
                shader->SetInt("_SurfelQueryDebugEnabled", (_settings._debug_coverage || read_stats) ? 1 : 0);
                cmd->Dispatch(shader, kernel, CalculateDispatchCount(data._width, 8u), CalculateDispatchCount(data._height, 8u), 1u);
                if (read_stats)
                {
                    const auto stats = _lighting_stats; const auto frame = static_cast<u32>(g_pGfxContext->GetFrameCount());
                    cmd->ReadbackBuffer(_query_debug_counters.get(), false, 8u * sizeof(u32), [stats, frame](const u8 *bytes, u32 size)
                    {
                        if (bytes == nullptr || size < 8u * sizeof(u32)) return;
                        const auto *values = reinterpret_cast<const u32 *>(bytes);
                        std::lock_guard lock(stats->_mutex);
                        stats->_snapshot._visibility_frame = frame; stats->_snapshot._visibility_checks = values[5];
                        stats->_snapshot._visibility_dropped = values[6]; stats->_snapshot._visibility_blocked = values[7];
                    });
                }
            });
        return result;
    }

    SurfelPlacementPass::SurfelPlacementPass(SurfelGIFeature &feature)
        : RenderPass("Surfel Placement"), _feature(&feature)
    {
        _event = ERenderPassEvent::kBeforeDeferedLighting;
    }

    void SurfelPlacementPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderingData &rendering_data)
    {
        if (_feature == nullptr || _feature->_compute_shader == nullptr || _feature->_surfel_pool == nullptr ||
            _feature->_surfel_lighting == nullptr ||
            _feature->_surfel_free_list == nullptr || _feature->_surfel_deferred_free_list == nullptr ||
            _feature->_surfel_frame_state == nullptr)
            return;

        RDG::RGHandle grid_cells = graph.Import(_feature->_grid_cells.get());
        RDG::RGHandle grid_write_counters = graph.Import(_feature->_grid_write_counters.get());
        RDG::RGHandle grid_indices = graph.Import(_feature->_grid_indices.get());
        RDG::RGHandle grid_block_prefix = graph.Import(_feature->_grid_block_prefix.get());
        RDG::RGHandle query_grid_cells = graph.Import(_feature->_query_grid_cells.get());
        RDG::RGHandle query_grid_write_counters = graph.Import(_feature->_query_grid_write_counters.get());
        RDG::RGHandle query_grid_indices = graph.Import(_feature->_query_grid_indices.get());
        RDG::RGHandle query_grid_block_prefix = graph.Import(_feature->_query_grid_block_prefix.get());
        RDG::RGHandle surfel_pool = graph.Import(_feature->_surfel_pool.get());
        RDG::RGHandle surfel_state = graph.Import(_feature->_surfel_state.get());
        RDG::RGHandle surfel_free_list = graph.Import(_feature->_surfel_free_list.get());
        RDG::RGHandle surfel_deferred_free_list = graph.Import(_feature->_surfel_deferred_free_list.get());
        RDG::RGHandle active_surfel_indices = graph.Import(_feature->_active_surfel_indices.get());
        RDG::RGHandle surfel_active_list_indices = graph.Import(_feature->_surfel_active_list_indices.get());
        RDG::RGHandle surfel_frame_state = graph.Import(_feature->_surfel_frame_state.get());
        const auto owners = graph.Import(_feature->_owner_buffer.get());
        const auto primitive_owners = graph.Import(_feature->_primitive_owner_buffer.get());
        RDG::RGHandle surfel_candidates;
        RDG::RGHandle candidate_state;
        RDG::RGHandle spawn_occupancy;
        RDG::RGHandle surfel_lighting = graph.Import(_feature->_surfel_lighting.get());
        const bool run_spawn = _spawn_enabled && rendering_data._rg_handles._surface_primitive.IsValid() && _feature->_surfel_candidates != nullptr &&
                               _feature->_candidate_state != nullptr && _feature->_spawn_occupancy != nullptr &&
                               _feature->_blue_noise_texture != nullptr;
        _feature->RecordRayTracingUpdates(graph);
        if (run_spawn)
        {
            surfel_candidates = graph.Import(_feature->_surfel_candidates.get());
            candidate_state = graph.Import(_feature->_candidate_state.get());
            spawn_occupancy = graph.Import(_feature->_spawn_occupancy.get());
            surfel_lighting = graph.Import(_feature->_surfel_lighting.get());
        }
        RDG::RGHandle dispatch_args = graph.Import(_feature->_surfel_dispatch_args.get());
        RDG::RGHandle draw_args = graph.Import(_feature->_draw_args.get());
        const u32 cell_count = _feature->_resource_grid_resolution * _feature->_resource_grid_resolution *
                               _feature->_resource_grid_resolution * _feature->_resource_cascade_count;

        auto spawn_budget = graph.Import(_feature->_spawn_budget.get());
        const bool changes_pool = _spawn_enabled || _migration_enabled || _feature->_owner_update_pending;
        const bool run_bookkeeping = changes_pool || _grid_enabled || _feature->_placement_cleanup_pending;
        // A mutating frame can leave deferred frees for the next frame. Drain once before becoming quiescent.
        _feature->_placement_cleanup_pending = changes_pool;
        graph.AddPass("Surfel Frame Prepare", RDG::PassDesc(RDG::EPassType::kCompute),
            [&, this](RDG::RenderGraphBuilder &builder)
            {
                spawn_budget = builder.WriteAfter(spawn_budget, EResourceUsage::kWriteUAV);
                surfel_frame_state = builder.Write(surfel_frame_state, EResourceUsage::kWriteUAV);
                if (run_bookkeeping)
                {
                    builder.Read(surfel_state, EResourceUsage::kReadSRV);
                    dispatch_args = builder.Write(dispatch_args, EResourceUsage::kWriteUAV);
                }
            },
            [this, run_bookkeeping](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
            {
                // RenderGraph records this view's passes serially; Dispatch captures its own binding snapshot.
                // Bind common placement parameters once here. Later passes only set their kernel-specific inputs.
                if (run_bookkeeping)
                    _feature->SetComputeParameters(data);
                else
                {
                    _feature->_compute_shader->SetBuffer(_feature->_frame_state_clear_kernel, kSurfelFrameStatePropertyId,
                                                        _feature->_surfel_frame_state.get());
                    _feature->_compute_shader->SetBuffer(_feature->_frame_state_clear_kernel, "_SurfelSpawnBudget", _feature->_spawn_budget.get());
                }
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_frame_state_clear_kernel, 1u, 1u, 1u);
                cmd->UavBarrier(_feature->_surfel_frame_state.get());
                if (run_bookkeeping)
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_prepare_dispatch_kernel, 1u, 1u, 1u);
            });

        if (!run_bookkeeping)
            return;

        graph.AddPass("Surfel Flush Deferred Free List", RDG::PassDesc(RDG::EPassType::kCompute),
            [&, this](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                builder.Read(surfel_deferred_free_list, EResourceUsage::kReadSRV);
                builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                surfel_free_list = builder.WriteAfter(surfel_free_list, EResourceUsage::kWriteUAV);
            },
            [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
            {
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_flush_deferred_free_list_kernel,
                              _feature->_surfel_dispatch_args.get(), 0u);
                cmd->UavBarrier();
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_reset_deferred_free_count_kernel, 1u, 1u, 1u);
                cmd->UavBarrier(_feature->_surfel_state.get());
            });

        // Unchanged snapshots need no pool write. Keep pending work across resource/PSO readiness waits.
        // Ownership changes are applied even when manual placement/refinement is paused.
        if (_feature->_owner_update_pending)
        {
            graph.AddPass("Surfel Owner Update", RDG::PassDesc(RDG::EPassType::kCompute),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    spawn_budget = builder.WriteAfter(spawn_budget, EResourceUsage::kWriteUAV);
                    builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                    builder.Read(owners, EResourceUsage::kReadSRV);
                    surfel_pool = builder.WriteAfter(surfel_pool, EResourceUsage::kWriteUAV);
                    surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                    surfel_deferred_free_list = builder.WriteAfter(surfel_deferred_free_list, EResourceUsage::kWriteUAV);
                    surfel_frame_state = builder.WriteAfter(surfel_frame_state, EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_owner_update_kernel, _feature->_surfel_dispatch_args.get(), 0u);
                    cmd->UavBarrier();
                });
            _feature->_owner_update_pending = false;
        }

        if (_migration_enabled)
        {
            const u64 maintenance_frame = g_pGfxContext->GetFrameCount();
            const f32 maintenance_dt = _feature->_last_maintenance_frame != maintenance_frame ? _feature->_time._delta_seconds : 0.0f;
            _feature->_last_maintenance_frame = maintenance_frame;
            graph.AddPass("Surfel Maintenance", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    spawn_budget = builder.WriteAfter(spawn_budget, EResourceUsage::kWriteUAV);
                    builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                    surfel_pool = builder.WriteAfter(surfel_pool, EResourceUsage::kWriteUAV);
                    surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                    surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
                    surfel_free_list = builder.WriteAfter(surfel_free_list, EResourceUsage::kWriteUAV);
                    surfel_deferred_free_list = builder.WriteAfter(surfel_deferred_free_list,
                                                                     EResourceUsage::kWriteUAV);
                    surfel_frame_state = builder.WriteAfter(surfel_frame_state, EResourceUsage::kWriteUAV);
                },
                [this, maintenance_dt](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    _feature->_compute_shader->SetFloat("_SurfelDeltaSeconds", maintenance_dt);
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_maintenance_kernel,
                                  _feature->_surfel_dispatch_args.get(), 0u);
                    cmd->UavBarrier();
                });
        }

        auto add_prepare_draw_args = [&]()
        {
            graph.AddPass("Surfel Prepare Draw Args", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(surfel_state, EResourceUsage::kReadSRV);
                    draw_args = builder.Write(draw_args, EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_prepare_draw_args_kernel, 1u, 1u, 1u);
                });
        };

        if (!_grid_enabled)
        {
            graph.AddPass("Surfel Active List Remove", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(surfel_deferred_free_list, EResourceUsage::kReadSRV);
                    builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                    surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                    active_surfel_indices = builder.WriteAfter(active_surfel_indices, EResourceUsage::kWriteUAV);
                    surfel_active_list_indices = builder.WriteAfter(surfel_active_list_indices,
                                                                     EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_active_list_remove_kernel, 1u, 1u, 1u);
                    cmd->UavBarrier();
                });
            add_prepare_draw_args();
            return;
        }

        // Every build kernel uses the same UAV state. Keep ordering barriers without separate recording jobs.
        graph.AddPass("Surfel Grid Build", RDG::PassDesc(RDG::EPassType::kCompute),
            [&, this](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                builder.Read(surfel_state, EResourceUsage::kReadSRV);
                builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                grid_cells = builder.WriteAfter(grid_cells, EResourceUsage::kWriteUAV);
                grid_write_counters = builder.Write(grid_write_counters, EResourceUsage::kWriteUAV);
                grid_block_prefix = builder.WriteAfter(grid_block_prefix, EResourceUsage::kWriteUAV);
                grid_indices = builder.Write(grid_indices, EResourceUsage::kWriteUAV);
            },
            [this, cell_count](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
            {
                const u32 x = CalculateDispatchCount(cell_count, 64u);
                const u32 y = 1u;
                const u32 z = 1u;
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_grid_clear_kernel, x, y, z);
                cmd->UavBarrier();
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_grid_count_kernel,
                              _feature->_surfel_dispatch_args.get(), 0u);
                cmd->UavBarrier(_feature->_grid_cells.get());
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_grid_prefix_local_kernel,
                              _feature->_resource_grid_block_count, 1u, 1u);
                cmd->UavBarrier();
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_grid_prefix_blocks_kernel, 1u, 1u, 1u);
                cmd->UavBarrier(_feature->_grid_block_prefix.get());
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_grid_prefix_finalize_kernel,
                              CalculateDispatchCount(cell_count, kScanFinalizeThreadCount), 1u, 1u);
                cmd->UavBarrier(_feature->_grid_cells.get());
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_grid_fill_kernel,
                              _feature->_surfel_dispatch_args.get(), 0u);
                cmd->UavBarrier();
            });

        if (_migration_enabled)
        {
            // Keep the source pool immutable while every surfel tests its overlap rank.
            graph.AddPass("Surfel Migration Resolve", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                    builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                    builder.Read(surfel_lighting, EResourceUsage::kReadSRV);
                    builder.Read(grid_cells, EResourceUsage::kReadSRV);
                    builder.Read(grid_indices, EResourceUsage::kReadSRV);
                    surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                    surfel_deferred_free_list = builder.WriteAfter(surfel_deferred_free_list,
                                                                    EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_migration_resolve_kernel,
                                  _feature->_surfel_dispatch_args.get(), 0u);
                    cmd->UavBarrier();
                });

            graph.AddPass("Surfel Migration Recycle", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                    builder.Read(surfel_deferred_free_list, EResourceUsage::kReadSRV);
                    surfel_pool = builder.WriteAfter(surfel_pool, EResourceUsage::kWriteUAV);
                    surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                    surfel_frame_state = builder.WriteAfter(surfel_frame_state, EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_migration_recycle_kernel,
                                  _feature->_surfel_dispatch_args.get(), 0u);
                    cmd->UavBarrier();
                });
        }

        graph.AddPass("Surfel Active List Remove", RDG::PassDesc(RDG::EPassType::kCompute),
            [&, this](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(surfel_deferred_free_list, EResourceUsage::kReadSRV);
                builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                active_surfel_indices = builder.WriteAfter(active_surfel_indices, EResourceUsage::kWriteUAV);
                surfel_active_list_indices = builder.WriteAfter(surfel_active_list_indices,
                                                                 EResourceUsage::kWriteUAV);
            },
            [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
            {
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_active_list_remove_kernel, 1u, 1u, 1u);
                cmd->UavBarrier();
            });

        TextureDesc coverage_desc(rendering_data._width, rendering_data._height, ERenderTargetFormat::kRFloat);
        coverage_desc._is_random_access = true;
        coverage_desc._mip_num = 1u;
        if ((run_spawn || _feature->_settings._debug_coverage) && rendering_data._rg_handles._surface_primitive.IsValid())
            graph.AddPass("Surfel Coverage", RDG::PassDesc(RDG::EPassType::kCompute),
            [&, this](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(rendering_data._rg_handles._depth_tex, EResourceUsage::kReadSRV);
                builder.Read(rendering_data._rg_handles._gbuffers[0], EResourceUsage::kReadSRV);
                builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                builder.Read(grid_cells, EResourceUsage::kReadSRV);
                builder.Read(grid_indices, EResourceUsage::kReadSRV);
                _feature->_coverage_handle = builder.AllocTexture(coverage_desc, "SurfelGI_Coverage");
                _feature->_coverage_handle = builder.Write(_feature->_coverage_handle, EResourceUsage::kWriteUAV);
                rendering_data._rg_handles._surfel_coverage = _feature->_coverage_handle;
            },
            [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &data)
            {
                _feature->_compute_shader->SetTexture(_feature->_coverage_kernel, kCameraDepthTexturePropertyId,
                                                      graph.Resolve<Texture>(data._rg_handles._depth_tex));
                _feature->_compute_shader->SetTexture(_feature->_coverage_kernel, kCameraNormalsTexturePropertyId,
                                                      graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                _feature->_compute_shader->SetTexture(_feature->_coverage_kernel, kCoverageTexturePropertyId,
                                                      graph.Resolve<Texture>(data._rg_handles._surfel_coverage));
                const auto [x, y, z] = _feature->_compute_shader->CalculateDispatchNum(
                    _feature->_coverage_kernel, data._width, data._height, 1u);
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_coverage_kernel, x, y, z);
            });

        if (run_spawn)
        {
            graph.AddPass("Surfel Candidate Clear", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    candidate_state = builder.WriteAfter(candidate_state, EResourceUsage::kWriteUAV);
                    spawn_occupancy = builder.WriteAfter(spawn_occupancy, EResourceUsage::kWriteUAV);
                },
                [this, cell_count](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_candidate_clear_kernel,
                                  CalculateDispatchCount(cell_count, 64u), 1u, 1u);
                });

            graph.AddPass("Surfel Candidate Generate", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(_feature->_coverage_handle, EResourceUsage::kReadSRV);
                    builder.Read(rendering_data._rg_handles._depth_tex, EResourceUsage::kReadSRV);
                    builder.Read(rendering_data._rg_handles._gbuffers[0], EResourceUsage::kReadSRV);
                    builder.Read(rendering_data._rg_handles._surface_primitive, EResourceUsage::kReadSRV);
                    builder.Read(owners, EResourceUsage::kReadSRV);
                    builder.Read(primitive_owners, EResourceUsage::kReadSRV);
                    surfel_candidates = builder.WriteAfter(surfel_candidates, EResourceUsage::kWriteUAV);
                    candidate_state = builder.WriteAfter(candidate_state, EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &data)
                {
                    _feature->_compute_shader->SetTexture(_feature->_candidate_kernel, "_SurfelPrimitiveIdentity",
                                                          graph.Resolve<Texture>(data._rg_handles._surface_primitive));
                    _feature->_compute_shader->SetTexture(_feature->_candidate_kernel, kCameraDepthTexturePropertyId,
                                                          graph.Resolve<Texture>(data._rg_handles._depth_tex));
                    _feature->_compute_shader->SetTexture(_feature->_candidate_kernel,
                                                          kCameraNormalsTexturePropertyId,
                                                          graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    _feature->_compute_shader->SetTexture(_feature->_candidate_kernel, kCoverageTexturePropertyId,
                                                          graph.Resolve<Texture>(data._rg_handles._surfel_coverage));
                    const auto [x, y, z] = _feature->_compute_shader->CalculateDispatchNum(
                        _feature->_candidate_kernel, data._width, data._height, 1u);
                    _feature->_compute_shader->SetTexture(_feature->_candidate_kernel, kBlueNoiseTexturePropertyId,
                                                          _feature->_blue_noise_texture.get());
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_candidate_kernel, x, y, z);
                });

            const u64 frame = g_pGfxContext->GetFrameCount();
            const u32 hit_count = _feature->_last_hit_consume_frame != frame ? _feature->_hit_candidate_count : 0u;
            _feature->_last_hit_consume_frame = frame;
            if (hit_count > 0u)
            {
                graph.AddPass("Surfel Hit Candidates", RDG::PassDesc(RDG::EPassType::kCompute),
                    [&](RDG::RenderGraphBuilder &builder)
                    {
                        builder.Read(graph.Import(_feature->_hit_candidates.get()), EResourceUsage::kReadSRV);
                        builder.Read(owners, EResourceUsage::kReadSRV);
                        surfel_candidates = builder.WriteAfter(surfel_candidates, EResourceUsage::kWriteUAV);
                        candidate_state = builder.WriteAfter(candidate_state, EResourceUsage::kWriteUAV);
                    },
                    [this, hit_count](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
                    {
                        _feature->_compute_shader->SetInt("_SurfelHitCount", static_cast<i32>(hit_count));
                        cmd->Dispatch(_feature->_compute_shader.get(), _feature->_hit_candidate_kernel, CalculateDispatchCount(hit_count, 64u), 1u, 1u);
                    });
                _feature->_hit_candidate_count = 0u;
            }

            auto *proxy = _feature->_scene_rt_proxy.get();
            auto *rt_scene = _feature->_use_inline_ray_tracing && proxy != nullptr ? proxy->GetScene() : nullptr;
            auto *triangles = _feature->_use_inline_ray_tracing ? nullptr : rendering_data._scene->GetSceneMeshDataBuffer();
            auto *tlas = _feature->_use_inline_ray_tracing ? nullptr : rendering_data._scene->GetTLASBuffer();
            auto *blas = _feature->_use_inline_ray_tracing ? nullptr : rendering_data._scene->GetBLASBuffer();
            const auto visibility_kernel = _feature->_candidate_claim_kernel;
            const bool visibility_ready = _feature->_use_inline_ray_tracing
                ? proxy != nullptr && proxy->HasRenderableScene() && rt_scene != nullptr && rt_scene->IsReady()
                : triangles != nullptr && tlas != nullptr && blas != nullptr;
            const bool inherit_history = visibility_ready && _feature->_compute_shader->GetKernelVariantCompilationState(
                visibility_kernel, _feature->_compute_shader->ActiveVariant(visibility_kernel)) == EShaderVariantState::kReady;
            const auto claim_kernel = inherit_history ? visibility_kernel : _feature->_candidate_claim_no_history_kernel;
            const u32 candidate_group_count = CalculateDispatchCount(_feature->_resource_candidate_capacity, 64u);
            graph.AddPass("Surfel Candidate Claim", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    if (inherit_history)
                    {
                        if (_feature->_use_inline_ray_tracing)
                        {
                            builder.Read(builder.Import(rt_scene), EResourceUsage::kAccelStructRead);
                            for (u64 i = 0u; i < rt_scene->InstanceCount(); ++i)
                            {
                                const auto *instance = rt_scene->GetInstance(i);
                                if (instance != nullptr && instance->_geometry != nullptr)
                                    builder.Read(builder.Import(instance->_geometry), EResourceUsage::kAccelStructRead);
                            }
                        }
                        else
                        {
                            builder.Read(builder.Import(triangles), EResourceUsage::kReadSRV);
                            builder.Read(builder.Import(tlas), EResourceUsage::kReadSRV);
                            builder.Read(builder.Import(blas), EResourceUsage::kReadSRV);
                            builder.Read(builder.Import(rendering_data._scene_primitive_buffer), EResourceUsage::kReadSRV);
                            AddVisibilityMeshReads(builder, rendering_data._scene_primitives);
                        }
                    }
                    builder.Read(surfel_lighting, EResourceUsage::kReadSRV);
                    surfel_candidates = builder.WriteAfter(surfel_candidates, EResourceUsage::kWriteUAV);
                    builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                    builder.Read(grid_cells, EResourceUsage::kReadSRV);
                    builder.Read(grid_indices, EResourceUsage::kReadSRV);
                    spawn_occupancy = builder.WriteAfter(spawn_occupancy, EResourceUsage::kWriteUAV);
                    candidate_state = builder.WriteAfter(candidate_state, EResourceUsage::kWriteUAV);
                },
                [this, candidate_group_count, claim_kernel, inherit_history, rt_scene, triangles, tlas, blas]
                (RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    if (inherit_history)
                    {
                        auto *shader = _feature->_compute_shader.get();
                        if (_feature->_use_inline_ray_tracing) shader->SetAccelerationStructure(claim_kernel, "g_ray_tracing_scene", rt_scene);
                        else
                        {
                            shader->SetBuffer(claim_kernel, "g_scene", triangles); shader->SetBuffer(claim_kernel, "g_tlas_buffer", tlas);
                            shader->SetBuffer(claim_kernel, "g_blas_buffer", blas);
                            shader->SetBuffer(claim_kernel, "g_primitive_data", data._scene_primitive_buffer);
                        }
                    }
                    cmd->Dispatch(_feature->_compute_shader.get(), claim_kernel,
                                  candidate_group_count, 1u, 1u);
                });

            graph.AddPass("Surfel Candidate Commit", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(owners, EResourceUsage::kReadSRV);
                    spawn_budget = builder.WriteAfter(spawn_budget, EResourceUsage::kWriteUAV);
                    surfel_candidates = builder.WriteAfter(surfel_candidates, EResourceUsage::kWriteUAV);
                    spawn_occupancy = builder.WriteAfter(spawn_occupancy, EResourceUsage::kWriteUAV);
                    surfel_pool = builder.WriteAfter(surfel_pool, EResourceUsage::kWriteUAV);
                    surfel_state = builder.WriteAfter(surfel_state, EResourceUsage::kWriteUAV);
                    surfel_free_list = builder.WriteAfter(surfel_free_list, EResourceUsage::kWriteUAV);
                    surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
                    active_surfel_indices = builder.WriteAfter(active_surfel_indices, EResourceUsage::kWriteUAV);
                    surfel_active_list_indices = builder.WriteAfter(surfel_active_list_indices,
                                                                     EResourceUsage::kWriteUAV);
                    surfel_frame_state = builder.WriteAfter(surfel_frame_state, EResourceUsage::kWriteUAV);
                    candidate_state = builder.WriteAfter(candidate_state, EResourceUsage::kWriteUAV);
                },
                [this, candidate_group_count](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_candidate_commit_kernel,
                                  candidate_group_count, 1u, 1u);
                    cmd->UavBarrier();
                });
        }

        // Every build kernel uses the same UAV state. Keep ordering barriers without separate recording jobs.
        graph.AddPass("Surfel Query Grid Build", RDG::PassDesc(RDG::EPassType::kCompute),
            [&, this](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                builder.Read(surfel_state, EResourceUsage::kReadSRV);
                builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                query_grid_cells = builder.WriteAfter(query_grid_cells, EResourceUsage::kWriteUAV);
                query_grid_write_counters = builder.Write(query_grid_write_counters, EResourceUsage::kWriteUAV);
                query_grid_block_prefix = builder.WriteAfter(query_grid_block_prefix, EResourceUsage::kWriteUAV);
                query_grid_indices = builder.Write(query_grid_indices, EResourceUsage::kWriteUAV);
            },
            [this, cell_count](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
            {
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_query_grid_clear_kernel,
                              CalculateDispatchCount(cell_count, 64u), 1u, 1u);
                cmd->UavBarrier();
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_query_grid_count_kernel,
                              _feature->_surfel_dispatch_args.get(), 0u);
                cmd->UavBarrier(_feature->_query_grid_cells.get());
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_query_grid_prefix_local_kernel,
                              _feature->_resource_grid_block_count, 1u, 1u);
                cmd->UavBarrier();
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_query_grid_prefix_blocks_kernel, 1u, 1u, 1u);
                cmd->UavBarrier(_feature->_query_grid_block_prefix.get());
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_query_grid_prefix_finalize_kernel,
                              CalculateDispatchCount(cell_count, kScanFinalizeThreadCount), 1u, 1u);
                cmd->UavBarrier(_feature->_query_grid_cells.get());
                cmd->Dispatch(_feature->_compute_shader.get(), _feature->_query_grid_fill_kernel,
                              _feature->_surfel_dispatch_args.get(), 0u);
                cmd->UavBarrier();
            });

        add_prepare_draw_args();
    }

    SurfelLightingPass::SurfelLightingPass(SurfelGIFeature &feature)
        : RenderPass("Surfel Lighting"), _feature(&feature)
    {
        _event = ERenderPassEvent::kBeforeDeferedLighting;
    }

    void SurfelLightingPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderingData &rendering_data)
    {
        if (_feature == nullptr || _feature->_lighting_compute_shader == nullptr ||
            _feature->_lighting_update_kernel == kInvalidComputeShaderKernelId ||
            _feature->_surfel_pool == nullptr || _feature->_surfel_state == nullptr ||
            _feature->_surfel_lighting == nullptr || _feature->_scene_rt_proxy == nullptr)
        {
            return;
        }

        GPUBuffer *primitive_data = rendering_data._scene_primitive_buffer;
        GPUBuffer *material_data = rendering_data._material_buffer;
        if (primitive_data == nullptr || material_data == nullptr)
            return;

        SceneRayTracingProxy *proxy = _feature->_scene_rt_proxy.get();
        const bool use_inline_ray_tracing = _feature->_use_inline_ray_tracing;
        RayTracingScene *rt_scene = use_inline_ray_tracing ? proxy->GetScene() : nullptr;
        if (use_inline_ray_tracing && rt_scene == nullptr)
            return;

        const SceneManagement::Scene *scene = rendering_data._scene;
        GPUBuffer *scene_triangle_data = nullptr;
        GPUBuffer *scene_tlas_data = nullptr;
        GPUBuffer *scene_blas_data = nullptr;
        if (!use_inline_ray_tracing)
        {
            if (scene == nullptr || scene->TriangleCount() == 0u)
                return;
            scene_triangle_data = scene->GetSceneMeshDataBuffer();
            scene_tlas_data = scene->GetTLASBuffer();
            scene_blas_data = scene->GetBLASBuffer();
            if (scene_triangle_data == nullptr || scene_tlas_data == nullptr || scene_blas_data == nullptr)
                return;
        }

        GPUBuffer *unified_light_data = proxy->GetUnifiedLightData();
        const u32 unified_light_count = proxy->GetUnifiedLightCount();
        if (use_inline_ray_tracing)
        {
            _feature->RecordRayTracingUpdates(graph);
        }

        RDG::RGHandle surfel_pool = graph.Import(_feature->_surfel_pool.get());
        RDG::RGHandle surfel_state = graph.Import(_feature->_surfel_state.get());
        RDG::RGHandle surfel_lighting = graph.Import(_feature->_surfel_lighting.get());
        RDG::RGHandle active_surfel_indices = graph.Import(_feature->_active_surfel_indices.get());
        RDG::RGHandle surfel_frame_state = graph.Import(_feature->_surfel_frame_state.get());
        for (const auto kernel : {_feature->_lighting_schedule_prepare_kernel, _feature->_lighting_schedule_kernel})
        {
            auto *shader = _feature->_lighting_compute_shader.get();
            if (!shader->IsKernelValid(kernel) || shader->GetKernelVariantCompilationState(kernel, shader->ActiveVariant(kernel)) != EShaderVariantState::kReady)
            {
                _feature->_ready_for_current_view = false;
                return;
            }
        }
        RDG::RGHandle schedule = graph.Import(_feature->_lighting_schedule.get());
        RDG::RGHandle schedule_state = graph.Import(_feature->_lighting_schedule_state.get());
        const u32 update_budget = _feature->_settings._max_lighting_updates_per_frame;
        const u32 rays_per_surfel = _feature->_settings._rays_per_surfel;
        const f32 max_ray_distance = _feature->_settings._lighting_max_ray_distance;
        const bool two_bounce = _feature->_resource_two_bounce;
        const bool second_reset = _feature->_lighting_reset_pending || _feature->_lighting_domain._reasons != 0u;
        u32 visibility_leaf_count = 0u;
        RDG::RGHandle visibility_bounds;
        if (two_bounce)
        {
            visibility_bounds = _feature->RecordVisibilityBounds(graph, rendering_data, visibility_leaf_count);
            if (!visibility_bounds.IsValid()) { _feature->_ready_for_current_view = false; return; }
        }
        RDG::RGHandle first_snapshot, geometry_snapshot, second_lighting;
        if (two_bounce)
        {
            auto *shader = _feature->_lighting_compute_shader.get();
            for (const auto kernel : {_feature->_lighting_snapshot_kernel, _feature->_lighting_compose_kernel})
                if (!shader->IsKernelValid(kernel) ||
                    shader->GetKernelVariantCompilationState(kernel, shader->ActiveVariant(kernel)) != EShaderVariantState::kReady)
                {
                    _feature->_ready_for_current_view = false;
                    return;
                }
            first_snapshot = graph.Import(_feature->_first_lighting_snapshot.get());
            geometry_snapshot = graph.Import(_feature->_geometry_snapshot.get());
            second_lighting = graph.Import(_feature->_second_lighting.get());
        }


        if (_feature->_lighting_reset_pending)
        {
            const auto reset_kernel = _feature->_lighting_reset_kernel;
            if (!_feature->_lighting_compute_shader->IsKernelValid(reset_kernel) ||
                _feature->_lighting_compute_shader->GetKernelVariantCompilationState(reset_kernel,
                    _feature->_lighting_compute_shader->ActiveVariant(reset_kernel)) != EShaderVariantState::kReady)
                return;
            const u32 max_surfel_count = _feature->_resource_max_surfel_count;
            graph.AddPass("Surfel Lighting Reset", RDG::PassDesc(RDG::EPassType::kCompute),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
                },
                [this, reset_kernel, max_surfel_count](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
                {
                    auto *shader = _feature->_lighting_compute_shader.get();
                    shader->SetBuffer(reset_kernel, "_SurfelLighting", _feature->_surfel_lighting.get());
                    shader->SetInt("_LightingMaxSurfelCount", static_cast<i32>(max_surfel_count));
                    cmd->Dispatch(shader, reset_kernel, CalculateDispatchCount(max_surfel_count, 256u), 1u, 1u);
                });
            ++_feature->_lighting_reset_count;
            _feature->_last_lighting_reset_reasons = _feature->_lighting_reset_reasons;
            _feature->_lighting_reset_reasons = 0u;
            _feature->_last_lighting_reset_frame = g_pGfxContext != nullptr
                ? static_cast<u32>(g_pGfxContext->GetFrameCount()) : 0u;
            _feature->_lighting_reset_pending = false;
        }

        const auto domain = _feature->_lighting_domain;
        const bool read_stats = _feature->_lighting_stats->_requested.exchange(false) ||
                                (g_pGfxContext->GetFrameCount() % 300u == 0u);
        if (domain._reasons != 0u || read_stats)
        {
            const auto invalidate_kernel = _feature->_lighting_invalidate_kernel;
            if (!_feature->_lighting_compute_shader->IsKernelValid(invalidate_kernel) ||
                _feature->_lighting_compute_shader->GetKernelVariantCompilationState(invalidate_kernel,
                    _feature->_lighting_compute_shader->ActiveVariant(invalidate_kernel)) != EShaderVariantState::kReady)
            {
                if (read_stats) _feature->_lighting_stats->_requested.store(true);
                _feature->_ready_for_current_view = false;
                return;
            }
            const auto stats_state = _feature->_lighting_stats;
            const u32 reset_count = _feature->_lighting_reset_count;
            const u32 reset_reasons = _feature->_last_lighting_reset_reasons;
            graph.AddPass("Surfel Lighting Invalidate", RDG::PassDesc(RDG::EPassType::kCompute),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                    surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
                    surfel_frame_state = builder.WriteAfter(surfel_frame_state, EResourceUsage::kWriteUAV);
                },
                [this, domain, read_stats, stats_state, reset_count, reset_reasons, invalidate_kernel](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
                {
                    auto *shader = _feature->_lighting_compute_shader.get();
                    const u32 frame = static_cast<u32>(g_pGfxContext->GetFrameCount());
                    Vector<Vector4f> bounds_min(16u), bounds_max(16u);
                    for (size_t i = 0u; i < domain._bounds.size(); ++i)
                    {
                        bounds_min[i] = Vector4f(domain._bounds[i]._min, 0.0f);
                        bounds_max[i] = Vector4f(domain._bounds[i]._max, 0.0f);
                    }
                    shader->SetInt("_LightingDomainGlobal", domain._global ? 1 : 0);
                    shader->SetInt("_LightingDomainCount", static_cast<i32>(domain._bounds.size()));
                    shader->SetVectorArray("_LightingDomainMin", bounds_min);
                    shader->SetVectorArray("_LightingDomainMax", bounds_max);
                    shader->SetInt("_LightingMaxSurfelCount", static_cast<i32>(_feature->_resource_max_surfel_count));
                    shader->SetInt("_SurfelFrameIndex", static_cast<i32>(frame));
                    shader->SetBuffer(invalidate_kernel, "_SurfelPool", _feature->_surfel_pool.get());
                    shader->SetBuffer(invalidate_kernel, "_SurfelLighting", _feature->_surfel_lighting.get());
                    shader->SetBuffer(invalidate_kernel, "_SurfelFrameState", _feature->_surfel_frame_state.get());
                    cmd->Dispatch(shader, invalidate_kernel, CalculateDispatchCount(_feature->_resource_max_surfel_count, 256u), 1u, 1u);
                    if (read_stats)
                    {
                        cmd->UavBarrier(_feature->_surfel_frame_state.get());
                        cmd->ReadbackBuffer(_feature->_surfel_frame_state.get(), false, sizeof(u32) * 20u,
                            [stats_state, frame, reset_count, reset_reasons, domain](const u8 *bytes, u32 size)
                            {
                                if (bytes == nullptr || size < sizeof(u32) * 20u) return;
                                const auto *values = reinterpret_cast<const u32 *>(bytes);
                                std::lock_guard lock(stats_state->_mutex);
                                if (frame < stats_state->_snapshot._frame) return;
                                auto &snapshot = stats_state->_snapshot;
                                snapshot._frame = frame;
                                snapshot._reset_count = reset_count;
                                snapshot._reasons = domain._reasons;
                                snapshot._global = domain._global ? 1u : 0u;
                                snapshot._affected = values[14];
                                snapshot._unaffected = values[15];
                                snapshot._oldest_age = values[16];
                                snapshot._retained_history = values[17];
                                snapshot._reset_reasons = reset_reasons;
                                stats_state->_snapshot._history_retention = values[19] > 0u
                                    ? static_cast<f32>(values[18]) / (1024.0f * static_cast<f32>(values[19])) : 0.0f;
                                LOG_INFO("SurfelGI history: frame={} resets={} reasons={} global={} affected={} unaffected={} oldest={} retained={}",
                                         frame, reset_count, domain._reasons, domain._global, values[14], values[15], values[16], values[17]);
                            });
                    }
                });
            _feature->_lighting_domain = {};
        }

        if (two_bounce)
        {
            graph.AddPass("Surfel Lighting Snapshot", RDG::PassDesc(RDG::EPassType::kCompute),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                    surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
                    first_snapshot = builder.WriteAfter(first_snapshot, EResourceUsage::kWriteUAV);
                    geometry_snapshot = builder.WriteAfter(geometry_snapshot, EResourceUsage::kWriteUAV);
                    second_lighting = builder.WriteAfter(second_lighting, EResourceUsage::kWriteUAV);
                },
                [this, second_reset](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
                {
                    auto *shader = _feature->_lighting_compute_shader.get(); const auto kernel = _feature->_lighting_snapshot_kernel;
                    shader->SetBuffer(kernel, "_SurfelPool", _feature->_surfel_pool.get());
                    shader->SetBuffer(kernel, "_SurfelLighting", _feature->_surfel_lighting.get());
                    shader->SetBuffer(kernel, "_SurfelFirstSnapshotWrite", _feature->_first_lighting_snapshot.get());
                    shader->SetBuffer(kernel, "_SurfelGeometrySnapshotWrite", _feature->_geometry_snapshot.get());
                    shader->SetBuffer(kernel, "_SurfelSecondLightingWrite", _feature->_second_lighting.get());
                    shader->SetInt("_SecondLightingReset", second_reset ? 1 : 0);
                    shader->SetInt("_LightingMaxSurfelCount", static_cast<i32>(_feature->_resource_max_surfel_count));
                    cmd->Dispatch(shader, kernel, CalculateDispatchCount(_feature->_resource_max_surfel_count, 256u), 1u, 1u);
                });
        }

        const u32 time_tick = _feature->_time.Tick();
        const f32 delta_seconds = _feature->_time._delta_seconds;
        for (const bool prepare : {true, false})
        {
            graph.AddPass(prepare ? "Surfel Lighting Schedule Prepare" : "Surfel Lighting Schedule", RDG::PassDesc(RDG::EPassType::kCompute),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(surfel_state, EResourceUsage::kReadSRV);
                    builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                    builder.Read(active_surfel_indices, EResourceUsage::kReadSRV);
                    // Lighting is read through the existing UAV declaration in the shared shader.
                    surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
                    schedule = builder.WriteAfter(schedule, EResourceUsage::kWriteUAV);
                    schedule_state = builder.WriteAfter(schedule_state, EResourceUsage::kWriteUAV);
                    surfel_frame_state = builder.WriteAfter(surfel_frame_state, EResourceUsage::kWriteUAV);
                },
                [this, prepare, time_tick, update_budget](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
                {
                    auto *shader = _feature->_lighting_compute_shader.get();
                    const auto kernel = prepare ? _feature->_lighting_schedule_prepare_kernel : _feature->_lighting_schedule_kernel;
                    shader->SetBuffer(kernel, "_SurfelPool", _feature->_surfel_pool.get());
                    shader->SetBuffer(kernel, "_SurfelStateRead", _feature->_surfel_state.get());
                    shader->SetBuffer(kernel, "_ActiveSurfelIndices", _feature->_active_surfel_indices.get());
                    shader->SetBuffer(kernel, "_SurfelLighting", _feature->_surfel_lighting.get());
                    shader->SetBuffer(kernel, "_SurfelFrameState", _feature->_surfel_frame_state.get());
                    shader->SetBuffer(kernel, "_LightingSchedule", _feature->_lighting_schedule.get());
                    shader->SetBuffer(kernel, "_LightingScheduleState", _feature->_lighting_schedule_state.get());
                    shader->SetInt("_LightingUpdateBudget", static_cast<i32>(update_budget));
                    shader->SetInt("_LightingMaxSurfelCount", static_cast<i32>(_feature->_resource_max_surfel_count));
                    shader->SetInt("_SurfelTimeTick", static_cast<i32>(time_tick));
                    shader->SetInt("_SurfelViewCount", static_cast<i32>(_feature->_view_matrices.size()));
                    shader->SetMatrixArray("_SurfelViewVP", _feature->_view_matrices);
                    cmd->Dispatch(shader, kernel, prepare ? 1u : CalculateDispatchCount(_feature->_resource_max_surfel_count, 256u), 1u, 1u);
                    cmd->UavBarrier();
                });
        }

        const bool generate_hits = !_feature->_settings._manual_spawn && _feature->_settings._spawn_coverage_threshold > 0.0f &&
                                   (!use_inline_ray_tracing || proxy->HasRenderableScene());
        const auto hit_candidates = generate_hits ? graph.Import(_feature->_hit_candidates.get()) : RDG::RGHandle{};
        graph.AddPass("Surfel Lighting Update", RDG::PassDesc(RDG::EPassType::kCompute),
            [&, use_inline_ray_tracing, rt_scene, proxy, primitive_data, material_data,
             scene_triangle_data, scene_tlas_data, scene_blas_data, unified_light_data]
            (RDG::RenderGraphBuilder &builder)
            {
                if (use_inline_ray_tracing)
                {
                    builder.Read(builder.Import(rt_scene), EResourceUsage::kAccelStructRead);
                    proxy->AddTraceResourceReads(builder);
                }
                else
                {
                    builder.Read(builder.Import(scene_triangle_data), EResourceUsage::kReadSRV);
                    builder.Read(builder.Import(scene_tlas_data), EResourceUsage::kReadSRV);
                    builder.Read(builder.Import(scene_blas_data), EResourceUsage::kReadSRV);
                }
                builder.Read(builder.Import(primitive_data), EResourceUsage::kReadSRV);
                builder.Read(builder.Import(material_data), EResourceUsage::kReadSRV);
                if (unified_light_data != nullptr)
                    builder.Read(builder.Import(unified_light_data), EResourceUsage::kReadSRV);
                if (generate_hits)
                {
                    builder.Read(graph.Import(_feature->_owner_buffer.get()), EResourceUsage::kReadSRV);
                    builder.Read(graph.Import(_feature->_primitive_owner_buffer.get()), EResourceUsage::kReadSRV);
                    builder.Write(hit_candidates, EResourceUsage::kWriteUAV);
                }
                builder.Read(rendering_data._rg_handles._environment_sky);
                builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                builder.Read(surfel_state, EResourceUsage::kReadSRV);
                builder.Read(active_surfel_indices, EResourceUsage::kReadSRV);
                if (two_bounce)
                {
                    builder.Read(first_snapshot, EResourceUsage::kReadSRV);
                    builder.Read(visibility_bounds, EResourceUsage::kReadSRV);
                    builder.Read(geometry_snapshot, EResourceUsage::kReadSRV);
                    builder.Read(graph.Import(_feature->_query_grid_cells.get()), EResourceUsage::kReadSRV);
                    builder.Read(graph.Import(_feature->_query_grid_indices.get()), EResourceUsage::kReadSRV);
                    second_lighting = builder.WriteAfter(second_lighting, EResourceUsage::kWriteUAV);
                }
                schedule = builder.WriteAfter(schedule, EResourceUsage::kWriteUAV);
                schedule_state = builder.WriteAfter(schedule_state, EResourceUsage::kWriteUAV);
                surfel_frame_state = builder.WriteAfter(surfel_frame_state, EResourceUsage::kWriteUAV);
                surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
            },
            [this, use_inline_ray_tracing, rt_scene, primitive_data, material_data, unified_light_data,
             unified_light_count, update_budget, rays_per_surfel, max_ray_distance, time_tick, delta_seconds, read_stats, generate_hits,
             visibility_bounds, visibility_leaf_count]
            (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &data)
            {
                auto *shader = _feature->_lighting_compute_shader.get();
                const auto kernel = _feature->_lighting_update_kernel;
                if (shader == nullptr || cmd == nullptr)
                    return;
                if (use_inline_ray_tracing)
                {
                    if (rt_scene == nullptr || !rt_scene->IsReady())
                        return;
                    shader->SetAccelerationStructure(kernel, "g_ray_tracing_scene", rt_scene);
                }
                shader->SetTexture(kernel, "_EnvironmentSky",
                                   graph.Resolve<Texture>(data._rg_handles._environment_sky));
                shader->SetBuffer(kernel, "g_primitive_data", primitive_data);
                shader->SetBuffer(kernel, "g_material_buffer", material_data);
                if (unified_light_data != nullptr)
                    shader->SetBuffer(kernel, "_UnifiedLights", unified_light_data);
                shader->SetBuffer(kernel, "_SurfelHitCandidates", generate_hits ? _feature->_hit_candidates.get() : nullptr);
                shader->SetBuffer(kernel, "_SurfelOwners", generate_hits ? _feature->_owner_buffer.get() : nullptr);
                shader->SetBuffer(kernel, "_SurfelPrimitiveOwners", generate_hits ? _feature->_primitive_owner_buffer.get() : nullptr);
                shader->SetInt("_SurfelOwnerCount", static_cast<i32>(_feature->_surface_owners.Owners().size()));
                shader->SetInt("_SurfelPrimitiveCount", static_cast<i32>(_feature->_surface_owners.PrimitiveOwners().size()));
                shader->SetInt("_GenerateHitCandidates", generate_hits ? 1 : 0);
                if (_feature->_resource_two_bounce)
                {
                    shader->SetBuffer(kernel, "_SurfelFirstSnapshotRead", _feature->_first_lighting_snapshot.get());
                    shader->SetBuffer(kernel, "_VisibilityBounds", graph.Resolve<GPUBuffer>(visibility_bounds));
                    shader->SetInt("_VisibilityLeafCount", static_cast<i32>(visibility_leaf_count));
                    shader->SetBuffer(kernel, "_SurfelGeometrySnapshotRead", _feature->_geometry_snapshot.get());
                    shader->SetBuffer(kernel, "_SurfelSecondLightingWrite", _feature->_second_lighting.get());
                    shader->SetBuffer(kernel, "_SurfelQueryGridCells", _feature->_query_grid_cells.get());
                    shader->SetBuffer(kernel, "_SurfelQueryGridIndices", _feature->_query_grid_indices.get());
                    shader->SetVector("_SurfelGridCenter", Vector4f(_feature->_grid_center, 0));
                    shader->SetInt("_SurfelGridResolution", static_cast<i32>(_feature->_resource_grid_resolution));
                    shader->SetInt("_SurfelCascadeCount", static_cast<i32>(_feature->_resource_cascade_count));
                    shader->SetFloat("_SurfelBaseCellSize", _feature->_settings._base_cell_size);
                }
                shader->SetBuffer(kernel, "_SurfelPool", _feature->_surfel_pool.get());
                shader->SetBuffer(kernel, "_SurfelStateRead", _feature->_surfel_state.get());
                shader->SetBuffer(kernel, "_ActiveSurfelIndices", _feature->_active_surfel_indices.get());
                shader->SetBuffer(kernel, "_SurfelFrameState", _feature->_surfel_frame_state.get());
                shader->SetBuffer(kernel, "_SurfelLighting", _feature->_surfel_lighting.get());
                shader->SetBuffer(kernel, "_LightingSchedule", _feature->_lighting_schedule.get());
                shader->SetBuffer(kernel, "_LightingScheduleState", _feature->_lighting_schedule_state.get());
                shader->SetInt("_LightingMaxSurfelCount", static_cast<i32>(_feature->_resource_max_surfel_count));
                const u32 frame_index = g_pGfxContext != nullptr
                    ? static_cast<u32>(g_pGfxContext->GetFrameCount()) : 0u;
                shader->SetInt("_SurfelFrameIndex", static_cast<i32>(frame_index));
                shader->SetInt("_SurfelTimeTick", static_cast<i32>(time_tick));
                shader->SetFloat("_SurfelDeltaSeconds", delta_seconds);
                shader->SetInt("_LightingUpdateBudget", static_cast<i32>(update_budget));
                shader->SetInt("_RaysPerSurfel", static_cast<i32>(rays_per_surfel));
                shader->SetFloat("_LightingMaxRayDistance", max_ray_distance);
                shader->SetInt("_UnifiedLightCount", static_cast<i32>(unified_light_count));
                cmd->Dispatch(shader, kernel, update_budget, 1u, 1u);
                _feature->_hit_candidate_count = generate_hits ? update_budget : 0u;
                cmd->UavBarrier(_feature->_surfel_frame_state.get());
                if (read_stats)
                {
                    const auto stats_state = _feature->_lighting_stats;
                    cmd->ReadbackBuffer(_feature->_surfel_frame_state.get(), false, sizeof(u32) * 64u,
                        [stats_state, frame_index, delta_seconds](const u8 *bytes, u32 size)
                        {
                            if (bytes == nullptr || size < sizeof(u32) * 64u) return;
                            const auto *values = reinterpret_cast<const u32 *>(bytes);
                            std::lock_guard lock(stats_state->_mutex);
                            auto &snapshot = stats_state->_snapshot;
                            if (frame_index < snapshot._budget_frame) return;
                            snapshot._budget_frame = frame_index;
                            snapshot._eligible = values[20];
                            snapshot._updated = values[6];
                            snapshot._backlog = values[20] - std::min(values[20], values[6]);
                            snapshot._max_update_age = values[21];
                            snapshot._max_update_seconds = static_cast<f32>(values[22]) / 4096.0f;
                            snapshot._actual_rays = values[26];
                            snapshot._update_sequence = values[27];
                            snapshot._rays_per_second = delta_seconds > 0.0f ? static_cast<f32>(values[26]) / delta_seconds : 0.0f;
                            u32 cumulative = 0u;
                            snapshot._p95_update_age_upper = 0u;
                            for (u32 bin = 0u; bin < 32u && values[20] > 0u; ++bin)
                            {
                                cumulative += values[32u + bin];
                                if (cumulative >= (values[20] * 95u + 99u) / 100u)
                                {
                                    snapshot._p95_update_age_upper = bin == 31u ? 0xffffffffu : (1u << (bin + 1u)) - 1u;
                                    break;
                                }
                            }
                        });
                }
                if (_feature->_debug_readback_pending)
                {
                    _feature->_debug_readback_pending = false;
                    const u32 rays = rays_per_surfel;
                    const u32 cursor = 0u; // GPU-owned scheduler cursor; no CPU active-count assumption.
                    const u32 reset_count = _feature->_lighting_reset_count;
                    const u32 reset_frame = _feature->_last_lighting_reset_frame;
                    cmd->ReadbackBuffer(_feature->_surfel_frame_state.get(), false, sizeof(u32) * 14u,
                        [rays, cursor, reset_count, reset_frame](const u8 *bytes, u32 size)
                        {
                            if (bytes == nullptr || size < sizeof(u32) * 14u)
                                return;
                            const auto *frame_state = reinterpret_cast<const u32 *>(bytes);
                            LOG_INFO("SurfelGI pool: active={} active_list={} high_watermark={} free={} deferred={}",
                                     frame_state[11], frame_state[9], frame_state[10], frame_state[12], frame_state[13]);
                            const u32 scheduled_updates = frame_state[8];
                            const f32 effective_ratio = scheduled_updates > 0u
                                ? static_cast<f32>(frame_state[6]) / static_cast<f32>(scheduled_updates) : 1.0f;
                            const f32 average_interval = frame_state[6] > 0u
                                ? static_cast<f32>(frame_state[9]) / static_cast<f32>(frame_state[6]) : 0.0f;
                            LOG_INFO("SurfelGI lighting: valid_updates={} invalid_skipped={} requested_updates={} "
                                     "rays_per_update={} gi_rays={} avg_interval={:.2f} effective_ratio={:.3f} "
                                     "cursor={} reset_count={} last_reset_frame={} spawned={} recycled={}",
                                     frame_state[6], frame_state[7], scheduled_updates, rays, frame_state[6] * rays,
                                     average_interval, effective_ratio, cursor, reset_count, reset_frame,
                                     frame_state[0], frame_state[1]);
                        });
                }
            });
        if (two_bounce)
        {
            const auto combined = graph.Import(_feature->_combined_lighting.get());
            graph.AddPass("Surfel Lighting Compose", RDG::PassDesc(RDG::EPassType::kCompute),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    surfel_lighting = builder.WriteAfter(surfel_lighting, EResourceUsage::kWriteUAV);
                    builder.Read(second_lighting, EResourceUsage::kReadSRV);
                    (void)builder.WriteAfter(combined, EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
                {
                    auto *shader = _feature->_lighting_compute_shader.get(); const auto kernel = _feature->_lighting_compose_kernel;
                    shader->SetBuffer(kernel, "_SurfelLighting", _feature->_surfel_lighting.get());
                    shader->SetBuffer(kernel, "_SurfelSecondLightingRead", _feature->_second_lighting.get());
                    shader->SetBuffer(kernel, "_SurfelCombinedLighting", _feature->_combined_lighting.get());
                    shader->SetInt("_LightingMaxSurfelCount", static_cast<i32>(_feature->_resource_max_surfel_count));
                    cmd->Dispatch(shader, kernel, CalculateDispatchCount(_feature->_resource_max_surfel_count, 256u), 1u, 1u);
                });
        }
    }

    SurfelDebugPass::SurfelDebugPass(SurfelGIFeature &feature)
        : RenderPass("Surfel Debug"), _feature(&feature)
    {
        _event = ERenderPassEvent::kAfterRender;
    }

    void SurfelDebugPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderingData &rendering_data)
    {
        if (_feature == nullptr)
            return;

        const bool draw_coverage = _feature->_settings._debug_coverage && _feature->_coverage_handle.IsValid();
        const bool draw_tile_grid = _feature->_settings._debug_draw_tile_grid &&
                                    _feature->_tile_grid_material != nullptr;
        const bool draw_surfels = _feature->_settings._debug_draw_surfels && _feature->_surfel_pool != nullptr &&
                                  _feature->_surfel_lighting != nullptr && _feature->_draw_args != nullptr &&
                                  _feature->_disk_material != nullptr;
        const bool finalize_migration = _feature->_migration_finalize_pending &&
                                        _feature->_compute_shader != nullptr && _feature->_surfel_pool != nullptr;
        const bool read_query_debug = _feature->_query_debug_readback_pending &&
                                      _feature->_query_debug_counters != nullptr;
        if (!draw_coverage && !draw_tile_grid && !draw_surfels && !finalize_migration && !read_query_debug)
            return;

        RDG::RGHandle color_target = rendering_data.FinalColorHandle();
        RDG::RGHandle depth_target = rendering_data._rg_handles._depth_target;
        RDG::RGHandle coverage = _feature->_coverage_handle;
        RDG::RGHandle tile_grid_source = rendering_data._rg_handles._depth_tex;
        RDG::RGHandle surfel_pool;
        RDG::RGHandle draw_args;
        RDG::RGHandle surfel_lighting;
        RDG::RGHandle surfel_state;
        RDG::RGHandle dispatch_args;
        RDG::RGHandle query_debug_counters;
        if (draw_surfels || finalize_migration)
        {
            surfel_pool = graph.Import(_feature->_surfel_pool.get());
        }
        if (draw_surfels)
        {
            draw_args = graph.Import(_feature->_draw_args.get());
            surfel_lighting = graph.Import(_feature->_surfel_lighting.get());
        }
        if (finalize_migration)
        {
            surfel_state = graph.Import(_feature->_surfel_state.get());
            dispatch_args = graph.Import(_feature->_surfel_dispatch_args.get());
        }
        if (read_query_debug)
            query_debug_counters = graph.Import(_feature->_query_debug_counters.get());
        if (draw_coverage || draw_tile_grid || draw_surfels)
        {
            graph.AddPass("Surfel Debug Overlay", RDG::PassDesc(),
                [&, draw_coverage, draw_tile_grid, draw_surfels](RDG::RenderGraphBuilder &builder)
                {
                    if (draw_coverage)
                        builder.Read(coverage, EResourceUsage::kReadSRV);
                    if (draw_tile_grid)
                        builder.Read(tile_grid_source, EResourceUsage::kReadSRV);
                    if (draw_surfels)
                    {
                        builder.Read(surfel_pool, EResourceUsage::kReadSRV);
                        builder.Read(surfel_lighting, EResourceUsage::kReadSRV);
                        builder.Read(draw_args, EResourceUsage::kIndirectArgument);
                        builder.Read(depth_target, EResourceUsage::kDSV);
                    }
                    builder.Read(color_target, EResourceUsage::kWriteRTV);
                    color_target = builder.Write(color_target, EResourceUsage::kWriteRTV);
                    rendering_data.FinalColorHandle() = color_target;
                    if (draw_surfels)
                    {
                        depth_target = builder.Write(depth_target, EResourceUsage::kDSV);
                        rendering_data._rg_handles._depth_target = depth_target;
                    }
                },
                [this, coverage, tile_grid_source, draw_coverage, draw_tile_grid, draw_surfels]
                (RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    if (draw_coverage && _feature->_coverage_debug_material != nullptr)
                        cmd->Blit(coverage, data.FinalColorHandle(), _feature->_coverage_debug_material.get());

                    if (draw_surfels)
                    {
                        _feature->_disk_material->SetBuffer(kSurfelPoolPropertyId, _feature->_surfel_pool.get());
                        _feature->_disk_material->SetBuffer(kSurfelLightingPropertyId,
                                                           _feature->_surfel_lighting.get());
                        _feature->_disk_material->SetInt(kDebugCascadePropertyId, _feature->_settings._debug_cascade);
                        _feature->_disk_material->SetInt(kDebugShowIrradiancePropertyId,
                                                        _feature->_settings._debug_show_irradiance ? 1 : 0);
                        _feature->_disk_material->SetInt(kDebugOpaqueDisksPropertyId,
                                                        _feature->_settings._debug_opaque_disks ? 1 : 0);
                        _feature->_disk_material->SetFloat(kDebugIrradianceExposurePropertyId,
                                                          _feature->_settings._debug_irradiance_exposure);
                        _feature->_disk_material->SetInt(kDebugLightingModePropertyId,
                            static_cast<i32>(_feature->_settings._debug_lighting_mode));
                        _feature->_disk_material->SetInt(Shader::PropertyID("_DebugFrameIndex"),
                            g_pGfxContext != nullptr ? static_cast<i32>(g_pGfxContext->GetFrameCount()) : 0);
                        cmd->SetRenderTarget(data.FinalColorHandle(), data._rg_handles._depth_target);
                        cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                        cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, ELoadStoreAction::kLoad);
                        cmd->DrawProceduralIndirect(_feature->_disk_material.get(), 0u, _feature->_draw_args.get());
                    }

                    if (draw_tile_grid)
                    {
                        cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                        cmd->Blit(tile_grid_source, data.FinalColorHandle(), _feature->_tile_grid_material.get());
                    }
                });
        }

        if (finalize_migration)
        {
            // Debug drawing consumes the per-frame migration flags before this cleanup pass clears them.
            graph.AddPass("Surfel Migration Finalize", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(surfel_state, EResourceUsage::kReadSRV);
                    builder.Read(dispatch_args, EResourceUsage::kIndirectArgument);
                    surfel_pool = builder.WriteAfter(surfel_pool, EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &data)
                {
                    const auto kernel = _feature->_migration_finalize_kernel;
                    _feature->_compute_shader->SetInt(kMaxSurfelCountPropertyId, static_cast<i32>(_feature->_resource_max_surfel_count));
                    _feature->_compute_shader->SetBuffer(kernel, kSurfelStateReadPropertyId, _feature->_surfel_state.get());
                    _feature->_compute_shader->SetBuffer(kernel, kSurfelPoolWritePropertyId, _feature->_surfel_pool.get());
                    cmd->Dispatch(_feature->_compute_shader.get(), _feature->_migration_finalize_kernel,
                                  _feature->_surfel_dispatch_args.get(), 0u);
                    cmd->UavBarrier(_feature->_surfel_pool.get());
                });
            _feature->_migration_finalize_pending = false;
        }

        if (read_query_debug)
        {
            graph.AddPass("Surfel Query Debug Readback", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(query_debug_counters, EResourceUsage::kWriteUAV);
                },
                [this](RDG::RenderGraph &, CommandBuffer *cmd, const RenderingData &)
                {
                    _feature->_query_debug_readback_pending = false;
                    cmd->ReadbackBuffer(_feature->_query_debug_counters.get(), false, sizeof(u32) * 5u,
                        [](const u8 *bytes, u32 size)
                        {
                            if (bytes == nullptr || size < sizeof(u32) * 5u)
                                return;
                            const auto *counters = reinterpret_cast<const u32 *>(bytes);
                            LOG_INFO("SurfelGI query: pixels={} cascades={} candidates={} fallback_pixels={} "
                                     "max_candidates={}", counters[0], counters[1], counters[2], counters[3], counters[4]);
                        });
                });
        }
    }
}
