#include "Scene/PrefabSystem.h"

#include "Assets/PrefabAsset.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/2D/Sprite.h"
#include "Render/Material.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Component.h"
#include "Scene/EntitySerializer.h"
#include <cmath>

namespace Ailu::SceneManagement
{
    namespace
    {
        bool HasIdentitySceneRoot(const Scene &scene)
        {
            const auto *transform = scene.GetRegister().GetComponent<ECS::TransformComponent>(scene.SceneRoot());
            if (!transform)
            {
                return false;
            }
            const auto &position = transform->GetLocalPosition();
            const auto &rotation = transform->GetLocalRotation();
            const double norm = double(rotation.x) * rotation.x + double(rotation.y) * rotation.y +
                                double(rotation.z) * rotation.z + double(rotation.w) * rotation.w;
            return SqrMagnitude(position) < 1.0e-12f && std::isfinite(norm) && std::abs(norm - 1.0) <= 1.0e-5 &&
                   std::abs(rotation.w) / std::sqrt(norm) > 1.0 - 1.0e-12 && transform->GetLocalScale() == Vector3f(1);
        }

        // Only persistent physics fields participate in Prefab overrides; preserve live velocity/force on refresh.
        template<typename T, typename Predicate>
        bool CopyPhysicsProperties(T &target, const T &source, Predicate copy)
        {
            bool copied = false;
            auto field = [&](StringView name, auto member)
            {
                if (copy(name)) { target.*member = source.*member; copied = true; }
            };
            if constexpr (std::is_same_v<T, ECS::CRigidBody>)
            {
                field("_mass", &T::_mass);
                field("_motion", &T::_motion);
                field("_gravity_scale", &T::_gravity_scale);
                field("_allow_sleeping", &T::_allow_sleeping);
                field("_continuous", &T::_continuous);
            }
            else if constexpr (std::is_same_v<T, ECS::CCharacterController3D>)
            {
                field("_radius", &T::_radius);
                field("_cylinder_half_height", &T::_cylinder_half_height);
                field("_center", &T::_center);
                field("_step_height", &T::_step_height);
                field("_max_slope_degrees", &T::_max_slope_degrees);
                field("_gravity", &T::_gravity);
                field("_max_speed", &T::_max_speed);
                field("_jump_speed", &T::_jump_speed);
                field("_layer", &T::_layer);
                field("_mask", &T::_mask);
            }
            else
            {
                field("_type", &T::_type);
                field("_is_trigger", &T::_is_trigger);
                field("_center", &T::_center);
                field("_param", &T::_param);
                field("_friction", &T::_friction);
                field("_restitution", &T::_restitution);
                field("_layer", &T::_layer);
                field("_mask", &T::_mask);
            }
            return copied;
        }

        bool IsPrefabComponentPresent(const SceneEntityDocument &entity_doc, StringView component_name)
        {
            if (component_name == ECS::ScriptComponent::StaticTypeName()) return entity_doc._has_script_component;
            if (component_name == ECS::StaticMeshComponent::StaticTypeName()) return entity_doc._has_static_mesh_component;
            if (component_name == ECS::CSkeletonMesh::StaticTypeName()) return entity_doc._has_skeleton_mesh_component;
            if (component_name == ECS::LightComponent::StaticTypeName()) return entity_doc._has_light_component;
            if (component_name == ECS::CCamera::StaticTypeName()) return entity_doc._has_camera_component;
            if (component_name == ECS::PostprocessVolumeComponent::StaticTypeName()) return entity_doc._has_postprocess_volume_component;
            if (component_name == ECS::CLightProbe::StaticTypeName()) return entity_doc._has_lightprobe_component;
            if (component_name == ECS::LocalFogVolumeComponent::StaticTypeName())
                return entity_doc._has_local_fog_volume_component;
            if (component_name == ECS::DDGIVolumeComponent::StaticTypeName()) return entity_doc._has_ddgi_volume_component;
            if (component_name == ECS::SurfelGIComponent::StaticTypeName()) return entity_doc._has_surfel_gi_component;
            if (component_name == ECS::EnvironmentComponent::StaticTypeName()) return entity_doc._has_environment_component;
            if (component_name == ECS::CCharacterController3D::StaticTypeName())
            {
                return entity_doc._has_character_controller_3d_component;
            }
            if (component_name == ECS::CRigidBody::StaticTypeName()) return entity_doc._has_rigidbody_component;
            if (component_name == ECS::CCollider::StaticTypeName()) return entity_doc._has_collider_component;
            if (component_name == ECS::RigidBody2DComponent::StaticTypeName()) return entity_doc._has_rigidbody_2d_component;
            if (component_name == ECS::Collider2DComponent::StaticTypeName()) return entity_doc._has_collider_2d_component;
            if (component_name == ECS::CVXGI::StaticTypeName()) return entity_doc._has_vxgi_component;
            if (component_name == ECS::SpriteRendererComponent::StaticTypeName()) return entity_doc._has_sprite_renderer_component;
            if (component_name == ECS::VfxComponent::StaticTypeName()) return entity_doc._has_vfx_component;
            return true;
        }

        bool IsComponentDisabled(const SceneEntityDocument &entity_doc, StringView component_name)
        {
            return std::find(entity_doc._disabled_components.begin(), entity_doc._disabled_components.end(), component_name) !=
                   entity_doc._disabled_components.end();
        }

        PrefabInstance *FindPrefabInstance(Scene &scene, ECS::Entity entity)
        {
            for (ECS::Entity current = entity; current != ECS::kInvalidEntity;)
            {
                const Guid *guid = scene.FindEntityGuid(current);
                if (guid == nullptr)
                    return nullptr;
                for (PrefabInstance &instance : scene.MutablePrefabInstances())
                    if (instance._root_entity == *guid)
                        return &instance;
                const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(current);
                current = hierarchy != nullptr ? hierarchy->_parent : ECS::kInvalidEntity;
            }
            return nullptr;
        }

        const PrefabEntityDocument *FindPrefabEntity(const PrefabAssetDocument &prefab, const Guid &prefab_guid)
        {
            const auto it = std::find_if(prefab._entities.begin(), prefab._entities.end(),
                                         [&prefab_guid](const PrefabEntityDocument &entity) { return entity._guid == prefab_guid; });
            return it != prefab._entities.end() ? &*it : nullptr;
        }

        ECS::Entity FindInstanceEntity(Scene &scene, ECS::Entity root_entity, const Guid &prefab_guid)
        {
            Vector<ECS::Entity> pending{root_entity};
            for (size_t index = 0u; index < pending.size(); ++index)
            {
                const ECS::Entity entity = pending[index];
                const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
                if (tag != nullptr && tag->_prefab_entity == prefab_guid)
                    return entity;
                const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
                if (hierarchy == nullptr)
                    continue;
                for (ECS::Entity child = hierarchy->_first_child; child != ECS::kInvalidEntity;)
                {
                    const auto *child_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(child);
                    pending.emplace_back(child);
                    child = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
                }
            }
            return ECS::kInvalidEntity;
        }

        bool IsSameOverride(const PrefabOverride &override, const Guid &prefab_entity, StringView component, StringView property)
        {
            return override._prefab_entity == prefab_entity && override._component == component && override._property == property;
        }

        void SetDocumentComponentEnabled(SceneEntityDocument &document, StringView name, bool enabled)
        {
            std::erase_if(document._disabled_components, [name](const String &item) { return item == name; });
            if (!enabled)
            {
                document._disabled_components.emplace_back(name);
            }
        }

