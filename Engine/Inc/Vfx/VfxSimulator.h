#pragma once

#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/ALMath.hpp"
#include "Vfx/VfxTypes.h"
#include "Scene/WindField.h"
#include <array>
#include <span>

namespace Ailu
{
    AILU_API f32 EvaluateVfxCurve(const VfxCurve &curve, f32 time);
    AILU_API Vector4f EvaluateVfxGradient(const VfxGradient &gradient, f32 time);

    enum class EVfxInstanceState : u8
    {
        kStopped,
        kPlaying,
        kPaused,
        kDraining,
        kFinished,
    };

    struct VfxSimulationConfig
    {
        f32 _fixed_step = 1.0f / 60.0f;
        u32 _max_steps_per_advance = 8;
        f32 _max_frame_delta = 0.25f;
        u32 _max_spawn_per_emitter_step = 4096;
        u32 _max_emitters = 256;
        u32 _max_particles_per_emitter = 65536;
        u32 _max_particles_per_effect = 262144;
        u32 _max_prewarm_steps = 3600;
        u32 _max_trail_points_per_effect = 65536;
        u32 _max_events_per_step = 256u;
        u32 _max_pending_events = 512u;
    };

    struct VfxSimulationDiagnostics
    {
        u64 _tick = 0;
        u64 _spawned = 0;
        u64 _died = 0;
        u64 _dropped_spawn = 0;
        u64 _invalid_particles = 0;
        u64 _dropped_emission_intervals = 0;
        u64 _steps = 0;
        u64 _budget_dropped_steps = 0;
        f64 _dropped_time = 0.0;
        u32 _alive = 0;
        u32 _peak_alive = 0;
        u32 _particle_stride = 0;
        u64 _allocated_bytes = 0;// Reserved particle payload bytes; excludes description and emitter bookkeeping.
        u32 _trail_points = 0u;
        u32 _trail_capacity = 0u;
        u64 _trail_allocated_bytes = 0u;
        u64 _trail_dropped_points = 0u;
        u64 _invalid_inputs = 0;
        u64 _event_requests = 0u;
        u64 _events_generated = 0u;
        u64 _dropped_events = 0u;
        String _last_event_error_code;
        String _last_error_code;
        String _last_error_path;
    };

    struct VfxEmitterDiagnostics
    {
        Guid _emitter_id;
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

    struct VfxParticleSample
    {
        Guid _emitter_id;
        u64 _stable_id = 0u;
        Vector3f _position;
        Vector3f _velocity;
        Vector2f _size;
        Vector4f _color;
        f32 _age = 0.0f;
        f32 _lifetime = 0.0f;
        f32 _rotation = 0.0f;
    };

    struct VfxTrailSample
    {
        Guid _emitter_id;
        Guid _renderer_id;
        Vector<VfxTrailPoint> _points;
    };

    struct VfxParameterRuntimeValue
    {
        Guid _parameter_id;
        VfxParameterValue _value;
        VfxParameterValue _pending_value;
        bool _has_pending = false;
        bool _overridden = false;
    };

    struct VfxParticleObservation
    {
        u32 _sampled = 0u;
        u64 _nonfinite_count = 0u;
        bool _available = false;
        Vector3f _position_min;
        Vector3f _position_max;
        Vector3f _velocity_min;
        Vector3f _velocity_max;
        Vector2f _size_min;
        Vector2f _size_max;
        Vector4f _color_min;
        Vector4f _color_max;
        f32 _age_min = 0.0f;
        f32 _age_max = 0.0f;
        f32 _lifetime_min = 0.0f;
        f32 _lifetime_max = 0.0f;
    };

    // Numeric identities resolve against this instance's pinned description. No Guid/String copies in particle loops.
    struct VfxSimulationEvent
    {
        u32 _binding_index = 0u;
        u32 _emitter_index = ~0u;
        EVfxEventTrigger _trigger = EVfxEventTrigger::kParticleBirth;
        Vector3f _position;
        f64 _time = 0.0;
        u64 _particle_serial = ~u64(0);
        u64 _serial = 0u;
    };

    class AILU_API VfxInstance
    {
    public:
        explicit VfxInstance(Ref<const VfxEffectDesc> description, VfxSimulationConfig config = {});

        bool IsValid() const { return _valid; }
        EVfxInstanceState State() const { return _state; }
        const VfxSimulationDiagnostics &Diagnostics() const { return _diagnostics; }
        f64 SimulationTime() const { return _simulation_time; }

        bool Play();
        bool Pause();
        bool Resume();
        bool StopEmitting();
        void StopAndClear();
        bool Restart();
        bool Advance(f32 delta_time, const Matrix4x4f &emitter_to_world = Matrix4x4f::Identity());
        void SetWindSnapshot(const WindFieldSnapshot &snapshot) { _wind = snapshot; }
        bool Prewarm(f32 duration, const Matrix4x4f &emitter_to_world = Matrix4x4f::Identity());
        void CopySamples(Vector<VfxParticleSample> &out_samples, bool world_space = true) const;
        bool CopySamples(Vector<VfxParticleSample> &out_samples, u32 max_samples, Guid emitter_id, bool world_space = true) const;
        void Observe(VfxParticleObservation &out_observation, Guid emitter_id = Guid::EmptyGuid(), bool world_space = true) const;
        void CopyEmitterDiagnostics(Vector<VfxEmitterDiagnostics> &out_diagnostics) const;
        void CopyTrailSamples(Vector<VfxTrailSample> &out_samples) const;
        bool SetParameter(Guid parameter_id, const VfxParameterValue &value, String &error);
        bool ClearParameter(Guid parameter_id, String &error);
        void CopyParameterValues(Vector<VfxParameterRuntimeValue> &out_values) const;
        void ApplyRendererParameters(Guid emitter_id, VfxRendererDesc &renderer) const;
        void DrainEvents(Vector<VfxSimulationEvent> &out_events);

