#include "Scene/EntitySerializer.h"
#include "Assets/Documents/SceneDocuments.h"

#include "Assets/PrefabAsset.h"
#include "Assets/AssetReferences.h"
#include "Assets/AssetDatabase.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/2D/Sprite.h"
#include "Render/Mesh.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Terrain/TerrainAsset.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/AudioComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Components/WaterComponents.h"
#include "Scene/Components/FoliageComponents.h"
#include "Scene/FoliageAuthoring.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Scene/Scene.h"
#include "Scene/SceneStreamingSystem.h"

#include <algorithm>
#include <stdexcept>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Ailu::SceneManagement
{
    Ref<ResolvedAssetSet> CreateResolvedAssetSet()
    {
        return std::make_shared<ResolvedAssetSet>();
    }

    using namespace Render;
    namespace
    {
        bool SetEntityLoadError(String *error, String message)
        {
            if (error != nullptr)
                *error = std::move(message);
            return false;
        }

        Ref<Material> EmbeddedMaterial(const ResolvedAssetSet &assets, const Guid &mesh_guid, size_t slot)
        {
            const auto found = assets._embedded_materials.find(mesh_guid);
            return found != assets._embedded_materials.end() && slot < found->second.size() ? found->second[slot] : nullptr;
        }

        bool RestoreMaterials(const ResolvedAssetSet &assets, const Guid &mesh_guid, const Vector<String> &guids,
                              Vector<Ref<Material>> &materials)
        {
            materials.clear();
            materials.reserve(guids.size());
            for (size_t slot = 0u; slot < guids.size(); ++slot)
            {
                const Guid guid(guids[slot]);
                auto material = assets.Resolve<Material>(guid);
                if (!material)
                    material = EmbeddedMaterial(assets, mesh_guid, slot);
                if (!material && !guid.IsEmpty() && !assets.AllowsUnresolved(guid))
                    return false;
                // Preserve slot order, including unresolved optional slots.
                materials.emplace_back(std::move(material));
            }
            return true;
        }

        bool RestoreEntityComponents(Scene &scene, ECS::Entity entity, const SceneEntityDocument &entity_doc,
                                     const ResolvedAssetSet &assets, u32 doc_index, String *out_error)
        {
            auto &reg = scene.GetRegister();
            auto is_component_disabled = [](const SceneEntityDocument &document, StringView name)
            {
                return std::find(document._disabled_components.begin(), document._disabled_components.end(), name) !=
                       document._disabled_components.end();
            };
            if (entity_doc._has_transform_component)
            {
                // CreateEntityInternal 已预置默认 TransformComponent，这里只覆盖文件中的本地变换。
                auto *component = reg.GetComponent<ECS::TransformComponent>(entity);
                if (component == nullptr)
                    component = &reg.AddComponent<ECS::TransformComponent>(entity);
                component->_local_transform._position = entity_doc._transform_component._position;
                component->_local_transform._rotation = entity_doc._transform_component._rotation;
                component->_local_transform._scale = entity_doc._transform_component._scale;
            }
            if (entity_doc._has_script_component)
            {
                auto &component = reg.AddComponent<ECS::ScriptComponent>(entity);
                reg.SetComponentEnabled<ECS::ScriptComponent>(entity, !is_component_disabled(entity_doc, "ScriptComponent"));
                component._script_asset = entity_doc._script_component._script_asset;
                component._properties = entity_doc._script_component._properties;
            }
            if (entity_doc._has_static_mesh_component)
            {
                auto &component = reg.AddComponent<ECS::StaticMeshComponent>(entity);
                component._mesh_guid = entity_doc._static_mesh_component._mesh_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._static_mesh_component._mesh_guid);
                component._material_guids.clear();
                for (const String &guid : entity_doc._static_mesh_component._material_guids)
                    component._material_guids.emplace_back(guid.empty() ? Guid::EmptyGuid() : Guid(guid));
                reg.SetComponentEnabled<ECS::StaticMeshComponent>(entity, !is_component_disabled(entity_doc, "StaticMeshComponent"));
                if (!entity_doc._static_mesh_component._mesh_guid.empty())
                {
                    const Guid mesh_guid(entity_doc._static_mesh_component._mesh_guid);
                    component._p_mesh = assets.Resolve<Mesh>(mesh_guid);
                    if (component._p_mesh != nullptr)
                    {
                        component._transformed_aabbs.resize(component._p_mesh->SubmeshCount() + 1u);
                    }
                }
                if (!RestoreMaterials(assets, component._mesh_guid, entity_doc._static_mesh_component._material_guids, component._p_mats))
                    return SetEntityLoadError(out_error, std::format("Required material unavailable at Entities[{}].StaticMesh", doc_index));
            }
            if (entity_doc._has_light_component)
            {
                auto &component = reg.AddComponent<ECS::LightComponent>(entity);
                reg.SetComponentEnabled<ECS::LightComponent>(entity, !is_component_disabled(entity_doc, "LightComponent"));
                entity_doc._light_component.ApplyTo(component);
                component._light._ies_profile = assets.Reference<Render::Texture2D>(component._light._ies_profile_guid);
            }
            if (entity_doc._has_camera_component)
            {
                auto &component = reg.AddComponent<ECS::CCamera>(entity);
                reg.SetComponentEnabled<ECS::CCamera>(entity, !is_component_disabled(entity_doc, "CCamera"));
                entity_doc._camera_component.ApplyTo(component);
            }
            if (entity_doc._has_local_volumetric_cloud_component)
            {
                reg.AddComponent<ECS::LocalVolumetricCloudComponent>(entity) = entity_doc._local_volumetric_cloud_component;
                reg.SetComponentEnabled<ECS::LocalVolumetricCloudComponent>(
                    entity, !is_component_disabled(entity_doc, "LocalVolumetricCloudComponent"));
            }
            if (entity_doc._has_local_fog_volume_component)
            {
                reg.AddComponent<ECS::LocalFogVolumeComponent>(entity) = entity_doc._local_fog_volume_component;
                reg.SetComponentEnabled<ECS::LocalFogVolumeComponent>(
                    entity, !is_component_disabled(entity_doc, "LocalFogVolumeComponent"));
            }
            if (entity_doc._has_postprocess_volume_component)
            {
                auto &component = reg.AddComponent<ECS::PostprocessVolumeComponent>(entity);
                reg.SetComponentEnabled<ECS::PostprocessVolumeComponent>(
                    entity, !is_component_disabled(entity_doc, "PostprocessVolumeComponent"));
                entity_doc._postprocess_volume_component.ApplyTo(component);
            }
            if (entity_doc._has_lightprobe_component)
            {
                auto &component = reg.AddComponent<ECS::CLightProbe>(entity);
                reg.SetComponentEnabled<ECS::CLightProbe>(entity, !is_component_disabled(entity_doc, "CLightProbe"));
                component._size = entity_doc._lightprobe_component._size;
                component._is_update_every_tick = entity_doc._lightprobe_component._is_update_every_tick;
                component._is_dirty = true;
            }
            if (entity_doc._has_light_probe_group_component)
            {
                auto &component = reg.AddComponent<ECS::CLightProbeGroup>(entity);
                reg.SetComponentEnabled<ECS::CLightProbeGroup>(
                    entity, !is_component_disabled(entity_doc, "CLightProbeGroup"));
                const auto &document = entity_doc._light_probe_group_component;
                component._probe_count = document._probe_count;
                component._size = document._size;
                component._baked_data = document._baked_data_guid.empty() ? Guid::EmptyGuid() : Guid(document._baked_data_guid);
                component._draw_probes = document._draw_probes;
            }
            if (entity_doc._has_ddgi_volume_component)
            {
                auto &component = reg.AddComponent<ECS::DDGIVolumeComponent>(entity);
                reg.SetComponentEnabled<ECS::DDGIVolumeComponent>(
                    entity, !is_component_disabled(entity_doc, "DDGIVolumeComponent"));
                const auto &document = entity_doc._ddgi_volume_component;
                component._probe_count = document._probe_count;
                component._probe_spacing = document._probe_spacing;
                component._draw_probes = document._draw_probes;
                component._max_ray_distance = document._max_ray_distance;
                component._draw_probe_rays = document._draw_probe_rays;
                component._use_probe_relocation = document._use_probe_relocation;
                component._relocation_backface_threshold = document._relocation_backface_threshold;
                component._random_ray_backface_threshold = document._random_ray_backface_threshold;
                component._relocation_min_frontface_distance_ratio = document._relocation_min_frontface_distance_ratio;
                component._draw_relocation_debug = document._draw_relocation_debug;
                component._freeze_ray_rotation = document._freeze_ray_rotation;
                component._debug_probe_radius = document._debug_probe_radius;
                component._debug_ray_length = document._debug_ray_length;
                component._debug_mode = document._debug_mode;
            }
            if (entity_doc._has_surfel_gi_component)
            {
                auto &component = reg.AddComponent<ECS::SurfelGIComponent>(entity);
                reg.SetComponentEnabled<ECS::SurfelGIComponent>(
                    entity, !is_component_disabled(entity_doc, "SurfelGIComponent"));
                const auto &document = entity_doc._surfel_gi_component;
                component._enabled = document._enabled;
                component._debug_draw_surfels = document._debug_draw_surfels;
                component._debug_show_irradiance = document._debug_show_irradiance;
                component._debug_opaque_disks = document._debug_opaque_disks;
                component._debug_irradiance_exposure = document._debug_irradiance_exposure;
                component._lighting_enabled = document._lighting_enabled;
                component._two_bounce = document._two_bounce;
                component._rays_per_surfel = document._rays_per_surfel;
                component._max_lighting_updates_per_frame = document._max_lighting_updates_per_frame;
                component._lighting_hysteresis = document._lighting_hysteresis;
                component._lighting_max_ray_distance = document._lighting_max_ray_distance;
                component._debug_coverage = document._debug_coverage;
                component._base_cell_size = document._base_cell_size;
                component._cascade_count = document._cascade_count;
                component._grid_resolution = document._grid_resolution;
                component._target_pixel_radius = document._target_pixel_radius;
                component._spawn_coverage_threshold = document._spawn_coverage_threshold;
                component._spawn_spacing_scale = document._spawn_spacing_scale;
                component._max_spawn_per_frame = document._max_spawn_per_frame;
                component._spawn_normal_threshold = document._spawn_normal_threshold;
                component._blue_noise_strength = document._blue_noise_strength;
                component._max_surfel_count = document._max_surfel_count;
                component._debug_cascade = document._debug_cascade;
            }
            if (entity_doc._has_environment_component)
            {
                auto &component = reg.AddComponent<ECS::EnvironmentComponent>(entity);
                reg.SetComponentEnabled<ECS::EnvironmentComponent>(entity,
                                                                    !is_component_disabled(entity_doc, "EnvironmentComponent"));
                const auto &document = entity_doc._environment_component;
                component._source = document._source;
                component._default_weather_preset = document._default_weather_preset_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._default_weather_preset_guid);
                component._texture = document._texture_guid.empty() ? Guid::EmptyGuid() : Guid(document._texture_guid);
                component._background_texture = document._background_texture_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._background_texture_guid);
                component._procedural_sky._sky_color = document._sky_color;
                component._procedural_sky._ground_color = document._ground_color;
                component._clouds = document._clouds;
                component._aerosol_weather_texture = document._aerosol_weather_texture_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._aerosol_weather_texture_guid);
                component._cloud_coverage_mode = document._cloud_coverage_mode == 2u ? 2u : 1u;
                component._cloud_coverage_texture = document._cloud_coverage_texture_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._cloud_coverage_texture_guid);
                component._cloud_coverage_origin = document._cloud_coverage_origin;
                component._cloud_coverage_size = document._cloud_coverage_size;
                component._cloud_coverage_paint = document._cloud_coverage_paint;
                component._cloud_structure_curves = document._cloud_structure_curves;
                component._cloud_structure_atlas = document._cloud_structure_atlas_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._cloud_structure_atlas_guid);
                component._intensity = document._intensity;
                component._rotation = document._rotation;
                component._render_sky = document._render_sky;
                component._enable_ibl = document._enable_ibl;
            }
            if (entity_doc._has_wind_global_component)
            {
                auto &component = reg.AddComponent<ECS::WindGlobalComponent>(entity);
                component = entity_doc._wind_global_component;
                reg.SetComponentEnabled<ECS::WindGlobalComponent>(entity,
                                                                  !is_component_disabled(entity_doc, "WindGlobalComponent"));
            }
            if (entity_doc._has_water_surface_component)
            {
                auto &component = reg.AddComponent<ECS::WaterSurfaceComponent>(entity);
                component = entity_doc._water_surface_component;
                reg.SetComponentEnabled<ECS::WaterSurfaceComponent>(entity,
                                                                    !is_component_disabled(entity_doc, "WaterSurfaceComponent"));
            }
            if (entity_doc._has_character_controller_3d_component)
            {
                auto &component = reg.AddComponent<ECS::CCharacterController3D>(entity);
                if (!entity_doc._character_controller_3d_component.ApplyTo(component))
                    return SetEntityLoadError(out_error, "Invalid Character component document");
                reg.SetComponentEnabled<ECS::CCharacterController3D>(entity,
                    !is_component_disabled(entity_doc, "CCharacterController3D"));
            }
            if (entity_doc._has_rigidbody_component)
            {
                auto &component = reg.AddComponent<ECS::CRigidBody>(entity);
                reg.SetComponentEnabled<ECS::CRigidBody>(entity, !is_component_disabled(entity_doc, "CRigidBody"));
                entity_doc._rigidbody_component.ApplyTo(component);
            }
            if (entity_doc._has_collider_component)
            {
                auto &component = reg.AddComponent<ECS::CCollider>(entity);
                reg.SetComponentEnabled<ECS::CCollider>(entity, !is_component_disabled(entity_doc, "CCollider"));
                entity_doc._collider_component.ApplyTo(component);
            }
            if (entity_doc._has_rigidbody_2d_component)
            {
                auto &component = reg.AddComponent<ECS::RigidBody2DComponent>(entity);
                reg.SetComponentEnabled<ECS::RigidBody2DComponent>(entity,
                                                                    !is_component_disabled(entity_doc, "RigidBody2DComponent"));
                component._type = entity_doc._rigidbody_2d_component._type;
                component._gravity_scale = entity_doc._rigidbody_2d_component._gravity_scale;
                component._linear_damping = entity_doc._rigidbody_2d_component._linear_damping;
                component._angular_damping = entity_doc._rigidbody_2d_component._angular_damping;
                component._fixed_rotation = entity_doc._rigidbody_2d_component._fixed_rotation;
                component._continuous = entity_doc._rigidbody_2d_component._continuous;
                component._allow_sleep = entity_doc._rigidbody_2d_component._allow_sleep;
            }
            if (entity_doc._has_collider_2d_component)
            {
                auto &component = reg.AddComponent<ECS::Collider2DComponent>(entity);
                reg.SetComponentEnabled<ECS::Collider2DComponent>(entity,
                                                                   !is_component_disabled(entity_doc, "Collider2DComponent"));
                component._preset = entity_doc._collider_2d_component._preset;
                component._collision_profile = entity_doc._collider_2d_component._collision_profile;
                component._shapes = entity_doc._collider_2d_component._shapes;
            }
            if (entity_doc._has_skeleton_mesh_component)
            {
                auto &component = reg.AddComponent<ECS::CSkeletonMesh>(entity);
                const auto &mesh_document = entity_doc._skeleton_mesh_component;
                mesh_document.ApplyTo(component, nullptr);
                component._p_mesh = assets.Resolve<SkeletonMesh>(component._mesh_guid);
                component._transformed_aabbs.resize(component._p_mesh ? component._p_mesh->SubmeshCount() + 1u : 0u);
                for (size_t slot = 0u; slot < component._material_guids.size(); ++slot)
                {
                    auto material = assets.Resolve<Material>(component._material_guids[slot]);
                    if (!material)
                        material = EmbeddedMaterial(assets, component._mesh_guid, slot);
                    if (!material && !component._material_guids[slot].IsEmpty() && !assets.AllowsUnresolved(component._material_guids[slot]))
                        return SetEntityLoadError(out_error, std::format(
                            "Required material and embedded fallback unavailable at Entities[{}].SkeletonMesh.Materials[{}]: {}",
                            doc_index, slot, component._material_guids[slot].ToString()));
                    if (!material)
                        LOG_WARNING("Load material slot {} failed for mesh {}", slot, component._p_mesh ? component._p_mesh->Name() : String("null"));
                    component._p_mats[slot] = std::move(material);
                }
                reg.SetComponentEnabled<ECS::CSkeletonMesh>(entity, !is_component_disabled(entity_doc, "CSkeletonMesh"));
            }
            if (entity_doc._has_animator_component)
            {
                auto &component = reg.AddComponent<ECS::AnimatorComponent>(entity);
                reg.SetComponentEnabled<ECS::AnimatorComponent>(entity, !is_component_disabled(entity_doc, "AnimatorComponent"));
                if (!entity_doc._animator_component._controller_guid.empty())
                    component._controller = Guid(entity_doc._animator_component._controller_guid);
                if (!entity_doc._animator_component._clip_guid.empty())
                    component._clip = Guid(entity_doc._animator_component._clip_guid);
                component._speed = entity_doc._animator_component._speed;
                component._play_on_awake = entity_doc._animator_component._play_on_awake;
                component._root_motion_mode = DeserializeRootMotionMode(entity_doc._animator_component._root_motion_mode);
            }
            if (entity_doc._has_vxgi_component)
            {
                auto &component = reg.AddComponent<ECS::CVXGI>(entity);
                reg.SetComponentEnabled<ECS::CVXGI>(entity, !is_component_disabled(entity_doc, "CVXGI"));
                component._grid_num = entity_doc._vxgi_component._grid_num;
                component._distance = entity_doc._vxgi_component._distance;
            }
            if (entity_doc._has_vfx_component)
            {
                auto &component = reg.AddComponent<ECS::VfxComponent>(entity);
                const SceneVfxComponentDocument &document = entity_doc._vfx_component;
                component._asset_guid = document._asset_guid.empty() ? Guid::EmptyGuid() : Guid(document._asset_guid);
                component._seed_override = document._seed_override;
                component._has_seed_override = document._has_seed_override;
                component._play_on_awake = document._play_on_awake;
                component._playback_speed = document._playback_speed;
                component._auto_destroy = document._auto_destroy;
                component._visible = document._visible;
                reg.SetComponentEnabled<ECS::VfxComponent>(entity, !is_component_disabled(entity_doc, "VfxComponent"));
            }
            if (entity_doc._has_terrain_component)
            {
                auto &component = reg.AddComponent<ECS::TerrainComponent>(entity);
                const auto &document = entity_doc._terrain_component;
                const Guid guid(document._asset_guid);
                component._terrain = assets.Reference<TerrainAsset>(guid);
                if (!guid.IsEmpty() && !component._terrain.Resolve())
                    return SetEntityLoadError(out_error, std::format("Terrain asset unavailable at Entities[{}].Terrain", doc_index));
                component._lod_error = document._lod_error;
                component._cast_shadow = document._cast_shadow;
                component._enable_collision = document._enable_collision;
                component._visible = document._visible;
                reg.SetComponentEnabled<ECS::TerrainComponent>(entity, !is_component_disabled(entity_doc, "TerrainComponent"));
            }
            if (entity_doc._has_foliage_component)
            {
                auto &component = reg.AddComponent<ECS::FoliageComponent>(entity);
                const auto &document = entity_doc._foliage_component;
                component._layers.reserve(document._layers.size());
                for (const auto &layer_doc : document._layers)
                {
                    ECS::FoliageLayerDesc layer{};
                    if (!layer_doc._mesh_guid.empty())
                    {
                        const Guid mesh_guid(layer_doc._mesh_guid);
                        layer._mesh = assets.Reference<Mesh>(mesh_guid);
                    }
                    if (!layer_doc._material_guid.empty())
                    {
                        const Guid mat_guid(layer_doc._material_guid);
                        layer._material = assets.Reference<Material>(mat_guid);
                    }
                    layer._submesh_index = layer_doc._submesh_index;
                    for (const auto &lod_doc : layer_doc._lods)
                    {
                        ECS::FoliageLodDesc lod{};
                        if (!lod_doc._mesh_guid.empty())
                            lod._mesh = assets.Reference<Mesh>(Guid(lod_doc._mesh_guid));
                        if (!lod_doc._material_guid.empty())
                            lod._material = assets.Reference<Material>(Guid(lod_doc._material_guid));
                        lod._submesh_index = lod_doc._submesh_index;
                        lod._screen_relative_transition = lod_doc._screen_relative_transition;
                        lod._max_distance = lod_doc._max_distance;
                        lod._cast_shadow = lod_doc._cast_shadow;
                        layer._lods.push_back(std::move(lod));
                    }
                    layer._cull_distance = layer_doc._cull_distance;
                    layer._fade_range = layer_doc._fade_range;
                    layer._shadow_cull_distance = layer_doc._shadow_cull_distance;
                    layer._cast_shadow = layer_doc._cast_shadow;
                    // Legacy documents omit `_lods`; materialize their single mesh/material as LOD0 at load.
                    ECS::NormalizeFoliageLayerLods(layer);
                    component._layers.push_back(std::move(layer));
                }
                component._chunk_size = std::isfinite(document._chunk_size) && document._chunk_size > 0.0f ? document._chunk_size : 32.0f;
                component._chunks.reserve(document._chunks.size());
                for (const auto &chunk_doc : document._chunks)
                {
                    ECS::FoliageChunkDesc chunk{};
                    chunk._bounds_min = chunk_doc._bounds_min;
                    chunk._bounds_max = chunk_doc._bounds_max;
                    chunk._layer_index = chunk_doc._layer_index;
                    chunk._instance_offset = chunk_doc._instance_offset;
                    chunk._instance_count = chunk_doc._instance_count;
                    chunk._cell_x = chunk_doc._cell_x;
                    chunk._cell_z = chunk_doc._cell_z;
                    component._chunks.push_back(chunk);
                }
                component._instances.reserve(document._instances.size());
                for (const auto &inst_doc : document._instances)
                {
                    Render::FoliageInstanceData inst{};
                    inst._position = {inst_doc._position.x, inst_doc._position.y, inst_doc._position.z};
                    inst._packed_rot_seed = inst_doc._packed_rot_seed;
                    inst._scale = {inst_doc._scale.x, inst_doc._scale.y, inst_doc._scale.z};
                    inst._packed_tint = inst_doc._packed_tint;
                    component._instances.push_back(inst);
                }
                // Legacy documents omitted chunk grid coordinates; derive them from the first instance so incremental
                // authoring on reopened old scenes still addresses the correct cells.
                for (auto &chunk : component._chunks)
                {
                    if (chunk._instance_count == 0u ||
                        static_cast<u64>(chunk._instance_offset) + chunk._instance_count > component._instances.size())
                        continue;
                    const auto &first = component._instances[chunk._instance_offset];
                    chunk._cell_x = FoliageChunkCoord(first._position.x, component._chunk_size);
                    chunk._cell_z = FoliageChunkCoord(first._position.z, component._chunk_size);
                }
                component._baked_recipes.reserve(document._baked_recipes.size());
                for (const auto &recipe_doc : document._baked_recipes)
                {
                    FoliageBakedRecipeDesc recipe{};
                    recipe._recipe_id = recipe_doc._recipe_id;
                    recipe._config_hash = recipe_doc._config_hash;
                    recipe._placement_hash = recipe_doc._placement_hash;
                    recipe._layer_offset = recipe_doc._layer_offset;
                    recipe._layer_count = recipe_doc._layer_count;
                    recipe._instance_count = recipe_doc._instance_count;
                    component._baked_recipes.push_back(std::move(recipe));
                }
                component._visible = document._visible;
                component._cast_shadow = document._cast_shadow;
                component._density_scale = document._density_scale;
                component._wind_strength = document._wind_strength;
                component.MarkDirty();
                reg.SetComponentEnabled<ECS::FoliageComponent>(entity, !is_component_disabled(entity_doc, "FoliageComponent"));
            }
            if (entity_doc._has_sprite_renderer_component)
            {
                auto &component = reg.AddComponent<ECS::SpriteRendererComponent>(entity);
                component._sprite_guid = entity_doc._sprite_renderer_component._sprite_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._sprite_guid);
                component._material_guid = entity_doc._sprite_renderer_component._material_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._material_guid);
                reg.SetComponentEnabled<ECS::SpriteRendererComponent>(entity,
                                                                      !is_component_disabled(entity_doc, "SpriteRendererComponent"));
                if (!entity_doc._sprite_renderer_component._sprite_guid.empty())
                {
                    const Guid sprite_guid(entity_doc._sprite_renderer_component._sprite_guid);
                    component._sprite_asset = assets.Reference<Render::Sprite>(sprite_guid);
                }
                if (!entity_doc._sprite_renderer_component._material_guid.empty())
                {
                    const Guid mat_guid(entity_doc._sprite_renderer_component._material_guid);
                    component._material_asset = assets.Reference<Material>(mat_guid);
                }
                const auto &c = entity_doc._sprite_renderer_component._color;
                component._color = Color(c.x, c.y, c.z, c.w);
                component._sorting_layer = static_cast<i16>(entity_doc._sprite_renderer_component._sorting_layer);
                component._order_in_layer = entity_doc._sprite_renderer_component._order_in_layer;
                component._blend_mode = static_cast<ESpriteBlendMode>(entity_doc._sprite_renderer_component._blend_mode);
                component._flip_x = entity_doc._sprite_renderer_component._flip_x;
                component._flip_y = entity_doc._sprite_renderer_component._flip_y;
                component._visible = entity_doc._sprite_renderer_component._visible;
            }
            reg.SetComponentEnabled<ECS::TagComponent>(entity, !is_component_disabled(entity_doc, "TagComponent"));
            reg.SetComponentEnabled<ECS::TransformComponent>(entity, !is_component_disabled(entity_doc, "TransformComponent"));
            reg.SetComponentEnabled<ECS::CHierarchy>(entity, !is_component_disabled(entity_doc, "CHierarchy"));
            reg.SetComponentEnabled<ECS::PersistentIdComponent>(entity, !is_component_disabled(entity_doc, "PersistentIdComponent"));
            return true;
        }
    }


    bool EntitySerializer::ValidateDocuments(std::span<const SceneEntityDocument> documents, u32 scene_format_version,
                                             bool allow_legacy_repair, String *error)
    {
        if (error != nullptr)
            error->clear();
        if (scene_format_version == 0u || scene_format_version > SceneAssetDocument::kCurrentSceneFormatVersion)
            return SetEntityLoadError(error, "Unsupported scene document format");
        std::unordered_set<Guid, GuidHasher> guids;
        guids.reserve(documents.size());
        for (const auto &document : documents)
        {
            // Character hierarchy/enable constraints are checked against normalized destination ancestors before mutation.
            if (!ValidateScenePhysics3DDocument(document, true, false))
                return SetEntityLoadError(error, "Invalid physics component document");
            if (!allow_legacy_repair && (document._entity_guid.IsEmpty() || !guids.emplace(document._entity_guid).second))
                return SetEntityLoadError(error, "Empty or duplicate entity GUID");
            if (document._has_transform_component)
            {
                const auto &transform = document._transform_component;
                const auto finite3 = [](const auto &value)
                {
                    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
                };
                if (!finite3(transform._position) || !finite3(transform._scale) || !finite3(transform._rotation) || !std::isfinite(transform._rotation.w))
                    return SetEntityLoadError(error, "Nonfinite entity transform");
            }
            if (document._has_sprite_renderer_component)
            {
                const auto &sprite = document._sprite_renderer_component;
                if (sprite._sorting_layer < std::numeric_limits<i16>::min() || sprite._sorting_layer > std::numeric_limits<i16>::max() ||
                    sprite._blend_mode < static_cast<i32>(ESpriteBlendMode::kAlpha) || sprite._blend_mode > static_cast<i32>(ESpriteBlendMode::kOpaque))
                    return SetEntityLoadError(error, "Invalid sprite component enum or sorting layer");
            }
            if (document._has_terrain_component)
            {
                const auto &terrain = document._terrain_component;
                if (!std::isfinite(terrain._lod_error) || terrain._lod_error <= 0.0f ||
                    (!terrain._asset_guid.empty() && Guid(terrain._asset_guid).IsEmpty()))
                    return SetEntityLoadError(error, "Invalid Terrain component asset identity or LOD error");
            }
            if (document._has_foliage_component)
            {
                const auto &foliage = document._foliage_component;
                const auto finite3 = [](const Vector3f &v)
                {
                    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
                };
                if (!std::isfinite(foliage._density_scale) || foliage._density_scale < 0.0f ||
                    !std::isfinite(foliage._wind_strength) ||
                    !std::isfinite(foliage._chunk_size) || foliage._chunk_size <= 0.0f)
                    return SetEntityLoadError(error, "Invalid Foliage component scalar parameters");
                for (const auto &layer : foliage._layers)
                {
                    if ((!layer._mesh_guid.empty() && Guid(layer._mesh_guid).IsEmpty()) ||
                        (!layer._material_guid.empty() && Guid(layer._material_guid).IsEmpty()) ||
                        layer._lods.size() > ECS::kMaxFoliageLodsPerLayer ||
                        !std::isfinite(layer._cull_distance) || layer._cull_distance <= 0.0f ||
                        !std::isfinite(layer._fade_range) || layer._fade_range < 0.0f ||
                        !std::isfinite(layer._shadow_cull_distance) || layer._shadow_cull_distance < 0.0f)
                        return SetEntityLoadError(error, "Invalid Foliage layer metadata");
                    for (const auto &lod : layer._lods)
                    {
                        if ((!lod._mesh_guid.empty() && Guid(lod._mesh_guid).IsEmpty()) ||
                            (!lod._material_guid.empty() && Guid(lod._material_guid).IsEmpty()) ||
                            !std::isfinite(lod._screen_relative_transition) || lod._screen_relative_transition < 0.0f ||
                            !std::isfinite(lod._max_distance) || lod._max_distance < 0.0f)
                            return SetEntityLoadError(error, "Invalid Foliage LOD metadata");
                    }
                }
                for (const auto &chunk : foliage._chunks)
                {
                    if (chunk._layer_index >= foliage._layers.size() || !finite3(chunk._bounds_min) || !finite3(chunk._bounds_max) ||
                        static_cast<u64>(chunk._instance_offset) + chunk._instance_count > foliage._instances.size())
                        return SetEntityLoadError(error, "Invalid Foliage chunk range or bounds");
                }
                for (const auto &inst : foliage._instances)
                {
                    if (!finite3(inst._position) || !finite3(inst._scale))
                        return SetEntityLoadError(error, "Invalid Foliage instance transform");
                }
                for (const auto &recipe : foliage._baked_recipes)
                {
                    if (recipe._recipe_id.empty() || recipe._recipe_id.size() > 96u ||
                        static_cast<u64>(recipe._layer_offset) + recipe._layer_count > foliage._layers.size())
                        return SetEntityLoadError(error, "Invalid Foliage baked recipe metadata");
                }
                if (!foliage._payload_uri.empty() && foliage._payload_uri.find("..") != String::npos)
                    return SetEntityLoadError(error, "Invalid Foliage payload sidecar reference");
            }
            if (document._has_wind_global_component)
            {
                const auto &wind = document._wind_global_component;
                const auto finite3 = [](const Vector3f &value)
                {
                    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
                };
                if (!finite3(wind._direction) || !std::isfinite(wind._speed) || !std::isfinite(wind._gust_strength) ||
                    !std::isfinite(wind._gust_frequency) || !std::isfinite(wind._gust_spatial_frequency) ||
                    !std::isfinite(wind._turbulence) || !std::isfinite(wind._cloud_speed_scale))
                    return SetEntityLoadError(error, "Invalid Wind component parameters");
            }
            if (document._has_script_component)
            {
                for (const auto &property : document._script_component._properties)
                {
                    if (property._type < ECS::EScriptPropertyType::kBool || property._type > ECS::EScriptPropertyType::kAsset)
                        return SetEntityLoadError(error, "Invalid script property type");
                }
            }
        }
        HashMap<Guid, size_t, GuidHasher> rows;
        HashMap<u64, size_t> legacy_rows;
        for (size_t index = 0u; index < documents.size(); ++index)
        {
            if (!documents[index]._entity_guid.IsEmpty())
                rows.emplace(documents[index]._entity_guid, index);
            if (scene_format_version < SceneAssetDocument::kEntityGuidSceneFormatVersion &&
                !legacy_rows.emplace(documents[index]._entity_id, index).second)
                return SetEntityLoadError(error, "Duplicate legacy entity ID");
        }
        Vector<u8> visited(documents.size(), 0u);
        for (size_t start = 0u; start < documents.size(); ++start)
        {
            size_t index = start;
            while (visited[index] == 0u)
            {
                visited[index] = 1u;
                const auto &document = documents[index];
                if (!document._has_hierarchy_component)
                    break;
                size_t parent = documents.size();
                if (scene_format_version >= SceneAssetDocument::kEntityGuidSceneFormatVersion)
                {
                    if (const auto found = rows.find(document._hierarchy_component._parent_guid); found != rows.end())
                        parent = found->second;
                }
                else if (const auto found = legacy_rows.find(document._hierarchy_component._parent); found != legacy_rows.end())
                    parent = found->second;
                if (parent == documents.size())
                    break;
                index = parent;
                if (visited[index] == 1u)
                    return SetEntityLoadError(error, "Entity hierarchy contains a cycle");
            }
            // The graph has one outgoing parent edge per row; finalize this walk before starting another.
            index = start;
            while (visited[index] == 1u)
            {
                visited[index] = 2u;
                const auto &document = documents[index];
                if (!document._has_hierarchy_component)
                    break;
                size_t parent = documents.size();
                if (scene_format_version >= SceneAssetDocument::kEntityGuidSceneFormatVersion)
                {
                    if (const auto found = rows.find(document._hierarchy_component._parent_guid); found != rows.end())
                        parent = found->second;
                }
                else if (const auto found = legacy_rows.find(document._hierarchy_component._parent); found != legacy_rows.end())
                    parent = found->second;
                if (parent == documents.size())
                    break;
                index = parent;
            }
        }
        return true;
    }

    bool EntitySerializer::InstantiateEntities(Scene &scene, std::span<const SceneEntityDocument> documents, const EntityLoadContext &context,
                                               Vector<ECS::Entity> &out_entities, String *error)
    {
        if (!ValidateDocuments(documents, context._scene_format_version, context._allow_legacy_repair, error))
            return false;
        const ResolvedAssetSet empty_assets;
        const ResolvedAssetSet &assets = context._assets != nullptr ? *context._assets : empty_assets;
        for (const auto &binding : assets._bindings)
        {
            if (!binding._pin.IsActive() || !binding._handle.IsValid())
                return SetEntityLoadError(error, "Prepared asset identity was invalidated before entity creation");
        }
        Vector<SceneEntityDocument> normalized(documents.begin(), documents.end());
        HashMap<Guid, Guid, GuidHasher> guid_remap;
        HashMap<Guid, size_t, GuidHasher> rows;
        HashMap<u64, size_t> legacy_rows;
        rows.reserve(normalized.size());
        guid_remap.reserve(normalized.size());
        legacy_rows.reserve(normalized.size());
        for (size_t index = 0u; index < normalized.size(); ++index)
        {
            auto &document = normalized[index];
            const Guid authored_guid = document._entity_guid;
            const bool duplicate = rows.contains(authored_guid);
            if (context._preserve_guid && !authored_guid.IsEmpty() && scene.HasEntityGuid(authored_guid))
                return SetEntityLoadError(error, "Entity GUID already exists in the destination scene");
            if (!context._preserve_guid || authored_guid.IsEmpty() || duplicate)
            {
                if (context._preserve_guid && !context._allow_legacy_repair)
                    return SetEntityLoadError(error, "Empty or duplicate entity GUID");
                do
                {
                    document._entity_guid = Guid::Generate();
                } while (rows.contains(document._entity_guid) || scene.HasEntityGuid(document._entity_guid));
            }
            if (!authored_guid.IsEmpty())
                guid_remap.emplace(authored_guid, document._entity_guid);
            rows.emplace(document._entity_guid, index);
            if (context._scene_format_version < SceneAssetDocument::kEntityGuidSceneFormatVersion &&
                !legacy_rows.emplace(document._entity_id, index).second)
                return SetEntityLoadError(error, "Duplicate legacy entity ID");
        }
        // Normalize legacy IDs and Prefab-local references before mutating ECS.
        u32 legacy_root_index = 0u;
        for (auto &document : normalized)
        {
            if (!document._has_hierarchy_component)
                continue;
            auto &hierarchy = document._hierarchy_component;
            if (context._scene_format_version < SceneAssetDocument::kEntityGuidSceneFormatVersion)
            {
                const auto parent = legacy_rows.find(hierarchy._parent);
                hierarchy._parent_guid = parent != legacy_rows.end() ? normalized[parent->second]._entity_guid : Guid::EmptyGuid();
            }
            else if (const auto parent = guid_remap.find(hierarchy._parent_guid); parent != guid_remap.end())
                hierarchy._parent_guid = parent->second;
            if (context._scene_format_version < SceneAssetDocument::kSceneRootFormatVersion && hierarchy._parent_guid.IsEmpty())
                hierarchy._sibling_index = legacy_root_index++;
        }
        if (context._scene_format_version < SceneAssetDocument::kEntityGuidSceneFormatVersion)
        {
            for (const auto &parent : normalized)
            {
                if (!parent._has_hierarchy_component)
                    continue;
                u64 cursor = parent._hierarchy_component._first_child;
                for (u32 sibling = 0u; sibling < normalized.size() && cursor != ECS::kInvalidEntity; ++sibling)
                {
                    const auto child = legacy_rows.find(cursor);
                    if (child == legacy_rows.end())
                        break;
                    auto &child_document = normalized[child->second];
                    child_document._hierarchy_component._sibling_index = sibling;
                    cursor = child_document._hierarchy_component._next_sibling;
                }
            }
        }
        for (auto &document : normalized)
        {
            auto &parent = document._hierarchy_component._parent_guid;
            if (document._has_hierarchy_component && !parent.IsEmpty() && !rows.contains(parent) && !scene.HasEntityGuid(parent))
            {
                if (!context._allow_legacy_repair)
                    return SetEntityLoadError(error, "Entity subset is missing a required parent");
                LOG_WARNING("Scene load: parent guid {} not found; keeping entity at root", parent.ToString());
                parent = Guid::EmptyGuid();
            }
            if (!context._preserve_guid && document._has_script_component)
            {
                for (auto &property : document._script_component._properties)
                {
                    if (property._type == ECS::EScriptPropertyType::kEntity)
                    {
                        if (const auto found = guid_remap.find(property._guid_value); found != guid_remap.end())
                            property._guid_value = found->second;
                    }
                }
            }
        }
        // Iterative parent walk avoids consuming the native call stack on a deeply nested authored hierarchy.
        Vector<u8> visit(normalized.size(), 0u);
        Vector<size_t> depths(normalized.size(), 0u);
        Vector<size_t> order;
        Vector<size_t> chain;
        order.reserve(normalized.size());
        chain.reserve(normalized.size());
        for (size_t start = 0u; start < normalized.size(); ++start)
        {
            if (visit[start] == 2u)
                continue;
            chain.clear();
            size_t index = start;
            while (visit[index] != 2u)
            {
                if (visit[index] == 1u)
                    return SetEntityLoadError(error, "Entity hierarchy contains a cycle");
                visit[index] = 1u;
                chain.emplace_back(index);
                const auto &document = normalized[index];
                const auto parent = rows.find(document._hierarchy_component._parent_guid);
                if (!document._has_hierarchy_component || parent == rows.end())
                    break;
                index = parent->second;
            }
            while (!chain.empty())
            {
                const size_t row = chain.back();
                chain.pop_back();
                const auto &document = normalized[row];
                const auto parent = rows.find(document._hierarchy_component._parent_guid);
                if (document._has_hierarchy_component && parent != rows.end())
                    depths[row] = depths[parent->second] + 1u;
                visit[row] = 2u;
                order.emplace_back(row);
            }
        }
        const auto *scene_root_transform = scene.GetRegister().GetComponent<ECS::TransformComponent>(scene.SceneRoot());
        bool identity_scene_root = false;
        if (scene_root_transform)
        {
            const auto &rotation = scene_root_transform->GetLocalRotation();
            const double norm = double(rotation.x) * rotation.x + double(rotation.y) * rotation.y +
                                double(rotation.z) * rotation.z + double(rotation.w) * rotation.w;
            identity_scene_root = SqrMagnitude(scene_root_transform->GetLocalPosition()) < 1.0e-12f &&
                std::isfinite(norm) && std::abs(norm - 1.0) <= 1.0e-5 &&
                std::abs(rotation.w) / std::sqrt(norm) > 1.0 - 1.0e-12 && scene_root_transform->GetLocalScale() == Vector3f(1);
        }
        for (const auto &document : normalized)
        {
            bool enabled = !document._has_hierarchy_component || document._hierarchy_component._enabled;
            Guid parent = document._has_hierarchy_component ? document._hierarchy_component._parent_guid : Guid::EmptyGuid();
            const bool supported_parent = parent.IsEmpty() && identity_scene_root;
            for (size_t guard = 0u; enabled && guard <= normalized.size(); ++guard)
            {
                if (parent.IsEmpty())
                {
                    enabled = scene.IsEntityEnabled(scene.SceneRoot());
                    break;
                }
                const auto found = rows.find(parent);
                if (found == rows.end())
                {
                    enabled = scene.IsEntityEnabled(scene.FindEntity(parent));
                    break;
                }
                const auto &ancestor = normalized[found->second];
                enabled = !ancestor._has_hierarchy_component || ancestor._hierarchy_component._enabled;
                parent = ancestor._has_hierarchy_component ? ancestor._hierarchy_component._parent_guid : Guid::EmptyGuid();
            }
            if (!ValidateScenePhysics3DDocument(document, supported_parent, enabled))
                return SetEntityLoadError(error, "Invalid Character hierarchy or component ownership");
        }
        const auto correct_type = [&]<typename T>(const Guid &guid)
        {
            const auto object = assets.Resolve<Object>(guid);
            return !object || std::dynamic_pointer_cast<T>(object) != nullptr;
        };
        std::unordered_set<Guid, GuidHasher> material_fallbacks;
        for (const auto &document : normalized)
        {
            const auto mesh_slots_valid = [&](const auto &mesh_document)
            {
                for (size_t slot = 0u; slot < mesh_document._material_guids.size(); ++slot)
                {
                    const Guid guid(mesh_document._material_guids[slot]);
                    if (!correct_type.template operator()<Material>(guid))
                        return false;
                    const auto embedded = EmbeddedMaterial(assets, Guid(mesh_document._mesh_guid), slot);
                    if (!guid.IsEmpty() && !assets.Resolve<Material>(guid) && !embedded && !assets.AllowsUnresolved(guid))
                        return false;
                    if (embedded)
                        material_fallbacks.emplace(guid);
                }
                return true;
            };
            if ((document._has_static_mesh_component &&
                 (!correct_type.template operator()<Mesh>(Guid(document._static_mesh_component._mesh_guid)) ||
                  !mesh_slots_valid(document._static_mesh_component))) ||
                (document._has_skeleton_mesh_component &&
                 (!correct_type.template operator()<SkeletonMesh>(Guid(document._skeleton_mesh_component._mesh_guid)) ||
                  !mesh_slots_valid(document._skeleton_mesh_component))) ||
                (document._has_sprite_renderer_component &&
                 (!correct_type.template operator()<Render::Sprite>(Guid(document._sprite_renderer_component._sprite_guid)) ||
                  !correct_type.template operator()<Material>(Guid(document._sprite_renderer_component._material_guid)))))
                return SetEntityLoadError(error, "Prepared entity asset has the wrong runtime type or an unavailable material slot");
            if (document._has_sprite_renderer_component)
            {
                const Guid sprite(document._sprite_renderer_component._sprite_guid);
                const Guid material(document._sprite_renderer_component._material_guid);
                if ((!sprite.IsEmpty() && assets.Resolve<Render::Sprite>(sprite) && !assets.Reference<Render::Sprite>(sprite).IsAssigned()) ||
                    (!material.IsEmpty() && assets.Resolve<Material>(material) && !assets.Reference<Material>(material).IsAssigned()))
                    return SetEntityLoadError(error, "Sprite component requires a prepared registered asset binding");
            }
            if (document._has_terrain_component)
            {
                const Guid terrain(document._terrain_component._asset_guid);
                if (!terrain.IsEmpty() && (!correct_type.template operator()<TerrainAsset>(terrain) ||
                    !assets.Resolve<TerrainAsset>(terrain) || !assets.Reference<TerrainAsset>(terrain).Resolve()))
                    return SetEntityLoadError(error, "Terrain component requires a prepared registered TerrainAsset binding");
            }
            if (document._has_foliage_component)
            {
                for (const auto &layer : document._foliage_component._layers)
                {
                    const auto validate_binding = [&](const String &mesh_guid_str, const String &mat_guid_str)
                    {
                        const Guid mesh_guid(mesh_guid_str);
                        const Guid mat_guid(mat_guid_str);
                        if ((!mesh_guid.IsEmpty() && (!correct_type.template operator()<Mesh>(mesh_guid) ||
                             (assets.Resolve<Mesh>(mesh_guid) && !assets.Reference<Mesh>(mesh_guid).IsAssigned()))) ||
                            (!mat_guid.IsEmpty() && (!correct_type.template operator()<Material>(mat_guid) ||
                             (assets.Resolve<Material>(mat_guid) && !assets.Reference<Material>(mat_guid).IsAssigned()))))
                            return false;
                        return true;
                    };
                    if (!validate_binding(layer._mesh_guid, layer._material_guid))
                        return SetEntityLoadError(error, "Foliage component requires prepared Mesh and Material bindings");
                    for (const auto &lod : layer._lods)
                    {
                        if (!validate_binding(lod._mesh_guid, lod._material_guid))
                            return SetEntityLoadError(error, "Foliage component LOD requires prepared Mesh and Material bindings");
                    }
                }
            }
        }
        SceneAssetDocument dependency_document;
        dependency_document._entities = normalized;
        for (const auto &reference : ExtractSceneAssetReferences(dependency_document))
        {
            if (reference._guid.IsEmpty() || reference._kind != EAssetReferenceKind::kRuntimeRequired ||
                reference._allow_unresolved || assets.AllowsUnresolved(reference._guid))
                continue;
            if (assets.Resolve<Object>(reference._guid))
                continue;
            if (!material_fallbacks.contains(reference._guid))
                return SetEntityLoadError(error, "Required prepared resource unavailable at " + reference._origin_field);
        }
        Vector<ECS::Entity> created;
        created.reserve(normalized.size());
        const bool owns_mutation = !context._join_existing_mutation;
        if ((!owns_mutation && !scene.IsEntityMutationActive()) || (owns_mutation && !scene.BeginEntityMutation()))
            return SetEntityLoadError(error, "Scene entity mutation is already active");
        struct MutationGuard
        {
            Scene &_scene;
            Vector<ECS::Entity> &_created;
            bool _owns_mutation;
            bool _committed = false;
            ~MutationGuard()
            {
                if (!_committed)
                    _scene.RollbackCreatedEntities(_created);
                if (_owns_mutation)
                    _scene.EndEntityMutation(_committed);
            }
        } guard{scene, created, owns_mutation};
        try
        {
            auto &registry = scene.GetRegister();
            for (const auto &document : normalized)
            {
                const auto entity = scene.AddObject(document._tag_component._name, document._entity_guid, false);
                created.emplace_back(entity);
                auto *tag = registry.GetComponent<ECS::TagComponent>(entity);
                tag->_tag = document._tag_component._tag;
                tag->_source_scene_guid = document._tag_component._source_scene_guid;
                tag->_source_object_guid = document._tag_component._source_object_guid;
                tag->_prefab_entity = document._tag_component._prefab_entity;
                tag->_layer_mask = document._tag_component._layer_mask;
            }
            for (size_t index = 0u; index < normalized.size(); ++index)
            {
                if (!RestoreEntityComponents(scene, created[index], normalized[index], assets, static_cast<u32>(index), error))
                    return false;
            }
            // Parents precede children; stable sibling sorting preserves document ordering for equal indices.
            std::stable_sort(order.begin(), order.end(), [&](size_t left, size_t right)
            {
                const auto &a = normalized[left]._hierarchy_component;
                const auto &b = normalized[right]._hierarchy_component;
                if (depths[left] != depths[right])
                    return depths[left] < depths[right];
                if (a._parent_guid != b._parent_guid)
                    return a._parent_guid < b._parent_guid;
                return a._sibling_index < b._sibling_index;
            });
            for (const size_t index : order)
            {
                const auto &document = normalized[index];
                const auto &hierarchy = document._hierarchy_component;
                const auto parent = document._has_hierarchy_component && !hierarchy._parent_guid.IsEmpty()
                    ? scene.FindEntity(hierarchy._parent_guid) : scene.SceneRoot();
                if (!scene.Reparent(created[index], parent, false))
                    return SetEntityLoadError(error, "Failed to attach prepared entity hierarchy");
                if (document._has_hierarchy_component && !hierarchy._inv_matrix_attach.empty())
                    registry.GetComponent<ECS::CHierarchy>(created[index])->_inv_matrix_attach.FromString(hierarchy._inv_matrix_attach);
                if (document._has_hierarchy_component && !hierarchy._enabled)
                    scene.SetEntityEnabled(created[index], false);
            }
            if (context._asset_owner && !created.empty())
                scene.RetainAssets(context._asset_owner, created);
            out_entities = std::move(created);
            guard._committed = true;
            return true;
        }
        catch (const std::exception &exception)
        {
            return SetEntityLoadError(error, "Entity instantiation failed: " + String(exception.what()));
        }
    }

    ECS::Entity EntitySerializer::CloneEntity(Scene &scene, ECS::Entity source)
    {
        if (!scene.IsValidEntity(source) || scene.IsSceneRoot(source))
            return ECS::kInvalidEntity;

        const auto *source_tag = scene.GetRegister().GetComponent<ECS::TagComponent>(source);
        const String source_name = source_tag != nullptr ? source_tag->_name : String{};
        const String target_name = AcquireDuplicateName(scene, source_name);
        ECS::Entity target = scene.AddObject(target_name);
        CopyComponents(scene, source, target);
        auto *target_tag = scene.GetRegister().GetComponent<ECS::TagComponent>(target);
        target_tag->_name = target_name;
        target_tag->_prefab_entity = Guid::EmptyGuid();

        const auto *source_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(source);
        auto *target_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(target);
        if (source_hierarchy != nullptr && target_hierarchy != nullptr && !source_hierarchy->_enabled)
            scene.SetEntityEnabled(target, false);
        scene.GetRegister().SetComponentEnabled<ECS::CHierarchy>(target,
            scene.GetRegister().IsComponentEnabled<ECS::CHierarchy>(source));
        scene.GetRegister().SetComponentEnabled<ECS::PersistentIdComponent>(target,
            scene.GetRegister().IsComponentEnabled<ECS::PersistentIdComponent>(source));

        HashMap<ECS::Entity, ECS::Entity> entity_map;
        entity_map.emplace(source, target);
        RemapEntityReferences(scene, entity_map);

        if (source_hierarchy != nullptr && source_hierarchy->_parent != ECS::kInvalidEntity)
            scene.Reparent(target, source_hierarchy->_parent, false);
        return target;
    }

    ECS::Entity EntitySerializer::CloneSubtree(Scene &scene, ECS::Entity source_root)
    {
        if (!scene.IsValidEntity(source_root) || scene.IsSceneRoot(source_root))
            return ECS::kInvalidEntity;

        Vector<ECS::Entity> source_entities;
        CollectSubtree(scene, source_root, source_entities);
        HashMap<ECS::Entity, ECS::Entity> entity_map;
        entity_map.reserve(source_entities.size());

        for (ECS::Entity source : source_entities)
        {
            const auto *source_tag = scene.GetRegister().GetComponent<ECS::TagComponent>(source);
            const String source_name = source_tag != nullptr ? source_tag->_name : String{};
            const String target_name = source == source_root ? AcquireDuplicateName(scene, source_name) : source_name;
            ECS::Entity target = scene.AddObject(target_name);
            CopyComponents(scene, source, target);
            const auto *source_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(source);
            auto *target_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(target);
            if (source_hierarchy != nullptr && target_hierarchy != nullptr && !source_hierarchy->_enabled)
                scene.SetEntityEnabled(target, false);
            scene.GetRegister().SetComponentEnabled<ECS::CHierarchy>(target,
                scene.GetRegister().IsComponentEnabled<ECS::CHierarchy>(source));
            scene.GetRegister().SetComponentEnabled<ECS::PersistentIdComponent>(target,
                scene.GetRegister().IsComponentEnabled<ECS::PersistentIdComponent>(source));
            auto *target_tag = scene.GetRegister().GetComponent<ECS::TagComponent>(target);
            target_tag->_name = target_name;
            target_tag->_prefab_entity = Guid::EmptyGuid();
            entity_map.emplace(source, target);
        }

        RemapEntityReferences(scene, entity_map);

        for (ECS::Entity source : source_entities)
        {
            const auto *source_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(source);
            if (source_hierarchy == nullptr)
                continue;
            ECS::Entity target = entity_map.at(source);
            const auto parent_it = entity_map.find(source_hierarchy->_parent);
            if (parent_it != entity_map.end())
                scene.Reparent(target, parent_it->second, false);
            else if (source == source_root && source_hierarchy->_parent != ECS::kInvalidEntity)
                scene.Reparent(target, source_hierarchy->_parent, false);
        }
        return entity_map.at(source_root);
    }

    SceneEntityDocument EntitySerializer::BuildEntityDocument(const Scene &scene, ECS::Entity entity, u32 sibling_index)
    {
        SceneEntityDocument entity_doc;
        if (!scene.IsValidEntity(entity) || scene.IsSceneRoot(entity))
            return entity_doc;

        const auto &registry = scene.GetRegister();
        entity_doc._entity_guid = scene.GetEntityGuid(entity);
        const auto streaming = scene.StreamingSettings().find(entity_doc._entity_guid);
        if (streaming != scene.StreamingSettings().end())
            entity_doc._streaming_settings = streaming->second;
        if (const auto *tag = registry.GetComponent<ECS::TagComponent>(entity); tag != nullptr)
        {
            entity_doc._tag_component._name = tag->_name;
            entity_doc._tag_component._tag = tag->_tag;
            entity_doc._tag_component._layer_mask = tag->_layer_mask;
            entity_doc._tag_component._source_scene_guid = tag->_source_scene_guid;
            entity_doc._tag_component._source_object_guid = tag->_source_object_guid;
            entity_doc._tag_component._prefab_entity = tag->_prefab_entity;
        }

        auto asset_guid_string = [](Object *object)
        {
            if (object == nullptr)
                return String{};
            const auto *resources = AssetSystem::TryGet();
            const Guid guid = resources != nullptr ? resources->GetAssetGuid(object) : Guid::EmptyGuid();
            return guid.IsEmpty() ? String{} : guid.ToString();
        };
        auto fill_material_guids = [&asset_guid_string](const Vector<Ref<Material>> &materials,
                                                        const Vector<Guid> &stored_guids, Vector<String> &guids)
        {
            guids.clear();
            guids.reserve(std::max(materials.size(), stored_guids.size()));
            for (u32 index = 0u; index < std::max(materials.size(), stored_guids.size()); ++index)
            {
                if (index < stored_guids.size() && !stored_guids[index].IsEmpty())
                    guids.emplace_back(stored_guids[index].ToString());
                else
                    guids.emplace_back(index < materials.size() ? asset_guid_string(materials[index].get()) : String{});
            }
        };
        auto mark_disabled = [&]<typename T>(StringView component_name)
        {
            if (!registry.IsComponentEnabled<T>(entity))
                entity_doc._disabled_components.emplace_back(component_name);
        };

        mark_disabled.template operator()<ECS::TagComponent>("TagComponent");
        mark_disabled.template operator()<ECS::PersistentIdComponent>("PersistentIdComponent");
        if (const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity); transform != nullptr)
        {
            entity_doc._has_transform_component = true;
            entity_doc._transform_component._position = transform->_local_transform._position;
            entity_doc._transform_component._rotation = transform->_local_transform._rotation;
            entity_doc._transform_component._scale = transform->_local_transform._scale;
            mark_disabled.template operator()<ECS::TransformComponent>("TransformComponent");
        }
        if (const auto *script = registry.GetComponent<ECS::ScriptComponent>(entity); script != nullptr)
        {
            entity_doc._has_script_component = true;
            entity_doc._script_component._script_asset = script->_script_asset;
            entity_doc._script_component._properties = script->_properties;
            mark_disabled.template operator()<ECS::ScriptComponent>("ScriptComponent");
        }
        if (const auto *static_mesh = registry.GetComponent<ECS::StaticMeshComponent>(entity); static_mesh != nullptr)
        {
            entity_doc._has_static_mesh_component = true;
            entity_doc._static_mesh_component._mesh_guid = !static_mesh->_mesh_guid.IsEmpty()
                ? static_mesh->_mesh_guid.ToString() : asset_guid_string(static_mesh->_p_mesh.get());
            fill_material_guids(static_mesh->_p_mats, static_mesh->_material_guids,
                                entity_doc._static_mesh_component._material_guids);
            mark_disabled.template operator()<ECS::StaticMeshComponent>("StaticMeshComponent");
        }
        if (const auto *light = registry.GetComponent<ECS::LightComponent>(entity); light != nullptr)
        {
            entity_doc._has_light_component = true;
            entity_doc._light_component.CaptureFrom(*light);
            mark_disabled.template operator()<ECS::LightComponent>("LightComponent");
        }
        if (const auto *hierarchy = registry.GetComponent<ECS::CHierarchy>(entity); hierarchy != nullptr)
        {
            entity_doc._has_hierarchy_component = true;
            entity_doc._hierarchy_component._enabled = hierarchy->_enabled;
            entity_doc._hierarchy_component._parent_guid = scene.IsSceneRoot(hierarchy->_parent)
                ? Guid::EmptyGuid() : scene.GetEntityGuid(hierarchy->_parent);
            entity_doc._hierarchy_component._sibling_index = sibling_index;
            entity_doc._hierarchy_component._inv_matrix_attach = hierarchy->_inv_matrix_attach.ToString();
            mark_disabled.template operator()<ECS::CHierarchy>("CHierarchy");
        }
        if (const auto *camera = registry.GetComponent<ECS::CCamera>(entity); camera != nullptr)
        {
            entity_doc._has_camera_component = true;
            entity_doc._camera_component._type = CameraTypeToString(camera->_camera.Type());
            entity_doc._camera_component._aspect = camera->_camera.Aspect();
            entity_doc._camera_component._far_clip = camera->_camera.Far();
            entity_doc._camera_component._near_clip = camera->_camera.Near();
            entity_doc._camera_component._fov_h = camera->_camera.VerticalFov();
            entity_doc._camera_component._physical_camera_settings = camera->_camera.PhysicalSettings();
            entity_doc._camera_component._size = camera->_camera.Size();
            entity_doc._camera_component._local_forward = camera->_camera.LocalForward();
            entity_doc._camera_component._local_up = camera->_camera.LocalUp();
            entity_doc._camera_component._projection_offset = camera->_camera.ProjectionOffset();
            entity_doc._camera_component._reverse_projection_x = camera->_camera.ReverseProjectionX();
            entity_doc._camera_component._lock_aspect = camera->_camera.LockAspect();
            entity_doc._camera_component._render_scale = camera->_camera.RenderScale();
            entity_doc._camera_component._upsampling_filter = static_cast<u8>(camera->_camera.UpsamplingFilter());
            entity_doc._camera_component._auto_texture_mip_bias = camera->_camera.IsAutoTextureMipBiasEnabled();
            mark_disabled.template operator()<ECS::CCamera>("CCamera");
        }
        if (const auto *cloud = registry.GetComponent<ECS::LocalVolumetricCloudComponent>(entity))
        {
            entity_doc._has_local_volumetric_cloud_component = true;
            entity_doc._local_volumetric_cloud_component = *cloud;
            mark_disabled.template operator()<ECS::LocalVolumetricCloudComponent>("LocalVolumetricCloudComponent");
        }
        if (const auto *volume = registry.GetComponent<ECS::LocalFogVolumeComponent>(entity); volume != nullptr)
        {
            entity_doc._has_local_fog_volume_component = true;
            entity_doc._local_fog_volume_component = *volume;
            mark_disabled.template operator()<ECS::LocalFogVolumeComponent>("LocalFogVolumeComponent");
        }
        if (const auto *postprocess = registry.GetComponent<ECS::PostprocessVolumeComponent>(entity); postprocess != nullptr)
        {
            entity_doc._has_postprocess_volume_component = true;
            auto &document = entity_doc._postprocess_volume_component;
            document._is_global = postprocess->_is_global;
            document._priority = postprocess->_priority;
            document._blend_weight = postprocess->_blend_weight;
            document._blend_distance = postprocess->_blend_distance;
            document._settings = postprocess->_settings;
            mark_disabled.template operator()<ECS::PostprocessVolumeComponent>("PostprocessVolumeComponent");
        }
        if (const auto *light_probe = registry.GetComponent<ECS::CLightProbe>(entity); light_probe != nullptr)
        {
            entity_doc._has_lightprobe_component = true;
            entity_doc._lightprobe_component._size = light_probe->_size;
            entity_doc._lightprobe_component._is_update_every_tick = light_probe->_is_update_every_tick;
            mark_disabled.template operator()<ECS::CLightProbe>("CLightProbe");
        }
        if (const auto *probe_group = registry.GetComponent<ECS::CLightProbeGroup>(entity);
            probe_group != nullptr)
        {
            entity_doc._has_light_probe_group_component = true;
            entity_doc._light_probe_group_component._probe_count = probe_group->_probe_count;
            entity_doc._light_probe_group_component._size = probe_group->_size;
            entity_doc._light_probe_group_component._baked_data_guid =
                probe_group->_baked_data.IsEmpty() ? String{} : probe_group->_baked_data.ToString();
            entity_doc._light_probe_group_component._draw_probes = probe_group->_draw_probes;
            mark_disabled.template operator()<ECS::CLightProbeGroup>("CLightProbeGroup");
        }
        if (const auto *ddgi_volume = registry.GetComponent<ECS::DDGIVolumeComponent>(entity);
            ddgi_volume != nullptr)
        {
            entity_doc._has_ddgi_volume_component = true;
            entity_doc._ddgi_volume_component._probe_count = ddgi_volume->_probe_count;
            entity_doc._ddgi_volume_component._probe_spacing = ddgi_volume->_probe_spacing;
            entity_doc._ddgi_volume_component._draw_probes = ddgi_volume->_draw_probes;
            entity_doc._ddgi_volume_component._max_ray_distance = ddgi_volume->_max_ray_distance;
            entity_doc._ddgi_volume_component._draw_probe_rays = ddgi_volume->_draw_probe_rays;
            entity_doc._ddgi_volume_component._use_probe_relocation = ddgi_volume->_use_probe_relocation;
            entity_doc._ddgi_volume_component._relocation_backface_threshold =
                ddgi_volume->_relocation_backface_threshold;
            entity_doc._ddgi_volume_component._random_ray_backface_threshold =
                ddgi_volume->_random_ray_backface_threshold;
            entity_doc._ddgi_volume_component._relocation_min_frontface_distance_ratio =
                ddgi_volume->_relocation_min_frontface_distance_ratio;
            entity_doc._ddgi_volume_component._draw_relocation_debug = ddgi_volume->_draw_relocation_debug;
            entity_doc._ddgi_volume_component._freeze_ray_rotation = ddgi_volume->_freeze_ray_rotation;
            entity_doc._ddgi_volume_component._debug_probe_radius = ddgi_volume->_debug_probe_radius;
            entity_doc._ddgi_volume_component._debug_ray_length = ddgi_volume->_debug_ray_length;
            entity_doc._ddgi_volume_component._debug_mode = ddgi_volume->_debug_mode;
            mark_disabled.template operator()<ECS::DDGIVolumeComponent>("DDGIVolumeComponent");
        }
        if (const auto *surfel_gi = registry.GetComponent<ECS::SurfelGIComponent>(entity); surfel_gi != nullptr)
        {
            entity_doc._has_surfel_gi_component = true;
            auto &document = entity_doc._surfel_gi_component;
            document._enabled = surfel_gi->_enabled;
            document._debug_draw_surfels = surfel_gi->_debug_draw_surfels;
            document._debug_show_irradiance = surfel_gi->_debug_show_irradiance;
            document._debug_opaque_disks = surfel_gi->_debug_opaque_disks;
            document._debug_irradiance_exposure = surfel_gi->_debug_irradiance_exposure;
            document._lighting_enabled = surfel_gi->_lighting_enabled;
            document._two_bounce = surfel_gi->_two_bounce;
            document._rays_per_surfel = surfel_gi->_rays_per_surfel;
            document._max_lighting_updates_per_frame = surfel_gi->_max_lighting_updates_per_frame;
            document._lighting_hysteresis = surfel_gi->_lighting_hysteresis;
            document._lighting_max_ray_distance = surfel_gi->_lighting_max_ray_distance;
            document._debug_coverage = surfel_gi->_debug_coverage;
            document._base_cell_size = surfel_gi->_base_cell_size;
            document._cascade_count = surfel_gi->_cascade_count;
            document._grid_resolution = surfel_gi->_grid_resolution;
            document._target_pixel_radius = surfel_gi->_target_pixel_radius;
            document._spawn_coverage_threshold = surfel_gi->_spawn_coverage_threshold;
            document._spawn_spacing_scale = surfel_gi->_spawn_spacing_scale;
            document._max_spawn_per_frame = surfel_gi->_max_spawn_per_frame;
            document._spawn_normal_threshold = surfel_gi->_spawn_normal_threshold;
            document._blue_noise_strength = surfel_gi->_blue_noise_strength;
            document._max_surfel_count = surfel_gi->_max_surfel_count;
            document._debug_cascade = surfel_gi->_debug_cascade;
            mark_disabled.template operator()<ECS::SurfelGIComponent>("SurfelGIComponent");
        }
        if (const auto *environment = registry.GetComponent<ECS::EnvironmentComponent>(entity); environment != nullptr)
        {
            entity_doc._has_environment_component = true;
            auto &document = entity_doc._environment_component;
            document._source = environment->_source;
            document._default_weather_preset_guid = environment->_default_weather_preset.IsEmpty()
                ? String{} : environment->_default_weather_preset.ToString();
            document._texture_guid = environment->_texture.IsEmpty() ? String{} : environment->_texture.ToString();
            document._background_texture_guid = environment->_background_texture.IsEmpty()
                ? String{} : environment->_background_texture.ToString();
            document._sky_color = environment->_procedural_sky._sky_color;
            document._ground_color = environment->_procedural_sky._ground_color;
            document._clouds = environment->_clouds;
            document._aerosol_weather_texture_guid = environment->_aerosol_weather_texture.IsEmpty()
                ? String{} : environment->_aerosol_weather_texture.ToString();
            document._cloud_coverage_mode = environment->_cloud_coverage_mode == 2u ? 2u : 1u;
            document._cloud_coverage_texture_guid = environment->_cloud_coverage_texture.IsEmpty()
                ? String{} : environment->_cloud_coverage_texture.ToString();
            document._cloud_coverage_origin = environment->_cloud_coverage_origin;
            document._cloud_coverage_size = environment->_cloud_coverage_size;
            document._cloud_coverage_paint = environment->_cloud_coverage_paint;
            document._cloud_structure_curves = environment->_cloud_structure_curves;
            document._cloud_structure_atlas_guid = environment->_cloud_structure_atlas.IsEmpty()
                ? String{} : environment->_cloud_structure_atlas.ToString();
            document._intensity = environment->_intensity;
            document._rotation = environment->_rotation;
            document._render_sky = environment->_render_sky;
            document._enable_ibl = environment->_enable_ibl;
            mark_disabled.template operator()<ECS::EnvironmentComponent>("EnvironmentComponent");
        }
        if (const auto *wind = registry.GetComponent<ECS::WindGlobalComponent>(entity); wind != nullptr)
        {
            entity_doc._has_wind_global_component = true;
            entity_doc._wind_global_component = *wind;
            mark_disabled.template operator()<ECS::WindGlobalComponent>("WindGlobalComponent");
        }
        if (const auto *water = registry.GetComponent<ECS::WaterSurfaceComponent>(entity); water != nullptr)
        {
            entity_doc._has_water_surface_component = true;
            entity_doc._water_surface_component = *water;
            mark_disabled.template operator()<ECS::WaterSurfaceComponent>("WaterSurfaceComponent");
        }
        if (const auto *character = registry.GetComponent<ECS::CCharacterController3D>(entity); character != nullptr)
        {
            entity_doc._has_character_controller_3d_component = true;
            entity_doc._character_controller_3d_component.CaptureFrom(*character);
            mark_disabled.template operator()<ECS::CCharacterController3D>("CCharacterController3D");
        }
        if (const auto *rigidbody = registry.GetComponent<ECS::CRigidBody>(entity); rigidbody != nullptr)
        {
            entity_doc._has_rigidbody_component = true;
            entity_doc._rigidbody_component.CaptureFrom(*rigidbody);
            mark_disabled.template operator()<ECS::CRigidBody>("CRigidBody");
        }
        if (const auto *collider = registry.GetComponent<ECS::CCollider>(entity); collider != nullptr)
        {
            entity_doc._has_collider_component = true;
            entity_doc._collider_component.CaptureFrom(*collider);
            mark_disabled.template operator()<ECS::CCollider>("CCollider");
        }
        if (const auto *rigidbody_2d = registry.GetComponent<ECS::RigidBody2DComponent>(entity); rigidbody_2d != nullptr)
        {
            entity_doc._has_rigidbody_2d_component = true;
            auto &document = entity_doc._rigidbody_2d_component;
            document._type = rigidbody_2d->_type;
            document._gravity_scale = rigidbody_2d->_gravity_scale;
            document._linear_damping = rigidbody_2d->_linear_damping;
            document._angular_damping = rigidbody_2d->_angular_damping;
            document._fixed_rotation = rigidbody_2d->_fixed_rotation;
            document._continuous = rigidbody_2d->_continuous;
            document._allow_sleep = rigidbody_2d->_allow_sleep;
            mark_disabled.template operator()<ECS::RigidBody2DComponent>("RigidBody2DComponent");
        }
        if (const auto *collider_2d = registry.GetComponent<ECS::Collider2DComponent>(entity); collider_2d != nullptr)
        {
            entity_doc._has_collider_2d_component = true;
            entity_doc._collider_2d_component._preset = collider_2d->_preset;
            entity_doc._collider_2d_component._collision_profile = collider_2d->_collision_profile;
            entity_doc._collider_2d_component._shapes = collider_2d->_shapes;
            mark_disabled.template operator()<ECS::Collider2DComponent>("Collider2DComponent");
        }
        if (const auto *skeleton_mesh = registry.GetComponent<ECS::CSkeletonMesh>(entity); skeleton_mesh != nullptr)
        {
            entity_doc._has_skeleton_mesh_component = true;
            entity_doc._skeleton_mesh_component._mesh_guid = !skeleton_mesh->_mesh_guid.IsEmpty()
                ? skeleton_mesh->_mesh_guid.ToString() : asset_guid_string(skeleton_mesh->_p_mesh.get());
            fill_material_guids(skeleton_mesh->_p_mats, skeleton_mesh->_material_guids,
                                entity_doc._skeleton_mesh_component._material_guids);
            mark_disabled.template operator()<ECS::CSkeletonMesh>("CSkeletonMesh");
        }
        if (const auto *animator = registry.GetComponent<ECS::AnimatorComponent>(entity); animator != nullptr)
        {
            entity_doc._has_animator_component = true;
            entity_doc._animator_component._controller_guid = animator->_controller.IsEmpty() ? String{} : animator->_controller.ToString();
            entity_doc._animator_component._clip_guid = animator->_clip.IsEmpty() ? String{} : animator->_clip.ToString();
            entity_doc._animator_component._speed = animator->_speed;
            entity_doc._animator_component._play_on_awake = animator->_play_on_awake;
            entity_doc._animator_component._root_motion_mode = SerializeRootMotionMode(animator->_root_motion_mode);
            mark_disabled.template operator()<ECS::AnimatorComponent>("AnimatorComponent");
        }
        if (const auto *vxgi = registry.GetComponent<ECS::CVXGI>(entity); vxgi != nullptr)
        {
            entity_doc._has_vxgi_component = true;
            entity_doc._vxgi_component._grid_num = vxgi->_grid_num;
            entity_doc._vxgi_component._distance = vxgi->_distance;
            mark_disabled.template operator()<ECS::CVXGI>("CVXGI");
        }
        if (const auto *sprite = registry.GetComponent<ECS::SpriteRendererComponent>(entity); sprite != nullptr)
        {
            entity_doc._has_sprite_renderer_component = true;
            entity_doc._sprite_renderer_component._sprite_guid = !sprite->_sprite_guid.IsEmpty()
                ? sprite->_sprite_guid.ToString() : asset_guid_string(sprite->SpriteSnapshot().get());
            entity_doc._sprite_renderer_component._material_guid = !sprite->_material_guid.IsEmpty()
                ? sprite->_material_guid.ToString() : asset_guid_string(sprite->MaterialSnapshot().get());
            entity_doc._sprite_renderer_component._color =
                Vector4f(sprite->_color.r, sprite->_color.g, sprite->_color.b, sprite->_color.a);
            entity_doc._sprite_renderer_component._sorting_layer = sprite->_sorting_layer;
            entity_doc._sprite_renderer_component._order_in_layer = sprite->_order_in_layer;
            entity_doc._sprite_renderer_component._blend_mode = static_cast<i32>(sprite->_blend_mode);
            entity_doc._sprite_renderer_component._flip_x = sprite->_flip_x;
            entity_doc._sprite_renderer_component._flip_y = sprite->_flip_y;
            entity_doc._sprite_renderer_component._visible = sprite->_visible;
            mark_disabled.template operator()<ECS::SpriteRendererComponent>("SpriteRendererComponent");
        }

        if (const auto *terrain = registry.GetComponent<ECS::TerrainComponent>(entity); terrain != nullptr)
        {
            if (!std::isfinite(terrain->_lod_error) || terrain->_lod_error <= 0.0f)
                throw std::runtime_error("Terrain component LOD error must be finite and positive");
            entity_doc._has_terrain_component = true;
            auto &document = entity_doc._terrain_component;
            document._asset_guid = terrain->_terrain.GetGuid().IsEmpty() ? String{} : terrain->_terrain.GetGuid().ToString();
            document._lod_error = terrain->_lod_error;
            document._cast_shadow = terrain->_cast_shadow;
            document._enable_collision = terrain->_enable_collision;
            document._visible = terrain->_visible;
            mark_disabled.template operator()<ECS::TerrainComponent>("TerrainComponent");
        }
        if (const auto *foliage = registry.GetComponent<ECS::FoliageComponent>(entity); foliage != nullptr)
        {
            entity_doc._has_foliage_component = true;
            auto &document = entity_doc._foliage_component;
            document._layers.reserve(foliage->_layers.size());
            for (const auto &layer : foliage->_layers)
            {
                ECS::FoliageLayerDesc normalized_layer = layer;
                ECS::NormalizeFoliageLayerLods(normalized_layer);
                SceneFoliageLayerDocument layer_doc{};
                const auto &lod0 = normalized_layer._lods.front();
                layer_doc._mesh_guid = lod0._mesh.GetGuid().IsEmpty() ? String{} : lod0._mesh.GetGuid().ToString();
                layer_doc._material_guid = lod0._material.GetGuid().IsEmpty() ? String{} : lod0._material.GetGuid().ToString();
                layer_doc._submesh_index = lod0._submesh_index;
                layer_doc._lods.reserve(normalized_layer._lods.size());
                for (const auto &lod : normalized_layer._lods)
                {
                    SceneFoliageLodDocument lod_doc{};
                    lod_doc._mesh_guid = lod._mesh.GetGuid().IsEmpty() ? String{} : lod._mesh.GetGuid().ToString();
                    lod_doc._material_guid = lod._material.GetGuid().IsEmpty() ? String{} : lod._material.GetGuid().ToString();
                    lod_doc._submesh_index = lod._submesh_index;
                    lod_doc._screen_relative_transition = lod._screen_relative_transition;
                    lod_doc._max_distance = lod._max_distance;
                    lod_doc._cast_shadow = lod._cast_shadow;
                    layer_doc._lods.push_back(std::move(lod_doc));
                }
                layer_doc._cull_distance = normalized_layer._cull_distance;
                layer_doc._fade_range = normalized_layer._fade_range;
                layer_doc._shadow_cull_distance = normalized_layer._shadow_cull_distance;
                layer_doc._cast_shadow = normalized_layer._cast_shadow;
                document._layers.push_back(std::move(layer_doc));
            }
            document._chunks.reserve(foliage->_chunks.size());
            for (const auto &chunk : foliage->_chunks)
            {
                SceneFoliageChunkDocument chunk_doc{};
                chunk_doc._bounds_min = chunk._bounds_min;
                chunk_doc._bounds_max = chunk._bounds_max;
                chunk_doc._layer_index = chunk._layer_index;
                chunk_doc._instance_offset = chunk._instance_offset;
                chunk_doc._instance_count = chunk._instance_count;
                chunk_doc._cell_x = chunk._cell_x;
                chunk_doc._cell_z = chunk._cell_z;
                document._chunks.push_back(chunk_doc);
            }
            document._instances.reserve(foliage->_instances.size());
            for (const auto &inst : foliage->_instances)
            {
                SceneFoliageInstanceDocument inst_doc{};
                inst_doc._position = {inst._position.x, inst._position.y, inst._position.z};
                inst_doc._packed_rot_seed = inst._packed_rot_seed;
                inst_doc._scale = {inst._scale.x, inst._scale.y, inst._scale.z};
                inst_doc._packed_tint = inst._packed_tint;
                document._instances.push_back(inst_doc);
            }
            document._chunk_size = foliage->_chunk_size;
            document._baked_recipes.reserve(foliage->_baked_recipes.size());
            for (const auto &recipe : foliage->_baked_recipes)
            {
                SceneFoliageBakedRecipeDocument recipe_doc{};
                recipe_doc._recipe_id = recipe._recipe_id;
                recipe_doc._config_hash = recipe._config_hash;
                recipe_doc._placement_hash = recipe._placement_hash;
                recipe_doc._layer_offset = recipe._layer_offset;
                recipe_doc._layer_count = recipe._layer_count;
                recipe_doc._instance_count = recipe._instance_count;
                document._baked_recipes.push_back(std::move(recipe_doc));
            }
            document._visible = foliage->_visible;
            document._cast_shadow = foliage->_cast_shadow;
            document._density_scale = foliage->_density_scale;
            document._wind_strength = foliage->_wind_strength;
            mark_disabled.template operator()<ECS::FoliageComponent>("FoliageComponent");
        }
        if (const auto *vfx = registry.GetComponent<ECS::VfxComponent>(entity); vfx != nullptr)
        {
            entity_doc._has_vfx_component = true;
            entity_doc._vfx_component._asset_guid = vfx->_asset_guid.IsEmpty() ? String{} : vfx->_asset_guid.ToString();
            entity_doc._vfx_component._seed_override = vfx->_seed_override;
            entity_doc._vfx_component._has_seed_override = vfx->_has_seed_override;
            entity_doc._vfx_component._play_on_awake = vfx->_play_on_awake;
            entity_doc._vfx_component._playback_speed = vfx->_playback_speed;
            entity_doc._vfx_component._auto_destroy = vfx->_auto_destroy;
            entity_doc._vfx_component._visible = vfx->_visible;
            mark_disabled.template operator()<ECS::VfxComponent>("VfxComponent");
        }

        const Vector<ECS::ComponentTypeId> handled_component_types{
            ECS::TagComponent::StaticComponentTypeId(),
            ECS::PersistentIdComponent::StaticComponentTypeId(),
            ECS::TransformComponent::StaticComponentTypeId(),
            ECS::CHierarchy::StaticComponentTypeId(),
            ECS::ScriptComponent::StaticComponentTypeId(),
            ECS::StaticMeshComponent::StaticComponentTypeId(),
            ECS::LightComponent::StaticComponentTypeId(),
            ECS::CCamera::StaticComponentTypeId(),
            ECS::PostprocessVolumeComponent::StaticComponentTypeId(),
            ECS::LocalVolumetricCloudComponent::StaticComponentTypeId(),
            ECS::LocalFogVolumeComponent::StaticComponentTypeId(),
            ECS::CLightProbe::StaticComponentTypeId(),
            ECS::CLightProbeGroup::StaticComponentTypeId(),
            ECS::DDGIVolumeComponent::StaticComponentTypeId(),
            ECS::SurfelGIComponent::StaticComponentTypeId(),
            ECS::EnvironmentComponent::StaticComponentTypeId(),
            ECS::WindGlobalComponent::StaticComponentTypeId(),
            ECS::CCharacterController3D::StaticComponentTypeId(),
            ECS::CRigidBody::StaticComponentTypeId(),
            ECS::CCollider::StaticComponentTypeId(),
            ECS::RigidBody2DComponent::StaticComponentTypeId(),
            ECS::Collider2DComponent::StaticComponentTypeId(),
            ECS::CSkeletonMesh::StaticComponentTypeId(),
            ECS::AnimatorComponent::StaticComponentTypeId(),
            ECS::CVXGI::StaticComponentTypeId(),
            ECS::SpriteRendererComponent::StaticComponentTypeId(),
            ECS::VfxComponent::StaticComponentTypeId(),
            ECS::TerrainComponent::StaticComponentTypeId(),
            ECS::WaterSurfaceComponent::StaticComponentTypeId(),
            ECS::FoliageComponent::StaticComponentTypeId()};
        for (const ECS::ComponentTypeId component_type : registry.GetEntityComponentTypes(entity))
        {
            if (std::find(handled_component_types.begin(), handled_component_types.end(), component_type) !=
                handled_component_types.end())
                continue;

            const StringView component_name = ECS::GetComponentStableName(component_type);
            throw std::runtime_error(std::format(
                "EntitySerializer::BuildEntityDocument: unhandled component '{}' (type id {}) on entity {} [{}] ('{}')",
                component_name.empty() ? StringView("Unknown") : component_name, component_type, entity,
                entity_doc._entity_guid.ToString(), entity_doc._tag_component._name));
        }
        return entity_doc;
    }

    bool EntitySerializer::ValidateStreamingComponents(const Scene &scene,
        const Vector<SceneStreamingGroupDescriptor> &groups, String *error)
    {
        const ECS::ComponentTypeId safe_component_types[] = {
            ECS::TagComponent::StaticComponentTypeId(), ECS::TransformComponent::StaticComponentTypeId(),
            ECS::CHierarchy::StaticComponentTypeId(), ECS::PersistentIdComponent::StaticComponentTypeId(),
            ECS::StaticMeshComponent::StaticComponentTypeId()};
        const ECS::Register &reg = scene.GetRegister();
        for (const auto &group : groups)
        {
            if (group._policy == EEntityStreamingPolicy::kAlwaysLoaded)
                continue;
            for (size_t index = 0u; index < group._entity_guids.size(); ++index)
            {
                const Guid &entity_guid = group._entity_guids[index];
                const ECS::Entity entity = scene.FindEntity(entity_guid);
                if (!scene.IsValidEntity(entity))
                {
                    if (scene.IsEditorStreaming())
                        continue;
                    return SetEntityLoadError(error, std::format("Streaming group {} references missing runtime entity {}",
                        group._root_guid.ToString(), entity_guid.ToString()));
                }
                for (const auto type : reg.GetEntityComponentTypes(entity))
                {
                    const bool manual_vfx = group._policy == EEntityStreamingPolicy::kManual &&
                                            type == ECS::VfxComponent::StaticComponentTypeId();
                    if (!manual_vfx && std::find(std::begin(safe_component_types), std::end(safe_component_types), type) == std::end(safe_component_types))
                        return SetEntityLoadError(error, std::format("Streaming group {} contains unsupported runtime component {} on entity {}",
                            group._root_guid.ToString(), ECS::GetComponentStableName(type), entity_guid.ToString()));
                }
            }
        }
        if (error)
            error->clear();
        return true;
    }

    bool EntitySerializer::BuildSceneDocument(const Scene &scene, SceneAssetDocument &document, String *error, bool validate_streaming)
    {
        if (scene.IsStreamingRuntime())
            return SetEntityLoadError(error, "A partial streaming runtime cannot be captured as a complete authoring Scene");
        if (scene.IsEditorStreaming() && scene.StreamingAuthoringDocument() == nullptr)
            return SetEntityLoadError(error, "A streaming Edit Scene has no complete authoring document snapshot");
        if (error != nullptr)
            error->clear();
        try
        {
            const SceneAssetDocument *streaming_base = scene.IsEditorStreaming() ? scene.StreamingAuthoringDocument() : nullptr;
            SceneAssetDocument doc = streaming_base != nullptr ? *streaming_base : SceneAssetDocument{};
            doc._header = streaming_base != nullptr ? streaming_base->_header : document._header;
            if (!scene.AssetGuid().IsEmpty())
                doc._header._guid = scene.AssetGuid().ToString();
            doc._header._asset_name = scene.Name();
            if (doc._header._asset_type.empty() || FindAssetType(doc._header._asset_type) != SceneAssetDocument::StaticType())
                doc._header._asset_type = AssetTypeName(SceneAssetDocument::StaticType());
            doc._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
            doc._streaming_enabled = scene.StreamingEnabled();
            doc._streaming_budget = scene.GetStreamingBudget();
            doc._streaming_groups = scene.StreamingGroups();
            doc._prefab_instances = scene.PrefabInstances();
            doc._game_ui_asset_guid = scene.GameUIAssetGuid().ToString();
            doc._physics3d_collision.CaptureFrom(scene.GetPhysics3DCollisionConfig());

            if (!scene.ValidateEntityGuidIndex())
            {
                return SetEntityLoadError(error, "Scene identity must be normalized at the authoring owner boundary before serialization");
            }

            const ECS::Register &reg = scene.GetRegister();
            const auto &tag_view = reg.View<ECS::TagComponent>();
            if (streaming_base == nullptr)
                doc._entities.reserve(tag_view.size() > 0u ? tag_view.size() - 1u : 0u);
            HashMap<Guid, size_t, GuidHasher> document_indices;
            document_indices.reserve(doc._entities.size() + static_cast<size_t>(scene.EntityNum()));
            for (size_t index = 0u; index < doc._entities.size(); ++index)
                document_indices.emplace(doc._entities[index]._entity_guid, index);

            // A loaded streaming root is an atomic authoring overlay. Rows below it must match the live ECS
            // subtree, including removals performed by transactional operations such as Prefab refresh.
            if (streaming_base != nullptr)
            {
                std::unordered_set<Guid, GuidHasher> loaded_roots;
                for (const auto &row : doc._entities)
                {
                    if ((!row._has_hierarchy_component || row._hierarchy_component._parent_guid.IsEmpty()) &&
                        scene.IsValidEntity(scene.FindEntity(row._entity_guid)))
                        loaded_roots.insert(row._entity_guid);
                }

                if (!loaded_roots.empty())
                {
                    HashMap<Guid, Guid, GuidHasher> parents;
                    parents.reserve(doc._entities.size());
                    for (const auto &row : doc._entities)
                        if (row._has_hierarchy_component)
                            parents.emplace(row._entity_guid, Guid(row._hierarchy_component._parent_guid));

                    std::erase_if(doc._entities, [&](const SceneEntityDocument &row)
                    {
                        Guid cursor = row._entity_guid;
                        size_t guard = 0u;
                        while (!cursor.IsEmpty() && guard++ <= parents.size())
                        {
                            if (loaded_roots.contains(cursor))
                                return !scene.IsValidEntity(scene.FindEntity(row._entity_guid));
                            const auto parent = parents.find(cursor);
                            if (parent == parents.end())
                                break;
                            cursor = parent->second;
                        }
                        return false;
                    });

                    document_indices.clear();
                    for (size_t index = 0u; index < doc._entities.size(); ++index)
                        document_indices.emplace(doc._entities[index]._entity_guid, index);
                }
            }

            // 预先按当前兄弟链顺序计算每个实体的 sibling index。
            HashMap<ECS::Entity, u32> entity_sibling_index;
            for (u64 index = 0u; index < tag_view.size(); ++index)
            {
                const ECS::Entity parent = reg.GetEntity<ECS::TagComponent>(index);
                const auto *parent_hier = reg.GetComponent<ECS::CHierarchy>(parent);
                if (parent_hier == nullptr || parent_hier->_first_child == ECS::kInvalidEntity)
                    continue;
                ECS::Entity cursor = parent_hier->_first_child;
                u32 sibling_idx = 0u;
                u32 guard = 0u;
                while (cursor != ECS::kInvalidEntity && guard <= tag_view.size())
                {
                    entity_sibling_index[cursor] = sibling_idx++;
                    const auto *cursor_hier = reg.GetComponent<ECS::CHierarchy>(cursor);
                    if (cursor_hier == nullptr)
                        break;
                    cursor = cursor_hier->_next_sibling;
                    ++guard;
                }
            }

            for (u64 index = 0u; index < tag_view.size(); ++index)
            {
                ECS::Entity entity = reg.GetEntity<ECS::TagComponent>(index);
                if (scene.IsSceneRoot(entity))
                    continue;
                if (scene.IsEntityPendingDelete(entity))
                    continue;
                const auto *tag = reg.GetComponent<ECS::TagComponent>(entity);
                if (tag != nullptr && tag->_is_transient)
                    continue;

                const auto sibling_it = entity_sibling_index.find(entity);
                u32 sibling_index = sibling_it != entity_sibling_index.end() ? sibling_it->second : 0u;
                SceneEntityDocument entity_doc = EntitySerializer::BuildEntityDocument(scene, entity, sibling_index);
                if (!ValidateScenePhysics3DDocument(entity_doc, true, scene.IsEntityEnabled(entity)))
                {
                    return SetEntityLoadError(error, "Scene document capture contains invalid physics data");
                }
                if (streaming_base != nullptr)
                {
                    const auto existing = document_indices.find(entity_doc._entity_guid);
                    if (existing != document_indices.end())
                    {
                        const auto &original = doc._entities[existing->second];
                        if (original._has_hierarchy_component && entity_doc._has_hierarchy_component &&
                            original._hierarchy_component._parent_guid == entity_doc._hierarchy_component._parent_guid)
                            entity_doc._hierarchy_component._sibling_index = original._hierarchy_component._sibling_index;
                        doc._entities[existing->second] = std::move(entity_doc);
                    }
                    else
                    {
                        // New entities append within their current parent so unloaded authored siblings keep their indices.
                        u32 next_sibling = 0u;
                        for (const auto &row : doc._entities)
                        {
                            if (row._has_hierarchy_component && entity_doc._has_hierarchy_component &&
                                row._hierarchy_component._parent_guid == entity_doc._hierarchy_component._parent_guid)
                                next_sibling = std::max(next_sibling, row._hierarchy_component._sibling_index + 1u);
                        }
                        entity_doc._hierarchy_component._sibling_index = next_sibling;
                        document_indices.emplace(entity_doc._entity_guid, doc._entities.size());
                        doc._entities.emplace_back(std::move(entity_doc));
                    }
                }
                else
                    doc._entities.emplace_back(std::move(entity_doc));
            }

            if (streaming_base != nullptr && !scene.StreamingEditorDeletedEntities().empty())
            {
                std::erase_if(doc._entities, [&](const SceneEntityDocument &row)
                { return scene.StreamingEditorDeletedEntities().contains(row._entity_guid); });
            }

            for (const auto &entity_doc : doc._entities)
            {
                if (!entity_doc._has_environment_component)
                    continue;
                for (const auto &guid_text : {entity_doc._environment_component._texture_guid,
                                              entity_doc._environment_component._background_texture_guid,
                                              entity_doc._environment_component._default_weather_preset_guid,
                                              entity_doc._environment_component._cloud_coverage_texture_guid,
                                              entity_doc._environment_component._cloud_structure_atlas_guid})
                {
                    if (guid_text.empty())
                        continue;
                    const Guid texture_guid(guid_text);
                    if (texture_guid.IsEmpty() || std::any_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                        [&texture_guid](const AssetDependency &dependency) { return dependency._guid == texture_guid; }))
                        continue;
                    doc._header._dependencies.emplace_back(texture_guid, EAssetDependencyType::kRuntime);
                }
            }
            for (const auto &entity : doc._entities)
            {
                if (!entity._has_vfx_component || entity._vfx_component._asset_guid.empty())
                {
                    continue;
                }
                const Guid vfx_guid(entity._vfx_component._asset_guid);
                if (vfx_guid.IsEmpty() || std::any_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                                                      [&vfx_guid](const AssetDependency &dependency) { return dependency._guid == vfx_guid; }))
                    continue;
                doc._header._dependencies.emplace_back(vfx_guid, EAssetDependencyType::kRuntime);
            }

            for (const auto &entity : doc._entities)
            {
                if (!entity._has_terrain_component || entity._terrain_component._asset_guid.empty())
                    continue;
                const Guid guid(entity._terrain_component._asset_guid);
                if (std::none_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                                 [&guid](const AssetDependency &dependency) { return dependency._guid == guid; }))
                    doc._header._dependencies.emplace_back(guid, EAssetDependencyType::kRuntime);
            }
            for (const auto &entity : doc._entities)
            {
                if (!entity._has_foliage_component)
                    continue;
                for (const auto &layer : entity._foliage_component._layers)
                {
                    const auto add_dependency = [&](const String &guid_str)
                    {
                        if (guid_str.empty())
                            return;
                        const Guid guid(guid_str);
                        if (!guid.IsEmpty() && std::none_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                                                            [&guid](const AssetDependency &dependency) { return dependency._guid == guid; }))
                            doc._header._dependencies.emplace_back(guid, EAssetDependencyType::kRuntime);
                    };
                    for (const auto &guid_str : {layer._mesh_guid, layer._material_guid})
                        add_dependency(guid_str);
                    for (const auto &lod : layer._lods)
                    {
                        add_dependency(lod._mesh_guid);
                        add_dependency(lod._material_guid);
                    }
                }
            }
            if (!scene.GameUIAssetGuid().IsEmpty() &&
                std::none_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                             [&scene](const AssetDependency &dependency)
                             { return dependency._guid == scene.GameUIAssetGuid(); }))
                doc._header._dependencies.emplace_back(scene.GameUIAssetGuid(), EAssetDependencyType::kRuntime);

            std::sort(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                      [](const AssetDependency &left, const AssetDependency &right) { return left._guid.ToString() < right._guid.ToString(); });


            // 按 GUID 字符串排序，减少 ECS dense storage 调整导致的无意义文件 diff。
            std::sort(doc._entities.begin(), doc._entities.end(),
                      [](const SceneEntityDocument &a, const SceneEntityDocument &b)
                      { return a._entity_guid.ToString() < b._entity_guid.ToString(); });

            if (!ValidateScenePhysics3DHierarchy(doc))
                return SetEntityLoadError(error, "Scene capture contains invalid Character hierarchy");
            if (!doc._streaming_enabled && validate_streaming &&
                (!doc._streaming_groups.empty() || doc._streaming_budget._default_policy !=
                    static_cast<u8>(EEntityStreamingPolicy::kAlwaysLoaded)))
            {
                Vector<SceneStreamingGroupDescriptor> groups;
                HashMap<Guid, Guid, GuidHasher> membership;
                if (!SceneStreamingSystem::BuildGroupIndex(doc, groups, membership, error) ||
                    !SceneStreamingSystem::ValidateDocument(doc, groups, membership, error))
                    return false;
            }
            if (doc._streaming_enabled && validate_streaming)
            {
                Vector<SceneStreamingGroupDescriptor> groups;
                HashMap<Guid, Guid, GuidHasher> membership;
                if (!SceneStreamingSystem::BuildGroupIndex(doc, groups, membership, error))
                    return false;
                if (!ValidateStreamingComponents(scene, groups, error))
                    return false;
                HashMap<Guid, AABB, GuidHasher> mesh_bounds;
                for (const auto &row : doc._entities)
                {
                    if (!row._has_static_mesh_component || row._static_mesh_component._mesh_guid.empty())
                        continue;
                    const auto *component = reg.GetComponent<ECS::StaticMeshComponent>(scene.FindEntity(row._entity_guid));
                    if (!component || !component->_p_mesh || component->_p_mesh->BoundBox().empty())
                        continue;
                    const Guid mesh_guid(row._static_mesh_component._mesh_guid);
                    AABB bounds = AABB::Infinity();
                    for (const auto &submesh_bounds : component->_p_mesh->BoundBox())
                        AABB::Encapsulate(bounds, submesh_bounds);
                    mesh_bounds.emplace(mesh_guid, bounds);
                }
                std::unordered_set<Guid, GuidHasher> skip_roots;
                if (scene.IsEditorStreaming())
                {
                    for (const auto &group : groups)
                    {
                        if (group._policy == EEntityStreamingPolicy::kDistance &&
                            !scene.IsValidEntity(scene.FindEntity(group._root_guid)))
                            skip_roots.insert(group._root_guid);
                    }
                }
                String bounds_error;
                SceneStreamingSystem::BakeBoundsOptions options;
                options._skip_roots = skip_roots.empty() ? nullptr : &skip_roots;
                options._stop_on_first_error = true;
                if (!SceneStreamingSystem::BakeGroupBounds(doc, groups, mesh_bounds, options, &bounds_error))
                    return SetEntityLoadError(error, bounds_error);
                for (const auto &group : groups)
                {
                    if (group._policy != EEntityStreamingPolicy::kDistance)
                        continue;
                    auto &settings = doc._entities[group._document_indices.front()]._streaming_settings;
                    settings._world_bounds_min = group._world_bounds._min;
                    settings._world_bounds_max = group._world_bounds._max;
                    settings._bounds_valid = group._bounds_valid;
                }
                if (!SceneStreamingSystem::ValidateDocument(doc, groups, membership, error))
                    return false;
            }
            document = std::move(doc);
            return true;
        }
        catch (const std::exception &exception)
        {
            return SetEntityLoadError(error, "Scene document capture failed: " + String(exception.what()));
        }
    }

    bool EntitySerializer::SerializeSubtree(const Scene &scene, ECS::Entity source_root, PrefabAssetDocument &prefab)
    {
        if (!scene.IsValidEntity(source_root) || scene.IsSceneRoot(source_root))
            return false;

        Vector<ECS::Entity> source_entities;
        CollectSubtree(scene, source_root, source_entities);
        HashMap<ECS::Entity, Guid> prefab_guids;
        prefab_guids.reserve(source_entities.size());
        for (ECS::Entity entity : source_entities)
            prefab_guids.emplace(entity, Guid::Generate());

        prefab._root = prefab_guids.at(source_root);
        prefab._entities.clear();
        prefab._entities.reserve(source_entities.size());
        for (ECS::Entity entity : source_entities)
        {
            PrefabEntityDocument prefab_entity;
            prefab_entity._guid = prefab_guids.at(entity);
            prefab_entity._entity = BuildEntityDocument(scene, entity);
            const auto *physics_parent = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
            const bool supported_parent = !physics_parent || physics_parent->_parent == ECS::kInvalidEntity ||
                                          physics_parent->_parent == scene.SceneRoot();
            if (!ValidateScenePhysics3DDocument(prefab_entity._entity, supported_parent, scene.IsEntityEnabled(entity)))
            {
                return false;
            }
            prefab_entity._entity._entity_guid = prefab_entity._guid;
            // A Prefab definition owns row identities; it is not itself a Scene instance of its source Prefab.
            prefab_entity._entity._tag_component._prefab_entity = Guid::EmptyGuid();
            prefab_entity._name = prefab_entity._entity._tag_component._name;
            prefab_entity._enabled = prefab_entity._entity._has_hierarchy_component
                ? prefab_entity._entity._hierarchy_component._enabled
                : true;
            if (const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity); hierarchy != nullptr)
            {
                if (const auto parent_it = prefab_guids.find(hierarchy->_parent); parent_it != prefab_guids.end())
                {
                    prefab_entity._parent = parent_it->second;
                    prefab_entity._entity._hierarchy_component._parent_guid = parent_it->second;
                }
                else
                {
                    prefab_entity._entity._hierarchy_component._parent_guid = Guid::EmptyGuid();
                }
            }
            prefab._entities.emplace_back(std::move(prefab_entity));
        }
        return ValidatePrefabPhysics3DHierarchy(prefab);
    }

    void EntitySerializer::CopyComponents(Scene &scene, ECS::Entity source, ECS::Entity target)
    {
        auto &registry = scene.GetRegister();
        const ECS::ComponentTypeId persistent_id_type = ECS::PersistentIdComponent::StaticComponentTypeId();
        const ECS::ComponentTypeId hierarchy_type = ECS::CHierarchy::StaticComponentTypeId();
        const ECS::ComponentTypeId light_probe_type = ECS::CLightProbe::StaticComponentTypeId();
        for (ECS::ComponentTypeId type_id : registry.GetEntityComponentTypes(source))
        {
            if (type_id == persistent_id_type || type_id == hierarchy_type)
                continue;
            if (type_id == light_probe_type)
            {
                const auto *source_component = registry.GetComponent<ECS::CLightProbe>(source);
                auto &target_component = registry.AddComponent<ECS::CLightProbe>(target);
                target_component._size = source_component->_size;
                target_component._is_update_every_tick = source_component->_is_update_every_tick;
                target_component._is_dirty = true;
                target_component._src_type = source_component->_src_type;
                target_component._mipmap = source_component->_mipmap;
                registry.SetComponentEnabled<ECS::CLightProbe>(target, registry.IsComponentEnabled<ECS::CLightProbe>(source));
                continue;
            }
            registry.CopyComponent(source, target, type_id);
        }
        ResetRuntimeComponentState(scene, target);
    }

    void EntitySerializer::RemapEntityReferences(Scene &scene, const HashMap<ECS::Entity, ECS::Entity> &entity_map)
    {
        HashMap<Guid, Guid, GuidHasher> guid_map;
        guid_map.reserve(entity_map.size());
        for (const auto &[source, target] : entity_map)
            guid_map.emplace(scene.GetEntityGuid(source), scene.GetEntityGuid(target));

        auto &registry = scene.GetRegister();
        for (const auto &[source, target] : entity_map)
        {
            const auto *source_script = registry.GetComponent<ECS::ScriptComponent>(source);
            auto *target_script = registry.GetComponent<ECS::ScriptComponent>(target);
            if (source_script == nullptr || target_script == nullptr)
                continue;
            for (ECS::ScriptPropertyData &property : target_script->_properties)
            {
                if (property._type != ECS::EScriptPropertyType::kEntity)
                    continue;
                const auto guid_it = guid_map.find(property._guid_value);
                if (guid_it != guid_map.end())
                {
                    property._guid_value = guid_it->second;
                    property._is_orphan = false;
                }
            }
        }
    }

    void EntitySerializer::ResetRuntimeState(Scene &scene)
    {
        for (const auto entity : scene.EntityView())
            ResetRuntimeComponentState(scene, entity);
    }

    void EntitySerializer::ResetRuntimeComponentState(Scene &scene, ECS::Entity target)
    {
        auto &registry = scene.GetRegister();
        if (auto *rigid_body = registry.GetComponent<ECS::CRigidBody>(target))
            rigid_body->_velocity = rigid_body->_angular_velocity = rigid_body->_force = rigid_body->_torque = Vector3f::kZero;
        if (auto *animator = registry.GetComponent<ECS::AnimatorComponent>(target); animator != nullptr)
        {
            animator->_instance = kInvalidAnimationInstanceHandle;
            animator->_started = false;
        }
        if (auto *audio_source = registry.GetComponent<ECS::AudioSourceComponent>(target); audio_source != nullptr)
            audio_source->_runtime_handle = AudioHandle::Invalid();
    }

    void EntitySerializer::CollectSubtree(const Scene &scene, ECS::Entity entity, Vector<ECS::Entity> &entities)
    {
        if (!scene.IsValidEntity(entity))
            return;
        entities.push_back(entity);
        const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
        if (hierarchy == nullptr)
            return;
        for (ECS::Entity child = hierarchy->_first_child; child != ECS::kInvalidEntity;)
        {
            const auto *child_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(child);
            const ECS::Entity next_sibling = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
            CollectSubtree(scene, child, entities);
            child = next_sibling;
        }
    }

    String EntitySerializer::AcquireDuplicateName(const Scene &scene, StringView source_name)
    {
        String base_name(source_name);
        const size_t suffix_start = base_name.find_last_of('(');
        if (suffix_start != String::npos && base_name.ends_with(')'))
            base_name.erase(suffix_start);
        if (base_name.empty())
            base_name = "Entity";
        return std::format("{}({})", base_name, scene.EntityNum());
    }
}
