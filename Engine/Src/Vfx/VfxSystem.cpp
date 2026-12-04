#include "Vfx/VfxSystem.h"
#include "Vfx/VfxAsset.h"

#include "Assets/Asset.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/Vfx/VfxRenderData.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Ailu::ECS
{
    SystemTypeId VfxSystem::StaticSystemTypeId()
    {
        return Ailu::ECS::GetSystemTypeId<VfxSystem>();
    }

    namespace
    {
        constexpr const char *kStaleEntity = "stale_entity";
        constexpr const char *kComponentMissing = "vfx_component_missing";
        constexpr const char *kComponentDisabled = "vfx_component_disabled";
        constexpr const char *kEntityDisabled = "vfx_entity_disabled";
        constexpr const char *kAssetMissing = "vfx_asset_missing";
        constexpr const char *kBudgetExceeded = "vfx_budget_exceeded";
        constexpr const char *kInvalidSpeed = "invalid_playback_speed";
        constexpr const char *kInstanceUnavailable = "vfx_instance_unavailable";
        constexpr const char *kInvalidTransition = "invalid_playback_transition";
        constexpr const char *kTransformMissing = "vfx_transform_missing";
        constexpr const char *kWrongThread = "wrong_thread";
        constexpr const char *kSceneMismatch = "scene_mismatch";

        bool IsActiveState(EVfxInstanceState state)
        {
            return state == EVfxInstanceState::kPlaying || state == EVfxInstanceState::kDraining || state == EVfxInstanceState::kPaused;
        }
    }

    Ref<System> VfxSystem::Clone()
    {
        auto clone = MakeRef<VfxSystem>();
        clone->_entities = _entities;
        clone->_reserved_particle_budget = _reserved_particle_budget;
        // The owning Scene rebinds the clone after its Register has been copied.
        // A Scene/PIE clone receives a fresh simulation on its first runtime tick.
        return clone;
    }

    void VfxSystem::Reset()
    {
        for (auto &[entity, entry]: _runtime_entries)
        {
            (void) entity;
            ReleaseEntry(entry);
        }
        _runtime_entries.clear();
        _reserved_particle_count = 0u;
        _runtime_scene = false;
        _auto_destroy_allowed = false;
        auto snapshots = std::make_shared<VfxRenderSnapshotList>();
        std::shared_ptr<const VfxRenderSnapshotList> immutable_snapshots = std::move(snapshots);
        std::atomic_store_explicit(&_published_render_snapshots, std::move(immutable_snapshots), std::memory_order_release);
    }

    void VfxSystem::Update(Register &registry, f32 delta_time)
    {
        ResourceMgr *resources = ResourceMgr::TryGet();
        if (resources == nullptr)
        {
            for (auto &[entity, entry]: _runtime_entries)
            {
                (void) entity;
                const bool awake_started = entry._awake_started;
                ReleaseEntry(entry);
                entry._awake_started = awake_started;
                entry._error_code = kAssetMissing;
                entry._error_message = "ResourceMgr is unavailable in the current runtime phase";
            }
            PublishRenderSnapshots();
            return;
        }
        Reconcile(registry, *resources, delta_time);
        PublishRenderSnapshots();
    }

    VfxSystem::RuntimeEntry &VfxSystem::GetOrCreateEntry(Entity entity)
    {
        return _runtime_entries.try_emplace(entity).first->second;
    }

    u32 VfxSystem::DescriptionCapacity(const VfxAsset &asset) const
    {
        u64 capacity = 0u;
        for (const VfxEmitterDesc &emitter: asset.GetDescription()._emitters)
            if (emitter._enabled) capacity += emitter._capacity;
        return static_cast<u32>(std::min<u64>(capacity, std::numeric_limits<u32>::max()));
    }

    bool VfxSystem::ResolveAsset(RuntimeEntry &entry, const VfxComponent &component, ResourceMgr &resources)
    {
        const Guid &asset_guid = component._asset_guid;
        if (asset_guid.IsEmpty())
        {
            const bool awake_started = entry._awake_started;
            ReleaseEntry(entry);
            entry._awake_started = awake_started;
            entry._error_code = kAssetMissing;
            entry._error_message = "VFX component has no asset GUID";
            return false;
        }

        Asset *asset = resources.GetAsset(asset_guid);
        if (asset == nullptr || (asset->Record()._type == VfxAsset::StaticType() && asset->As<VfxAsset>() == nullptr))
        {
            // Scene metadata can be mounted before its object/snapshot has been loaded.
            // Resolve the URI on the owning Scene thread once before obtaining the typed snapshot handle.
            (void) resources.Load<VfxAsset>(asset_guid);
            asset = resources.GetAsset(asset_guid);
        }
        if (asset == nullptr || asset->Record()._type != VfxAsset::StaticType())
        {
            const bool awake_started = entry._awake_started;
            ReleaseEntry(entry);
            entry._awake_started = awake_started;
            entry._error_code = kAssetMissing;
            entry._error_message = "VFX asset GUID is missing or has the wrong type";
            return false;
        }

        const u64 asset_revision = asset->GetRevision();
        AssetHandle<VfxAsset> handle = resources.GetOrCreateAssetHandle<VfxAsset>(asset_guid);
        Ref<const VfxAsset> asset_snapshot = handle.Resolve();
        if (asset_snapshot == nullptr)
        {
            const bool awake_started = entry._awake_started;
            ReleaseEntry(entry);
            entry._awake_started = awake_started;
            entry._error_code = kAssetMissing;
            entry._error_message = "VFX asset has no published runtime snapshot";
            return false;
        }

        const u64 snapshot_revision = handle.GetRevision();
        const bool changed = entry._asset_guid != asset_guid || entry._asset_revision != asset_revision ||
                             entry._snapshot_revision != snapshot_revision || entry._asset_snapshot.get() != asset_snapshot.get() ||
                             entry._has_configured_seed_override != component._has_seed_override ||
                             (component._has_seed_override && entry._configured_seed_override != component._seed_override);
        if (changed)
        {
            const EVfxInstanceState previous_state = entry._instance ? entry._instance->State() : EVfxInstanceState::kStopped;
            const bool preserve_play_state = IsActiveState(previous_state);
            entry._asset_handle = handle;
            entry._asset_guid = asset_guid;
            entry._asset_revision = asset_revision;
            entry._snapshot_revision = snapshot_revision;
            entry._configured_seed_override = component._seed_override;
            entry._has_configured_seed_override = component._has_seed_override;
            entry._asset_snapshot = std::move(asset_snapshot);
            entry._failed_renderer_resource_loads.clear();
            if (!BuildInstance(entry, component, preserve_play_state, resources)) return false;
        }
        else if (entry._instance == nullptr)
        {
            if (!BuildInstance(entry, component, false, resources)) return false;
        }
        entry._error_code.clear();
        entry._error_message.clear();
        return true;
    }

    bool VfxSystem::BuildInstance(RuntimeEntry &entry, const VfxComponent &component, bool preserve_play_state, ResourceMgr &)
    {
        EVfxInstanceState previous_state = EVfxInstanceState::kStopped;
        if (entry._instance != nullptr) previous_state = entry._instance->State();
        const bool manual_play = entry._manual_play;
        const bool awake_started = entry._awake_started;
        const f32 playback_speed = entry._playback_speed;
        const f32 authored_playback_speed = entry._authored_playback_speed;
        const u64 configured_seed_override = entry._configured_seed_override;
        const bool has_configured_seed_override = entry._has_configured_seed_override;
        if (entry._reserved_capacity > _reserved_particle_count) _reserved_particle_count = 0u;
        else _reserved_particle_count -= entry._reserved_capacity;
        entry._reserved_capacity = 0u;
        entry._instance.reset();
        entry._render_snapshot.reset();

        if (entry._asset_snapshot == nullptr)
        {
            entry._error_code = kAssetMissing;
            entry._error_message = "VFX asset snapshot is unavailable";
            return false;
        }
        const u32 requested_capacity = DescriptionCapacity(*entry._asset_snapshot);
        if (requested_capacity > _reserved_particle_budget - std::min(_reserved_particle_budget, _reserved_particle_count))
        {
            entry._asset_guid = component._asset_guid;
            entry._manual_play = manual_play;
            entry._awake_started = awake_started;
            entry._error_code = kBudgetExceeded;
            entry._error_message = "Scene VFX reserved-particle budget would be exceeded";
            return false;
        }

        auto description = MakeRef<VfxEffectDesc>(entry._asset_snapshot->GetDescription());
        if (component._has_seed_override) description->_seed = component._seed_override;
        entry._instance = MakeScope<VfxInstance>(std::static_pointer_cast<const VfxEffectDesc>(description));
        if (!entry._instance->IsValid())
        {
            entry._instance.reset();
            entry._error_code = kInstanceUnavailable;
            entry._error_message = "VFX asset description is not supported by the CPU simulator";
            return false;
        }
        entry._reserved_capacity = requested_capacity;
        _reserved_particle_count += requested_capacity;
        entry._manual_play = manual_play;
        entry._awake_started = awake_started;
        entry._playback_speed = playback_speed;
        entry._authored_playback_speed = authored_playback_speed;
        entry._configured_seed_override = configured_seed_override;
        entry._has_configured_seed_override = has_configured_seed_override;
        entry._error_code.clear();
        entry._error_message.clear();
        if (preserve_play_state)
        {
            switch (previous_state)
            {
                case EVfxInstanceState::kPlaying:
                    entry._instance->Play();
                    break;
                case EVfxInstanceState::kPaused:
                    entry._instance->Play();
                    entry._instance->Pause();
                    break;
                case EVfxInstanceState::kDraining:
                    entry._instance->Play();
                    entry._instance->StopEmitting();
                    break;
                default:
                    break;
            }
        }
        return true;
    }

    void VfxSystem::ReleaseEntry(RuntimeEntry &entry)
    {
        if (entry._reserved_capacity > _reserved_particle_count) _reserved_particle_count = 0u;
        else _reserved_particle_count -= entry._reserved_capacity;
        entry._reserved_capacity = 0u;
        entry._asset_snapshot.reset();
        entry._instance.reset();
        entry._render_snapshot.reset();
        entry._asset_handle = {};
        entry._asset_guid = Guid::EmptyGuid();
        entry._asset_revision = 0u;
        entry._snapshot_revision = 0u;
        entry._preview_pinned = false;
        entry._preview_renderer_filter.clear();
        entry._preview_renderer_filter_enabled = false;
    }

    void VfxSystem::Reconcile(Register &registry, ResourceMgr &resources, f32 delta_time)
    {
        std::unordered_set<Entity> observed_entities;
        observed_entities.reserve(registry.EntityNum());
        u64 index = 0u;
        for (VfxComponent &component: registry.View<VfxComponent>())
        {
            const Entity entity = registry.GetEntity<VfxComponent>(index++);
            observed_entities.insert(entity);
            RuntimeEntry *existing = nullptr;
            if (const auto found = _runtime_entries.find(entity); found != _runtime_entries.end()) existing = &found->second;
            const bool entity_enabled = _scene != nullptr ? _scene->IsEntityEnabled(entity) : registry.IsEntityEnabled(entity);
            const bool component_enabled = registry.IsComponentEnabled<VfxComponent>(entity);
            const bool transform_enabled = registry.IsComponentEnabled<TransformComponent>(entity);
            if (!entity_enabled || !component_enabled || !transform_enabled || registry.GetComponent<TransformComponent>(entity) == nullptr)
            {
                if (existing != nullptr)
                {
                    const bool awake_started = existing->_awake_started;
                    ReleaseEntry(*existing);
                    existing->_awake_started = awake_started;
                    existing->_manual_play = false;
                    existing->_error_code = !entity_enabled ? kEntityDisabled : !component_enabled ? kComponentDisabled : kTransformMissing;
                    existing->_error_message = !entity_enabled ? "VFX entity is disabled"
                                           : !component_enabled ? "VFX component is disabled"
                                                                : "VFX entity requires an enabled TransformComponent";
                }
                continue;
            }

            const bool start_on_awake = _runtime_scene && component._play_on_awake &&
                                        (existing == nullptr || !existing->_awake_started);
            if (existing == nullptr && !start_on_awake) continue;
            RuntimeEntry &entry = existing != nullptr ? *existing : GetOrCreateEntry(entity);
            if (existing == nullptr || entry._authored_playback_speed != component._playback_speed)
            {
                entry._playback_speed = component._playback_speed;
                entry._authored_playback_speed = component._playback_speed;
            }
            if (!std::isfinite(component._playback_speed) || component._playback_speed < 0.0f || component._playback_speed > 64.0f)
            {
                entry._error_code = kInvalidSpeed;
                entry._error_message = "VFX playback speed must be finite and in [0,64]";
                entry._render_snapshot.reset();
                continue;
            }
            if (!entry._preview_pinned && !ResolveAsset(entry, component, resources)) continue;
            if (start_on_awake)
            {
                if (entry._instance != nullptr && entry._instance->Play()) entry._awake_started = true;
                else
                {
                    entry._error_code = kInstanceUnavailable;
                    entry._error_message = "Play on Awake could not start the VFX instance";
                }
            }
            if (entry._instance == nullptr) continue;
            if (entry._instance->State() == EVfxInstanceState::kStopped)
            {
                entry._render_snapshot.reset();
                continue;
            }
            if (entry._instance->State() == EVfxInstanceState::kFinished)
            {
                entry._render_snapshot.reset();
                QueueAutoDestroy(entity, entry, component._auto_destroy);
                continue;
            }
            if (!IsActiveState(entry._instance->State())) continue;

            const TransformComponent *transform = registry.GetComponent<TransformComponent>(entity);
            if (!entry._instance->Advance(delta_time * entry._playback_speed, transform->GetWorldMatrix()))
            {
                entry._error_code = entry._instance->Diagnostics()._last_error_code;
                entry._error_message = "VFX simulation rejected scene delta or transform";
            }
            if (component._visible && entry._instance->Diagnostics()._alive != 0u)
            {
                Ref<Render::VfxCpuRenderSnapshot> render_snapshot =
                        Render::BuildVfxRenderSnapshot(*entry._instance, entry._asset_snapshot->GetDescription(), entity);
                if (render_snapshot != nullptr)
                    ResolveRendererResources(entry, *render_snapshot, entry._asset_snapshot->GetDescription(), resources);
                if (render_snapshot != nullptr && entry._preview_renderer_filter_enabled && !entry._preview_renderer_filter.empty())
                {
                    Vector<Render::VfxCpuEmitterPacket> visible_emitters;
                    for (Render::VfxCpuEmitterPacket &packet: render_snapshot->_emitters)
                        if (std::find(entry._preview_renderer_filter.begin(), entry._preview_renderer_filter.end(), packet._emitter_id) !=
                            entry._preview_renderer_filter.end())
                            visible_emitters.push_back(std::move(packet));
                    render_snapshot->_emitters = std::move(visible_emitters);
                }
                entry._render_snapshot = std::move(render_snapshot);
            }
            else
                entry._render_snapshot.reset();

            if (entry._instance->State() == EVfxInstanceState::kFinished) QueueAutoDestroy(entity, entry, component._auto_destroy);
        }

        for (auto iterator = _runtime_entries.begin(); iterator != _runtime_entries.end();)
        {
            if (!registry.IsAlive(iterator->first) || !observed_entities.contains(iterator->first))
            {
                ReleaseEntry(iterator->second);
                iterator = _runtime_entries.erase(iterator);
            }
            else
                ++iterator;
        }
    }

    void VfxSystem::QueueAutoDestroy(Entity entity, RuntimeEntry &entry, bool auto_destroy)
    {
        if (!auto_destroy || !_auto_destroy_allowed || !entry._awake_started || entry._auto_destroy_queued || _scene == nullptr) return;
        _scene->RemoveObject(entity);
        entry._auto_destroy_queued = true;
    }

    void VfxSystem::ResolveRendererResources(RuntimeEntry &entry, Render::VfxCpuRenderSnapshot &snapshot,
                                                  const VfxEffectDesc &description, ResourceMgr &resources) const
    {
        if (resources.IsCpuOnly()) return;
        for (auto &packet: snapshot._emitters)
        {
            const auto emitter = std::find_if(description._emitters.begin(), description._emitters.end(),
                                              [&packet](const VfxEmitterDesc &value) { return value._id == packet._emitter_id; });
            if (emitter == description._emitters.end() || packet._particles.empty()) continue;
            packet._material_snapshots.resize(packet._renderers.size());
            packet._texture_snapshots.resize(packet._renderers.size());
            for (size_t renderer_index = 0u; renderer_index < packet._renderers.size() && renderer_index < emitter->_renderers.size(); ++renderer_index)
            {
                const VfxRendererDesc &renderer = emitter->_renderers[renderer_index];
                if (!renderer._material_guid.IsEmpty())
                {
                    Asset *asset = resources.GetAsset(renderer._material_guid);
                    if (asset == nullptr && !entry._failed_renderer_resource_loads.contains(renderer._material_guid)) (void) resources.Load<Render::Material>(renderer._material_guid);
                    asset = resources.GetAsset(renderer._material_guid);
                    if (asset != nullptr && asset->Record()._type == Render::Material::StaticType())
                    {
                        const auto handle = resources.GetOrCreateAssetHandle<Render::Material>(renderer._material_guid);
                        Ref<const Render::Material> material = handle.Resolve();
                        if (material == nullptr) material = resources.Load<Render::Material>(renderer._material_guid);
                        if (material == nullptr)
                            entry._failed_renderer_resource_loads.insert(renderer._material_guid);
                        else
                        {
                            entry._failed_renderer_resource_loads.erase(renderer._material_guid);
                            for (const auto &[texture_name, texture_guid]: material->TextureGuids())
                            {
                                (void) texture_name;
                                if (texture_guid.IsEmpty()) continue;
                                Asset *texture_asset = resources.GetAsset(texture_guid);
                                if (texture_asset == nullptr && entry._failed_renderer_resource_loads.contains(texture_guid)) continue;
                                if (texture_asset == nullptr) (void) resources.Load<Render::Texture2D>(texture_guid);
                                texture_asset = resources.GetAsset(texture_guid);
                                if (texture_asset == nullptr || texture_asset->Record()._type != Render::Texture2D::StaticType())
                                {
                                    entry._failed_renderer_resource_loads.insert(texture_guid);
                                    continue;
                                }
                                const auto texture_handle = resources.GetOrCreateAssetHandle<Render::Texture2D>(texture_guid);
                                Ref<const Render::Texture2D> texture = texture_handle.Resolve();
                                if (texture == nullptr) texture = resources.Load<Render::Texture2D>(texture_guid);
                                if (texture == nullptr) entry._failed_renderer_resource_loads.insert(texture_guid);
                                else entry._failed_renderer_resource_loads.erase(texture_guid);
                            }
                        }
                        packet._material_snapshots[renderer_index] = std::move(material);
                    }
                    else if (asset == nullptr) entry._failed_renderer_resource_loads.insert(renderer._material_guid);
                }
                if (!renderer._texture_guid.IsEmpty())
                {
                    Asset *asset = resources.GetAsset(renderer._texture_guid);
                    if (asset == nullptr && entry._failed_renderer_resource_loads.contains(renderer._texture_guid)) continue;
                    if (asset == nullptr) (void) resources.Load<Render::Texture2D>(renderer._texture_guid);
                    asset = resources.GetAsset(renderer._texture_guid);
                    if (asset != nullptr && asset->Record()._type == Render::Texture2D::StaticType())
                    {
                        const auto handle = resources.GetOrCreateAssetHandle<Render::Texture2D>(renderer._texture_guid);
                        Ref<const Render::Texture2D> texture = handle.Resolve();
                        if (texture == nullptr) texture = resources.Load<Render::Texture2D>(renderer._texture_guid);
                        if (texture == nullptr) entry._failed_renderer_resource_loads.insert(renderer._texture_guid);
                        else entry._failed_renderer_resource_loads.erase(renderer._texture_guid);
                        packet._texture_snapshots[renderer_index] = std::move(texture);
                    }
                    else if (asset == nullptr) entry._failed_renderer_resource_loads.insert(renderer._texture_guid);
                }
            }
        }
    }

    void VfxSystem::PublishRenderSnapshots()
    {
        auto snapshots = std::make_shared<VfxRenderSnapshotList>();
        snapshots->reserve(_runtime_entries.size());
        for (auto &[entity, entry]: _runtime_entries)
        {
            (void) entity;
            if (entry._render_snapshot != nullptr) snapshots->push_back(entry._render_snapshot);
        }
        std::shared_ptr<const VfxRenderSnapshotList> immutable_snapshots = std::move(snapshots);
        std::atomic_store_explicit(&_published_render_snapshots, std::move(immutable_snapshots), std::memory_order_release);
    }

    Ref<const VfxRenderSnapshotList> VfxSystem::RenderSnapshots() const
    {
        return std::atomic_load_explicit(&_published_render_snapshots, std::memory_order_acquire);
    }

    bool VfxSystem::Control(Register &registry, Entity entity, EVfxPlaybackAction action, String &error)
    {
        error.clear();
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = kWrongThread;
            return false;
        }
        if (_scene != nullptr && &_scene->GetRegister() != &registry)
        {
            error = kSceneMismatch;
            return false;
        }
        if (!registry.IsAlive(entity))
        {
            error = kStaleEntity;
            return false;
        }
        VfxComponent *component = registry.GetComponent<VfxComponent>(entity);
        if (component == nullptr)
        {
            error = kComponentMissing;
            return false;
        }
        if (!registry.IsEntityEnabled(entity))
        {
            error = kEntityDisabled;
            return false;
        }
        if (!registry.IsComponentEnabled<VfxComponent>(entity))
        {
            error = kComponentDisabled;
            return false;
        }
        if (!registry.IsComponentEnabled<TransformComponent>(entity) || registry.GetComponent<TransformComponent>(entity) == nullptr)
        {
            error = kTransformMissing;
            return false;
        }

        const bool starts_or_restarts = action == EVfxPlaybackAction::kPlay || action == EVfxPlaybackAction::kRestart;
        ResourceMgr *resources = starts_or_restarts ? ResourceMgr::TryGet() : nullptr;
        if (starts_or_restarts && resources == nullptr)
        {
            error = kAssetMissing;
            return false;
        }
        auto existing_entry = _runtime_entries.find(entity);
        if (!starts_or_restarts && existing_entry == _runtime_entries.end())
        {
            if (action == EVfxPlaybackAction::kStopAndClear) return true;
            error = kInvalidTransition;
            return false;
        }
        const bool created_entry = starts_or_restarts && existing_entry == _runtime_entries.end();
        RuntimeEntry *entry = existing_entry != _runtime_entries.end() ? &existing_entry->second : &GetOrCreateEntry(entity);
        if (created_entry)
        {
            entry->_playback_speed = component->_playback_speed;
            entry->_authored_playback_speed = component->_playback_speed;
        }
        if (starts_or_restarts)
        {
            if (!entry->_preview_pinned && !ResolveAsset(*entry, *component, *resources))
            {
                error = entry->_error_code;
                return false;
            }
            if (entry->_instance == nullptr && !BuildInstance(*entry, *component, false, *resources))
            {
                error = entry->_error_code;
                return false;
            }
            const EVfxInstanceState previous_state = entry->_instance->State();
            const bool clear_output = action == EVfxPlaybackAction::kRestart || previous_state == EVfxInstanceState::kStopped ||
                                      previous_state == EVfxInstanceState::kFinished;
            const bool started = action == EVfxPlaybackAction::kPlay ? entry->_instance->Play() : entry->_instance->Restart();
            if (!started)
            {
                error = kInvalidTransition;
                return false;
            }
            entry->_manual_play = true;
            entry->_awake_started = true;
            entry->_auto_destroy_queued = false;
            if (clear_output)
            {
                entry->_render_snapshot.reset();
                PublishRenderSnapshots();
            }
            return true;
        }

        if (entry->_instance == nullptr)
        {
            error = kInvalidTransition;
            return false;
        }
        bool result = false;
        switch (action)
        {
            case EVfxPlaybackAction::kPause:
                result = entry->_instance->Pause();
                break;
            case EVfxPlaybackAction::kResume:
                result = entry->_instance->Resume();
                break;
            case EVfxPlaybackAction::kStopEmitting:
                result = entry->_instance->StopEmitting();
                entry->_manual_play = false;
                break;
            case EVfxPlaybackAction::kStopAndClear:
                entry->_instance->StopAndClear();
                entry->_render_snapshot.reset();
                entry->_manual_play = false;
                result = true;
                break;
            default:
                break;
        }
        if (!result)
        {
            error = kInvalidTransition;
            return false;
        }
        if (action == EVfxPlaybackAction::kStopAndClear) PublishRenderSnapshots();
        return true;
    }

    bool VfxSystem::SetPlaybackSpeed(Register &registry, Entity entity, f32 speed, String &error)
    {
        error.clear();
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = kWrongThread;
            return false;
        }
        if (_scene != nullptr && &_scene->GetRegister() != &registry)
        {
            error = kSceneMismatch;
            return false;
        }
        if (!std::isfinite(speed) || speed < 0.0f || speed > 64.0f)
        {
            error = kInvalidSpeed;
            return false;
        }
        if (!registry.IsAlive(entity))
        {
            error = kStaleEntity;
            return false;
        }
        VfxComponent *component = registry.GetComponent<VfxComponent>(entity);
        if (component == nullptr)
        {
            error = kComponentMissing;
            return false;
        }
        if (!registry.IsEntityEnabled(entity))
        {
            error = kEntityDisabled;
            return false;
        }
        if (!registry.IsComponentEnabled<VfxComponent>(entity))
        {
            error = kComponentDisabled;
            return false;
        }
        if (!registry.IsComponentEnabled<TransformComponent>(entity) || registry.GetComponent<TransformComponent>(entity) == nullptr)
        {
            error = kTransformMissing;
            return false;
        }
        RuntimeEntry &entry = GetOrCreateEntry(entity);
        if (entry._authored_playback_speed == 1.0f && entry._instance == nullptr && entry._asset_guid.IsEmpty())
            entry._authored_playback_speed = component->_playback_speed;
        entry._playback_speed = speed;
        return true;
    }

    bool VfxSystem::Inspect(const Register &registry, Entity entity, VfxRuntimeSnapshot &out_snapshot, String &error) const
    {
        error.clear();
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = kWrongThread;
            return false;
        }
        if (_scene != nullptr && &_scene->GetRegister() != &registry)
        {
            error = kSceneMismatch;
            return false;
        }
        out_snapshot = {};
        if (!registry.IsAlive(entity))
        {
            error = kStaleEntity;
            return false;
        }
        const VfxComponent *component = registry.GetComponent<VfxComponent>(entity);
        if (component == nullptr)
        {
            error = kComponentMissing;
            return false;
        }
        out_snapshot._asset_guid = component->_asset_guid;
        out_snapshot._playback_speed = component->_playback_speed;
        out_snapshot._component_enabled = (_scene == nullptr ? registry.IsEntityEnabled(entity) : _scene->IsEntityEnabled(entity)) &&
                                          registry.IsComponentEnabled<VfxComponent>(entity) &&
                                          registry.IsComponentEnabled<TransformComponent>(entity) &&
                                          registry.GetComponent<TransformComponent>(entity) != nullptr;
        if (!out_snapshot._component_enabled)
        {
            if (!(_scene == nullptr ? registry.IsEntityEnabled(entity) : _scene->IsEntityEnabled(entity)))
            {
                out_snapshot._error_code = kEntityDisabled;
                out_snapshot._error_message = "VFX entity is disabled";
            }
            else if (!registry.IsComponentEnabled<VfxComponent>(entity))
            {
                out_snapshot._error_code = kComponentDisabled;
                out_snapshot._error_message = "VFX component is disabled";
            }
            else
            {
                out_snapshot._error_code = kTransformMissing;
                out_snapshot._error_message = "VFX entity requires an enabled TransformComponent";
            }
            return true;
        }
        const auto found = _runtime_entries.find(entity);
        if (found == _runtime_entries.end())
        {
            if (!out_snapshot._component_enabled)
            {
                out_snapshot._error_code = !registry.IsEntityEnabled(entity) ? kEntityDisabled : kComponentDisabled;
                out_snapshot._error_message = !registry.IsEntityEnabled(entity) ? "VFX entity is disabled" : "VFX component is disabled";
            }
            return true;
        }
        const RuntimeEntry &entry = found->second;
        out_snapshot._playback_speed = entry._playback_speed;
        out_snapshot._asset_revision = entry._asset_revision;
        out_snapshot._snapshot_revision = entry._snapshot_revision;
        out_snapshot._error_code = entry._error_code;
        out_snapshot._error_message = entry._error_message;
        if (entry._instance != nullptr)
        {
            // These revisions and counters describe the bound instance, including before the next owner tick applies a new component GUID.
            out_snapshot._asset_guid = entry._asset_guid;
            out_snapshot._available = entry._instance->IsValid();
            out_snapshot._state = entry._instance->State();
            out_snapshot._simulation_time = entry._instance->SimulationTime();
            out_snapshot._diagnostics = entry._instance->Diagnostics();
            Vector<VfxEmitterDiagnostics> emitter_diagnostics;
            entry._instance->CopyEmitterDiagnostics(emitter_diagnostics);
            out_snapshot._emitters.reserve(emitter_diagnostics.size());
            for (const VfxEmitterDiagnostics &diagnostics: emitter_diagnostics)
                out_snapshot._emitters.push_back({diagnostics._emitter_id, diagnostics._alive, diagnostics._capacity,
                                                  diagnostics._peak_alive, diagnostics._spawned, diagnostics._died,
                                                  diagnostics._dropped_spawn, diagnostics._allocated_bytes,
                                                  diagnostics._emission_elapsed, diagnostics._emitting});
        }
        return true;
    }

    bool VfxSystem::Sample(const Register &registry, Entity entity, Guid emitter_id, u32 max_samples,
                           Vector<VfxParticleSample> &out_samples, String &error, bool world_space) const
    {
        out_samples.clear();
        if (max_samples == 0u || max_samples > 256u)
        {
            error = "sample_limit_out_of_range";
            return false;
        }
        const auto found = _runtime_entries.find(entity);
        if (found == _runtime_entries.end() || found->second._instance == nullptr || !found->second._instance->IsValid())
        {
            error = "vfx_instance_unavailable";
            return false;
        }
        if (!emitter_id.IsEmpty())
        {
            const Ref<const VfxAsset> &asset = found->second._asset_snapshot;
            if (asset == nullptr || std::none_of(asset->GetDescription()._emitters.begin(), asset->GetDescription()._emitters.end(),
                                                [&](const VfxEmitterDesc &emitter) { return emitter._id == emitter_id; }))
            {
                error = "emitter_not_found";
                return false;
            }
        }
        if (!found->second._instance->CopySamples(out_samples, max_samples, emitter_id, world_space))
        {
            error = "sample_failed";
            return false;
        }
        error.clear();
        return true;
    }

    bool VfxSystem::Observe(const Register &registry, Entity entity, Guid emitter_id, VfxParticleObservation &out_observation, String &error,
                            bool world_space) const
    {
        out_observation = {};
        const auto found = _runtime_entries.find(entity);
        if (!registry.IsAlive(entity) || found == _runtime_entries.end() || found->second._instance == nullptr ||
            !found->second._instance->IsValid())
        {
            error = kInstanceUnavailable;
            return false;
        }
        if (!emitter_id.IsEmpty())
        {
            const Ref<const VfxAsset> &asset = found->second._asset_snapshot;
            if (asset == nullptr || std::none_of(asset->GetDescription()._emitters.begin(), asset->GetDescription()._emitters.end(),
                                                [&](const VfxEmitterDesc &emitter) { return emitter._id == emitter_id; }))
            {
                error = "emitter_not_found";
                return false;
            }
        }
        found->second._instance->Observe(out_observation, emitter_id, world_space);
        error.clear();
        return true;
    }

    bool VfxSystem::BindPreview(Register &registry, Entity entity, Ref<const VfxAsset> asset, u64 asset_revision, u64 snapshot_revision,
                                VfxSimulationConfig config, bool has_seed_override, u64 seed, String &error)
    {
        if (asset == nullptr || !registry.IsAlive(entity) || registry.GetComponent<VfxComponent>(entity) == nullptr ||
            !std::isfinite(config._fixed_step) || config._fixed_step <= 0.0f || config._max_steps_per_advance == 0u)
        {
            error = "invalid_preview_binding";
            return false;
        }
        RuntimeEntry &entry = GetOrCreateEntry(entity);
        ReleaseEntry(entry);
        const u32 capacity = DescriptionCapacity(*asset);
        if (capacity > _reserved_particle_budget - std::min(_reserved_particle_budget, _reserved_particle_count))
        {
            error = kBudgetExceeded;
            return false;
        }
        auto description = MakeRef<VfxEffectDesc>(asset->GetDescription());
        if (has_seed_override)
            description->_seed = seed;
        entry._asset_snapshot = std::move(asset);
        entry._asset_guid = registry.GetComponent<VfxComponent>(entity)->_asset_guid;
        entry._asset_revision = asset_revision;
        entry._snapshot_revision = snapshot_revision;
        entry._instance = MakeScope<VfxInstance>(std::static_pointer_cast<const VfxEffectDesc>(description), config);
        if (!entry._instance->IsValid())
        {
            ReleaseEntry(entry);
            error = kInstanceUnavailable;
            return false;
        }
        entry._preview_pinned = true;
        entry._preview_fixed_step = config._fixed_step;
        entry._reserved_capacity = capacity;
        _reserved_particle_count += capacity;
        const TransformComponent *transform = registry.GetComponent<TransformComponent>(entity);
        const bool initialized = transform != nullptr && entry._instance->Play() &&
                                 entry._instance->Advance(0.0f, transform->GetWorldMatrix());
        const bool paused = initialized && (entry._instance->State() == EVfxInstanceState::kFinished || entry._instance->Pause());
        if (!paused)
        {
            ReleaseEntry(entry);
            error = "preview_initialization_failed";
            return false;
        }
        Ref<Render::VfxCpuRenderSnapshot> preview_snapshot =
                Render::BuildVfxRenderSnapshot(*entry._instance, entry._asset_snapshot->GetDescription(), entity);
        if (preview_snapshot != nullptr)
        {
            if (ResourceMgr *resources = ResourceMgr::TryGet())
            {
                ResolveRendererResources(entry, *preview_snapshot, entry._asset_snapshot->GetDescription(), *resources);
            }
        }
        entry._render_snapshot = std::move(preview_snapshot);
        PublishRenderSnapshots();
        error.clear();
        return true;
    }

    bool VfxSystem::RestartPreview(Register &registry, Entity entity, String &error)
    {
        const auto found = _runtime_entries.find(entity);
        if (found == _runtime_entries.end() || !found->second._preview_pinned || found->second._instance == nullptr ||
            !found->second._instance->Restart())
        {
            error = kInstanceUnavailable;
            return false;
        }
        const TransformComponent *transform = registry.GetComponent<TransformComponent>(entity);
        const bool initialized = transform != nullptr && found->second._instance->Advance(0.0f, transform->GetWorldMatrix());
        const bool paused = initialized && (found->second._instance->State() == EVfxInstanceState::kFinished ||
                                             found->second._instance->Pause());
        if (!paused)
        {
            error = "preview_initialization_failed";
            return false;
        }
        Ref<Render::VfxCpuRenderSnapshot> preview_snapshot = Render::BuildVfxRenderSnapshot(
                *found->second._instance, found->second._asset_snapshot->GetDescription(), entity);
        if (preview_snapshot != nullptr)
        {
            if (ResourceMgr *resources = ResourceMgr::TryGet())
            {
                ResolveRendererResources(found->second, *preview_snapshot, found->second._asset_snapshot->GetDescription(), *resources);
            }
        }
        found->second._render_snapshot = std::move(preview_snapshot);
        PublishRenderSnapshots();
        error.clear();
        return true;
    }

    bool VfxSystem::StepPreview(Entity entity, u32 step_count, u32 max_steps, String &error, const Matrix4x4f &emitter_to_world)
    {
        const auto found = _runtime_entries.find(entity);
        if (found == _runtime_entries.end() || !found->second._preview_pinned || found->second._instance == nullptr ||
            step_count > max_steps)
        {
            error = step_count > max_steps ? "preview_step_budget_exceeded" : kInstanceUnavailable;
            return false;
        }
        VfxInstance &instance = *found->second._instance;
        if (instance.State() == EVfxInstanceState::kFinished)
        {
            error.clear();
            return true;
        }
        if (instance.State() == EVfxInstanceState::kStopped)
        {
            if (!instance.Play())
            {
                error = kInvalidTransition;
                return false;
            }
        }
        const bool restore_paused = instance.State() == EVfxInstanceState::kPaused;
        if (restore_paused && !instance.Resume())
        {
            error = kInvalidTransition;
            return false;
        }
        for (u32 index = 0u; index < step_count; ++index)
        {
            if (!instance.Advance(found->second._preview_fixed_step, emitter_to_world))
            {
                error = instance.Diagnostics()._last_error_code;
                return false;
            }
        }
        if (restore_paused)
        {
            instance.Pause();
        }
        error.clear();
        return true;
    }

    bool VfxSystem::SetPreviewRendererFilter(Entity entity, Vector<Guid> emitter_ids, String &error)
    {
        const auto found = _runtime_entries.find(entity);
        if (found == _runtime_entries.end() || !found->second._preview_pinned || found->second._asset_snapshot == nullptr)
        {
            error = kInstanceUnavailable;
            return false;
        }
        for (const Guid &emitter_id: emitter_ids)
        {
            const auto &emitters = found->second._asset_snapshot->GetDescription()._emitters;
            if (emitter_id.IsEmpty() || std::find_if(emitters.begin(), emitters.end(),
                                                     [&emitter_id](const VfxEmitterDesc &emitter) { return emitter._id == emitter_id; }) ==
                                            emitters.end())
            {
                error = "emitter_not_found";
                return false;
            }
        }
        found->second._preview_renderer_filter = std::move(emitter_ids);
        found->second._preview_renderer_filter_enabled = true;
        Ref<Render::VfxCpuRenderSnapshot> snapshot = Render::BuildVfxRenderSnapshot(
                *found->second._instance, found->second._asset_snapshot->GetDescription(), entity);
        if (snapshot != nullptr)
        {
            if (ResourceMgr *resources = ResourceMgr::TryGet())
            {
                ResolveRendererResources(found->second, *snapshot, found->second._asset_snapshot->GetDescription(), *resources);
            }
            if (!found->second._preview_renderer_filter.empty())
            {
                Vector<Render::VfxCpuEmitterPacket> visible_emitters;
                for (Render::VfxCpuEmitterPacket &packet: snapshot->_emitters)
                {
                    if (std::find(found->second._preview_renderer_filter.begin(), found->second._preview_renderer_filter.end(), packet._emitter_id) !=
                        found->second._preview_renderer_filter.end())
                    {
                        visible_emitters.push_back(std::move(packet));
                    }
                }
                snapshot->_emitters = std::move(visible_emitters);
            }
        }
        found->second._render_snapshot = std::move(snapshot);
        PublishRenderSnapshots();
        error.clear();
        return true;
    }
}// namespace Ailu::ECS
