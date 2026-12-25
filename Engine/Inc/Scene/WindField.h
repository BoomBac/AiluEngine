#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/VectorMath.hpp"

#include <algorithm>
#include <cmath>

namespace Ailu
{
    using Math::Vector3f;

    // Immutable-by-value wind contract consumed by CPU particles and render preparation.
    struct WindFieldSnapshot
    {
        bool _has_global_wind = false;
        Vector3f _direction = Vector3f::kZero;
        f32 _speed = 0.0f;
        f32 _gust_strength = 0.0f;
        f32 _gust_frequency = 0.0f;
        f32 _gust_spatial_frequency = 0.0f;
        f32 _turbulence = 0.0f;
        f32 _cloud_speed_scale = 0.0f;
        Vector3f _cur_advection = Vector3f::kZero;
        Vector3f _prev_advection = Vector3f::kZero;
        // Integrated with the step's cloud speed scale, not rescaled retroactively.
        Vector3f _cloud_advection = Vector3f::kZero;
        f32 _cur_gust_phase = 0.0f;
        f32 _prev_gust_phase = 0.0f;
    };

    // The instance starts at its authored pose when following becomes active.
    struct CloudWindFollowState
    {
        bool _active = false;
        Vector3f _anchor = Vector3f::kZero;

        Vector3f Resolve(const WindFieldSnapshot &wind, bool follow)
        {
            if (!follow)
            {
                _active = false;
                return Vector3f::kZero;
            }
            if (!_active)
            {
                _anchor = wind._cloud_advection;
                _active = true;
            }
            return wind._cloud_advection - _anchor;
        }
    };

    inline void AdvanceCloudWind(WindFieldSnapshot &wind, const Vector3f &step)
    {
        wind._cloud_advection.x += step.x * wind._cloud_speed_scale;
        wind._cloud_advection.z += step.z * wind._cloud_speed_scale;
    }

    struct WindFieldSample
    {
        Vector3f _velocity = Vector3f::kZero;
        f32 _turbulence = 0.0f;
    };

    inline Vector3f NormalizeWindDirection(const Vector3f &direction)
    {
        if (!std::isfinite(direction.x) || !std::isfinite(direction.y) || !std::isfinite(direction.z))
            return Vector3f::kZero;
        constexpr f32 kMinLengthSq = 1e-12f;
        const f32 length_sq = direction.x * direction.x + direction.y * direction.y + direction.z * direction.z;
        if (!std::isfinite(length_sq) || length_sq <= kMinLengthSq)
            return Vector3f::kZero;
        return direction * (1.0f / std::sqrt(length_sq));
    }

    // Pure CPU query: deterministic, continuous and independent of platform/graphics state.
    inline WindFieldSample EvaluateGlobalWind(const WindFieldSnapshot &snapshot, const Vector3f &world_pos)
    {
        WindFieldSample sample{};
        if (!snapshot._has_global_wind)
            return sample;
        if (!std::isfinite(world_pos.x) || !std::isfinite(world_pos.y) || !std::isfinite(world_pos.z))
            return sample;

        const Vector3f direction = NormalizeWindDirection(snapshot._direction);
        if (Math::SqrMagnitude(direction) <= 0.5f)
            return sample;

        const auto non_negative = [](f32 value)
        {
            return std::isfinite(value) && value > 0.0f ? value : 0.0f;
        };
        const auto finite_vector = [](const Vector3f &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z)
                ? value : Vector3f::kZero;
        };

        const f32 speed = non_negative(snapshot._speed);
        const f32 gust_strength = non_negative(snapshot._gust_strength);
        const f32 gust_spatial_frequency = non_negative(snapshot._gust_spatial_frequency);
        const f32 turbulence = non_negative(snapshot._turbulence);
        const f32 gust_phase = std::isfinite(snapshot._cur_gust_phase) ? snapshot._cur_gust_phase : 0.0f;
        const Vector3f advected_pos = world_pos - finite_vector(snapshot._cur_advection);

        const f32 spatial_phase = Math::DotProduct(advected_pos, direction) * gust_spatial_frequency;
        const f32 gust_wave = std::sin(gust_phase + spatial_phase);
        const f32 gust_scale = std::max(0.0f, 1.0f + gust_strength * gust_wave);
        const f32 current_speed = speed * gust_scale;
        Vector3f velocity = direction * current_speed;

        if (turbulence > 0.0f && current_speed > 0.0f)
        {
            Vector3f side = Math::CrossProduct(Vector3f::kUp, direction);
            if (Math::SqrMagnitude(side) < 1e-6f)
                side = Math::CrossProduct(Vector3f::kRight, direction);
            side = NormalizeWindDirection(side);
            const Vector3f lift = NormalizeWindDirection(Math::CrossProduct(direction, side));
            const f32 side_phase = gust_phase * 1.7f + Math::DotProduct(advected_pos, side) * gust_spatial_frequency * 1.3f;
            const f32 lift_phase = gust_phase * 2.3f + Math::DotProduct(advected_pos, lift) * gust_spatial_frequency * 1.1f;
            const f32 amplitude = current_speed * turbulence * 0.25f;
            velocity += side * (std::sin(side_phase) * amplitude);
            velocity += lift * (std::cos(lift_phase) * amplitude * 0.6f);
        }

        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z))
            return sample;
        sample._velocity = velocity;
        sample._turbulence = turbulence;
        return sample;
    }
}// namespace Ailu
