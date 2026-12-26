#pragma once
#include "Framework/Math/Vector.hpp"
#include "Weather/SnowfallLattice.h"
namespace Ailu
{
    struct WeatherRuntimeSnapshot
    {
        bool _active = false;
        f32 _temperature = 0.0f, _humidity = 0.0f;
        f32 _precipitation_rate = 0.0f, _snow_fraction = 0.0f, _snow_accumulation = 0.0f;
        f32 _override_weight = 0.0f;
        f32 _cloud_coverage = 0.0f, _cloud_weight = 0.0f;
        f32 _fog_density = 0.0f, _fog_weight = 0.0f;
        Math::Vector3f _wind_direction = Math::Vector3f::kZero;
        f32 _wind_speed = 0.0f, _wind_gust_strength = 0.0f, _wind_weight = 0.0f;
        f32 _snow_particle_density_multiplier = Snowfall::kDefaultDensityMultiplier;
        f32 _snow_particle_size_m = Snowfall::kDefaultSizeMeters;
        f32 _snow_fall_speed_mps = Snowfall::kDefaultFallSpeedMps;
        f32 _snow_flutter_amplitude_m = Snowfall::kDefaultFlutterMeters;
        bool _snow_3d_tumbling = false; // optional dedicated world-space Quad
        bool _snowflake_lighting = true;
    };
    using WeatherRuntimeOverride = WeatherRuntimeSnapshot;
}