        // Project only persistent fields using the same copy/override policy as Refresh/Revert, before any live mutation.
        template<typename CopyProperty, typename CopyWhole>
        bool ValidateCharacterPrefabCandidate(Scene &scene, ECS::Entity entity, const SceneEntityDocument &incoming,
                                              bool allow_add, CopyProperty copy_property, CopyWhole copy_whole)
        {
            auto &registry = scene.GetRegister();
            if (!incoming._has_character_controller_3d_component && !registry.HasComponent<ECS::CCharacterController3D>(entity))
            {
                return true;
            }
            auto candidate = EntitySerializer::BuildEntityDocument(scene, entity);
            const auto merge = [&]<typename T, typename Document>(bool incoming_has, const Document &source_document,
                                                                  bool &has, Document &target_document, StringView wire_name)
            {
                if (!incoming_has || (!allow_add && !has))
                {
                    return true;
                }
                const T *current = registry.GetComponent<T>(entity);
                T value = current ? *current : T{};
                T source;
                if (!source_document.ApplyTo(source))
                {
                    return false;
                }
                CopyPhysicsProperties(value, source, [&](StringView property) { return copy_property(T::StaticTypeName(), property); });
                has = true;
                target_document.CaptureFrom(value);
                if (copy_property(T::StaticTypeName(), "_enabled"))
                {
                    SetDocumentComponentEnabled(candidate, wire_name, !IsComponentDisabled(incoming, wire_name));
                }
                return true;
            };
            if (!merge.template operator()<ECS::CCharacterController3D>(incoming._has_character_controller_3d_component,
                    incoming._character_controller_3d_component, candidate._has_character_controller_3d_component,
                    candidate._character_controller_3d_component, "CCharacterController3D") ||
                !merge.template operator()<ECS::CRigidBody>(incoming._has_rigidbody_component, incoming._rigidbody_component,
                    candidate._has_rigidbody_component, candidate._rigidbody_component, "CRigidBody") ||
                !merge.template operator()<ECS::CCollider>(incoming._has_collider_component, incoming._collider_component,
                    candidate._has_collider_component, candidate._collider_component, "CCollider"))
            {
                return false;
            }
            // Generic refresh copies whole 2D components unless overridden; its missing-component path always adds them.
            if (allow_add && incoming._has_rigidbody_2d_component &&
                (!candidate._has_rigidbody_2d_component || copy_whole(ECS::RigidBody2DComponent::StaticTypeName())))
            {
                candidate._has_rigidbody_2d_component = true;
                candidate._rigidbody_2d_component = incoming._rigidbody_2d_component;
                SetDocumentComponentEnabled(candidate, "RigidBody2DComponent", !IsComponentDisabled(incoming, "RigidBody2DComponent"));
            }
            if (allow_add && incoming._has_collider_2d_component &&
                (!candidate._has_collider_2d_component || copy_whole(ECS::Collider2DComponent::StaticTypeName())))
            {
                candidate._has_collider_2d_component = true;
                candidate._collider_2d_component = incoming._collider_2d_component;
                SetDocumentComponentEnabled(candidate, "Collider2DComponent", !IsComponentDisabled(incoming, "Collider2DComponent"));
            }
            if (incoming._has_transform_component)
            {
                constexpr auto type = ECS::TransformComponent::StaticTypeName();
                if (allow_add && copy_whole(type))
                {
                    candidate._has_transform_component = true;
                    SetDocumentComponentEnabled(candidate, "TransformComponent", !IsComponentDisabled(incoming, "TransformComponent"));
                }
                if (copy_property(type, "_local_transform._position"))
                {
                    candidate._transform_component._position = incoming._transform_component._position;
                }
                if (copy_property(type, "_local_transform._rotation"))
                {
                    candidate._transform_component._rotation = incoming._transform_component._rotation;
                }
                if (copy_property(type, "_local_transform._scale"))
                {
                    candidate._transform_component._scale = incoming._transform_component._scale;
                }
            }
            const auto *hierarchy = registry.GetComponent<ECS::CHierarchy>(entity);
            const bool supported_parent = !hierarchy || hierarchy->_parent == ECS::kInvalidEntity ||
                                          (hierarchy->_parent == scene.SceneRoot() && HasIdentitySceneRoot(scene));
            return ValidateScenePhysics3DDocument(candidate, supported_parent, scene.IsEntityEnabled(entity));
        }
    }

    Ref<PrefabAssetDocument> PrefabSystem::CreatePrefabDocument(const Scene &scene, ECS::Entity root_entity)
    {
        auto prefab = MakeRef<PrefabAssetDocument>();
        if (!EntitySerializer::SerializeSubtree(scene, root_entity, *prefab))
            return nullptr;
        return prefab;
    }

    bool PrefabSystem::UpdatePrefabDocument(const Scene &scene, ECS::Entity root_entity, PrefabAssetDocument &prefab)
    {
        auto updated = CreatePrefabDocument(scene, root_entity);
        if (updated == nullptr || updated->_entities.empty())
            return false;

        Vector<ECS::Entity> runtime_entities;
        Vector<ECS::Entity> pending{root_entity};
        for (size_t index = 0u; index < pending.size(); ++index)
        {
            const ECS::Entity entity = pending[index];
            runtime_entities.emplace_back(entity);
            const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
            if (hierarchy == nullptr)
                continue;
            for (ECS::Entity child = hierarchy->_first_child; child != ECS::kInvalidEntity;)
            {
                pending.emplace_back(child);
                const auto *child_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(child);
                child = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
            }
        }
        if (runtime_entities.size() != updated->_entities.size())
            return false;

        HashMap<Guid, Guid, GuidHasher> guid_remap;
        std::unordered_set<Guid, GuidHasher> used_guids;
        guid_remap.reserve(updated->_entities.size());
        for (u32 index = 0u; index < updated->_entities.size(); ++index)
        {
            const Guid generated_guid = updated->_entities[index]._guid;
            Guid stable_guid = generated_guid;
            const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(runtime_entities[index]);
            if (tag != nullptr && !tag->_prefab_entity.IsEmpty() && !used_guids.contains(tag->_prefab_entity))
                stable_guid = tag->_prefab_entity;
            used_guids.insert(stable_guid);
            guid_remap.emplace(generated_guid, stable_guid);
        }

        for (PrefabEntityDocument &entity : updated->_entities)
        {
            const Guid old_guid = entity._guid;
            entity._guid = guid_remap.at(old_guid);
            entity._entity._entity_guid = entity._guid;
            if (!entity._parent.IsEmpty())
                entity._parent = guid_remap.at(entity._parent);
            if (entity._entity._has_hierarchy_component && !entity._entity._hierarchy_component._parent_guid.IsEmpty())
                entity._entity._hierarchy_component._parent_guid = guid_remap.at(entity._entity._hierarchy_component._parent_guid);
        }
        updated->_root = guid_remap.at(updated->_root);
        prefab._root = updated->_root;
        prefab._entities = std::move(updated->_entities);
        return true;
    }

