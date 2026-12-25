#pragma once

#include "Vfx/VfxSimulator.h"
#include "Vfx/VfxCodec.h"
#include "Scene/WindField.h"
#include <mutex>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu
{
    // A range encodes many births without iterating over individual particles on CPU.
    // GPU clamps birth offsets to [0, delta_time] and reserves only available slots.
    struct VfxGpuBirthRange
    {
        u32 _count = 0;
        f32 _first_birth_offset = 0.0f;
        f32 _birth_interval = 0.0f;
    };
    // Resolved typed parameters. Birth/acceleration are sampled at each simulation boundary;
    // size/color/intensity remain output modifiers, never baked into existing particle state.
    struct VfxGpuParameterSnapshot
    {
        f32 _emission_rate = 1.0f, _size = 1.0f, _intensity = 1.0f;
        Vector4f _color = Vector4f(1.0f);
        Vector3f _birth_velocity = Vector3f(0.0f), _acceleration = Vector3f(0.0f);
        bool _emission_enabled = true;
    };
    struct VfxGpuViewTelemetry
    {
        u64 _view_id = 0, _completed_tick = 0, _sample_frame = 0;
        bool _counts_available = false;
        u32 _visible = 0, _args_count = 0;
    };
    struct VfxGpuTelemetry
    {
        Guid _emitter_id = Guid::EmptyGuid();
        u64 _scene_id = 0, _entity_identity = 0, _epoch = 0;
        u64 _asset_revision = 0, _snapshot_revision = 0;
        u64 _compute_shader_revision = 0, _graphics_shader_revision = 0; // Zero means revision unavailable.
        u64 _requested_tick = 0, _scheduled_tick = 0, _submitted_tick = 0, _completed_tick = 0;
        bool _requested_valid = false, _scheduled_valid = false, _submitted_valid = false, _completed_valid = false;
        bool _actual_counts_available = false, _restart_required = false;
        u64 _sample_frame = 0, _submitted_frame = 0, _cpu_upload_bytes = 0;
        f64 _cpu_submit_ms = 0.0;
        u32 _capacity = 0, _alive = 0, _free_count = 0, _spawn_requested = 0, _spawn_accepted = 0, _invalid = 0;
        u32 _visible = 0, _args_count = 0;
        u64 _spawned = 0, _died = 0, _dropped = 0, _logical_bytes = 0;
        // Optional debug sample of managed persistent allocations, not native residency or shared heap capacity.
        bool _allocation_sampled = false, _allocation_coverage_complete = false;
        u64 _allocation_sample_frame = 0, _allocation_sample_logical_bytes = 0;
        u64 _managed_placed_bytes = 0, _managed_committed_bytes = 0;
        u32 _managed_allocation_count = 0, _allocation_buffer_count = 0;
        String _fallback_reason, _last_lifecycle_event;
        Vector<VfxGpuViewTelemetry> _views;
    };

    // One mailbox per immutable emitter generation. A callback can never publish into a new
    // generation. Update merges separate schedule/submission/completion fields under one lock.
    class VfxGpuTelemetryMailbox final
    {
    public:
        VfxGpuTelemetry Read() const
        {
            std::lock_guard lock(_mutex);
            return _value;
        }
        void Publish(const VfxGpuTelemetry &value)
        {
            std::lock_guard lock(_mutex);
            _value = value;
        }
        template<class Fn>
        void Update(Fn &&fn)
        {
            std::lock_guard lock(_mutex);
            fn(_value);
        }
    private:
        mutable std::mutex _mutex;
        VfxGpuTelemetry _value;
    };

    struct VfxGpuTickPlan
    {
        u64 _tick = 0;
        f32 _delta_time = 0.0f;
        Matrix4x4f _emitter_to_world = Matrix4x4f::Identity();
        u64 _requested = 0;
        VfxGpuParameterSnapshot _parameters;
        WindFieldSnapshot _wind; // Immutable Scene sample at scheduling boundary.
        Vector<VfxGpuBirthRange> _birth_ranges;
    };
    struct VfxGpuEmitterPlan
    {
        u64 _entity_identity = 0, _epoch = 0, _seed = 0;
        VfxEmitterDesc _description;
        Vector<VfxGpuTickPlan> _ticks;
        bool _visible = true, _draining = false, _has_parameters = false;
        u64 _scheduled_tick = 0, _asset_revision = 0, _snapshot_revision = 0;
        VfxGpuParameterSnapshot _parameters;
        Matrix4x4f _emitter_to_world = Matrix4x4f::Identity();
        Vector3f _lossy_scale = Vector3f(1.0f);
    };

    // Device-neutral emission timeline; owns no particles, no GPU handles and no estimate of GPU alive counts.
    class VfxGpuTimeline
    {
    public:
        explicit VfxGpuTimeline(const VfxEffectDesc &description, VfxSimulationConfig config)
            : _description(description), _config(config), _emitters(description._emitters.size())
        {
            for (const auto &parameter: _description._parameters)
            {
                ParameterState state;
                state._runtime._parameter_id = parameter._id;
                state._runtime._value = state._runtime._pending_value = parameter._default_value;
                _parameters.push_back(std::move(state));
            }
            RebuildModifiers();
        }

        static constexpr u32 kMaxPendingTicks = 256u;
        bool SetParameter(Guid id, const VfxParameterValue &value, String &error)
        {
            for (size_t index = 0; index < _parameters.size(); ++index)
                if (_parameters[index]._runtime._parameter_id == id)
                {
                    VfxCodecResult validation;
                    if (!ValidateVfxParameterValue(_description._parameters[index], value, &validation))
                    {
                        error = validation._error_code;
                        return false;
                    }
                    auto &state = _parameters[index];
                    state._runtime._pending_value = value;
                    state._runtime._has_pending = true;
                    state._pending_override = true;
                    error.clear();
                    return true;
                }
            error = "parameter_not_found";
            return false;
        }
        bool ClearParameter(Guid id, String &error)
        {
            for (size_t index = 0; index < _parameters.size(); ++index)
                if (_parameters[index]._runtime._parameter_id == id)
                {
                    auto &state = _parameters[index];
                    state._runtime._pending_value = _description._parameters[index]._default_value;
                    state._runtime._has_pending = true;
                    state._pending_override = false;
                    error.clear();
                    return true;
                }
            error = "parameter_not_found";
            return false;
        }
        void CopyParameterValues(Vector<VfxParameterRuntimeValue> &values) const
        {
            values.clear();
            for (const auto &state: _parameters)
                values.push_back(state._runtime);
        }
        const VfxGpuParameterSnapshot &Parameters(size_t emitter_index) const { return _emitters[emitter_index]._modifiers; }
        u64 DrainTick() const { return _drain_tick; }
        bool IsDraining() const
        {
            return _state == EVfxInstanceState::kDraining ||
                   (_state == EVfxInstanceState::kPaused && _resume_state == EVfxInstanceState::kDraining);
        }
        void ConfirmDrained()
        {
            // Caller verifies current-generation completed alive == 0 at/after DrainTick for every enabled emitter.
            if (_state == EVfxInstanceState::kDraining)
                _state = EVfxInstanceState::kFinished;
        }
        size_t PendingTickCount() const
        {
            size_t maximum = 0;
            for (const auto &emitter: _emitters)
                maximum = std::max(maximum, emitter._pending.size());
            return maximum;
        }

        bool IsValid() const
        {
            if (!std::isfinite(_config._fixed_step) || _config._fixed_step <= 0.0f ||
                !std::isfinite(_config._max_frame_delta) || _config._max_frame_delta <= 0.0f ||
                _config._max_steps_per_advance == 0 || _config._max_spawn_per_emitter_step == 0)
                return false;
            for (const auto &desc: _description._emitters)
            {
                if (!std::isfinite(desc._start_delay) || desc._start_delay < 0.0f ||
                    !std::isfinite(desc._duration) || desc._duration <= 0.0f ||
                    !std::isfinite(desc._emission._rate) || desc._emission._rate < 0.0f || desc._emission._rate > 1000000.0f ||
                    !std::isfinite(desc._initialize._lifetime._max) || desc._initialize._lifetime._max <= 0.0f)
                    return false;
                if (desc._loop && _config._fixed_step / (static_cast<f64>(desc._start_delay) + desc._duration) > 4094.0)
                    return false;
            }
            return true;
        }
        bool Play()
        {
            if (!IsValid())
                return false;
            if (_state == EVfxInstanceState::kPaused)
                return Resume();
            if (_state == EVfxInstanceState::kPlaying || _state == EVfxInstanceState::kDraining)
                return true;
            const bool enabled = std::any_of(_description._emitters.begin(), _description._emitters.end(),
                [](const auto &emitter) { return emitter._enabled; });
            _state = enabled ? EVfxInstanceState::kPlaying : EVfxInstanceState::kFinished;
            _initial_boundary_pending = enabled;
            return true;
        }
        bool Pause()
        {
            if (_state != EVfxInstanceState::kPlaying && _state != EVfxInstanceState::kDraining)
                return false;
            _resume_state = _state;
            _state = EVfxInstanceState::kPaused;
            return true;
        }
        bool Resume()
        {
            if (_state != EVfxInstanceState::kPaused)
                return false;
            _state = _resume_state;
            return true;
        }
        bool StopEmitting()
        {
            if (_state == EVfxInstanceState::kStopped || _state == EVfxInstanceState::kFinished)
                return false;
            _initial_boundary_pending = false;
            _drain_tick = _tick;
            if (_state == EVfxInstanceState::kPaused)
                _resume_state = EVfxInstanceState::kDraining;
            else
                _state = EVfxInstanceState::kDraining;
            return true;
        }
        void Clear()
        {
            _emitters = Vector<EmitterTimeline>(_description._emitters.size());
            _state = _resume_state = EVfxInstanceState::kStopped;
            _initial_boundary_pending = false;
            _elapsed = _accumulator = 0.0;
            _tick = _drain_tick = 0;
            RebuildModifiers();
        }
        EVfxInstanceState State() const { return _state; }
        f64 Elapsed() const { return _elapsed; }
        u64 Tick() const { return _tick; }
        const VfxEffectDesc &Description() const { return _description; }

        bool Advance(f32 dt, const Matrix4x4f &matrix, const WindFieldSnapshot &wind = {})
        {
            if (!IsValid() || !std::isfinite(dt) || dt < 0.0f)
                return false;
            for (u32 row = 0; row < 4; ++row)
                for (u32 col = 0; col < 4; ++col)
                    if (!std::isfinite(matrix[row][col]) || std::abs(matrix[row][col]) > 1e12f)
                        return false;
            if (_state != EVfxInstanceState::kPlaying && _state != EVfxInstanceState::kDraining)
                return true;
            if (PendingTickCount() + _config._max_steps_per_advance + 1u > kMaxPendingTicks)
                return false;
            if (_initial_boundary_pending && _state == EVfxInstanceState::kPlaying)
            {
                CommitParameters();
                for (size_t i = 0; i < _emitters.size(); ++i)
                {
                    const auto &desc = _description._emitters[i];
                    if (!desc._enabled || desc._start_delay != 0.0f)
                        continue;
                    VfxGpuTickPlan plan;
                    plan._emitter_to_world = matrix;
                    plan._wind = wind;
                    plan._parameters = _emitters[i]._modifiers;
                    for (const auto &burst: desc._emission._bursts)
                        if (burst._time == 0.0f && plan._parameters._emission_enabled)
                            AddRange(plan, burst._count, 0.0, 0.0);
                    _emitters[i]._zero_bursts_emitted = true;
                    if (plan._requested)
                        _emitters[i]._pending.push_back(std::move(plan));
                }
                _initial_boundary_pending = false;
            }
            if (dt == 0.0f)
                return true;
            _accumulator += std::min<f64>(dt, _config._max_frame_delta);
            u32 steps = 0;
            while (_accumulator + 1e-12 >= _config._fixed_step && steps++ < _config._max_steps_per_advance)
            {
                CommitParameters();
                ++_tick;
                const f64 next = _elapsed + _config._fixed_step;
                for (size_t i = 0; i < _emitters.size(); ++i)
                {
                    if (!_description._emitters[i]._enabled)
                        continue;
                    VfxGpuTickPlan plan;
                    plan._tick = _tick;
                    plan._delta_time = _config._fixed_step;
                    plan._emitter_to_world = matrix;
                    plan._wind = wind;
                    plan._parameters = _emitters[i]._modifiers;
                    if (_state == EVfxInstanceState::kPlaying)
                        PlanEmission(_description._emitters[i], _emitters[i], _elapsed, next, plan);
                    _emitters[i]._pending.push_back(std::move(plan));
                }
                _elapsed = next;
                _accumulator -= _config._fixed_step;
                if (_state == EVfxInstanceState::kPlaying)
                {
                    bool emitting = false;
                    for (const auto &desc: _description._emitters)
                        emitting |= desc._enabled && (desc._loop || _elapsed < static_cast<f64>(desc._start_delay) + desc._duration);
                    if (!emitting)
                    {
                        _state = EVfxInstanceState::kDraining;
                        _drain_tick = _tick;
                    }
                }

            }
            if (_accumulator >= _config._fixed_step)
                _accumulator = std::fmod(_accumulator, static_cast<f64>(_config._fixed_step));
            return true;
        }

        Vector<VfxGpuTickPlan> Consume(size_t index)
        {
            Vector<VfxGpuTickPlan> result;
            if (index < _emitters.size())
                result.swap(_emitters[index]._pending);
            return result;
        }

    private:
        struct EmitterTimeline
        {
            f64 _rate_remainder = 0.0;
            bool _zero_bursts_emitted = false;
            VfxGpuParameterSnapshot _modifiers;
            Vector<VfxGpuTickPlan> _pending;
        };
        struct ParameterState
        {
            VfxParameterRuntimeValue _runtime;
            bool _pending_override = false;
        };
        void CommitParameters()
        {
            bool changed = false;
            for (auto &state: _parameters)
                if (state._runtime._has_pending)
                {
                    state._runtime._value = state._runtime._pending_value;
                    state._runtime._overridden = state._pending_override;
                    state._runtime._has_pending = false;
                    changed = true;
                }
            if (changed)
                RebuildModifiers();
        }
        void RebuildModifiers()
        {
            for (auto &emitter: _emitters)
                emitter._modifiers = {};
            for (size_t p = 0; p < _parameters.size(); ++p)
            {
                const auto &value = _parameters[p]._runtime._value;
                for (const auto &binding: _description._parameters[p]._bindings)
                    for (size_t e = 0; e < _emitters.size(); ++e)
                        if (_description._emitters[e]._id == binding._emitter_id)
                        {
                            auto &modifiers = _emitters[e]._modifiers;
                            switch (binding._target)
                            {
                                case EVfxParameterTarget::kEmissionRateMultiplier: modifiers._emission_rate = value._value.x; break;
                                case EVfxParameterTarget::kSizeMultiplier: modifiers._size = value._value.x; break;
                                case EVfxParameterTarget::kColorMultiplier: modifiers._color = value._value; break;
                                case EVfxParameterTarget::kBirthVelocity:
                                    modifiers._birth_velocity = Vector3f(value._value.x, value._value.y, value._value.z);
                                    break;
                                case EVfxParameterTarget::kAcceleration:
                                    modifiers._acceleration = Vector3f(value._value.x, value._value.y, value._value.z);
                                    break;
                                case EVfxParameterTarget::kEmissionEnabled: modifiers._emission_enabled = value._bool_value; break;
                                case EVfxParameterTarget::kRendererIntensity: modifiers._intensity = value._value.x; break;
                            }
                        }
            }
        }
        void AddRange(VfxGpuTickPlan &plan, u64 count, f64 first, f64 interval) const
        {
            const u64 budget = std::min<u32>(_config._max_spawn_per_emitter_step, 4096u);
            const u64 remaining = budget - std::min(budget, plan._requested);
            plan._requested += count;
            const auto kept = static_cast<u32>(std::min(count, remaining));
            if (kept)
                plan._birth_ranges.push_back({kept, static_cast<f32>(std::max(0.0, first)), static_cast<f32>(interval)});
        }
        void PlanEmission(const VfxEmitterDesc &desc, EmitterTimeline &state, f64 start, f64 end, VfxGpuTickPlan &plan)
        {
            const f64 cycle_length = static_cast<f64>(desc._start_delay) + desc._duration;
            const u64 first = desc._loop ? static_cast<u64>(std::floor(start / cycle_length)) : 0;
            const u64 last = desc._loop ? static_cast<u64>(std::floor(end / cycle_length)) : 0;
            if (last - first > 4096)
                return;
            const bool zero_bursts_already_emitted = state._zero_bursts_emitted;
            for (u64 cycle = first; cycle <= last; ++cycle)
            {
                const f64 active_start = cycle * cycle_length + desc._start_delay;
                const f64 segment_start = std::max(start, active_start);
                const f64 segment_end = std::min(end, active_start + desc._duration);
                if (segment_end <= segment_start)
                    continue;
                const f64 rate = state._modifiers._emission_enabled ? static_cast<f64>(desc._emission._rate) * state._modifiers._emission_rate : 0.0;
                const f64 old_remainder = state._rate_remainder;
                const f64 requested = old_remainder + rate * (segment_end - segment_start);
                const auto rate_count = static_cast<u64>(std::floor(requested + 1e-10));
                if (rate_count)
                    AddRange(plan, rate_count, segment_start - start + std::clamp((1.0 - old_remainder) / std::max(rate, 1e-12),
                                                                                0.0, segment_end - segment_start), 1.0 / std::max(rate, 1e-12));
                state._rate_remainder = requested - rate_count;
                for (const auto &burst: desc._emission._bursts)
                {
                    const bool zero = cycle == 0 && burst._time == 0.0f;
                    const f64 event = active_start + burst._time;
                    constexpr f64 kTolerance = 1e-7;
                    if ((event >= start - kTolerance && event < end - kTolerance) || (zero && _tick == 1u))
                    {
                        if (zero && zero_bursts_already_emitted)
                            continue;
                        if (state._modifiers._emission_enabled)
                            AddRange(plan, burst._count, event - start, 0.0);
                        if (zero)
                            state._zero_bursts_emitted = true;
                    }
                }
            }
        }

        VfxEffectDesc _description;
        VfxSimulationConfig _config;
        Vector<EmitterTimeline> _emitters;
        Vector<ParameterState> _parameters;
        EVfxInstanceState _state = EVfxInstanceState::kStopped, _resume_state = EVfxInstanceState::kStopped;
        bool _initial_boundary_pending = false;
        f64 _elapsed = 0.0, _accumulator = 0.0;
        u64 _tick = 0, _drain_tick = 0;
    };
}
