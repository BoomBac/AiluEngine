#pragma once
// Snow-only scene-local motion envelope. No per-particle or per-view state.
// Wind snapshots remain authoritative for integrated mean translation.
#include <algorithm>
#include <cmath>

namespace Ailu::Render
{
    struct SnowMotionDampedValue
    {
        double _value=0.0, _rate=0.0;
        // Exact critically damped response for piecewise constant target; both value
        // and first derivative are continuous on an authored change of target.
        void Step(double target,double dt)
        {
            constexpr double omega=6.0; // approximately 0.65 s to settle
            if (!(dt>0.0)) return;
            const double x=_value-target, b=_rate+omega*x;
            const double k=std::exp(-omega*dt);
            _value=target+(x+b*dt)*k;
            _rate=(_rate-omega*b*dt)*k;
        }
    };

    struct SnowWorldMotionClock
    {
        static constexpr double kTau=6.2831853071795864769;
        SnowMotionDampedValue _flutter_m;
        SnowMotionDampedValue _wind_blend;
        SnowMotionDampedValue _angular_amplitude_rad;
        double _gust_phase=0.0, _gust_phase_rate=0.0, _last_shared_phase=0.0;
        double _fractional_tick=0.0;
        bool _initialized=false, _paused=true;
        static double Safe(double x,double lo,double hi)
        {
            return std::clamp(std::isfinite(x)?x:lo,lo,hi);
        }
        void Advance(double dt,float authored_flutter,bool has_wind,float strength,float turbulence,
                     float shared_phase,float shared_frequency)
        {
            dt=Safe(dt,0.0,0.25);
            const double flutter=Safe(authored_flutter,0.0,0.5);
            const double gust=has_wind?Safe(strength,0.0,4.0):0.0;
            const double turb=has_wind?Safe(turbulence,0.0,4.0):0.0;
            const double blend=Safe(0.5*(gust+turb),0.0,1.0);
            const double angular=0.45*Safe(0.25*gust+0.75*turb,0.0,1.0);
            const double frequency=has_wind?Safe(shared_frequency,0.0,100.0):0.0;
            const double source=std::isfinite(shared_phase)?static_cast<double>(shared_phase):_last_shared_phase;
            if (!_initialized)
            {
                _initialized=true;
                _flutter_m._value=flutter;
                _wind_blend._value=blend;
                _angular_amplitude_rad._value=angular;
                _gust_phase=std::remainder(source,kTau);
                _last_shared_phase=source;
                _paused=!(dt>0.0);
                _gust_phase_rate=_paused?0.0:frequency;
                return; // initial phase is already the current shared phase
            }
            _paused=!(dt>0.0);
            if (_paused)
            {
                // A paused frame never advances the scene-relative phase or
                // position. Rebase the source receipt, not its local phase.
                _last_shared_phase=source;
                _gust_phase_rate=0.0;
                return;
            }
            _flutter_m.Step(flutter,dt);
            _wind_blend.Step(blend,dt);
            _angular_amplitude_rad.Step(angular,dt);
            const double expected=frequency*dt;
            const double raw=source-_last_shared_phase;
            // Accept actual shared progress incl wraps. Reset/rebinding or
            // non-advancing shared phase uses expected rate without teleporting.
            double advance=raw+kTau*std::round((expected-raw)/kTau);
            const double tolerance=std::max(0.004,0.5*std::abs(expected));
            if (!std::isfinite(advance)||std::abs(advance-expected)>tolerance)
                advance=expected;
            if (!has_wind) advance=0.0;
            _gust_phase=std::remainder(_gust_phase+advance,kTau);
            _gust_phase_rate=advance/dt;
            _last_shared_phase=source;
        }
        double FlutterRate() const {return _paused?0.0:_flutter_m._rate;}
        double BlendRate() const {return _paused?0.0:_wind_blend._rate;}
    };
}
