#include "Vfx/VfxSimulator.h"

#include <queue>
#include "Vfx/VfxCodec.h"

#include "Framework/Math/MathConstants.h"
#include "Framework/Math/TransformMath.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu
{
    namespace
    {
        constexpr u32 kMaxCycleIntervalsPerStep = 4096;
        bool IsFinite(f32 value) { return std::isfinite(value); }
        f32 Clamp01(f32 value) { return std::clamp(value, 0.0f, 1.0f); }

        f32 Length(const Vector3f &value) { return std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z); }

        Vector3f Normalize(const Vector3f &value, const Vector3f &fallback = Vector3f(0.0f, 1.0f, 0.0f))
        {
            const f32 length = Length(value);
            return length > 1e-8f ? value * (1.0f / length) : fallback;
        }

        u64 Mix(u64 value)
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31);
        }

        u64 EmitterSeedBase(u64 effect_seed, const Guid &emitter_id)
        {
            u64 hash = 14695981039346656037ull ^ effect_seed;
            for (const unsigned char character: emitter_id.ToString())
            {
                hash ^= character;
                hash *= 1099511628211ull;
            }
            return hash;
        }

        f32 Random01(u64 seed, u64 lane) { return static_cast<f32>((Mix(seed + lane * 0x9e3779b97f4a7c15ull) >> 40) & 0xffffffu) / 16777216.0f; }

        f32 Sample(const VfxScalar &range, u64 seed, u64 lane) { return range._min + (range._max - range._min) * Random01(seed, lane); }

        f32 CurveValue(const VfxCurve &curve, f32 time)
        {
            if (curve._keys.empty()) return 1.0f;
            if (time <= curve._keys.front()._time) return curve._keys.front()._value;
            for (size_t index = 1; index < curve._keys.size(); ++index)
            {
                const VfxCurveKey &left = curve._keys[index - 1];
                const VfxCurveKey &right = curve._keys[index];
                if (time <= right._time)
                {
                    const f32 width = right._time - left._time;
                    const f32 amount = width > 0.0f ? (time - left._time) / width : 0.0f;
                    return left._value + (right._value - left._value) * amount;
                }
            }
            return curve._keys.back()._value;
        }

        Vector4f GradientValue(const VfxGradient &gradient, f32 time)
        {
            if (gradient._keys.empty()) return Vector4f(1.0f, 1.0f, 1.0f, 1.0f);
            if (time <= gradient._keys.front()._time) return gradient._keys.front()._color;
            for (size_t index = 1; index < gradient._keys.size(); ++index)
            {
                const VfxColorKey &left = gradient._keys[index - 1];
                const VfxColorKey &right = gradient._keys[index];
                if (time <= right._time)
                {
                    const f32 width = right._time - left._time;
                    const f32 amount = width > 0.0f ? (time - left._time) / width : 0.0f;
                    Vector4f result = left._color + (right._color - left._color) * amount;
                    result.w = Clamp01(result.w);
                    return result;
                }
            }
            Vector4f result = gradient._keys.back()._color;
            result.w = Clamp01(result.w);
            return result;
        }

        Vector3f TransformPosition(const Matrix4x4f &matrix, const Vector3f &value) { return Math::TransformCoord(matrix, value); }

        Vector3f TransformDirection(const Matrix4x4f &matrix, const Vector3f &value) { return Math::TransformNormal(matrix, value); }

        bool IsFiniteTransform(const Matrix4x4f &matrix)
        {
            for (u32 row = 0; row < 4; ++row)
                for (u32 column = 0; column < 4; ++column)
                    if (!IsFinite(matrix[row][column]) || std::abs(matrix[row][column]) > 1e12f) return false;
            return matrix[0][3] == 0.0f && matrix[1][3] == 0.0f && matrix[2][3] == 0.0f && matrix[3][3] == 1.0f;
        }
    }// namespace

    f32 EvaluateVfxCurve(const VfxCurve &curve, f32 time) { return CurveValue(curve, time); }
    Vector4f EvaluateVfxGradient(const VfxGradient &gradient, f32 time) { return GradientValue(gradient, time); }

    VfxInstance::VfxInstance(Ref<const VfxEffectDesc> description, VfxSimulationConfig config) : _description(std::move(description)), _config(config)
    {
        _valid = Validate();
        if (!_valid)
        {
            VfxCodecResult result;
            if (_description && !ValidateVfxEffect(*_description, &result) && !result._diagnostics.empty())
            {
                _diagnostics._last_error_code = result._diagnostics.front()._code;
                _diagnostics._last_error_path = result._diagnostics.front()._path;
            }
            else
            {
                _diagnostics._last_error_code = "invalid_vfx_config";
                _diagnostics._last_error_path = "config";
            }
            return;
        }
        _emitters.resize(_description->_emitters.size());
        for (size_t index = 0; index < _emitters.size(); ++index)
        {
            _emitters[index]._random_seed_base = EmitterSeedBase(_description->_seed, _description->_emitters[index]._id);
            const auto &description = _description->_emitters[index];
            if (description._enabled)
            {
                auto &state = _emitters[index];
                state._particles.reserve(description._capacity);
                const size_t trail_count = std::count_if(description._renderers.begin(), description._renderers.end(),
                                                        [](const auto &renderer) { return renderer._type == EVfxRendererType::kTrail; });
                state._trails.reserve(trail_count);
                for (u32 renderer_index = 0u; renderer_index < description._renderers.size(); ++renderer_index)
                {
                    const auto &renderer = description._renderers[renderer_index];
                    if (renderer._type != EVfxRendererType::kTrail)
                        continue;
                    TrailState trail;
                    trail._renderer_index = renderer_index;
                    trail._points.resize(renderer._trail._max_points);
                    state._trails.push_back(std::move(trail));
                }
            }
        }
        _parameters.resize(_description->_parameters.size());
        size_t binding_count = 0u;
        for (const auto &parameter: _description->_parameters)
            binding_count += parameter._bindings.size();
        _parameter_bindings.reserve(binding_count);
        for (u32 parameter_index = 0u; parameter_index < _parameters.size(); ++parameter_index)
        {
            const auto &description = _description->_parameters[parameter_index];
            auto &state = _parameters[parameter_index]._runtime;
            state._parameter_id = description._id;
            state._value = state._pending_value = description._default_value;
            for (const auto &binding: description._bindings)
            {
                const auto emitter = std::find_if(_description->_emitters.begin(), _description->_emitters.end(),
                                                   [&](const auto &candidate) { return candidate._id == binding._emitter_id; });
                const u32 emitter_index = static_cast<u32>(std::distance(_description->_emitters.begin(), emitter));
                _parameter_bindings.push_back({parameter_index, emitter_index, binding._target});
            }
        }
        if (!_description->_events.empty())
        {
            _events.reserve(_config._max_pending_events);
            _effect_event_bindings.reserve(_description->_events.size());
            for (u32 index = 0u; index < _description->_events.size(); ++index)
            {
                const auto &binding = _description->_events[index];
                if (binding._trigger == EVfxEventTrigger::kEffectComplete)
                    _effect_event_bindings.push_back(index);
                else if (binding._trigger != EVfxEventTrigger::kGameplay)
                {
                    const auto emitter = std::find_if(_description->_emitters.begin(), _description->_emitters.end(),
                            [&](const auto &entry) { return entry._id == binding._source_emitter_id; });
                    const auto emitter_index = static_cast<u32>(std::distance(_description->_emitters.begin(), emitter));
                    _emitters[emitter_index]._event_bindings[static_cast<u32>(binding._trigger)].push_back(index);
                }
            }
        }
        RebuildEmitterModifiers();
        RefreshDiagnostics();
    }

    void VfxInstance::DrainEvents(Vector<VfxSimulationEvent> &out_events)
    {
        out_events.clear();
        out_events.reserve(_events.size());
        for (const auto &event: _events)
            out_events.push_back(event);
        _events.clear();
    }

    void VfxInstance::QueueEventBindings(std::span<const u32> bindings, u32 emitter_index, EVfxEventTrigger trigger,
                                         const Vector3f &world_position, f64 time, u64 particle_serial)
    {
        if (!_events_enabled || bindings.empty())
            return;
        _diagnostics._event_requests += bindings.size();
        const bool valid_position = IsFinite(world_position.x) && IsFinite(world_position.y) && IsFinite(world_position.z) && IsFinite(time);
        for (const u32 binding_index: bindings)
        {
            const u64 serial = _next_event_serial++;
            if (!valid_position || _events_this_step >= _config._max_events_per_step || _events.size() >= _config._max_pending_events)
            {
                ++_diagnostics._dropped_events;
                _event_error_code = !valid_position ? "invalid_event_position" :
                                    _events_this_step >= _config._max_events_per_step ? "event_step_budget_exceeded" : "event_queue_budget_exceeded";
                continue;
            }
            _events.push_back({binding_index, emitter_index, trigger, world_position, time, particle_serial, serial});
            ++_events_this_step;
            ++_diagnostics._events_generated;
        }
    }

    void VfxInstance::QueueEmitterEvent(u32 emitter_index, EVfxEventTrigger trigger, const Vector3f &position, f64 time, u64 particle_serial)
    {
        const auto &bindings = _emitters[emitter_index]._event_bindings[static_cast<u32>(trigger)];
        if (!_events_enabled || bindings.empty())
            return;
        const Vector3f world_position = _description->_emitters[emitter_index]._space == EVfxSimulationSpace::kLocal ?
                                               TransformPosition(_emitter_to_world, position) : position;
        QueueEventBindings({bindings.data(), bindings.size()}, emitter_index, trigger, world_position, time, particle_serial);
    }

    void VfxInstance::CheckCompletionEvents()
    {
        if (!_events_enabled || _description->_events.empty())
            return;
        const Vector3f origin = TransformPosition(_emitter_to_world, Vector3f(0.0f));
        for (u32 index = 0u; index < _emitters.size(); ++index)
        {
            auto &state = _emitters[index];
            const auto &description = _description->_emitters[index];
            const bool trails_empty = std::all_of(state._trails.begin(), state._trails.end(), [](const auto &trail) { return trail._count == 0u; });
            if (description._enabled && !description._loop && !state._emitting && state._particles.empty() && trails_empty &&
                !state._completion_event_sent)
            {
                state._completion_event_sent = true;
                const auto &bindings = state._event_bindings[static_cast<u32>(EVfxEventTrigger::kEmitterComplete)];
                QueueEventBindings({bindings.data(), bindings.size()}, index, EVfxEventTrigger::kEmitterComplete, origin, _simulation_time, ~u64(0));
            }
        }
        if (_state == EVfxInstanceState::kFinished && !_effect_completion_event_sent)
        {
            _effect_completion_event_sent = true;
            QueueEventBindings({_effect_event_bindings.data(), _effect_event_bindings.size()}, ~0u, EVfxEventTrigger::kEffectComplete,
                               origin, _simulation_time, ~u64(0));
        }
    }

    bool VfxInstance::SetParameter(Guid parameter_id, const VfxParameterValue &value, String &error)
    {
        error.clear();
        if (!_valid)
        {
            error = "vfx_instance_unavailable";
            return false;
        }
        for (u32 index = 0u; index < _parameters.size(); ++index)
        {
            if (_parameters[index]._runtime._parameter_id != parameter_id)
                continue;
            VfxCodecResult validation;
            if (!ValidateVfxParameterValue(_description->_parameters[index], value, &validation))
            {
                error = validation._error_code;
                return false;
            }
            auto &state = _parameters[index];
            state._runtime._pending_value = value;
            state._runtime._has_pending = true;
            state._pending_override = true;
            _parameters_dirty = true;
            return true;
        }
        error = "parameter_not_found";
        return false;
    }

    bool VfxInstance::ClearParameter(Guid parameter_id, String &error)
    {
        error.clear();
        if (!_valid)
        {
            error = "vfx_instance_unavailable";
            return false;
        }
        for (u32 index = 0u; index < _parameters.size(); ++index)
        {
            if (_parameters[index]._runtime._parameter_id != parameter_id)
                continue;
            auto &state = _parameters[index];
            state._runtime._pending_value = _description->_parameters[index]._default_value;
            state._runtime._has_pending = true;
            state._pending_override = false;
            _parameters_dirty = true;
            return true;
        }
        error = "parameter_not_found";
        return false;
    }

    void VfxInstance::CopyParameterValues(Vector<VfxParameterRuntimeValue> &out_values) const
    {
        out_values.clear();
        out_values.reserve(_parameters.size());
        for (const auto &state: _parameters)
            out_values.push_back(state._runtime);
    }

    void VfxInstance::CommitParameters()
    {
        if (!_parameters_dirty)
            return;
        for (auto &state: _parameters)
        {
            if (!state._runtime._has_pending)
                continue;
            state._runtime._value = state._runtime._pending_value;
            state._runtime._overridden = state._pending_override;
            state._runtime._has_pending = false;
        }
        _parameters_dirty = false;
        RebuildEmitterModifiers();
    }

    void VfxInstance::RebuildEmitterModifiers()
    {
        for (auto &emitter: _emitters)
            emitter._modifiers = {};
        for (const auto &binding: _parameter_bindings)
        {
            const auto &value = _parameters[binding._parameter_index]._runtime._value;
            auto &modifiers = _emitters[binding._emitter_index]._modifiers;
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

    void VfxInstance::ApplyRendererParameters(Guid emitter_id, VfxRendererDesc &renderer) const
    {
        if (renderer._type != EVfxRendererType::kTrail)
            return;
        for (u32 index = 0u; index < _emitters.size(); ++index)
        {
            if (_description->_emitters[index]._id != emitter_id)
                continue;
            const auto &modifiers = _emitters[index]._modifiers;
            renderer._trail._width *= modifiers._size;
            for (auto &key: renderer._trail._color_over_age._keys)
            {
                key._color.x *= modifiers._color.x * modifiers._intensity;
                key._color.y *= modifiers._color.y * modifiers._intensity;
                key._color.z *= modifiers._color.z * modifiers._intensity;
                key._color.w = Clamp01(key._color.w * modifiers._color.w);
            }
            return;
        }
    }

    bool VfxInstance::Validate() const
    {
        if (!_description || _description->_emitters.size() > _config._max_emitters || !_config._max_steps_per_advance ||
            _config._max_steps_per_advance > 4096 || !_config._max_spawn_per_emitter_step || !_config._max_particles_per_emitter ||
            !_config._max_particles_per_effect || !_config._max_prewarm_steps || !IsFinite(_config._fixed_step) || _config._fixed_step < 1e-6f ||
            _config._fixed_step > 0.25f || !IsFinite(_config._max_frame_delta) || _config._max_frame_delta < _config._fixed_step ||
            _config._max_frame_delta > 60.0f)
            return false;
        if (_config._max_steps_per_advance > 4096 || _config._max_spawn_per_emitter_step > 65536 || _config._max_prewarm_steps > 65536) return false;
        if (!ValidateVfxEffect(*_description)) return false;
        if (!_config._max_events_per_step || _config._max_events_per_step > 4096u ||
            !_config._max_pending_events || _config._max_pending_events > 4096u)
            return false;
        if (_config._max_trail_points_per_effect == 0u || _config._max_trail_points_per_effect > 65536u)
            return false;
        u64 capacity = 0;
        u64 trail_capacity = 0u;
        for (const VfxEmitterDesc &emitter: _description->_emitters)
        {
            if (!emitter._enabled) continue;
            if (emitter._backend != EVfxBackend::kCpu || emitter._capacity > _config._max_particles_per_emitter) return false;
            if (emitter._loop && _config._fixed_step / (emitter._start_delay + emitter._duration) > kMaxCycleIntervalsPerStep - 2) return false;
            capacity += emitter._capacity;
            if (capacity > _config._max_particles_per_effect) return false;
            for (const auto &renderer: emitter._renderers)
            {
                if (renderer._type != EVfxRendererType::kTrail)
                    continue;
                trail_capacity += renderer._trail._max_points;
                if (trail_capacity > _config._max_trail_points_per_effect)
                    return false;
            }
        }
        return true;
    }

    bool VfxInstance::Play()
    {
        if (!_valid) return false;
        if (_state == EVfxInstanceState::kPlaying || _state == EVfxInstanceState::kDraining) return true;
        if (_state == EVfxInstanceState::kPaused) return Resume();
        if (_state == EVfxInstanceState::kFinished) StopAndClear();
        for (EmitterState &emitter: _emitters) emitter._emitting = true;
        const bool has_enabled_emitter =
                std::any_of(_description->_emitters.begin(), _description->_emitters.end(), [](const VfxEmitterDesc &emitter) { return emitter._enabled; });
        _state = has_enabled_emitter ? EVfxInstanceState::kPlaying : EVfxInstanceState::kFinished;
        _events_enabled = true;
        return true;
    }

    bool VfxInstance::Pause()
    {
        if (_state != EVfxInstanceState::kPlaying && _state != EVfxInstanceState::kDraining) return false;
        _resume_state = _state;
        _state = EVfxInstanceState::kPaused;
        return true;
    }

    bool VfxInstance::Resume()
    {
        if (_state != EVfxInstanceState::kPaused) return false;
        _state = _resume_state;
        return true;
    }

    bool VfxInstance::StopEmitting()
    {
        if (!_valid || _state == EVfxInstanceState::kStopped || _state == EVfxInstanceState::kFinished) return false;
        _events_enabled = false;
        _events.clear();
        for (EmitterState &emitter: _emitters) emitter._emitting = false;
        if (_state == EVfxInstanceState::kPaused) _resume_state = EVfxInstanceState::kDraining;
        else
            _state = TotalAlive() || TotalTrailPoints() ? EVfxInstanceState::kDraining : EVfxInstanceState::kFinished;
        return true;
    }

    void VfxInstance::StopAndClear()
    {
        for (EmitterState &emitter: _emitters)
        {
            emitter._particles.clear();
            for (auto &trail: emitter._trails)
            {
                trail._head = trail._count = 0u;
                trail._last_position = Vector3f(0.0f);
                trail._last_sample_time = trail._distance = 0.0;
                trail._dropped_points = 0u;
                trail._has_last_sample = false;
                trail._break_next = true;
            }
            emitter._rate_remainder = 0.0;
            emitter._emission_elapsed = 0.0;
            emitter._spawn_serial = 0;
            emitter._spawned = emitter._died = emitter._dropped_spawn = 0u;
            emitter._peak_alive = 0u;
            emitter._zero_bursts_emitted = false;
            emitter._emitting = false;
            emitter._completion_event_sent = false;
        }
        _events_enabled = false;
        _events.clear();
        _next_event_serial = 0u;
        _events_this_step = 0u;
        _event_error_code = "";
        _effect_completion_event_sent = false;
        _initial_boundary_committed = false;
        _accumulator = _simulation_time = 0.0;
        _tick = 0;
        _diagnostics = {};
        _state = EVfxInstanceState::kStopped;
        RefreshDiagnostics();
    }

    bool VfxInstance::Restart()
    {
        if (!_valid) return false;
        StopAndClear();
        return Play();
    }

    bool VfxInstance::Advance(f32 delta_time, const Matrix4x4f &emitter_to_world)
    {
        if (!_valid)
        {
            ++_diagnostics._invalid_inputs;
            _diagnostics._last_error_code = "invalid_vfx_description_or_config";
            _diagnostics._last_error_path = "description";
            return false;
        }
        if (!IsFinite(delta_time) || delta_time < 0.0f)
        {
            ++_diagnostics._invalid_inputs;
            _diagnostics._last_error_code = "invalid_delta_time";
            _diagnostics._last_error_path = "delta_time";
            return false;
        }
        if (!IsFiniteTransform(emitter_to_world))
        {
            ++_diagnostics._invalid_inputs;
            _diagnostics._last_error_code = "invalid_transform";
            _diagnostics._last_error_path = "emitter_to_world";
            return false;
        }
        _emitter_to_world = emitter_to_world;
        if ((_state == EVfxInstanceState::kPlaying || _state == EVfxInstanceState::kFinished) && !_initial_boundary_committed && _events_enabled)
        {
            CommitParameters();
            _events_this_step = 0u;
            _initial_boundary_committed = true;
            if (_state == EVfxInstanceState::kPlaying)
            {
                SeedTrails(emitter_to_world);
                EmitZeroBursts(emitter_to_world);
            }
            CheckCompletionEvents();
            RefreshDiagnostics();
        }
        if (_state == EVfxInstanceState::kPaused || _state == EVfxInstanceState::kStopped || _state == EVfxInstanceState::kFinished || delta_time == 0.0f)
            return true;
        const f64 accepted = std::min<f64>(delta_time, _config._max_frame_delta);
        _diagnostics._dropped_time += delta_time - accepted;
        _accumulator += accepted;
        u32 steps = 0;
        while (_accumulator + 1e-12 >= _config._fixed_step && steps < _config._max_steps_per_advance)
        {
            Step(emitter_to_world);
            _accumulator -= _config._fixed_step;
            ++steps;
        }
        if (_accumulator >= _config._fixed_step)
        {
            const u64 dropped_steps = static_cast<u64>(_accumulator / _config._fixed_step);
            const f64 dropped = dropped_steps * static_cast<f64>(_config._fixed_step);
            _accumulator -= dropped;
            _diagnostics._budget_dropped_steps += dropped_steps;
            _diagnostics._dropped_time += dropped;
        }
        RefreshDiagnostics();
        return true;
    }

    void VfxInstance::EmitZeroBursts(const Matrix4x4f &emitter_to_world)
    {
        for (size_t index = 0u; index < _emitters.size(); ++index)
        {
            const VfxEmitterDesc &description = _description->_emitters[index];
            EmitterState &state = _emitters[index];
            if (!description._enabled || state._zero_bursts_emitted)
            {
                continue;
            }
            if (description._start_delay != 0.0f)
            {
                continue;
            }
            state._zero_bursts_emitted = true;
            if (!state._modifiers._emission_enabled)
                continue;
            u32 requested = 0u;
            for (const VfxBurstDesc &burst: description._emission._bursts)
            {
                if (burst._time == 0.0f)
                {
                    requested += burst._count;
                }
            }
            const u32 accepted = std::min(requested, _config._max_spawn_per_emitter_step);
            u32 remaining = accepted;
            for (const VfxBurstDesc &burst: description._emission._bursts)
            {
                if (burst._time != 0.0f || remaining == 0u)
                {
                    continue;
                }
                const u32 count = std::min(burst._count, remaining);
                Spawn(description, state, count, 0.0f, 0.0f, emitter_to_world);
                remaining -= count;
            }
            const u64 dropped = requested - accepted;
            _diagnostics._dropped_spawn += dropped;
            state._dropped_spawn += dropped;
        }
        RefreshDiagnostics();
    }

    bool VfxInstance::Prewarm(f32 duration, const Matrix4x4f &emitter_to_world)
    {
        if (!_valid || _state != EVfxInstanceState::kStopped || !IsFinite(duration) || duration < 0.0f)
        {
            ++_diagnostics._invalid_inputs;
            _diagnostics._last_error_code = "invalid_prewarm_request";
            _diagnostics._last_error_path = "prewarm.duration";
            return false;
        }
        if (!IsFiniteTransform(emitter_to_world))
        {
            ++_diagnostics._invalid_inputs;
            _diagnostics._last_error_code = "invalid_transform";
            _diagnostics._last_error_path = "emitter_to_world";
            return false;
        }
        const f64 steps_value = static_cast<f64>(duration) / _config._fixed_step;
        if (steps_value > _config._max_prewarm_steps)
        {
            ++_diagnostics._invalid_inputs;
            _diagnostics._last_error_code = "prewarm_budget_exceeded";
            _diagnostics._last_error_path = "prewarm.duration";
            return false;
        }
        const u64 steps = static_cast<u64>(std::llround(steps_value));
        if (std::abs(steps_value - steps) > 1e-4 || !Play())
        {
            ++_diagnostics._invalid_inputs;
            _diagnostics._last_error_code = "invalid_prewarm_duration";
            _diagnostics._last_error_path = "prewarm.duration";
            return false;
        }
        // Prewarm and ordinary playback share the initial boundary, including zero-time births and completion events.
        if (!Advance(0.0f, emitter_to_world))
            return false;
        for (u64 index = 0; index < steps && _state != EVfxInstanceState::kFinished; ++index)
        {
            Step(emitter_to_world);
        }
        RefreshDiagnostics();
        return true;
    }

    void VfxInstance::Step(const Matrix4x4f &emitter_to_world)
    {
        CommitParameters();
        _events_this_step = 0u;
        _emitter_to_world = emitter_to_world;
        const f32 delta_time = _config._fixed_step;
        const f64 sample_time = _simulation_time + delta_time;
        const Vector3f world_position = TransformPosition(emitter_to_world, Vector3f(0.0f));
        for (u32 index = 0u; index < _emitters.size(); ++index)
        {
            const auto &description = _description->_emitters[index];
            const bool was_emitting = description._enabled && _emitters[index]._emitting;
            StepEmitter(index, delta_time, emitter_to_world);
            const f64 cycle_length = static_cast<f64>(description._start_delay) + description._duration;
            const f64 cycle_time = description._loop ? std::fmod(sample_time, cycle_length) : sample_time;
            const bool active_time = cycle_time + 1e-12 >= description._start_delay && cycle_time <= cycle_length + 1e-12;
            UpdateTrails(index, sample_time, was_emitting && active_time && _emitters[index]._modifiers._emission_enabled, world_position);
        }
        _simulation_time = sample_time;
        ++_tick;
        ++_diagnostics._steps;
        _diagnostics._tick = _tick;
        bool any_emitting = false;
        for (size_t index = 0; index < _emitters.size(); ++index) any_emitting |= _description->_emitters[index]._enabled && _emitters[index]._emitting;
        if (!any_emitting && !TotalAlive() && !TotalTrailPoints())
            _state = EVfxInstanceState::kFinished;
        else if (!any_emitting && _state != EVfxInstanceState::kPaused)
            _state = EVfxInstanceState::kDraining;
        CheckCompletionEvents();
        RefreshDiagnostics();
    }

    void VfxInstance::SeedTrails(const Matrix4x4f &emitter_to_world)
    {
        const Vector3f position = TransformPosition(emitter_to_world, Vector3f(0.0f));
        for (u32 emitter_index = 0u; emitter_index < _emitters.size(); ++emitter_index)
        {
            const auto &description = _description->_emitters[emitter_index];
            if (description._enabled && description._start_delay == 0.0f && _emitters[emitter_index]._emitting &&
                _emitters[emitter_index]._modifiers._emission_enabled)
                UpdateTrails(emitter_index, _simulation_time, true, position);
        }
    }

    void VfxInstance::UpdateTrails(u32 emitter_index, f64 sample_time, bool sample_active, const Vector3f &world_position)
    {
        const auto &description = _description->_emitters[emitter_index];
        for (auto &state: _emitters[emitter_index]._trails)
        {
            const auto &settings = description._renderers[state._renderer_index]._trail;
            const u32 capacity = static_cast<u32>(state._points.size());
            while (state._count > 0u && sample_time - state._points[state._head]._time >= settings._point_lifetime)
            {
                state._head = (state._head + 1u) % capacity;
                --state._count;
            }
            if (!sample_active)
            {
                state._break_next = true;
                continue;
            }
            const f64 distance = std::hypot(static_cast<f64>(world_position.x) - state._last_position.x,
                                            static_cast<f64>(world_position.y) - state._last_position.y,
                                            static_cast<f64>(world_position.z) - state._last_position.z);
            if (state._has_last_sample && (distance == 0.0 || distance < settings._min_distance ||
                                          sample_time - state._last_sample_time + 1e-12 < settings._sample_interval))
                continue;
            const bool teleport = state._has_last_sample && distance > settings._teleport_distance;
            VfxTrailPoint point;
            point._position = world_position;
            point._time = sample_time;
            point._break_before = state._count == 0u || teleport || state._break_next;
            if (state._has_last_sample && !teleport && !state._break_next)
                state._distance += distance;
            point._distance = state._distance;
            if (state._count == capacity)
            {
                state._head = (state._head + 1u) % capacity;
                --state._count;
                ++state._dropped_points;
            }
            state._points[(state._head + state._count) % capacity] = point;
            ++state._count;
            state._last_position = world_position;
            state._last_sample_time = sample_time;
            state._has_last_sample = true;
            state._break_next = false;
        }
    }

    void VfxInstance::StepEmitter(u32 emitter_index, f32 delta_time, const Matrix4x4f &emitter_to_world)
    {
        const VfxEmitterDesc &description = _description->_emitters[emitter_index];
        EmitterState &state = _emitters[emitter_index];
        if (!description._enabled) return;
        for (size_t index = 0; index < state._particles.size();)
        {
            Particle &particle = state._particles[index];
            UpdateParticle(particle, description, state._modifiers, delta_time);
            if (!IsFinite(particle._age) || !IsFinite(particle._position.x) || !IsFinite(particle._position.y) || !IsFinite(particle._position.z) ||
                !IsFinite(particle._velocity.x) || !IsFinite(particle._velocity.y) || !IsFinite(particle._velocity.z) || particle._age >= particle._lifetime)
            {
                if (!IsFinite(particle._age) || !IsFinite(particle._position.x) || !IsFinite(particle._position.y) || !IsFinite(particle._position.z))
                    ++_diagnostics._invalid_particles;
                else if (!IsFinite(particle._velocity.x) || !IsFinite(particle._velocity.y) || !IsFinite(particle._velocity.z))
                    ++_diagnostics._invalid_particles;
                if (IsFinite(particle._age) && IsFinite(particle._position.x) && IsFinite(particle._position.y) && IsFinite(particle._position.z) &&
                    IsFinite(particle._velocity.x) && IsFinite(particle._velocity.y) && IsFinite(particle._velocity.z) && particle._age >= particle._lifetime)
                    QueueEmitterEvent(emitter_index, EVfxEventTrigger::kParticleDeath, particle._position,
                                      _simulation_time + delta_time, particle._stable_id);
                ++_diagnostics._died;
                ++state._died;
                state._particles[index] = std::move(state._particles.back());
                state._particles.pop_back();
                continue;
            }
            ++index;
        }
        if (!state._emitting)
        {
            state._emission_elapsed += delta_time;
            return;
        }
        const f64 step_start = state._emission_elapsed;
        const f64 step_end = step_start + delta_time;
        u32 step_spawn_requests = 0;
        const f64 cycle_length = static_cast<f64>(description._start_delay) + description._duration;
        const u64 first_cycle = description._loop ? static_cast<u64>(std::max(0.0, std::floor(step_start / cycle_length))) : 0;
        const u64 last_cycle = description._loop ? static_cast<u64>(std::max(0.0, std::floor(step_end / cycle_length))) : 0;
        const bool zero_bursts_already_emitted = state._zero_bursts_emitted;
        bool emitted_zero_bursts = false;
        if (last_cycle - first_cycle > kMaxCycleIntervalsPerStep)
        {
            _diagnostics._dropped_emission_intervals += last_cycle - first_cycle;
            _diagnostics._last_error_code = "emission_cycle_budget_exceeded";
            _diagnostics._last_error_path = "emitters.duration";
            state._emission_elapsed = step_end;
            return;
        }
        for (u64 cycle = first_cycle; cycle <= last_cycle; ++cycle)
        {
            if (!description._loop && cycle > 0) break;
            const f64 active_start = cycle * cycle_length + description._start_delay;
            const f64 active_end = active_start + description._duration;
            const f64 segment_start = std::max(step_start, active_start);
            const f64 segment_end = std::min(step_end, active_end);
            if (segment_end <= segment_start) continue;
            const f64 active_delta = segment_end - segment_start;
            const f64 old_remainder = state._rate_remainder;
            const f64 emission_rate = state._modifiers._emission_enabled ?
                                              static_cast<f64>(description._emission._rate) * state._modifiers._emission_rate : 0.0;
            const f64 requested = old_remainder + emission_rate * active_delta;
            const u64 rate_count = static_cast<u64>(std::floor(requested + 1e-10));
            const u64 remaining_budget = _config._max_spawn_per_emitter_step - step_spawn_requests;
            const u64 rate_count_kept = std::min(rate_count, remaining_budget);
            _diagnostics._dropped_spawn += rate_count - rate_count_kept;
            state._dropped_spawn += rate_count - rate_count_kept;
            for (u64 spawn_index = 0; spawn_index < rate_count_kept; ++spawn_index)
            {
                const f64 crossing = (static_cast<f64>(spawn_index + 1) - old_remainder) / std::max(emission_rate, 1e-12);
                const f64 event_time = segment_start + std::clamp(crossing, 0.0, active_delta);
                Spawn(description, state, 1, static_cast<f32>(event_time - step_start), delta_time, emitter_to_world);
            }
            step_spawn_requests += static_cast<u32>(rate_count_kept);
            state._rate_remainder = requested - rate_count;
            for (const VfxBurstDesc &burst: description._emission._bursts)
            {
                const f64 event_time = active_start + burst._time;
                const bool zero_burst = cycle == 0 && burst._time == 0.0f;
                constexpr f64 kEventBoundaryTolerance = 1e-7;
                const bool crossed = event_time >= step_start - kEventBoundaryTolerance && event_time < step_end - kEventBoundaryTolerance;
                if ((crossed || (zero_burst && !_tick)) && !(zero_burst && zero_bursts_already_emitted))
                {
                    const u32 remaining = _config._max_spawn_per_emitter_step - step_spawn_requests;
                    const u32 count = state._modifiers._emission_enabled ? std::min(burst._count, remaining) : 0u;
                    Spawn(description, state, count, static_cast<f32>(std::max(0.0, event_time - step_start)), delta_time, emitter_to_world);
                    const u32 dropped = state._modifiers._emission_enabled ? burst._count - count : 0u;
                    _diagnostics._dropped_spawn += dropped;
                    state._dropped_spawn += dropped;
                    step_spawn_requests += count;
                    if (zero_burst)
                    {
                        emitted_zero_bursts = true;
                    }
                }
            }
        }
        state._zero_bursts_emitted = zero_bursts_already_emitted || emitted_zero_bursts;
        state._emission_elapsed = step_end;
        if (!description._loop && state._emission_elapsed >= description._start_delay + description._duration) state._emitting = false;
    }

    void VfxInstance::UpdateParticle(Particle &particle, const VfxEmitterDesc &description, const EmitterModifiers &modifiers, f32 delta_time)
    {
        particle._velocity += (description._update._gravity + description._update._acceleration + modifiers._acceleration) * delta_time;
        particle._velocity *= std::exp(-description._update._drag * delta_time);
        if (description._update._wind_strength > 0.0f && _wind._has_global_wind)
        {
            const auto wind_velocity = EvaluateGlobalWind(_wind, particle._position)._velocity;
            const f32 weight = 1.0f - std::exp(-description._update._wind_strength * delta_time);
            particle._velocity += (wind_velocity - particle._velocity) * weight;
        }
        particle._position += particle._velocity * delta_time;
        if (const auto &plane = description._update._collision_plane; plane && particle._position.y < plane->_height)
        {
            particle._position.y = plane->_height;
            if (particle._velocity.y < 0.0f)
                particle._velocity.y = -particle._velocity.y * plane->_restitution;
        }
        particle._rotation += description._update._angular_velocity_degrees * Math::kDegToRad * delta_time;
        particle._age += delta_time;
    }

    void VfxInstance::Spawn(const VfxEmitterDesc &description, EmitterState &state, u32 count, f32 birth_offset, f32 step_delta_time,
                            const Matrix4x4f &emitter_to_world)
    {
        const u32 emitter_index = static_cast<u32>(&state - _emitters.data());
        for (u32 index = 0; index < count; ++index)
        {
            if (state._particles.size() >= description._capacity)
            {
                ++_diagnostics._dropped_spawn;
                ++state._dropped_spawn;
                continue;
            }
            const u64 serial = state._spawn_serial++;
            const u64 seed = Mix(state._random_seed_base ^ Mix(serial));
            const VfxInitializeDesc &initialize = description._initialize;
            const f32 random_a = Random01(seed, 0);
            const f32 random_b = Random01(seed, 1);
            const f32 random_c = Random01(seed, 2);
            Vector3f position(0.0f, 0.0f, 0.0f);
            Vector3f direction = Normalize(initialize._direction);
            switch (initialize._shape._type)
            {
                case EVfxShape::kPoint:
                    break;
                case EVfxShape::kBox:
                {
                    const Vector3f half_size = initialize._shape._size * 0.5f;
                    position = Vector3f((random_a * 2.0f - 1.0f) * half_size.x, (random_b * 2.0f - 1.0f) * half_size.y, (random_c * 2.0f - 1.0f) * half_size.z);
                    if (initialize._shape._distribution == EVfxDistribution::kSurface)
                    {
                        const f32 area_x = 4.0f * half_size.y * half_size.z;
                        const f32 area_y = 4.0f * half_size.x * half_size.z;
                        const f32 area_z = 4.0f * half_size.x * half_size.y;
                        const f32 area_total = 2.0f * (area_x + area_y + area_z);
                        if (area_total > 0.0f)
                        {
                            const f32 face = Random01(seed, 3) * area_total;
                            if (face < area_x) position.x = half_size.x;
                            else if (face < area_x * 2.0f)
                                position.x = -half_size.x;
                            else if (face < area_x * 2.0f + area_y)
                                position.y = half_size.y;
                            else if (face < area_x * 2.0f + area_y * 2.0f)
                                position.y = -half_size.y;
                            else if (face < area_x * 2.0f + area_y * 2.0f + area_z)
                                position.z = half_size.z;
                            else
                                position.z = -half_size.z;
                        }
                    }
                    break;
                }
                case EVfxShape::kCircle:
                case EVfxShape::kCone:
                {
                    const f32 radius = initialize._shape._radius * (initialize._shape._distribution == EVfxDistribution::kSurface ? 1.0f : std::sqrt(random_a));
                    const f32 angle = random_b * Math::kTwoPi;
                    position = Vector3f(radius * std::cos(angle), 0.0f, radius * std::sin(angle));
                    if (initialize._shape._type == EVfxShape::kCone)
                    {
                        const f32 cone_angle = std::clamp(initialize._shape._angle_degrees, 0.0f, 90.0f) * Math::kDegToRad;
                        const f32 cosine = 1.0f - random_c * (1.0f - std::cos(cone_angle));
                        const f32 sine = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
                        const f32 azimuth = Random01(seed, 3) * Math::kTwoPi;
                        direction = Normalize(Vector3f(sine * std::cos(azimuth), cosine, sine * std::sin(azimuth)));
                    }
                    break;
                }
                case EVfxShape::kSphere:
                {
                    const f32 z = random_a * 2.0f - 1.0f;
                    const f32 azimuth = random_b * Math::kTwoPi;
                    const f32 radial = std::sqrt(std::max(0.0f, 1.0f - z * z));
                    const f32 radius = initialize._shape._radius * (initialize._shape._distribution == EVfxDistribution::kSurface ? 1.0f : std::cbrt(random_c));
                    position = Vector3f(radial * std::cos(azimuth), z, radial * std::sin(azimuth)) * radius;
                    break;
                }
            }
            const f32 speed = Sample(initialize._speed, seed, 4);
            Vector3f velocity = direction * speed + state._modifiers._birth_velocity;
            if (description._space == EVfxSimulationSpace::kWorld)
            {
                position = TransformPosition(emitter_to_world, position);
                if (state._modifiers._birth_velocity == Vector3f(0.0f))
                    velocity = Normalize(TransformDirection(emitter_to_world, direction)) * speed;
                else
                    velocity = Normalize(TransformDirection(emitter_to_world, velocity)) * Length(velocity);
            }
            Particle particle;
            particle._stable_id = serial;
            particle._position = position;
            particle._velocity = velocity;
            particle._base_size = Vector2f(Sample(initialize._size_x, seed, 5), Sample(initialize._size_y, seed, 6));
            particle._base_color = initialize._color;
            particle._lifetime = Sample(initialize._lifetime, seed, 7);
            particle._rotation = Sample(initialize._rotation_degrees, seed, 8) * Math::kDegToRad;
            QueueEmitterEvent(emitter_index, EVfxEventTrigger::kParticleBirth, particle._position,
                              _simulation_time + std::clamp<f64>(birth_offset, 0.0, step_delta_time), serial);
            const f32 remaining_step = std::max(0.0f, step_delta_time - birth_offset);
            UpdateParticle(particle, description, state._modifiers, remaining_step);
            ++_diagnostics._spawned;
            ++state._spawned;
            if (particle._age >= particle._lifetime)
            {
                QueueEmitterEvent(emitter_index, EVfxEventTrigger::kParticleDeath, particle._position, _simulation_time + step_delta_time, serial);
                ++_diagnostics._died;
                ++state._died;
                continue;
            }
            state._particles.push_back(std::move(particle));
        }
        state._peak_alive = std::max(state._peak_alive, static_cast<u32>(state._particles.size()));
        _diagnostics._peak_alive = std::max(_diagnostics._peak_alive, TotalAlive());
    }

    void VfxInstance::CopySamples(Vector<VfxParticleSample> &out_samples, bool world_space) const
    {
        out_samples.clear();
        out_samples.reserve(TotalAlive());
        for (size_t emitter_index = 0; emitter_index < _emitters.size(); ++emitter_index)
        {
            const VfxEmitterDesc &description = _description->_emitters[emitter_index];
            for (const Particle &particle: _emitters[emitter_index]._particles)
            {
                const f32 normalized_age = Clamp01(static_cast<f32>(particle._age / particle._lifetime));
                const auto &modifiers = _emitters[emitter_index]._modifiers;
                const f32 size_multiplier = EvaluateVfxCurve(description._update._size_over_lifetime, normalized_age) * modifiers._size;
                const Vector4f color_multiplier = EvaluateVfxGradient(description._update._color_over_lifetime, normalized_age);
                VfxParticleSample sample;
                sample._emitter_id = description._id;
                sample._position = particle._position;
                sample._velocity = particle._velocity;
                sample._size = particle._base_size * size_multiplier;
                if (world_space && description._space == EVfxSimulationSpace::kLocal)
                {
                    sample._position = TransformPosition(_emitter_to_world, sample._position);
                    sample._velocity = TransformDirection(_emitter_to_world, sample._velocity);
                    const Vector3f scale = _emitter_to_world.LossyScale();
                    sample._size.x *= std::max(std::abs(scale.x), std::abs(scale.z));
                    sample._size.y *= std::abs(scale.y);
                }
                sample._color = Vector4f(particle._base_color.x * color_multiplier.x * modifiers._color.x * modifiers._intensity,
                                         particle._base_color.y * color_multiplier.y * modifiers._color.y * modifiers._intensity,
                                         particle._base_color.z * color_multiplier.z * modifiers._color.z * modifiers._intensity,
                                         Clamp01(particle._base_color.w * color_multiplier.w * modifiers._color.w));
                sample._stable_id = particle._stable_id;
                sample._age = static_cast<f32>(particle._age);
                sample._lifetime = particle._lifetime;
                sample._rotation = particle._rotation;
                out_samples.push_back(sample);
            }
        }
    }

    bool VfxInstance::CopySamples(Vector<VfxParticleSample> &out_samples, u32 max_samples, Guid emitter_id, bool world_space) const
    {
        out_samples.clear();
        if (max_samples == 0u || max_samples > 256u || !_valid)
        {
            return false;
        }

        struct Candidate
        {
            u64 _key;
            VfxParticleSample _sample;
        };
        auto compare = [](const Candidate &left, const Candidate &right) { return left._key < right._key; };
        std::priority_queue<Candidate, std::vector<Candidate>, decltype(compare)> selected(compare);
        for (size_t emitter_index = 0u; emitter_index < _emitters.size(); ++emitter_index)
        {
            const VfxEmitterDesc &description = _description->_emitters[emitter_index];
            if (!emitter_id.IsEmpty() && description._id != emitter_id)
            {
                continue;
            }
            for (const Particle &particle: _emitters[emitter_index]._particles)
            {
                u64 key = particle._stable_id + 0x9e3779b97f4a7c15ull * (emitter_index + 1u);
                key = (key ^ (key >> 30u)) * 0xbf58476d1ce4e5b9ull;
                key = (key ^ (key >> 27u)) * 0x94d049bb133111ebull;
                key ^= key >> 31u;
                if (selected.size() == max_samples && key >= selected.top()._key)
                {
                    continue;
                }

                const f32 normalized_age = Clamp01(static_cast<f32>(particle._age / particle._lifetime));
                const auto &modifiers = _emitters[emitter_index]._modifiers;
                const f32 size_multiplier = EvaluateVfxCurve(description._update._size_over_lifetime, normalized_age) * modifiers._size;
                const Vector4f color_multiplier = EvaluateVfxGradient(description._update._color_over_lifetime, normalized_age);
                VfxParticleSample sample;
                sample._emitter_id = description._id;
                sample._position = particle._position;
                sample._velocity = particle._velocity;
                sample._size = particle._base_size * size_multiplier;
                if (world_space && description._space == EVfxSimulationSpace::kLocal)
                {
                    sample._position = TransformPosition(_emitter_to_world, sample._position);
                    sample._velocity = TransformDirection(_emitter_to_world, sample._velocity);
                    const Vector3f scale = _emitter_to_world.LossyScale();
                    sample._size.x *= std::max(std::abs(scale.x), std::abs(scale.z));
                    sample._size.y *= std::abs(scale.y);
                }
                sample._color = Vector4f(particle._base_color.x * color_multiplier.x * modifiers._color.x * modifiers._intensity,
                                         particle._base_color.y * color_multiplier.y * modifiers._color.y * modifiers._intensity,
                                         particle._base_color.z * color_multiplier.z * modifiers._color.z * modifiers._intensity,
                                         Clamp01(particle._base_color.w * color_multiplier.w * modifiers._color.w));
                sample._stable_id = particle._stable_id;
                sample._age = static_cast<f32>(particle._age);
                sample._lifetime = particle._lifetime;
                sample._rotation = particle._rotation;
                if (selected.size() == max_samples)
                {
                    selected.pop();
                }
                selected.push({key, sample});
            }
        }
        out_samples.reserve(selected.size());
        while (!selected.empty())
        {
            out_samples.push_back(selected.top()._sample);
            selected.pop();
        }
        std::sort(out_samples.begin(), out_samples.end(), [](const VfxParticleSample &left, const VfxParticleSample &right) {
            if (left._emitter_id != right._emitter_id)
            {
                return left._emitter_id < right._emitter_id;
            }
            return left._stable_id < right._stable_id;
        });
        return true;
    }

    void VfxInstance::Observe(VfxParticleObservation &out_observation, Guid emitter_id, bool world_space) const
    {
        out_observation = {};
        Vector<VfxParticleSample> samples;
        CopySamples(samples, world_space);
        for (const VfxParticleSample &sample: samples)
        {
            if (!emitter_id.IsEmpty() && sample._emitter_id != emitter_id)
            {
                continue;
            }
            const bool finite = std::isfinite(sample._position.x) && std::isfinite(sample._position.y) && std::isfinite(sample._position.z) &&
                                std::isfinite(sample._velocity.x) && std::isfinite(sample._velocity.y) && std::isfinite(sample._velocity.z) &&
                                std::isfinite(sample._size.x) && std::isfinite(sample._size.y) && std::isfinite(sample._color.x) &&
                                std::isfinite(sample._color.y) && std::isfinite(sample._color.z) && std::isfinite(sample._color.w) &&
                                std::isfinite(sample._age) && std::isfinite(sample._lifetime);
            if (!finite)
            {
                ++out_observation._nonfinite_count;
                continue;
            }
            if (!out_observation._available)
            {
                out_observation._available = true;
                out_observation._position_min = out_observation._position_max = sample._position;
                out_observation._velocity_min = out_observation._velocity_max = sample._velocity;
                out_observation._size_min = out_observation._size_max = sample._size;
                out_observation._color_min = out_observation._color_max = sample._color;
                out_observation._age_min = out_observation._age_max = sample._age;
                out_observation._lifetime_min = out_observation._lifetime_max = sample._lifetime;
            }
            else
            {
                out_observation._position_min = Vector3f(std::min(out_observation._position_min.x, sample._position.x),
                                                         std::min(out_observation._position_min.y, sample._position.y),
                                                         std::min(out_observation._position_min.z, sample._position.z));
                out_observation._position_max = Vector3f(std::max(out_observation._position_max.x, sample._position.x),
                                                         std::max(out_observation._position_max.y, sample._position.y),
                                                         std::max(out_observation._position_max.z, sample._position.z));
                out_observation._velocity_min = Vector3f(std::min(out_observation._velocity_min.x, sample._velocity.x),
                                                         std::min(out_observation._velocity_min.y, sample._velocity.y),
                                                         std::min(out_observation._velocity_min.z, sample._velocity.z));
                out_observation._velocity_max = Vector3f(std::max(out_observation._velocity_max.x, sample._velocity.x),
                                                         std::max(out_observation._velocity_max.y, sample._velocity.y),
                                                         std::max(out_observation._velocity_max.z, sample._velocity.z));
                out_observation._size_min = Vector2f(std::min(out_observation._size_min.x, sample._size.x),
                                                     std::min(out_observation._size_min.y, sample._size.y));
                out_observation._size_max = Vector2f(std::max(out_observation._size_max.x, sample._size.x),
                                                     std::max(out_observation._size_max.y, sample._size.y));
                out_observation._color_min = Vector4f(std::min(out_observation._color_min.x, sample._color.x),
                                                      std::min(out_observation._color_min.y, sample._color.y),
                                                      std::min(out_observation._color_min.z, sample._color.z),
                                                      std::min(out_observation._color_min.w, sample._color.w));
                out_observation._color_max = Vector4f(std::max(out_observation._color_max.x, sample._color.x),
                                                      std::max(out_observation._color_max.y, sample._color.y),
                                                      std::max(out_observation._color_max.z, sample._color.z),
                                                      std::max(out_observation._color_max.w, sample._color.w));
                out_observation._age_min = std::min(out_observation._age_min, sample._age);
                out_observation._age_max = std::max(out_observation._age_max, sample._age);
                out_observation._lifetime_min = std::min(out_observation._lifetime_min, sample._lifetime);
                out_observation._lifetime_max = std::max(out_observation._lifetime_max, sample._lifetime);
            }
            ++out_observation._sampled;
        }
    }

    void VfxInstance::CopyTrailSamples(Vector<VfxTrailSample> &out_samples) const
    {
        out_samples.clear();
        if (!_valid)
            return;
        for (u32 emitter_index = 0u; emitter_index < _emitters.size(); ++emitter_index)
        {
            const auto &description = _description->_emitters[emitter_index];
            for (const auto &state: _emitters[emitter_index]._trails)
            {
                VfxTrailSample sample;
                sample._emitter_id = description._id;
                sample._renderer_id = description._renderers[state._renderer_index]._id;
                sample._points.reserve(state._count);
                for (u32 point_index = 0u; point_index < state._count; ++point_index)
                    sample._points.push_back(state._points[(state._head + point_index) % state._points.size()]);
                out_samples.push_back(std::move(sample));
            }
        }
    }

    void VfxInstance::CopyEmitterDiagnostics(Vector<VfxEmitterDiagnostics> &out_diagnostics) const
    {
        out_diagnostics.clear();
        if (!_valid) return;
        out_diagnostics.reserve(_emitters.size());
        for (size_t index = 0u; index < _emitters.size(); ++index)
        {
            const auto &state = _emitters[index];
            VfxEmitterDiagnostics value;
            value._emitter_id = _description->_emitters[index]._id;
            value._alive = static_cast<u32>(state._particles.size());
            value._capacity = _description->_emitters[index]._capacity;
            value._peak_alive = state._peak_alive;
            value._spawned = state._spawned;
            value._died = state._died;
            value._dropped_spawn = state._dropped_spawn;
            value._allocated_bytes = state._particles.capacity() * sizeof(Particle);
            value._emission_elapsed = state._emission_elapsed;
            value._emitting = _description->_emitters[index]._enabled && state._emitting;
            out_diagnostics.push_back(std::move(value));
        }
    }

    u32 VfxInstance::TotalCapacity() const
    {
        u32 capacity = 0;
        for (const EmitterState &emitter: _emitters) capacity += static_cast<u32>(emitter._particles.capacity());
        return capacity;
    }

    u32 VfxInstance::TotalAlive() const
    {
        u32 alive = 0;
        for (const EmitterState &emitter: _emitters) alive += static_cast<u32>(emitter._particles.size());
        return alive;
    }

    u32 VfxInstance::TotalTrailPoints() const
    {
        u32 points = 0u;
        for (const auto &emitter: _emitters)
        {
            for (const auto &trail: emitter._trails)
                points += trail._count;
        }
        return points;
    }

    void VfxInstance::RefreshDiagnostics()
    {
        _diagnostics._last_event_error_code = _event_error_code;
        _diagnostics._alive = TotalAlive();
        _diagnostics._particle_stride = static_cast<u32>(sizeof(Particle));
        _diagnostics._allocated_bytes = static_cast<u64>(TotalCapacity()) * _diagnostics._particle_stride;
        _diagnostics._trail_points = TotalTrailPoints();
        _diagnostics._trail_capacity = 0u;
        _diagnostics._trail_allocated_bytes = _diagnostics._trail_dropped_points = 0u;
        for (const auto &emitter: _emitters)
        {
            for (const auto &trail: emitter._trails)
            {
                _diagnostics._trail_capacity += static_cast<u32>(trail._points.size());
                _diagnostics._trail_allocated_bytes += trail._points.capacity() * sizeof(VfxTrailPoint);
                _diagnostics._trail_dropped_points += trail._dropped_points;
            }
        }
    }
}// namespace Ailu
