#pragma once

#include "Assets/AssetRegistry.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Scene/Entity.h"
#include "Vfx/VfxSimulator.h"

#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace Ailu
{
    class ResourceMgr;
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

        struct VfxRuntimeSnapshot
        {
            EVfxInstanceState _state = EVfxInstanceState::kStopped;
            VfxSimulationDiagnostics _diagnostics;
            Vector<VfxEmitterRuntimeStats> _emitters;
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

            bool Control(Register &registry, Entity entity, EVfxPlaybackAction action, String &error);
            bool SetPlaybackSpeed(Register &registry, Entity entity, f32 speed, String &error);
            bool Inspect(const Register &registry, Entity entity, VfxRuntimeSnapshot &out_snapshot, String &error) const;
            bool Sample(const Register &registry, Entity entity, Guid emitter_id, u32 max_samples, Vector<VfxParticleSample> &out_samples,
                        String &error, bool world_space = true) const;
            bool Observe(const Register &registry, Entity entity, Guid emitter_id, VfxParticleObservation &out_observation, String &error,
                         bool world_space = true) const;
            bool BindPreview(Register &registry, Entity entity, Ref<const VfxAsset> asset, u64 asset_revision, u64 snapshot_revision,
                             VfxSimulationConfig config, bool has_seed_override, u64 seed, String &error);
            bool RestartPreview(Register &registry, Entity entity, String &error);
            bool StepPreview(Entity entity, u32 step_count, u32 max_steps, String &error,
                             const Matrix4x4f &emitter_to_world = Matrix4x4f::Identity());
            bool SetPreviewRendererFilter(Entity entity, Vector<Guid> emitter_ids, String &error);
            Ref<const VfxRenderSnapshotList> RenderSnapshots() const;

        private:
            struct RuntimeEntry
            {
                Ref<const VfxAsset> _asset_snapshot;
                Scope<VfxInstance> _instance;
                Ref<const Render::VfxCpuRenderSnapshot> _render_snapshot;
                AssetHandle<VfxAsset> _asset_handle;
                Guid _asset_guid = Guid::EmptyGuid();
                u64 _asset_revision = 0u;
                u64 _snapshot_revision = 0u;
                u64 _configured_seed_override = 0u;
                u32 _reserved_capacity = 0u;
                f32 _playback_speed = 1.0f;
                f32 _authored_playback_speed = 1.0f;
                f32 _preview_fixed_step = 1.0f / 60.0f;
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
            };

            RuntimeEntry &GetOrCreateEntry(Entity entity);
            bool ResolveAsset(RuntimeEntry &entry, const VfxComponent &component, ResourceMgr &resources);
            bool BuildInstance(RuntimeEntry &entry, const VfxComponent &component, bool preserve_play_state, ResourceMgr &resources);
            u32 DescriptionCapacity(const VfxAsset &asset) const;
            void ReleaseEntry(RuntimeEntry &entry);
            void Reconcile(Register &registry, ResourceMgr &resources, f32 delta_time);
            void QueueAutoDestroy(Entity entity, RuntimeEntry &entry, bool auto_destroy);
            void ResolveRendererResources(RuntimeEntry &entry, Render::VfxCpuRenderSnapshot &snapshot, const VfxEffectDesc &description,
                                          ResourceMgr &resources) const;
            void PublishRenderSnapshots();

            std::unordered_map<Entity, RuntimeEntry> _runtime_entries;
            std::shared_ptr<const VfxRenderSnapshotList> _published_render_snapshots = std::make_shared<VfxRenderSnapshotList>();
            u32 _reserved_particle_budget = 262144u;
            u32 _reserved_particle_count = 0u;
            SceneManagement::Scene *_scene = nullptr;
            bool _runtime_scene = false;
            bool _auto_destroy_allowed = false;
        };
    }// namespace ECS
}// namespace Ailu
