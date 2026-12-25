#include "Vfx/VfxSystem.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxDependencies.h"

#include "Assets/AssetEditor.h"
#include "Assets/AssetDatabase.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Math/TransformMath.h"
#include "Render/Vfx/VfxRenderData.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/VfxComponents.h"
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

        bool IsGpuDescription(const VfxEffectDesc &desc)
        {
            return std::any_of(desc._emitters.begin(), desc._emitters.end(),
                [](const auto &emitter) { return emitter._backend == EVfxBackend::kGpu; });
        }
        constexpr u32 kMaxChildInstances = 64u;
        constexpr u32 kMaxChildDepth = 4u;
        constexpr u32 kMaxEventsPerStep = 256u;
        constexpr u32 kMaxPendingEvents = 512u;

        u64 MixChildSeed(u64 value)
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30u)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27u)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31u);
        }

        void AddDiagnostics(VfxSimulationDiagnostics &sum, const VfxSimulationDiagnostics &value, bool live)
        {
            sum._spawned += value._spawned;
            sum._died += value._died;
            sum._dropped_spawn += value._dropped_spawn;
            sum._invalid_particles += value._invalid_particles;
            sum._dropped_emission_intervals += value._dropped_emission_intervals;
            sum._steps += value._steps;
            sum._budget_dropped_steps += value._budget_dropped_steps;
            sum._dropped_time += value._dropped_time;
            sum._trail_dropped_points += value._trail_dropped_points;
            sum._invalid_inputs += value._invalid_inputs;
            if (!value._last_error_code.empty())
            {
                sum._last_error_code = value._last_error_code;
                sum._last_error_path = value._last_error_path;
            }
            sum._event_requests += value._event_requests;
            sum._events_generated += value._events_generated;
            sum._dropped_events += value._dropped_events;
            if (!value._last_event_error_code.empty())
                sum._last_event_error_code = value._last_event_error_code;
            if (live)
            {
                sum._alive += value._alive;
                sum._allocated_bytes += value._allocated_bytes;
                sum._trail_points += value._trail_points;
                sum._trail_capacity += value._trail_capacity;
                sum._trail_allocated_bytes += value._trail_allocated_bytes;
                sum._particle_stride = std::max(sum._particle_stride, value._particle_stride);
            }
        }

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
        clone->_reserved_trail_point_budget = _reserved_trail_point_budget;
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
        {
            std::lock_guard lock(_gpu_plan_mutex);
            _published_gpu_packets.clear();
        }
        _reserved_particle_count = 0u;
        _reserved_trail_point_count = 0u;
        _runtime_scene = false;
        _auto_destroy_allowed = false;
        auto snapshots = std::make_shared<VfxRenderSnapshotList>();
        std::shared_ptr<const VfxRenderSnapshotList> immutable_snapshots = std::move(snapshots);
        std::atomic_store_explicit(&_published_render_snapshots, std::move(immutable_snapshots), std::memory_order_release);
    }

    void VfxSystem::Update(Register &registry, f32 delta_time)
    {
        AssetSystem *resources = AssetSystem::TryGet();
        if (resources == nullptr)
        {
            for (auto &[entity, entry]: _runtime_entries)
            {
                (void) entity;
                const bool awake_started = entry._awake_started;
                ReleaseEntry(entry);
                entry._awake_started = awake_started;
                entry._error_code = kAssetMissing;
                entry._error_message = "AssetSystem is unavailable in the current runtime phase";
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

    u32 VfxSystem::DescriptionTrailCapacity(const VfxAsset &asset) const
    {
        u64 capacity = 0u;
        for (const auto &emitter: asset.GetDescription()._emitters)
        {
            if (!emitter._enabled)
                continue;
            for (const auto &renderer: emitter._renderers)
            {
                if (renderer._type == EVfxRendererType::kTrail)
                    capacity += renderer._trail._max_points;
            }
        }
        return static_cast<u32>(std::min<u64>(capacity, std::numeric_limits<u32>::max()));
    }

    bool VfxSystem::ResolveAsset(RuntimeEntry &entry, const VfxComponent &component, AssetSystem &resources)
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

        auto asset = resources.Database().Find(asset_guid);
        if (!asset || (asset->_type == VfxAsset::StaticType() && !resources.GetHandle<VfxAsset>(asset_guid).ResolveMutableSnapshot()))
        {
            // Scene metadata can be mounted before its object/snapshot has been loaded.
            // Resolve the URI on the owning Scene thread once before obtaining the typed snapshot handle.
            (void) resources.LoadSnapshot<VfxAsset>(asset_guid);
            asset = resources.Database().Find(asset_guid);
        }
        if (!asset || asset->_type != VfxAsset::StaticType())
        {
            const bool awake_started = entry._awake_started;
            ReleaseEntry(entry);
            entry._awake_started = awake_started;
            entry._error_code = kAssetMissing;
            entry._error_message = "VFX asset GUID is missing or has the wrong type";
            return false;
        }

        const u64 asset_revision = resources.Authoring().EditState(asset->_guid)._revision;
        AssetHandle<VfxAsset> handle = resources.GetHandle<VfxAsset>(asset_guid);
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
            const EVfxInstanceState previous_state = ComposeState(entry);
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
        else if (entry._instance == nullptr && !entry._gpu)
        {
            if (!BuildInstance(entry, component, false, resources)) return false;
        }
        entry._error_code.clear();
        entry._error_message.clear();
        return true;
    }

    bool VfxSystem::BuildInstance(RuntimeEntry &entry, const VfxComponent &component, bool preserve_play_state, AssetSystem &resources)
    {
        EVfxInstanceState previous_state = EVfxInstanceState::kStopped;
        if (entry._instance != nullptr || entry._gpu)
            previous_state = ComposeState(entry);
        const bool manual_play = entry._manual_play;
        const bool awake_started = entry._awake_started;
        const f32 playback_speed = entry._playback_speed;
        const f32 authored_playback_speed = entry._authored_playback_speed;
        const u64 configured_seed_override = entry._configured_seed_override;
        const bool has_configured_seed_override = entry._has_configured_seed_override;
        const bool previous_dispatch = entry._dispatch_enabled;
        const bool previous_composite = entry._composite;
        const auto previous_resume_state = entry._composition_resume_state;
        ResetComposition(entry);
        entry._child_assets.clear();
        entry._asset_residency_pin.Reset();
        if (entry._reserved_capacity > _reserved_particle_count) _reserved_particle_count = 0u;
        else _reserved_particle_count -= entry._reserved_capacity;
        entry._reserved_capacity = 0u;
        _reserved_trail_point_count -= std::min(_reserved_trail_point_count, entry._reserved_trail_capacity);
        entry._reserved_trail_capacity = 0u;
        entry._instance.reset();
        entry._gpu.reset();
        entry._gpu_packets.clear();
        entry._gpu_retired_telemetry.clear();
        entry._render_snapshot.reset();

        if (entry._asset_snapshot == nullptr)
        {
            entry._error_code = kAssetMissing;
            entry._error_message = "VFX asset snapshot is unavailable";
            return false;
        }
        const u32 requested_trail_capacity = DescriptionTrailCapacity(*entry._asset_snapshot);
        if (requested_trail_capacity > _reserved_trail_point_budget - std::min(_reserved_trail_point_budget, _reserved_trail_point_count))
        {
            entry._asset_guid = component._asset_guid;
            entry._manual_play = manual_play;
            entry._awake_started = awake_started;
            entry._error_code = kBudgetExceeded;
            entry._error_message = "Scene VFX reserved-trail-point budget would be exceeded";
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
        entry._composition_config = {};
        entry._effective_seed = description->_seed;
        if (IsGpuDescription(*description))
        {
            VfxCodecResult validation;
            if (!ValidateVfxEffect(*description, &validation))
            {
                entry._error_code = validation._error_code;
                entry._error_message = validation._message;
                return false;
            }
            String graph_error;
            if (!PinChildAssets(entry, resources, graph_error))
            {
                entry._error_code = graph_error;
                entry._error_message = "GPU VFX root asset could not be pinned";
                return false;
            }
            entry._gpu = MakeScope<VfxGpuTimeline>(*description, entry._composition_config);
            if (!entry._gpu->IsValid())
            {
                entry._gpu.reset();
                entry._error_code = "gpu_vfx_invalid_timeline";
                entry._error_message = "GPU VFX emission cycle exceeds step budget";
                return false;
            }
            entry._gpu_epoch = ++_next_gpu_epoch;
            entry._reserved_capacity = requested_capacity;
            _reserved_particle_count += requested_capacity;
            entry._manual_play = manual_play;
            entry._awake_started = awake_started;
            entry._playback_speed = playback_speed;
            entry._authored_playback_speed = authored_playback_speed;
            if (preserve_play_state)
            {
                entry._gpu->Play();
                if (previous_state == EVfxInstanceState::kPaused)
                    entry._gpu->Pause();
                else if (previous_state == EVfxInstanceState::kDraining)
                    entry._gpu->StopEmitting();
            }
            return true;
        }
        entry._instance = MakeScope<VfxInstance>(std::static_pointer_cast<const VfxEffectDesc>(description), entry._composition_config);
        if (!entry._instance->IsValid())
        {
            entry._instance.reset();
            entry._error_code = kInstanceUnavailable;
            entry._error_message = "VFX asset description is not supported by the CPU simulator";
            return false;
        }
        String graph_error;
        if (!PinChildAssets(entry, resources, graph_error))
        {
            entry._instance.reset();
            entry._error_code = graph_error;
            entry._error_message = "VFX child asset closure could not be pinned";
            return false;
        }
        entry._reserved_capacity = requested_capacity;
        _reserved_particle_count += requested_capacity;
        entry._reserved_trail_capacity = requested_trail_capacity;
        _reserved_trail_point_count += requested_trail_capacity;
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
        if (preserve_play_state && previous_composite && previous_state == EVfxInstanceState::kPaused &&
            previous_resume_state == EVfxInstanceState::kDraining)
        {
            entry._instance->StopEmitting();
            entry._composition_resume_state = EVfxInstanceState::kDraining;
        }
        entry._composition_state = entry._instance->State();
        entry._dispatch_enabled = previous_state != EVfxInstanceState::kDraining &&
                                  !(preserve_play_state && previous_composite && previous_state == EVfxInstanceState::kPaused && !previous_dispatch);
        return true;
    }

    void VfxSystem::ReleaseEntry(RuntimeEntry &entry)
    {
        ResetComposition(entry);
        entry._child_assets.clear();
        entry._composite = false;
        if (entry._reserved_capacity > _reserved_particle_count) _reserved_particle_count = 0u;
        else _reserved_particle_count -= entry._reserved_capacity;
        entry._reserved_capacity = 0u;
        _reserved_trail_point_count -= std::min(_reserved_trail_point_count, entry._reserved_trail_capacity);
        entry._reserved_trail_capacity = 0u;
        entry._asset_snapshot.reset();
        entry._instance.reset();
        entry._gpu.reset();
        entry._gpu_packets.clear();
        entry._gpu_retired_telemetry.clear();
        entry._render_snapshot.reset();
        entry._asset_residency_pin.Reset();
        entry._asset_handle = {};
        entry._asset_guid = Guid::EmptyGuid();
        entry._asset_revision = 0u;
        entry._snapshot_revision = 0u;
        entry._preview_pinned = false;
        entry._preview_emitter_to_world = Matrix4x4f::Identity();
        entry._preview_renderer_filter.clear();
        entry._preview_renderer_filter_enabled = false;
        entry._failed_renderer_resource_loads.clear();
    }

    EVfxInstanceState VfxSystem::ComposeState(const RuntimeEntry &entry) const
    {
        if (entry._gpu)
            return entry._gpu->State();
        return entry._composite ? entry._composition_state : entry._instance ? entry._instance->State() : EVfxInstanceState::kStopped;
    }

    EVfxInstanceState VfxSystem::ComposeState(Entity entity) const
    {
        const auto found = _runtime_entries.find(entity);
        return found == _runtime_entries.end() ? EVfxInstanceState::kStopped : ComposeState(found->second);
    }

    bool VfxSystem::CopyPinnedAssets(Entity entity, Vector<VfxPinnedAssetSnapshot> &out_assets, String &error) const
    {
        out_assets.clear();
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = kWrongThread;
            return false;
        }
        const auto found = _runtime_entries.find(entity);
        if (found == _runtime_entries.end() || !found->second._asset_snapshot ||
            (_scene && (!_scene->GetRegister().IsAlive(entity) || _scene->IsEntityPendingDelete(entity))))
        {
            error = kInstanceUnavailable;
            return false;
        }
        const auto &entry = found->second;
        out_assets.reserve(entry._child_assets.size() + 1u);
        out_assets.push_back({entry._asset_guid, entry._snapshot_revision, entry._asset_snapshot});
        for (const auto &asset: entry._child_assets)
            out_assets.push_back({asset._guid, asset._snapshot_revision, asset._snapshot});
        error.clear();
        return true;
    }

    void VfxSystem::DropEvent(RuntimeEntry &entry, const char *reason)
    {
        ++entry._dropped_events;
        entry._last_event_error_code = reason;
    }

    void VfxSystem::ClearChildren(RuntimeEntry &entry)
    {
        for (const auto &child: entry._children)
        {
            _reserved_particle_count -= std::min(_reserved_particle_count, child._reserved_capacity);
            _reserved_trail_point_count -= std::min(_reserved_trail_point_count, child._reserved_trail_capacity);
        }
        entry._children.clear();
        entry._pending_events.clear();
        entry._next_events.clear();
        entry._dispatch_events.clear();
        entry._event_scratch.clear();
    }

    void VfxSystem::ResetComposition(RuntimeEntry &entry)
    {
        ClearChildren(entry);
        entry._composition_state = EVfxInstanceState::kStopped;
        entry._composition_resume_state = EVfxInstanceState::kPlaying;
        entry._composition_time = 0.0;
        entry._composition_accumulator = 0.0;
        entry._composition_dropped_time = 0.0;
        entry._composition_tick = 0u;
        entry._composition_dropped_steps = 0u;
        entry._next_child_serial = 1u;
        entry._children_spawned = 0u;
        entry._children_retired = 0u;
        entry._dropped_events = 0u;
        entry._trigger_serial = 0u;
        entry._step_event_count = 0u;
        entry._composition_peak_alive = 0u;
        entry._gameplay_requests = 0u;
        entry._gameplay_generated = 0u;
        entry._last_event_error_code.clear();
        entry._retired_diagnostics = {};
        entry._composition_initialized = false;
        entry._dispatch_enabled = true;
    }

    bool VfxSystem::PinChildAssets(RuntimeEntry &entry, AssetSystem &resources, String &error)
    {
        // Exact Refs retain versions; only a real consumer pin protects Registry current from automatic/forced trimming.
        auto root_pin = resources.PinAsset(entry._asset_guid, EAssetPinReason::kConsumer);
        if (!root_pin)
        {
            error = "root_asset_pin_unavailable";
            entry._last_event_error_code = error;
            return false;
        }
        Vector<PinnedChildAsset> pinned;
        const auto resolver = [&](const Guid &guid, VfxEffectDesc &description, String &why)
        {
            auto residency_pin = resources.PinAsset(guid, EAssetPinReason::kConsumer);
            if (!residency_pin)
            {
                why = "child_asset_pin_unavailable";
                return false;
            }
            auto snapshot = resources.GetHandle<VfxAsset>(guid).Resolve();
            if (!snapshot)
                snapshot = resources.LoadSnapshot<VfxAsset>(guid);
            if (!snapshot)
            {
                why = "child_asset_unavailable";
                return false;
            }
            description = snapshot->GetDescription();
            pinned.push_back({guid, resources.GetHandle<VfxAsset>(guid).GetRevision(), std::move(snapshot), std::move(residency_pin)});
            return true;
        };
        VfxCodecResult validation;
        if (!ValidateVfxChildGraph(entry._asset_guid, entry._asset_snapshot->GetDescription(), resolver, &validation))
        {
            error = validation._error_code;
            entry._last_event_error_code = error;
            return false;
        }
        // Commit only after the complete graph succeeds. Newly acquired pins keep common identities resident while old pins retire.
        entry._asset_residency_pin = std::move(root_pin);
        entry._child_assets = std::move(pinned);
        entry._composite = !entry._asset_snapshot->GetDescription()._events.empty();
        if (entry._composite)
        {
            entry._children.reserve(kMaxChildInstances);
            entry._pending_events.reserve(kMaxPendingEvents);
            entry._next_events.reserve(kMaxPendingEvents);
            entry._dispatch_events.reserve(kMaxPendingEvents);
            entry._event_scratch.reserve(kMaxEventsPerStep);
        }
        error.clear();
        return true;
    }

    VfxSimulationDiagnostics VfxSystem::CompositionDiagnostics(const RuntimeEntry &entry) const
    {
        if (!entry._composite)
            return entry._instance ? entry._instance->Diagnostics() : VfxSimulationDiagnostics{};
        VfxSimulationDiagnostics result = entry._retired_diagnostics;
        if (entry._instance)
            AddDiagnostics(result, entry._instance->Diagnostics(), true);
        for (const auto &child: entry._children)
            AddDiagnostics(result, child._instance->Diagnostics(), true);
        result._tick = entry._composition_tick;
        result._peak_alive = std::max(entry._composition_peak_alive, result._alive);
        result._dropped_time += entry._composition_dropped_time;
        result._budget_dropped_steps += entry._composition_dropped_steps;
        result._event_requests += entry._gameplay_requests;
        result._events_generated += entry._gameplay_generated;
        result._dropped_events += entry._dropped_events;
        if (!entry._last_event_error_code.empty())
            result._last_event_error_code = entry._last_event_error_code;
        return result;
    }

    void VfxSystem::CollectEvents(RuntimeEntry &entry, VfxInstance &instance, u64 source_serial, u64 due_tick)
    {
        instance.DrainEvents(entry._event_scratch);
        for (const auto &event: entry._event_scratch)
        {
            if (!entry._dispatch_enabled)
                continue;
            if (entry._step_event_count >= kMaxEventsPerStep)
            {
                DropEvent(entry, "event_step_budget_exceeded");
                continue;
            }
            if (entry._next_events.size() + entry._pending_events.size() >= kMaxPendingEvents)
            {
                DropEvent(entry, "event_pending_budget_exceeded");
                continue;
            }
            ++entry._step_event_count;
            entry._next_events.push_back({event, source_serial, due_tick, false});
        }
    }

    bool VfxSystem::SpawnChild(RuntimeEntry &entry, const PendingChildEvent &pending, const Matrix4x4f &root_to_world)
    {
        const VfxAsset *source_asset = entry._asset_snapshot.get();
        u64 source_seed = entry._effective_seed;
        u32 depth = 1u;
        Guid root_source_emitter = Guid::EmptyGuid();
        if (pending._source_serial != 0u)
        {
            const auto source = std::find_if(entry._children.begin(), entry._children.end(),
                    [&](const auto &child) { return child._serial == pending._source_serial; });
            if (source == entry._children.end())
            {
                DropEvent(entry, "event_source_retired");
                return false;
            }
            source_asset = source->_asset_snapshot.get();
            source_seed = source->_seed;
            depth = source->_depth + 1u;
            root_source_emitter = source->_root_source_emitter_id;
        }
        if (pending._event._binding_index >= source_asset->GetDescription()._events.size())
        {
            DropEvent(entry, "event_binding_missing");
            return false;
        }
        const auto &binding = source_asset->GetDescription()._events[pending._event._binding_index];
        if (depth > kMaxChildDepth || entry._children.size() >= kMaxChildInstances)
        {
            DropEvent(entry, depth > kMaxChildDepth ? "child_depth_budget_exceeded" : "child_instance_budget_exceeded");
            return false;
        }
        // Check pinned ancestry again at the dispatch boundary; no new Registry revision may enter this playback.
        u64 ancestor_serial = pending._source_serial;
        if (binding._child_asset_guid == entry._asset_guid)
        {
            DropEvent(entry, "child_cycle_detected");
            return false;
        }
        while (ancestor_serial != 0u)
        {
            const auto ancestor = std::find_if(entry._children.begin(), entry._children.end(),
                    [&](const auto &child) { return child._serial == ancestor_serial; });
            if (ancestor == entry._children.end())
                break;
            if (ancestor->_asset_guid == binding._child_asset_guid)
            {
                DropEvent(entry, "child_cycle_detected");
                return false;
            }
            ancestor_serial = ancestor->_parent_serial;
        }
        const auto pinned = std::find_if(entry._child_assets.begin(), entry._child_assets.end(),
                [&](const auto &asset) { return asset._guid == binding._child_asset_guid; });
        if (pinned == entry._child_assets.end())
        {
            DropEvent(entry, "child_asset_not_pinned");
            return false;
        }
        const u32 capacity = DescriptionCapacity(*pinned->_snapshot);
        const u32 trail_capacity = DescriptionTrailCapacity(*pinned->_snapshot);
        if (capacity > _reserved_particle_budget - std::min(_reserved_particle_budget, _reserved_particle_count) ||
            trail_capacity > _reserved_trail_point_budget - std::min(_reserved_trail_point_budget, _reserved_trail_point_count))
        {
            DropEvent(entry, "child_reserve_budget_exceeded");
            return false;
        }
        auto description = MakeRef<VfxEffectDesc>(pinned->_snapshot->GetDescription());
        u64 binding_hash = 1469598103934665603ull;
        for (const char byte: binding._id.ToString())
            binding_hash = (binding_hash ^ static_cast<u8>(byte)) * 1099511628211ull;
        const u64 seed = MixChildSeed(source_seed ^ MixChildSeed(description->_seed) ^ MixChildSeed(binding_hash) ^
                                     MixChildSeed(pending._event._serial) ^ MixChildSeed(pending._event._particle_serial));
        description->_seed = seed;
        auto instance = MakeScope<VfxInstance>(std::static_pointer_cast<const VfxEffectDesc>(description), entry._composition_config);
        Matrix4x4f matrix = Matrix4x4f::Identity();
        const Vector3f position = pending._sample_root_origin ? Vector3f(root_to_world[3][0], root_to_world[3][1], root_to_world[3][2]) :
                                                               pending._event._position;
        matrix[3][0] = position.x;
        matrix[3][1] = position.y;
        matrix[3][2] = position.z;
        if (!instance->IsValid() || !instance->Play() || !instance->Advance(0.0f, matrix))
        {
            DropEvent(entry, "child_initialization_failed");
            return false;
        }
        ChildInstance child;
        child._asset_snapshot = pinned->_snapshot;
        child._instance = std::move(instance);
        child._emitter_to_world = matrix;
        child._asset_guid = binding._child_asset_guid;
        child._source_event_id = binding._id;
        child._source_emitter_id = binding._source_emitter_id;
        child._root_source_emitter_id = pending._source_serial == 0u ? binding._source_emitter_id : root_source_emitter;
        child._serial = entry._next_child_serial++;
        child._parent_serial = pending._source_serial;
        child._seed = seed;
        child._depth = depth;
        child._reserved_capacity = capacity;
        child._reserved_trail_capacity = trail_capacity;
        _reserved_particle_count += capacity;
        _reserved_trail_point_count += trail_capacity;
        entry._children.push_back(std::move(child));
        ++entry._children_spawned;
        CollectEvents(entry, *entry._children.back()._instance, entry._children.back()._serial, entry._composition_tick + 2u);
        return true;
    }

    void VfxSystem::RetireChildren(RuntimeEntry &entry)
    {
        bool retired = true;
        while (retired)
        {
            retired = false;
            for (auto child = entry._children.begin(); child != entry._children.end();)
            {
                const u64 serial = child->_serial;
                const bool has_descendant = std::any_of(entry._children.begin(), entry._children.end(),
                        [&](const auto &other) { return other._parent_serial == serial; });
                const auto sourced = [&](const auto &event) { return event._source_serial == serial; };
                const bool pending = std::any_of(entry._pending_events.begin(), entry._pending_events.end(), sourced) ||
                                     std::any_of(entry._next_events.begin(), entry._next_events.end(), sourced);
                if (child->_instance->State() != EVfxInstanceState::kFinished || has_descendant || pending)
                {
                    ++child;
                    continue;
                }
                AddDiagnostics(entry._retired_diagnostics, child->_instance->Diagnostics(), false);
                _reserved_particle_count -= std::min(_reserved_particle_count, child->_reserved_capacity);
                _reserved_trail_point_count -= std::min(_reserved_trail_point_count, child->_reserved_trail_capacity);
                child = entry._children.erase(child);
                ++entry._children_retired;
                retired = true;
            }
        }
    }

    void VfxSystem::RefreshCompositionState(RuntimeEntry &entry)
    {
        if (!entry._composite || entry._composition_state == EVfxInstanceState::kPaused ||
            entry._composition_state == EVfxInstanceState::kStopped || (!entry._composition_initialized && entry._dispatch_enabled))
            return;
        const auto root_state = entry._instance->State();
        if (root_state == EVfxInstanceState::kFinished && entry._children.empty() && entry._pending_events.empty() && entry._next_events.empty())
            entry._composition_state = EVfxInstanceState::kFinished;
        else
            entry._composition_state = root_state == EVfxInstanceState::kPlaying ? EVfxInstanceState::kPlaying : EVfxInstanceState::kDraining;
        entry._composition_peak_alive = std::max(entry._composition_peak_alive, CompositionDiagnostics(entry)._alive);
    }

    bool VfxSystem::AdvanceEntryFixedStep(RuntimeEntry &entry, const Matrix4x4f &emitter_to_world)
    {
        entry._step_event_count = 0u;
        const u64 tick = entry._composition_tick + 1u;
        // Move due requests out before initializing children. New zero-time events go only into the NEXT queue.
        std::sort(entry._pending_events.begin(), entry._pending_events.end(), [](const auto &left, const auto &right)
        {
            if (left._due_tick != right._due_tick)
                return left._due_tick < right._due_tick;
            if (left._source_serial != right._source_serial)
                return left._source_serial < right._source_serial;
            if (left._event._time != right._event._time)
                return left._event._time < right._event._time;
            if (left._event._emitter_index != right._event._emitter_index)
                return left._event._emitter_index < right._event._emitter_index;
            if (left._event._particle_serial != right._event._particle_serial)
                return left._event._particle_serial < right._event._particle_serial;
            if (left._event._trigger != right._event._trigger)
                return left._event._trigger < right._event._trigger;
            if (left._event._binding_index != right._event._binding_index)
                return left._event._binding_index < right._event._binding_index;
            return left._event._serial < right._event._serial;
        });
        entry._dispatch_events.clear();
        entry._dispatch_events.swap(entry._pending_events);
        u32 dispatched = 0u;
        for (const auto &event: entry._dispatch_events)
        {
            if (event._due_tick <= tick)
            {
                if (entry._dispatch_enabled)
                {
                    if (dispatched++ >= kMaxEventsPerStep)
                        DropEvent(entry, "event_step_budget_exceeded");
                    else
                        SpawnChild(entry, event, emitter_to_world);
                }
            }
            else
                entry._pending_events.push_back(event);
        }
        if (!entry._instance->Advance(entry._composition_config._fixed_step, emitter_to_world))
            return false;
        CollectEvents(entry, *entry._instance, 0u, tick + 1u);
        for (auto &child: entry._children)
        {
            child._instance->SetWindSnapshot(_scene ? _scene->GetWindFieldSnapshot() : WindFieldSnapshot{});
            if (!child._instance->Advance(entry._composition_config._fixed_step, child._emitter_to_world))
                return false;
            CollectEvents(entry, *child._instance, child._serial, tick + 1u);
        }
        entry._composition_tick = tick;
        entry._composition_time = static_cast<f64>(tick) * entry._composition_config._fixed_step;
        std::sort(entry._next_events.begin(), entry._next_events.end(), [](const auto &left, const auto &right)
        {
            if (left._source_serial != right._source_serial)
                return left._source_serial < right._source_serial;
            if (left._event._time != right._event._time)
                return left._event._time < right._event._time;
            if (left._event._emitter_index != right._event._emitter_index)
                return left._event._emitter_index < right._event._emitter_index;
            if (left._event._particle_serial != right._event._particle_serial)
                return left._event._particle_serial < right._event._particle_serial;
            if (left._event._trigger != right._event._trigger)
                return left._event._trigger < right._event._trigger;
            if (left._event._binding_index != right._event._binding_index)
                return left._event._binding_index < right._event._binding_index;
            return left._event._serial < right._event._serial;
        });
        entry._pending_events.insert(entry._pending_events.end(), entry._next_events.begin(), entry._next_events.end());
        entry._next_events.clear();
        entry._dispatch_events.clear();
        RetireChildren(entry);
        RefreshCompositionState(entry);
        return true;
    }

    bool VfxSystem::AdvanceEntry(RuntimeEntry &entry, f32 delta_time, const Matrix4x4f &emitter_to_world)
    {
        const WindFieldSnapshot wind = _scene ? _scene->GetWindFieldSnapshot() : WindFieldSnapshot{};
        if (entry._gpu)
            return entry._gpu->Advance(delta_time, emitter_to_world, wind);
        if (entry._instance)
            entry._instance->SetWindSnapshot(wind);
        if (!entry._composite)
            return entry._instance->Advance(delta_time, emitter_to_world);
        // Active boundaries share the simulator input validation; pre-initial Pause performs no simulator work.
        if (!std::isfinite(delta_time) || delta_time < 0.0f)
            return entry._instance->Advance(delta_time, emitter_to_world);
        // An empty root's core state is Finished before its initial boundary. Whole-owner Pause must defer that boundary too.
        if (!entry._composition_initialized && entry._composition_state == EVfxInstanceState::kPaused)
            return true;
        if (!entry._instance->Advance(0.0f, emitter_to_world))
            return false;
        if (!entry._composition_initialized && entry._composition_state == EVfxInstanceState::kPlaying)
        {
            entry._composition_initialized = true;
            entry._step_event_count = 0u;
            CollectEvents(entry, *entry._instance, 0u, entry._composition_tick + 1u);
            entry._pending_events.insert(entry._pending_events.end(), entry._next_events.begin(), entry._next_events.end());
            entry._next_events.clear();
        }
        RefreshCompositionState(entry);
        if (!IsActiveState(entry._composition_state) || entry._composition_state == EVfxInstanceState::kPaused || delta_time == 0.0f)
            return true;
        const auto &config = entry._composition_config;
        const f64 accepted = std::min<f64>(delta_time, config._max_frame_delta);
        entry._composition_dropped_time += delta_time - accepted;
        entry._composition_accumulator += accepted;
        u32 steps = 0u;
        while (entry._composition_accumulator + 1e-12 >= config._fixed_step && steps < config._max_steps_per_advance)
        {
            if (!AdvanceEntryFixedStep(entry, emitter_to_world))
                return false;
            entry._composition_accumulator -= config._fixed_step;
            ++steps;
            if (entry._composition_state == EVfxInstanceState::kFinished)
                break;
        }
        if (entry._composition_accumulator >= config._fixed_step)
        {
            const u64 dropped_steps = static_cast<u64>(entry._composition_accumulator / config._fixed_step);
            const f64 dropped = dropped_steps * static_cast<f64>(config._fixed_step);
            entry._composition_accumulator -= dropped;
            entry._composition_dropped_steps += dropped_steps;
            entry._composition_dropped_time += dropped;
        }
        RefreshCompositionState(entry);
        return true;
    }

    bool VfxSystem::ControlComposition(RuntimeEntry &entry, EVfxPlaybackAction action, AssetSystem *resources, String &error)
    {
        const auto state = entry._composition_state;
        if (action == EVfxPlaybackAction::kPlay)
        {
            if (state == EVfxInstanceState::kPaused)
                action = EVfxPlaybackAction::kResume;
            else if (state == EVfxInstanceState::kPlaying || state == EVfxInstanceState::kDraining)
            {
                error.clear();
                return true;
            }
        }
        if (action == EVfxPlaybackAction::kPlay || action == EVfxPlaybackAction::kRestart)
        {
            const bool restart = action == EVfxPlaybackAction::kRestart || state == EVfxInstanceState::kFinished;
            if (!entry._preview_pinned && (restart || state == EVfxInstanceState::kStopped) &&
                (!resources || !PinChildAssets(entry, *resources, error)))
                return false;
            if (restart || state == EVfxInstanceState::kStopped)
                ResetComposition(entry);
            if (!(restart ? entry._instance->Restart() : entry._instance->Play()))
            {
                error = kInvalidTransition;
                return false;
            }
            for (auto &child: entry._children)
                if (child._instance->State() == EVfxInstanceState::kPaused)
                    child._instance->Resume();
            entry._composition_state = EVfxInstanceState::kPlaying;
            entry._manual_play = true;
            entry._awake_started = true;
            entry._auto_destroy_queued = false;
            error.clear();
            return true;
        }
        if (action == EVfxPlaybackAction::kStopAndClear)
        {
            entry._instance->StopAndClear();
            ResetComposition(entry);
            entry._render_snapshot.reset();
            entry._dispatch_enabled = false;
            entry._manual_play = false;
            error.clear();
            return true;
        }
        if (!IsActiveState(state))
        {
            error = kInvalidTransition;
            return false;
        }
        if (action == EVfxPlaybackAction::kPause)
        {
            if (state == EVfxInstanceState::kPaused)
            {
                error = kInvalidTransition;
                return false;
            }
            entry._composition_resume_state = state;
            if (IsActiveState(entry._instance->State()))
                entry._instance->Pause();
            for (auto &child: entry._children)
                if (IsActiveState(child._instance->State()))
                    child._instance->Pause();
            entry._composition_state = EVfxInstanceState::kPaused;
        }
        else if (action == EVfxPlaybackAction::kResume)
        {
            if (state != EVfxInstanceState::kPaused)
            {
                error = kInvalidTransition;
                return false;
            }
            if (entry._instance->State() == EVfxInstanceState::kPaused)
                entry._instance->Resume();
            for (auto &child: entry._children)
                if (child._instance->State() == EVfxInstanceState::kPaused)
                    child._instance->Resume();
            entry._composition_state = entry._composition_resume_state;
            RefreshCompositionState(entry);
        }
        else if (action == EVfxPlaybackAction::kStopEmitting)
        {
            entry._dispatch_enabled = false;
            entry._pending_events.clear();
            entry._next_events.clear();
            entry._instance->StopEmitting();
            for (auto &child: entry._children)
                child._instance->StopEmitting();
            entry._manual_play = false;
            entry._composition_resume_state = EVfxInstanceState::kDraining;
            if (state != EVfxInstanceState::kPaused)
                entry._composition_state = EVfxInstanceState::kDraining;
            RetireChildren(entry);
            RefreshCompositionState(entry);
        }
        else
        {
            error = kInvalidTransition;
            return false;
        }
        error.clear();
        return true;
    }

    void VfxSystem::BuildEntryRenderSnapshots(RuntimeEntry &entry, Entity entity, bool visible, AssetSystem &resources)
    {
        if (entry._gpu)
        {
            BuildGpuPackets(entry, entity, visible, resources);
            return;
        }
        const auto build = [&](VfxInstance &instance, const VfxAsset &asset, u64 serial,
                               const Guid &root_source) -> Ref<const Render::VfxCpuRenderSnapshot>
        {
            if (!visible || (instance.Diagnostics()._alive == 0u && instance.Diagnostics()._trail_points == 0u))
                return {};
            if (serial != 0u && !root_source.IsEmpty() && entry._preview_renderer_filter_enabled && !entry._preview_renderer_filter.empty() &&
                std::find(entry._preview_renderer_filter.begin(), entry._preview_renderer_filter.end(), root_source) == entry._preview_renderer_filter.end())
                return {};
            auto snapshot = Render::BuildVfxRenderSnapshot(instance, asset.GetDescription(), entity);
            if (!snapshot)
                return {};
            snapshot->_instance_serial = serial;
            if (entry._composite)
                for (auto &packet: snapshot->_emitters)
                    packet._tick = entry._composition_tick;
            ResolveRendererResources(entry, *snapshot, asset.GetDescription(), resources);
            if (entry._preview_renderer_filter_enabled && !entry._preview_renderer_filter.empty() && serial == 0u)
            {
                std::erase_if(snapshot->_emitters, [&](const auto &packet)
                {
                    return std::find(entry._preview_renderer_filter.begin(), entry._preview_renderer_filter.end(), packet._emitter_id) ==
                           entry._preview_renderer_filter.end();
                });
            }
            return snapshot;
        };
        entry._render_snapshot = build(*entry._instance, *entry._asset_snapshot, 0u, Guid::EmptyGuid());
        for (auto &child: entry._children)
            child._render_snapshot = build(*child._instance, *child._asset_snapshot, child._serial, child._root_source_emitter_id);
    }

    void VfxSystem::Reconcile(Register &registry, AssetSystem &resources, f32 delta_time)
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
            if (_scene && _scene->IsEntityPendingDelete(entity))
            {
                if (existing)
                {
                    ReleaseEntry(*existing);
                    existing->_manual_play = false;
                    existing->_error_code = kStaleEntity;
                    existing->_error_message = "VFX owner is pending Scene destruction";
                }
                continue;
            }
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
                for (auto &packet: entry._gpu_packets)
                    packet._plan._visible = false;
                for (auto &child: entry._children)
                    child._render_snapshot.reset();
                continue;
            }
            if (!entry._preview_pinned && !ResolveAsset(entry, component, resources)) continue;
            if (entry._gpu)
            {
                if (start_on_awake && entry._gpu->Play())
                {
                    entry._awake_started = true;
                    entry._manual_play = false;
                }
                const auto &matrix = entry._preview_pinned ? entry._preview_emitter_to_world :
                    registry.GetComponent<TransformComponent>(entity)->GetWorldMatrix();
                RefreshGpuLifecycle(entry);
                if (delta_time > 0.0f && !CanScheduleGpuTicks(entry, entity, 9u))
                {
                    entry._error_code = "gpu_vfx_tick_backpressure";
                    entry._error_message = "GPU VFX pending queue reached its bounded capacity; retained existing ticks";
                    continue;
                }
                if (!entry._gpu->Advance(delta_time * entry._playback_speed, matrix, _scene ? _scene->GetWindFieldSnapshot() : WindFieldSnapshot{}))
                {
                    entry._error_code = "invalid_gpu_vfx_input";
                    entry._error_message = "GPU VFX timeline rejected delta or transform";
                    continue;
                }
                entry._gpu_transform = matrix;
                BuildGpuPackets(entry, entity, component._visible, resources);
                if (ComposeState(entry) == EVfxInstanceState::kFinished)
                    QueueAutoDestroy(entity, entry, component._auto_destroy);
                continue;
            }
            if (start_on_awake)
            {
                String start_error;
                const bool started = entry._instance && (entry._composite ?
                        ControlComposition(entry, EVfxPlaybackAction::kPlay, &resources, start_error) : entry._instance->Play());
                if (started)
                {
                    entry._awake_started = true;
                    entry._manual_play = false;
                }
                else
                {
                    entry._error_code = kInstanceUnavailable;
                    entry._error_message = "Play on Awake could not start the VFX instance";
                }
            }
            if (entry._instance == nullptr) continue;
            if (entry._composite && !entry._composition_initialized && ComposeState(entry) == EVfxInstanceState::kPlaying)
            {
                const auto &initial_matrix = entry._preview_pinned ? entry._preview_emitter_to_world :
                                             registry.GetComponent<TransformComponent>(entity)->GetWorldMatrix();
                if (!AdvanceEntry(entry, 0.0f, initial_matrix))
                {
                    entry._error_code = entry._instance->Diagnostics()._last_error_code;
                    entry._error_message = "VFX composition initial boundary failed";
                    continue;
                }
            }
            if (ComposeState(entry) == EVfxInstanceState::kStopped)
            {
                entry._render_snapshot.reset();
                continue;
            }
            if (ComposeState(entry) == EVfxInstanceState::kFinished)
            {
                entry._render_snapshot.reset();
                QueueAutoDestroy(entity, entry, component._auto_destroy);
                continue;
            }
            if (!IsActiveState(ComposeState(entry)))
                continue;

            const TransformComponent *transform = registry.GetComponent<TransformComponent>(entity);
            // PrepareForRender's zero-delta Scene pass must preserve the latest preview motion transform for local-space outputs.
            const auto &emitter_to_world = entry._preview_pinned ? entry._preview_emitter_to_world : transform->GetWorldMatrix();
            if (!AdvanceEntry(entry, delta_time * entry._playback_speed, emitter_to_world))
            {
                entry._error_code = entry._instance->Diagnostics()._last_error_code;
                entry._error_message = "VFX simulation rejected scene delta or transform";
            }
            BuildEntryRenderSnapshots(entry, entity, component._visible, resources);
            if (ComposeState(entry) == EVfxInstanceState::kFinished)
                QueueAutoDestroy(entity, entry, component._auto_destroy);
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
                                                  const VfxEffectDesc &description, AssetSystem &resources) const
    {
        if (resources.IsCpuOnly()) return;
        for (auto &packet: snapshot._emitters)
        {
            const auto emitter = std::find_if(description._emitters.begin(), description._emitters.end(),
                                              [&packet](const VfxEmitterDesc &value) { return value._id == packet._emitter_id; });
            if (emitter == description._emitters.end())
                continue;
            const bool has_trail = std::any_of(packet._trail_points.begin(), packet._trail_points.end(), [](const auto &points) { return !points.empty(); });
            if (packet._particles.empty() && !has_trail)
                continue;
            packet._material_snapshots.resize(packet._renderers.size());
            packet._texture_snapshots.resize(packet._renderers.size());
            packet._mesh_snapshots.resize(packet._renderers.size());
            for (size_t renderer_index = 0u; renderer_index < packet._renderers.size() && renderer_index < emitter->_renderers.size(); ++renderer_index)
            {
                const VfxRendererDesc &renderer = emitter->_renderers[renderer_index];
                if (renderer._type == EVfxRendererType::kMesh && !renderer._mesh_guid.IsEmpty())
                {
                    auto asset = resources.Database().Find(renderer._mesh_guid);
                    if (!asset && !entry._failed_renderer_resource_loads.contains(renderer._mesh_guid))
                        (void) resources.LoadSnapshot<Render::Mesh>(renderer._mesh_guid);
                    asset = resources.Database().Find(renderer._mesh_guid);
                    if (asset && asset->_type == Render::Mesh::StaticType())
                    {
                        const auto handle = resources.GetHandle<Render::Mesh>(renderer._mesh_guid);
                        auto mesh = handle.Resolve();
                        if (mesh == nullptr)
                            mesh = resources.LoadSnapshot<Render::Mesh>(renderer._mesh_guid);
                        if (mesh == nullptr)
                            entry._failed_renderer_resource_loads.insert(renderer._mesh_guid);
                        else
                            entry._failed_renderer_resource_loads.erase(renderer._mesh_guid);
                        packet._mesh_snapshots[renderer_index] = std::move(mesh);
                    }
                    else if (!asset)
                        entry._failed_renderer_resource_loads.insert(renderer._mesh_guid);
                }
                if (!renderer._material_guid.IsEmpty())
                {
                    auto asset = resources.Database().Find(renderer._material_guid);
                    if (!asset && !entry._failed_renderer_resource_loads.contains(renderer._material_guid)) (void) resources.LoadSnapshot<Render::Material>(renderer._material_guid);
                    asset = resources.Database().Find(renderer._material_guid);
                    if (asset.has_value() && asset->_type == Render::Material::StaticType())
                    {
                        const auto handle = resources.GetHandle<Render::Material>(renderer._material_guid);
                        Ref<const Render::Material> material = handle.Resolve();
                        if (material == nullptr) material = resources.LoadSnapshot<Render::Material>(renderer._material_guid);
                        if (material == nullptr)
                            entry._failed_renderer_resource_loads.insert(renderer._material_guid);
                        else
                        {
                            entry._failed_renderer_resource_loads.erase(renderer._material_guid);
                            for (const auto &[texture_name, texture_guid]: material->TextureGuids())
                            {
                                (void) texture_name;
                                if (texture_guid.IsEmpty()) continue;
                                auto texture_asset = resources.Database().Find(texture_guid);
                                if (!texture_asset && entry._failed_renderer_resource_loads.contains(texture_guid)) continue;
                                if (!texture_asset) (void) resources.LoadSnapshot<Render::Texture2D>(texture_guid);
                                texture_asset = resources.Database().Find(texture_guid);
                                if (!texture_asset || texture_asset->_type != Render::Texture2D::StaticType())
                                {
                                    entry._failed_renderer_resource_loads.insert(texture_guid);
                                    continue;
                                }
                                const auto texture_handle = resources.GetHandle<Render::Texture2D>(texture_guid);
                                Ref<const Render::Texture2D> texture = texture_handle.Resolve();
                                if (texture == nullptr) texture = resources.LoadSnapshot<Render::Texture2D>(texture_guid);
                                if (texture == nullptr) entry._failed_renderer_resource_loads.insert(texture_guid);
                                else entry._failed_renderer_resource_loads.erase(texture_guid);
                            }
                        }
                        packet._material_snapshots[renderer_index] = std::move(material);
                    }
                    else if (!asset) entry._failed_renderer_resource_loads.insert(renderer._material_guid);
                }
                if (!renderer._texture_guid.IsEmpty())
                {
                    auto asset = resources.Database().Find(renderer._texture_guid);
                    if (!asset && entry._failed_renderer_resource_loads.contains(renderer._texture_guid)) continue;
                    if (!asset) (void) resources.LoadSnapshot<Render::Texture2D>(renderer._texture_guid);
                    asset = resources.Database().Find(renderer._texture_guid);
                    if (asset.has_value() && asset->_type == Render::Texture2D::StaticType())
                    {
                        const auto handle = resources.GetHandle<Render::Texture2D>(renderer._texture_guid);
                        Ref<const Render::Texture2D> texture = handle.Resolve();
                        if (texture == nullptr) texture = resources.LoadSnapshot<Render::Texture2D>(renderer._texture_guid);
                        if (texture == nullptr) entry._failed_renderer_resource_loads.insert(renderer._texture_guid);
                        else entry._failed_renderer_resource_loads.erase(renderer._texture_guid);
                        packet._texture_snapshots[renderer_index] = std::move(texture);
                    }
                    else if (!asset) entry._failed_renderer_resource_loads.insert(renderer._texture_guid);
                }
            }
        }
    }

    bool VfxSystem::CanScheduleGpuTicks(const RuntimeEntry &entry, Entity entity, size_t additional) const
    {
        size_t maximum = 0;
        std::lock_guard lock(_gpu_plan_mutex);
        for (const auto &packet: _published_gpu_packets)
            if (packet._plan._entity_identity == entity && packet._plan._epoch == entry._gpu_epoch)
                maximum = std::max(maximum, packet._plan._ticks.size());
        size_t local = 0;
        for (const auto &packet: entry._gpu_packets)
            local = std::max(local, packet._plan._ticks.size());
        return maximum + local + entry._gpu->PendingTickCount() + additional <= VfxGpuTimeline::kMaxPendingTicks;
    }

    void VfxSystem::RefreshGpuLifecycle(RuntimeEntry &entry)
    {
        if (!entry._gpu || !IsActiveState(entry._gpu->State()))
            return;
        bool complete = !entry._gpu_packets.empty();
        bool restart = false;
        Vector<VfxGpuTelemetry> telemetry;
        for (const auto &packet: entry._gpu_packets)
        {
            if (!packet._telemetry)
            {
                complete = false;
                continue;
            }
            auto value = packet._telemetry->Read();
            restart |= value._epoch == entry._gpu_epoch && value._restart_required;
            complete &= value._epoch == entry._gpu_epoch && value._completed_valid && value._actual_counts_available &&
                        value._completed_tick >= entry._gpu->DrainTick() && value._alive == 0;
            telemetry.push_back(std::move(value));
        }
        if (restart)
        {
            // Device recovery starts a new epoch from seed, not a false replay of missing GPU history.
            const auto old_state = entry._gpu->State();
            const bool draining = entry._gpu->IsDraining();
            entry._gpu->Clear();
            entry._gpu_epoch = ++_next_gpu_epoch;
            entry._gpu_packets.clear();
            entry._gpu_retired_telemetry.clear();
            entry._gpu->Play();
            if (draining)
                entry._gpu->StopEmitting();
            if (old_state == EVfxInstanceState::kPaused)
                entry._gpu->Pause();
            entry._error_code = "gpu_vfx_device_invalidated";
            entry._error_message = "GPU particle history was lost; restarting from seed";
            return;
        }
        if (complete && entry._gpu->State() == EVfxInstanceState::kDraining)
        {
            entry._gpu->ConfirmDrained();
            entry._gpu_retired_telemetry = std::move(telemetry);
            entry._gpu_packets.clear();
        }
    }

    void VfxSystem::BuildGpuPackets(RuntimeEntry &entry, Entity entity, bool visible, AssetSystem &resources)
    {
        auto previous = std::move(entry._gpu_packets);
        entry._gpu_packets.clear();
        if (!entry._gpu || !IsActiveState(entry._gpu->State()))
            return;
        const auto &desc = entry._gpu->Description();
        for (size_t i = 0; i < desc._emitters.size(); ++i)
        {
            const auto &emitter = desc._emitters[i];
            if (!emitter._enabled)
                continue;
            Render::VfxGpuEmitterPacket packet;
            auto &plan = packet._plan;
            plan._entity_identity = entity;
            plan._epoch = entry._gpu_epoch;
            plan._seed = desc._seed;
            plan._description = emitter;
            plan._visible = visible && (!entry._preview_renderer_filter_enabled || entry._preview_renderer_filter.empty() ||
                std::find(entry._preview_renderer_filter.begin(), entry._preview_renderer_filter.end(), emitter._id) != entry._preview_renderer_filter.end());
            plan._emitter_to_world = entry._gpu_transform;
            plan._lossy_scale = entry._gpu_transform.LossyScale();
            plan._parameters = entry._gpu->Parameters(i);
            plan._has_parameters = !desc._parameters.empty();
            plan._draining = entry._gpu->IsDraining();
            plan._scheduled_tick = entry._gpu->Tick();
            plan._asset_revision = entry._asset_revision;
            plan._snapshot_revision = entry._snapshot_revision;
            plan._ticks = entry._gpu->Consume(i);
            for (auto &old: previous)
                if (old._plan._description._id == emitter._id && old._plan._epoch == plan._epoch)
                {
                    plan._ticks.insert(plan._ticks.begin(), old._plan._ticks.begin(), old._plan._ticks.end());
                    packet._telemetry = old._telemetry;
                    break;
                }
            if (!packet._telemetry)
                packet._telemetry = MakeRef<VfxGpuTelemetryMailbox>();
            packet._telemetry->Update([&](VfxGpuTelemetry &value)
            {
                value._scene_id = _scene ? _scene->ID() : 0u;
                value._entity_identity = entity;
                value._emitter_id = emitter._id;
                value._epoch = plan._epoch;
                value._capacity = emitter._capacity;
                value._asset_revision = plan._asset_revision;
                value._snapshot_revision = plan._snapshot_revision;
                value._scheduled_tick = value._requested_tick = plan._scheduled_tick;
                value._scheduled_valid = value._requested_valid = true;
                if (resources.IsCpuOnly())
                    value._fallback_reason = "gpu_vfx_cpu_only";
            });
            for (const auto &renderer: emitter._renderers)
            {
                Ref<const Render::Material> material;
                Ref<const Render::Texture2D> texture;
                if (!resources.IsCpuOnly() && !renderer._material_guid.IsEmpty())
                {
                    material = resources.GetHandle<Render::Material>(renderer._material_guid).Resolve();
                    if (!material && !entry._failed_renderer_resource_loads.contains(renderer._material_guid))
                        material = resources.LoadSnapshot<Render::Material>(renderer._material_guid);
                    if (!material)
                        entry._failed_renderer_resource_loads.insert(renderer._material_guid);
                }
                if (!resources.IsCpuOnly() && !renderer._texture_guid.IsEmpty())
                {
                    texture = resources.GetHandle<Render::Texture2D>(renderer._texture_guid).Resolve();
                    if (!texture && !entry._failed_renderer_resource_loads.contains(renderer._texture_guid))
                        texture = resources.LoadSnapshot<Render::Texture2D>(renderer._texture_guid);
                    if (!texture)
                        entry._failed_renderer_resource_loads.insert(renderer._texture_guid);
                }
                Ref<const Render::Mesh> mesh;
                if (!resources.IsCpuOnly() && !renderer._mesh_guid.IsEmpty())
                {
                    mesh = resources.GetHandle<Render::Mesh>(renderer._mesh_guid).Resolve();
                    if (!mesh && !entry._failed_renderer_resource_loads.contains(renderer._mesh_guid))
                        mesh = resources.LoadSnapshot<Render::Mesh>(renderer._mesh_guid);
                    if (!mesh)
                        entry._failed_renderer_resource_loads.insert(renderer._mesh_guid);
                }
                packet._material_snapshots.push_back(std::move(material));
                packet._texture_snapshots.push_back(std::move(texture));
                packet._mesh_snapshots.push_back(std::move(mesh));
            }
            entry._gpu_packets.push_back(std::move(packet));
        }
    }

    Vector<Render::VfxGpuEmitterPacket> VfxSystem::ConsumeGpuRenderPackets() const
    {
        std::lock_guard lock(_gpu_plan_mutex);
        auto result = _published_gpu_packets;
        for (auto &packet: _published_gpu_packets)
            packet._plan._ticks.clear();
        return result;
    }

    Vector<VfxGpuEmitterPlan> VfxSystem::ConsumeGpuPlans() const
    {
        Vector<VfxGpuEmitterPlan> result;
        for (auto &packet: ConsumeGpuRenderPackets())
            result.push_back(std::move(packet._plan));
        return result;
    }

    bool VfxSystem::ControlGpu(RuntimeEntry &entry, EVfxPlaybackAction action)
    {
        auto &gpu = *entry._gpu;
        const auto state = gpu.State();
        switch (action)
        {
            case EVfxPlaybackAction::kPlay:
                if (state == EVfxInstanceState::kStopped || state == EVfxInstanceState::kFinished)
                {
                    gpu.Clear();
                    entry._gpu_epoch = ++_next_gpu_epoch;
                    entry._gpu_packets.clear();
                    entry._gpu_retired_telemetry.clear();
                }
                return gpu.Play();
            case EVfxPlaybackAction::kRestart:
                gpu.Clear();
                entry._gpu_epoch = ++_next_gpu_epoch;
                entry._gpu_packets.clear();
                entry._gpu_retired_telemetry.clear();
                return gpu.Play();
            case EVfxPlaybackAction::kPause:
                return gpu.Pause();
            case EVfxPlaybackAction::kResume:
                return gpu.Resume();
            case EVfxPlaybackAction::kStopEmitting:
                return gpu.StopEmitting();
            case EVfxPlaybackAction::kStopAndClear:
                gpu.Clear();
                entry._gpu_packets.clear();
                entry._gpu_retired_telemetry.clear();
                entry._gpu_epoch = ++_next_gpu_epoch;
                return true;
        }
        return false;
    }

    void VfxSystem::PublishRenderSnapshots()
    {
        auto snapshots = std::make_shared<VfxRenderSnapshotList>();
        snapshots->reserve(_runtime_entries.size());
        for (auto &[entity, entry]: _runtime_entries)
        {
            (void) entity;
            if (entry._render_snapshot != nullptr)
                snapshots->push_back(entry._render_snapshot);
            for (const auto &child: entry._children)
                if (child._render_snapshot != nullptr)
                    snapshots->push_back(child._render_snapshot);
        }
        std::shared_ptr<const VfxRenderSnapshotList> immutable_snapshots = std::move(snapshots);
        std::atomic_store_explicit(&_published_render_snapshots, std::move(immutable_snapshots), std::memory_order_release);
        std::lock_guard lock(_gpu_plan_mutex);
        Vector<Render::VfxGpuEmitterPacket> next;
        for (auto &[entity, entry]: _runtime_entries)
        {
            (void) entity;
            for (auto &packet: entry._gpu_packets)
            {
                auto copy = packet;
                for (auto &old: _published_gpu_packets)
                    if (old._plan._entity_identity == copy._plan._entity_identity &&
                        old._plan._epoch == copy._plan._epoch && old._plan._description._id == copy._plan._description._id)
                    {
                        copy._plan._ticks.insert(copy._plan._ticks.begin(), old._plan._ticks.begin(), old._plan._ticks.end());
                        break;
                    }
                packet._plan._ticks.clear();
                next.push_back(std::move(copy));
            }
        }
        _published_gpu_packets = std::move(next);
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
        AssetSystem *resources = starts_or_restarts ? AssetSystem::TryGet() : nullptr;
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
            if (entry->_instance == nullptr && !entry->_gpu && !BuildInstance(*entry, *component, false, *resources))
            {
                error = entry->_error_code;
                return false;
            }
            if (entry->_gpu)
            {
                if (!ControlGpu(*entry, action))
                {
                    error = kInvalidTransition;
                    return false;
                }
                entry->_manual_play = true;
                entry->_awake_started = true;
                entry->_auto_destroy_queued = false;
                PublishRenderSnapshots();
                return true;
            }
            if (entry->_composite)
            {
                const auto previous = ComposeState(*entry);
                if (!ControlComposition(*entry, action, resources, error))
                    return false;
                if (action == EVfxPlaybackAction::kRestart || previous == EVfxInstanceState::kStopped || previous == EVfxInstanceState::kFinished)
                {
                    entry->_render_snapshot.reset();
                    PublishRenderSnapshots();
                }
                return true;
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

        if (entry->_gpu)
        {
            if (!ControlGpu(*entry, action))
            {
                error = kInvalidTransition;
                return false;
            }
            if (action == EVfxPlaybackAction::kStopEmitting || action == EVfxPlaybackAction::kStopAndClear)
                entry->_manual_play = false;
            PublishRenderSnapshots();
            return true;
        }
        if (entry->_instance == nullptr)
        {
            error = kInvalidTransition;
            return false;
        }
        if (entry->_composite)
        {
            const bool result = ControlComposition(*entry, action, resources, error);
            if (result && action == EVfxPlaybackAction::kStopAndClear)
                PublishRenderSnapshots();
            return result;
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

    VfxSystem::RuntimeEntry *VfxSystem::ResolveParameterTarget(Register &registry, Entity entity, String &error)
    {
        error.clear();
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = kWrongThread;
            return nullptr;
        }
        if (_scene != nullptr && &_scene->GetRegister() != &registry)
        {
            error = kSceneMismatch;
            return nullptr;
        }
        if (!registry.IsAlive(entity) || (_scene != nullptr && _scene->IsEntityPendingDelete(entity)))
        {
            error = kStaleEntity;
            return nullptr;
        }
        auto *component = registry.GetComponent<VfxComponent>(entity);
        if (component == nullptr)
        {
            error = kComponentMissing;
            return nullptr;
        }
        if (!registry.IsEntityEnabled(entity))
        {
            error = kEntityDisabled;
            return nullptr;
        }
        if (!registry.IsComponentEnabled<VfxComponent>(entity))
        {
            error = kComponentDisabled;
            return nullptr;
        }
        if (!registry.IsComponentEnabled<TransformComponent>(entity) || registry.GetComponent<TransformComponent>(entity) == nullptr)
        {
            error = kTransformMissing;
            return nullptr;
        }
        auto found = _runtime_entries.find(entity);
        const bool created_entry = found == _runtime_entries.end();
        AssetSystem *resources = AssetSystem::TryGet();
        if (resources == nullptr && (created_entry || !found->second._preview_pinned))
        {
            error = kAssetMissing;
            return nullptr;
        }
        auto &entry = created_entry ? GetOrCreateEntry(entity) : found->second;
        if (created_entry)
        {
            entry._playback_speed = component->_playback_speed;
            entry._authored_playback_speed = component->_playback_speed;
        }
        if (!entry._preview_pinned && !ResolveAsset(entry, *component, *resources))
        {
            error = entry._error_code;
            return nullptr;
        }
        if (entry._instance == nullptr && !entry._gpu)
        {
            error = kInstanceUnavailable;
            return nullptr;
        }
        return &entry;
    }

    bool VfxSystem::SetParameter(Register &registry, Entity entity, Guid parameter_id, const VfxParameterValue &value, String &error)
    {
        auto *entry = ResolveParameterTarget(registry, entity, error);
        return entry != nullptr && (entry->_gpu ? entry->_gpu->SetParameter(parameter_id, value, error) :
                                 entry->_instance->SetParameter(parameter_id, value, error));
    }

    bool VfxSystem::ClearParameter(Register &registry, Entity entity, Guid parameter_id, String &error)
    {
        auto *entry = ResolveParameterTarget(registry, entity, error);
        return entry != nullptr && (entry->_gpu ? entry->_gpu->ClearParameter(parameter_id, error) :
                                 entry->_instance->ClearParameter(parameter_id, error));
    }

    bool VfxSystem::Trigger(Register &registry, Entity entity, Guid event_id, String &error)
    {
        RuntimeEntry *entry = ResolveParameterTarget(registry, entity, error);
        if (!entry)
            return false;
        if (entry->_gpu)
        {
            error = "gpu_vfx_events_unsupported";
            return false;
        }
        const auto &events = entry->_asset_snapshot->GetDescription()._events;
        const auto binding = std::find_if(events.begin(), events.end(), [&](const auto &event) { return event._id == event_id; });
        if (binding == events.end() || binding->_trigger != EVfxEventTrigger::kGameplay)
        {
            error = binding == events.end() ? "event_not_found" : "event_not_gameplay";
            return false;
        }
        if (!entry->_dispatch_enabled || !IsActiveState(ComposeState(*entry)))
        {
            error = "event_dispatch_stopped";
            return false;
        }
        ++entry->_gameplay_requests;
        const u64 serial = entry->_trigger_serial++;
        if (entry->_pending_events.size() + entry->_next_events.size() >= kMaxPendingEvents)
        {
            DropEvent(*entry, "event_pending_budget_exceeded");
            error = "event_pending_budget_exceeded";
            return false;
        }
        VfxSimulationEvent event;
        event._binding_index = static_cast<u32>(binding - events.begin());
        event._emitter_index = std::numeric_limits<u32>::max();
        event._trigger = EVfxEventTrigger::kGameplay;
        event._time = entry->_composition_time;
        event._serial = serial;
        entry->_pending_events.push_back({event, 0u, entry->_composition_tick + 1u, true});
        ++entry->_gameplay_generated;
        error.clear();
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
        if (entry._gpu)
        {
            out_snapshot._gpu_backend = true;
            out_snapshot._gpu_counts_available = false;
            out_snapshot._available = true;
            entry._gpu->CopyParameterValues(out_snapshot._parameters);
            out_snapshot._gpu_emitters = entry._gpu_retired_telemetry;
            for (const auto &packet: entry._gpu_packets)
                if (packet._telemetry)
                    out_snapshot._gpu_emitters.push_back(packet._telemetry->Read());
            out_snapshot._asset_guid = entry._asset_guid;
            out_snapshot._state = out_snapshot._root_state = entry._gpu->State();
            out_snapshot._simulation_time = out_snapshot._root_simulation_time = entry._gpu->Elapsed();
            out_snapshot._diagnostics._tick = out_snapshot._root_diagnostics._tick = entry._gpu->Tick();
            out_snapshot._composition_tick = entry._gpu->Tick();
            out_snapshot._composition_time = entry._gpu->Elapsed();
            bool all_counts = !out_snapshot._gpu_emitters.empty();
            for (const auto &emitter: entry._gpu->Description()._emitters)
            {
                VfxEmitterRuntimeStats stats;
                stats._emitter_id = emitter._id;
                stats._capacity = emitter._capacity;
                stats._emitting = emitter._enabled && entry._gpu->State() == EVfxInstanceState::kPlaying;
                if (emitter._enabled)
                {
                    const auto found = std::find_if(out_snapshot._gpu_emitters.begin(), out_snapshot._gpu_emitters.end(),
                        [&](const auto &value) { return value._emitter_id == emitter._id && value._epoch == entry._gpu_epoch; });
                    if (found != out_snapshot._gpu_emitters.end() && found->_actual_counts_available && found->_completed_valid)
                    {
                        stats._alive = found->_alive;
                        stats._spawned = found->_spawned;
                        stats._died = found->_died;
                        stats._dropped_spawn = found->_dropped;
                        stats._allocated_bytes = found->_logical_bytes;
                        out_snapshot._diagnostics._alive += stats._alive;
                        out_snapshot._diagnostics._spawned += stats._spawned;
                        out_snapshot._diagnostics._died += stats._died;
                        out_snapshot._diagnostics._dropped_spawn += stats._dropped_spawn;
                        out_snapshot._diagnostics._allocated_bytes += stats._allocated_bytes;
                        out_snapshot._diagnostics._invalid_particles += found->_invalid;
                    }
                    else
                        all_counts = false;
                }
                out_snapshot._emitters.push_back(stats);
            }
            out_snapshot._gpu_counts_available = all_counts;
            out_snapshot._root_diagnostics = out_snapshot._diagnostics;
            return true;
        }
        if (entry._instance != nullptr)
        {
            // These revisions and counters describe the bound instance, including before the next owner tick applies a new component GUID.
            out_snapshot._asset_guid = entry._asset_guid;
            out_snapshot._available = entry._instance->IsValid();
            out_snapshot._root_state = entry._instance->State();
            out_snapshot._root_simulation_time = entry._instance->SimulationTime();
            out_snapshot._root_diagnostics = entry._instance->Diagnostics();
            out_snapshot._state = ComposeState(entry);
            out_snapshot._simulation_time = entry._composite ? entry._composition_time : entry._instance->SimulationTime();
            out_snapshot._diagnostics = CompositionDiagnostics(entry);
            out_snapshot._composition_tick = out_snapshot._diagnostics._tick;
            out_snapshot._composition_time = out_snapshot._simulation_time;
            out_snapshot._pending_events = static_cast<u32>(entry._pending_events.size() + entry._next_events.size());
            out_snapshot._children_spawned = entry._children_spawned;
            out_snapshot._children_retired = entry._children_retired;
            out_snapshot._dropped_events = out_snapshot._diagnostics._dropped_events;
            out_snapshot._last_event_error_code = out_snapshot._diagnostics._last_event_error_code;
            out_snapshot._dispatch_enabled = entry._composite && entry._dispatch_enabled;
            for (const auto &child: entry._children)
            {
                out_snapshot._children.push_back({child._serial, child._parent_serial, child._depth, child._asset_guid,
                        child._source_event_id, child._source_emitter_id, child._root_source_emitter_id,
                        child._instance->State(), child._instance->SimulationTime(),
                        child._instance->Diagnostics()});
            }
            entry._instance->CopyParameterValues(out_snapshot._parameters);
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
                           Vector<VfxParticleSample> &out_samples, String &error, bool world_space, u64 instance_serial) const
    {
        out_samples.clear();
        if (max_samples == 0u || max_samples > 256u)
        {
            error = "sample_limit_out_of_range";
            return false;
        }
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = kWrongThread;
            return false;
        }
        if (_scene && &_scene->GetRegister() != &registry)
        {
            error = kSceneMismatch;
            return false;
        }
        if (!registry.IsAlive(entity) || (_scene && _scene->IsEntityPendingDelete(entity)))
        {
            error = kStaleEntity;
            return false;
        }
        const auto found = _runtime_entries.find(entity);
        if (found != _runtime_entries.end() && found->second._gpu)
        {
            error = "gpu_vfx_readback_unavailable";
            return false;
        }
        if (found == _runtime_entries.end() || found->second._instance == nullptr || !found->second._instance->IsValid())
        {
            error = "vfx_instance_unavailable";
            return false;
        }
        const VfxInstance *instance = found->second._instance.get();
        Ref<const VfxAsset> asset = found->second._asset_snapshot;
        if (instance_serial != 0u)
        {
            const auto child = std::find_if(found->second._children.begin(), found->second._children.end(),
                    [&](const auto &value) { return value._serial == instance_serial; });
            if (child == found->second._children.end())
            {
                error = "child_instance_not_found";
                return false;
            }
            instance = child->_instance.get();
            asset = child->_asset_snapshot;
        }
        if (!emitter_id.IsEmpty())
        {
            if (!asset || std::none_of(asset->GetDescription()._emitters.begin(), asset->GetDescription()._emitters.end(),
                                                [&](const VfxEmitterDesc &emitter) { return emitter._id == emitter_id; }))
            {
                error = "emitter_not_found";
                return false;
            }
        }
        if (!instance->CopySamples(out_samples, max_samples, emitter_id, world_space))
        {
            error = "sample_failed";
            return false;
        }
        error.clear();
        return true;
    }

    bool VfxSystem::Observe(const Register &registry, Entity entity, Guid emitter_id, VfxParticleObservation &out_observation, String &error,
                            bool world_space, u64 instance_serial) const
    {
        out_observation = {};
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = kWrongThread;
            return false;
        }
        if (_scene && &_scene->GetRegister() != &registry)
        {
            error = kSceneMismatch;
            return false;
        }
        if (!registry.IsAlive(entity) || (_scene && _scene->IsEntityPendingDelete(entity)))
        {
            error = kStaleEntity;
            return false;
        }
        const auto found = _runtime_entries.find(entity);
        if (found != _runtime_entries.end() && found->second._gpu)
        {
            error = "gpu_vfx_readback_unavailable";
            return false;
        }
        if (!registry.IsAlive(entity) || found == _runtime_entries.end() || found->second._instance == nullptr ||
            !found->second._instance->IsValid())
        {
            error = kInstanceUnavailable;
            return false;
        }
        const VfxInstance *instance = found->second._instance.get();
        Ref<const VfxAsset> asset = found->second._asset_snapshot;
        if (instance_serial != 0u)
        {
            const auto child = std::find_if(found->second._children.begin(), found->second._children.end(),
                    [&](const auto &value) { return value._serial == instance_serial; });
            if (child == found->second._children.end())
            {
                error = "child_instance_not_found";
                return false;
            }
            instance = child->_instance.get();
            asset = child->_asset_snapshot;
        }
        if (!emitter_id.IsEmpty())
        {
            if (!asset || std::none_of(asset->GetDescription()._emitters.begin(), asset->GetDescription()._emitters.end(),
                                                [&](const VfxEmitterDesc &emitter) { return emitter._id == emitter_id; }))
            {
                error = "emitter_not_found";
                return false;
            }
        }
        instance->Observe(out_observation, emitter_id, world_space);
        error.clear();
        return true;
    }

    bool VfxSystem::BindPreview(Register &registry, Entity entity, Ref<const VfxAsset> asset, u64 asset_revision, u64 snapshot_revision,
                                VfxSimulationConfig config, bool has_seed_override, u64 seed, String &error)
    {
        if (!asset || !registry.IsAlive(entity) || registry.GetComponent<VfxComponent>(entity) == nullptr ||
            !std::isfinite(config._fixed_step) || config._fixed_step <= 0.0f || config._max_steps_per_advance == 0u)
        {
            error = "invalid_preview_binding";
            return false;
        }
        RuntimeEntry &entry = GetOrCreateEntry(entity);
        ReleaseEntry(entry);
        const u32 trail_capacity = DescriptionTrailCapacity(*asset);
        if (trail_capacity > _reserved_trail_point_budget - std::min(_reserved_trail_point_budget, _reserved_trail_point_count))
        {
            error = kBudgetExceeded;
            return false;
        }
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
        entry._composition_config = config;
        entry._effective_seed = description->_seed;
        if (IsGpuDescription(*description))
        {
            VfxCodecResult validation;
            AssetSystem *resources = AssetSystem::TryGet();
            const TransformComponent *transform = registry.GetComponent<TransformComponent>(entity);
            if (!ValidateVfxEffect(*description, &validation) || !resources || !transform)
            {
                ReleaseEntry(entry);
                error = "invalid_gpu_preview_binding";
                return false;
            }
            String graph_error;
            if (!PinChildAssets(entry, *resources, graph_error))
            {
                ReleaseEntry(entry);
                error = graph_error;
                return false;
            }
            entry._gpu = MakeScope<VfxGpuTimeline>(*description, config);
            entry._gpu_epoch = ++_next_gpu_epoch;
            entry._reserved_capacity = capacity;
            _reserved_particle_count += capacity;
            entry._preview_pinned = true;
            entry._preview_fixed_step = config._fixed_step;
            entry._preview_emitter_to_world = entry._gpu_transform = transform->GetWorldMatrix();
            if (!entry._gpu->Play() || !entry._gpu->Advance(0.0f, entry._gpu_transform, _scene ? _scene->GetWindFieldSnapshot() : WindFieldSnapshot{}) ||
                (entry._gpu->State() != EVfxInstanceState::kFinished && !entry._gpu->Pause()))
            {
                ReleaseEntry(entry);
                error = "gpu_preview_initialization_failed";
                return false;
            }
            BuildGpuPackets(entry, entity, true, *resources);
            PublishRenderSnapshots();
            error.clear();
            return true;
        }
        entry._instance = MakeScope<VfxInstance>(std::static_pointer_cast<const VfxEffectDesc>(description), config);
        if (!entry._instance->IsValid())
        {
            ReleaseEntry(entry);
            error = kInstanceUnavailable;
            return false;
        }
        AssetSystem *resources = AssetSystem::TryGet();
        if (!resources || !PinChildAssets(entry, *resources, error))
        {
            ReleaseEntry(entry);
            if (error.empty())
                error = kAssetMissing;
            return false;
        }
        entry._preview_pinned = true;
        entry._preview_fixed_step = config._fixed_step;
        entry._reserved_capacity = capacity;
        _reserved_particle_count += capacity;
        entry._reserved_trail_capacity = trail_capacity;
        _reserved_trail_point_count += trail_capacity;
        const TransformComponent *transform = registry.GetComponent<TransformComponent>(entity);
        bool initialized = transform != nullptr && entry._instance->Play();
        entry._composition_state = EVfxInstanceState::kPlaying;
        if (initialized)
            initialized = AdvanceEntry(entry, 0.0f, transform->GetWorldMatrix());
        bool paused = initialized;
        if (initialized && ComposeState(entry) != EVfxInstanceState::kFinished)
            paused = entry._composite ? ControlComposition(entry, EVfxPlaybackAction::kPause, resources, error) : entry._instance->Pause();
        if (!paused)
        {
            ReleaseEntry(entry);
            error = "preview_initialization_failed";
            return false;
        }
        entry._preview_emitter_to_world = transform->GetWorldMatrix();
        BuildEntryRenderSnapshots(entry, entity, true, *resources);
        PublishRenderSnapshots();
        error.clear();
        return true;
    }

    bool VfxSystem::RestartPreview(Register &registry, Entity entity, String &error)
    {
        const auto found = _runtime_entries.find(entity);
        AssetSystem *resources = AssetSystem::TryGet();
        if (found == _runtime_entries.end() || !found->second._preview_pinned || (found->second._instance == nullptr && !found->second._gpu) || !resources)
        {
            error = kInstanceUnavailable;
            return false;
        }
        auto &entry = found->second;
        if (entry._gpu)
        {
            const auto *transform = registry.GetComponent<TransformComponent>(entity);
            if (!transform || !ControlGpu(entry, EVfxPlaybackAction::kRestart) ||
                !entry._gpu->Advance(0.0f, transform->GetWorldMatrix(), _scene ? _scene->GetWindFieldSnapshot() : WindFieldSnapshot{}) ||
                (entry._gpu->State() != EVfxInstanceState::kFinished && !entry._gpu->Pause()))
            {
                error = "gpu_preview_initialization_failed";
                return false;
            }
            entry._preview_emitter_to_world = entry._gpu_transform = transform->GetWorldMatrix();
            BuildGpuPackets(entry, entity, true, *resources);
            PublishRenderSnapshots();
            error.clear();
            return true;
        }
        const bool restarted = entry._composite ? ControlComposition(entry, EVfxPlaybackAction::kRestart, resources, error) : entry._instance->Restart();
        if (!restarted)
            return false;
        const TransformComponent *transform = registry.GetComponent<TransformComponent>(entity);
        const bool initialized = transform != nullptr && AdvanceEntry(entry, 0.0f, transform->GetWorldMatrix());
        bool paused = initialized;
        if (initialized && ComposeState(entry) != EVfxInstanceState::kFinished)
            paused = entry._composite ? ControlComposition(entry, EVfxPlaybackAction::kPause, resources, error) : entry._instance->Pause();
        if (!paused)
        {
            error = "preview_initialization_failed";
            return false;
        }
        entry._preview_emitter_to_world = transform->GetWorldMatrix();
        BuildEntryRenderSnapshots(entry, entity, true, *resources);
        PublishRenderSnapshots();
        error.clear();
        return true;
    }

    bool VfxSystem::StepPreview(Entity entity, u32 step_count, u32 max_steps, String &error,
                                const Matrix4x4f &emitter_to_world, const Vector3f &emitter_velocity)
    {
        const auto found = _runtime_entries.find(entity);
        if (found == _runtime_entries.end() || !found->second._preview_pinned || (found->second._instance == nullptr && !found->second._gpu) || step_count > max_steps)
        {
            error = step_count > max_steps ? "preview_step_budget_exceeded" : kInstanceUnavailable;
            return false;
        }
        auto &entry = found->second;
        if (entry._gpu)
        {
            RefreshGpuLifecycle(entry);
            auto &gpu = *entry._gpu;
            if (gpu.State() == EVfxInstanceState::kFinished)
                return true;
            if (!CanScheduleGpuTicks(entry, entity, size_t(step_count) + 1u))
            {
                error = "gpu_vfx_tick_backpressure";
                return false;
            }
            const bool restore_paused = gpu.State() == EVfxInstanceState::kPaused;
            if (restore_paused)
                gpu.Resume();
            if (gpu.State() == EVfxInstanceState::kStopped)
                ControlGpu(entry, EVfxPlaybackAction::kPlay);
            for (u32 i = 0; i < step_count; ++i)
            {
                auto matrix = emitter_to_world;
                for (u32 axis = 0; axis < 3; ++axis)
                    matrix[3][axis] += static_cast<f32>(emitter_velocity[axis] * (gpu.Elapsed() + entry._preview_fixed_step));
                if (!gpu.Advance(entry._preview_fixed_step, matrix, _scene ? _scene->GetWindFieldSnapshot() : WindFieldSnapshot{}))
                {
                    if (restore_paused)
                        gpu.Pause();
                    error = "invalid_gpu_vfx_input";
                    return false;
                }
                entry._preview_emitter_to_world = entry._gpu_transform = matrix;
                if (gpu.State() == EVfxInstanceState::kFinished)
                    break;
            }
            if (restore_paused && gpu.State() != EVfxInstanceState::kFinished)
                gpu.Pause();
            error.clear();
            return true;
        }
        if (ComposeState(entry) == EVfxInstanceState::kFinished)
        {
            error.clear();
            return true;
        }
        const auto control = [&](EVfxPlaybackAction action)
        {
            if (entry._composite)
                return ControlComposition(entry, action, AssetSystem::TryGet(), error);
            if (action == EVfxPlaybackAction::kPlay)
                return entry._instance->Play();
            return action == EVfxPlaybackAction::kResume ? entry._instance->Resume() : entry._instance->Pause();
        };
        if (ComposeState(entry) == EVfxInstanceState::kStopped && !control(EVfxPlaybackAction::kPlay))
        {
            error = kInvalidTransition;
            return false;
        }
        const bool restore_paused = ComposeState(entry) == EVfxInstanceState::kPaused;
        if (restore_paused && !control(EVfxPlaybackAction::kResume))
        {
            error = kInvalidTransition;
            return false;
        }
        for (u32 index = 0u; index < step_count; ++index)
        {
            Matrix4x4f step_transform = emitter_to_world;
            const f64 time = (entry._composite ? entry._composition_time : entry._instance->SimulationTime()) + entry._preview_fixed_step;
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                const f64 offset = static_cast<f64>(emitter_velocity[axis]) * time;
                const f64 translation = static_cast<f64>(emitter_to_world[3][axis]) + offset;
                if (!std::isfinite(offset) || !std::isfinite(translation) || std::abs(translation) > 1e12)
                {
                    if (restore_paused)
                        control(EVfxPlaybackAction::kPause);
                    error = "invalid_transform";
                    return false;
                }
                step_transform[3][axis] = static_cast<f32>(translation);
            }
            if (!AdvanceEntry(entry, entry._preview_fixed_step, step_transform))
            {
                if (restore_paused)
                    control(EVfxPlaybackAction::kPause);
                error = entry._instance->Diagnostics()._last_error_code;
                return false;
            }
            entry._preview_emitter_to_world = step_transform;
            if (ComposeState(entry) == EVfxInstanceState::kFinished)
                break;
        }
        if (restore_paused && ComposeState(entry) != EVfxInstanceState::kFinished)
            control(EVfxPlaybackAction::kPause);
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
        if (AssetSystem *resources = AssetSystem::TryGet())
            BuildEntryRenderSnapshots(found->second, entity, true, *resources);
        else
        {
            error = kAssetMissing;
            return false;
        }
        PublishRenderSnapshots();
        error.clear();
        return true;
    }
}// namespace Ailu::ECS
