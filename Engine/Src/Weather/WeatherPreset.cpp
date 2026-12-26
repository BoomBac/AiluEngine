#include "Weather/WeatherPreset.h"
#include "Weather/WeatherBindings.h"
#include <algorithm>
#include <cmath>

namespace Ailu
{
    void WeatherPreset::SetSettings(const WeatherPresetSettings &settings)
    {
        _settings = settings;
        _settings._state = WeatherBindings::Sanitize(settings._state);
        const auto positive = [](f32 v) { return std::isfinite(v) ? std::max(0.0f,v) : 0.0f; };
        _settings._default_transition_seconds = positive(settings._default_transition_seconds);
        _settings._accumulation_rate = positive(settings._accumulation_rate);
        _settings._melt_rate = positive(settings._melt_rate);
    }
}

