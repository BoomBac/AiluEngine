#pragma once

#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/ALMath.hpp"
#include "Vfx/VfxTypes.h"

namespace Ailu
{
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
        u64 _invalid_inputs = 0;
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
        bool Prewarm(f32 duration, const Matrix4x4f &emitter_to_world = Matrix4x4f::Identity());
        void CopySamples(Vector<VfxParticleSample> &out_samples, bool world_space = true) const;
        bool CopySamples(Vector<VfxParticleSample> &out_samples, u32 max_samples, Guid emitter_id, bool world_space = true) const;
        void Observe(VfxParticleObservation &out_observation, Guid emitter_id = Guid::EmptyGuid(), bool world_space = true) const;
        void CopyEmitterDiagnostics(Vector<VfxEmitterDiagnostics> &out_diagnostics) const;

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

        struct EmitterState
        {
            HeapVector<Particle, EMemoryTag::kScene> _particles;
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
        void StepEmitter(u32 emitter_index, f32 delta_time, const Matrix4x4f &emitter_to_world);
        void UpdateParticle(Particle &particle, const VfxEmitterDesc &description, f32 delta_time);
        void Spawn(VfxEmitterDesc const &description, EmitterState &state, u32 count, f32 birth_offset, f32 step_delta_time,
                   const Matrix4x4f &emitter_to_world);
        u32 TotalCapacity() const;
        u32 TotalAlive() const;
        void RefreshDiagnostics();

        Ref<const VfxEffectDesc> _description;
        VfxSimulationConfig _config;
        Matrix4x4f _emitter_to_world = Matrix4x4f::Identity();
        HeapVector<EmitterState, EMemoryTag::kScene> _emitters;
        VfxSimulationDiagnostics _diagnostics;
        EVfxInstanceState _state = EVfxInstanceState::kStopped;
        EVfxInstanceState _resume_state = EVfxInstanceState::kPlaying;
        f64 _accumulator = 0.0;
        f64 _simulation_time = 0.0;
        u64 _tick = 0;
        bool _valid = false;
    };
}// namespace Ailu
