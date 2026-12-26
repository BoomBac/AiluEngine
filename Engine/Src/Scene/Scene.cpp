#include "Framework/Math/BVHBuilder.h"
#include "Framework/Common/Log.h"
#include <algorithm>
#include "Scene/Scene.h"
#include "Weather/WeatherController.h"
#include "Weather/WeatherBindings.h"
#include "Weather/WeatherPreset.h"
#include "Scene/Components/CoreComponents.h"
#include "Render/Camera.h"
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
#include "Scene/Components/VfxComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Objects/Object.h"
#include "Assets/AssetReferences.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Animation/AnimationSystem.h"
#include "Audio/AudioSystem.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/QuaternionMatrix.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Script/ScriptSystem.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Physics/3D/Physics3DWorld.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Physics/2D/Physics2DSystem.h"
#include "Scene/RenderSystem.h"
#include "Scene/EntitySerializer.h"
#include "Scene/SceneStreamingSystem.h"
#include <chrono>
#include <thread>
#include "Scene/TransformSystem.h"
#include "Vfx/VfxSystem.h"
#include "Render/Material.h"
#include "Render/Buffer.h"
#include "Render/Mesh.h"
#include "Render/GraphicsContext.h"
//#include "pch.h"
#include <regex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "Render/ShaderInterop.h"//lbvh
#include "Render/Gizmo.h"
#include "Render/RenderPipeline.h"
#include "Render/Vfx/VfxGpuRuntime.h"
#include "Scene/SceneCommand.h"

using namespace Ailu::Render;

namespace Ailu::SceneManagement
{
    Vector<ECS::StaticMeshComponent> Scene::GetAllStaticRenderable() const
    {
        return _register.View<ECS::StaticMeshComponent>();
    }

    namespace
    {
        inline constexpr f32 kEditorStreamingMinimumUnloadDistance = 1000000.0f;
    }

