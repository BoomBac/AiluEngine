#pragma once

#include "Animation/AnimationAuthoring.h"

namespace Ailu::AnimationAuthoring
{
    enum class ETrimEventRule : u8
    {
        kKeepWindow,
        kDrop
    };

    struct ClipTrimOptions
    {
        f32 _start_seconds = 0.0f;
        f32 _end_seconds = 0.0f;
        bool _loop = false;
        ETrimEventRule _event_rule = ETrimEventRule::kKeepWindow;
    };

    struct ClipTrimReport
    {
        f32 _duration_seconds = 0.0f;
        f32 _terminal_source_seconds = 0.0f;
        u32 _guard_key_count = 0u;
        u32 _output_key_count = 0u;
        u32 _kept_event_count = 0u;
        u32 _dropped_event_count = 0u;
    };

    // Playback interval [start,end). Skeleton channels retain the minimal bracketing keys to preserve native NLerp exactly.
    // Sprite terminal holds the final frame inside the interval; event window is inclusive start, exclusive end.
    // Existing artifact stores linear keys only: non-linear multi-key channels are explicitly unsupported.
    // Pure candidate construction: source, resolver assets and both outputs remain unchanged on failure.
    AILU_API Result TrimClip(const AnimationClip &source, const ClipTrimOptions &options, const AssetResolver &resolve,
                            Ref<AnimationClip> &out, ClipTrimReport &report);
}
