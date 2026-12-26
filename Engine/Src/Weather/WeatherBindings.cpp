#include "Weather/WeatherBindings.h"
#include "Scene/WindField.h"
#include <algorithm>
#include <cmath>

namespace Ailu::WeatherBindings
{
    namespace
    {
        f32 Finite(f32 v, f32 fallback = 0.0f) { return std::isfinite(v) ? v : fallback; }
        f32 Unit(f32 v) { return std::clamp(Finite(v), 0.0f, 1.0f); }
        f32 Positive(f32 v) { return std::max(0.0f, Finite(v)); }
    }

    WeatherState Sanitize(const WeatherState &input)
    {
        auto s = input;
        s._temperature = std::clamp(Finite(s._temperature, 15.0f), -100.0f, 100.0f);
        s._humidity = Unit(s._humidity);
        s._precipitation_rate = Unit(s._precipitation_rate);
        s._snow_fraction = Unit(s._snow_fraction);
        s._snow_accumulation = Unit(s._snow_accumulation);
        s._snow_particle_density_multiplier = Snowfall::DensityMultiplier(s._snow_particle_density_multiplier);
        s._snow_particle_size_m = Snowfall::SizeMeters(s._snow_particle_size_m);
        s._snow_fall_speed_mps = Snowfall::FallSpeedMps(s._snow_fall_speed_mps);
        s._snow_flutter_amplitude_m = Snowfall::FlutterMeters(s._snow_flutter_amplitude_m);
        s._cloud_coverage = Unit(s._cloud_coverage);
        s._cloud_override_weight = Unit(s._cloud_override_weight);
        s._fog_density = Positive(s._fog_density);
        s._fog_override_weight = Unit(s._fog_override_weight);
        s._wind_direction = NormalizeWindDirection(s._wind_direction);
        s._wind_speed = Positive(s._wind_speed);
        s._wind_gust_strength = Positive(s._wind_gust_strength);
        s._wind_override_weight = Math::SqrMagnitude(s._wind_direction) > 0.5f ? Unit(s._wind_override_weight) : 0.0f;
        s._override_weight = Unit(s._override_weight);
        return s;
    }
    Math::Vector3f BlendDirection(Math::Vector3f from, Math::Vector3f to, f32 weight)
    {
        from = NormalizeWindDirection(from);
        to = NormalizeWindDirection(to);
        if (Math::SqrMagnitude(from) < 0.5f) return to;
        if (Math::SqrMagnitude(to) < 0.5f) return from;
        const f32 t = Unit(weight);
        if (t <= 0) return from;
        if (t >= 1) return to;
        const f32 dot = std::clamp(from.x*to.x + from.y*to.y + from.z*to.z, -1.0f, 1.0f);
        if (dot > 0.9995f) return NormalizeWindDirection(from*(1-t) + to*t);
        auto axis = NormalizeWindDirection(to - from*dot);
        if (Math::SqrMagnitude(axis) < 0.5f)
        {
            const Math::Vector3f basis = std::abs(from.y) < 0.9f ? Math::Vector3f(0,1,0) : Math::Vector3f(1,0,0);
            axis = NormalizeWindDirection(Math::CrossProduct(from, basis));
        }
        const f32 a = std::acos(dot)*t;
        return NormalizeWindDirection(from*std::cos(a) + axis*std::sin(a));
    }
    WeatherState Interpolate(const WeatherState &from, const WeatherState &to, f32 weight)
    {
        const auto a = Sanitize(from), b = Sanitize(to);
        const f32 t = Unit(weight);
        if (t == 0.0f) return a;
        if (t == 1.0f) return b;
        const auto mix = [t](f32 x, f32 y) { return std::lerp(x,y,t); };
        WeatherState s;
#define WEATHER_MIX(field) s.field = mix(a.field,b.field)
        WEATHER_MIX(_temperature); WEATHER_MIX(_humidity); WEATHER_MIX(_precipitation_rate);
        WEATHER_MIX(_snow_fraction); WEATHER_MIX(_snow_accumulation); WEATHER_MIX(_cloud_coverage);
        WEATHER_MIX(_cloud_override_weight); WEATHER_MIX(_fog_density); WEATHER_MIX(_fog_override_weight);
        WEATHER_MIX(_wind_speed); WEATHER_MIX(_wind_gust_strength); WEATHER_MIX(_wind_override_weight); WEATHER_MIX(_override_weight);
        WEATHER_MIX(_snow_particle_density_multiplier); WEATHER_MIX(_snow_particle_size_m);
        WEATHER_MIX(_snow_fall_speed_mps); WEATHER_MIX(_snow_flutter_amplitude_m);
#undef WEATHER_MIX
        // Render quality toggle is discrete; keep old mode until preset transition finishes.
        s._snow_3d_tumbling = a._snow_3d_tumbling;
        s._snowflake_lighting = a._snowflake_lighting;
        s._wind_direction = BlendDirection(a._wind_direction,b._wind_direction,t);
        return Sanitize(s);
    }
    WeatherRuntimeSnapshot BuildSnapshot(const WeatherState &input)
    {
        const auto s = Sanitize(input);
        if (s._override_weight <= 0) return {};
        WeatherRuntimeSnapshot r;
        r._override_weight = s._override_weight;
        r._temperature = s._temperature;
        r._humidity = s._humidity;
        r._precipitation_rate = s._precipitation_rate * s._override_weight;
        r._snow_fraction = s._snow_fraction;
        r._snow_particle_density_multiplier = s._snow_particle_density_multiplier;
        r._snow_particle_size_m = s._snow_particle_size_m;
        r._snow_fall_speed_mps = s._snow_fall_speed_mps;
        r._snow_flutter_amplitude_m = s._snow_flutter_amplitude_m;
        r._snow_3d_tumbling = s._snow_3d_tumbling;
        r._snowflake_lighting = s._snowflake_lighting;
        r._snow_accumulation = s._snow_accumulation * s._override_weight;
        r._cloud_coverage = s._cloud_coverage;
        r._cloud_weight = s._cloud_override_weight * s._override_weight;
        r._fog_density = s._fog_density;
        r._fog_weight = s._fog_override_weight * s._override_weight;
        r._wind_direction = s._wind_direction;
        r._wind_speed = s._wind_speed;
        r._wind_gust_strength = s._wind_gust_strength;
        r._wind_weight = s._wind_override_weight * s._override_weight;
        r._active = r._cloud_weight > 0 || r._fog_weight > 0 || r._wind_weight > 0 ||
                    r._precipitation_rate > 0 || r._snow_accumulation > 0;
        return r._active ? r : WeatherRuntimeSnapshot{};
    }
}

