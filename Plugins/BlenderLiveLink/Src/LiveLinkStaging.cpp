#include "LiveLinkSession.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Profiler.h"
#include "Scene/Scene.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace Ailu
{
    namespace
    {
        constexpr char kMeshChannel[] = "BlenderLiveLink.Mesh";
        constexpr char kWorldChannel[] = "BlenderLiveLink.World";

        Ref<const SceneManagement::ResolvedAssetSet> PrepareStagedAssets(const std::vector<Ref<Object>> &objects)
        {
            auto prepared = SceneManagement::CreateResolvedAssetSet();
            auto &resources = AssetSystem::Get();
            for (const auto &object : objects)
            {
                if (!object)
                    continue;
                const Guid guid = resources.GetAssetGuid(object.get());
                if (guid.IsEmpty() || std::any_of(prepared->_bindings.begin(), prepared->_bindings.end(),
                    [&guid](const AssetReferenceBinding &binding) { return binding._guid == guid; }))
                    continue;
                auto binding = resources.BindAssetReference(guid);
                if (!binding._pin || binding._handle.ResolveMutableSnapshot() != object)
                    throw std::runtime_error("Live Link staged asset is no longer current");
                prepared->_bindings.push_back(std::move(binding));
            }
            return prepared;
        }

        template<typename T>
        void CopyStagedComponent(ECS::Register &source, ECS::Entity source_entity, ECS::Register &target, ECS::Entity target_entity)
        {
            const auto *component = source.GetComponent<T>(source_entity);
            auto *existing = target.GetComponent<T>(target_entity);
            if (!component)
            {
                if (existing)
                    target.RemoveComponent<T>(target_entity);
                return;
            }
            if (!existing)
                existing = &target.AddComponent<T>(target_entity);
            *existing = *component;
            target.SetComponentEnabled<T>(target_entity, source.IsComponentEnabled<T>(source_entity));
        }

        void RetainStagedConsumers(SceneManagement::Scene &scene, ECS::Entity entity)
        {
            auto &registry = scene.GetRegister();
            std::vector<Ref<Object>> mesh_objects, world_objects;
            if (const auto *mesh = registry.GetComponent<ECS::StaticMeshComponent>(entity))
            {
                if (mesh->_p_mesh)
                    mesh_objects.push_back(mesh->_p_mesh);
                for (const auto &material : mesh->_p_mats)
                    mesh_objects.push_back(material);
            }
            if (const auto *world = registry.GetComponent<ECS::EnvironmentComponent>(entity);
                world && registry.IsComponentEnabled<ECS::EnvironmentComponent>(entity))
            {
                for (const Guid &guid : {world->_texture, world->_background_texture})
                {
                    if (guid.IsEmpty())
                        continue;
                    auto texture = AssetSystem::Get().GetHandle<Render::Texture2D>(guid).ResolveMutableSnapshot();
                    if (!texture)
                        throw std::runtime_error("Live Link staged world texture is unavailable");
                    world_objects.push_back(std::move(texture));
                }
            }
            const auto owners = std::span<const ECS::Entity>(&entity, 1u);
            scene.RetainAssets(mesh_objects.empty() ? nullptr : PrepareStagedAssets(mesh_objects), owners, kMeshChannel);
            scene.RetainAssets(world_objects.empty() ? nullptr : PrepareStagedAssets(world_objects), owners, kWorldChannel);
        }
    }

    bool LiveLinkSession::CommitStagedScene()
    {
        CpuDiagnosticScope scope("live_link.staged_scene_commit");
        if (!_staging_scene || !_target_scene || _root_entity == ECS::kInvalidEntity)
            return false;
        auto &source = _staging_scene->GetRegister();
        auto &target = _target_scene->GetRegister();
        std::unordered_map<std::string, ECS::Entity> existing, committed;
        ECS::Entity root = ECS::kInvalidEntity;
        u32 index = 0u;
        for (const auto &tag : target.View<ECS::TagComponent>())
        {
            const ECS::Entity entity = target.GetEntity<ECS::TagComponent>(index++);
            if (tag._source_scene_guid != _session_guid || _target_scene->IsEntityPendingDelete(entity))
                continue;
            if (tag._source_object_guid.empty() && std::string_view(tag._name).starts_with("__BlenderLiveLink_"))
                root = entity;
            else if (!tag._source_object_guid.empty())
                existing.emplace(tag._source_object_guid, entity);
        }
        for (const auto &[guid, entity] : _entities)
        {
            if (!_staging_scene->IsValidEntity(entity) || !_seen.contains(guid) || !source.GetComponent<ECS::TagComponent>(entity))
                return false;
            const auto parent = _parent_guids.find(guid);
            if (parent == _parent_guids.end())
                return false;
        }
        if (!_target_scene->BeginEntityMutation())
            return false;
        // Mutation scopes defer scene invalidation. End on every exit, including partial commit failures.
        struct MutationGuard
        {
            SceneManagement::Scene *_scene;
            ~MutationGuard() { _scene->EndEntityMutation(true); }
        } guard{_target_scene};

        const auto copy_entity = [&](ECS::Entity source_entity, ECS::Entity target_entity, bool is_root)
        {
            const auto *source_tag = source.GetComponent<ECS::TagComponent>(source_entity);
            auto *target_tag = target.GetComponent<ECS::TagComponent>(target_entity);
            const auto *transform = source.GetComponent<ECS::TransformComponent>(source_entity);
            auto *target_transform = target.GetComponent<ECS::TransformComponent>(target_entity);
            const auto *hierarchy = source.GetComponent<ECS::CHierarchy>(source_entity);
            if (!source_tag || !target_tag || !transform || !target_transform || !hierarchy)
                throw std::runtime_error("Live Link staged entity is incomplete");
            target_tag->_name = source_tag->_name;
            target_tag->_source_scene_guid = source_tag->_source_scene_guid;
            target_tag->_source_object_guid = source_tag->_source_object_guid;
            target_tag->_is_transient = false;
            if (!is_root)
            {
                target_transform->SetLocalTransform(transform->_local_transform);
                target_transform->_cached_parent_world_version = ECS::TransformComponent::kInvalidVersion;
                target_transform->_world_dirty = true;
                target_transform->_world_to_local_dirty = true;
                target_transform->ResetRenderInterpolation();
                _target_scene->SetEntityEnabled(target_entity, hierarchy->_enabled);
            }
            if (!is_root)
            {
                CopyStagedComponent<ECS::StaticMeshComponent>(source, source_entity, target, target_entity);
                if (auto *mesh = target.GetComponent<ECS::StaticMeshComponent>(target_entity))
                {
                    mesh->_cached_bounds_mesh = nullptr;
                    mesh->_cached_bounds_render_version = 0u;
                    mesh->_cached_inv_render_version = 0u;
                }
                const auto *source_light = source.GetComponent<ECS::LightComponent>(source_entity);
                auto *light = target.GetComponent<ECS::LightComponent>(target_entity);
                if (!source_light && light)
                    target.RemoveComponent<ECS::LightComponent>(target_entity);
                else if (source_light)
                {
                    if (!light)
                        light = &target.AddComponent<ECS::LightComponent>(target_entity);
                    light->_type = source_light->_type;
                    light->_light._light_color = source_light->_light._light_color;
                    light->_light._use_color_temperature = source_light->_light._use_color_temperature;
                    light->_light._color_temperature_kelvin = source_light->_light._color_temperature_kelvin;
                    light->_light._intensity = source_light->_light._intensity;
                    light->_light._intensity_unit = source_light->_light._intensity_unit;
                    light->_light._range = source_light->_light._range;
                    switch (source_light->_type)
                    {
                    case ECS::ELightType::kDirectional:
                        light->_light._angular_radius = source_light->_light._angular_radius;
                        break;
                    case ECS::ELightType::kPoint:
                        light->_light._source_radius = source_light->_light._source_radius;
                        break;
                    case ECS::ELightType::kSpot:
                        light->_light._spot_inner_angle = source_light->_light._spot_inner_angle;
                        light->_light._spot_outer_angle = source_light->_light._spot_outer_angle;
                        break;
                    case ECS::ELightType::kArea:
                        light->_light._area_width = source_light->_light._area_width;
                        light->_light._area_height = source_light->_light._area_height;
                        break;
                    }
                }
                const auto *source_camera = source.GetComponent<ECS::CCamera>(source_entity);
                auto *camera = target.GetComponent<ECS::CCamera>(target_entity);
                if (!source_camera && camera)
                    target.RemoveComponent<ECS::CCamera>(target_entity);
                else if (source_camera)
                {
                    if (!camera)
                        camera = &target.AddComponent<ECS::CCamera>(target_entity);
                    const auto &value = source_camera->_camera;
                    auto &destination = camera->_camera;
                    if (destination.LocalForward() != value.LocalForward() || destination.LocalUp() != value.LocalUp()
                        || destination.ReverseProjectionX() != value.ReverseProjectionX()
                        || destination.ProjectionOffset() != value.ProjectionOffset() || destination.LockAspect() != value.LockAspect()
                        || destination.Type() != value.Type() || destination.VerticalFov() != value.VerticalFov() || destination.Aspect() != value.Aspect()
                        || destination.Size() != value.Size() || destination.Near() != value.Near() || destination.Far() != value.Far())
                    {
                        destination.SetLocalViewAxes(value.LocalForward(), value.LocalUp());
                        destination.ReverseProjectionX(value.ReverseProjectionX());
                        destination.ProjectionOffset(value.ProjectionOffset());
                        destination.LockAspect(value.LockAspect());
                        destination.Type(value.Type());
                        destination.VerticalFov(value.VerticalFov());
                        destination.Aspect(value.Aspect());
                        destination.Size(value.Size());
                        destination.Near(value.Near());
                        destination.Far(value.Far());
                    }
                }
            }
            if (is_root)
            {
                if (_staged_world_received)
                {
                    const auto *world = source.GetComponent<ECS::EnvironmentComponent>(source_entity);
                    auto *destination = target.GetComponent<ECS::EnvironmentComponent>(target_entity);
                    if (world)
                    {
                        if (!destination)
                            destination = &target.AddComponent<ECS::EnvironmentComponent>(target_entity);
                        destination->_source = world->_source;
                        destination->_texture = world->_texture;
                        destination->_background_texture = world->_background_texture;
                        destination->_intensity = world->_intensity;
                        destination->_rotation = world->_rotation;
                        destination->_render_sky = world->_render_sky;
                        destination->_enable_ibl = world->_enable_ibl;
                        target.SetComponentEnabled<ECS::EnvironmentComponent>(target_entity, true);
                    }
                    else if (destination)
                        target.SetComponentEnabled<ECS::EnvironmentComponent>(target_entity, false);
                }
                if (_staged_settings_received)
                {
                    const auto *volume = source.GetComponent<ECS::PostprocessVolumeComponent>(source_entity);
                    auto *destination = target.GetComponent<ECS::PostprocessVolumeComponent>(target_entity);
                    if (volume)
                    {
                        if (!destination)
                            destination = &target.AddComponent<ECS::PostprocessVolumeComponent>(target_entity);
                        destination->_is_global = volume->_is_global;
                        destination->_priority = volume->_priority;
                        destination->_settings._bloom._enabled = volume->_settings._bloom._enabled;
                        destination->_settings._tone_mapping._mode = volume->_settings._tone_mapping._mode;
                        destination->_settings._tone_mapping._exposure = volume->_settings._tone_mapping._exposure;
                        destination->_settings._tone_mapping._gamma = volume->_settings._tone_mapping._gamma;
                    }
                    else if (destination)
                        destination->_is_global = false;
                }
            }
            RetainStagedConsumers(*_target_scene, target_entity);
            _target_scene->MarkDocumentEdited();
        };
        if (root == ECS::kInvalidEntity)
            root = _target_scene->AddObject("__BlenderLiveLink_" + _session_guid.substr(0u, 8u));
        copy_entity(_root_entity, root, true);
        for (const auto &[guid, source_entity] : _entities)
        {
            const auto found = existing.find(guid);
            ECS::Entity entity = found == existing.end() ? ECS::kInvalidEntity : found->second;
            if (entity == ECS::kInvalidEntity)
            {
                const auto *tag = source.GetComponent<ECS::TagComponent>(source_entity);
                const Guid requested(guid);
                entity = _target_scene->AddObject(tag->_name, _target_scene->HasEntityGuid(requested) ? Guid::Generate() : requested);
            }
            committed.emplace(guid, entity);
            copy_entity(source_entity, entity, false);
        }
        // Detach linked entities first so changes in parent order cannot introduce a temporary cycle.
        for (const auto &[guid, entity] : committed)
            if (!_target_scene->Reparent(entity, root, false))
                throw std::runtime_error("Live Link staged root reparent failed");
        for (const auto &[guid, entity] : committed)
        {
            const auto &parent_guid = _parent_guids.at(guid);
            const auto parent = committed.find(parent_guid);
            const ECS::Entity parent_entity = parent == committed.end() ? root : parent->second;
            if (parent_entity != root && !_target_scene->Reparent(entity, parent_entity, false))
                throw std::runtime_error("Live Link staged hierarchy reparent failed");
        }
        for (const auto &[guid, entity] : existing)
        {
            if (committed.contains(guid))
                continue;
            // Preserve children that are not part of this source when removing an obsolete linked entity.
            const auto *hierarchy = target.GetComponent<ECS::CHierarchy>(entity);
            ECS::Entity child = hierarchy ? hierarchy->_first_child : ECS::kInvalidEntity;
            while (child != ECS::kInvalidEntity)
            {
                const auto *child_hierarchy = target.GetComponent<ECS::CHierarchy>(child);
                if (!child_hierarchy)
                    throw std::runtime_error("Live Link child hierarchy is invalid");
                const ECS::Entity next = child_hierarchy->_next_sibling;
                const auto *tag = target.GetComponent<ECS::TagComponent>(child);
                if (!tag || tag->_source_scene_guid != _session_guid || tag->_source_object_guid.empty())
                    if (!_target_scene->Reparent(child, root, false))
                        throw std::runtime_error("Live Link external child reparent failed");
                child = next;
            }
            _target_scene->RemoveObject(entity);
        }
        _target_scene->InvalidateGeometry();
        _entities = std::move(committed);
        _root_entity = root;
        CpuDiagnosticCollector::Count("live_link.staged_scene_commit");
        CpuDiagnosticCollector::Count("live_link.staged_entities_committed", _entities.size());
        return true;
    }
}
