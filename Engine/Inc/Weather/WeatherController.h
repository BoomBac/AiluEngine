#pragma once
#include "Weather/WeatherTypes.h"
#include "Framework/Core/SmartPtr.h"

namespace Ailu
{
    class WeatherPreset;
    class AILU_API WeatherController
    {
    public:
        void SetPreset(const Ref<const WeatherPreset> &preset, f32 transition_seconds = -1.0f);
        void SetManualOverride(const WeatherState &state, f32 transition_seconds = 0.0f);
        void ClearOverride(f32 transition_seconds = 0.0f);
        void Reset();
        void SetAccumulationLocked(bool locked, f32 value = 0.0f);
        bool AccumulationLocked() const { return _accumulation_locked; }
        void SetPaused(bool paused) { _paused = paused; }
        bool Paused() const { return _paused; }
        void Update(f32 delta_time);
        const WeatherState &State() const { return _state; }
        const WeatherRuntimeSnapshot &Snapshot() const { return _snapshot; }
    private:
        void Transition(const WeatherState &target, f32 duration);
        void Publish();
        WeatherState _state, _from, _target;
        WeatherRuntimeSnapshot _snapshot;
        f64 _elapsed = 0, _duration = 0;
        f64 _accumulated = 0;
        f32 _accumulation_rate = 0, _melt_rate = 0;
        bool _paused = false, _accumulation_locked = false;
        f32 _locked_value = 0;
    };
}

