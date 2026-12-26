#pragma once
#include "Weather/WeatherTypes.h"
namespace Ailu::WeatherBindings
{
    AILU_API WeatherState Sanitize(const WeatherState &state);
    AILU_API Math::Vector3f BlendDirection(Math::Vector3f from, Math::Vector3f to, f32 weight);
    AILU_API WeatherState Interpolate(const WeatherState &from, const WeatherState &to, f32 weight);
    AILU_API WeatherRuntimeSnapshot BuildSnapshot(const WeatherState &state);
}