    PrefabInstantiateResult PrefabSystem::Instantiate(Scene &scene, const PrefabAssetDocument &prefab)
    {
        PrefabInstantiateResult result;
        if (prefab._root.IsEmpty() || prefab._entities.empty())
            return result;

        if (!ValidatePrefabPhysics3DHierarchy(prefab, HasIdentitySceneRoot(scene), scene.IsEntityEnabled(scene.SceneRoot())))
        {
            return {};
        }
        auto &registry = scene.GetRegister();
        HashMap<Guid, ECS::Entity, GuidHasher> entity_map;
        entity_map.reserve(prefab._entities.size());
        for (const PrefabEntityDocument &prefab_entity : prefab._entities)
        {
            if (prefab_entity._guid.IsEmpty() || entity_map.contains(prefab_entity._guid))
                return {};
            ECS::Entity entity = scene.AddObject(prefab_entity._name);
            auto *tag = registry.GetComponent<ECS::TagComponent>(entity);
            tag->_name = prefab_entity._entity._tag_component._name.empty() ? prefab_entity._name : prefab_entity._entity._tag_component._name;
            tag->_tag = prefab_entity._entity._tag_component._tag;
            tag->_layer_mask = prefab_entity._entity._tag_component._layer_mask;
            tag->_prefab_entity = prefab_entity._guid;
            entity_map.emplace(prefab_entity._guid, entity);
        }

        auto is_component_disabled = [](const SceneEntityDocument &entity_doc, StringView component_name)
        {
            return std::find(entity_doc._disabled_components.begin(), entity_doc._disabled_components.end(), component_name) !=
                   entity_doc._disabled_components.end();
        };
        auto load_materials = [](const Vector<String> &material_guids, Mesh *mesh, Vector<Ref<Material>> &materials)
        {
            materials.clear();
            materials.reserve(material_guids.size());
            for (u32 index = 0u; index < material_guids.size(); ++index)
            {
                Ref<Material> material;
                if (!material_guids[index].empty())
                {
                    const Guid material_guid(material_guids[index]);
                    ResourceMgr::Get().Load<Material>(material_guid);
                    material = ResourceMgr::Get().GetRef<Material>(material_guid);
                }
                if (material == nullptr && mesh != nullptr)
                    material = ResourceMgr::Get().GetEmbeddedMaterial(mesh, static_cast<u16>(index));
                if (material != nullptr)
                    materials.emplace_back(std::move(material));
            }
        };

        for (const PrefabEntityDocument &prefab_entity : prefab._entities)
        {
            const ECS::Entity entity = entity_map.at(prefab_entity._guid);
            const SceneEntityDocument &entity_doc = prefab_entity._entity;
            if (entity_doc._has_transform_component)
            {
                auto *component = registry.GetComponent<ECS::TransformComponent>(entity);
                component->SetLocalPosition(entity_doc._transform_component._position);
                component->SetLocalRotation(entity_doc._transform_component._rotation);
                component->SetLocalScale(entity_doc._transform_component._scale);
            }
            if (entity_doc._has_script_component)
            {
                auto &component = registry.AddComponent<ECS::ScriptComponent>(entity);
                component._script_asset = entity_doc._script_component._script_asset;
                component._properties = entity_doc._script_component._properties;
                registry.SetComponentEnabled<ECS::ScriptComponent>(entity, !IsComponentDisabled(entity_doc, "ScriptComponent"));
            }
            if (entity_doc._has_static_mesh_component)
            {
                auto &component = registry.AddComponent<ECS::StaticMeshComponent>(entity);
                component._mesh_guid = entity_doc._static_mesh_component._mesh_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._static_mesh_component._mesh_guid);
                for (const String &guid : entity_doc._static_mesh_component._material_guids)
                    component._material_guids.emplace_back(guid.empty() ? Guid::EmptyGuid() : Guid(guid));
                if (!entity_doc._static_mesh_component._mesh_guid.empty())
                {
                    const Guid mesh_guid(entity_doc._static_mesh_component._mesh_guid);
                    ResourceMgr::Get().Load<Mesh>(mesh_guid);
                    component._p_mesh = ResourceMgr::Get().GetRef<Mesh>(mesh_guid);
                    if (component._p_mesh != nullptr)
                        component._transformed_aabbs.resize(component._p_mesh->SubmeshCount() + 1u);
                }
                load_materials(entity_doc._static_mesh_component._material_guids, component._p_mesh.get(), component._p_mats);
                registry.SetComponentEnabled<ECS::StaticMeshComponent>(entity,
                                                                        !is_component_disabled(entity_doc, "StaticMeshComponent"));
            }
            if (entity_doc._has_light_component)
            {
                auto &component = registry.AddComponent<ECS::LightComponent>(entity);
                entity_doc._light_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::LightComponent>(entity, !is_component_disabled(entity_doc, "LightComponent"));
            }
            if (entity_doc._has_camera_component)
            {
                auto &component = registry.AddComponent<ECS::CCamera>(entity);
                entity_doc._camera_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::CCamera>(entity, !is_component_disabled(entity_doc, "CCamera"));
            }
            if (entity_doc._has_postprocess_volume_component)
            {
                auto &component = registry.AddComponent<ECS::PostprocessVolumeComponent>(entity);
                entity_doc._postprocess_volume_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::PostprocessVolumeComponent>(entity, !IsComponentDisabled(entity_doc, "PostprocessVolumeComponent"));
            }
            if (entity_doc._has_skeleton_mesh_component)
            {
                auto &component = registry.AddComponent<ECS::CSkeletonMesh>(entity);
                entity_doc._skeleton_mesh_component.ApplyTo(component, ResourceMgr::TryGet());
                registry.SetComponentEnabled<ECS::CSkeletonMesh>(entity, !IsComponentDisabled(entity_doc, "CSkeletonMesh"));
            }
            if (entity_doc._has_lightprobe_component)
            {
                auto &component = registry.AddComponent<ECS::CLightProbe>(entity);
                component._size = entity_doc._lightprobe_component._size;
                component._is_update_every_tick = entity_doc._lightprobe_component._is_update_every_tick;
                component._is_dirty = true;
                registry.SetComponentEnabled<ECS::CLightProbe>(entity, !is_component_disabled(entity_doc, "CLightProbe"));
            }
            if (entity_doc._has_light_probe_group_component)
            {
                auto &component = registry.AddComponent<ECS::CLightProbeGroup>(entity);
                const auto &document = entity_doc._light_probe_group_component;
                component._probe_count = document._probe_count;
                component._size = document._size;
                component._baked_data = document._baked_data_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._baked_data_guid);
                component._draw_probes = document._draw_probes;
                registry.SetComponentEnabled<ECS::CLightProbeGroup>(
                    entity, !is_component_disabled(entity_doc, "CLightProbeGroup"));
            }
            if (entity_doc._has_local_fog_volume_component)
            {
                registry.AddComponent<ECS::LocalFogVolumeComponent>(entity) = entity_doc._local_fog_volume_component;
                registry.SetComponentEnabled<ECS::LocalFogVolumeComponent>(
                    entity, !is_component_disabled(entity_doc, "LocalFogVolumeComponent"));
            }
            if (entity_doc._has_ddgi_volume_component)
            {
                auto &component = registry.AddComponent<ECS::DDGIVolumeComponent>(entity);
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
                registry.SetComponentEnabled<ECS::DDGIVolumeComponent>(
                    entity, !is_component_disabled(entity_doc, "DDGIVolumeComponent"));
            }
            if (entity_doc._has_surfel_gi_component)
            {
                auto &component = registry.AddComponent<ECS::SurfelGIComponent>(entity);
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
                registry.SetComponentEnabled<ECS::SurfelGIComponent>(
                    entity, !is_component_disabled(entity_doc, "SurfelGIComponent"));
            }
            if (entity_doc._has_environment_component)
            {
                auto &component = registry.AddComponent<ECS::EnvironmentComponent>(entity);
                const auto &document = entity_doc._environment_component;
                component._source = document._source;
                component._texture = document._texture_guid.empty() ? Guid::EmptyGuid() : Guid(document._texture_guid);
                component._background_texture = document._background_texture_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._background_texture_guid);
                component._procedural_sky._sky_color = document._sky_color;
                component._procedural_sky._ground_color = document._ground_color;
                component._intensity = document._intensity;
                component._rotation = document._rotation;
                component._render_sky = document._render_sky;
                component._enable_ibl = document._enable_ibl;
                registry.SetComponentEnabled<ECS::EnvironmentComponent>(entity,
                                                                         !is_component_disabled(entity_doc, "EnvironmentComponent"));
            }
            if (entity_doc._has_character_controller_3d_component)
            {
                auto &component = registry.AddComponent<ECS::CCharacterController3D>(entity);
                entity_doc._character_controller_3d_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::CCharacterController3D>(entity, !IsComponentDisabled(entity_doc, "CCharacterController3D"));
            }
            if (entity_doc._has_rigidbody_component)
            {
                auto &component = registry.AddComponent<ECS::CRigidBody>(entity);
                entity_doc._rigidbody_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::CRigidBody>(entity, !IsComponentDisabled(entity_doc, "CRigidBody"));
            }
            if (entity_doc._has_collider_component)
            {
                auto &component = registry.AddComponent<ECS::CCollider>(entity);
                entity_doc._collider_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::CCollider>(entity, !IsComponentDisabled(entity_doc, "CCollider"));
            }
            if (entity_doc._has_rigidbody_2d_component)
            {
                auto &component = registry.AddComponent<ECS::RigidBody2DComponent>(entity);
                const auto &document = entity_doc._rigidbody_2d_component;
                component._type = document._type;
                component._gravity_scale = document._gravity_scale;
                component._linear_damping = document._linear_damping;
                component._angular_damping = document._angular_damping;
                component._fixed_rotation = document._fixed_rotation;
                component._continuous = document._continuous;
                component._allow_sleep = document._allow_sleep;
                registry.SetComponentEnabled<ECS::RigidBody2DComponent>(entity,
                                                                         !IsComponentDisabled(entity_doc, "RigidBody2DComponent"));
            }
            if (entity_doc._has_collider_2d_component)
            {
                auto &component = registry.AddComponent<ECS::Collider2DComponent>(entity);
                component._preset = entity_doc._collider_2d_component._preset;
                component._collision_profile = entity_doc._collider_2d_component._collision_profile;
                component._shapes = entity_doc._collider_2d_component._shapes;
                registry.SetComponentEnabled<ECS::Collider2DComponent>(entity,
                                                                         !IsComponentDisabled(entity_doc, "Collider2DComponent"));
            }
            if (entity_doc._has_animator_component)
            {
                auto &component = registry.AddComponent<ECS::AnimatorComponent>(entity);
                if (!entity_doc._animator_component._controller_guid.empty())
                    component._controller = Guid(entity_doc._animator_component._controller_guid);
                if (!entity_doc._animator_component._clip_guid.empty())
                    component._clip = Guid(entity_doc._animator_component._clip_guid);
                component._speed = entity_doc._animator_component._speed;
                component._play_on_awake = entity_doc._animator_component._play_on_awake;
                component._root_motion_mode = DeserializeRootMotionMode(entity_doc._animator_component._root_motion_mode);
                registry.SetComponentEnabled<ECS::AnimatorComponent>(entity,
                                                                       !is_component_disabled(entity_doc, "AnimatorComponent"));
            }
            if (entity_doc._has_vxgi_component)
            {
                auto &component = registry.AddComponent<ECS::CVXGI>(entity);
                component._grid_num = entity_doc._vxgi_component._grid_num;
                component._distance = entity_doc._vxgi_component._distance;
                registry.SetComponentEnabled<ECS::CVXGI>(entity, !is_component_disabled(entity_doc, "CVXGI"));
            }
            if (entity_doc._has_vfx_component)
            {
                auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
                const SceneVfxComponentDocument &document = entity_doc._vfx_component;
                component._asset_guid = document._asset_guid.empty() ? Guid::EmptyGuid() : Guid(document._asset_guid);
                component._seed_override = document._seed_override;
                component._has_seed_override = document._has_seed_override;
                component._play_on_awake = document._play_on_awake;
                component._playback_speed = document._playback_speed;
                component._auto_destroy = document._auto_destroy;
                component._visible = document._visible;
                registry.SetComponentEnabled<ECS::VfxComponent>(entity, !IsComponentDisabled(entity_doc, "VfxComponent"));
            }
            if (entity_doc._has_sprite_renderer_component)
            {
                auto &component = registry.AddComponent<ECS::SpriteRendererComponent>(entity);
                component._sprite_guid = entity_doc._sprite_renderer_component._sprite_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._sprite_guid);
                component._material_guid = entity_doc._sprite_renderer_component._material_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._material_guid);
                if (!entity_doc._sprite_renderer_component._sprite_guid.empty())
                {
                    const Guid sprite_guid(entity_doc._sprite_renderer_component._sprite_guid);
                    ResourceMgr::Get().Load<Render::Sprite>(sprite_guid);
                    component._sprite = ResourceMgr::Get().Get<Render::Sprite>(sprite_guid);
                }
                if (!entity_doc._sprite_renderer_component._material_guid.empty())
                {
                    const Guid material_guid(entity_doc._sprite_renderer_component._material_guid);
                    ResourceMgr::Get().Load<Material>(material_guid);
                    component._material = ResourceMgr::Get().GetRef<Material>(material_guid);
                }
                const Vector4f &color = entity_doc._sprite_renderer_component._color;
                component._color = Color(color.x, color.y, color.z, color.w);
                component._sorting_layer = static_cast<i16>(entity_doc._sprite_renderer_component._sorting_layer);
                component._order_in_layer = entity_doc._sprite_renderer_component._order_in_layer;
                component._blend_mode = static_cast<Render::ESpriteBlendMode>(entity_doc._sprite_renderer_component._blend_mode);
                component._flip_x = entity_doc._sprite_renderer_component._flip_x;
                component._flip_y = entity_doc._sprite_renderer_component._flip_y;
                component._visible = entity_doc._sprite_renderer_component._visible;
                registry.SetComponentEnabled<ECS::SpriteRendererComponent>(entity,
                                                                           !is_component_disabled(entity_doc, "SpriteRendererComponent"));
            }
        }

        for (const PrefabEntityDocument &prefab_entity : prefab._entities)
        {
            const auto parent_it = entity_map.find(prefab_entity._parent);
            if (parent_it != entity_map.end())
                scene.Reparent(entity_map.at(prefab_entity._guid), parent_it->second, false);
            if (!prefab_entity._enabled)
                scene.SetEntityEnabled(entity_map.at(prefab_entity._guid), false);
        }

        const auto root_it = entity_map.find(prefab._root);
        if (root_it == entity_map.end())
            return {};
        result._root = root_it->second;
        const Guid prefab_asset_guid(prefab._header._guid);
        PrefabInstance &instance = scene.MutablePrefabInstances().emplace_back();
        instance._prefab_asset = prefab_asset_guid;
        instance._root_entity = scene.GetEntityGuid(result._root);
        scene.MarkStructureChanged();
        return result;
    }

    bool PrefabSystem::RecordPropertyOverride(Scene &scene, ECS::Entity entity, StringView component, StringView property)
    {
        const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
        if (tag == nullptr || tag->_prefab_entity.IsEmpty())
            return false;
        PrefabInstance *instance = FindPrefabInstance(scene, entity);
        if (instance == nullptr)
            return false;
        const auto existing = std::find_if(instance->_overrides.begin(), instance->_overrides.end(),
                                           [tag, component, property](const PrefabOverride &override)
                                           { return IsSameOverride(override, tag->_prefab_entity, component, property); });
        if (existing == instance->_overrides.end())
        {
            PrefabOverride &override = instance->_overrides.emplace_back();
            override._prefab_entity = tag->_prefab_entity;
            override._component = String(component);
            override._property = String(property);
        }
        scene.MarkEdited();
        return true;
    }

    bool PrefabSystem::RevertProperty(Scene &scene, ECS::Entity entity, const PrefabAssetDocument &prefab,
                                      StringView component, StringView property)
    {
        auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
        if (tag == nullptr || tag->_prefab_entity.IsEmpty())
            return false;
        PrefabInstance *instance = FindPrefabInstance(scene, entity);
        const PrefabEntityDocument *prefab_entity = FindPrefabEntity(prefab, tag->_prefab_entity);
        if (instance == nullptr || prefab_entity == nullptr)
            return false;

        const SceneEntityDocument &entity_doc = prefab_entity->_entity;
        if (!ValidateCharacterPrefabCandidate(scene, entity, entity_doc, false,
            [component, property](StringView type, StringView field)
            {
                return component == type && (property == field ||
                    (type == ECS::TransformComponent::StaticTypeName() && property == "_local_transform"));
            }, [](StringView) { return false; }))
        {
            return false;
        }
        bool reverted = false;
        if (component == ECS::CCharacterController3D::StaticTypeName() && entity_doc._has_character_controller_3d_component)
        {
            auto *target = scene.GetRegister().GetComponent<ECS::CCharacterController3D>(entity);
            ECS::CCharacterController3D source;
            if (target == nullptr || !entity_doc._character_controller_3d_component.ApplyTo(source))
            {
                return false;
            }
            reverted = CopyPhysicsProperties(*target, source, [&](StringView name) { return name == property; });
            if (property == "_enabled")
            {
                scene.GetRegister().SetComponentEnabled<ECS::CCharacterController3D>(entity, !IsComponentDisabled(entity_doc, "CCharacterController3D"));
                reverted = true;
            }
        }
        else if (component == ECS::CRigidBody::StaticTypeName() && entity_doc._has_rigidbody_component)
        {
            auto *target = scene.GetRegister().GetComponent<ECS::CRigidBody>(entity);
            ECS::CRigidBody source;
            if (!target || !entity_doc._rigidbody_component.ApplyTo(source)) return false;
            reverted = CopyPhysicsProperties(*target, source, [&](StringView name) { return name == property; });
            if (property == "_enabled")
            {
                scene.GetRegister().SetComponentEnabled<ECS::CRigidBody>(entity, !IsComponentDisabled(entity_doc, "CRigidBody"));
                reverted = true;
            }
        }
        else if (component == ECS::CCollider::StaticTypeName() && entity_doc._has_collider_component)
        {
            auto *target = scene.GetRegister().GetComponent<ECS::CCollider>(entity);
            ECS::CCollider source;
            if (!target || !entity_doc._collider_component.ApplyTo(source)) return false;
            reverted = CopyPhysicsProperties(*target, source, [&](StringView name) { return name == property; });
            if (property == "_enabled")
            {
                scene.GetRegister().SetComponentEnabled<ECS::CCollider>(entity, !IsComponentDisabled(entity_doc, "CCollider"));
                reverted = true;
            }
        }
        else if (component == ECS::TagComponent::StaticTypeName())
        {
            if (property == "_name")
            {
                tag->_name = entity_doc._tag_component._name;
                reverted = true;
            }
            else if (property == "_tag")
            {
                tag->_tag = entity_doc._tag_component._tag;
                reverted = true;
            }
            else if (property == "_layer_mask")
            {
                tag->_layer_mask = entity_doc._tag_component._layer_mask;
                reverted = true;
            }
        }
        else if (component == ECS::TransformComponent::StaticTypeName() && entity_doc._has_transform_component)
        {
            auto *transform = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity);
            if (transform == nullptr)
                return false;
            if (property == "_local_transform" || property == "_local_transform._position")
            {
                transform->SetLocalPosition(entity_doc._transform_component._position);
                reverted = true;
            }
            if (property == "_local_transform" || property == "_local_transform._rotation")
            {
                transform->SetLocalRotation(entity_doc._transform_component._rotation);
                reverted = true;
            }
            if (property == "_local_transform" || property == "_local_transform._scale")
            {
                transform->SetLocalScale(entity_doc._transform_component._scale);
                reverted = true;
            }
        }
        else if (component == ECS::LocalFogVolumeComponent::StaticTypeName() &&
                 entity_doc._has_local_fog_volume_component)
        {
            auto *volume = scene.GetRegister().GetComponent<ECS::LocalFogVolumeComponent>(entity);
            if (volume == nullptr)
                return false;
            if (property == "_enabled")
            {
                volume->_enabled = entity_doc._local_fog_volume_component._enabled;
                reverted = true;
            }
            if (property == "_shape")
            {
                volume->_shape = entity_doc._local_fog_volume_component._shape;
                reverted = true;
            }
            if (property == "_density")
            {
                volume->_density = entity_doc._local_fog_volume_component._density;
                reverted = true;
            }
            if (property == "_scattering_albedo")
            {
                volume->_scattering_albedo = entity_doc._local_fog_volume_component._scattering_albedo;
                reverted = true;
            }
            if (property == "_edge_fade")
            {
                volume->_edge_fade = entity_doc._local_fog_volume_component._edge_fade;
                reverted = true;
            }
        }
        else if (component == ECS::LightComponent::StaticTypeName() && entity_doc._has_light_component)
        {
            auto *light = scene.GetRegister().GetComponent<ECS::LightComponent>(entity);
            if (light == nullptr)
                return false;
            if (property == "_light")
            {
                entity_doc._light_component.ApplyLightTo(*light);
                reverted = true;
            }
            else if (property == "_shadow")
            {
                light->_shadow._is_cast_shadow = entity_doc._light_component._shadow._is_cast_shadow;
                light->_shadow._constant_bias = entity_doc._light_component._shadow._constant_bias;
                light->_shadow._slope_bias = entity_doc._light_component._shadow._slope_bias;
                reverted = true;
            }
            else if (property == "_type" && !entity_doc._light_component._type.empty())
            {
                if (const Enum *enum_type = StaticEnum<ECS::ELightType>())
                {
                    const i32 index = enum_type->GetIndexByName(entity_doc._light_component._type);
                    if (index != -1)
                    {
                        light->_type = static_cast<ECS::ELightType>(index);
                        reverted = true;
                    }
                }
            }
        }
        if (!reverted)
            return false;

        instance->_overrides.erase(std::remove_if(instance->_overrides.begin(), instance->_overrides.end(),
                                                  [tag, component, property](const PrefabOverride &override)
                                                  { return IsSameOverride(override, tag->_prefab_entity, component, property); }),
                                  instance->_overrides.end());
        scene.MarkEdited();
        return true;
    }

    bool PrefabSystem::RevertAll(Scene &scene, ECS::Entity root_entity, const PrefabAssetDocument &prefab)
    {
        PrefabInstance *instance = FindPrefabInstance(scene, root_entity);
        if (instance == nullptr)
            return false;
        const Vector<PrefabOverride> overrides = instance->_overrides;
        bool reverted = false;
        for (const PrefabOverride &override : overrides)
        {
            const ECS::Entity entity = FindInstanceEntity(scene, root_entity, override._prefab_entity);
            if (entity != ECS::kInvalidEntity)
                reverted |= RevertProperty(scene, entity, prefab, override._component, override._property);
        }
        return reverted;
    }

    bool PrefabSystem::Refresh(Scene &scene, ECS::Entity entity)
    {
        PrefabInstance *instance = FindPrefabInstance(scene, entity);
        if (instance == nullptr || instance->_prefab_asset.IsEmpty())
            return false;

        const ECS::Entity root_entity = scene.FindEntity(instance->_root_entity);
        if (root_entity == ECS::kInvalidEntity)
            return false;

        ResourceMgr::Get().Load<PrefabAssetDocument>(instance->_prefab_asset);
        const Ref<PrefabAssetDocument> prefab = ResourceMgr::Get().GetRef<PrefabAssetDocument>(instance->_prefab_asset);
        return prefab != nullptr && Refresh(scene, root_entity, *prefab);
    }

    bool PrefabSystem::Refresh(Scene &scene, ECS::Entity root_entity, const PrefabAssetDocument &prefab)
    {
        PrefabInstance *instance = FindPrefabInstance(scene, root_entity);
        if (instance == nullptr)
            return false;
        const Guid prefab_asset_guid(prefab._header._guid);
        if (!instance->_prefab_asset.IsEmpty() && !prefab_asset_guid.IsEmpty() && instance->_prefab_asset != prefab_asset_guid)
            return false;

        const auto *root_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(root_entity);
        const bool supported_root = !root_hierarchy || root_hierarchy->_parent == ECS::kInvalidEntity ||
                                    (root_hierarchy->_parent == scene.SceneRoot() && HasIdentitySceneRoot(scene));
        if (!ValidatePrefabPhysics3DHierarchy(prefab, supported_root, scene.IsEntityEnabled(root_entity)))
        {
            return false;
        }
        // Reject an invalid merged instance before spawning/removing temporary entities or changing overrides.
        for (const auto &row : prefab._entities)
        {
            const ECS::Entity entity = FindInstanceEntity(scene, root_entity, row._guid);
            if (entity == ECS::kInvalidEntity)
            {
                continue;
            }
            const auto overridden = [&](StringView component, StringView property)
            {
                return std::any_of(instance->_overrides.begin(), instance->_overrides.end(), [&](const PrefabOverride &item)
                    { return IsSameOverride(item, row._guid, component, property); });
            };
            if (!ValidateCharacterPrefabCandidate(scene, entity, row._entity, true,
                [&](StringView component, StringView property)
                {
                    return !overridden(component, property) &&
                        (component != ECS::TransformComponent::StaticTypeName() || !overridden(component, "_local_transform"));
                }, [&](StringView component)
                {
                    return std::none_of(instance->_overrides.begin(), instance->_overrides.end(), [&](const PrefabOverride &item)
                        { return item._prefab_entity == row._guid && item._component == component; });
                }))
            {
                return false;
            }
        }
        bool refreshed = false;
        std::unordered_set<Guid, GuidHasher> existing_prefab_entities;
        Vector<ECS::Entity> pending{root_entity};
        for (size_t index = 0u; index < pending.size(); ++index)
        {
            const ECS::Entity entity = pending[index];
            if (const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity); tag != nullptr && !tag->_prefab_entity.IsEmpty())
                existing_prefab_entities.emplace(tag->_prefab_entity);
            if (const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity))
                for (ECS::Entity child = hierarchy->_first_child; child != ECS::kInvalidEntity;)
                {
                    const auto *child_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(child);
                    pending.emplace_back(child);
                    child = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
                }
        }
        std::unordered_set<Guid, GuidHasher> prefab_entities;
        for (const PrefabEntityDocument &prefab_entity : prefab._entities)
            prefab_entities.emplace(prefab_entity._guid);
        for (const PrefabEntityDocument &prefab_entity : prefab._entities)
        {
            if (existing_prefab_entities.contains(prefab_entity._guid) ||
                (!prefab_entity._parent.IsEmpty() && !existing_prefab_entities.contains(prefab_entity._parent)))
                continue;
            PrefabAssetDocument subtree_prefab;
            subtree_prefab._header = prefab._header;
            subtree_prefab._root = prefab_entity._guid;
            Vector<Guid> subtree_guids{prefab_entity._guid};
            for (size_t index = 0u; index < subtree_guids.size(); ++index)
                for (const PrefabEntityDocument &candidate : prefab._entities)
                    if (candidate._parent == subtree_guids[index]) subtree_guids.emplace_back(candidate._guid);
            for (const Guid &guid : subtree_guids)
                if (const PrefabEntityDocument *candidate = FindPrefabEntity(prefab, guid)) subtree_prefab._entities.emplace_back(*candidate);
            const PrefabInstantiateResult created = Instantiate(scene, subtree_prefab);
            if (created._root != ECS::kInvalidEntity)
            {
                scene.MutablePrefabInstances().pop_back();
                // Instantiate can reallocate the instance vector; reacquire the original instance afterwards.
                instance = FindPrefabInstance(scene, root_entity);
                if (instance == nullptr)
                    return false;
                if (!prefab_entity._parent.IsEmpty())
                {
                    const ECS::Entity parent = FindInstanceEntity(scene, root_entity, prefab_entity._parent);
                    if (parent != ECS::kInvalidEntity) scene.Reparent(created._root, parent, false);
                }
                existing_prefab_entities.insert(subtree_guids.begin(), subtree_guids.end());
                refreshed = true;
            }
        }
        for (ECS::Entity entity : pending)
        {
            const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
            if (tag == nullptr || tag->_prefab_entity.IsEmpty() || prefab_entities.contains(tag->_prefab_entity)) continue;
            const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
            const bool parent_is_scene_root = hierarchy != nullptr && scene.IsSceneRoot(hierarchy->_parent);
            const auto *parent_tag = hierarchy != nullptr ? scene.GetRegister().GetComponent<ECS::TagComponent>(hierarchy->_parent) : nullptr;
            if (parent_tag == nullptr || parent_is_scene_root || prefab_entities.contains(parent_tag->_prefab_entity))
            {
                scene.RemoveObject(entity);
                refreshed = true;
            }
        }

        for (const PrefabEntityDocument &prefab_entity : prefab._entities)
        {
            const ECS::Entity entity = FindInstanceEntity(scene, root_entity, prefab_entity._guid);
            if (entity == ECS::kInvalidEntity)
                continue;
            const SceneEntityDocument &entity_doc = prefab_entity._entity;
            auto has_override = [&instance, &prefab_entity](StringView component, StringView property)
            {
                return std::any_of(instance->_overrides.begin(), instance->_overrides.end(),
                                   [&prefab_entity, component, property](const PrefabOverride &override)
                                   { return IsSameOverride(override, prefab_entity._guid, component, property); });
            };

            PrefabAssetDocument temporary_prefab;
            temporary_prefab._header = prefab._header;
            temporary_prefab._root = prefab_entity._guid;
            PrefabEntityDocument temporary_entity = prefab_entity;
            temporary_entity._parent = Guid::EmptyGuid();
            temporary_prefab._entities.emplace_back(std::move(temporary_entity));
            const PrefabInstantiateResult temporary_result = Instantiate(scene, temporary_prefab);
            if (temporary_result._root != ECS::kInvalidEntity)
            {
                scene.MutablePrefabInstances().pop_back();
                // Instantiate can reallocate the instance vector; reacquire the original instance afterwards.
                instance = FindPrefabInstance(scene, root_entity);
                if (instance == nullptr)
                    return false;
                const ECS::ComponentTypeId persistent_id_type = ECS::PersistentIdComponent::StaticComponentTypeId();
                const ECS::ComponentTypeId hierarchy_type = ECS::CHierarchy::StaticComponentTypeId();
                const ECS::ComponentTypeId tag_type = ECS::TagComponent::StaticComponentTypeId();
                for (ECS::ComponentTypeId type_id : scene.GetRegister().GetEntityComponentTypes(temporary_result._root))
                {
                    if (type_id == persistent_id_type || type_id == hierarchy_type || type_id == tag_type ||
                        type_id == ECS::CCharacterController3D::StaticComponentTypeId() ||
                        type_id == ECS::CRigidBody::StaticComponentTypeId() || type_id == ECS::CCollider::StaticComponentTypeId())
                        continue;
                    const StringView component_name = ECS::GetComponentStableName(type_id);
                    const bool has_component_override = std::any_of(instance->_overrides.begin(), instance->_overrides.end(),
                                                                     [&prefab_entity, component_name](const PrefabOverride &override)
                                                                     { return override._prefab_entity == prefab_entity._guid &&
                                                                              override._component == component_name; });
                    if (!has_component_override)
                        scene.GetRegister().CopyComponent(temporary_result._root, entity, type_id);
                }
                scene.RemoveObject(temporary_result._root);
                refreshed = true;
            }

            auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
            auto &registry = scene.GetRegister();
            if (entity_doc._has_script_component && registry.GetComponent<ECS::ScriptComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::ScriptComponent>(entity);
                component._script_asset = entity_doc._script_component._script_asset;
                component._properties = entity_doc._script_component._properties;
                registry.SetComponentEnabled<ECS::ScriptComponent>(entity, !IsComponentDisabled(entity_doc, "ScriptComponent"));
                refreshed = true;
            }
            if (entity_doc._has_static_mesh_component && registry.GetComponent<ECS::StaticMeshComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::StaticMeshComponent>(entity);
                component._mesh_guid = entity_doc._static_mesh_component._mesh_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._static_mesh_component._mesh_guid);
                for (const String &guid : entity_doc._static_mesh_component._material_guids)
                    component._material_guids.emplace_back(guid.empty() ? Guid::EmptyGuid() : Guid(guid));
                if (!entity_doc._static_mesh_component._mesh_guid.empty())
                {
                    const Guid mesh_guid(entity_doc._static_mesh_component._mesh_guid);
                    ResourceMgr::Get().Load<Mesh>(mesh_guid);
                    component._p_mesh = ResourceMgr::Get().GetRef<Mesh>(mesh_guid);
                    if (component._p_mesh != nullptr) component._transformed_aabbs.resize(component._p_mesh->SubmeshCount() + 1u);
                }
                for (const String &material_guid_string : entity_doc._static_mesh_component._material_guids)
                {
                    if (material_guid_string.empty()) continue;
                    const Guid material_guid(material_guid_string);
                    ResourceMgr::Get().Load<Material>(material_guid);
                    if (Ref<Material> material = ResourceMgr::Get().GetRef<Material>(material_guid); material != nullptr)
                        component._p_mats.emplace_back(std::move(material));
                }
                registry.SetComponentEnabled<ECS::StaticMeshComponent>(entity, !IsComponentDisabled(entity_doc, "StaticMeshComponent"));
                refreshed = true;
            }
            if (entity_doc._has_light_component && registry.GetComponent<ECS::LightComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::LightComponent>(entity);
                entity_doc._light_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::LightComponent>(entity, !IsComponentDisabled(entity_doc, "LightComponent"));
                refreshed = true;
            }
            if (entity_doc._has_camera_component && registry.GetComponent<ECS::CCamera>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::CCamera>(entity);
                entity_doc._camera_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::CCamera>(entity, !IsComponentDisabled(entity_doc, "CCamera"));
                refreshed = true;
            }
            if (entity_doc._has_postprocess_volume_component && registry.GetComponent<ECS::PostprocessVolumeComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::PostprocessVolumeComponent>(entity);
                entity_doc._postprocess_volume_component.ApplyTo(component);
                registry.SetComponentEnabled<ECS::PostprocessVolumeComponent>(entity, !IsComponentDisabled(entity_doc, "PostprocessVolumeComponent"));
                refreshed = true;
            }
            if (entity_doc._has_skeleton_mesh_component && registry.GetComponent<ECS::CSkeletonMesh>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::CSkeletonMesh>(entity);
                entity_doc._skeleton_mesh_component.ApplyTo(component, ResourceMgr::TryGet());
                registry.SetComponentEnabled<ECS::CSkeletonMesh>(entity, !IsComponentDisabled(entity_doc, "CSkeletonMesh"));
                refreshed = true;
            }
            if (entity_doc._has_lightprobe_component && registry.GetComponent<ECS::CLightProbe>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::CLightProbe>(entity);
                component._size = entity_doc._lightprobe_component._size;
                component._is_update_every_tick = entity_doc._lightprobe_component._is_update_every_tick;
                component._is_dirty = true;
                registry.SetComponentEnabled<ECS::CLightProbe>(entity, !IsComponentDisabled(entity_doc, "CLightProbe"));
                refreshed = true;
            }
            if (entity_doc._has_light_probe_group_component &&
                registry.GetComponent<ECS::CLightProbeGroup>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::CLightProbeGroup>(entity);
                const auto &document = entity_doc._light_probe_group_component;
                component._probe_count = document._probe_count;
                component._size = document._size;
                component._baked_data = document._baked_data_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._baked_data_guid);
                component._draw_probes = document._draw_probes;
                registry.SetComponentEnabled<ECS::CLightProbeGroup>(
                    entity, !IsComponentDisabled(entity_doc, "CLightProbeGroup"));
                refreshed = true;
            }
            if (entity_doc._has_local_fog_volume_component &&
                registry.GetComponent<ECS::LocalFogVolumeComponent>(entity) == nullptr)
            {
                registry.AddComponent<ECS::LocalFogVolumeComponent>(entity) = entity_doc._local_fog_volume_component;
                registry.SetComponentEnabled<ECS::LocalFogVolumeComponent>(
                    entity, !IsComponentDisabled(entity_doc, "LocalFogVolumeComponent"));
                refreshed = true;
            }
            if (entity_doc._has_ddgi_volume_component &&
                registry.GetComponent<ECS::DDGIVolumeComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::DDGIVolumeComponent>(entity);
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
                registry.SetComponentEnabled<ECS::DDGIVolumeComponent>(
                    entity, !IsComponentDisabled(entity_doc, "DDGIVolumeComponent"));
                refreshed = true;
            }
            if (entity_doc._has_surfel_gi_component &&
                registry.GetComponent<ECS::SurfelGIComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::SurfelGIComponent>(entity);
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
                registry.SetComponentEnabled<ECS::SurfelGIComponent>(
                    entity, !IsComponentDisabled(entity_doc, "SurfelGIComponent"));
                refreshed = true;
            }
            if (entity_doc._has_environment_component)
            {
                auto *component = registry.GetComponent<ECS::EnvironmentComponent>(entity);
                if (component == nullptr)
                {
                    component = &registry.AddComponent<ECS::EnvironmentComponent>(entity);
                    refreshed = true;
                }
                const auto &document = entity_doc._environment_component;
                component->_source = document._source;
                component->_texture = document._texture_guid.empty() ? Guid::EmptyGuid() : Guid(document._texture_guid);
                component->_background_texture = document._background_texture_guid.empty()
                    ? Guid::EmptyGuid() : Guid(document._background_texture_guid);
                component->_procedural_sky._sky_color = document._sky_color;
                component->_procedural_sky._ground_color = document._ground_color;
                component->_intensity = document._intensity;
                component->_rotation = document._rotation;
                component->_render_sky = document._render_sky;
                component->_enable_ibl = document._enable_ibl;
                registry.SetComponentEnabled<ECS::EnvironmentComponent>(entity,
                                                                         !IsComponentDisabled(entity_doc, "EnvironmentComponent"));
                refreshed = true;
            }
            if (entity_doc._has_vxgi_component && registry.GetComponent<ECS::CVXGI>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::CVXGI>(entity);
                component._grid_num = entity_doc._vxgi_component._grid_num;
                component._distance = entity_doc._vxgi_component._distance;
                registry.SetComponentEnabled<ECS::CVXGI>(entity, !IsComponentDisabled(entity_doc, "CVXGI"));
                refreshed = true;
            }
            if (entity_doc._has_vfx_component && registry.GetComponent<ECS::VfxComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
                const SceneVfxComponentDocument &document = entity_doc._vfx_component;
                component._asset_guid = document._asset_guid.empty() ? Guid::EmptyGuid() : Guid(document._asset_guid);
                component._seed_override = document._seed_override;
                component._has_seed_override = document._has_seed_override;
                component._play_on_awake = document._play_on_awake;
                component._playback_speed = document._playback_speed;
                component._auto_destroy = document._auto_destroy;
                component._visible = document._visible;
                registry.SetComponentEnabled<ECS::VfxComponent>(entity, !IsComponentDisabled(entity_doc, "VfxComponent"));
                refreshed = true;
            }
            if (entity_doc._has_sprite_renderer_component && registry.GetComponent<ECS::SpriteRendererComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::SpriteRendererComponent>(entity);
                component._sprite_guid = entity_doc._sprite_renderer_component._sprite_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._sprite_guid);
                component._material_guid = entity_doc._sprite_renderer_component._material_guid.empty()
                    ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._material_guid);
                if (!entity_doc._sprite_renderer_component._sprite_guid.empty())
                {
                    const Guid sprite_guid(entity_doc._sprite_renderer_component._sprite_guid);
                    ResourceMgr::Get().Load<Render::Sprite>(sprite_guid);
                    component._sprite = ResourceMgr::Get().Get<Render::Sprite>(sprite_guid);
                }
                if (!entity_doc._sprite_renderer_component._material_guid.empty())
                {
                    const Guid material_guid(entity_doc._sprite_renderer_component._material_guid);
                    ResourceMgr::Get().Load<Material>(material_guid);
                    component._material = ResourceMgr::Get().GetRef<Material>(material_guid);
                }
                const Vector4f &color = entity_doc._sprite_renderer_component._color;
                component._color = Color(color.x, color.y, color.z, color.w);
                component._sorting_layer = static_cast<i16>(entity_doc._sprite_renderer_component._sorting_layer);
                component._order_in_layer = entity_doc._sprite_renderer_component._order_in_layer;
                component._blend_mode = static_cast<Render::ESpriteBlendMode>(entity_doc._sprite_renderer_component._blend_mode);
                component._flip_x = entity_doc._sprite_renderer_component._flip_x;
                component._flip_y = entity_doc._sprite_renderer_component._flip_y;
                component._visible = entity_doc._sprite_renderer_component._visible;
                registry.SetComponentEnabled<ECS::SpriteRendererComponent>(entity,
                                                                           !IsComponentDisabled(entity_doc, "SpriteRendererComponent"));
                refreshed = true;
            }
            if (entity_doc._has_character_controller_3d_component)
            {
                ECS::CCharacterController3D source;
                entity_doc._character_controller_3d_component.ApplyTo(source); // Prevalidated before any refresh mutations.
                auto *target = registry.GetComponent<ECS::CCharacterController3D>(entity);
                if (target == nullptr)
                {
                    target = &registry.AddComponent<ECS::CCharacterController3D>(entity);
                }
                refreshed |= CopyPhysicsProperties(*target, source,
                    [&](StringView name) { return !has_override(ECS::CCharacterController3D::StaticTypeName(), name); });
                if (!has_override(ECS::CCharacterController3D::StaticTypeName(), "_enabled"))
                {
                    registry.SetComponentEnabled<ECS::CCharacterController3D>(entity, !IsComponentDisabled(entity_doc, "CCharacterController3D"));
                }
            }
            if (entity_doc._has_rigidbody_component)
            {
                ECS::CRigidBody source;
                entity_doc._rigidbody_component.ApplyTo(source); // Prevalidated before any refresh mutations.
                auto *target = registry.GetComponent<ECS::CRigidBody>(entity);
                if (!target) target = &registry.AddComponent<ECS::CRigidBody>(entity);
                refreshed |= CopyPhysicsProperties(*target, source, [&](StringView name) { return !has_override(ECS::CRigidBody::StaticTypeName(), name); });
                if (!has_override(ECS::CRigidBody::StaticTypeName(), "_enabled"))
                    registry.SetComponentEnabled<ECS::CRigidBody>(entity, !IsComponentDisabled(entity_doc, "CRigidBody"));
            }
            if (entity_doc._has_collider_component)
            {
                ECS::CCollider source;
                entity_doc._collider_component.ApplyTo(source);
                auto *target = registry.GetComponent<ECS::CCollider>(entity);
                if (!target) target = &registry.AddComponent<ECS::CCollider>(entity);
                refreshed |= CopyPhysicsProperties(*target, source, [&](StringView name) { return !has_override(ECS::CCollider::StaticTypeName(), name); });
                if (!has_override(ECS::CCollider::StaticTypeName(), "_enabled"))
                    registry.SetComponentEnabled<ECS::CCollider>(entity, !IsComponentDisabled(entity_doc, "CCollider"));
            }
            if (entity_doc._has_rigidbody_2d_component && registry.GetComponent<ECS::RigidBody2DComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::RigidBody2DComponent>(entity);
                const auto &document = entity_doc._rigidbody_2d_component;
                component._type = document._type;
                component._gravity_scale = document._gravity_scale;
                component._linear_damping = document._linear_damping;
                component._angular_damping = document._angular_damping;
                component._fixed_rotation = document._fixed_rotation;
                component._continuous = document._continuous;
                component._allow_sleep = document._allow_sleep;
                registry.SetComponentEnabled<ECS::RigidBody2DComponent>(entity,
                                                                         !IsComponentDisabled(entity_doc, "RigidBody2DComponent"));
                refreshed = true;
            }
            if (entity_doc._has_collider_2d_component && registry.GetComponent<ECS::Collider2DComponent>(entity) == nullptr)
            {
                auto &component = registry.AddComponent<ECS::Collider2DComponent>(entity);
                component._preset = entity_doc._collider_2d_component._preset;
                component._collision_profile = entity_doc._collider_2d_component._collision_profile;
                component._shapes = entity_doc._collider_2d_component._shapes;
                registry.SetComponentEnabled<ECS::Collider2DComponent>(entity,
                                                                         !IsComponentDisabled(entity_doc, "Collider2DComponent"));
                refreshed = true;
            }
            if (tag != nullptr)
            {
                if (!has_override(ECS::TagComponent::StaticTypeName(), "_name"))
                    tag->_name = entity_doc._tag_component._name;
                if (!has_override(ECS::TagComponent::StaticTypeName(), "_tag"))
                    tag->_tag = entity_doc._tag_component._tag;
                if (!has_override(ECS::TagComponent::StaticTypeName(), "_layer_mask"))
                    tag->_layer_mask = entity_doc._tag_component._layer_mask;
                refreshed = true;
            }
            if (entity_doc._has_transform_component && !has_override(ECS::TransformComponent::StaticTypeName(), "_local_transform"))
            {
                if (auto *transform = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity))
                {
                    if (!has_override(ECS::TransformComponent::StaticTypeName(), "_local_transform._position"))
                        transform->SetLocalPosition(entity_doc._transform_component._position);
                    if (!has_override(ECS::TransformComponent::StaticTypeName(), "_local_transform._rotation"))
                        transform->SetLocalRotation(entity_doc._transform_component._rotation);
                    if (!has_override(ECS::TransformComponent::StaticTypeName(), "_local_transform._scale"))
                        transform->SetLocalScale(entity_doc._transform_component._scale);
                    refreshed = true;
                }
            }
            if (entity_doc._has_light_component)
            {
                if (auto *light = scene.GetRegister().GetComponent<ECS::LightComponent>(entity))
                {
                    if (!has_override(ECS::LightComponent::StaticTypeName(), "_light"))
                        entity_doc._light_component.ApplyLightTo(*light);
                    if (!has_override(ECS::LightComponent::StaticTypeName(), "_shadow"))
                    {
                        light->_shadow._is_cast_shadow = entity_doc._light_component._shadow._is_cast_shadow;
                        light->_shadow._constant_bias = entity_doc._light_component._shadow._constant_bias;
                        light->_shadow._slope_bias = entity_doc._light_component._shadow._slope_bias;
                    }
                    if (!has_override(ECS::LightComponent::StaticTypeName(), "_type") && !entity_doc._light_component._type.empty())
                    {
                        if (const Enum *enum_type = StaticEnum<ECS::ELightType>())
                        {
                            const i32 index = enum_type->GetIndexByName(entity_doc._light_component._type);
                            if (index != -1)
                                light->_type = static_cast<ECS::ELightType>(index);
                        }
                    }
                    refreshed = true;
                }
            }

            if (entity_doc._has_local_fog_volume_component)
            {
                if (auto *volume = registry.GetComponent<ECS::LocalFogVolumeComponent>(entity))
                {
                    if (!has_override(ECS::LocalFogVolumeComponent::StaticTypeName(), "_enabled"))
                        volume->_enabled = entity_doc._local_fog_volume_component._enabled;
                    if (!has_override(ECS::LocalFogVolumeComponent::StaticTypeName(), "_shape"))
                        volume->_shape = entity_doc._local_fog_volume_component._shape;
                    if (!has_override(ECS::LocalFogVolumeComponent::StaticTypeName(), "_density"))
                        volume->_density = entity_doc._local_fog_volume_component._density;
                    if (!has_override(ECS::LocalFogVolumeComponent::StaticTypeName(), "_scattering_albedo"))
                        volume->_scattering_albedo = entity_doc._local_fog_volume_component._scattering_albedo;
                    if (!has_override(ECS::LocalFogVolumeComponent::StaticTypeName(), "_edge_fade"))
                        volume->_edge_fade = entity_doc._local_fog_volume_component._edge_fade;
                    refreshed = true;
                }
            }
            for (ECS::ComponentTypeId type_id : scene.GetRegister().GetEntityComponentTypes(entity))
            {
                const StringView component_name = ECS::GetComponentStableName(type_id);
                if (!component_name.empty() && !IsPrefabComponentPresent(entity_doc, component_name))
                {
                    scene.GetRegister().RemoveComponentType(entity, type_id);
                    refreshed = true;
                }
            }
        }
        if (refreshed)
            scene.MarkEdited();
        return refreshed;
    }

    bool PrefabSystem::RefreshProperties(Scene &scene, ECS::Entity root_entity, const PrefabAssetDocument &prefab)
    {
        return Refresh(scene, root_entity, prefab);
    }

    bool PrefabSystem::Unpack(Scene &scene, ECS::Entity root_entity)
    {
        const Guid *root_guid = scene.FindEntityGuid(root_entity);
        if (root_guid == nullptr)
            return false;

        auto &instances = scene.MutablePrefabInstances();
        const auto instance_it = std::find_if(instances.begin(), instances.end(),
                                              [root_guid](const PrefabInstance &instance)
                                              { return instance._root_entity == *root_guid; });
        if (instance_it == instances.end())
            return false;

        Vector<ECS::Entity> pending_entities{root_entity};
        for (size_t index = 0u; index < pending_entities.size(); ++index)
        {
            const ECS::Entity entity = pending_entities[index];
            if (auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity))
                tag->_prefab_entity = Guid::EmptyGuid();

            const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
            if (hierarchy == nullptr)
                continue;
            for (ECS::Entity child = hierarchy->_first_child; child != ECS::kInvalidEntity;)
            {
                const auto *child_hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(child);
                const ECS::Entity next_sibling = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
                pending_entities.emplace_back(child);
                child = next_sibling;
            }
        }

        instances.erase(instance_it);
        scene.MarkStructureChanged();
        return true;
    }
}
