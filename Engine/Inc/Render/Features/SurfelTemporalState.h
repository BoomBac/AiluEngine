#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Ailu::Render
{
    // Feature-local presentation time. Integer subtraction preserves short intervals across tick wrap.
    struct SurfelTemporalState
    {
        static constexpr double kTicksPerSecond = 4096.0;
        uint64_t _frame = ~uint64_t(0);
        double _ticks = 0.0;
        float _delta_seconds = 0.0f;

        bool Advance(uint64_t frame, float delta_seconds)
        {
            if (_frame == frame) return false;
            const bool contiguous = _frame != ~uint64_t(0) && frame == _frame + 1u;
            _frame = frame;
            _delta_seconds = contiguous && std::isfinite(delta_seconds) ? std::clamp(delta_seconds, 0.0f, 0.25f) : 0.0f;
            _ticks = std::fmod(_ticks + static_cast<double>(_delta_seconds) * kTicksPerSecond, 4294967296.0);
            return true;
        }

        uint32_t Tick() const { return static_cast<uint32_t>(_ticks); }
    };
}
