#include "Weather/WeatherController.h"
#include "Weather/WeatherPreset.h"
#include "Weather/WeatherBindings.h"
#include <algorithm>
#include <cmath>

namespace Ailu
{
    void WeatherController::Publish()
    {
        if (_accumulation_locked) _state._snow_accumulation = _locked_value;
        _snapshot = WeatherBindings::BuildSnapshot(_state);
    }
    void WeatherController::Reset()
    {
        *this = WeatherController{};
    }
    void WeatherController::Transition(const WeatherState &target, f32 duration)
    {
        _from = _state;
        _target = WeatherBindings::Sanitize(target);
        _elapsed = 0;
        _duration = std::isfinite(duration) ? std::max(0.0f,duration) : 0.0;
        if (_duration == 0)
        {
            const auto snow = _state._snow_accumulation;
            _state = _target;
            if (_accumulation_rate > 0 || _melt_rate > 0) _state._snow_accumulation = snow;
        }
        _accumulated = _state._snow_accumulation;
        Publish();
    }
    void WeatherController::SetPreset(const Ref<const WeatherPreset> &preset, f32 duration)
    {
        if (!preset) { ClearOverride(0); return; }
        const auto &s = preset->Settings();
        _accumulation_rate = s._accumulation_rate;
        _melt_rate = s._melt_rate;
        Transition(s._state, duration < 0 ? s._default_transition_seconds : duration);
    }
    void WeatherController::SetManualOverride(const WeatherState &state, f32 duration)
    {
        _accumulation_rate = _melt_rate = 0;
        Transition(state,duration);
    }
    void WeatherController::ClearOverride(f32 duration)
    {
        _accumulation_rate = _melt_rate = 0;
        _accumulation_locked = false;
        Transition(WeatherState{},duration);
    }
    void WeatherController::SetAccumulationLocked(bool locked, f32 value)
    {
        _accumulation_locked = locked;
        if (locked)
        {
            _locked_value = std::clamp(std::isfinite(value) ? value : 0.0f,0.0f,1.0f);
            _accumulated = _locked_value;
        }
        Publish();
    }
    void WeatherController::Update(f32 dt)
    {
        if (!_paused && std::isfinite(dt) && dt > 0)
        {
            if (_elapsed < _duration)
            {
                _elapsed = std::min(_duration,_elapsed+dt);
                const f32 t = static_cast<f32>(_elapsed/_duration);
                _state = WeatherBindings::Interpolate(_from,_target,t*t*(3.0f-2.0f*t));
            }
            if (!_accumulation_locked && (_accumulation_rate > 0 || _melt_rate > 0))
            {
                const f64 snowfall = static_cast<f64>(_state._precipitation_rate) * _state._snow_fraction;
                const f64 rate = snowfall * _accumulation_rate - (snowfall <= 1e-6 || _state._temperature > 0 ? _melt_rate : 0);
                _accumulated = std::clamp(_accumulated + rate*dt,0.0,1.0);
                _state._snow_accumulation = static_cast<f32>(_accumulated);
            }
        }
        Publish();
    }
}

