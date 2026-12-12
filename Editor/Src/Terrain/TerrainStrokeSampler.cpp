#include "Terrain/TerrainStrokeSampler.h"
#include <algorithm>
#include <cmath>

namespace Ailu::Editor
{
    namespace
    {
        constexpr f32 kTimeEpsilon = 1e-6f;

        bool Fail(String *error, const String &message)
        {
            if (error)
                *error = message;
            return false;
        }
    }

    void TerrainStrokeSampler::Begin(Math::Vector2f position)
    {
        _last_position = position;
        _slice_start_position = position;
        _remainder = 0.0f;
        _max_distance = 0.0f;
        _last_flags = 0u;
        _has_position = true;
        _has_samples = false;
    }

    bool TerrainStrokeSampler::BreakPath(Vector<TerrainStrokeSample> &samples, String *error)
    {
        if (_has_position && _remainder > kTimeEpsilon &&
            !EmitPath(_slice_start_position, _last_position, _remainder, _max_distance, _last_flags, samples, error))
            return false;
        _remainder = 0.0f;
        _has_position = false;
        if (error)
            error->clear();
        return true;
    }

    bool TerrainStrokeSampler::EmitPath(Math::Vector2f start, Math::Vector2f end, f32 duration, f32 max_distance, u8 flags,
                                         Vector<TerrainStrokeSample> &samples, String *error)
    {
        const Math::Vector2f delta(end.x - start.x, end.y - start.y);
        const f32 distance = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        if (!std::isfinite(distance) || !std::isfinite(duration) || duration <= 0.0f ||
            !std::isfinite(max_distance) || max_distance <= 0.0f)
            return Fail(error, "Terrain stroke sampler received non-finite path or timing data");
        const u32 count = std::max(1u, static_cast<u32>(std::ceil(distance / max_distance)));
        if (samples.size() > kMaxSamples || count > kMaxSamples - samples.size())
            return Fail(error, "Terrain stroke sample limit reached; the accepted prefix can be committed");
        const f32 step_duration = duration / count;
        for (u32 index = 0u; index < count; ++index)
        {
            const f32 fraction = (static_cast<f32>(index) + 0.5f) / count;
            const f32 sample_duration = index + 1u == count ? duration - step_duration * index : step_duration;
            samples.push_back({Math::Vector2f(start.x + delta.x * fraction, start.y + delta.y * fraction), sample_duration, flags});
        }
        _has_samples = true;
        if (error)
            error->clear();
        return true;
    }

    bool TerrainStrokeSampler::AddFrame(Math::Vector2f position, f32 delta_time, f32 max_distance, u8 flags,
                                        Vector<TerrainStrokeSample> &samples, String *error)
    {
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(delta_time) || delta_time < 0.0f ||
            !std::isfinite(max_distance) || max_distance <= 0.0f)
            return Fail(error, "Terrain stroke sampler received invalid frame input");
        if (!_has_position)
        {
            _last_position = position;
            _slice_start_position = position;
            _remainder = 0.0f;
            _max_distance = max_distance;
            _last_flags = flags;
            _has_position = true;
            return true;
        }
        _max_distance = max_distance;
        _last_flags = flags;
        if (delta_time > kMaxFrameDeltaSeconds)
        {
            // Suspension time is discarded. Rebase the path so the resume position cannot bridge the pause.
            _last_position = position;
            _slice_start_position = position;
            _remainder = 0.0f;
            return true;
        }
        if (delta_time == 0.0f)
        {
            _last_position = position;
            return true;
        }

        const Math::Vector2f frame_start = _last_position;
        f32 frame_consumed = 0.0f;
        f32 frame_remaining = delta_time;
        while (_remainder + frame_remaining >= kFixedStepSeconds)
        {
            const f32 needed = kFixedStepSeconds - _remainder;
            frame_consumed += needed;
            const f32 frame_fraction = std::clamp(frame_consumed / delta_time, 0.0f, 1.0f);
            const Math::Vector2f boundary(frame_start.x + (position.x - frame_start.x) * frame_fraction,
                                          frame_start.y + (position.y - frame_start.y) * frame_fraction);
            if (!EmitPath(_slice_start_position, boundary, kFixedStepSeconds, max_distance, flags, samples, error))
                return false;
            _slice_start_position = boundary;
            _remainder = 0.0f;
            frame_remaining = std::max(0.0f, delta_time - frame_consumed);
        }
        _remainder += frame_remaining;
        _last_position = position;
        if (error)
            error->clear();
        return true;
    }

    bool TerrainStrokeSampler::Finish(Math::Vector2f position, f32 max_distance, u8 flags,
                                      Vector<TerrainStrokeSample> &samples, String *error)
    {
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(max_distance) || max_distance <= 0.0f)
            return Fail(error, "Terrain stroke sampler received invalid release input");
        if (!_has_position)
            return true;
        f32 duration = _remainder > kTimeEpsilon ? _remainder : 0.0f;
        const Math::Vector2f delta(position.x - _slice_start_position.x, position.y - _slice_start_position.y);
        const f32 distance = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        if (duration <= 0.0f && !_has_samples)
            duration = kFixedStepSeconds;
        if (duration > 0.0f && !EmitPath(_slice_start_position, position, duration, max_distance, flags, samples, error))
            return false;
        _has_position = false;
        _remainder = 0.0f;
        if (error)
            error->clear();
        return true;
    }
}
