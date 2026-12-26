#include "Render/DrawSubmissionRegistry.h"
#include "Render/Shader.h"
#include "Framework/Common/Log.h"
#include <algorithm>
#include "pch.h"
#include "Render/ShaderNameRegistry.h"
#include "SceneRenderPreparation.h"
#include "ScenePreparationJobs.h"

#include "Animation/SkinningSystem.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/DrawSubmission.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/Environment.h"
#include "Render/M4AtmosphereSettings.h"
#include "Render/FrameResource.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Render/ShadowSystem.h"
#include "Scene/LightUnits.h"
#include "Scene/Scene.h"
#include "Scene/WindField.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Components/WaterComponents.h"
#include "Scene/Components/FoliageComponents.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainInstanceQuery.h"

#include <iterator>
#include <limits>
#include <cstring>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace Ailu::Render
{
    SceneRenderPreparation::SceneRenderPreparation()
    {
        _material_data_lut[0] = 0; //default material
        MaterialData miss_mat{};
        miss_mat._base_color = Vector3f(1.0f, 0.0f, 1.0f);//洋红色
        miss_mat._base_color_tex = RenderConstants::kInvalidBindlessHandle;
        miss_mat._normal_tex = RenderConstants::kInvalidBindlessHandle;
        miss_mat._emission = Vector3f(0.0f, 0.0f, 0.0f);
        miss_mat._emission_tex = RenderConstants::kInvalidBindlessHandle;
        miss_mat._metallic = 0.0f;
        miss_mat._roughness = 1.0f;
        miss_mat._roughness_tex = RenderConstants::kInvalidBindlessHandle;
        miss_mat._metallic_tex = RenderConstants::kInvalidBindlessHandle;
        _material_data_cache.push_back(miss_mat);
    }

    GPUBuffer *SceneRenderPreparation::PrepareViewLights(u64 scene_hash, u64 camera_runtime_id,
                                                        const ShadowSet *shadow_set, FrameResource &frame_resource, ConstantBuffer &view_scene_cbuf)
    {
        view_scene_cbuf.SetData(frame_resource.GetSceneCB(scene_hash)->GetData(), sizeof(CBufferPerSceneData));
        Vector<ShaderArealLightData> view_area_lights;
        if (!_raster_area_lights.empty())
            view_area_lights = _raster_area_lights;
        ApplyShadowSetToLightData(shadow_set, view_scene_cbuf, view_area_lights);
        // Shadow matrices are per view; keep uploads separate across frame slots, scenes and cameras.
        auto *area_buffer = frame_resource.GetAreaLightBuffer(scene_hash, camera_runtime_id,
                                                       static_cast<u32>(view_area_lights.size()));
        const ShaderArealLightData empty_area{};
        if (view_area_lights.empty())
            area_buffer->SetData(reinterpret_cast<const u8 *>(&empty_area), sizeof(empty_area));
        else
            area_buffer->SetData(view_area_lights);
        return area_buffer;
    }

    void SceneRenderPreparation::Prepare(const Scene &s, FrameResource &frame_resource, const EnvironmentRuntimeData &environment, u64 frame_index)
    {
        if (_scene_render_data._scene != &s)
        {
            _gi_cache.clear();
        }
        if (_terrain_scene_identity != s.ID())
        {
            _terrain_history.clear();
            _terrain_scene_identity = s.ID();
        }
        _scene_render_data = {};
        _scene_render_data._wind_field = s.GetWindFieldSnapshot();
        _scene_render_data._weather = s.GetWeatherSnapshot();
        _environment = environment;
        _scene_render_data._environment = &_environment;
        PrepareMaterial(s, frame_resource);
        BuildScenePrimitives(s, frame_resource);
        if (_foliage_scene_identity != s.ID())
        {
            _foliage_cache.clear();
            _foliage_scene_identity = s.ID();
        }
        PrepareTerrains(s, frame_resource, frame_index);
        PrepareWaters(s);
        PrepareFoliages(s, frame_resource, frame_index);
        PrepareScene(s, frame_resource, frame_index);
        PrepareLight(s, frame_resource);
        _scene_render_data._scene = &s;
        _scene_render_data._primitives = &_scene_primitives;
        _scene_render_data._primitive_data = &_primitive_data;
        _scene_render_data._material_data = &_material_data_cache;
        _prepared_frame = frame_index;
        _scene_render_data._frame_index = frame_index;
    }

    void SceneRenderPreparation::PrepareTerrains(const Scene &scene, FrameResource &frame_resource, u64 frame_index)
    {
        _terrains.clear();
        std::erase_if(_terrain_history, [&scene](const auto &entry) { return !scene.IsValidEntity(entry.first); });
        const auto &registry = scene.GetRegister();
        const auto &components = registry.View<ECS::TerrainComponent>();
        _terrains.reserve(components.size());
        for (u64 index = 0u; index < components.size(); ++index)
        {
            const auto &component = components[index];
            const auto entity = registry.GetEntity<ECS::TerrainComponent>(index);
            TerrainRenderInstance instance;
            instance._entity_identity = entity;
            instance._scene_identity = scene.ID();
            instance._asset_guid = component._terrain.GetGuid();
            instance._asset_revision = component._terrain.Handle().GetRevision();
            instance._lod_error = component._lod_error;
            instance._cast_shadow = component._cast_shadow;
            if (const auto *tag = registry.GetComponent<ECS::TagComponent>(entity))
                instance._layer_mask = tag->_layer_mask;
            if (scene.IsEntityPendingDelete(entity) || !scene.IsEntityEnabled(entity) ||
                !registry.IsComponentEnabled<ECS::TerrainComponent>(entity) || !component._visible)
                instance._state = ETerrainDerivedState::kNotRequired;
            else if (!ResolveTerrainTranslation(scene, entity, instance._translation, &instance._error))
                instance._state = ETerrainDerivedState::kFailed;
            else if (!std::isfinite(component._lod_error) || component._lod_error <= 0.0f)
            {
                instance._state = ETerrainDerivedState::kFailed;
                instance._error = "Terrain LOD error must be finite and positive";
            }
            else
            {
                auto snapshot = component._terrain.ResolveMutableSnapshot();
                if (!snapshot || snapshot->GetData()._heights.empty())
                {
                    instance._state = ETerrainDerivedState::kFailed;
                    instance._error = "Terrain asset snapshot is missing";
                }
                else
                {
                    instance._asset = snapshot;
                    frame_resource.RetainAssetSnapshot(snapshot);
                    auto [bounds, inserted] = _terrain_bounds.try_emplace(snapshot->ID());
                    if (inserted)
                    {
                        const auto &data = snapshot->GetData();
                        const auto change_set = snapshot->GetPublishedChangeSet();
                        auto source = _terrain_bounds.end();
                        if (change_set && !change_set->_layout_changed && !change_set->_terrain_metadata_changed &&
                            change_set->_target_content_hash != 0u)
                        {
                            source = std::find_if(_terrain_bounds.begin(), _terrain_bounds.end(), [&](const auto &candidate)
                            {
                                const auto &cached = candidate.second;
                                return cached._guid == instance._asset_guid && cached._revision == change_set->_from_snapshot_revision &&
                                    cached._content_hash == change_set->_source_content_hash && cached._resolution == data._height_resolution;
                            });
                        }
                        auto &cached = bounds->second;
                        cached._asset = snapshot;
                        cached._guid = instance._asset_guid;
                        cached._revision = change_set ? change_set->_to_snapshot_revision : instance._asset_revision;
                        cached._resolution = data._height_resolution;
                        const u32 blocks_x = (data._height_resolution.x + 63u) / 64u;
                        const u32 blocks_y = (data._height_resolution.y + 63u) / 64u;
                        const auto update_block = [&](u32 block_x, u32 block_y)
                        {
                            const u32 x0 = block_x * 64u;
                            const u32 y0 = block_y * 64u;
                            const u32 x1 = std::min(x0 + 64u, data._height_resolution.x);
                            const u32 y1 = std::min(y0 + 64u, data._height_resolution.y);
                            f32 minimum = std::numeric_limits<f32>::max();
                            f32 maximum = std::numeric_limits<f32>::lowest();
                            for (u32 y = y0; y < y1; ++y)
                            {
                                const auto row = data._heights.begin() + static_cast<ptrdiff_t>(y) * data._height_resolution.x + x0;
                                const auto [row_min, row_max] = std::minmax_element(row, row + (x1 - x0));
                                minimum = std::min(minimum, *row_min);
                                maximum = std::max(maximum, *row_max);
                            }
                            cached._height_block_ranges[static_cast<size_t>(block_y) * blocks_x + block_x] = {minimum, maximum};
                        };
                        if (source != _terrain_bounds.end() && source->second._height_block_ranges.size() == static_cast<size_t>(blocks_x) * blocks_y)
                        {
                            cached._height_block_ranges = source->second._height_block_ranges;
                            for (const auto &rect : change_set->_dirty_height_blocks)
                            {
                                if (rect.Empty())
                                    continue;
                                const u32 first_x = rect._minimum.x / 64u;
                                const u32 last_x = (rect._maximum.x - 1u) / 64u;
                                const u32 first_y = rect._minimum.y / 64u;
                                const u32 last_y = (rect._maximum.y - 1u) / 64u;
                                for (u32 block_y = first_y; block_y <= last_y; ++block_y)
                                {
                                    for (u32 block_x = first_x; block_x <= last_x; ++block_x)
                                        update_block(block_x, block_y);
                                }
                            }
                        }
                        else
                        {
                            cached._height_block_ranges.resize(static_cast<size_t>(blocks_x) * blocks_y);
                            for (u32 block_y = 0u; block_y < blocks_y; ++block_y)
                            {
                                for (u32 block_x = 0u; block_x < blocks_x; ++block_x)
                                    update_block(block_x, block_y);
                            }
                        }
                        cached._minimum = std::min_element(cached._height_block_ranges.begin(), cached._height_block_ranges.end(),
                            [](const auto &lhs, const auto &rhs) { return lhs.first < rhs.first; })->first;
                        cached._maximum = std::max_element(cached._height_block_ranges.begin(), cached._height_block_ranges.end(),
                            [](const auto &lhs, const auto &rhs) { return lhs.second < rhs.second; })->second;
                        cached._content_hash = change_set && change_set->_target_content_hash != 0u
                            ? change_set->_target_content_hash : TerrainContentHash(data);
                    }
                    const auto size = snapshot->GetData()._size;
                    instance._world_bounds = AABB(instance._translation + Vector3f(0.0f, bounds->second._minimum, 0.0f),
                                                   instance._translation + Vector3f(size.x, bounds->second._maximum, size.y));
                }
            }
            auto &history = _terrain_history[entity];
            const bool active = instance._state == ETerrainDerivedState::kPending;
            const bool continuous = history._epoch != 0u && history._last_frame + 1u == frame_index && history._active && active;
            instance._previous_translation = continuous ? history._translation : instance._translation;
            const f32 finite_lod_error = std::isfinite(instance._lod_error) ? instance._lod_error : 2.0f;
            if (history._epoch == 0u || history._last_frame + 1u != frame_index || history._active != active ||
                history._asset_guid != instance._asset_guid || history._asset_revision != instance._asset_revision ||
                history._translation != instance._translation || history._lod_error != finite_lod_error ||
                history._layer_mask != instance._layer_mask || history._cast_shadow != instance._cast_shadow)
                ++history._epoch;
            instance._instance_epoch = history._epoch;
            history._asset_guid = instance._asset_guid;
            history._asset_revision = instance._asset_revision;
            history._translation = instance._translation;
            history._lod_error = finite_lod_error;
            history._layer_mask = instance._layer_mask;
            history._cast_shadow = instance._cast_shadow;
            history._active = active;
            history._last_frame = frame_index;
            _terrains.emplace_back(std::move(instance));
        }
        std::erase_if(_terrain_bounds, [](const auto &entry) { return entry.second._asset.expired(); });
        _scene_render_data._terrains = &_terrains;
    }

    void SceneRenderPreparation::PrepareWaters(const Scene &scene)
    {
        _waters.clear();
        const auto &registry = scene.GetRegister();
        const auto &components = registry.View<ECS::WaterSurfaceComponent>();
        _waters.reserve(components.size());
        for (u64 index = 0u; index < components.size(); ++index)
        {
            const auto &component = components[index];
            const auto entity = registry.GetEntity<ECS::WaterSurfaceComponent>(index);
            if (scene.IsEntityPendingDelete(entity) || !scene.IsEntityEnabled(entity) ||
                !registry.IsComponentEnabled<ECS::WaterSurfaceComponent>(entity) || !component._visible)
            {
                continue;
            }
            if (!std::isfinite(component._size.x) || !std::isfinite(component._size.y) ||
                component._size.x <= 1e-4f || component._size.y <= 1e-4f)
            {
                continue;
            }

            WaterRenderInstance instance{};
            instance._entity_identity = entity;
            instance._scene_identity = scene.ID();
            if (const auto *tag = registry.GetComponent<ECS::TagComponent>(entity))
            {
                instance._layer_mask = tag->_layer_mask;
            }
            if (const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity))
            {
                instance._world_matrix = transform->GetRenderWorldMatrix();
            }
            instance._size = component._size;
            instance._grid_resolution = component._grid_resolution;
            instance._shallow_color = component._shallow_color;
            instance._deep_color = component._deep_color;
            instance._absorption = component._absorption;
            instance._refraction_strength = component._refraction_strength;
            instance._roughness = component._roughness;
            instance._wave_amplitude = component._wave_amplitude;
            instance._wave_frequency = component._wave_frequency;
            instance._wave_speed = component._wave_speed;
            instance._normal_strength = component._normal_strength;
            instance._normal_scale = component._normal_scale;
            instance._wind_influence = component._wind_influence;
            instance._foam_depth = component._foam_depth;
            instance._foam_intensity = component._foam_intensity;
            instance._edge_fade_depth = component._edge_fade_depth;
            instance._wave_steepness = component._wave_steepness;
            instance._sss_intensity = component._sss_intensity;
            instance._caustics_intensity = component._caustics_intensity;
            instance._caustics_scale = component._caustics_scale;
            instance._ssr_intensity = component._ssr_intensity;
            instance._ssr_max_distance = component._ssr_max_distance;
            instance._underwater_fog_density = component._underwater_fog_density;

            const f32 half_x = component._size.x * 0.5f;
            const f32 half_z = component._size.y * 0.5f;
            const f32 half_y = std::max(0.25f, std::abs(component._wave_amplitude) + 0.1f);
            const AABB local_bounds(Vector3f(-half_x, -half_y, -half_z), Vector3f(half_x, half_y, half_z));
            instance._world_bounds = local_bounds * instance._world_matrix;
            _waters.emplace_back(std::move(instance));
        }
        _scene_render_data._waters = &_waters;
    }

    void SceneRenderPreparation::PrepareFoliages(const Scene &scene, FrameResource &frame_resource, u64 frame_index)
    {
        _foliages.clear();
        std::erase_if(_foliage_cache, [&scene](const auto &entry) { return !scene.IsValidEntity(entry.first); });
        const auto &registry = scene.GetRegister();
        const auto &components = registry.View<ECS::FoliageComponent>();
        _foliages.reserve(components.size());
        for (u64 index = 0u; index < components.size(); ++index)
        {
            const auto &component = components[index];
            const auto entity = registry.GetEntity<ECS::FoliageComponent>(index);
            if (scene.IsEntityPendingDelete(entity) || !scene.IsEntityEnabled(entity) ||
                !registry.IsComponentEnabled<ECS::FoliageComponent>(entity) || !component._visible ||
                component._layers.empty() || component._chunks.empty() || component._instances.empty())
                continue;

            FoliageRenderInstance instance{};
            instance._entity_identity = entity;
            instance._scene_identity = scene.ID();
            instance._cast_shadow = component._cast_shadow;
            instance._visible = component._visible;
            instance._density_scale = std::clamp(component._density_scale, 0.0f, 1.0f);
            instance._wind_strength = component._wind_strength;
            if (const auto *tag = registry.GetComponent<ECS::TagComponent>(entity))
                instance._layer_mask = tag->_layer_mask;
            if (const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity))
            {
                instance._world_matrix = transform->GetRenderWorldMatrix();
                instance._prev_world_matrix = transform->_prev_render_world_matrix;
            }

            instance._layers.reserve(component._layers.size());
            for (const auto &layer_desc : component._layers)
            {
                FoliageRenderLayer layer{};
                const u32 lod_count = ECS::GetFoliageLayerLodCount(layer_desc);
                layer._lods.reserve(lod_count);
                for (u32 lod_index = 0u; lod_index < lod_count; ++lod_index)
                {
                    const auto lod_desc = ECS::ResolveFoliageLayerLod(layer_desc, lod_index);
                    FoliageRenderLod lod{};
                    lod._mesh = lod_desc._mesh.ResolveMutableSnapshot();
                    lod._material = lod_desc._material.ResolveMutableSnapshot();
                    if (lod._mesh)
                        frame_resource.RetainAssetSnapshot(lod._mesh);
                    if (lod._material)
                        frame_resource.RetainAssetSnapshot(lod._material);
                    lod._submesh_index = lod_desc._submesh_index;
                    lod._screen_relative_transition = lod_desc._screen_relative_transition;
                    lod._max_distance = lod_desc._max_distance;
                    lod._cast_shadow = lod_desc._cast_shadow;
                    layer._lods.push_back(std::move(lod));
                }
                if (!layer._lods.empty())
                {
                    layer._mesh = layer._lods.front()._mesh;
                    layer._material = layer._lods.front()._material;
                    layer._submesh_index = layer._lods.front()._submesh_index;
                }
                layer._cull_distance = layer_desc._cull_distance;
                layer._fade_range = layer_desc._fade_range;
                layer._shadow_cull_distance = layer_desc._shadow_cull_distance;
                layer._cast_shadow = layer_desc._cast_shadow;
                instance._layers.push_back(std::move(layer));
            }

            auto &cache = _foliage_cache[entity];
            if (!cache._payload || cache._revision != component._revision)
            {
                auto payload = MakeRef<FoliageRenderPayload>();
                payload->_revision = component._revision;
                payload->_chunks.reserve(component._chunks.size());
                for (const auto &chunk_desc : component._chunks)
                {
                    FoliageChunkData chunk{};
                    chunk._local_bounds = AABB(chunk_desc._bounds_min, chunk_desc._bounds_max);
                    chunk._layer_index = chunk_desc._layer_index;
                    chunk._instance_offset = chunk_desc._instance_offset;
                    chunk._instance_count = chunk_desc._instance_count;
                    payload->_chunks.push_back(chunk);
                }
                payload->_instances = component._instances;
                cache._payload = std::move(payload);
                cache._revision = component._revision;
            }
            cache._last_frame = frame_index;
            instance._payload = cache._payload;
            _foliages.emplace_back(std::move(instance));
        }
        _scene_render_data._foliages = &_foliages;
    }

    void SceneRenderPreparation::BuildScenePrimitives(const Scene &s, FrameResource &frame_resource)
    {
        PROFILE_BLOCK_CPU("RenderPrepare.BuildPrimitives")
        ScratchScope task_scratch(_primitive_build_scratch);
        _scene_primitives.clear();
        _primitive_data.clear();
        _primitive_gi_data.clear();
        auto &r = s.GetRegister();
        _static_probe_system.Update(s);
        _static_probe_system.BuildGPUData(_static_diffuse_probe_groups, _static_diffuse_probe_data);
        AL_ASSERT(_static_diffuse_probe_groups.size() <= RenderConstants::kMaxStaticDiffuseProbeGroupCount);
        AL_ASSERT(_static_diffuse_probe_data.size() <= RenderConstants::kMaxStaticDiffuseProbeCount);
        ScratchHashMap<ECS::Entity, u32> gi_data_indices(task_scratch.Resource());
        auto collect_gi_data = [this, &r, &gi_data_indices](auto &renderables)
        {
            using ComponentType = std::remove_cvref_t<decltype(*renderables.begin())>;
            for (u32 entity_index = 0u; entity_index < renderables.size(); ++entity_index)
            {
                const ECS::Entity entity = r.GetEntity<ComponentType>(entity_index);
                if (!r.IsComponentEnabled<ComponentType>(entity))
                    continue;
                const auto *transform = r.GetComponent<ComponentType, ECS::TransformComponent>(entity_index);
                if (transform == nullptr)
                    continue;
                Vector3f anchor = transform->GetRenderPosition();
                if (!renderables[entity_index]._transformed_aabbs.empty())
                    anchor = renderables[entity_index]._transformed_aabbs[0].Center();
                SphericalHarmonicsL2 sh;
                f32 weight = 0.0f;
                auto &cache = _gi_cache[entity];
                if (cache._valid && cache._revision == _static_probe_system.Revision() && cache._anchor == anchor)
                {
                    sh = cache._sh;
                    weight = 1.0f;
                }
                else if (_static_probe_system.Sample(anchor, sh, weight) && weight > 0.0f)
                {
                    cache._sh = sh;
                    cache._anchor = anchor;
                    cache._revision = _static_probe_system.Revision();
                    cache._valid = true;
                }
                else
                {
                    cache._valid = false;
                    continue;
                }
                PrimitiveGIData gi_data{};
                for (u32 coefficient = 0u; coefficient < SphericalHarmonicsL2::kCoefficientCount; ++coefficient)
                    gi_data._sh[coefficient] = sh._coefficients[coefficient];
                gi_data_indices[entity] = static_cast<u32>(_primitive_gi_data.size());
                _primitive_gi_data.emplace_back(gi_data);
            }
        };
        collect_gi_data(r.View<ECS::StaticMeshComponent>());
        collect_gi_data(r.View<ECS::CSkeletonMesh>());

        struct PrimitiveBuildChunk
        {
            explicit PrimitiveBuildChunk(std::pmr::memory_resource *resource) : _primitives(resource), _primitive_data(resource) {}
            ScratchVector<ScenePrimitive> _primitives;
            ScratchVector<PrimitiveData> _primitive_data;
        };

        auto build_chunks = [this, &s, &r, &gi_data_indices, &frame_resource](auto &renderables, bool is_skinned)
        {
            using ComponentType = std::remove_cvref_t<decltype(*renderables.begin())>;
            constexpr u32 kChunkSize = 256u;
            const u32 renderable_count = static_cast<u32>(renderables.size());
            const u32 chunk_count = (renderable_count + kChunkSize - 1u) / kChunkSize;
            ScratchScope chunk_scratch(_primitive_build_scratch);
            ScratchVector<PrimitiveBuildChunk> chunks(chunk_scratch.Resource());
            chunks.reserve(chunk_count);
            // Reserve every output on the caller before dispatch. No worker may allocate from this unsynchronized arena.
            for (u32 chunk_index = 0u; chunk_index < chunk_count; ++chunk_index)
            {
                auto &chunk = chunks.emplace_back(chunk_scratch.Resource());
                const u32 begin = chunk_index * kChunkSize;
                const u32 end = std::min(begin + kChunkSize, renderable_count);
                u32 primitive_capacity = 0u;
                for (u32 entity_index = begin; entity_index < end; ++entity_index)
                {
                    const auto &renderable = renderables[entity_index];
                    const ECS::Entity entity = r.GetEntity<ComponentType>(entity_index);
                    if (!s.IsEntityEnabled(entity) || !r.IsComponentEnabled<ComponentType>(entity) || !renderable._p_mesh)
                        continue;
                    frame_resource.RetainAssetSnapshot(renderable._p_mesh);
                    for (const auto &material : renderable._p_mats)
                        frame_resource.RetainAssetSnapshot(material);
                    if (renderable._p_mesh->GetVertexBuffer() != nullptr)
                        primitive_capacity += renderable._p_mesh->SubmeshCount();
                }
                chunk._primitives.reserve(primitive_capacity);
                chunk._primitive_data.reserve(primitive_capacity);
            }
            ScenePreparationJobs build_jobs(JobSystem::Get(), chunk_scratch.Resource(), chunk_count);
            for (u32 chunk_index = 0u; chunk_index < chunk_count; ++chunk_index)
            {
                const u32 begin = chunk_index * kChunkSize;
                const u32 end = std::min(begin + kChunkSize, renderable_count);
                build_jobs.Dispatch([&, begin, end, chunk_index, is_skinned]()
                {
                    auto &chunk = chunks[chunk_index];
                    for (u32 entity_index = begin; entity_index < end; ++entity_index)
                    {
                        auto &renderable = renderables[entity_index];
                        const ECS::Entity entity = r.GetEntity<ComponentType>(entity_index);
                        if (!s.IsEntityEnabled(entity) || !r.IsComponentEnabled<ComponentType>(entity) || !renderable._p_mesh)
                            continue;
                        const auto *tag = r.GetComponent<ECS::TagComponent>(entity);
                        const u32 layer_mask = tag != nullptr ? tag->_layer_mask : 1u;
                        auto *mesh = renderable._p_mesh.get();
                        if (mesh->GetVertexBuffer() == nullptr)
                            continue;
                        const auto &transform = r.GetComponent<ComponentType, ECS::TransformComponent>(entity_index);
                        const Matrix4x4f &local_to_world = transform->GetRenderWorldMatrix();
                        Matrix4x4f world_to_local;
                        Vector3f inv_scale;
                        if constexpr (std::is_same_v<ComponentType, ECS::StaticMeshComponent>)
                        {
                            if (renderable._cached_inv_render_version == transform->GetRenderWorldVersion())
                            {
                                world_to_local = renderable._cached_world_to_local;
                                inv_scale = renderable._cached_inv_scale;
                            }
                            else
                            {
                                world_to_local = MatrixInverse(local_to_world);
                                inv_scale = Vector3f::kOne / transform->_local_transform._scale;
                            }
                        }
                        else
                        {
                            world_to_local = MatrixInverse(local_to_world);
                            inv_scale = Vector3f::kOne / transform->_local_transform._scale;
                        }
                        VertexBuffer *vertex_buffer = is_skinned ?
                            ECS::SkinningSystem::ResolveVertexBuffer(mesh, static_cast<u32>(entity)) : nullptr;
                        if (vertex_buffer == nullptr)
                            vertex_buffer = mesh->GetVertexBuffer().get();
                        for (u16 submesh_index = 0u; submesh_index < mesh->SubmeshCount(); ++submesh_index)
                        {
                            Material *material = renderable._p_mats.size() > submesh_index && renderable._p_mats[submesh_index]
                                ? renderable._p_mats[submesh_index].get() : nullptr;
                            PrimitiveData data{};
                            data._gi_data_index = std::numeric_limits<u32>::max();
                            data._local_to_world = local_to_world;
                            data._world_to_local = world_to_local;
                            data._prev_local_to_world = transform->_prev_render_world_matrix;
                            data._max_inv_scale = std::max(inv_scale.x, std::max(inv_scale.y, inv_scale.z));
                            data._entity_id = static_cast<u32>(entity);
                            const auto gi_data_it = gi_data_indices.find(entity);
                            if (gi_data_it != gi_data_indices.end())
                                data._gi_data_index = gi_data_it->second;
                            if (material != nullptr)
                            {
                                const auto material_it = _material_data_lut.find(material->ID());
                                data._material_id = material_it != _material_data_lut.end() ? material_it->second : 0u;
                            }
                            data._submesh_id = submesh_index;
                            data._flags = is_skinned ? kPrimitiveSkinned : kPrimitiveNone;
                            data._flags |= renderable._motion_vector_type == ECS::EMotionVectorType::kPerObject ?
                                kPrimitivePerObjectMotion : 0u;
                            data._flags |= renderable._motion_vector_type == ECS::EMotionVectorType::kForceZero ?
                                kPrimitiveForceZeroMotion : 0u;
                            const auto range = s.GetBVHNodeRange(entity, submesh_index);
                            data._blas_node_start = range.x;
                            data._blas_node_count = range.y;
                            const i32 position_index = mesh->GetBindlessVertexStreamIndex(EVertexSemantic::kPosition, vertex_buffer);
                            const i32 normal_index = mesh->GetBindlessVertexStreamIndex(EVertexSemantic::kNormal, vertex_buffer);
                            const i32 uv_index = mesh->GetBindlessVertexStreamIndex(EVertexSemantic::kTexcoord0, vertex_buffer);
                            const i32 tangent_index = mesh->GetBindlessVertexStreamIndex(EVertexSemantic::kTangent, vertex_buffer);
                            data._position_bindless_idx = position_index >= 0 ? static_cast<u32>(position_index) :
                                RenderConstants::kInvalidBindlessHandle;
                            data._normal_bindless_idx = normal_index >= 0 ? static_cast<u32>(normal_index) :
                                RenderConstants::kInvalidBindlessHandle;
                            data._uv_bindless_idx = uv_index >= 0 ? static_cast<u32>(uv_index) :
                                RenderConstants::kInvalidBindlessHandle;
                            data._tangent_bindless_idx = tangent_index >= 0 ? static_cast<u32>(tangent_index) :
                                RenderConstants::kInvalidBindlessHandle;
                            auto *index_buffer = mesh->GetIndexBuffer(submesh_index).get();
                            data._index_bindless_idx = index_buffer != nullptr ?
                                static_cast<u32>(index_buffer->GetBindlessSRVIndex()) : RenderConstants::kInvalidBindlessHandle;
                            data._submesh_triangle_count = mesh->GetTriangleCount(submesh_index);
                            if (chunk._primitives.size() == chunk._primitives.capacity() || chunk._primitive_data.size() == chunk._primitive_data.capacity())
                                throw std::length_error("Scene primitive count exceeded the reserved task output capacity");
                            chunk._primitives.emplace_back(ScenePrimitive{static_cast<u32>(chunk._primitives.size()),
                                static_cast<u32>(entity), mesh, material, vertex_buffer, index_buffer,
                                0u,
                                renderable._transformed_aabbs[submesh_index + 1u], submesh_index,
                                static_cast<u16>(data._flags), entity, layer_mask});
                            chunk._primitive_data.emplace_back(data);
                        }
                    }
                });
            }
            build_jobs.Complete(); // Join and release captures before merge, including worker failures.
            for (auto &chunk : chunks)
            {
                const u32 primitive_offset = static_cast<u32>(_primitive_data.size());
                for (auto &primitive : chunk._primitives)
                {
                    primitive._primitive_index += primitive_offset;
                    _scene_primitives.emplace_back(primitive);
                }
                _primitive_data.insert(_primitive_data.end(), chunk._primitive_data.begin(), chunk._primitive_data.end());
            }
        };

        build_chunks(s.GetRegister().View<ECS::StaticMeshComponent>(), false);
        build_chunks(s.GetRegister().View<ECS::CSkeletonMesh>(), true);
        for (auto &primitive : _scene_primitives)
        {
            DrawGeometryKey geometry_key{};
            geometry_key._vertex_buffer = primitive._vertex_buffer != nullptr
                ? primitive._vertex_buffer->TypedHandle<BufferTag>() : BufferHandle{};
            geometry_key._index_buffer = primitive._index_buffer != nullptr
                ? primitive._index_buffer->TypedHandle<BufferTag>() : BufferHandle{};
            geometry_key._vertex_buffer_id = primitive._vertex_buffer != nullptr ? primitive._vertex_buffer->ID() : 0u;
            geometry_key._index_buffer_id = primitive._index_buffer != nullptr ? primitive._index_buffer->ID() : 0u;
            geometry_key._index_count = primitive._index_buffer != nullptr ? primitive._index_buffer->GetCount() : 0u;
            geometry_key._submesh_index = primitive._submesh_index;
            primitive._geometry_id = DrawSubmissionRegistry::Get().InternGeometry(geometry_key);
        }
        AL_ASSERT(_primitive_data.size() <= RenderConstants::kMaxScenePrimitiveCount);
        auto *primitive_buffer = frame_resource.GetScenePrimitiveBuffer(s.ID(), static_cast<u32>(_primitive_data.size()));
        auto *primitive_gi_buffer = frame_resource.GetScenePrimitiveGIDataBuffer(s.ID(), static_cast<u32>(_primitive_gi_data.size()));
        auto *static_probe_group_buffer = frame_resource.GetStaticDiffuseProbeGroupBuffer(s.ID(), static_cast<u32>(_static_diffuse_probe_groups.size()));
        auto *static_probe_data_buffer = frame_resource.GetStaticDiffuseProbeDataBuffer(s.ID(), static_cast<u32>(_static_diffuse_probe_data.size()));
        // Empty StructuredBuffer bindings still need a valid initialized element.
        const auto upload = [](auto *buffer, const auto &data)
        {
            if (data.empty())
            {
                using Element = typename std::decay_t<decltype(data)>::value_type;
                const Element dummy{};
                buffer->SetData(reinterpret_cast<const u8 *>(&dummy), sizeof(dummy));
            }
            else
                buffer->SetData(data);
        };
        if (_primitive_data.empty())
        {
            PrimitiveData dummy{};
            dummy._gi_data_index = UINT32_MAX;
            primitive_buffer->SetData(reinterpret_cast<const u8 *>(&dummy), sizeof(dummy));
        }
        else
            upload(primitive_buffer, _primitive_data);
        upload(primitive_gi_buffer, _primitive_gi_data);
        // The shader enumerates GetDimensions(), i.e. allocated capacity rather
        // than actual group count. Clear unused entries after a grow or deletion.
        const auto group_capacity = static_cast<size_t>(static_probe_group_buffer->GetRequestedSize() /
                                                        sizeof(StaticDiffuseProbeGroupData));
        if (group_capacity == _static_diffuse_probe_groups.size())
            upload(static_probe_group_buffer, _static_diffuse_probe_groups);
        else
        {
            auto groups = _static_diffuse_probe_groups;
            groups.resize(group_capacity, StaticDiffuseProbeGroupData{});
            static_probe_group_buffer->SetData(groups);
        }
        upload(static_probe_data_buffer, _static_diffuse_probe_data);
        _scene_render_data._scene_primitive_buffer = primitive_buffer;
        _scene_render_data._material_buffer = frame_resource.GetMaterialBuffer(s.ID());
        _scene_render_data._primitive_data = &_primitive_data;
        _scene_render_data._scene_primitives = &_scene_primitives;
        Shader::SetGlobalBuffer("g_primitive_data", primitive_buffer);
        ComputeShader::SetGlobalBuffer("g_primitive_data", primitive_buffer);
        Shader::SetGlobalBuffer("g_primitive_gi_data", primitive_gi_buffer);
        ComputeShader::SetGlobalBuffer("g_primitive_gi_data", primitive_gi_buffer);
        Shader::SetGlobalBuffer("g_static_diffuse_probe_groups", static_probe_group_buffer);
        Shader::SetGlobalBuffer("g_static_diffuse_probe_data", static_probe_data_buffer);
        ComputeShader::SetGlobalBuffer("g_static_diffuse_probe_groups", static_probe_group_buffer);
        ComputeShader::SetGlobalBuffer("g_static_diffuse_probe_data", static_probe_data_buffer);
        frame_resource.ResetPrimitiveIndices();
        Shader::SetGlobalBuffer("g_instance_primitive_indices", frame_resource.GetPrimitiveIndexBuffer());
    }

    void SceneRenderPreparation::BindGlobals(FrameResource &frame_resource) const
    {
        const auto &s = *_scene_render_data._scene;
        Shader::SetGlobalBuffer("g_primitive_data", _scene_render_data._scene_primitive_buffer);
        ComputeShader::SetGlobalBuffer("g_primitive_data", _scene_render_data._scene_primitive_buffer);
        auto *primitive_gi = frame_resource.GetScenePrimitiveGIDataBuffer(s.ID(), static_cast<u32>(_primitive_gi_data.size()));
        Shader::SetGlobalBuffer("g_primitive_gi_data", primitive_gi);
        ComputeShader::SetGlobalBuffer("g_primitive_gi_data", primitive_gi);
        auto *probe_groups = frame_resource.GetStaticDiffuseProbeGroupBuffer(s.ID(), static_cast<u32>(_static_diffuse_probe_groups.size()));
        auto *probe_data = frame_resource.GetStaticDiffuseProbeDataBuffer(s.ID(), static_cast<u32>(_static_diffuse_probe_data.size()));
        Shader::SetGlobalBuffer("g_static_diffuse_probe_groups", probe_groups);
        Shader::SetGlobalBuffer("g_static_diffuse_probe_data", probe_data);
        ComputeShader::SetGlobalBuffer("g_static_diffuse_probe_groups", probe_groups);
        ComputeShader::SetGlobalBuffer("g_static_diffuse_probe_data", probe_data);
        Shader::SetGlobalBuffer("g_instance_primitive_indices", frame_resource.GetPrimitiveIndexBuffer());
        auto *scene_buffer = s.GetSceneMeshDataBuffer();
        ComputeShader::SetGlobalBuffer("g_scene", scene_buffer);
        ComputeShader::SetGlobalBuffer("g_tlas_buffer", s.GetTLASBuffer());
        ComputeShader::SetGlobalBuffer("g_blas_buffer", s.GetBLASBuffer());
        ComputeShader::SetGlobalBuffer("g_material_buffer", _scene_render_data._material_buffer);
        ComputeShader::SetGlobalInt("_scene_bindless_idx", scene_buffer ? scene_buffer->GetBindlessSRVIndex() : RenderConstants::kInvalidBindlessHandle);
        ComputeShader::SetGlobalInt("_tlas_count", s.GetTLASNodeCount());
        ComputeShader::SetGlobalInt("_blas_count", s.GetBLASNodeCount());
        ComputeShader::SetGlobalInt("_inst_count", static_cast<u32>(_primitive_data.size()));
        ComputeShader::SetGlobalInt("_tri_count", s.TriangleCount());
    }

    void SceneRenderPreparation::RefreshScenePrimitiveVertexBuffers(Vector<ViewRenderData> &views)
    {
        for (auto &primitive : _scene_primitives)
        {
            if ((primitive._flags & kPrimitiveSkinned) == 0u)
                continue;
            if (auto *vertex_buffer = ECS::SkinningSystem::ResolveVertexBuffer(primitive._mesh, primitive._entity_id);
                vertex_buffer != nullptr && vertex_buffer != primitive._vertex_buffer)
            {
                primitive._vertex_buffer = vertex_buffer;
                DrawGeometryKey geometry_key{};
                geometry_key._vertex_buffer = vertex_buffer->TypedHandle<BufferTag>();
                geometry_key._index_buffer = primitive._index_buffer != nullptr
                    ? primitive._index_buffer->TypedHandle<BufferTag>() : BufferHandle{};
                geometry_key._vertex_buffer_id = vertex_buffer->ID();
                geometry_key._index_buffer_id = primitive._index_buffer != nullptr ? primitive._index_buffer->ID() : 0u;
                geometry_key._index_count = primitive._index_buffer != nullptr ? primitive._index_buffer->GetCount() : 0u;
                geometry_key._submesh_index = primitive._submesh_index;
                primitive._geometry_id = DrawSubmissionRegistry::Get().InternGeometry(geometry_key);
            }
        }
        for (auto &view : views)
        {
            if (_scene_render_data._scene == nullptr || view._scene_id != _scene_render_data._scene->ID())
                continue;
            for (auto &[queue, objects] : view._cull_result)
            {
                (void)queue;
                for (auto &object : objects)
                {
                    if (object._primitive_index < _scene_primitives.size())
                    {
                        object._vertex_buffer = _scene_primitives[object._primitive_index]._vertex_buffer;
                        object._geometry_id = _scene_primitives[object._primitive_index]._geometry_id;
                    }
                }
            }
        }
    }

    void SceneRenderPreparation::PrepareScene(const Scene &s, FrameResource &frame_resource, u64 frame_index)
    {
        auto scene_data_buffer = s.GetSceneMeshDataBuffer();
        ComputeShader::SetGlobalBuffer("g_scene", scene_data_buffer);
        ComputeShader::SetGlobalBuffer("g_tlas_buffer", s.GetTLASBuffer());
        ComputeShader::SetGlobalBuffer("g_blas_buffer", s.GetBLASBuffer());
        ComputeShader::SetGlobalBuffer("g_material_buffer", frame_resource.GetMaterialBuffer(s.ID()));
        ComputeShader::SetGlobalInt("_scene_bindless_idx", scene_data_buffer ? scene_data_buffer->GetBindlessSRVIndex() : RenderConstants::kInvalidBindlessHandle);
        ComputeShader::SetGlobalInt("_tlas_count", s.GetTLASNodeCount());
        ComputeShader::SetGlobalInt("_blas_count", s.GetBLASNodeCount());
        ComputeShader::SetGlobalInt("_inst_count", static_cast<u32>(_primitive_data.size()));
        ComputeShader::SetGlobalInt("_tri_count", s.TriangleCount());
        _scene_render_data._base_scene_cbuf = frame_resource.GetSceneCB(s.ID());
        auto scene_data = ConstantBuffer::As<CBufferPerSceneData>(_scene_render_data._base_scene_cbuf);
        std::memset(static_cast<void *>(scene_data), 0, sizeof(*scene_data));
        scene_data->g_IndirectLightingIntensity = s._light_data._indirect_lighting_intensity;
        scene_data->g_EnvironmentIntensity = _scene_render_data._environment != nullptr && _scene_render_data._environment->_enable_ibl
            ? _scene_render_data._environment->_intensity : 0.0f;
        scene_data->g_EnvironmentRotation = _scene_render_data._environment != nullptr ? _scene_render_data._environment->_rotation : 0.0f;
        const auto *environment = _scene_render_data._environment;
        const auto atmosphere = ResolveAtmosphereMedium(environment ? environment->_clouds : ECS::EnvironmentCloudSettings{}, environment && !environment->_is_texture_source);
        scene_data->_AtmospherePlanet = atmosphere._planet;
        scene_data->_AtmospherePlanetExtra = atmosphere._planet_extra;
        const auto &weather = _scene_render_data._weather;
        if (weather._active)
        {
            scene_data->_WeatherPrecipitation = Vector4f(weather._precipitation_rate, weather._snow_fraction, weather._snow_accumulation, weather._override_weight);
            scene_data->_WeatherEnvironment = Vector4f(weather._cloud_coverage, weather._fog_density, weather._temperature, weather._humidity);
        }
        if (environment && !environment->_is_texture_source && environment->_clouds._unified_cloud_sun_scattering &&
            environment->_transmittance_lut && environment->_transmittance_lut->IsReady())
        {
            const i32 index = environment->_transmittance_lut->GetBindlessSRVIndex();
            if (index >= 0) scene_data->_atmosphere_sun_lut_plus_one = static_cast<u32>(index) + 1u;
        }
        const WindFieldSnapshot &wind = _scene_render_data._wind_field;
        if (wind._has_global_wind)
        {
            scene_data->_WindDirectionAndSpeed = Vector4f(wind._direction.x, wind._direction.y, wind._direction.z, wind._speed);
            scene_data->_WindGustAndTurbulence = Vector4f(
                wind._gust_strength, wind._gust_spatial_frequency, wind._turbulence, wind._cloud_speed_scale);
            scene_data->_WindAdvectionCur = Vector4f(
                wind._cur_advection.x, wind._cur_advection.y, wind._cur_advection.z, wind._cur_gust_phase);
            scene_data->_WindAdvectionPrev = Vector4f(
                wind._prev_advection.x, wind._prev_advection.y, wind._prev_advection.z, wind._prev_gust_phase);
        }
        f32 t = TimeMgr::Get().TickTimeSinceLoad, dt = TimeMgr::Get().s_delta_time, sdt = TimeMgr::Get().s_smooth_delta_time;
        scene_data->_Time = Vector4f(t / 20, t, t * 2, (f32) frame_index);
        scene_data->_SinTime = Vector4f(sin(t / 8), sin(t / 4), sin(t / 2), sin(t));
        scene_data->_CosTime = Vector4f(cos(t / 8), cos(t / 4), cos(t / 2), cos(t));
        scene_data->_DeltaTime = Vector4f(dt, 1 / dt, sdt, 1 / sdt);
        scene_data->_FrameIndex = (u32)frame_index;
    }

    void SceneRenderPreparation::PrepareLight(const Scene &s, FrameResource &frame_resource)
    {
        PROFILE_BLOCK_CPU("RenderPrepare.Light")
        _raster_area_lights.clear();
        uint16_t updated_light_num = 0u;
        u32 direction_light_index = 0u, point_light_index = 0u, spot_light_index = 0u, area_light_index = 0u;
        auto per_scene_cbuf_data = ConstantBuffer::As<CBufferPerSceneData>(frame_resource.GetSceneCB(s.ID()));
        const u32 directional_light_capacity = static_cast<u32>(std::size(per_scene_cbuf_data->_DirectionalLights));
        const u32 point_light_capacity = static_cast<u32>(std::size(per_scene_cbuf_data->_PointLights));
        const u32 spot_light_capacity = static_cast<u32>(std::size(per_scene_cbuf_data->_SpotLights));
        std::fill(std::begin(per_scene_cbuf_data->_PointIES), std::end(per_scene_cbuf_data->_PointIES), ShaderPunctualIESData{});
        std::fill(std::begin(per_scene_cbuf_data->_SpotIES), std::end(per_scene_cbuf_data->_SpotIES), ShaderPunctualIESData{});
        const auto prepare_ies = [this, &frame_resource](const ECS::LightComponent &component)
        {
            ShaderPunctualIESData result{};
            const auto &light = component._light;
            if (light._ies_profile_guid.IsEmpty())
                return result;
            const auto invalid_profile = [&](const char *reason)
            {
                if (_ies_warned_profiles.insert(light._ies_profile_guid).second)
                    LOG_WARNING("IES profile {} unavailable/unsupported: {}. Using legacy punctual light.", light._ies_profile_guid.ToString(), reason);
                return ShaderPunctualIESData{};
            };
            auto texture = light._ies_profile.ResolveMutableSnapshot();
            if (!texture || !texture->IsReady() || texture->GetBindlessSRVIndex() < 0 ||
                texture->PixelFormat() != EALGFormat::kALGFormatR32G32B32A32_FLOAT ||
                texture->Width() != 361u || texture->Height() != 722u)
                return invalid_profile("invalid or unready IES texture");
            float header[4]{};
            const auto bytes = texture->TryGetCpuMipData(0u);
            if (bytes.size() < sizeof(header))
                return invalid_profile("missing CPU photometric metadata");
            std::memcpy(header, bytes.data(), sizeof(header));
            if (header[0] != 731249.f || !std::isfinite(header[1]) || header[1] <= 0.f ||
                !std::isfinite(header[2]) || header[2] <= 0.f || !std::isfinite(header[3]) || header[3] < 0.f || header[3] > 180.f)
                return invalid_profile("invalid photometric header");
            // Existing spot shadow/culling covers at most authored full cone and 90-degree frustum.
            // Wide IES uses directional Point (cube shadow); no silently clipped photometry.
            if (component._type == ECS::ELightType::kSpot && header[3] > std::min(45.f, .5f * light._spot_outer_angle))
                return invalid_profile("profile exceeds Spot cone/shadow coverage; use Point with cube shadow or a narrower profile");
            float scale = 1.f / ECS::kLuminousEfficacyLmPerWatt;
            if (!light._ies_absolute)
            {
                const float intensity = std::max(light._intensity, 0.f);
                switch (light._intensity_unit)
                {
                case ECS::ELightIntensityUnit::kCandela: scale *= intensity / header[2]; break;
                case ECS::ELightIntensityUnit::kLumen: scale *= intensity / header[1]; break;
                case ECS::ELightIntensityUnit::kWatt: scale = intensity / header[1]; break;
                default: return invalid_profile("normalized IES requires cd, lm, or W intensity unit");
                }
            }
            if (!std::isfinite(light._ies_multiplier) || !std::isfinite(scale))
                return result;
            result._axis = light._light_dir.xyz;
            result._c0 = light._ies_c0_ws;
            result._c90 = light._ies_c90_ws;
            result._radiometric_color_per_cd = ECS::GetLightColor(component) * (scale * std::max(light._ies_multiplier, 0.f));
            result._texture_plus_one = static_cast<u32>(texture->GetBindlessSRVIndex()) + 1u;
            result._revision_low = static_cast<u32>(light._ies_profile.Handle().GetRevision());
            frame_resource.RetainAssetSnapshot(texture);
            return result;
        };
        for (const auto &comp: s.GetRegister().View<ECS::LightComponent>())
        {
            auto &light_data = comp._light;
            const Vector3f light_radiometric_color = ECS::GetLightColor(comp) * ECS::GetLightRadiometricScale(comp);
            bool is_cur_light_comp_active = true;
            if (comp._type == ECS::ELightType::kDirectional)
            {
                if (direction_light_index >= directional_light_capacity)
                {
                    if ((_fixed_light_warning_mask & 1u) == 0u)
                        LOG_WARNING("Raster directional light capacity {} exceeded; extra lights are skipped.",
                                    directional_light_capacity);
                    _fixed_light_warning_mask |= 1u;
                    continue;
                }
                per_scene_cbuf_data->_DirectionalLights[direction_light_index]._shadowmap_index = -1;
                if (!is_cur_light_comp_active)
                {
                    per_scene_cbuf_data->_DirectionalLights[direction_light_index]._LightDir = Vector3f::kZero;
                    per_scene_cbuf_data->_DirectionalLights[direction_light_index]._LightParam0 = 0.0f;
                    per_scene_cbuf_data->_DirectionalLights[direction_light_index]._LightColor = Colors::kBlack.xyz;
                    continue;
                }
                per_scene_cbuf_data->_DirectionalLights[direction_light_index]._LightColor = light_radiometric_color;
                per_scene_cbuf_data->_DirectionalLights[direction_light_index]._LightDir = light_data._light_dir.xyz;
                per_scene_cbuf_data->_DirectionalLights[direction_light_index]._LightParam0 = light_data._angular_radius;
                per_scene_cbuf_data->_MainlightWorldPosition = light_data._light_dir.xyz;
                per_scene_cbuf_data->_MainlightColor = light_radiometric_color;
                _scene_render_data._mainlight_world_position = per_scene_cbuf_data->_MainlightWorldPosition;
                ++direction_light_index;
            }
            else if (comp._type == ECS::ELightType::kPoint)
            {
                if (point_light_index >= point_light_capacity)
                {
                    if ((_fixed_light_warning_mask & 2u) == 0u)
                        LOG_WARNING("Raster point light capacity {} exceeded; extra lights are skipped.",
                                    point_light_capacity);
                    _fixed_light_warning_mask |= 2u;
                    continue;
                }
                per_scene_cbuf_data->_PointLights[point_light_index]._shadowmap_index = -1;
                if (!is_cur_light_comp_active)
                {
                    per_scene_cbuf_data->_PointLights[point_light_index]._LightParam0 = 0.0;
                    per_scene_cbuf_data->_PointLights[point_light_index]._LightColor = Colors::kBlack.xyz;
                    continue;
                }
                per_scene_cbuf_data->_PointIES[point_light_index] = prepare_ies(comp);
                per_scene_cbuf_data->_PointLights[point_light_index]._LightColor = light_radiometric_color;
                per_scene_cbuf_data->_PointLights[point_light_index]._LightPos = light_data._light_pos.xyz;
                per_scene_cbuf_data->_PointLights[point_light_index]._LightParam0 = light_data._range;
                per_scene_cbuf_data->_PointLights[point_light_index++]._LightParam1 = light_data._source_radius;
            }
            else if (comp._type == ECS::ELightType::kSpot)
            {
                if (spot_light_index >= spot_light_capacity)
                {
                    if ((_fixed_light_warning_mask & 4u) == 0u)
                        LOG_WARNING("Raster spot light capacity {} exceeded; extra lights are skipped.",
                                    spot_light_capacity);
                    _fixed_light_warning_mask |= 4u;
                    continue;
                }
                per_scene_cbuf_data->_SpotLights[spot_light_index]._shadowmap_index = -1;
                if (!is_cur_light_comp_active)
                {
                    per_scene_cbuf_data->_SpotLights[spot_light_index]._LightColor = Colors::kBlack.xyz;
                    continue;
                }
                per_scene_cbuf_data->_SpotIES[spot_light_index] = prepare_ies(comp);
                per_scene_cbuf_data->_SpotLights[spot_light_index]._LightColor = light_radiometric_color;
                per_scene_cbuf_data->_SpotLights[spot_light_index]._LightPos = light_data._light_pos.xyz;
                per_scene_cbuf_data->_SpotLights[spot_light_index]._LightDir = light_data._light_dir.xyz;
                per_scene_cbuf_data->_SpotLights[spot_light_index]._Rdius = light_data._range;
                float inner_cos = cos(light_data._spot_inner_angle / 2 * k2Radius);
                float outer_cos = cos(light_data._spot_outer_angle / 2 * k2Radius);
                per_scene_cbuf_data->_SpotLights[spot_light_index]._LightAngleScale = 1.0f / std::max(0.001f, (inner_cos - outer_cos));
                per_scene_cbuf_data->_SpotLights[spot_light_index]._LightAngleOffset = -outer_cos * per_scene_cbuf_data->_SpotLights[spot_light_index]._LightAngleScale;
                ++spot_light_index;
            }
            else if (comp._type == ECS::ELightType::kArea)
            {
                ShaderArealLightData area{};
                area._shadowmap_index = -1;
                area._LightColor = light_radiometric_color;
                area._ShadowDistance = light_data._range;
                for (u32 index = 0u; index < 4u; ++index)
                    area._points[index].xyz = light_data._area_points[index];
                area._is_twosided = light_data._is_two_side;
                _raster_area_lights.emplace_back(area);
                ++area_light_index;
            }
            ++updated_light_num;
        }
        per_scene_cbuf_data->_ActiveLightCount.x = direction_light_index;
        per_scene_cbuf_data->_ActiveLightCount.y = point_light_index;
        per_scene_cbuf_data->_ActiveLightCount.z = spot_light_index;
        per_scene_cbuf_data->_ActiveLightCount.w = area_light_index;
        if (updated_light_num == 0)
        {
            per_scene_cbuf_data->_DirectionalLights[0]._LightColor = Colors::kBlack.xyz;
            per_scene_cbuf_data->_DirectionalLights[0]._LightDir = {0.0f, 0.0f, 0.0f};
        }
        // 没有方向光的场景（纯自发光 / 纯 GI 测试）也必须给 _MainlightWorldPosition 一个合法朝向：
        // 体积光对它做了 normalize，零向量会产出 NaN，写进整张体积光 3D 贴图后整屏发黑；大气/天空也读同一个量。
        // 这里退化成一盏正上方的虚拟太阳：朝向合法、颜色为黑，不会照亮任何东西。
        if (direction_light_index == 0u)
        {
            per_scene_cbuf_data->_MainlightWorldPosition = Vector3f(0.0f, 1.0f, 0.0f);
            per_scene_cbuf_data->_MainlightColor = Colors::kBlack.xyz;
            _scene_render_data._mainlight_world_position = per_scene_cbuf_data->_MainlightWorldPosition;
        }
        for (const auto &vxgi: s.GetRegister().View<ECS::CVXGI>())
        {
            _scene_render_data._is_debug_voxel = vxgi._is_draw_voxel;
            _scene_render_data._vxgi_debug_mipmap = vxgi._mipmap;
            per_scene_cbuf_data->g_VXGI_Center.xyz = vxgi._center;
            per_scene_cbuf_data->g_VXGI_GridNum.xyz = vxgi._grid_num;
            per_scene_cbuf_data->g_VXGI_GridSize.xyz = vxgi._grid_size;
            per_scene_cbuf_data->g_VXGI_Size.xyz = vxgi._size;
            per_scene_cbuf_data->g_VXGI_Center.w = vxgi._max_distance;
            per_scene_cbuf_data->g_VXGI_GridSize.w = vxgi._min_distance;
            per_scene_cbuf_data->g_VXGI_Size.w = tanf(vxgi._diffuse_cone_angle * k2Radius * 0.5f);
            break;
        }
    }

    static void FillMaterialData(Material* src, MaterialData& dst)
    {
        dst._base_color_tex         = RenderConstants::kInvalidBindlessHandle;
        dst._normal_tex             = RenderConstants::kInvalidBindlessHandle;
        dst._roughness_tex = RenderConstants::kInvalidBindlessHandle;
        dst._metallic_tex = RenderConstants::kInvalidBindlessHandle;
        dst._emission_tex           = RenderConstants::kInvalidBindlessHandle;
        dst._emission_strength      = 0.0f;
        dst._sigma_a                = Vector3f::kZero;
        dst._opacity = 1.0f;
        dst._flags = 0u;
        dst._uv_transform_mask = 0u;
        if (src != nullptr && src->IsStandardLit())
        {
            // Mirror the raster standard lit path: only the checker id is forwarded, everything else is standard.
            dst._material_id = src->MaterialID() == EMaterialID::kChecker ? AL_MATERIAL_ID_CHECKER : AL_MATERIAL_ID_STANDARD;
            const auto *albedo_prop = src->MainProperty(ETextureUsage::kAlbedo);
            if (albedo_prop != nullptr)
            {
                dst._base_color = albedo_prop->GetValue<Vector4f>().xyz;
                dst._opacity = albedo_prop->GetValue<Vector4f>().w;
            }
            if (src->SurfaceType() == ESurfaceType::kTransparent)
                dst._flags |= AL_MATERIAL_FLAG_ALPHA_BLEND;
            if (auto base_color_tex = src->MainTex(ETextureUsage::kAlbedo); base_color_tex)
            {
                dst._base_color_tex = base_color_tex->GetBindlessSRVIndex();
            }
            const auto *metallic_prop = src->MainProperty(ETextureUsage::kMetallic);
            if (metallic_prop != nullptr)
                dst._metallic = metallic_prop->GetValue<f32>();
            const auto *roughness_prop = src->MainProperty(ETextureUsage::kRoughness);
            if (roughness_prop != nullptr)
                dst._roughness = std::max(0.0f, roughness_prop->GetValue<f32>());
            const auto normal_height = src->GetVector("_NormalHeightParameters");
            if (auto normal_tex = src->MainTex(ETextureUsage::kNormal); normal_tex && normal_height.w <= 0.5f)
            {
                dst._normal_tex = normal_tex->GetBindlessSRVIndex();
            }
            if (auto roughness_tex = src->MainTex(ETextureUsage::kRoughness); roughness_tex)
                dst._roughness_tex = roughness_tex->GetBindlessSRVIndex();
            if (auto metallic_tex = src->MainTex(ETextureUsage::kMetallic); metallic_tex)
                dst._metallic_tex = metallic_tex->GetBindlessSRVIndex();
            const auto *emission_prop = src->MainProperty(ETextureUsage::kEmission);
            if (emission_prop != nullptr)
            {
                dst._emission = emission_prop->GetValue<Color>().xyz;
                dst._emission_strength = 1.0f;
            }
            if (auto emission_tex = src->MainTex(ETextureUsage::kEmission); emission_tex)
            {
                dst._emission_tex = emission_tex->GetBindlessSRVIndex();
                dst._emission_strength = 1.0f;
            }
            dst._ior = src->GetFloat("_IOR");
            dst._transmission = src->GetFloat("_Transmission");
            dst._sigma_a = src->GetPathTracerSigmaA();
            static const ShaderPropertyId s_base_color_texture = ShaderPropertyRegistry::Get().Intern("_AlbedoTex");
            dst._base_color_sampler = src->GetTextureSamplerIndex(s_base_color_texture);
            static const ShaderPropertyId s_normal_texture = ShaderPropertyRegistry::Get().Intern("_NormalTex");
            dst._normal_sampler = src->GetTextureSamplerIndex(s_normal_texture);
            static const ShaderPropertyId s_roughness_texture = ShaderPropertyRegistry::Get().Intern("_RoughnessTex");
            dst._roughness_sampler = src->GetTextureSamplerIndex(s_roughness_texture);
            static const ShaderPropertyId s_metallic_texture = ShaderPropertyRegistry::Get().Intern("_MetallicTex");
            dst._metallic_sampler = src->GetTextureSamplerIndex(s_metallic_texture);
            static const ShaderPropertyId s_emission_texture = ShaderPropertyRegistry::Get().Intern("_EmissionTex");
            dst._emission_sampler = src->GetTextureSamplerIndex(s_emission_texture);
            dst._base_color_uv = src->GetTextureUVTransform(ETextureUsage::kAlbedo);
            dst._normal_uv = src->GetTextureUVTransform(ETextureUsage::kNormal);
            dst._roughness_uv = src->GetTextureUVTransform(ETextureUsage::kRoughness);
            dst._metallic_uv = src->GetTextureUVTransform(ETextureUsage::kMetallic);
            dst._specular_uv = src->GetTextureUVTransform(ETextureUsage::kSpecular);
            dst._emission_uv = src->GetTextureUVTransform(ETextureUsage::kEmission);
            dst._uv_transform_mask = 0x3fu;

        }
        //dst._base_color        = Vector3f::kOne;
        //dst._metallic          = src.metallic;
        //dst._roughness         = src.roughness;
        //dst._specular          = src.specular;
        //dst._ior               = src.ior;
        //dst._opacity           = src.opacity;

        // dst._emission          = src.emission_color;
        // dst._emission_strength = src.emission_intensity;

        // dst._base_color_tex    = src.base_color_tex ? src.base_color_tex->BindlessIndex() : kInvalidTex;
        // dst._normal_tex        = src.normal_tex     ? src.normal_tex->BindlessIndex()     : kInvalidTex;
        // dst._emission_tex      = src.emission_tex ? src.emission_tex->BindlessIndex() : kInvalidTex;

        // dst._flags = 0;
        // if (src.is_metallic)   dst._flags |= kMaterial_Metallic;
        // if (src.is_emissive)   dst._flags |= kMaterial_Emissive;
        // if (src.is_thin)       dst._flags |= kMaterial_Thin;
    }


    void SceneRenderPreparation::PrepareMaterial(const Scene &s, FrameResource &frame_resource)
    {
        PROFILE_BLOCK_CPU("RenderPrepare.Material")

        // Preserve last-writer behavior if distinct materials share a material-data key.
        ScratchScope scratch(GetThreadScratchAllocator());
        ScratchHashMap<u64, const Material *> prepared_materials(scratch.Resource());
        auto collect_materials = [this, &prepared_materials](auto &renderables)
        {
            for (auto &renderable : renderables)
            {
                for (auto &material : renderable._p_mats)
                {
                    if (material == nullptr)
                        continue;
                    const ObjectId material_key = material->ID();
                    auto [prepared, first_use] = prepared_materials.try_emplace(material_key, material.get());
                    if (!first_use && prepared->second == material.get())
                        continue;
                    prepared->second = material.get();
                    auto [entry, inserted] = _material_data_lut.try_emplace(
                        material_key, static_cast<u32>(_material_data_cache.size()));
                    if (inserted)
                    {
                        _material_data_cache.push_back(MaterialData());
                    }
                    FillMaterialData(material.get(), _material_data_cache[entry->second]);
                }
            }
        };
        collect_materials(s.GetRegister().View<ECS::StaticMeshComponent>());
        collect_materials(s.GetRegister().View<ECS::CSkeletonMesh>());
        if (_material_data_cache.size() > std::numeric_limits<u32>::max() / sizeof(MaterialData))
            throw std::length_error("Prepared material table exceeds the frontend upload byte-size limit");
        const auto material_count = static_cast<u32>(_material_data_cache.size());
        frame_resource.GetMaterialBuffer(s.ID(), material_count)->SetData(
            reinterpret_cast<const u8 *>(_material_data_cache.data()), material_count * sizeof(MaterialData));
    }

    void SceneRenderPreparation::ApplyShadowSetToLightData(const ShadowSet *shadow_set, ConstantBuffer &view_scene_cbuf,
                                                          Vector<ShaderArealLightData> &view_area_lights)
    {
        auto *scene_cb_data = ConstantBuffer::As<CBufferPerSceneData>(&view_scene_cbuf);
        for (u16 i = 0u; i < std::size(scene_cb_data->_DirectionalLights); ++i)
            scene_cb_data->_DirectionalLights[i]._shadowmap_index = -1;
        for (u16 i = 0u; i < std::size(scene_cb_data->_PointLights); ++i)
            scene_cb_data->_PointLights[i]._shadowmap_index = -1;
        for (u16 i = 0u; i < std::size(scene_cb_data->_SpotLights); ++i)
            scene_cb_data->_SpotLights[i]._shadowmap_index = -1;
        for (auto &light : view_area_lights)
            light._shadowmap_index = -1;
        if (shadow_set == nullptr || !shadow_set->_valid)
            return;

        if (shadow_set->_directional._view_count > 0u)
        {
            scene_cb_data->_DirectionalLights[0]._shadowmap_index = 0;
            scene_cb_data->_DirectionalLights[0]._ShadowDistance = shadow_set->_directional._shadow_distance;
        }
        for (const ShadowView &view : shadow_set->_views)
        {
            switch (view._type)
            {
            case EShadowViewType::kDirectional:
                if (view._light_index < std::size(scene_cb_data->_DirectionalLights))
                {
                    auto &light = scene_cb_data->_DirectionalLights[view._light_index];
                    light._constant_bias = view._constant_bias;
                    light._slope_bias = view._slope_bias;
                }
                break;
            case EShadowViewType::kSpot:
                if (view._light_index < std::size(scene_cb_data->_SpotLights))
                {
                    auto &light = scene_cb_data->_SpotLights[view._light_index];
                    light._shadowmap_index = view._target_slice;
                    light._ShadowDistance = view._camera_far;
                    light._shadow_matrix = view._shadow_matrix;
                    light._constant_bias = view._constant_bias;
                    light._slope_bias = view._slope_bias;
                }
                break;
            case EShadowViewType::kArea:
                if (view._light_index < view_area_lights.size())
                {
                    auto &light = view_area_lights[view._light_index];
                    light._shadowmap_index = view._target_slice;
                    light._ShadowDistance = view._camera_far;
                    light._shadow_matrix = view._shadow_matrix;
                    light._constant_bias = view._constant_bias;
                    light._slope_bias = view._slope_bias;
                }
                break;
            case EShadowViewType::kPoint:
                if (view._light_index < std::size(scene_cb_data->_PointLights))
                {
                    auto &light = scene_cb_data->_PointLights[view._light_index];
                    light._shadowmap_index = view._shadow_map_index;
                    light._ShadowDistance = view._camera_far;
                    light._constant_bias = view._constant_bias;
                    light._slope_bias = view._slope_bias;
                }
                break;
            default:
                break;
            }
        }
    }
}
