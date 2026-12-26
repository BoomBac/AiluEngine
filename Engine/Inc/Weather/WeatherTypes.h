#pragma once
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Platform/Api.h"
#include "Weather/WeatherRuntimeSnapshot.h"
#include "generated/WeatherTypes.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API WeatherState
    {
        GENERATED_BODY()
        APROPERTY()
        f32 _temperature = 15.0f;
        APROPERTY()
        f32 _humidity = 0.5f;
        APROPERTY()
        f32 _precipitation_rate = 0.0f;
        APROPERTY()
        f32 _snow_fraction = 0.0f;
        APROPERTY()
        f32 _snow_accumulation = 0.0f;
        APROPERTY()
        f32 _cloud_coverage = 0.0f;
        APROPERTY()
        f32 _cloud_override_weight = 0.0f;
        APROPERTY()
        f32 _fog_density = 0.0f;
        APROPERTY()
        f32 _fog_override_weight = 0.0f;
        APROPERTY()
        Math::Vector3f _wind_direction = Math::Vector3f::kZero;
        APROPERTY()
        f32 _wind_speed = 0.0f;
        APROPERTY()
        f32 _wind_gust_strength = 0.0f;
        APROPERTY()
        f32 _wind_override_weight = 0.0f;
        APROPERTY()
        f32 _override_weight = 0.0f;
        // Render appearance; precipitation remains the normalized weather quantity.
        APROPERTY()
        f32 _snow_particle_density_multiplier = Snowfall::kDefaultDensityMultiplier;
        APROPERTY()
        f32 _snow_particle_size_m = Snowfall::kDefaultSizeMeters;
        APROPERTY()
        f32 _snow_fall_speed_mps = Snowfall::kDefaultFallSpeedMps;
        APROPERTY()
        f32 _snow_flutter_amplitude_m = Snowfall::kDefaultFlutterMeters;
        APROPERTY()
        bool _snow_3d_tumbling = false; // optional dedicated world-space Quad
        APROPERTY()
        bool _snowflake_lighting = true; // disable only for low-cost unlit flakes
    };

}
