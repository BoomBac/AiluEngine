#include "Scene/EntitySerializer.h"

#include "Assets/PrefabAsset.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/2D/Sprite.h"
#include "Render/Material.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <stdexcept>

namespace Ailu::SceneManagement
{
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
            const Guid &guid = ResourceMgr::Get().GetAssetGuid(object);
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

        if (const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity); transform != nullptr)
        {
            entity_doc._has_transform_component = true;
            entity_doc._transform_component._position = transform->_local_transform._position;
            entity_doc._transform_component._rotation = transform->_local_transform._rotation;
            entity_doc._transform_component._scale = transform->_local_transform._scale;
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
        }
        if (const auto *camera = registry.GetComponent<ECS::CCamera>(entity); camera != nullptr)
        {
            entity_doc._has_camera_component = true;
            entity_doc._camera_component._type = CameraTypeToString(camera->_camera.Type());
            entity_doc._camera_component._aspect = camera->_camera.Aspect();
            entity_doc._camera_component._far_clip = camera->_camera.Far();
            entity_doc._camera_component._near_clip = camera->_camera.Near();
            entity_doc._camera_component._fov_h = camera->_camera.FovH();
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
            document._texture_guid = environment->_texture.IsEmpty() ? String{} : environment->_texture.ToString();
            document._background_texture_guid = environment->_background_texture.IsEmpty()
                ? String{} : environment->_background_texture.ToString();
            document._sky_color = environment->_procedural_sky._sky_color;
            document._ground_color = environment->_procedural_sky._ground_color;
            document._intensity = environment->_intensity;
            document._rotation = environment->_rotation;
            document._render_sky = environment->_render_sky;
            document._enable_ibl = environment->_enable_ibl;
            mark_disabled.template operator()<ECS::EnvironmentComponent>("EnvironmentComponent");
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
                ? sprite->_sprite_guid.ToString() : asset_guid_string(sprite->_sprite);
            entity_doc._sprite_renderer_component._material_guid = !sprite->_material_guid.IsEmpty()
                ? sprite->_material_guid.ToString() : asset_guid_string(sprite->_material.get());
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
            ECS::LocalFogVolumeComponent::StaticComponentTypeId(),
            ECS::CLightProbe::StaticComponentTypeId(),
            ECS::CLightProbeGroup::StaticComponentTypeId(),
            ECS::DDGIVolumeComponent::StaticComponentTypeId(),
            ECS::SurfelGIComponent::StaticComponentTypeId(),
            ECS::EnvironmentComponent::StaticComponentTypeId(),
            ECS::CCharacterController3D::StaticComponentTypeId(),
            ECS::CRigidBody::StaticComponentTypeId(),
            ECS::CCollider::StaticComponentTypeId(),
            ECS::RigidBody2DComponent::StaticComponentTypeId(),
            ECS::Collider2DComponent::StaticComponentTypeId(),
            ECS::CSkeletonMesh::StaticComponentTypeId(),
            ECS::AnimatorComponent::StaticComponentTypeId(),
            ECS::CVXGI::StaticComponentTypeId(),
            ECS::SpriteRendererComponent::StaticComponentTypeId(),
            ECS::VfxComponent::StaticComponentTypeId()};
        for (const ECS::ComponentTypeId component_type : registry.GetEntityComponentTypes(entity))
        {
            if (std::find(handled_component_types.begin(), handled_component_types.end(), component_type) !=
                handled_component_types.end())
                continue;

            const StringView component_name = ECS::GetComponentStableName(component_type);
            throw std::runtime_error(std::format(
                "EntitySerializer::BuildEntityDocument: unhandled component '{}' (type id {}) on entity {} ('{}')",
                component_name.empty() ? StringView("Unknown") : component_name, component_type, entity,
                entity_doc._tag_component._name));
        }
        return entity_doc;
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