    CpuPayloadUsage Scene::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Owned ECS/component arrays, identity/BVH/prefab caches and known nested component storage; "
                                             "excludes private caches, callback closures, allocator/node overhead and referenced assets/GPU data");
        usage.AddUsage(_register.GetCpuPayloadUsage());
        usage.AddVector(_tlas_renderables);
        usage.AddEntries(_pending_delete_entities);
        usage.AddVector(_pending_scene_commands);
        usage.AddEntries(_bvh_nodes_range);
        usage.AddEntries(_mesh_bvh_node_triangle_offset);
        usage.AddVector(_tlas_nodes);
        usage.AddEntries(_guid_to_entity);
        usage.AddVector(_prefab_instances);
        usage.AddVector(_prepared_assets);
        for (const auto &entry : _prepared_assets)
        {
            usage.AddString(entry._owner_key);
        }
        usage.AddVector(_streaming_groups);
        for (const auto &group : _streaming_groups)
        {
            usage.AddString(group._name);
            usage.AddVector(group._root_guids);
        }
        usage.AddEntries(_streaming_settings);
        usage.AddEntries(_streaming_entities);
        for (const auto &instance : _prefab_instances)
        {
            usage.AddVector(instance._overrides);
            for (const auto &value : instance._overrides)
            {
                usage.AddString(value._component);
                usage.AddString(value._property);
            }
        }
        for (const auto &name : _physics3d_collision_config._names)
        {
            usage.AddString(name);
        }
        if (const auto *manager = _register.GetComponentMgr<ECS::TagComponent>())
            for (const auto &component : manager->View())
            {
                usage.AddString(component._name);
                usage.AddString(component._tag);
                usage.AddString(component._source_scene_guid);
                usage.AddString(component._source_object_guid);
            }
        if (const auto *manager = _register.GetComponentMgr<ECS::ScriptComponent>())
            for (const auto &component : manager->View())
            {
                usage.AddVector(component._properties);
                for (const auto &property : component._properties)
                {
                    usage.AddString(property._name);
                    usage.AddString(property._string_value);
                    usage.AddString(property._asset_type);
                }
            }
        const auto add_mesh_component = [&usage](const auto &component)
        {
            usage.AddVector(component._p_mats);
            usage.AddVector(component._material_guids);
            usage.AddVector(component._transformed_aabbs);
        };
        if (const auto *manager = _register.GetComponentMgr<ECS::StaticMeshComponent>())
            for (const auto &component : manager->View()) add_mesh_component(component);
        if (const auto *manager = _register.GetComponentMgr<ECS::CSkeletonMesh>())
            for (const auto &component : manager->View()) add_mesh_component(component);
        if (const auto *manager = _register.GetComponentMgr<ECS::Collider2DComponent>())
            for (const auto &component : manager->View())
            {
                usage.AddVector(component._shapes);
                usage.AddVector(component._collision_profile._responses);
            }
        return usage;
    }

    namespace
    {
        void InstantiateRuntimeMaterials(Scene &scene, std::span<const ECS::Entity> entities = {})
        {
            auto &registry = scene.GetRegister();
            const auto clone_mesh_materials = [](auto *component)
            {
                if (!component)
                    return;
                for (auto &material : component->_p_mats)
                {
                    if (material != nullptr)
                        material = material->CreateInstance();
                }
            };
            const auto clone_sprite_material = [](ECS::SpriteRendererComponent *component)
            {
                if (!component)
                    return;
                const auto material = component->MaterialSnapshot();
                if (material != nullptr)
                {
                    if (auto instance = material->CreateInstance())
                    {
                        component->_material_asset.Clear();
                        component->_material = std::move(instance);
                    }
                }
            };
            if (!entities.empty())
            {
                for (const auto entity : entities)
                {
                    clone_mesh_materials(registry.GetComponent<ECS::StaticMeshComponent>(entity));
                    clone_mesh_materials(registry.GetComponent<ECS::CSkeletonMesh>(entity));
                    clone_sprite_material(registry.GetComponent<ECS::SpriteRendererComponent>(entity));
                }
                return;
            }
            for (auto &component : registry.View<ECS::StaticMeshComponent>())
                clone_mesh_materials(&component);
            for (auto &component : registry.View<ECS::CSkeletonMesh>())
                clone_mesh_materials(&component);
            for (auto &component : registry.View<ECS::SpriteRendererComponent>())
                clone_sprite_material(&component);
        }
    }

    #pragma region Scene----------------------------------------------------------------------------
    Scene::Scene() = default;

    Scene::Scene(const String &name, bool create_render_resources) : Object(name)
    {
        _register.RegisterComponent<ECS::TagComponent>();
        _register.RegisterComponent<ECS::PersistentIdComponent>();
        _register.RegisterComponent<ECS::TransformComponent>();
        _register.RegisterComponent<ECS::ScriptComponent>();
        _register.RegisterComponent<ECS::StaticMeshComponent>();
        _register.RegisterComponent<ECS::LightComponent>();
        _register.RegisterComponent<ECS::CCamera>();
        _register.RegisterComponent<ECS::EnvironmentComponent>();
        _register.RegisterComponent<ECS::WindGlobalComponent>();
        _register.RegisterComponent<ECS::PostprocessVolumeComponent>();
        _register.RegisterComponent<ECS::LocalVolumetricCloudComponent>();
        _register.RegisterComponent<ECS::LocalFogVolumeComponent>();
        _register.RegisterComponent<ECS::CHierarchy>();
        _register.RegisterComponent<ECS::CLightProbe>();
        _register.RegisterComponent<ECS::CLightProbeGroup>();
        _register.RegisterComponent<ECS::DDGIVolumeComponent>();
        _register.RegisterComponent<ECS::SurfelGIComponent>();
        _register.RegisterComponent<ECS::CCharacterController3D>();
        _register.RegisterComponent<ECS::CRigidBody>();
        _register.RegisterComponent<ECS::CCollider>();
        _register.RegisterComponent<ECS::RigidBody2DComponent>();
        _register.RegisterComponent<ECS::Collider2DComponent>();
        _register.RegisterComponent<ECS::CSkeletonMesh>();
        _register.RegisterComponent<ECS::AnimatorComponent>();
        _register.RegisterComponent<ECS::CVXGI>();
        _register.RegisterComponent<ECS::SpriteRendererComponent>();
        _register.RegisterComponent<ECS::VfxComponent>();
        _register.RegisterComponent<ECS::TerrainComponent>();
        _register.RegisterComponent<ECS::WaterSurfaceComponent>();
        _register.RegisterComponent<ECS::FoliageComponent>();
        _register.RegisterComponent<ECS::AudioSourceComponent>();
        _register.RegisterComponent<ECS::AudioListenerComponent>();
        _scene_root = _register.Create();
        auto &scene_root_tag = _register.AddComponent<ECS::TagComponent>(_scene_root);
        scene_root_tag._name = "SceneRoot";
        _register.AddComponent<ECS::TransformComponent>(_scene_root);
        _register.AddComponent<ECS::CHierarchy>(_scene_root);

        ECS::Signature transf_sig;
        transf_sig.set(_register.GetComponentTypeID<ECS::TransformComponent>(), true);
        _register.RegisterSystem<ECS::TransformSystem>(transf_sig);
        ECS::Signature vfx_sig;
        vfx_sig.set(_register.GetComponentTypeID<ECS::TransformComponent>(), true);
        vfx_sig.set(_register.GetComponentTypeID<ECS::VfxComponent>(), true);
        auto *vfx_system = _register.RegisterSystem<ECS::VfxSystem>(vfx_sig);
        vfx_system->BindScene(this);
        if (!create_render_resources)
            return;
        ECS::Signature ls_sig;
        ls_sig.set(_register.GetComponentTypeID<ECS::TransformComponent>(), true);
        ls_sig.set(_register.GetComponentTypeID<ECS::LightComponent>(), true);
        _register.RegisterSystem<ECS::LightingSystem>(ls_sig);
        ECS::Signature phy_sig;
        phy_sig.set(_register.GetComponentTypeID<ECS::TransformComponent>(), true);
        _register.RegisterSystem<ECS::Physics3DSystem>(phy_sig);
        ECS::Signature phy_2d_sig;
        phy_2d_sig.set(_register.GetComponentTypeID<ECS::TransformComponent>(), true);
        phy_2d_sig.set(_register.GetComponentTypeID<ECS::Collider2DComponent>(), true);
        _register.RegisterSystem<ECS::Physics2DSystem>(phy_2d_sig);
        ECS::Signature anim_sig;
        anim_sig.set(_register.GetComponentTypeID<ECS::AnimatorComponent>(), true);
        _register.RegisterSystem<ECS::AnimationSystem>(anim_sig);
        ECS::Signature audio_sig;
        audio_sig.set(_register.GetComponentTypeID<ECS::TransformComponent>(), true);
        _register.RegisterSystem<ECS::AudioSystem>(audio_sig);
        _register.EntitySignatureChanged(_scene_root);
        if (create_render_resources)
        {
            BufferDesc buf_desc;
            buf_desc._is_random_write = false;
            buf_desc._target = EGPUBufferTarget::kStructured;
            buf_desc._element_num = RenderConstants::kMaxSoftwareRayTracingPrimitiveCount * 2u;
            buf_desc._element_size = sizeof(LBVHNode);
            buf_desc._size = buf_desc._element_size * buf_desc._element_num;
            _tlas_buffer = GPUBuffer::Create(buf_desc);
            _tlas_buffer->Name(std::format("{}_tlas_buffer", Name()));
        }
    }

    Scene::~Scene()
    {
        if (_lifetime_reference && _lifetime_reference->_scene == this) _lifetime_reference->_scene = nullptr;
    }
    std::weak_ptr<SceneLifetimeReference> Scene::LifetimeReference() const
    {
        if (_lifetime_stopped) return {};
        // A default Scene copy initially carries its source token; publish a fresh identity before exposing it.
        if (!_lifetime_reference || _lifetime_reference->_scene != this)
            _lifetime_reference = std::make_shared<SceneLifetimeReference>(SceneLifetimeReference{const_cast<Scene *>(this)});
        return _lifetime_reference;
    }
    void Scene::Shutdown(SceneShutdownContext &context)
    {
        _lifetime_stopped = true;
        if (_lifetime_reference && _lifetime_reference->_scene == this) _lifetime_reference->_scene = nullptr;
        _register.WaitForSystems();
        if (auto *pipeline = RenderPipeline::Instance())
            if (auto *gpu_vfx = pipeline->GetVfxGpuRuntime())
                gpu_vfx->ReleaseSceneGpuVfx(ID());
        if (auto *vfx = _register.GetSystem<ECS::VfxSystem>())
        {
            vfx->Reset();
            vfx->BindScene(nullptr);
        }
        if (auto *physics = _register.GetSystem<ECS::Physics3DSystem>()) physics->Clear(_register);
        if (context._scripts != nullptr)
            context._scripts->OnSceneDestroyed(this);

        Vector<ECS::Entity> entities;
        u32 index = 0u;
        for (const auto &id_comp : _register.View<ECS::PersistentIdComponent>())
            entities.push_back(_register.GetEntity<ECS::PersistentIdComponent>(index++));
        for (ECS::Entity entity : entities)
        {
            UnregisterEntityGuid(entity);
            _register.Destory(entity);
        }
        if (_scene_root != ECS::kInvalidEntity && _register.IsAlive(_scene_root))
            _register.Destory(_scene_root);
        _scene_root = ECS::kInvalidEntity;
        _register.WaitForSystems();
        _guid_to_entity.clear();
        _pending_delete_entities.clear();
        _pending_scene_commands.clear();
        _scene_mesh_data.reset();
        _blas_buffer.reset();
        _tlas_buffer.reset();
        _tlas_nodes.clear();
        _tlas_renderables.clear();
        _last_tlas_renderable_count = 0u;
        _tlas_dirty = true;
        _tlas_over_capacity_warning_active = false;
        _streaming_authoring_document.reset();
        _streaming_editor = false;
        _streaming_editor_deleted_entities.clear();
        _streaming_entities.clear();
        _bvh_nodes_range.clear();
        _mesh_bvh_node_triangle_offset.clear();
        _triangle_count = 0u;
        _blas_node_count = 0u;
        _prefab_instances.clear();
        _prepared_assets.clear();
        _wind_field_snapshot = {};
        _wind_updated_in_update = false;
        _weather_runtime._controller.reset();
        _weather_runtime._preset_applied = Guid::EmptyGuid();
        _weather_runtime._wind_was_active = false;
        _total_renderable_count = 0u;
        _dirty = false;
    }

    // =========================================================================
    // Hierarchy Helpers
    // =========================================================================
    void Scene::MarkDirty()
    {
        InvalidateGeometry();
        MarkDocumentDirty();
    }

    void Scene::MarkEdited()
    {
        InvalidateGeometry();
        MarkDocumentEdited();
    }

    void Scene::MarkDocumentEdited()
    {
        if (_entity_mutation_active)
            _mutation_document_edited = true;
        else
            ++_edit_revision;
        MarkDocumentDirty();
    }

    void Scene::MarkDocumentDirty()
    {
        if (_entity_mutation_active)
        {
            _mutation_document_dirty = true;
            return;
        }
        // Only an explicitly owned editing instance can dirty its document. Play/independent instances never do.
        if (_is_editing_instance && !_asset_guid.IsEmpty())
        {
            _has_document_edits = true;
            AssetSystem::Get().Authoring().MarkModified(_asset_guid);
        }
    }

    void Scene::InvalidateTlas()
    {
        if (_entity_mutation_active)
            _mutation_tlas_dirty = true;
        else
            _tlas_dirty = true;
    }

    void Scene::InvalidateGeometry()
    {
        if (_entity_mutation_active)
            _mutation_geometry_dirty = true;
        else
            _dirty = true;
        InvalidateTlas();
    }

    void Scene::TouchStructure(bool invalidate_geometry)
    {
        if (invalidate_geometry)
            InvalidateGeometry();
        if (_entity_mutation_active)
        {
            _mutation_structure = true;
            _mutation_document_dirty = true;
            return;
        }
        const u64 previous_revision = _structure_revision;
        ++_structure_revision;
        ++_edit_revision;
        SceneStructureDelta delta = std::move(_pending_structure_delta);
        _pending_structure_delta = {};
        delta._from_revision = previous_revision;
        delta._to_revision = _structure_revision;
        std::erase_if(delta._added_entities, [this](ECS::Entity entity) { return !_register.IsAlive(entity); });
        std::erase_if(delta._reparented_entities, [this](ECS::Entity entity) { return !_register.IsAlive(entity); });
        _structure_deltas.push_back(std::move(delta));
        while (_structure_deltas.size() > 128u)
            _structure_deltas.pop_front();
        MarkDocumentDirty();
    }

    bool Scene::QueryStructureDelta(u64 since_revision, SceneStructureDelta &out_delta) const
    {
        out_delta = {};
        if (since_revision == _structure_revision)
        {
            out_delta._from_revision = since_revision;
            out_delta._to_revision = _structure_revision;
            return true;
        }
        if (since_revision > _structure_revision || _structure_deltas.empty() ||
            since_revision < _structure_deltas.front()._from_revision)
        {
            out_delta._requires_full_refresh = true;
            return false;
        }

        std::unordered_set<ECS::Entity> added_set;
        std::unordered_set<ECS::Entity> removed_set;
        std::unordered_set<ECS::Entity> reparented_set;
        for (const auto &delta : _structure_deltas)
        {
            if (delta._to_revision <= since_revision)
                continue;
            if (delta._requires_full_refresh)
            {
                out_delta._requires_full_refresh = true;
                return false;
            }
            for (const ECS::Entity entity : delta._added_entities)
            {
                removed_set.erase(entity);
                added_set.insert(entity);
            }
            for (const ECS::Entity entity : delta._removed_entities)
            {
                if (added_set.erase(entity) == 0u)
                    removed_set.insert(entity);
                reparented_set.erase(entity);
            }
            for (const ECS::Entity entity : delta._reparented_entities)
            {
                if (!added_set.contains(entity) && !removed_set.contains(entity))
                    reparented_set.insert(entity);
            }
        }

        out_delta._from_revision = since_revision;
        out_delta._to_revision = _structure_revision;
        out_delta._added_entities.reserve(added_set.size());
        for (const ECS::Entity entity : added_set)
            if (_register.IsAlive(entity))
                out_delta._added_entities.push_back(entity);
        out_delta._removed_entities.assign(removed_set.begin(), removed_set.end());
        out_delta._reparented_entities.reserve(reparented_set.size());
        for (const ECS::Entity entity : reparented_set)
            if (_register.IsAlive(entity))
                out_delta._reparented_entities.push_back(entity);
        return true;
    }

    bool Scene::BeginEntityMutation(bool streaming_integration)
    {
        if (_entity_mutation_active || _fixed_updating)
            return false;
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Scene entity mutation"))
            return false;
        _register.WaitForSystems();
        _mutation_old_dirty = _dirty;
        _mutation_old_tlas_dirty = _tlas_dirty;
        _mutation_old_edit_revision = _edit_revision;
        _mutation_old_structure_revision = _structure_revision;
        _mutation_document_dirty = _mutation_document_edited = _mutation_structure = false;
        _mutation_geometry_dirty = _mutation_tlas_dirty = false;
        _mutation_streaming_integration = streaming_integration;
        _mutation_created_streaming_guids.clear();
        _pending_structure_delta = {};
        _entity_mutation_active = true;
        return true;
    }

    void Scene::FlushStreamingDeletions()
    {
        AL_ASSERT_MSG(_entity_mutation_active, "Streaming deletion requires the Scene mutation stable point");
        DeletePendingEntities();
    }

    bool Scene::SetStreamingEnabled(bool enabled)
    {
        return SetStreamingAuthoringSettings(enabled, _streaming_budget);
    }

    bool Scene::SetStreamingBudget(const SceneStreamingBudget &budget)
    {
        return SetStreamingAuthoringSettings(_streaming_enabled, budget);
    }

    bool Scene::SetStreamingAuthoringSettings(bool enabled, const SceneStreamingBudget &budget, String *error)
    {
        if (_streaming_runtime)
        {
            if (error)
                *error = "Streaming authoring settings cannot be changed on a runtime Scene";
            return false;
        }
        if (!SceneStreamingSystem::ValidateBudget(budget, error))
            return false;
        if (budget._default_policy > static_cast<u8>(EEntityStreamingPolicy::kManual))
        {
            if (error)
                *error = "Scene default streaming policy must be AlwaysLoaded, Distance, or Manual";
            return false;
        }
        if (budget._default_policy == static_cast<u8>(EEntityStreamingPolicy::kDistance))
        {
            for (const auto &group : _streaming_groups)
            {
                if (group._settings.Policy() != EEntityStreamingPolicy::kInherit || !group._settings._use_scene_distances)
                    continue;
                if (budget._default_unload_distance <= budget._default_load_distance)
                {
                    if (error)
                        *error = std::format("Scene default distances are invalid for configuration group {}", group._name);
                    return false;
                }
            }
        }
        if (_streaming_enabled != enabled || _streaming_budget._default_policy != budget._default_policy ||
            _streaming_budget._max_concurrent_groups != budget._max_concurrent_groups ||
            _streaming_budget._max_entity_creations_per_frame != budget._max_entity_creations_per_frame ||
            _streaming_budget._max_entity_destructions_per_frame != budget._max_entity_destructions_per_frame ||
            _streaming_budget._integration_budget_ms != budget._integration_budget_ms ||
            _streaming_budget._scan_interval_seconds != budget._scan_interval_seconds ||
            _streaming_budget._default_load_distance != budget._default_load_distance ||
            _streaming_budget._default_unload_distance != budget._default_unload_distance)
        {
            _streaming_enabled = enabled;
            _streaming_budget = budget;
            ++_streaming_authoring_revision;
            MarkEdited();
        }
        if (error)
            error->clear();
        return true;
    }

    bool Scene::SetStreamingGroups(const Vector<SceneStreamingConfigurationGroup> &groups, String *error)
    {
        if (_streaming_runtime)
        {
            if (error)
                *error = "Streaming configuration groups cannot be changed on a runtime Scene";
            return false;
        }

        HashMap<Guid, bool, GuidHasher> group_guids;
        HashMap<Guid, bool, GuidHasher> assigned_roots;
        HashMap<String, bool> names;
        for (const auto &group : groups)
        {
            if (group._guid.IsEmpty() || !group_guids.emplace(group._guid, true).second)
            {
                if (error)
                    *error = "Streaming configuration groups require unique nonempty GUIDs";
                return false;
            }
            if (group._name.empty() || !names.emplace(group._name, true).second)
            {
                if (error)
                    *error = "Streaming configuration group names must be nonempty and unique";
                return false;
            }
            if (group._settings.Policy() > EEntityStreamingPolicy::kInherit ||
                !std::isfinite(group._settings._load_distance) || !std::isfinite(group._settings._unload_distance) ||
                group._settings._load_distance < 0.0f || group._settings._unload_distance < 0.0f)
            {
                if (error)
                    *error = std::format("Streaming configuration group {} has invalid policy or distances", group._name);
                return false;
            }
            const bool distance_policy = group._settings.Policy() == EEntityStreamingPolicy::kDistance ||
                (group._settings.Policy() == EEntityStreamingPolicy::kInherit &&
                 _streaming_budget._default_policy == static_cast<u8>(EEntityStreamingPolicy::kDistance));
            const f32 load_distance = group._settings._use_scene_distances ? _streaming_budget._default_load_distance : group._settings._load_distance;
            const f32 unload_distance = group._settings._use_scene_distances ? _streaming_budget._default_unload_distance : group._settings._unload_distance;
            if (distance_policy && unload_distance <= load_distance)
            {
                if (error)
                    *error = std::format("Streaming configuration group {} requires unload distance greater than load distance", group._name);
                return false;
            }
            for (const Guid &root_guid : group._root_guids)
            {
                if (!assigned_roots.emplace(root_guid, true).second)
                {
                    if (error)
                        *error = std::format("Streaming root {} is assigned to more than one configuration group", root_guid.ToString());
                    return false;
                }
                const ECS::Entity entity = FindEntity(root_guid);
                const auto *hierarchy = _register.GetComponent<ECS::CHierarchy>(entity);
                bool is_root = IsValidEntity(entity) && !IsEntityPendingDelete(entity) && hierarchy != nullptr &&
                    hierarchy->_parent == SceneRoot();
                if (!is_root && _streaming_editor && _streaming_authoring_document != nullptr)
                {
                    const auto found = std::find_if(_streaming_authoring_document->_entities.begin(), _streaming_authoring_document->_entities.end(),
                        [&](const SceneEntityDocument &row) { return row._entity_guid == root_guid; });
                    is_root = found != _streaming_authoring_document->_entities.end() && found->_has_hierarchy_component &&
                        found->_hierarchy_component._parent_guid.IsEmpty();
                }
                if (!is_root)
                {
                    if (error)
                        *error = std::format("Streaming configuration group {} references a missing or non-root entity {}",
                                             group._name, root_guid.ToString());
                    return false;
                }
            }
        }

        if (groups.size() != _streaming_groups.size() ||
            !std::equal(groups.begin(), groups.end(), _streaming_groups.begin(), _streaming_groups.end(),
                [](const SceneStreamingConfigurationGroup &left, const SceneStreamingConfigurationGroup &right)
                {
                    return left._guid == right._guid && left._name == right._name &&
                           left._settings._policy == right._settings._policy &&
                           left._settings._use_scene_distances == right._settings._use_scene_distances &&
                           left._settings._load_distance == right._settings._load_distance &&
                           left._settings._unload_distance == right._settings._unload_distance &&
                           left._root_guids == right._root_guids;
                }))
        {
            _streaming_groups = groups;
            ++_streaming_authoring_revision;
            MarkEdited();
        }
        if (error)
            error->clear();
        return true;
    }

    bool Scene::ClearEntityStreamingSettings(const Guid &root_guid)
    {
        if (_streaming_runtime)
            return false;
        if (_streaming_settings.erase(root_guid) != 0u)
        {
            ++_streaming_authoring_revision;
            MarkEdited();
        }
        return true;
    }

    bool Scene::SetEntityStreamingSettings(const Guid &root_guid, const EntityStreamingSettings &settings)
    {
        const bool known_to_streaming_document = _streaming_editor && _streaming_authoring_document != nullptr &&
            std::any_of(_streaming_authoring_document->_entities.begin(), _streaming_authoring_document->_entities.end(),
                [&](const SceneEntityDocument &row) { return row._entity_guid == root_guid; });
        if (_streaming_runtime || root_guid.IsEmpty() || (!HasEntityGuid(root_guid) && !known_to_streaming_document) ||
            settings.Policy() > EEntityStreamingPolicy::kInherit ||
            !std::isfinite(settings._load_distance) || !std::isfinite(settings._unload_distance) ||
            settings._load_distance < 0.0f || settings._unload_distance < 0.0f ||
            (!settings._use_scene_distances && settings._unload_distance <= settings._load_distance))
            return false;
        const ECS::Entity entity = FindEntity(root_guid);
        const auto *hierarchy = _register.GetComponent<ECS::CHierarchy>(entity);
        bool is_root = IsValidEntity(entity) && hierarchy != nullptr && hierarchy->_parent == SceneRoot();
        if (!is_root && _streaming_editor && _streaming_authoring_document != nullptr)
        {
            const auto found = std::find_if(_streaming_authoring_document->_entities.begin(), _streaming_authoring_document->_entities.end(),
                [&](const SceneEntityDocument &row) { return row._entity_guid == root_guid; });
            is_root = found != _streaming_authoring_document->_entities.end() && found->_has_hierarchy_component &&
                found->_hierarchy_component._parent_guid.IsEmpty();
        }
        if (!is_root)
            return false;
        _streaming_settings[root_guid] = settings;
        ++_streaming_authoring_revision;
        MarkEdited();
        return true;
    }

    bool Scene::IsStreamingConfiguredRoot(ECS::Entity entity) const
    {
        const Guid *guid = FindEntityGuid(entity);
        if (guid == nullptr)
            return false;
        const auto settings = _streaming_settings.find(*guid);
        if (settings != _streaming_settings.end() &&
            (settings->second.Policy() != EEntityStreamingPolicy::kInherit || !settings->second._use_scene_distances))
            return true;
        return std::any_of(_streaming_groups.begin(), _streaming_groups.end(), [&](const SceneStreamingConfigurationGroup &group)
        {
            return std::find(group._root_guids.begin(), group._root_guids.end(), *guid) != group._root_guids.end();
        });
    }

    bool Scene::RejectStreamingStructureChange(ECS::Entity entity) const
    {
        if ((!_streaming_runtime && !_streaming_editor) || _entity_mutation_active || !_register.IsAlive(entity))
            return false;
        const bool rejected = _streaming_entities.contains(GetEntityGuid(entity));
        if (rejected)
            LOG_ERROR("Runtime structure changes to streaming groups are unsupported: {}", GetEntityGuid(entity).ToString());
        return rejected;
    }

    void Scene::EndEntityMutation(bool commit)
    {
        AL_ASSERT_MSG(_entity_mutation_active, "No Scene entity mutation is active");
        _entity_mutation_active = false;
        _edit_revision = _mutation_old_edit_revision;
        _structure_revision = _mutation_old_structure_revision;
        const bool streaming_integration = _mutation_streaming_integration;
        _mutation_streaming_integration = false;
        if (!commit)
        {
            _dirty = _mutation_old_dirty;
            _tlas_dirty = _mutation_old_tlas_dirty;
            _mutation_created_streaming_guids.clear();
            _pending_structure_delta = {};
            return;
        }
        if (_streaming_editor)
            for (const Guid &guid : _mutation_created_streaming_guids)
                _streaming_editor_deleted_entities.erase(guid);
        _mutation_created_streaming_guids.clear();
        if (_mutation_structure)
        {
            const u64 previous_revision = _structure_revision;
            ++_structure_revision;
            if (streaming_integration)
                ++_streaming_structure_revision;
            else
                ++_edit_revision;
            SceneStructureDelta delta = std::move(_pending_structure_delta);
            _pending_structure_delta = {};
            delta._from_revision = previous_revision;
            delta._to_revision = _structure_revision;
            std::erase_if(delta._added_entities, [this](ECS::Entity entity) { return !_register.IsAlive(entity); });
            std::erase_if(delta._reparented_entities, [this](ECS::Entity entity) { return !_register.IsAlive(entity); });
            _structure_deltas.push_back(std::move(delta));
            while (_structure_deltas.size() > 128u)
                _structure_deltas.pop_front();
        }
        else
        {
            _pending_structure_delta = {};
        }
        if (_mutation_document_edited && !_mutation_structure && !streaming_integration)
            ++_edit_revision;
        _dirty |= _mutation_geometry_dirty;
        _tlas_dirty |= _mutation_tlas_dirty;
        if (_mutation_document_dirty && !streaming_integration)
            MarkDocumentDirty();
    }

    void Scene::RollbackCreatedEntities(std::span<const ECS::Entity> entities)
    {
        AL_ASSERT_MSG(_entity_mutation_active, "Rollback requires the entity mutation stable point");
        // Unlink every supplied shell before destruction. Never walk/delete a preexisting parent's subtree.
        for (const auto entity : entities)
        {
            if (_register.IsAlive(entity) && entity != _scene_root)
                UnlinkFromParent(entity);
        }
        for (auto it = entities.rbegin(); it != entities.rend(); ++it)
        {
            if (!_register.IsAlive(*it) || *it == _scene_root)
                continue;
            _pending_delete_entities.erase(*it);
            UnregisterEntityGuid(*it);
            _register.Destory(*it);
        }
        std::erase_if(_prepared_assets, [this](const PreparedAssetOwner &entry)
                      { return entry._entity != ECS::kInvalidEntity && !_register.IsAlive(entry._entity); });
        std::erase_if(_pending_structure_delta._added_entities,
                      [this](ECS::Entity entity) { return !_register.IsAlive(entity); });
    }

    void Scene::RetainAssets(Ref<const ResolvedAssetSet> assets, std::span<const ECS::Entity> owners, String owner_key)
    {
        if (owners.empty())
        {
            if (!owner_key.empty())
                throw std::invalid_argument("Scene asset channels require explicit live consumers");
            _prepared_assets.push_back({ECS::kInvalidEntity, std::move(assets)});
            return;
        }
        for (const auto owner : owners)
        {
            AL_ASSERT_MSG(_register.IsAlive(owner), "Prepared resources require live Scene consumers");
        }
        if (!assets)
        {
            std::erase_if(_prepared_assets, [&owners, &owner_key](const PreparedAssetOwner &entry)
            {
                return entry._owner_key == owner_key && std::find(owners.begin(), owners.end(), entry._entity) != owners.end();
            });
            return;
        }
        // Allocate channel strings and destination capacity before replacing any consumer ownership.
        Vector<PreparedAssetOwner> replacements;
        replacements.reserve(owners.size());
        for (const auto owner : owners)
        {
            replacements.push_back({owner, assets, owner_key});
        }
        if (owners.size() > _prepared_assets.max_size() - _prepared_assets.size())
            throw std::length_error("Scene prepared consumer capacity exhausted");
        const size_t required = _prepared_assets.size() + owners.size();
        if (required > _prepared_assets.capacity())
        {
            const size_t growth = _prepared_assets.capacity() <= _prepared_assets.max_size() / 2u
                ? _prepared_assets.capacity() * 2u : _prepared_assets.max_size();
            _prepared_assets.reserve(std::max(required, growth));
        }
        for (auto &replacement : replacements)
        {
            auto found = std::find_if(_prepared_assets.begin(), _prepared_assets.end(),
                                      [&replacement](const PreparedAssetOwner &entry)
                                      { return entry._entity == replacement._entity && entry._owner_key == replacement._owner_key; });
            if (found != _prepared_assets.end())
                found->_assets = std::move(replacement._assets);
            else
                _prepared_assets.push_back(std::move(replacement));
        }
    }

    bool Scene::IsValidEntity(ECS::Entity entity) const
    {
        return _register.IsAlive(entity);
    }

    // =========================================================================
    // Entity GUID identity
    // =========================================================================
    ECS::Entity Scene::FindEntity(const Guid &guid) const
    {
        if (guid.IsEmpty())
            return ECS::kInvalidEntity;
        const auto it = _guid_to_entity.find(guid);
        if (it == _guid_to_entity.end())
            return ECS::kInvalidEntity;
        const ECS::Entity entity = it->second;
        if (!_register.IsAlive(entity))
            return ECS::kInvalidEntity;
        return entity;
    }

    const Guid &Scene::GetEntityGuid(ECS::Entity entity) const
    {
        if (entity == ECS::kInvalidEntity || !_register.IsAlive(entity))
            return Guid::EmptyGuid();
        const auto *id_comp = _register.GetComponent<ECS::PersistentIdComponent>(entity);
        return id_comp ? id_comp->_guid : Guid::EmptyGuid();
    }

    const Guid *Scene::FindEntityGuid(ECS::Entity entity) const
    {
        if (entity == ECS::kInvalidEntity || !_register.IsAlive(entity))
            return nullptr;
        const auto *id_comp = _register.GetComponent<ECS::PersistentIdComponent>(entity);
        return id_comp ? &id_comp->_guid : nullptr;
    }

    bool Scene::HasEntityGuid(const Guid &guid) const
    {
        return _guid_to_entity.contains(guid);
    }

    bool Scene::ValidateEntityGuidIndex() const
    {
        bool is_valid = true;
        for (const auto &[guid, entity] : _guid_to_entity)
        {
            if (!_register.IsAlive(entity))
            {
                LOG_ERROR("ValidateEntityGuidIndex: entry for guid {} points to dead entity {}", guid.ToString(), entity);
                is_valid = false;
                continue;
            }
            const auto *id_comp = _register.GetComponent<ECS::PersistentIdComponent>(entity);
            if (id_comp == nullptr)
            {
                LOG_ERROR("ValidateEntityGuidIndex: entity {} has no PersistentIdComponent but is indexed", entity);
                is_valid = false;
                continue;
            }
            if (!(id_comp->_guid == guid))
            {
                LOG_ERROR("ValidateEntityGuidIndex: entity {} guid {} mismatches index key {}", entity, id_comp->_guid.ToString(), guid.ToString());
                is_valid = false;
            }
        }
        u32 index = 0u;
        for (const auto &id_comp : _register.View<ECS::PersistentIdComponent>())
        {
            const ECS::Entity entity = _register.GetEntity<ECS::PersistentIdComponent>(index++);
            if (!_guid_to_entity.contains(id_comp._guid))
            {
                LOG_ERROR("ValidateEntityGuidIndex: entity {} guid {} is not indexed", entity, id_comp._guid.ToString());
                is_valid = false;
            }
        }
        return is_valid;
    }

    Guid Scene::GenerateUniqueEntityGuid() const
    {
        Guid guid = Guid::Generate();
        while (_guid_to_entity.contains(guid))
        {
            LOG_WARNING("GenerateUniqueEntityGuid: guid collision {}, regenerating", guid.ToString());
            guid = Guid::Generate();
        }
        return guid;
    }

    bool Scene::RegisterEntityGuid(ECS::Entity entity, const Guid &guid)
    {
        if (guid.IsEmpty())
        {
            LOG_ERROR("RegisterEntityGuid: refused to register empty guid for entity {}", entity);
            return false;
        }
        if (!_register.IsAlive(entity))
        {
            LOG_ERROR("RegisterEntityGuid: refused to register guid {} for dead entity {}", guid.ToString(), entity);
            return false;
        }
        const auto it = _guid_to_entity.find(guid);
        if (it != _guid_to_entity.end() && it->second != entity)
        {
            LOG_ERROR("RegisterEntityGuid: guid {} already used by entity {}, refuse to register entity {}", guid.ToString(), it->second, entity);
            return false;
        }
        _guid_to_entity[guid] = entity;
        return true;
    }

    void Scene::UnregisterEntityGuid(ECS::Entity entity)
    {
        const auto *id_comp = _register.GetComponent<ECS::PersistentIdComponent>(entity);
        if (id_comp == nullptr)
            return;
        const auto it = _guid_to_entity.find(id_comp->_guid);
        if (it != _guid_to_entity.end() && it->second == entity)
            _guid_to_entity.erase(it);
    }

    void Scene::RebuildEntityGuidIndex()
    {
        _guid_to_entity.clear();
        u32 index = 0u;
        for (const auto &id_comp : _register.View<ECS::PersistentIdComponent>())
        {
            const ECS::Entity entity = _register.GetEntity<ECS::PersistentIdComponent>(index++);
            if (id_comp._guid.IsEmpty())
                continue;
            if (!_guid_to_entity.emplace(id_comp._guid, entity).second)
                LOG_ERROR("RebuildEntityGuidIndex: duplicate guid {} detected, entity {} dropped", id_comp._guid.ToString(), entity);
        }
    }

    bool Scene::EnsureValidEntityIdentities()
    {
        bool repaired = false;
        // 以 TagComponent 视图近似“所有场景实体”：CreateEntityInternal 会同时添加 Tag 与 PersistentId。
        u32 index = 0u;
        Vector<ECS::Entity> entities;
        for (const auto &tag : _register.View<ECS::TagComponent>())
        {
            entities.push_back(_register.GetEntity<ECS::TagComponent>(index++));
        }
        for (ECS::Entity entity : entities)
        {
            if (IsSceneRoot(entity))
                continue;
            auto *id_comp = _register.GetComponent<ECS::PersistentIdComponent>(entity);
            if (id_comp == nullptr || id_comp->_guid.IsEmpty())
            {
                Guid new_guid = GenerateUniqueEntityGuid();
                if (id_comp == nullptr)
                {
                    _register.AddComponent<ECS::PersistentIdComponent>(entity, new_guid);
                }
                else
                {
                    id_comp->_guid = new_guid;
                }
                LOG_ERROR("EnsureValidEntityIdentities: entity {} had missing/empty guid, generated {}", entity, new_guid.ToString());
                repaired = true;
            }
        }
        RebuildEntityGuidIndex();
        if (repaired)
            return ValidateEntityGuidIndex();
        return true;
    }

    bool Scene::IsDescendantOf(ECS::Entity entity, ECS::Entity potential_ancestor) const
    {
        if (entity == ECS::kInvalidEntity || potential_ancestor == ECS::kInvalidEntity)
            return false;
        if (!_register.IsAlive(entity) || !_register.IsAlive(potential_ancestor))
            return false;

        std::unordered_set<ECS::Entity> visited;
        ECS::Entity current = entity;
        constexpr u32 kMaxIterations = 1024u;
        u32 iterations = 0u;

        while (current != ECS::kInvalidEntity && iterations < kMaxIterations)
        {
            if (!visited.insert(current).second)
            {
                LOG_ERROR("IsDescendantOf: cycle detected at entity {}", current);
                return false;
            }
            if (current == potential_ancestor)
                return true;

            auto *hier = _register.GetComponent<ECS::CHierarchy>(current);
            if (!hier)
                break;
            current = hier->_parent;
            ++iterations;
        }

        if (iterations >= kMaxIterations)
            LOG_ERROR("IsDescendantOf: max iterations exceeded from entity {}", entity);

        return false;
    }

    bool Scene::IsEntityEnabled(ECS::Entity entity) const
    {
        return _register.IsEntityEnabled(entity);
    }

    void Scene::RefreshEntityEnabledInHierarchy(ECS::Entity entity, bool parent_enabled)
    {
        auto *hierarchy = _register.GetComponent<ECS::CHierarchy>(entity);
        if (hierarchy == nullptr)
            return;

        hierarchy->_enabled_in_hierarchy = parent_enabled && hierarchy->_enabled;
        ECS::Entity child = hierarchy->_first_child;
        while (child != ECS::kInvalidEntity)
        {
            const auto *child_hierarchy = _register.GetComponent<ECS::CHierarchy>(child);
            const ECS::Entity next = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
            RefreshEntityEnabledInHierarchy(child, hierarchy->_enabled_in_hierarchy);
            child = next;
        }
    }

    bool Scene::SetEntityEnabled(ECS::Entity entity, bool enabled)
    {
        auto *hierarchy = _register.GetComponent<ECS::CHierarchy>(entity);
        if (hierarchy == nullptr || hierarchy->_enabled == enabled)
            return false;

        hierarchy->_enabled = enabled;
        const bool parent_enabled = hierarchy->_parent == ECS::kInvalidEntity || IsEntityEnabled(hierarchy->_parent);
        RefreshEntityEnabledInHierarchy(entity, parent_enabled);
        MarkDocumentEdited();
        return true;
    }

    bool Scene::UnlinkFromParent(ECS::Entity entity)
    {
        auto *child_hier = _register.GetComponent<ECS::CHierarchy>(entity);
        if (!child_hier || child_hier->_parent == ECS::kInvalidEntity)
            return false;

        ECS::Entity old_parent_entity = child_hier->_parent;
        auto *old_parent_hier = _register.GetComponent<ECS::CHierarchy>(old_parent_entity);
        if (!old_parent_hier)
            return false;

        ECS::Entity prev = child_hier->_prev_sibling;
        ECS::Entity next = child_hier->_next_sibling;

        if (prev != ECS::kInvalidEntity)
        {
            auto *prev_hier = _register.GetComponent<ECS::CHierarchy>(prev);
            if (prev_hier)
                prev_hier->_next_sibling = next;
        }
        else
        {
            old_parent_hier->_first_child = next;
        }

        if (next != ECS::kInvalidEntity)
        {
            auto *next_hier = _register.GetComponent<ECS::CHierarchy>(next);
            if (next_hier)
                next_hier->_prev_sibling = prev;
        }
        if (old_parent_hier->_last_child == entity || next == ECS::kInvalidEntity)
            old_parent_hier->_last_child = prev;

        if (old_parent_hier->_children_num > 0u)
            --old_parent_hier->_children_num;

        child_hier->_parent = ECS::kInvalidEntity;
        child_hier->_prev_sibling = ECS::kInvalidEntity;
        child_hier->_next_sibling = ECS::kInvalidEntity;

        _register.TouchHierarchy();
        return true;
    }

    bool Scene::LinkAsLastChild(ECS::Entity entity, ECS::Entity parent)
    {
        auto *child_hier = _register.GetComponent<ECS::CHierarchy>(entity);
        auto *parent_hier = _register.GetComponent<ECS::CHierarchy>(parent);
        if (!child_hier || !parent_hier)
            return false;

        child_hier->_parent = parent;
        child_hier->_prev_sibling = ECS::kInvalidEntity;
        child_hier->_next_sibling = ECS::kInvalidEntity;

        if (parent_hier->_first_child == ECS::kInvalidEntity)
        {
            parent_hier->_first_child = entity;
            parent_hier->_last_child = entity;
            parent_hier->_children_num = 1u;
        }
        else
        {
            ECS::Entity last_child_entity = parent_hier->_last_child;
            auto *last_child = _register.GetComponent<ECS::CHierarchy>(last_child_entity);
            bool recovered_tail = false;
            size_t sibling_count = 0u;
            if (last_child == nullptr || last_child->_parent != parent
                || last_child->_next_sibling != ECS::kInvalidEntity)
            {
                recovered_tail = true;
                last_child_entity = parent_hier->_first_child;
                last_child = _register.GetComponent<ECS::CHierarchy>(last_child_entity);
                while (last_child && last_child->_next_sibling != ECS::kInvalidEntity)
                {
                    if (++sibling_count > _register.EntityNum())
                    {
                        child_hier->_parent = ECS::kInvalidEntity;
                        LOG_ERROR("Scene::LinkAsLastChild found a cyclic sibling chain at parent {}", parent);
                        return false;
                    }
                    last_child_entity = last_child->_next_sibling;
                    last_child = _register.GetComponent<ECS::CHierarchy>(last_child_entity);
                }
            }
            if (!last_child || last_child->_parent != parent)
            {
                child_hier->_parent = ECS::kInvalidEntity;
                return false;
            }
            last_child->_next_sibling = entity;
            child_hier->_prev_sibling = last_child_entity;
            parent_hier->_last_child = entity;
            if (recovered_tail)
                parent_hier->_children_num = static_cast<u32>(sibling_count + 2u);
            else
                ++parent_hier->_children_num;
        }

        _register.TouchHierarchy();
        return true;
    }

    void Scene::CollectSubtreePostOrder(ECS::Entity root, Vector<ECS::Entity>& result) const
    {
        auto *hier = _register.GetComponent<ECS::CHierarchy>(root);
        if (!hier)
        {
            result.push_back(root);
            return;
        }

        ECS::Entity child = hier->_first_child;
        while (child != ECS::kInvalidEntity)
        {
            ECS::Entity next = child;
            auto *child_hier = _register.GetComponent<ECS::CHierarchy>(child);
            if (child_hier)
                next = child_hier->_next_sibling;
            CollectSubtreePostOrder(child, result);
            child = next;
        }

        result.push_back(root);
    }

    // =========================================================================
    // Public Hierarchy API
    // =========================================================================
    bool Scene::Reparent(ECS::Entity child, ECS::Entity new_parent, bool keep_world_transform)
    {
        if (RejectStreamingStructureChange(child) || RejectStreamingStructureChange(new_parent))
            return false;
        if (new_parent == ECS::kInvalidEntity && _scene_root != ECS::kInvalidEntity)
            new_parent = _scene_root;

        // --- Validation ---
        if (child == ECS::kInvalidEntity)
            return false;
        if (!_register.IsAlive(child))
            return false;
        if (child == _scene_root)
            return false;
        if (!_register.HasComponent<ECS::CHierarchy>(child))
            return false;
        if (new_parent != ECS::kInvalidEntity)
        {
            if (!_register.IsAlive(new_parent))
                return false;
            if (!_register.HasComponent<ECS::CHierarchy>(new_parent))
                return false;
        }

        // child cannot be its own parent
        if (child == new_parent)
            return false;

        // new_parent must not be in child's subtree
        if (new_parent != ECS::kInvalidEntity && IsDescendantOf(new_parent, child))
            return false;

        // Check current parent — if already correct, no-op
        auto *child_hier = _register.GetComponent<ECS::CHierarchy>(child);
        if (child_hier->_parent == new_parent)
            return true;
        // Prepared document restore and scheduler integration already own the validated entity mutation boundary.
        if (!_entity_mutation_active && IsStreamingConfiguredRoot(child))
        {
            LOG_ERROR("Cannot reparent a configured streaming root; remove its streaming configuration first: {}",
                      GetEntityGuid(child).ToString());
            return false;
        }

        // --- Save world transform ---
        auto *child_transf = _register.GetComponent<ECS::TransformComponent>(child);
        Transform old_world;
        bool has_transform = (child_transf != nullptr);
        if (has_transform)
            old_world = Transform::FromMatrix(child_transf->_world_matrix);

        // --- Unlink from old parent ---
        UnlinkFromParent(child);

        // --- Link to new parent ---
        if (new_parent != ECS::kInvalidEntity)
        {
            LinkAsLastChild(child, new_parent);

            auto *parent_transf = _register.GetComponent<ECS::TransformComponent>(new_parent);
            if (parent_transf)
            {
                child_hier->_inv_matrix_attach = Math::MatrixInverse(parent_transf->_world_matrix);
            }
        }

        // --- Restore world transform ---
        if (keep_world_transform && has_transform)
        {
            Matrix4x4f local_matrix = Transform::ToMatrix(old_world);
            if (new_parent != ECS::kInvalidEntity)
            {
                if (auto *parent_transf = _register.GetComponent<ECS::TransformComponent>(new_parent))
                    local_matrix = local_matrix * Math::MatrixInverse(parent_transf->_world_matrix);
            }
            child_transf->_local_transform = Transform::FromMatrix(local_matrix);
            child_transf->_local_dirty = true;
            child_transf->_world_dirty = true;
        }

        const bool parent_enabled = new_parent == ECS::kInvalidEntity || IsEntityEnabled(new_parent);
        RefreshEntityEnabledInHierarchy(child, parent_enabled);
        if (new_parent != SceneRoot())
        {
            const Guid *guid = FindEntityGuid(child);
            if (guid != nullptr)
            {
                const auto settings = _streaming_settings.find(*guid);
                if (settings != _streaming_settings.end() && settings->second.Policy() == EEntityStreamingPolicy::kInherit &&
                    settings->second._use_scene_distances)
                {
                    _streaming_settings.erase(settings);
                    ++_streaming_authoring_revision;
                }
            }
        }
        _pending_structure_delta._reparented_entities.push_back(child);
        TouchStructure(false);
        return true;
    }

    bool Scene::RestoreHierarchy(ECS::Entity child, const ECS::CHierarchy &before, const Transform *local_transform)
    {
        if (RejectStreamingStructureChange(child) || RejectStreamingStructureChange(before._parent))
            return false;
        if (!_entity_mutation_active && IsStreamingConfiguredRoot(child) && before._parent != SceneRoot())
            return false;
        if (!_register.IsAlive(child) || child == _scene_root || before._prev_sibling == child || before._next_sibling == child)
            return false;
        auto *hierarchy = _register.GetComponent<ECS::CHierarchy>(child);
        auto *transform = _register.GetComponent<ECS::TransformComponent>(child);
        if (hierarchy == nullptr || (local_transform != nullptr && transform == nullptr))
            return false;
        auto *parent = _register.IsAlive(before._parent) ? _register.GetComponent<ECS::CHierarchy>(before._parent) : nullptr;
        auto *previous = _register.IsAlive(before._prev_sibling) ? _register.GetComponent<ECS::CHierarchy>(before._prev_sibling) : nullptr;
        const auto *original_next = _register.IsAlive(before._next_sibling) ? _register.GetComponent<ECS::CHierarchy>(before._next_sibling) : nullptr;
        if (before._parent == ECS::kInvalidEntity)
        {
            if (before._prev_sibling != ECS::kInvalidEntity || before._next_sibling != ECS::kInvalidEntity)
                return false;
        }
        else
        {
            if (parent == nullptr || before._parent == child || IsEntityPendingDelete(before._parent) || IsDescendantOf(before._parent, child))
                return false;
            if (before._prev_sibling != ECS::kInvalidEntity &&
                (previous == nullptr || previous->_parent != before._parent || IsEntityPendingDelete(before._prev_sibling)))
                return false;
            if (before._next_sibling != ECS::kInvalidEntity &&
                (original_next == nullptr || original_next->_parent != before._parent || IsEntityPendingDelete(before._next_sibling)))
                return false;
            // Pending deletions remain linked until the Scene safe point. Check adjacency among surviving siblings,
            // then insert into the physical chain without removing or relinking pending entities.
            ECS::Entity candidate = previous ? previous->_next_sibling : parent->_first_child;
            size_t visited = 0u;
            while (candidate != ECS::kInvalidEntity && (candidate == child || IsEntityPendingDelete(candidate)))
            {
                const auto *candidate_hierarchy = _register.GetComponent<ECS::CHierarchy>(candidate);
                if (candidate_hierarchy == nullptr || candidate_hierarchy->_parent != before._parent || ++visited > _register.EntityNum())
                    return false;
                candidate = candidate_hierarchy->_next_sibling;
            }
            if (candidate != before._next_sibling)
                return false;
        }
        if (hierarchy->_parent != ECS::kInvalidEntity && !UnlinkFromParent(child))
            return false;
        const ECS::Entity next_entity = parent ? (previous ? previous->_next_sibling : parent->_first_child) : ECS::kInvalidEntity;
        auto *next = next_entity != ECS::kInvalidEntity ? _register.GetComponent<ECS::CHierarchy>(next_entity) : nullptr;
        hierarchy->_parent = before._parent;
        hierarchy->_prev_sibling = before._prev_sibling;
        hierarchy->_next_sibling = next_entity;
        hierarchy->_inv_matrix_attach = before._inv_matrix_attach;
        if (parent != nullptr)
        {
            if (previous != nullptr)
                previous->_next_sibling = child;
            else
                parent->_first_child = child;
            if (next != nullptr)
                next->_prev_sibling = child;
            else
                parent->_last_child = child;
            ++parent->_children_num;
        }
        if (local_transform != nullptr)
        {
            transform->SetLocalTransform(*local_transform);
            transform->_local_dirty = true;
            transform->_world_dirty = true;
        }
        if (before._parent != SceneRoot())
        {
            const Guid *guid = FindEntityGuid(child);
            if (guid != nullptr)
            {
                const auto settings = _streaming_settings.find(*guid);
                if (settings != _streaming_settings.end() && settings->second.Policy() == EEntityStreamingPolicy::kInherit &&
                    settings->second._use_scene_distances)
                {
                    _streaming_settings.erase(settings);
                    ++_streaming_authoring_revision;
                }
            }
        }
        RefreshEntityEnabledInHierarchy(child, before._parent == ECS::kInvalidEntity || IsEntityEnabled(before._parent));
        _register.TouchHierarchy();
        _pending_structure_delta._reparented_entities.push_back(child);
        TouchStructure(false);
        return true;
    }

    bool Scene::Detach(ECS::Entity child, bool keep_world_transform)
    {
        return Reparent(child, ECS::kInvalidEntity, keep_world_transform);
    }

    void Scene::EnqueueSceneCommand(ISceneCommand *command, bool undo)
    {
        if (command == nullptr)
            return;
        _pending_scene_commands.push_back({command, undo});
    }

    void Scene::ProcessSceneCommands()
    {
        if (_pending_scene_commands.empty())
            return;

        Vector<QueuedSceneCommand> pending = std::move(_pending_scene_commands);
        _pending_scene_commands.clear();
        for (const auto &entry: pending)
        {
            if (entry._command == nullptr)
                continue;
            if (entry._undo)
                entry._command->Undo(*this);
            else
                entry._command->Execute(*this);
        }
    }

    bool Scene::RenameEntity(ECS::Entity entity, const String& new_name)
    {
        if (!_register.IsAlive(entity))
            return false;
        auto *tag = _register.GetComponent<ECS::TagComponent>(entity);
        if (!tag || tag->_name == new_name)
            return false;
        tag->_name = new_name;
        TouchStructure(false);
        return true;
    }

    // --- Old Detach (non-static wrapper removed, now inline in header) ---
    const Vector<ECS::Entity> &Scene::EntityView() const
    {
        return _register.EntityView<ECS::CHierarchy>();
    }

    ECS::Entity Scene::CreateEntityInternal(String name, const Guid &requested_guid, bool attach_to_scene_root)
    {
        if ((_streaming_runtime || _streaming_editor) && !_entity_mutation_active && _streaming_entities.contains(requested_guid))
            throw std::logic_error("Cannot create a streaming entity outside its group integration");
        const ECS::Entity entity = _register.Create();
        try
        {
            const Guid guid = requested_guid.IsValid() ? requested_guid : GenerateUniqueEntityGuid();
            _register.AddComponent<ECS::PersistentIdComponent>(entity, guid);
            if (!RegisterEntityGuid(entity, guid))
                throw std::runtime_error("Scene entity GUID is already registered");
            if (_streaming_editor && _entity_mutation_active)
                _mutation_created_streaming_guids.push_back(guid);
            if (name.empty())
                name = AcquireName();
            _register.AddComponent<ECS::TagComponent>(entity, name);
            _register.AddComponent<ECS::TransformComponent>(entity);
            _register.AddComponent<ECS::CHierarchy>(entity);
            if (attach_to_scene_root && _scene_root != ECS::kInvalidEntity)
                LinkAsLastChild(entity, _scene_root);
            _pending_structure_delta._added_entities.push_back(entity);
            return entity;
        }
        catch (...)
        {
            UnlinkFromParent(entity);
            UnregisterEntityGuid(entity);
            _register.Destory(entity);
            throw;
        }
    }

    ECS::Entity Scene::AddObject(Ref<Mesh> mesh, Ref<Material> mat)
    {
        ECS::Entity obj = CreateEntityInternal("", Guid::EmptyGuid(), true);
        auto &comp = _register.AddComponent<ECS::StaticMeshComponent>(obj);
        comp._p_mesh = mesh ? mesh : Mesh::s_plane.lock();
        comp._transformed_aabbs.resize(comp._p_mesh->SubmeshCount() + 1);
        comp._p_mats.emplace_back(mat ? mat : Material::s_standard_defered_lit.lock());
        TouchStructure();
        return obj;
    }
    ECS::Entity Scene::AddObject(Ref<Mesh> mesh, const Vector<Ref<Material>> &mats)
    {
        ECS::Entity obj = CreateEntityInternal("", Guid::EmptyGuid(), true);
        auto &comp = _register.AddComponent<ECS::StaticMeshComponent>(obj);
        comp._p_mesh = mesh ? mesh : Mesh::s_plane.lock();
        comp._transformed_aabbs.resize(comp._p_mesh->SubmeshCount() + 1);
        comp._p_mats = mats;
        TouchStructure();
        return obj;
    }
    ECS::Entity Scene::AddObject(String name)
    {
        const ECS::Entity entity = CreateEntityInternal(std::move(name), Guid::EmptyGuid(), true);
        TouchStructure(false);
        return entity;
    }
    ECS::Entity Scene::AddObject(String name, const Guid &requested_guid, bool attach_to_scene_root)
    {
        const ECS::Entity entity = CreateEntityInternal(std::move(name), requested_guid, attach_to_scene_root);
        TouchStructure(false);
        return entity;
    }
    ECS::Entity Scene::DuplicateEntity(ECS::Entity e)
    {
        ECS::Entity new_one = EntitySerializer::CloneSubtree(*this, e);
        LOG_INFO("Duplicate entity {}", e);
        TouchStructure();
        return new_one;
    }
    ECS::Entity Scene::Pick(const Ray &ray)
    {
        ECS::Entity closest_entity = ECS::kInvalidEntity;
        u32 comp_index = 0;
        for (auto &comp: _register.View<Ailu::ECS::StaticMeshComponent>())
        {
            if (closest_entity != ECS::kInvalidEntity)
                break;
            auto &aabbs = comp._transformed_aabbs;
            if (!AABB::Intersect(aabbs[0], ray))
            {
                ++comp_index;
                continue;
            }
            for (int i = 1; i < aabbs.size(); i++)
            {
                if (AABB::Intersect(aabbs[i], ray))
                {
                    closest_entity = _register.GetEntity<Ailu::ECS::StaticMeshComponent>(comp_index);
                    LOG_INFO("Pick entity {} with name {}", closest_entity, _register.GetComponent<ECS::TagComponent>(closest_entity)->_name);
                }
            }
            ++comp_index;
        }
        return closest_entity;
    }
    bool Scene::IsEntityPendingDelete(ECS::Entity entity) const
    {
        // Removing an ancestor also cancels callbacks for descendants before the queued destruction boundary.
        for (u32 depth = 0; entity != ECS::kInvalidEntity && depth < ECS::kMaxEntityCapacity; ++depth)
        {
            if (_pending_delete_entities.contains(entity)) return true;
            const auto *hierarchy = _register.GetComponent<ECS::CHierarchy>(entity);
            if (!hierarchy) break;
            entity = hierarchy->_parent;
        }
        return false;
    }
    void Scene::RemoveObject(ECS::Entity entity)
    {
        if (RejectStreamingStructureChange(entity))
            return;
        if (entity == _scene_root)
            return;
        if (!_entity_mutation_active && IsStreamingConfiguredRoot(entity))
        {
            LOG_ERROR("Cannot delete a configured streaming root; remove its streaming configuration first: {}",
                      GetEntityGuid(entity).ToString());
            return;
        }
        if (_streaming_editor && !_entity_mutation_active)
        {
            Vector<ECS::Entity> subtree;
            CollectSubtreePostOrder(entity, subtree);
            for (const ECS::Entity member : subtree)
            {
                if (const Guid *guid = FindEntityGuid(member))
                    _streaming_editor_deleted_entities.insert(*guid);
            }
        }
        _pending_delete_entities.emplace(entity);
    }
    bool Scene::DiscardUnpublishedEntity(ECS::Entity entity)
    {
        if ((Application::Instance() != nullptr && !Application::IsMainThread()) || !IsValidEntity(entity) ||
            IsSceneRoot(entity) || IsEntityPendingDelete(entity))
        {
            return false;
        }
        const auto *hierarchy = _register.GetComponent<ECS::CHierarchy>(entity);
        if (hierarchy == nullptr || hierarchy->_first_child != ECS::kInvalidEntity || hierarchy->_last_child != ECS::kInvalidEntity ||
            hierarchy->_children_num != 0u)
        {
            return false;
        }
        for (const auto type : _register.GetEntityComponentTypes(entity))
        {
            if (type != ECS::GetComponentTypeId<ECS::TagComponent>() && type != ECS::GetComponentTypeId<ECS::PersistentIdComponent>() &&
                type != ECS::GetComponentTypeId<ECS::TransformComponent>() && type != ECS::GetComponentTypeId<ECS::CHierarchy>())
            {
                return false;
            }
        }
        _register.WaitForSystems();
        if (hierarchy->_parent != ECS::kInvalidEntity && !UnlinkFromParent(entity))
        {
            return false;
        }
        UnregisterEntityGuid(entity);
        _register.Destory(entity);
        std::erase(_pending_structure_delta._added_entities, entity);
        _pending_structure_delta._removed_entities.push_back(entity);
        TouchStructure();
        return true;
    }

    void Scene::DeletePendingEntities()
    {
        if (_pending_delete_entities.empty())
            return;

        // Step 1: Collect all entities to delete (roots + all descendants), post-order
        std::unordered_set<ECS::Entity> all_to_delete;
        Vector<ECS::Entity> delete_order;

        for (ECS::Entity root : _pending_delete_entities)
        {
            if (root == _scene_root)
                continue;
            if (all_to_delete.contains(root))
                continue;
            Vector<ECS::Entity> subtree;
            CollectSubtreePostOrder(root, subtree);
            for (ECS::Entity entity : subtree)
            {
                if (all_to_delete.insert(entity).second)
                    delete_order.push_back(entity);
            }
        }

        // Step 2: Unlink roots whose parent is NOT being deleted
        for (ECS::Entity root : _pending_delete_entities)
        {
            if (root == _scene_root)
                continue;
            auto *hier = _register.GetComponent<ECS::CHierarchy>(root);
            if (hier && hier->_parent != ECS::kInvalidEntity && !all_to_delete.contains(hier->_parent))
                UnlinkFromParent(root);
        }

        // Step 3: Destroy from leaves to root (post-order)
        for (ECS::Entity actor : delete_order)
        {
            if (!_register.IsAlive(actor))
                continue;
            if (auto *script_comp = _register.GetComponent<ECS::ScriptComponent>(actor))
            {
                ScriptSystem::Get().DestroyComponent(this, actor, *script_comp);
            }
            const Guid *guid = FindEntityGuid(actor);
            if (guid != nullptr)
                _streaming_settings.erase(*guid);
            UnregisterEntityGuid(actor);
            _register.Destory(actor);
            _pending_structure_delta._removed_entities.push_back(actor);
        }

        // Release demand only after the owning entity (including its script/component consumers) is actually destroyed.
        std::erase_if(_prepared_assets, [this](const PreparedAssetOwner &entry)
                      { return entry._entity != ECS::kInvalidEntity && !_register.IsAlive(entry._entity); });
        _pending_delete_entities.clear();
        TouchStructure();
    }

    void Scene::Clear()
    {
        if (_streaming_editor)
        {
            LOG_ERROR("Cannot clear a partially streamed Edit Scene; disable streaming and wait for all groups to load first");
            return;
        }
        _register.WaitForSystems();
        if (auto *physics = _register.GetSystem<ECS::Physics3DSystem>()) physics->Clear(_register);
        Vector<ECS::Entity> entities;
        u32 index = 0u;
        for (const auto &id_comp : _register.View<ECS::PersistentIdComponent>())
        {
            entities.push_back(_register.GetEntity<ECS::PersistentIdComponent>(index++));
        }
        for (ECS::Entity entity : entities)
        {
            if (auto *script_comp = _register.GetComponent<ECS::ScriptComponent>(entity))
                ScriptSystem::Get().DestroyComponent(this, entity, *script_comp);
            UnlinkFromParent(entity);
            UnregisterEntityGuid(entity);
            _register.Destory(entity);
        }
        _guid_to_entity.clear();
        const bool had_streaming_authoring = !_streaming_settings.empty() || !_streaming_groups.empty();
        _streaming_settings.clear();
        _streaming_groups.clear();
        // Release demand only after the owning entity (including its script/component consumers) is actually destroyed.
        std::erase_if(_prepared_assets, [this](const PreparedAssetOwner &entry)
                      { return entry._entity != ECS::kInvalidEntity && !_register.IsAlive(entry._entity); });
        _pending_delete_entities.clear();
        _wind_field_snapshot = {};
        _wind_updated_in_update = false;
        _weather_runtime._controller.reset();
        _weather_runtime._preset_applied = Guid::EmptyGuid();
        _weather_runtime._wind_was_active = false;
        if (had_streaming_authoring)
            ++_streaming_authoring_revision;
        _pending_structure_delta._requires_full_refresh = true;
        TouchStructure();
    }

    void Scene::BeginUpdate()
    {
        ProcessSceneCommands();
    }

    void Scene::BeginLateUpdate()
    {
    }

    bool Scene::SetPhysics3DCollisionConfig(const Physics3DCollisionConfig &configuration, String &error)
    {
        const auto validation = Physics3DWorld::ValidateCollisionConfig(configuration);
        if (!validation)
        {
            error = validation._message;
            return false;
        }
        if (configuration._names == _physics3d_collision_config._names && configuration._masks == _physics3d_collision_config._masks)
        {
            error.clear();
            return true;
        }
        try
        {
            auto staged = configuration;
            if (auto *physics = _register.GetSystem<ECS::Physics3DSystem>())
            {
                const auto result = physics->SetAuthoredCollisionConfig(staged);
                if (!result)
                {
                    error = result._message;
                    return false;
                }
            }
            using std::swap;
            swap(_physics3d_collision_config, staged);
        }
        catch (const std::bad_alloc &)
        {
            error = "Scene collision configuration allocation failed";
            return false;
        }
        MarkEdited();
        error.clear();
        return true;
    }

    ECS::Physics3DSystem *Scene::EnablePhysics3D(Physics3DRuntime &runtime)
    {
        if (!_register.GetSystem<ECS::TransformSystem>())
        {
            ECS::Signature signature;
            signature.set(_register.GetComponentTypeID<ECS::TransformComponent>());
            _register.RegisterSystem<ECS::TransformSystem>(signature);
        }
        auto *physics = _register.GetSystem<ECS::Physics3DSystem>();
        if (!physics)
        {
            ECS::Signature signature;
            signature.set(_register.GetComponentTypeID<ECS::TransformComponent>());
            // The existing Physics3DSystem owns either ordinary bodies or virtual characters.
            // Its native synchronization filters the actual component candidates.
            physics = _register.RegisterSystem<ECS::Physics3DSystem>(signature);
            for (ECS::Entity entity : _register.EntityView<ECS::TransformComponent>()) _register.EntitySignatureChanged(entity);
        }
        physics->Initialize(runtime, _scene_root, this);
        return physics;
    }

    void Scene::SetPhysics3DSimulating(bool simulating)
    {
        if (auto *physics = _register.GetSystem<ECS::Physics3DSystem>())
        {
            if (simulating) physics->SetSimulating(true);
            else physics->Clear(_register);
        }
    }

    void Scene::FixedUpdate(f32 fixed_delta_time)
    {
        if (_fixed_updating) return;
        _fixed_updating = true;
        struct FixedGuard { bool &_flag; ~FixedGuard() { _flag = false; } } guard{_fixed_updating};
        BeginUpdate();

        // Resolve pending frame/editor edits before capturing the fixed-step starting state.
        auto *transform_system = _register.GetSystem<ECS::TransformSystem>();
        if (transform_system != nullptr)
            transform_system->Update(_register, fixed_delta_time);
        for (auto &transform: _register.View<ECS::TransformComponent>())
        {
            transform._render_world_settled = false;
            transform._prev_world_matrix = transform._world_matrix;
            transform._prev_position = transform._position;
            transform._prev_rotation = transform._rotation;
            transform._prev_scale = transform._scale;
        }

        if (auto *physics_2d_system = _register.GetSystem<ECS::Physics2DSystem>())
            physics_2d_system->Synchronize(_register);

        if (auto *physics = _register.GetSystem<ECS::Physics3DSystem>(); physics && physics->IsSimulating()) physics->Synchronize(_register);
        UpdateFixedScripts(fixed_delta_time);
        _register.ExecutePhase(ECS::ESystemPhase::kPrePhysics, fixed_delta_time);
        _register.FlushDestroy();
        DeletePendingEntities();
        _register.ExecutePhase(ECS::ESystemPhase::kPhysics, fixed_delta_time);
        _register.ExecutePhase(ECS::ESystemPhase::kPostPhysics, fixed_delta_time);
        if (transform_system != nullptr)
            transform_system->UpdateFixed(_register);
    }

    void Scene::UpdateFixedScripts(f32 fixed_delta_time)
    {
        if (!Application::Instance() || !Application::Get()._is_playing_mode || Application::Get().IsCpuOnly())
            return;

        auto &reg = _register;
        u32 index = 0;
        for (auto &component: reg.View<ECS::ScriptComponent>())
        {
            const ECS::Entity entity = reg.GetEntity<ECS::ScriptComponent>(index++);
            ScriptSystem::Get().FixedUpdateComponent(this, entity, component, fixed_delta_time);
        }
    }

    void Scene::UpdateScripts(f32 delta_time)
    {
        if (!Application::Instance() || !Application::Get()._is_playing_mode || Application::Get().IsCpuOnly())
            return;

        auto &reg = _register;
        u32 index = 0;
        for (auto &component: reg.View<ECS::ScriptComponent>())
        {
            const ECS::Entity entity = reg.GetEntity<ECS::ScriptComponent>(index++);
            ScriptSystem::Get().UpdateComponent(this, entity, component, delta_time);
        }
    }

    void Scene::UpdateLateScripts(f32 delta_time, f32 render_alpha)
    {
        if (!Application::Instance() || !Application::Get()._is_playing_mode || Application::Get().IsCpuOnly())
            return;

        auto &reg = _register;
        u32 index = 0;
        for (auto &component: reg.View<ECS::ScriptComponent>())
        {
            const ECS::Entity entity = reg.GetEntity<ECS::ScriptComponent>(index++);
            ScriptSystem::Get().LateUpdateComponent(this, entity, component, delta_time, render_alpha);
        }
    }

    void Scene::UpdateRenderTransforms(f32 render_alpha)
    {
        const f32 clamped_alpha = std::clamp(render_alpha, 0.0f, 1.0f);
        for (auto &transform: _register.View<ECS::TransformComponent>())
        {
            //这里是一个小热点
            const bool has_history = transform._world_version > 1u;
            const bool unchanged = transform._prev_position == transform._position &&
                                   transform._prev_rotation == transform._rotation &&
                                   transform._prev_scale == transform._scale;
            const bool is_static_now = !has_history || transform._reset_render_interpolation || unchanged;
            if (is_static_now && transform._render_world_settled)
            {
                transform._prev_render_world_matrix = transform._render_world_matrix;
                transform._reset_render_interpolation = false;
                continue;
            }

            // Mixing identical snapshots can round differently as alpha changes and spuriously dirty the TLAS.
            const Transform render_transform = has_history && !transform._reset_render_interpolation && !unchanged
                                                   ? Transform::Mix(
                                                           Transform(transform._prev_position, transform._prev_rotation, transform._prev_scale),
                                                           Transform(transform._position, transform._rotation, transform._scale),
                                                           clamped_alpha)
                                                   : Transform(transform._position, transform._rotation, transform._scale);

            transform._prev_render_world_matrix = transform._render_world_matrix;
            transform._render_position = render_transform._position;
            transform._render_rotation = render_transform._rotation;
            transform._render_scale = render_transform._scale;
            Transform::ToMatrix(render_transform, transform._render_world_matrix);

            if (!has_history)
                transform._prev_render_world_matrix = transform._render_world_matrix;
            else if (transform._reset_render_interpolation)
                transform._prev_render_world_matrix = transform._render_world_matrix;
            ++transform._render_world_version;
            transform._render_world_settled = unchanged || !has_history || transform._reset_render_interpolation;
            transform._reset_render_interpolation = false;
        }
    }

    void Scene::UpdateBounds()
    {
        CpuDiagnosticScope diagnostic_scope("scene.update_bounds");
        PROFILE_BLOCK_CPU("scene.update_bounds");
        auto &reg = _register;
        u32 index = 0;
        u32 renderable_count = 0u;
        u32 aabb_count = 0u;
        for (auto &component: reg.View<ECS::StaticMeshComponent>())
        {
            const ECS::Entity entity = reg.GetEntity<ECS::StaticMeshComponent>(index);
            if (!IsEntityEnabled(entity) || !reg.IsComponentEnabled<ECS::StaticMeshComponent>(entity))
            {
                ++index;
                continue;
            }
            if (component._p_mesh)
            {
                const auto *transform = reg.GetComponent<ECS::StaticMeshComponent, ECS::TransformComponent>(index);
                auto &bound_box = component._p_mesh->BoundBox();
                const TlasRenderable renderable{entity, component._p_mesh.get(), component._p_mesh->SubmeshCount(),
                                                component._p_mesh->GeometryRevision()};
                bool geometry_changed = false;
                if (renderable_count == _tlas_renderables.size())
                {
                    _tlas_renderables.push_back(renderable);
                    _tlas_dirty = true;
                    _dirty = true;
                    geometry_changed = true;
                }
                else
                {
                    auto &previous = _tlas_renderables[renderable_count];
                    if (previous._entity != entity || previous._mesh != renderable._mesh ||
                        previous._submesh_count != renderable._submesh_count || previous._geometry_revision != renderable._geometry_revision)
                    {
                        _tlas_dirty = true;
                        _dirty = true;
                        geometry_changed = true;
                    }
                    previous = renderable;
                }
                ++renderable_count;
                const u64 render_version = transform->GetRenderWorldVersion();
                const bool bounds_unchanged = !geometry_changed && component._cached_bounds_mesh == component._p_mesh.get() &&
                                              component._cached_bounds_render_version == render_version &&
                                              component._transformed_aabbs.size() == bound_box.size();
                if (component._transformed_aabbs.size() != bound_box.size())
                {
                    component._transformed_aabbs.resize(bound_box.size());
                    _tlas_dirty = true;
                    _dirty = true;
                }
                if (!bounds_unchanged)
                {
                    for (i32 i = 0; i < bound_box.size(); ++i)
                    {
                        const auto transformed_aabb = bound_box[i] * transform->GetRenderWorldMatrix();
                        auto &previous = component._transformed_aabbs[i];
                        if (!(previous._min == transformed_aabb._min) || !(previous._max == transformed_aabb._max))
                            _tlas_dirty = true;
                        previous = transformed_aabb;
                    }
                    component._cached_bounds_mesh = component._p_mesh.get();
                    component._cached_bounds_render_version = render_version;
                }
                if (component._cached_inv_render_version != render_version)
                {
                    component._cached_world_to_local = MatrixInverse(transform->GetRenderWorldMatrix());
                    const Vector3f scale = transform->_local_transform._scale;
                    component._cached_inv_scale = Vector3f::kOne / scale;
                    component._cached_inv_render_version = render_version;
                }
                if (!bound_box.empty())
                    aabb_count += static_cast<u32>(bound_box.size() - 1u);
            }
            ++index;
        }
        if (renderable_count != _tlas_renderables.size() || aabb_count != _last_tlas_renderable_count)
        {
            _tlas_dirty = true;
            _dirty = true;
        }
        _tlas_renderables.resize(renderable_count);
        _last_tlas_renderable_count = aabb_count;

        index = 0;
        for (auto &component: reg.View<ECS::CSkeletonMesh>())
        {
            const ECS::Entity entity = reg.GetEntity<ECS::CSkeletonMesh>(index);
            if (!IsEntityEnabled(entity) || !reg.IsComponentEnabled<ECS::CSkeletonMesh>(entity))
            {
                ++index;
                continue;
            }
            if (component._p_mesh)
            {
                const auto *transform = reg.GetComponent<ECS::CSkeletonMesh, ECS::TransformComponent>(index);
                auto &bound_box = component._p_mesh->BoundBox();
                component._transformed_aabbs.resize(bound_box.size());
                for (i32 i = 0; i < bound_box.size(); ++i)
                    component._transformed_aabbs[i] = bound_box[i] * transform->GetRenderWorldMatrix();
            }
            ++index;
        }
    }

    void Scene::UpdateCameras()
    {
        auto &reg = _register;
        Camera::sMain = FindMainCamera();
        // CPU-only SceneMgr callers can prepare edit previews without creating an Application.
        if (Application::Instance() && Application::Get()._is_playing_mode && Camera::sMain != nullptr)
            Camera::sCurrent = Camera::sMain;
        u32 index = 0;
        for (auto &component: reg.View<ECS::CCamera>())
        {
            const ECS::Entity entity = reg.GetEntity<ECS::CCamera>(index);
            auto transform = reg.GetComponent<ECS::CCamera, ECS::TransformComponent>(index++);
            if (!IsEntityEnabled(entity) || !reg.IsComponentEnabled<ECS::CCamera>(entity))
                continue;
            const auto &world_matrix = transform->GetWorldMatrix();
            component._camera.Position(Vector3f(world_matrix[3][0], world_matrix[3][1], world_matrix[3][2]));
            component._camera.Rotation(transform->GetRotation());
            component._camera.RecalculateMatrix(true);
        }
    }

    Camera *Scene::FindMainCamera()
    {
        auto &reg = _register;
        u32 index = 0;
        for (auto &camera : reg.View<ECS::CCamera>())
        {
            const ECS::Entity entity = reg.GetEntity<ECS::CCamera>(index++);
            const auto *tag = reg.GetComponent<ECS::TagComponent>(entity);
            if (tag != nullptr && tag->_tag == "MainCamera" && IsEntityEnabled(entity) &&
                reg.IsComponentEnabled<ECS::CCamera>(entity))
                return &camera._camera;
        }
        return nullptr;
    }

    void Scene::UpdateAccelerationStructures()
    {
        if (!_tlas_dirty)
        {
            ++_tlas_skipped_rebuild_count;
            CpuDiagnosticCollector::Count("scene.tlas_rebuild_skipped");
            return;
        }
        if (RebuildBVHTree())
        {
            _tlas_dirty = false;
            ++_tlas_rebuild_count;
            CpuDiagnosticCollector::Count("scene.tlas_rebuild_completed");
        }
    }

    void Scene::UpdateGpuSceneIfNeeded()
    {
        if (!_dirty)
        {
            CpuDiagnosticCollector::Count("scene.gpu_scene_rebuild_skipped");
            return;
        }

        UpdateGpuScene();
        _dirty = false;
    }

    void Scene::EnsureSoftwareRayTracingData()
    {
        AL_ASSERT(Application::Instance() == nullptr || Application::IsMainThread());
        std::unordered_set<Render::Mesh *> pending_meshes;
        Vector<Render::Mesh *> meshes_to_build;
        u32 entity_idx = 0u;
        bool has_derived_meshes = false;
        for (auto &c : _register.View<ECS::StaticMeshComponent>())
        {
            const ECS::Entity entity = _register.GetEntity<ECS::StaticMeshComponent>(entity_idx++);
            if (!IsEntityEnabled(entity) || !_register.IsComponentEnabled<ECS::StaticMeshComponent>(entity))
                continue;
            if (c._p_mesh == nullptr || c._p_mesh->GetVertices().empty())
                continue;
            if (c._p_mesh->HasDerivedData())
            {
                has_derived_meshes = true;
                continue;
            }
            if (pending_meshes.insert(c._p_mesh.get()).second)
                meshes_to_build.push_back(c._p_mesh.get());
        }
        if (!meshes_to_build.empty())
        {
            CpuDiagnosticScope diagnostic_scope("scene.ensure_software_rt_bvh");
            PROFILE_BLOCK_CPU("scene.ensure_software_rt_bvh");
            if (auto *jobs = JobSystem::TryGet(); jobs != nullptr && meshes_to_build.size() > 1u)
            {
                JobGroup build_group;
                for (Render::Mesh *mesh_ptr : meshes_to_build)
                    jobs->Dispatch(build_group, [mesh_ptr]() { mesh_ptr->BuildDerivedDataCpu(); });
                jobs->Wait(build_group);
            }
            else
            {
                for (Render::Mesh *mesh_ptr : meshes_to_build)
                    mesh_ptr->BuildDerivedDataCpu();
            }
            for (Render::Mesh *mesh_ptr : meshes_to_build)
                mesh_ptr->SyncIndexBuffersFromSubmeshes();
            has_derived_meshes = true;
            _dirty = true;
            _tlas_dirty = true;
        }
        if (_tlas_buffer != nullptr && has_derived_meshes && !_blas_buffer)
            _dirty = true;
        UpdateAccelerationStructures();
        UpdateGpuSceneIfNeeded();
    }

    WeatherController &Scene::GetWeatherController()
    {
        if (!_weather_runtime._controller) _weather_runtime._controller = MakeRef<WeatherController>();
        return *_weather_runtime._controller;
    }

    const WeatherRuntimeSnapshot &Scene::GetWeatherSnapshot() const
    {
        static const WeatherRuntimeSnapshot empty{};
        return _weather_runtime._controller ? _weather_runtime._controller->Snapshot() : empty;
    }

    void Scene::RefreshWindField(bool advance, f32 delta_time)
    {
        // Match the environment selection; apply only when the authored GUID changes.
        Guid preset = Guid::EmptyGuid();
        ECS::Entity environment_entity = ECS::kInvalidEntity;
        for (ECS::Entity entity : _register.EntityView<ECS::EnvironmentComponent>())
        {
            if (!_register.IsComponentEnabled<ECS::EnvironmentComponent>(entity)) continue;
            if (environment_entity == ECS::kInvalidEntity || entity < environment_entity)
            {
                environment_entity = entity;
                if (const auto *env = _register.GetComponent<ECS::EnvironmentComponent>(entity))
                    preset = env->_default_weather_preset;
            }
        }
        if (preset != _weather_runtime._preset_applied)
        {
            if (preset.IsEmpty())
            {
                if (_weather_runtime._controller) _weather_runtime._controller->ClearOverride();
                _weather_runtime._preset_applied = preset;
            }
            else if (auto *assets = AssetSystem::TryGet())
            {
                if (auto resource = assets->LoadSnapshot<WeatherPreset>(preset))
                    GetWeatherController().SetPreset(resource, 0.0f);
                else if (_weather_runtime._controller) _weather_runtime._controller->ClearOverride();
                _weather_runtime._preset_applied = preset;
            }
        }
        if (_weather_runtime._controller) _weather_runtime._controller->Update(advance ? delta_time : 0.0f);
        const auto &weather = GetWeatherSnapshot();
        const f32 w = weather._wind_weight;
        if (w > 0) _weather_runtime._wind_was_active = true;
        const ECS::WindGlobalComponent *active_component = nullptr;
        ECS::Entity active_entity = ECS::kInvalidEntity;
        for (ECS::Entity entity : _register.EntityView<ECS::WindGlobalComponent>())
        {
            if (IsEntityPendingDelete(entity) || !IsEntityEnabled(entity) ||
                !_register.IsComponentEnabled<ECS::WindGlobalComponent>(entity))
                continue;
            const ECS::WindGlobalComponent *component = _register.GetComponent<ECS::WindGlobalComponent>(entity);
            if (component == nullptr || !component->_enabled)
                continue;
            if (active_component == nullptr || entity < active_entity)
            {
                active_component = component;
                active_entity = entity;
            }
        }
        if (active_component == nullptr && w <= 0)
        {
            // Preserve legacy no-wind behavior until weather has supplied a phase.
            if (!_weather_runtime._wind_was_active)
            {
                const auto cloud_offset = _wind_field_snapshot._cloud_advection;
                _wind_field_snapshot = {};
                _wind_field_snapshot._cloud_advection = cloud_offset;
            }
            else
            {
                const auto previous = _wind_field_snapshot;
                _wind_field_snapshot = {};
                _wind_field_snapshot._cur_advection = _wind_field_snapshot._prev_advection = previous._cur_advection;
                _wind_field_snapshot._cur_gust_phase = _wind_field_snapshot._prev_gust_phase = previous._cur_gust_phase;
                _wind_field_snapshot._cloud_advection = previous._cloud_advection;
            }
            return;
        }
        const auto non_negative = [](f32 value)
        {
            return std::isfinite(value) && value > 0.0f ? value : 0.0f;
        };
        const ECS::WindGlobalComponent defaults;
        const auto &base = active_component ? *active_component : defaults;
        const auto base_dir = active_component ? NormalizeWindDirection(base._direction) : Vector3f::kZero;
        const bool base_valid = active_component && Math::SqrMagnitude(base_dir) > 0.5f;
        const Vector3f direction = w > 0 ? WeatherBindings::BlendDirection(base_dir, weather._wind_direction, w) : base_dir;
        const f32 base_speed = (w <= 0 || base_valid) && active_component ? non_negative(base._speed) : 0;
        const f32 base_gust = (w <= 0 || base_valid) && active_component ? non_negative(base._gust_strength) : 0;
        const f32 speed = w > 0 ? std::lerp(base_speed, weather._wind_speed, w) : base_speed;
        const f32 gust_frequency = non_negative(base._gust_frequency);
        _wind_field_snapshot._has_global_wind = true;
        _wind_field_snapshot._direction = direction;
        _wind_field_snapshot._speed = speed;
        _wind_field_snapshot._gust_strength = w > 0 ? std::lerp(base_gust, weather._wind_gust_strength, w) : base_gust;
        _wind_field_snapshot._gust_frequency = gust_frequency;
        _wind_field_snapshot._gust_spatial_frequency = non_negative(base._gust_spatial_frequency);
        _wind_field_snapshot._turbulence = non_negative(base._turbulence);
        _wind_field_snapshot._cloud_speed_scale = non_negative(base._cloud_speed_scale);
        if (advance)
        {
            _wind_field_snapshot._prev_advection = _wind_field_snapshot._cur_advection;
            _wind_field_snapshot._prev_gust_phase = _wind_field_snapshot._cur_gust_phase;
            if (std::isfinite(delta_time) && delta_time > 0.0f)
            {
                const auto wind_step = direction * (speed * delta_time);
                _wind_field_snapshot._cur_advection += wind_step;
                AdvanceCloudWind(_wind_field_snapshot, wind_step);
                _wind_field_snapshot._cur_gust_phase += gust_frequency * delta_time;
            }
        }
    }

    void Scene::EndUpdate()
    {
        _register.WaitForSystems();
        _register.FlushDestroy();
        DeletePendingEntities();
    }

    void Scene::Update(f32 dt)
    {
        BeginUpdate();
        RefreshWindField(true, dt);
        _wind_updated_in_update = true;

        if (auto *physics_2d_system = _register.GetSystem<ECS::Physics2DSystem>())
            physics_2d_system->Synchronize(_register);

        UpdateScripts(dt);
        _register.ExecutePhase(ECS::ESystemPhase::kAnimation, dt);
        if (auto *animation_system = _register.GetSystem<ECS::AnimationSystem>())
            ScriptSystem::Get().DispatchAnimationEvents(this, animation_system->Events());
        _register.ExecutePhase(ECS::ESystemPhase::kGameplay, dt);
    }

    void Scene::PrepareForRender()
    {
        AL_ASSERT(Application::Instance() == nullptr || Application::IsMainThread());
        RefreshWindField(false, 0.0f);
        _wind_updated_in_update = false;
        _register.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
        _register.ExecutePhase(ECS::ESystemPhase::kPostAnimation, 0.0f);
        UpdateRenderTransforms(0.0f);
        UpdateBounds();
        _register.ExecutePhase(ECS::ESystemPhase::kRenderData, 0.0f);
        EndUpdate();
        UpdateAccelerationStructures();
        UpdateGpuSceneIfNeeded();
    }

    void Scene::LateUpdate(f32 delta_time, f32 render_alpha)
    {
        BeginLateUpdate();
        if (_wind_updated_in_update)
        {
            RefreshWindField(false, 0.0f);
            _wind_updated_in_update = false;
        }
        else
        {
            RefreshWindField(true, delta_time);
        }
        UpdateLateScripts(delta_time, render_alpha);
        _register.ExecutePhase(ECS::ESystemPhase::kTransform, delta_time);
        _register.ExecutePhase(ECS::ESystemPhase::kPostAnimation, delta_time);
        // Edit-mode collision previews use the same validated, applied configuration as simulation.
        // This main-thread boundary precedes render borrowing; render passes only read the completed world.
        if (auto *physics = _register.GetSystem<ECS::Physics3DSystem>(); physics && !physics->IsSimulating()) physics->Synchronize(_register);
        UpdateRenderTransforms(render_alpha);
        UpdateBounds();
        UpdateCameras();
        _register.ExecutePhase(ECS::ESystemPhase::kRenderData, delta_time);
        EndUpdate();
        UpdateAccelerationStructures();
        UpdateGpuSceneIfNeeded();
    }

    static Vector<LBVHNode> s_temp_tlas_gpu_data;

    bool Scene::RebuildBVHTree()
    {
        CpuDiagnosticScope diagnostic_scope("scene.rebuild_bvh_tree");
        PROFILE_BLOCK_CPU("Scene::RebuildBVHTree")
        if (!_tlas_buffer)
            return false;
        u32 index = 0;
        Vector<AABB> aabbs;
        for (auto &comp: _register.View<ECS::StaticMeshComponent>())
        {
            const ECS::Entity entity = _register.GetEntity<ECS::StaticMeshComponent>(index++);
            if (!IsEntityEnabled(entity) || !_register.IsComponentEnabled<ECS::StaticMeshComponent>(entity))
                continue;
            if (comp._p_mesh)
            {
                auto &bound_box = comp._transformed_aabbs;
                for (int i = 1; i < bound_box.size(); i++)
                {
                    aabbs.push_back(bound_box[i]);
                }
            }
        }
        if (aabbs.empty())
        {
            _tlas_nodes.clear();
            _tlas_buffer->SetPersistentData(nullptr, 0u);
            _tlas_over_capacity_warning_active = false;
            return true;
        }
        if (aabbs.size() > RenderConstants::kMaxSoftwareRayTracingPrimitiveCount)
        {
            _tlas_nodes.clear();
            s_temp_tlas_gpu_data.clear();
            _tlas_buffer->SetPersistentData(nullptr, 0u);
            if (!_tlas_over_capacity_warning_active)
            {
                LOG_WARNING("Scene '{}' has {} submesh bounds; software ray tracing supports at most {}. "
                            "Skipping TLAS generation.",
                            Name(), aabbs.size(), RenderConstants::kMaxSoftwareRayTracingPrimitiveCount);
            }
            _tlas_over_capacity_warning_active = true;
            return true;
        }
        _tlas_over_capacity_warning_active = false;
        BVHBuilder builder(aabbs);
        auto ret = builder.Build(1);
        u64 node_size = ret._nodes.size();
        AL_ASSERT(node_size <= RenderConstants::kMaxSoftwareRayTracingPrimitiveCount * 2u);
        _tlas_nodes = std::move(ret._nodes);
        for (u64 i = 0; i < node_size; i++)
        {
            if (_tlas_nodes[i].IsLeaf())
                _tlas_nodes[i]._child_index_or_first = ret._reordered_indices[_tlas_nodes[i]._child_index_or_first];
            const auto &node = _tlas_nodes[i];
            s_temp_tlas_gpu_data.emplace_back(node._aabb._min, (f32) node._child_index_or_first, node._aabb._max, (f32) node._count_or_flag);
        }
        _tlas_buffer->SetPersistentData(reinterpret_cast<const u8 *>(s_temp_tlas_gpu_data.data()),
                                        static_cast<u32>(node_size * sizeof(LBVHNode)));
        s_temp_tlas_gpu_data.clear();
        return true;
    }

    void Scene::UpdateGpuScene()
    {
        CpuDiagnosticScope diagnostic_scope("scene.update_gpu_scene");
        PROFILE_BLOCK_CPU("scene.update_gpu_scene");
        CpuDiagnosticCollector::Count("scene.gpu_scene_rebuilds");
        ++_software_geometry_rebuild_count;
        _triangle_count = 0u;
        _bvh_nodes_range.clear();
        _mesh_bvh_node_triangle_offset.clear();
        _scene_mesh_data.reset();
        _blas_buffer.reset();
        _blas_node_count = 0u;
        std::unordered_set<const Render::Mesh*> unique_meshes;
        u64 entity_idx = 0u;
        for (auto& c: _register.View<ECS::StaticMeshComponent>())
        {
            const ECS::Entity entity = _register.GetEntity<ECS::StaticMeshComponent>(entity_idx++);
            if (!IsEntityEnabled(entity) || !_register.IsComponentEnabled<ECS::StaticMeshComponent>(entity))
                continue;
            if (c._p_mesh == nullptr || !c._p_mesh->HasDerivedData())
                continue;
            if (unique_meshes.insert(c._p_mesh.get()).second)
                _triangle_count += c._p_mesh->GetTriangleCount();
        }
        struct MeshGpuRanges
        {
            Vector<Vector2UInt> _node_ranges;
            Vector<u32> _triangle_offsets;
        };
        std::unordered_map<const Render::Mesh*, MeshGpuRanges> mesh_ranges;
        if (_triangle_count > 0)
        {
            Vector<Render::TriangleData> triangles;
            triangles.reserve(_triangle_count);
            Vector<BVHNode> mesh_bvh_nodes;
            u64 triangle_offset = 0u;
            u64 bvh_offset = 0u;
            for (const Render::Mesh* mesh_ptr : unique_meshes)
            {
                if (!mesh_ptr->HasDerivedData())
                    continue;
                const auto& mesh_triangles = mesh_ptr->GetTriangleData();
                const auto& mesh_bvh = mesh_ptr->GetBVHNodes();
                auto& ranges = mesh_ranges[mesh_ptr];
                ranges._node_ranges.resize(mesh_ptr->SubmeshCount());
                ranges._triangle_offsets.resize(mesh_ptr->SubmeshCount());
                for (u16 submesh_index = 0u; submesh_index < mesh_ptr->SubmeshCount(); ++submesh_index)
                {
                    const u32 current_tri_count = mesh_ptr->GetTriangleCount(submesh_index);
                    const u32 mesh_tri_start = mesh_ptr->GetTriangleStart(submesh_index);
                    const u32 cur_bvh_node_count = mesh_ptr->GetBVHNodeCount(submesh_index);
                    const u32 mesh_bvh_start = mesh_ptr->GetBVHNodeStart(submesh_index);
                    ranges._triangle_offsets[submesh_index] = static_cast<u32>(triangle_offset);
                    ranges._node_ranges[submesh_index] = Vector2UInt{ static_cast<u32>(bvh_offset), cur_bvh_node_count };
                    if (current_tri_count == 0u || cur_bvh_node_count == 0u)
                        continue;

                    triangles.insert(triangles.end(), mesh_triangles.begin() + mesh_tri_start, mesh_triangles.begin() + mesh_tri_start + current_tri_count);
                    mesh_bvh_nodes.insert(mesh_bvh_nodes.end(), mesh_bvh.begin() + mesh_bvh_start, mesh_bvh.begin() + mesh_bvh_start + cur_bvh_node_count);

                    triangle_offset += current_tri_count;
                    bvh_offset += cur_bvh_node_count;
                }
            }
            entity_idx = 0u;
            for (auto& component : _register.View<ECS::StaticMeshComponent>())
            {
                const ECS::Entity entity = _register.GetEntity<ECS::StaticMeshComponent>(entity_idx++);
                if (!IsEntityEnabled(entity) || !_register.IsComponentEnabled<ECS::StaticMeshComponent>(entity)
                    || !component._p_mesh || !component._p_mesh->HasDerivedData())
                    continue;
                const auto& ranges = mesh_ranges.at(component._p_mesh.get());
                for (u16 submesh_index = 0u; submesh_index < component._p_mesh->SubmeshCount(); ++submesh_index)
                {
                    const u64 key = (static_cast<u64>(entity) << 32u) | static_cast<u64>(submesh_index);
                    _bvh_nodes_range[key] = ranges._node_ranges[submesh_index];
                    _mesh_bvh_node_triangle_offset[key] = ranges._triangle_offsets[submesh_index];
                }
            }
            _blas_node_count = static_cast<u32>(mesh_bvh_nodes.size());
            if (_tlas_buffer != nullptr)
            {
                BufferDesc buf_desc;
                buf_desc._element_num = _triangle_count;
                buf_desc._element_size = sizeof(TriangleData);
                buf_desc._is_random_write = false;
                buf_desc._target = EGPUBufferTarget::kStructured;
                buf_desc._size = buf_desc._element_size * buf_desc._element_num;
                _scene_mesh_data = GPUBuffer::Create(buf_desc);
                _scene_mesh_data->Name(std::format("{}_mesh_data_buffer", Name()));

                _scene_mesh_data->SetData(reinterpret_cast<const u8 *>(triangles.data()), _triangle_count * sizeof(Render::TriangleData));
                buf_desc._element_num = static_cast<u32>(mesh_bvh_nodes.size());
                buf_desc._element_size = sizeof(LBVHNode);
                buf_desc._size = buf_desc._element_size * buf_desc._element_num;
                Vector<LBVHNode> gpu_nodes;
                gpu_nodes.reserve(mesh_bvh_nodes.size());
                for (u64 i = 0; i < mesh_bvh_nodes.size(); i++)
                {
                    const auto &node = mesh_bvh_nodes[i];
                    gpu_nodes.emplace_back(node._aabb._min,(f32)node._child_index_or_first, node._aabb._max, (f32)node._count_or_flag);
                }
                _blas_buffer = GPUBuffer::Create(buf_desc);
                _blas_buffer->Name(std::format("{}_blas_buffer", Name()));
                _blas_buffer->SetData(reinterpret_cast<const u8 *>(gpu_nodes.data()), static_cast<u32>(gpu_nodes.size() * sizeof(LBVHNode)));
                CpuDiagnosticCollector::Count("scene.gpu_scene_triangle_bytes", triangles.size() * sizeof(TriangleData));
                CpuDiagnosticCollector::Count("scene.gpu_scene_blas_bytes", gpu_nodes.size() * sizeof(LBVHNode));
            }
        }
        CpuDiagnosticCollector::Count("scene.gpu_scene_unique_meshes", unique_meshes.size());
    }
    #pragma endregion

    #pragma region SceneMgr---------------------------------------------------------------------------- 

    static SceneMgr* s_scene_mgr;
    SceneMgr& SceneMgr::Get()
    {
        if (s_scene_mgr == nullptr)
            throw std::logic_error("SceneMgr::Get: scene services are unavailable; a base Application host must call EngineRuntime::InitializeProjectServices first");
        return *s_scene_mgr;
    }
    void SceneMgr::Init()
    {
        if (!s_scene_mgr)
        {
            s_scene_mgr = AL_NEW_TAG(EMemoryTag::kScene, SceneMgr);
        }
    }
    void SceneMgr::Shutdown()
    {
        AL_DELETE(s_scene_mgr);
    }

    SceneMgr::SceneMgr(Physics3DRuntime *physics3d) : _physics3d(physics3d)
    {
        AL_ASSERT_MSG(s_scene_mgr == nullptr, "SceneMgr already init!");
        s_scene_mgr = this;
        TIMER_BLOCK("-----------------------------------------------------------SceneMgr::Initialize")
    }
    SceneMgr::~SceneMgr()
    {
        if (s_scene_mgr == this)
            s_scene_mgr = nullptr;
    }

    void SceneMgr::ShutdownScenes(SceneShutdownContext &context)
    {
        StopStreaming();
        if (Application::Instance() && Application::Get().GetWindowPtr()) Application::Get().GetWindow().SetRelativeMouseMode(false);
        std::unordered_set<Scene *> shutdown_scenes;
        auto shutdown_scene = [&](Scene *scene)
        {
            if (scene != nullptr && shutdown_scenes.insert(scene).second)
                scene->Shutdown(context);
        };

        for (const auto &[path, scene] : _all_scene)
            shutdown_scene(scene.get());
        shutdown_scene(_temporary_scene.get());
        shutdown_scene(_runtime_scene.get());
        for (const auto &scene : _retired_runtime_scenes)
            shutdown_scene(scene.get());
        for (const auto &scene : _retired_temporary_scenes) shutdown_scene(scene.get());

        _runtime_scene = nullptr;
        _retired_runtime_scenes.clear();
        _runtime_scene_src = nullptr;
        _p_current = nullptr;
        _scene_before_temporary = nullptr;
        _temporary_scene.reset();
        _retired_temporary_scenes.clear();
        _all_scene.clear();
        _scene_asset_pins.clear();
        _scene_documents.clear();
        _scene_document_revisions.clear();
        _temporary_prefab_pin.Reset();
        _transform_cache.clear();
        _simulated_scene = nullptr;
        _is_playing = _is_simulating = _physics3d_paused = _physics3d_single_step = false;
        _temporary_prefab_asset_guid = Guid::EmptyGuid();
        _temporary_prefab_pin.Reset();
        _temporary_prefab_root_entity = ECS::kInvalidEntity;
        _temporary_scene_initial_edit_revision = 0u;
        Camera::sMain = nullptr;
        Camera::sCurrent = nullptr;
    }

    Ref<Scene> SceneMgr::Create(String name)
    {
        return MakeRef<Scene>(name);
    }
    void SceneMgr::FixedUpdate(f32 fixed_delta_time)
    {
        if (_fixed_updating) return;
        _fixed_updating = true;
        struct FixedGuard { bool &_flag; ~FixedGuard() { _flag = false; } } guard{_fixed_updating};
        if (_p_current)
        {
            if (_physics3d)
            {
                auto *physics = _p_current->EnablePhysics3D(*_physics3d);
                physics->SetSimulating(_is_playing || _is_simulating);
                physics->SetPaused(_physics3d_paused);
                if (std::exchange(_physics3d_single_step, false)) physics->RequestSingleStep();
            }
            _p_current->FixedUpdate(fixed_delta_time);
        }
        // Scene/World remain alive through all fixed-step callbacks and PostPhysics, including CPU-only runs.
        _fixed_updating = false;
        auto commands = std::move(_deferred_mode_commands);
        _deferred_mode_commands.clear();
        for (auto &command : commands) command();
    }

    void SceneMgr::Update(f32 delta_time)
    {
        TickStreaming(delta_time);
        if (_p_current)
            _p_current->Update(delta_time);
    }

    void SceneMgr::LateUpdate(f32 delta_time, f32 render_alpha)
    {
        if (_p_current)
        {
            const auto update_begin = std::chrono::steady_clock::now();
            if (_physics3d) _p_current->EnablePhysics3D(*_physics3d);
            _p_current->LateUpdate(delta_time, render_alpha);
            if (_streaming)
                _streaming->RecordDeferredUpdates(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - update_begin).count());
        }
    }

    void SceneMgr::StopStreaming()
    {
        if (_streaming)
            ++_streaming_coordinator_generation;
        if (_streaming)
            _streaming->Stop();
        _streaming.reset();
        _streaming_document.reset();
        _streaming_document_pin = {};
        _streaming_lifetime.reset();
        _streaming_edit_source.reset();
        _streaming_source_edit_revision = _streaming_source_structure_revision = 0u;
        _streaming_editor_keepalive_roots.clear();
        _streaming_editor_disable_pending = false;
    }

    Ref<Scene> SceneMgr::CreateStreamingRuntime(Ref<const SceneAssetDocument> document, bool create_render_resources, String *error,
                                              const Scene *editing_source)
    {
        Vector<SceneStreamingGroupDescriptor> groups;
        HashMap<Guid, Guid, GuidHasher> membership;
        if (!SceneStreamingSystem::BuildGroupIndex(*document, groups, membership, error) ||
            !SceneStreamingSystem::ValidateDocument(*document, groups, membership, error))
            return nullptr;
        auto scene = MakeRef<Scene>(document->_header._asset_name, create_render_resources);
        Physics3DCollisionConfig collision;
        const auto collision_result = document->_physics3d_collision.ApplyTo(collision);
        String failure;
        if (!collision_result || !ValidateScenePhysics3DHierarchy(*document) || !scene->SetPhysics3DCollisionConfig(collision, failure))
        {
            if (error)
                *error = !collision_result ? collision_result._message : "Invalid streaming Scene physics configuration: " + failure;
            return nullptr;
        }
        // Scene-level state belongs to the Scene and must not disappear with an entity group.
        SceneAssetDocument globals;
        globals._header = document->_header;
        std::unordered_set<Guid, GuidHasher> grouped_dependencies;
        for (const auto &group : groups)
            grouped_dependencies.insert(group._required_dependencies.begin(), group._required_dependencies.end());
        // Published headers include flattened entity dependencies. Their actual groups, rather than startup globals, own that demand.
        std::erase_if(globals._header._dependencies, [&](const AssetDependency &dependency)
                      { return grouped_dependencies.contains(dependency._guid); });
        globals._game_ui_asset_guid = document->_game_ui_asset_guid;
        auto global_assets = MakeRef<ResolvedAssetSet>();
        if (!PrepareAssets(globals, *global_assets, failure))
        {
            if (error)
                *error = failure;
            return nullptr;
        }
        scene->RetainAssets(global_assets);
        scene->SetAssetGuid(Guid(document->_header._guid));
        scene->SetGameUIAssetGuid(Guid(document->_game_ui_asset_guid));
        scene->MutablePrefabInstances() = document->_prefab_instances;
        scene->_streaming_enabled = scene->_streaming_runtime = true;
        scene->_streaming_budget = document->_streaming_budget;
        scene->_streaming_groups = document->_streaming_groups;
        for (const auto &group : groups)
        {
            if (group._policy == EEntityStreamingPolicy::kAlwaysLoaded)
                continue;
            for (const auto index : group._document_indices)
                scene->_streaming_entities.emplace(document->_entities[index]._entity_guid);
        }
        StopStreaming();
        if (editing_source)
        {
            _streaming_edit_source = editing_source->LifetimeReference();
            _streaming_source_edit_revision = editing_source->EditRevision();
            _streaming_source_structure_revision = editing_source->StructureRevision();
        }
        _streaming_document = std::move(document);
        _streaming_document_pin = AssetSystem::Get().PinAsset(Guid(_streaming_document->_header._guid));
        _streaming_lifetime = scene->LifetimeReference();
        _streaming = MakeScope<SceneStreamingSystem>(AssetSystem::Get(), _streaming_lifetime, std::move(groups), std::move(membership),
                                                   _streaming_document->_streaming_budget);
        if (editing_source != nullptr && editing_source->IsEditorStreaming())
            _streaming->SetMinimumUnloadDistance(kEditorStreamingMinimumUnloadDistance);
        if (!WaitForStreamingReady(30.0f, error))
        {
            StopStreaming();
            return nullptr;
        }
        scene->_saved_edit_revision = scene->_edit_revision;
        return scene;
    }

    Ref<Scene> SceneMgr::CreateStreamingEditScene(Ref<const SceneAssetDocument> document, bool create_render_resources, String *error)
    {
        Vector<SceneStreamingGroupDescriptor> groups;
        HashMap<Guid, Guid, GuidHasher> membership;
        if (!document || !document->_streaming_enabled ||
            !SceneStreamingSystem::BuildGroupIndex(*document, groups, membership, error) ||
            !SceneStreamingSystem::ValidateDocument(*document, groups, membership, error))
            return nullptr;

        auto scene = MakeRef<Scene>(document->_header._asset_name, create_render_resources);
        Physics3DCollisionConfig collision;
        const auto collision_result = document->_physics3d_collision.ApplyTo(collision);
        String failure;
        if (!collision_result || !ValidateScenePhysics3DHierarchy(*document) || !scene->SetPhysics3DCollisionConfig(collision, failure))
        {
            if (error)
                *error = !collision_result ? collision_result._message : "Invalid streaming Edit Scene physics configuration: " + failure;
            return nullptr;
        }

        SceneAssetDocument globals;
        globals._header = document->_header;
        std::unordered_set<Guid, GuidHasher> grouped_dependencies;
        for (const auto &group : groups)
            grouped_dependencies.insert(group._required_dependencies.begin(), group._required_dependencies.end());
        std::erase_if(globals._header._dependencies, [&](const AssetDependency &dependency)
        { return grouped_dependencies.contains(dependency._guid); });
        globals._game_ui_asset_guid = document->_game_ui_asset_guid;
        auto global_assets = MakeRef<ResolvedAssetSet>();
        if (!PrepareAssets(globals, *global_assets, failure))
        {
            if (error)
                *error = failure;
            return nullptr;
        }

        scene->RetainAssets(global_assets);
        scene->SetAssetGuid(Guid(document->_header._guid));
        scene->SetGameUIAssetGuid(Guid(document->_game_ui_asset_guid));
        scene->MutablePrefabInstances() = document->_prefab_instances;
        scene->_streaming_enabled = true;
        scene->_streaming_editor = true;
        scene->_streaming_budget = document->_streaming_budget;
        scene->_streaming_groups = document->_streaming_groups;
        scene->_streaming_authoring_document = document;
        for (const auto &entity : document->_entities)
        {
            if (entity._streaming_settings.Policy() != EEntityStreamingPolicy::kInherit ||
                entity._streaming_settings._bounds_valid || !entity._streaming_settings._use_scene_distances)
                scene->_streaming_settings.emplace(entity._entity_guid, entity._streaming_settings);
        }
        for (const auto &group : groups)
            for (const Guid &entity_guid : group._entity_guids)
                scene->_streaming_entities.insert(entity_guid);

        Scope<SceneStreamingSystem> candidate_streaming;
        AssetResidencyPin candidate_pin;
        try
        {
            candidate_streaming = MakeScope<SceneStreamingSystem>(AssetSystem::Get(), scene->LifetimeReference(),
                std::move(groups), std::move(membership), document->_streaming_budget);
            candidate_streaming->SetMinimumUnloadDistance(kEditorStreamingMinimumUnloadDistance);
            candidate_pin = AssetSystem::Get().PinAsset(Guid(document->_header._guid));
        }
        catch (const std::exception &exception)
        {
            if (error)
                *error = std::format("Failed to start streaming Edit Scene: {}", exception.what());
            return nullptr;
        }

        StopStreaming();
        _streaming_document = std::move(document);
        _streaming_document_pin = std::move(candidate_pin);
        _streaming_lifetime = scene->LifetimeReference();
        _streaming = std::move(candidate_streaming);
        if (error)
            error->clear();
        return scene;
    }

    bool SceneMgr::ReconfigureEditorStreaming(Scene &scene, const SceneAssetDocument &document, String *error)
    {
        if (!scene.IsEditorStreaming() || ActiveScene() != &scene || scene.IsStreamingRuntime() || _is_playing || _is_simulating)
        {
            if (error)
                *error = "Streaming authoring reconfiguration requires the active streaming Edit Scene";
            return false;
        }
        Vector<SceneStreamingGroupDescriptor> groups;
        HashMap<Guid, Guid, GuidHasher> membership;
        if (!SceneStreamingSystem::BuildGroupIndex(document, groups, membership, error) ||
            !SceneStreamingSystem::ValidateDocument(document, groups, membership, error) ||
            (document._streaming_enabled && !EntitySerializer::ValidateStreamingComponents(scene, groups, error)))
            return false;

        const bool disable_streaming = !document._streaming_enabled;
        Vector<Guid> loaded_roots;
        for (const auto &group : groups)
            if (scene.IsValidEntity(scene.FindEntity(group._root_guid)))
                loaded_roots.push_back(group._root_guid);
        if (disable_streaming)
            for (auto &group : groups)
                group._policy = EEntityStreamingPolicy::kAlwaysLoaded;
        Scope<SceneStreamingSystem> candidate_streaming;
        AssetResidencyPin candidate_pin;
        Vector<Guid> keepalive_roots;
        try
        {
            candidate_streaming = MakeScope<SceneStreamingSystem>(AssetSystem::Get(), scene.LifetimeReference(),
                std::move(groups), std::move(membership), document._streaming_budget);
            candidate_streaming->SetMinimumUnloadDistance(kEditorStreamingMinimumUnloadDistance);
            for (const Guid &root_guid : loaded_roots)
            {
                if (!candidate_streaming->AdoptLoaded(root_guid))
                    continue;
                const auto group = candidate_streaming->Query(root_guid);
                if (group._policy != EEntityStreamingPolicy::kAlwaysLoaded && candidate_streaming->RequestLoad(root_guid))
                    keepalive_roots.push_back(root_guid);
            }
            candidate_pin = AssetSystem::Get().PinAsset(Guid(document._header._guid));
        }
        catch (const std::exception &exception)
        {
            if (error)
                *error = std::format("Failed to rebuild streaming Edit Scene coordinator: {}", exception.what());
            return false;
        }

        scene._streaming_authoring_document = MakeRef<SceneAssetDocument>(document);
        scene._streaming_entities.clear();
        for (const auto &group : candidate_streaming->GetGroups())
            scene._streaming_entities.insert(group._entity_guids.begin(), group._entity_guids.end());
        StopStreaming();
        _streaming_document = scene._streaming_authoring_document;
        _streaming_document_pin = std::move(candidate_pin);
        _streaming_lifetime = scene.LifetimeReference();
        _streaming = std::move(candidate_streaming);
        _streaming_editor_keepalive_roots = std::move(keepalive_roots);
        _streaming_editor_disable_pending = disable_streaming;
        if (error)
            error->clear();
        return true;
    }

    bool SceneMgr::WaitForStreamingReady(f32 timeout_seconds, String *error)
    {
        const auto start = std::chrono::steady_clock::now();
        while (_streaming)
        {
            AssetSystem::Get().Tick(0.0f);
            TickStreaming(0.0f);
            if (!_streaming)
                return true;
            const auto groups = _streaming->GetGroups();
            const auto failed = std::find_if(groups.begin(), groups.end(), [](const StreamingGroupSnapshot &group)
                                            { return group._desired && group._state == EEntityStreamingState::kFailed; });
            if (failed != groups.end())
            {
                if (error)
                    *error = "Streaming startup failed: " + failed->_root_guid.ToString() + ": " + failed->_error;
                return false;
            }
            if (_streaming->IsSettled())
                return true;
            if (std::chrono::duration<f32>(std::chrono::steady_clock::now() - start).count() >= timeout_seconds)
            {
                if (error)
                    *error = "Streaming startup timed out before all initially required groups were loaded";
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }

    void SceneMgr::TickStreaming(f32 delta_time)
    {
        if (!_streaming || _fixed_updating)
            return;
        const auto lifetime = _streaming_lifetime.lock();
        if (!lifetime || !lifetime->_scene)
        {
            StopStreaming();
            return;
        }
        _streaming->Tick(delta_time);
        Scene &scene = *lifetime->_scene;
        const auto finish_editor_disable = [&]()
        {
            if (!scene.IsEditorStreaming() || !_streaming_editor_disable_pending || !_streaming->IsSettled())
                return false;
            scene._streaming_editor = false;
            scene._streaming_editor_deleted_entities.clear();
            scene._streaming_entities.clear();
            scene._streaming_authoring_document.reset();
            StopStreaming();
            return true;
        };
        const auto ready = _streaming->ReadyGroups();
        const auto unload = _streaming->UnloadGroups();
        if (ready.empty() && unload.empty())
        {
            finish_editor_disable();
            return;
        }
        if (!scene.BeginEntityMutation(true))
            return;
        struct BatchGuard
        {
            Scene &_scene;
            ~BatchGuard() { _scene.EndEntityMutation(true); }
        } guard{scene};
        const auto batch_begin = std::chrono::steady_clock::now();
        const auto &budget = _streaming->GetBudget();
        u32 created = 0u;
        u32 destroyed = 0u;
        u32 processed = 0u;
        f64 creation_ms = 0.0;
        f64 destruction_ms = 0.0;
        const auto elapsed = [&] { return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - batch_begin).count(); };
        for (const auto &root : unload)
        {
            const auto group = _streaming->Query(root);
            if (processed > 0u && (destroyed + group._entity_count > budget._max_entity_destructions_per_frame || elapsed() >= budget._integration_budget_ms))
                break;
            if (!_streaming->MarkUnloading(root))
                continue;
            const auto begin = std::chrono::steady_clock::now();
            scene.RemoveObject(scene.FindEntity(root));
            scene.FlushStreamingDeletions();
            _streaming->MarkUnloaded(root);
            destruction_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - begin).count();
            destroyed += group._entity_count;
            if (group._entity_count > budget._max_entity_destructions_per_frame)
                _streaming->RecordGroupBudgetOverrun(false);
            ++processed;
        }
        for (const auto &group : ready)
        {
            const auto count = static_cast<u32>(group._document_indices.size());
            if (processed > 0u && (created + count > budget._max_entity_creations_per_frame || elapsed() >= budget._integration_budget_ms))
                break;
            const auto status = _streaming->Query(group._root_guid);
            if (!status._desired || status._state != EEntityStreamingState::kReady)
                continue;
            const auto source_lifetime = _streaming_edit_source.lock();
            const Scene *source = source_lifetime ? source_lifetime->_scene : nullptr;
            if (_streaming_source_edit_revision != 0u &&
                (!source || source->EditRevision() != _streaming_source_edit_revision ||
                 source->StructureRevision() != _streaming_source_structure_revision))
            {
                _streaming->MarkFailed(group._root_guid, "Play editing source changed after its streaming snapshot was captured");
                continue;
            }
            Vector<SceneEntityDocument> documents;
            documents.reserve(count);
            for (const auto index : group._document_indices)
                documents.push_back(_streaming_document->_entities[index]);
            EntityLoadContext context;
            context._assets = group._assets.get();
            context._asset_owner = group._assets;
            context._join_existing_mutation = true;
            context._scene_format_version = _streaming_document->_scene_format_version;
            Vector<ECS::Entity> entities;
            String failure;
            const auto begin = std::chrono::steady_clock::now();
            if (EntitySerializer::InstantiateEntities(scene, documents, context, entities, &failure))
            {
                try
                {
                    if (source)
                    {
                        for (const auto entity : entities)
                        {
                            const auto source_entity = source->FindEntity(scene.GetEntityGuid(entity));
                            if (!source->IsValidEntity(source_entity))
                                continue;
                            const auto copy_mesh_selection = [&]<typename T>()
                            {
                                const auto *selected = source->GetRegister().GetComponent<T>(source_entity);
                                auto *component = scene.GetRegister().GetComponent<T>(entity);
                                if (!selected || !component)
                                    return;
                                component->_p_mesh = selected->_p_mesh;
                                component->_mesh_guid = selected->_mesh_guid;
                                component->_p_mats = selected->_p_mats;
                                component->_material_guids = selected->_material_guids;
                                component->_transformed_aabbs.resize(component->_p_mesh ? component->_p_mesh->SubmeshCount() + 1u : 0u);
                            };
                            copy_mesh_selection.template operator()<ECS::StaticMeshComponent>();
                            copy_mesh_selection.template operator()<ECS::CSkeletonMesh>();
                            const auto *sprite = source->GetRegister().GetComponent<ECS::SpriteRendererComponent>(source_entity);
                            if (sprite)
                            {
                                auto *component = scene.GetRegister().GetComponent<ECS::SpriteRendererComponent>(entity);
                                if (component)
                                {
                                    component->_sprite_asset = sprite->_sprite_asset;
                                    component->_sprite = sprite->_sprite;
                                    component->_material_asset = sprite->_material_asset;
                                    component->_material = sprite->_material;
                                }
                            }
                        }
                    }
                    if (!scene.IsEditorStreaming())
                        InstantiateRuntimeMaterials(scene, entities);
                    // A group may arrive after its later authored siblings. Reinsert only its root among live roots.
                    const auto root = scene.FindEntity(group._root_guid);
                    const auto root_row = std::find_if(documents.begin(), documents.end(), [&](const SceneEntityDocument &row)
                                                       { return row._entity_guid == group._root_guid; });
                    const SceneEntityDocument *next_row = nullptr;
                    size_t next_index = 0u;
                    if (root_row != documents.end())
                    {
                        const auto root_order = std::pair{root_row->_hierarchy_component._sibling_index,
                                                          static_cast<size_t>(group._document_indices.front())};
                        for (size_t index = 0u; index < _streaming_document->_entities.size(); ++index)
                        {
                            const auto &row = _streaming_document->_entities[index];
                            const auto row_order = std::pair{row._hierarchy_component._sibling_index, index};
                            if (row._entity_guid == group._root_guid || !row._hierarchy_component._parent_guid.IsEmpty() ||
                                !scene.HasEntityGuid(row._entity_guid) || row_order <= root_order)
                                continue;
                            if (!next_row || row_order < std::pair{next_row->_hierarchy_component._sibling_index, next_index})
                            {
                                next_row = &row;
                                next_index = index;
                            }
                        }
                    }
                    if (next_row)
                    {
                        auto hierarchy = *scene.GetRegister().GetComponent<ECS::CHierarchy>(root);
                        const auto next = scene.FindEntity(next_row->_entity_guid);
                        hierarchy._prev_sibling = scene.GetRegister().GetComponent<ECS::CHierarchy>(next)->_prev_sibling;
                        hierarchy._next_sibling = next;
                        if (!scene.RestoreHierarchy(root, hierarchy, nullptr))
                            throw std::logic_error("Cannot restore streaming group sibling order");
                    }
                }
                catch (const std::exception &exception)
                {
                    scene.RollbackCreatedEntities(entities);
                    _streaming->MarkFailed(group._root_guid, exception.what());
                    creation_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - begin).count();
                    ++processed;
                    continue;
                }
                _streaming->MarkLoaded(group._root_guid);
                if (scene.IsEditorStreaming() && status._policy != EEntityStreamingPolicy::kAlwaysLoaded &&
                    std::find(_streaming_editor_keepalive_roots.begin(), _streaming_editor_keepalive_roots.end(), group._root_guid) ==
                        _streaming_editor_keepalive_roots.end())
                {
                    if (_streaming->RequestLoad(group._root_guid))
                        _streaming_editor_keepalive_roots.push_back(group._root_guid);
                }
                created += count;
                if (count > budget._max_entity_creations_per_frame)
                    _streaming->RecordGroupBudgetOverrun(true);
            }
            else
                _streaming->MarkFailed(group._root_guid, std::move(failure));
            creation_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - begin).count();
            ++processed;
        }
        _streaming->RecordIntegration(created, destroyed, creation_ms, destruction_ms, elapsed() > budget._integration_budget_ms);
        finish_editor_disable();
    }

    void SceneMgr::Tick(f32 delta_time)
    {
        Update(delta_time);
        LateUpdate(delta_time, 0.0f);
    }

    bool SceneMgr::PrepareAssets(const SceneAssetDocument &document, ResolvedAssetSet &assets, String &error)
    {
        auto &resources = AssetSystem::Get();
        if (!resources.Database().IsOwnerThread())
        {
            error = "Scene asset preparation requires the asset owner thread";
            return false;
        }
        SceneAssetDocument input(document);
        JsonArchive archive;
        input.Serialize(archive);
        auto extraction = ExtractAssetDocumentReferences("Scene", archive.SaveToString());
        if (!extraction._errors.empty())
        {
            error = extraction._errors.front();
            return false;
        }
        ResolvedAssetSet prepared;
        struct Pending
        {
            Guid _authored;
            Guid _canonical;
            AssetLoadTicket _ticket;
            bool _allow_unresolved;
            String _origin;
            AssetLoadStatus _ready;
        };
        Vector<Pending> pending;
        pending.reserve(extraction._references.size());
        prepared._bindings.reserve(extraction._references.size());
        prepared._snapshots.reserve(extraction._references.size() * 2u);
        struct TicketGuard
        {
            AssetSystem &_resources;
            Vector<Pending> &_pending;
            ~TicketGuard()
            {
                for (const auto &entry : _pending)
                {
                    if (!entry._ticket)
                        continue;
                    if (!_resources.QueryLoad(entry._ticket).IsTerminal())
                        _resources.CancelLoad(entry._ticket);
                    _resources.ReleaseLoad(entry._ticket);
                }
            }
        } guard{resources, pending};
        HashMap<Guid, bool, GuidHasher> seen;
        for (const auto &reference : extraction._references)
        {
            if (reference._kind != EAssetReferenceKind::kRuntimeRequired || reference._guid.IsEmpty())
                continue;
            const auto record = resources.Database().Find(reference._guid);
            bool compatible = reference._expected_type.empty();
            if (record)
            {
                for (const Type *type = record->_type; type; type = type->BaseType())
                {
                    const String name = type->FullName();
                    compatible = compatible || name == reference._expected_type || name.ends_with("::" + reference._expected_type);
                }
            }
            if (!record || !compatible)
            {
                if (!reference._allow_unresolved)
                {
                    error = "Scene Required identity/type unavailable at " + reference._origin_field + ": " + reference._guid.ToString();
                    return false;
                }
                continue;
            }
            const auto previous = seen.find(reference._guid);
            if (previous != seen.end())
            {
                // A required occurrence dominates an optional/fallback occurrence of the same GUID.
                if (!reference._allow_unresolved)
                    for (auto &entry : pending)
                        if (entry._authored == reference._guid)
                            entry._allow_unresolved = false;
                continue;
            }
            seen.emplace(reference._guid, true);
            if (record->_guid != reference._guid)
                prepared._binding_aliases.emplace(reference._guid, record->_guid);
            const auto binding = resources.BindAssetReference(record->_guid, EAssetPinReason::kDependency);
            if (!binding._pin)
            {
                error = "Scene dependency identity could not be pinned at " + reference._origin_field;
                return false;
            }
            prepared._bindings.push_back(binding);
            Pending entry{reference._guid, record->_guid, {}, reference._allow_unresolved, reference._origin_field};
            const auto handle = resources.GetHandle<Object>(record->_guid);
            if (auto current = handle.ResolveMutableSnapshot())
            {
                // Resolving an already published version does no IO or GPU creation, including explicitly prepared CPU fixtures.
                entry._ready = {EAssetRequestState::kReady, handle.GetRevision(), std::move(current), {}};
            }
            else
                entry._ticket = resources.RequestLoad(record->_guid, record->_type);
            pending.push_back(std::move(entry));
        }
        // All unique entity requests are queued before any owner wait. Their Required closure uses the same M3 coordinator.
        for (const auto &entry : pending)
        {
            const auto status = entry._ticket ? resources.WaitLoad(entry._ticket) : entry._ready;
            if (status._state != EAssetRequestState::kReady || !status._object)
            {
                if (entry._allow_unresolved)
                {
                    continue;
                }
                error = "Scene dependency failed at " + entry._origin + ": " + status._error;
                return false;
            }
            prepared._snapshots.push_back({entry._authored, status._object});
            if (entry._authored != entry._canonical)
                prepared._snapshots.push_back({entry._canonical, status._object});
            if (const auto mesh = std::dynamic_pointer_cast<Mesh>(status._object))
            {
                auto &materials = prepared._embedded_materials[entry._authored];
                for (const auto &imported : mesh->GetCacheMaterials())
                {
                    if (materials.size() <= imported._slot)
                        materials.resize(imported._slot + 1u);
                    const String local_id = GetImportedMaterialLocalId(imported);
                    for (const auto &child_guid : resources.Database().Children(entry._canonical))
                    {
                        const auto child = resources.Database().Find(child_guid);
                        if (child && child->_sub_asset && child->_type == Material::StaticType() && child->_sub_asset->_local_id == local_id)
                        {
                            materials[imported._slot] = resources.GetHandle<Material>(child_guid).ResolveMutableSnapshot();
                            break;
                        }
                    }
                }
            }
        }
        // Waiting for later requests can publish a reload of an earlier group. Reject mixed-version preparation before any ECS mutation.
        for (const auto &entry : pending)
        {
            const auto status = entry._ticket ? resources.QueryLoad(entry._ticket) : entry._ready;
            const auto record = resources.Database().Find(entry._authored);
            const auto handle = resources.GetHandle<Object>(entry._canonical);
            if (!record || record->_guid != entry._canonical || !handle.IsValid())
            {
                error = "Scene dependency identity changed during eager preparation at " + entry._origin;
                return false;
            }
            if (status._state == EAssetRequestState::kReady &&
                (handle.GetRevision() != status._revision || handle.ResolveMutableSnapshot() != status._object))
            {
                error = "Scene dependency version changed during eager preparation at " + entry._origin;
                return false;
            }
        }
        for (const auto &binding : prepared._bindings)
        {
            if (!binding._pin.IsActive() || !binding._handle.IsValid())
            {
                error = "Scene dependency demand was invalidated during eager preparation";
                return false;
            }
        }
        assets = std::move(prepared);
        return true;
    }

    Ref<Scene> SceneMgr::InstantiateDocument(const SceneAssetDocument &document, bool create_render_resources, String *error)
    {
        Physics3DCollisionConfig collision_configuration;
        const auto collision_result = document._physics3d_collision.ApplyTo(collision_configuration);
        if (!collision_result || !ValidateScenePhysics3DHierarchy(document))
        {
            if (error)
                *error = !collision_result ? collision_result._message : "Invalid Scene Character hierarchy";
            return nullptr;
        }
        auto prepared = MakeRef<ResolvedAssetSet>();
        String failure;
        if (!PrepareAssets(document, *prepared, failure))
        {
            if (error)
                *error = std::move(failure);
            return nullptr;
        }
        const String name = document._header._asset_name.empty() ? "Scene" : document._header._asset_name;
        auto scene = MakeRef<Scene>(name, create_render_resources);
        if (!scene->SetPhysics3DCollisionConfig(collision_configuration, failure))
        {
            if (error)
                *error = std::move(failure);
            return nullptr;
        }
        scene->SetAssetGuid(Guid(document._header._guid));
        scene->SetGameUIAssetGuid(Guid(document._game_ui_asset_guid));
        scene->_streaming_enabled = document._streaming_enabled;
        scene->_streaming_budget = document._streaming_budget;
        scene->_streaming_groups = document._streaming_groups;
        for (const auto &entity : document._entities)
        {
            if (entity._streaming_settings.Policy() != EEntityStreamingPolicy::kInherit || entity._streaming_settings._bounds_valid ||
                !entity._streaming_settings._use_scene_distances)
                scene->_streaming_settings.emplace(entity._entity_guid, entity._streaming_settings);
        }
        scene->MutablePrefabInstances() = document._prefab_instances;
        scene->RetainAssets(prepared);
        EntityLoadContext context;
        context._assets = prepared.get();
        context._allow_legacy_repair = true;
        context._scene_format_version = document._scene_format_version;
        Vector<ECS::Entity> entities;
        if (!EntitySerializer::InstantiateEntities(*scene, document._entities, context, entities, error))
            return nullptr;
        scene->_saved_edit_revision = scene->_edit_revision;
        return scene;
    }

    bool SceneMgr::OpenPlayerScene(const String &scene_path, String *error)
    {
        if (_is_playing || _fixed_updating)
        {
            if (error)
                *error = "Player scene startup requires an inactive runtime at the owner stable point";
            return false;
        }
        auto &assets = AssetSystem::Get();
        const auto reference = assets.Load<SceneAssetDocument>(scene_path);
        const auto document = reference.Resolve();
        if (!document)
        {
            if (error)
                *error = "Player scene document is unavailable: " + scene_path;
            return false;
        }
        if (!document->_streaming_enabled)
        {
            if (!OpenScene(scene_path))
                return false;
            EnterPlayMode();
            return IsPlaying();
        }
        const auto revision = reference.Handle().GetRevision();
        auto runtime_scene = CreateStreamingRuntime(document, !assets.IsCpuOnly(), error);
        if (!runtime_scene)
            return false;
        if (reference.Handle().GetRevision() != revision || reference.Resolve() != document)
        {
            StopStreaming();
            if (error)
                *error = "Player scene document changed during streaming startup";
            return false;
        }
        ActivatePlayScene(std::move(runtime_scene), nullptr);
        return true;
    }

    Ref<Scene> SceneMgr::OpenScene(const String &scene_path)
    {
        if (scene_path.empty())
            return nullptr;
        if (_fixed_updating || (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Open Scene")))
        {
            _deferred_mode_commands.push_back([this, scene_path] { OpenScene(scene_path); });
            return nullptr;
        }
        auto &resources = AssetSystem::Get();
        const String uri = AssetSystem::NormalizeAssetPath(scene_path);
        // Resolve and completely construct first: a failure cannot change the active scene, mode or temporary owner.
        const auto document_ref = resources.Load<SceneAssetDocument>(uri);
        const auto document = document_ref.Resolve();
        if (!document)
            return nullptr;
        const u64 revision = document_ref.Handle().GetRevision();
        auto existing = _all_scene.find(uri);
        const bool changed = existing != _all_scene.end() && _scene_document_revisions[uri] != revision;
        if (changed && existing->second->HasUnsavedEdits())
        {
            LOG_ERROR("Scene reopen conflicts with unsaved instance edits: {}", uri);
            return nullptr;
        }
        Ref<Scene> scene = existing == _all_scene.end() || changed ? nullptr : existing->second;
        if (!scene)
        {
            String error;
            scene = _editor_streaming_host_enabled && document->_streaming_enabled
                ? CreateStreamingEditScene(document, !resources.IsCpuOnly(), &error)
                : InstantiateDocument(*document, !resources.IsCpuOnly(), &error);
            if (!scene)
            {
                LOG_ERROR("Scene open failed {}: {}", uri, error);
                return nullptr;
            }
        }
        if (document_ref.Handle().GetRevision() != revision || document_ref.Resolve() != document)
        {
            LOG_ERROR("Scene document changed during eager open: {}", uri);
            return nullptr;
        }
        if (_is_playing)
            ExitPlayMode();
        if (_is_simulating)
            ExitSimulateMode();
        CloseTemporaryScene();
        // Existing render readers are joined by the Application scene/load stable point; retain replaced instances until recording joins.
        if (changed && Application::Instance() && !Application::Get().IsCpuOnly() && Application::Get()._is_multi_thread_rendering.load())
            _retired_temporary_scenes.push_back(existing->second);
        _all_scene[uri] = scene;
        _scene_asset_pins[uri] = resources.PinAsset(Guid(document->_header._guid));
        _scene_documents[uri] = document;
        _scene_document_revisions[uri] = revision;
        scene->_is_editing_instance = true;
        if (existing == _all_scene.end() || changed)
            scene->_saved_edit_revision = scene->_edit_revision;
        if ((existing == _all_scene.end() || changed) && document->_scene_format_version < SceneAssetDocument::kCurrentSceneFormatVersion)
            scene->MarkDirty(); // Preserve the legacy explicit Save-All upgrade workflow without rewriting at load.
        _p_current = scene.get();
        _p_current->_tlas_dirty = true;
        const auto streaming_lifetime = _streaming_lifetime.lock();
        if (_streaming && (!streaming_lifetime || streaming_lifetime->_scene != _p_current))
            StopStreaming();
        if (_p_current->IsEditorStreaming() && !_streaming)
        {
            String streaming_error;
            if (!ReconfigureEditorStreaming(*_p_current, *_scene_documents.at(uri), &streaming_error))
            {
                LOG_ERROR("Failed to restart streaming Edit Scene {}: {}", uri, streaming_error);
                return nullptr;
            }
        }
        MemoryDebugService::Get().RecordLifecycleMarker("scene_load", uri);
        return scene;
    }

    bool SceneMgr::SaveScene(Scene &scene, String *error)
    {
        auto fail = [&](String message)
        {
            if (error)
                *error = std::move(message);
            return false;
        };
        if (_fixed_updating || !scene._is_editing_instance || &scene == _runtime_scene.get())
            return fail("Scene save requires an explicitly owned editing instance at an owner stable point");
        auto found = std::find_if(_all_scene.begin(), _all_scene.end(), [&](const auto &entry) { return entry.second.get() == &scene; });
        if (found == _all_scene.end())
            return fail("Scene instance is not owned by this manager");
        if (Application::Instance())
            Application::Get().WaitForPendingRenderFrame();
        scene._register.WaitForSystems();
        // Save captures Main-owned authoring state. Identity repair touches only persistent UUID/index metadata, not render owners;
        // sealed readers joined above, while an open frame already consumes immutable command snapshots. Keep UI save available.
        auto &resources = AssetSystem::Get();
        auto candidate = MakeRef<SceneAssetDocument>();
        candidate->_header = _scene_documents.at(found->first)->_header;
        String capture_error;
        scene.EnsureValidEntityIdentities();
        if (!EntitySerializer::BuildSceneDocument(scene, *candidate, &capture_error))
            return fail(capture_error);
        const u64 captured_edit_revision = scene._edit_revision;
        AssetEditPublication publication;
        const auto state = resources.Authoring().EditState(scene.AssetGuid());
        if (!resources.Authoring().SaveSceneDocument(scene.AssetGuid(), candidate, state._revision,
                                                     _scene_document_revisions.at(found->first), &publication))
            return fail("Scene document save rejected: stale revision, invalid document or storage failure");
        _scene_document_revisions[found->first] = publication._snapshot_revision;
        _scene_documents[found->first] = resources.GetHandle<SceneAssetDocument>(scene.AssetGuid()).Resolve();
        if (scene.IsEditorStreaming())
        {
            scene._streaming_authoring_document = _scene_documents[found->first];
            if (ActiveScene() == &scene)
            {
                if (!ReconfigureEditorStreaming(scene, *scene._streaming_authoring_document, error))
                    return fail("Scene saved, but its Editor streaming coordinator could not refresh");
            }
        }
        scene._saved_edit_revision = captured_edit_revision;
        scene._has_document_edits = resources.Authoring().EditState(scene.AssetGuid())._revision != publication._revision;
        return true;
    }

    bool SceneMgr::SaveAllScenes()
    {
        for (const auto &[uri, scene] : _all_scene)
        {
            if (!scene->HasUnsavedEdits())
                continue;
            String error;
            if (!SaveScene(*scene, &error))
            {
                LOG_ERROR("Scene save failed {}: {}", uri, error);
                return false;
            }
        }
        return true;
    }

    void SceneMgr::OpenTemporaryScene(Ref<Scene> scene, const Guid &prefab_asset_guid, ECS::Entity prefab_root_entity)
    {
        if (scene == nullptr)
            return;
        if (_fixed_updating || (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Open temporary Scene")))
        {
            _deferred_mode_commands.push_back([this, scene = std::move(scene), prefab_asset_guid, prefab_root_entity]
                                             { OpenTemporaryScene(scene, prefab_asset_guid, prefab_root_entity); });
            return;
        }
        if (_is_playing) ExitPlayMode();
        if (_is_simulating) ExitSimulateMode();
        CloseTemporaryScene();
        if (_p_current != nullptr && _p_current->IsEditorStreaming())
            StopStreaming();
        _scene_before_temporary = _p_current;
        _temporary_scene = std::move(scene);
        _p_current = _temporary_scene.get();
        _p_current->_tlas_dirty = true;
        _temporary_prefab_asset_guid = prefab_asset_guid;
        _temporary_prefab_pin = AssetSystem::Get().PinAsset(prefab_asset_guid, EAssetPinReason::kEditSession);
        _temporary_prefab_root_entity = prefab_root_entity;
        _temporary_scene_initial_edit_revision = _temporary_scene->EditRevision();
        if (Application::Instance() && !Application::Get().IsCpuOnly()) RenderPipeline::Get().SetPreviewCamera(nullptr, nullptr);
        Camera::sMain = _p_current->FindMainCamera();
        Camera::sCurrent = Camera::sScene != nullptr ? Camera::sScene : Camera::sMain;
    }
    void SceneMgr::CloseTemporaryScene()
    {
        if (_temporary_scene == nullptr)
            return;
        if (_fixed_updating || (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Close temporary Scene")))
        {
            _deferred_mode_commands.push_back([this] { CloseTemporaryScene(); });
            return;
        }
        if (_is_playing) ExitPlayMode();
        if (_is_simulating) ExitSimulateMode();
        if (Application::Instance() && !Application::Get().IsCpuOnly()) ScriptSystem::Get().OnSceneDestroyed(_temporary_scene.get());
        _p_current = _scene_before_temporary;
        if (_p_current != nullptr)
            _p_current->_tlas_dirty = true;
        _scene_before_temporary = nullptr;
        if (Application::Instance() && !Application::Get().IsCpuOnly()) _retired_temporary_scenes.push_back(std::move(_temporary_scene));
        else _temporary_scene.reset();
        _temporary_prefab_asset_guid = Guid::EmptyGuid();
        _temporary_prefab_pin.Reset();
        _temporary_prefab_root_entity = ECS::kInvalidEntity;
        _temporary_scene_initial_edit_revision = 0u;
        Camera::sMain = _p_current != nullptr ? _p_current->FindMainCamera() : nullptr;
        Camera::sCurrent = Camera::sScene != nullptr ? Camera::sScene : Camera::sMain;
        if (_p_current != nullptr && _p_current->IsEditorStreaming() && !_streaming)
        {
            SceneAssetDocument document;
            String error;
            if (!EntitySerializer::BuildSceneDocument(*_p_current, document, &error) ||
                !ReconfigureEditorStreaming(*_p_current, document, &error))
                LOG_ERROR("Could not resume Editor streaming after closing a temporary Scene: {}", error);
        }
    }
    void SceneMgr::EnterPlayMode()
    {
        if (_is_playing || !_p_current)
            return;
        if (_fixed_updating)
        {
            _deferred_mode_commands.push_back([this] { EnterPlayMode(); });
            return;
        }
        if (_p_current->IsEditorStreaming() && !_p_current->StreamingEnabled())
        {
            LOG_WARNING("Wait for the Scene to finish loading before entering Play");
            return;
        }
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Enter play mode"))
        {
            _deferred_mode_commands.push_back([this] { EnterPlayMode(); });
            return;
        }
        _p_current->_register.WaitForSystems();
        if (_p_current->StreamingEnabled())
        {
            auto document = MakeRef<SceneAssetDocument>();
            String error;
            if (!EntitySerializer::BuildSceneDocument(*_p_current, *document, &error))
            {
                LOG_ERROR("Streaming Play capture failed: {}", error);
                return;
            }
            auto runtime_scene = CreateStreamingRuntime(document, _p_current->_tlas_buffer != nullptr, &error, _p_current);
            if (!runtime_scene)
            {
                LOG_ERROR("Streaming Play startup failed: {}", error);
                return;
            }
            ActivatePlayScene(std::move(runtime_scene), _p_current);
            return;
        }
        // Clone the current editing snapshot, including unsaved and explicitly owned procedural/exact-version bindings.
        // The common entity reset clears script/physics/animation runtime state without reacquiring current asset versions.
        const bool has_render_resources = _p_current->_tlas_buffer != nullptr;
        auto runtime_scene = MakeRef<Scene>(*_p_current);
        runtime_scene->_is_editing_instance = false;
        runtime_scene->_has_document_edits = false;
        runtime_scene->_pending_scene_commands.clear();
        runtime_scene->_lifetime_reference.reset();
        runtime_scene->_wind_field_snapshot = {};
        runtime_scene->_wind_updated_in_update = false;
        runtime_scene->_weather_runtime._controller.reset();
        runtime_scene->_weather_runtime._preset_applied = Guid::EmptyGuid();
        runtime_scene->_weather_runtime._wind_was_active = false;
        runtime_scene->Name(_p_current->Name() + "_copy");
        EntitySerializer::ResetRuntimeState(*runtime_scene);
        runtime_scene->_dirty = true;
        runtime_scene->_total_renderable_count = 0u;
        runtime_scene->_tlas_over_capacity_warning_active = false;
        runtime_scene->_scene_mesh_data.reset();
        runtime_scene->_blas_buffer.reset();
        runtime_scene->_tlas_buffer.reset();
        runtime_scene->_tlas_nodes.clear();
        runtime_scene->_tlas_renderables.clear();
        runtime_scene->_bvh_nodes_range.clear();
        runtime_scene->_mesh_bvh_node_triangle_offset.clear();
        runtime_scene->_triangle_count = runtime_scene->_blas_node_count = 0u;
        runtime_scene->_last_tlas_renderable_count = 0u;
        runtime_scene->_tlas_rebuild_count = runtime_scene->_tlas_skipped_rebuild_count = 0u;
        if (has_render_resources)
        {
            BufferDesc description;
            description._is_random_write = false;
            description._target = EGPUBufferTarget::kStructured;
            description._element_num = RenderConstants::kMaxSoftwareRayTracingPrimitiveCount * 2u;
            description._element_size = sizeof(LBVHNode);
            description._size = description._element_size * description._element_num;
            runtime_scene->_tlas_buffer = GPUBuffer::Create(description);
            runtime_scene->_tlas_buffer->Name(runtime_scene->Name() + "_tlas_buffer");
        }
        InstantiateRuntimeMaterials(*runtime_scene);
        ActivatePlayScene(std::move(runtime_scene), _p_current);
    }

    void SceneMgr::ActivatePlayScene(Ref<Scene> runtime_scene, Scene *source)
    {
        if (_is_simulating)
            ExitSimulateMode();
        if (Application::Instance() && !Application::Get().IsCpuOnly())
            RenderPipeline::Get().SetPreviewCamera(nullptr, nullptr);
        _runtime_scene = std::move(runtime_scene);
        if (Application::Instance())
            Application::Get()._is_playing_mode = true;
        _is_playing = true;
        _physics3d_paused = _physics3d_single_step = false;
        _runtime_scene_src = source;
        if (auto *vfx = _runtime_scene->GetRegister().GetSystem<ECS::VfxSystem>())
        {
            vfx->BindScene(_runtime_scene.get());
            vfx->SetRuntimeScene(true);
            vfx->SetAutoDestroyAllowed(true);
        }
        _p_current = _runtime_scene.get();
        MemoryDebugService::Get().RecordLifecycleMarker("play_start", _runtime_scene->Name());
        if (_physics3d)
        {
            auto *physics = _runtime_scene->EnablePhysics3D(*_physics3d);
            physics->Clear(_runtime_scene->GetRegister());
            physics->SetSimulating(true);
        }
        _p_current->_tlas_dirty = true;
        Camera::sMain = _runtime_scene->FindMainCamera();
        Camera::sCurrent = Camera::sMain != nullptr ? Camera::sMain : Camera::sScene;
    }

    void SceneMgr::ExitPlayMode()
    {
        if (!_is_playing || !_runtime_scene)
            return;
        if (_fixed_updating || (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Exit play mode")))
        {
            _deferred_mode_commands.push_back([this] { ExitPlayMode(); });
            return;
        }
        Scene *editing_source = _runtime_scene_src;
        Ref<SceneAssetDocument> editing_snapshot;
        if (editing_source != nullptr && editing_source->IsEditorStreaming())
        {
            editing_snapshot = MakeRef<SceneAssetDocument>();
            String capture_error;
            if (!EntitySerializer::BuildSceneDocument(*editing_source, *editing_snapshot, &capture_error))
            {
                LOG_ERROR("Could not preserve the streaming Edit Scene overlay after Play: {}", capture_error);
                editing_snapshot.reset();
            }
        }
        StopStreaming();
        // The runtime scene may be retired for render-thread safety, so stop its script callbacks
        // before deferring destruction.
        if (Application::Instance() && !Application::Get().IsCpuOnly())
            ScriptSystem::Get().OnSceneDestroyed(_runtime_scene.get());
        if (Application::Instance() && Application::Get().GetWindowPtr()) Application::Get().GetWindow().SetRelativeMouseMode(false);
        if (auto *physics = _runtime_scene->GetRegister().GetSystem<ECS::Physics3DSystem>())
            physics->Stop(_runtime_scene->GetRegister());
        _p_current = _runtime_scene_src;
        // Reactivation refreshes the editing scene's render state; runtime GPU caches have independent owners.
        if (_p_current != nullptr)
            _p_current->_tlas_dirty = true;
        _runtime_scene_src = nullptr;
        if (Application::Instance() && !Application::Get().IsCpuOnly() && Application::Get()._is_multi_thread_rendering.load())
        {
            // The render thread may still be recording draw commands captured from the runtime scene.
            // Keep it alive until RenderPipeline has waited for that frame to finish recording.
            _retired_runtime_scenes.push_back(_runtime_scene);
            _runtime_scene = nullptr;
        }
        else
        {
            _runtime_scene.reset();
        }
        Camera::sMain = nullptr;
        Camera::sCurrent = Camera::sScene;
        if (Application::Instance()) Application::Get()._is_playing_mode = false;
        _is_playing = _physics3d_paused = _physics3d_single_step = false;
        if (editing_source != nullptr && editing_source->IsEditorStreaming() && editing_snapshot != nullptr)
        {
            String streaming_error;
            if (!ReconfigureEditorStreaming(*editing_source, *editing_snapshot, &streaming_error))
                LOG_ERROR("Could not resume streaming Edit Scene after Play: {}", streaming_error);
        }
        MemoryDebugService::Get().RecordLifecycleMarker("play_stop");
    }

    void SceneMgr::ReleaseRetiredRuntimeScene()
    {
        if (_retired_runtime_scenes.empty() && _retired_temporary_scenes.empty())
            return;
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Release retired Scenes"))
            return;
        // Every relevant CPU reader has joined; native GPU owners remain independently fence-gated.
        _retired_runtime_scenes.clear();
        _retired_temporary_scenes.clear();
    }
    void SceneMgr::EnterSimulateMode()
    {
        if (_is_simulating || !_p_current || _is_playing)
            return;
        if (_fixed_updating)
        {
            _deferred_mode_commands.push_back([this] { EnterSimulateMode(); });
            return;
        }
        if (_p_current->IsEditorStreaming())
        {
            LOG_WARNING("Simulation requires a fully loaded Scene; disable streaming and wait for loading to finish");
            return;
        }
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Enter simulate mode"))
        {
            _deferred_mode_commands.push_back([this] { EnterSimulateMode(); });
            return;
        }
        _transform_cache.clear();
        _simulated_scene = _p_current;
        auto &r = _p_current->GetRegister();
        u32 index = 0;
        for (auto &t: r.View<ECS::TransformComponent>())
        {
            _transform_cache.emplace_back(r.GetEntity<ECS::TransformComponent>(index++), t._local_transform);
            t.ResetRenderInterpolation();
        }
        if (_physics3d)
        {
            auto *physics = _p_current->EnablePhysics3D(*_physics3d);
            physics->Clear(r);
            physics->SetSimulating(true);
        }
        _is_simulating = true;
        if (auto *vfx = _simulated_scene->GetRegister().GetSystem<ECS::VfxSystem>()) vfx->SetRuntimeScene(true);
        _physics3d_paused = _physics3d_single_step = false;
        if (Application::Instance()) Application::Get()._is_simulate_mode = true;
    }
    void SceneMgr::ExitSimulateMode()
    {
        if (!_is_simulating || !_simulated_scene)
            return;
        if (_fixed_updating || (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Exit simulate mode")))
        {
            _deferred_mode_commands.push_back([this] { ExitSimulateMode(); });
            return;
        }
        if (Application::Instance() && Application::Get().GetWindowPtr()) Application::Get().GetWindow().SetRelativeMouseMode(false);
        auto &r = _simulated_scene->GetRegister();
        if (auto *vfx = r.GetSystem<ECS::VfxSystem>())
        {
            vfx->Reset();
            vfx->SetRuntimeScene(false);
        }
        for (const auto &[entity, initial] : _transform_cache)
        {
            if (!r.IsAlive(entity)) continue;
            if (auto *transform = r.GetComponent<ECS::TransformComponent>(entity))
            {
                transform->SetLocalTransform(initial);
                transform->ResetRenderInterpolation();
            }
        }
        if (auto *physics = r.GetSystem<ECS::Physics3DSystem>()) physics->Clear(r);
        for (auto &c: r.View<ECS::CRigidBody>())
        {
            c._velocity = Vector3f::kZero;
            c._angular_velocity = Vector3f::kZero;
        }
        if (auto *transforms = r.GetSystem<ECS::TransformSystem>()) transforms->UpdateFixed(r);
        _simulated_scene->UpdateRenderTransforms(0.0f);
        if (Application::Instance()) Application::Get()._is_simulate_mode = false;
        _is_simulating = _physics3d_paused = _physics3d_single_step = false;
        _simulated_scene = nullptr;
        _transform_cache.clear();
    }
    #pragma endregion
    //-----------------------------------------------------------------------SceneMgr----------------------------------------------------------------------------
}// namespace Ailu