    private:
        struct Particle
        {
            Vector3f _position;
            Vector3f _velocity;
            Vector2f _base_size;
            Vector4f _base_color;
            f64 _age = 0.0;// Keep lifetime progression stable across the supported step/lifetime range.
            u64 _stable_id = 0u;
            f32 _lifetime = 1.0f;
            f32 _rotation = 0.0f;
        };

        struct TrailState
        {
            HeapVector<VfxTrailPoint, EMemoryTag::kScene> _points;
            u32 _renderer_index = 0u;
            u32 _head = 0u;
            u32 _count = 0u;
            Vector3f _last_position = Vector3f(0.0f);
            f64 _last_sample_time = 0.0;
            f64 _distance = 0.0;
            u64 _dropped_points = 0u;
            bool _has_last_sample = false;
            bool _break_next = true;
        };

        struct EmitterModifiers
        {
            f32 _emission_rate = 1.0f;
            f32 _size = 1.0f;
            Vector4f _color = Vector4f(1.0f);
            Vector3f _birth_velocity = Vector3f(0.0f);
            Vector3f _acceleration = Vector3f(0.0f);
            f32 _intensity = 1.0f;
            bool _emission_enabled = true;
        };

        struct ParameterState
        {
            VfxParameterRuntimeValue _runtime;
            bool _pending_override = false;
        };

        struct ResolvedParameterBinding
        {
            u32 _parameter_index = 0u;
            u32 _emitter_index = 0u;
            EVfxParameterTarget _target = EVfxParameterTarget::kEmissionRateMultiplier;
        };

        struct EmitterState
        {
            HeapVector<Particle, EMemoryTag::kScene> _particles;
            HeapVector<TrailState, EMemoryTag::kScene> _trails;
            EmitterModifiers _modifiers;
            std::array<HeapVector<u32, EMemoryTag::kScene>, 3u> _event_bindings;
            bool _completion_event_sent = false;
            f64 _rate_remainder = 0.0;
            f64 _emission_elapsed = 0.0;
            u64 _spawn_serial = 0;
            u64 _random_seed_base = 0;
            u64 _spawned = 0u;
            u64 _died = 0u;
            u64 _dropped_spawn = 0u;
            u32 _peak_alive = 0u;
            bool _zero_bursts_emitted = false;
            bool _emitting = true;
        };

        bool Validate() const;
        void Step(const Matrix4x4f &emitter_to_world);
        void EmitZeroBursts(const Matrix4x4f &emitter_to_world);
        void SeedTrails(const Matrix4x4f &emitter_to_world);
        void UpdateTrails(u32 emitter_index, f64 sample_time, bool sample_active, const Vector3f &world_position);
        void StepEmitter(u32 emitter_index, f32 delta_time, const Matrix4x4f &emitter_to_world);
        void UpdateParticle(Particle &particle, const VfxEmitterDesc &description, const EmitterModifiers &modifiers, f32 delta_time);
        void Spawn(VfxEmitterDesc const &description, EmitterState &state, u32 count, f32 birth_offset, f32 step_delta_time,
                   const Matrix4x4f &emitter_to_world);
        u32 TotalCapacity() const;
        u32 TotalAlive() const;
        u32 TotalTrailPoints() const;
        void RefreshDiagnostics();
        void CommitParameters();
        void QueueEmitterEvent(u32 emitter_index, EVfxEventTrigger trigger, const Vector3f &position, f64 time, u64 particle_serial);
        void QueueEventBindings(std::span<const u32> bindings, u32 emitter_index, EVfxEventTrigger trigger,
                                const Vector3f &world_position, f64 time, u64 particle_serial);
        void CheckCompletionEvents();
        void RebuildEmitterModifiers();

        Ref<const VfxEffectDesc> _description;
        VfxSimulationConfig _config;
        WindFieldSnapshot _wind;
        Matrix4x4f _emitter_to_world = Matrix4x4f::Identity();
        HeapVector<EmitterState, EMemoryTag::kScene> _emitters;
        HeapVector<ParameterState, EMemoryTag::kScene> _parameters;
        HeapVector<ResolvedParameterBinding, EMemoryTag::kScene> _parameter_bindings;
        bool _parameters_dirty = false;
        bool _initial_boundary_committed = false;
        HeapVector<VfxSimulationEvent, EMemoryTag::kScene> _events;
        HeapVector<u32, EMemoryTag::kScene> _effect_event_bindings;
        u64 _next_event_serial = 0u;
        u32 _events_this_step = 0u;
        const char *_event_error_code = "";
        bool _events_enabled = false;
        bool _effect_completion_event_sent = false;
        VfxSimulationDiagnostics _diagnostics;
        EVfxInstanceState _state = EVfxInstanceState::kStopped;
        EVfxInstanceState _resume_state = EVfxInstanceState::kPlaying;
        f64 _accumulator = 0.0;
        f64 _simulation_time = 0.0;
        u64 _tick = 0;
        bool _valid = false;
    };
}// namespace Ailu
