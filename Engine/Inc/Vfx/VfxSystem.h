#pragma once

#include "Assets/AssetRegistry.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Scene/Entity.h"
#include "Vfx/VfxSimulator.h"
#include "Render/Vfx/VfxGpuRenderData.h"
#include <mutex>

#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace Ailu
{
    class AssetSystem;
    class VfxAsset;
    namespace SceneManagement { class Scene; }
    namespace Render
    {
        struct VfxCpuRenderSnapshot;
    }
    namespace ECS
    {
        struct VfxComponent;

        enum class EVfxPlaybackAction : u8
        {
            kPlay,
            kPause,
            kResume,
            kRestart,
            kStopEmitting,
            kStopAndClear,
        };

        struct VfxEmitterRuntimeStats
        {
            Guid _emitter_id = Guid::EmptyGuid();
            u32 _alive = 0u;
            u32 _capacity = 0u;
            u32 _peak_alive = 0u;
            u64 _spawned = 0u;
            u64 _died = 0u;
            u64 _dropped_spawn = 0u;
            u64 _allocated_bytes = 0u;
            f64 _emission_elapsed = 0.0;
            bool _emitting = false;
        };

        struct VfxChildRuntimeSnapshot
        {
            u64 _instance_serial = 0u;
            u64 _parent_serial = 0u;
            u32 _depth = 0u;
            Guid _asset_guid = Guid::EmptyGuid();
            Guid _source_event_id = Guid::EmptyGuid();
            Guid _source_emitter_id = Guid::EmptyGuid();
            Guid _root_source_emitter_id = Guid::EmptyGuid();
            EVfxInstanceState _state = EVfxInstanceState::kStopped;
            f64 _simulation_time = 0.0;
            VfxSimulationDiagnostics _diagnostics;
        };

        struct VfxRuntimeSnapshot
        {
            bool _gpu_backend = false;
            bool _gpu_counts_available = false;
            Vector<VfxGpuTelemetry> _gpu_emitters;
            EVfxInstanceState _state = EVfxInstanceState::kStopped;
            VfxSimulationDiagnostics _diagnostics;
            Vector<VfxEmitterRuntimeStats> _emitters;
            Vector<VfxParameterRuntimeValue> _parameters;
            Vector<VfxChildRuntimeSnapshot> _children;
            VfxSimulationDiagnostics _root_diagnostics;
            EVfxInstanceState _root_state = EVfxInstanceState::kStopped;
            f64 _root_simulation_time = 0.0;
            u64 _composition_tick = 0u;
            f64 _composition_time = 0.0;
            u32 _pending_events = 0u;
            u64 _children_spawned = 0u;
            u64 _children_retired = 0u;
            u64 _dropped_events = 0u;
            String _last_event_error_code;
            bool _dispatch_enabled = false;
            Guid _asset_guid = Guid::EmptyGuid();
            u64 _asset_revision = 0u;
            u64 _snapshot_revision = 0u;
            f64 _simulation_time = 0.0;
            f32 _playback_speed = 1.0f;
            bool _available = false;
            bool _component_enabled = false;
            String _error_code;
            String _error_message;
        };

        struct VfxPinnedAssetSnapshot
        {
            Guid _asset_guid = Guid::EmptyGuid();
            u64 _snapshot_revision = 0u;
            Ref<const VfxAsset> _asset_snapshot;
        };

        using VfxRenderSnapshotList = Vector<Ref<const Render::VfxCpuRenderSnapshot>>;

        class AILU_API VfxSystem final : public System
        {
        public:
            static SystemTypeId StaticSystemTypeId();
            SystemTypeId GetSystemTypeId() const override { return StaticSystemTypeId(); }

            VfxSystem() = default;
            VfxSystem(const VfxSystem &) = delete;
            VfxSystem &operator=(const VfxSystem &) = delete;
            ~VfxSystem() override = default;

            ESystemPhase GetPhase() const final { return ESystemPhase::kPostAnimation; }
            void Update(Register &registry, f32 delta_time) final;
            Ref<System> Clone() final;

            void BindScene(SceneManagement::Scene *scene) { _scene = scene; }
            void SetRuntimeScene(bool runtime_scene) { _runtime_scene = runtime_scene; }
            // AutoDestroy can remove scene entities; only an isolated runtime clone may enable it.
            void SetAutoDestroyAllowed(bool allowed) { _auto_destroy_allowed = allowed; }
            void Reset();
            void SetReservedParticleBudget(u32 particle_count) { _reserved_particle_budget = particle_count; }
            u32 ReservedParticleBudget() const { return _reserved_particle_budget; }
            u32 ReservedParticleCount() const { return _reserved_particle_count; }
            void SetReservedTrailPointBudget(u32 point_count) { _reserved_trail_point_budget = point_count; }
            u32 ReservedTrailPointBudget() const { return _reserved_trail_point_budget; }
            u32 ReservedTrailPointCount() const { return _reserved_trail_point_count; }

            bool Control(Register &registry, Entity entity, EVfxPlaybackAction action, String &error);
            bool SetPlaybackSpeed(Register &registry, Entity entity, f32 speed, String &error);
            bool SetParameter(Register &registry, Entity entity, Guid parameter_id, const VfxParameterValue &value, String &error);
            bool ClearParameter(Register &registry, Entity entity, Guid parameter_id, String &error);
            bool Trigger(Register &registry, Entity entity, Guid event_id, String &error);
            EVfxInstanceState ComposeState(Entity entity) const;
            bool CopyPinnedAssets(Entity entity, Vector<VfxPinnedAssetSnapshot> &out_assets, String &error) const;
            bool Inspect(const Register &registry, Entity entity, VfxRuntimeSnapshot &out_snapshot, String &error) const;
            bool Sample(const Register &registry, Entity entity, Guid emitter_id, u32 max_samples, Vector<VfxParticleSample> &out_samples,
                        String &error, bool world_space = true, u64 instance_serial = 0u) const;
            bool Observe(const Register &registry, Entity entity, Guid emitter_id, VfxParticleObservation &out_observation, String &error,
                         bool world_space = true, u64 instance_serial = 0u) const;
            bool BindPreview(Register &registry, Entity entity, Ref<const VfxAsset> asset, u64 asset_revision, u64 snapshot_revision,
                             VfxSimulationConfig config, bool has_seed_override, u64 seed, String &error);
            bool RestartPreview(Register &registry, Entity entity, String &error);
            bool StepPreview(Entity entity, u32 step_count, u32 max_steps, String &error,
                             const Matrix4x4f &emitter_to_world = Matrix4x4f::Identity(),
                             const Vector3f &emitter_velocity = Vector3f(0.0f));
            bool SetPreviewRendererFilter(Entity entity, Vector<Guid> emitter_ids, String &error);
            Ref<const VfxRenderSnapshotList> RenderSnapshots() const;
            Vector<Render::VfxGpuEmitterPacket> ConsumeGpuRenderPackets() const;
            Vector<VfxGpuEmitterPlan> ConsumeGpuPlans() const;

        private:
            struct ChildInstance
            {
                Ref<const VfxAsset> _asset_snapshot;
                Scope<VfxInstance> _instance;
                Ref<const Render::VfxCpuRenderSnapshot> _render_snapshot;
                Matrix4x4f _emitter_to_world = Matrix4x4f::Identity();
                Guid _asset_guid = Guid::EmptyGuid();
                Guid _source_event_id = Guid::EmptyGuid();
                Guid _source_emitter_id = Guid::EmptyGuid();
                Guid _root_source_emitter_id = Guid::EmptyGuid();
                u64 _serial = 0u;
                u64 _parent_serial = 0u;
                u64 _seed = 0u;
                u32 _depth = 0u;
                u32 _reserved_capacity = 0u;
                u32 _reserved_trail_capacity = 0u;
            };

            struct PendingChildEvent
            {
                VfxSimulationEvent _event;
                u64 _source_serial = 0u;
                u64 _due_tick = 0u;
                bool _sample_root_origin = false;
            };

            struct PinnedChildAsset
            {
                Guid _guid = Guid::EmptyGuid();
                u64 _snapshot_revision = 0u;
                Ref<const VfxAsset> _snapshot;
                AssetResidencyPin _residency_pin;
            };

            struct RuntimeEntry
            {
                Ref<const VfxAsset> _asset_snapshot;
                AssetResidencyPin _asset_residency_pin;
                Scope<VfxGpuTimeline> _gpu;
                u64 _gpu_epoch = 0;
                Matrix4x4f _gpu_transform = Matrix4x4f::Identity();
                Vector<Render::VfxGpuEmitterPacket> _gpu_packets;
                Vector<VfxGpuTelemetry> _gpu_retired_telemetry;
                Scope<VfxInstance> _instance;
                Ref<const Render::VfxCpuRenderSnapshot> _render_snapshot;
                AssetHandle<VfxAsset> _asset_handle;
                Guid _asset_guid = Guid::EmptyGuid();
                u64 _asset_revision = 0u;
                u64 _snapshot_revision = 0u;
                u64 _configured_seed_override = 0u;
                u32 _reserved_capacity = 0u;
                u32 _reserved_trail_capacity = 0u;
                f32 _playback_speed = 1.0f;
                f32 _authored_playback_speed = 1.0f;
                f32 _preview_fixed_step = 1.0f / 60.0f;
                Matrix4x4f _preview_emitter_to_world = Matrix4x4f::Identity();
                Vector<Guid> _preview_renderer_filter;
                bool _preview_renderer_filter_enabled = false;
                String _error_code;
                String _error_message;
                bool _has_configured_seed_override = false;
                bool _manual_play = false;
                bool _awake_started = false;
                bool _auto_destroy_queued = false;
                bool _preview_pinned = false;
                std::unordered_set<Guid, GuidHasher> _failed_renderer_resource_loads;
                Vector<ChildInstance> _children;
                Vector<PinnedChildAsset> _child_assets;
                Vector<PendingChildEvent> _pending_events;
                Vector<PendingChildEvent> _next_events;
                Vector<PendingChildEvent> _dispatch_events;
                Vector<VfxSimulationEvent> _event_scratch;
                VfxSimulationConfig _composition_config;
                VfxSimulationDiagnostics _retired_diagnostics;
                EVfxInstanceState _composition_state = EVfxInstanceState::kStopped;
                EVfxInstanceState _composition_resume_state = EVfxInstanceState::kPlaying;
                f64 _composition_time = 0.0;
                f64 _composition_accumulator = 0.0;
                f64 _composition_dropped_time = 0.0;
                u64 _composition_tick = 0u;
                u64 _composition_dropped_steps = 0u;
                u64 _next_child_serial = 1u;
                u64 _effective_seed = 0u;
                u64 _children_spawned = 0u;
                u64 _children_retired = 0u;
                u64 _dropped_events = 0u;
                u64 _trigger_serial = 0u;
                u32 _step_event_count = 0u;
                u32 _composition_peak_alive = 0u;
                u64 _gameplay_requests = 0u;
                u64 _gameplay_generated = 0u;
                String _last_event_error_code;
                bool _composite = false;
                bool _composition_initialized = false;
                bool _dispatch_enabled = true;
            };

            RuntimeEntry &GetOrCreateEntry(Entity entity);
            RuntimeEntry *ResolveParameterTarget(Register &registry, Entity entity, String &error);
            bool ResolveAsset(RuntimeEntry &entry, const VfxComponent &component, AssetSystem &resources);
            bool BuildInstance(RuntimeEntry &entry, const VfxComponent &component, bool preserve_play_state, AssetSystem &resources);
            u32 DescriptionCapacity(const VfxAsset &asset) const;
            u32 DescriptionTrailCapacity(const VfxAsset &asset) const;
            void ReleaseEntry(RuntimeEntry &entry);
            bool PinChildAssets(RuntimeEntry &entry, AssetSystem &resources, String &error);
            void ClearChildren(RuntimeEntry &entry);
            void ResetComposition(RuntimeEntry &entry);
            bool AdvanceEntry(RuntimeEntry &entry, f32 delta_time, const Matrix4x4f &emitter_to_world);
            bool AdvanceEntryFixedStep(RuntimeEntry &entry, const Matrix4x4f &emitter_to_world);
            void CollectEvents(RuntimeEntry &entry, VfxInstance &instance, u64 source_serial, u64 due_tick);
            bool SpawnChild(RuntimeEntry &entry, const PendingChildEvent &pending, const Matrix4x4f &root_to_world);
            void RetireChildren(RuntimeEntry &entry);
            void RefreshCompositionState(RuntimeEntry &entry);
            void BuildEntryRenderSnapshots(RuntimeEntry &entry, Entity entity, bool visible, AssetSystem &resources);
            VfxSimulationDiagnostics CompositionDiagnostics(const RuntimeEntry &entry) const;
            EVfxInstanceState ComposeState(const RuntimeEntry &entry) const;
            bool ControlComposition(RuntimeEntry &entry, EVfxPlaybackAction action, AssetSystem *resources, String &error);
            void DropEvent(RuntimeEntry &entry, const char *reason);
            void Reconcile(Register &registry, AssetSystem &resources, f32 delta_time);
            void QueueAutoDestroy(Entity entity, RuntimeEntry &entry, bool auto_destroy);
            void ResolveRendererResources(RuntimeEntry &entry, Render::VfxCpuRenderSnapshot &snapshot, const VfxEffectDesc &description,
                                          AssetSystem &resources) const;
            void PublishRenderSnapshots();
            bool ControlGpu(RuntimeEntry &entry, EVfxPlaybackAction action);
            void BuildGpuPackets(RuntimeEntry &entry, Entity entity, bool visible, AssetSystem &resources);
            void RefreshGpuLifecycle(RuntimeEntry &entry);
            bool CanScheduleGpuTicks(const RuntimeEntry &entry, Entity entity, size_t additional) const;

            std::unordered_map<Entity, RuntimeEntry> _runtime_entries;
            mutable std::mutex _gpu_plan_mutex;
            mutable Vector<Render::VfxGpuEmitterPacket> _published_gpu_packets;
            u64 _next_gpu_epoch = 0;
            std::shared_ptr<const VfxRenderSnapshotList> _published_render_snapshots = std::make_shared<VfxRenderSnapshotList>();
            u32 _reserved_particle_budget = 262144u;
            u32 _reserved_particle_count = 0u;
            u32 _reserved_trail_point_budget = 65536u;
            u32 _reserved_trail_point_count = 0u;
            SceneManagement::Scene *_scene = nullptr;
            bool _runtime_scene = false;
            bool _auto_destroy_allowed = false;
        };
    }// namespace ECS
}// namespace Ailu
