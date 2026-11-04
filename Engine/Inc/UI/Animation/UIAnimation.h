#pragma once

#include "Framework/Math/Vector.hpp"

namespace Ailu::UI
{
    enum class EUIAnimProperty : u8
    {
        kTranslationOffset,
        kScaleMultiplier,
        kRotationOffset
    };

    enum class EUIEase : u8
    {
        kLinear,
        kInQuad,
        kOutCubic,
        kInOutCubic
    };

    struct UIAnimationHandle
    {
        u32 _slot = ~0u;
        u64 _generation = 0u;
    };

    // Runtime-only, allocated by an element only when a non-neutral value is first presented.
    struct UITransformPresentation
    {
        Math::Vector2f _translation_offset = Math::Vector2f::kZero;
        Math::Vector2f _scale_multiplier = Math::Vector2f::kOne;
        f32 _rotation_offset = 0.0f;
    };

    struct UIAnimationStats
    {
        size_t _active_count = 0u;
        size_t _evaluated_count = 0u;
        f64 _tick_time_ms = 0.0;
    };
}
