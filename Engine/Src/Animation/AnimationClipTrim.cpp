#include "Animation/AnimationClipTrim.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Ailu::AnimationAuthoring
{
    namespace
    {
        constexpr u32 kMaxTrimKeys = 262144u;
        constexpr u32 kMaxTrimTracks = 4096u;
        constexpr f32 kMinTrimSeconds = 0.00001f;

        template<typename T, u32 N>
        bool CheckChannel(const Track<T, N> &track, const String &path, u64 &key_count, Result &result)
        {
            key_count += track.Size();
            if (key_count > kMaxTrimKeys)
            {
                result.Error("capacity_exceeded", path, "Trim source exceeds the bounded key budget.");
                return false;
            }
            if (track.Size() > 1u && track.InterpolationType() != EInterpolationType::kLinear)
            {
                result.Error("unsupported_interpolation", path, "The current saved Clip artifact preserves linear keys only.");
                return false;
            }
            for (u32 index = 0u; index < track.Size(); ++index)
            {
                if (!std::isfinite(track[index]._time) || (index != 0u && track[index]._time <= track[index - 1u]._time))
                {
                    result.Error("unsupported_key_layout", path, "Trim requires finite strictly increasing channel key times.");
                    return false;
                }
            }
            return true;
        }

        template<typename T, u32 N>
        void CopyWindow(const Track<T, N> &source, Track<T, N> &target, f32 start, f32 end, ClipTrimReport &report)
        {
            target.SetInterpolation(EInterpolationType::kLinear);
            if (source.Size() == 0u)
                return;
            if (source.Size() == 1u)
            {
                target.Resize(1u);
                target[0u] = source[0u];
                target[0u]._time = 0.0f;
                ++report._output_key_count;
                return;
            }
            u32 first = 0u;
            while (first < source.Size() && source[first]._time < start)
                ++first;
            if (first == source.Size())
                --first;
            else if (first != 0u && source[first]._time > start)
                --first;
            u32 last = first;
            while (last + 1u < source.Size() && source[last]._time < end)
                ++last;
            target.Resize(last - first + 1u);
            for (u32 index = first; index <= last; ++index)
            {
                auto &key = target[index - first];
                key = source[index];
                key._time -= start;
                if (key._time < 0.0f || key._time > end - start)
                    ++report._guard_key_count;
                ++report._output_key_count;
            }
        }

        bool SameBoundary(const Transform &a, const Transform &b)
        {
            const auto scalar_near = [](f32 x, f32 y)
            {
                return std::isfinite(x) && std::isfinite(y) && std::abs(x - y) <= 0.0001f * std::max({1.0f, std::abs(x), std::abs(y)});
            };
            const auto vector_near = [&](const Vector3f &x, const Vector3f &y)
            {
                return scalar_near(x.x, y.x) && scalar_near(x.y, y.y) && scalar_near(x.z, y.z);
            };
            const auto &x = a._rotation;
            const auto &y = b._rotation;
            const bool rotation_near =
                (scalar_near(x.x, y.x) && scalar_near(x.y, y.y) && scalar_near(x.z, y.z) && scalar_near(x.w, y.w)) ||
                (scalar_near(x.x, -y.x) && scalar_near(x.y, -y.y) && scalar_near(x.z, -y.z) && scalar_near(x.w, -y.w));
            return vector_near(a._position, b._position) && vector_near(a._scale, b._scale) && rotation_near;
        }
    }

    Result TrimClip(const AnimationClip &source, const ClipTrimOptions &options, const AssetResolver &resolve,
                    Ref<AnimationClip> &out, ClipTrimReport &report)
    {
        Result result;
        const f32 start = options._start_seconds;
        const f32 end = options._end_seconds;
        if (!std::isfinite(start) || !std::isfinite(end) || start < 0.0f || end > source.Duration() || end - start < kMinTrimSeconds)
        {
            result.Error("invalid_range", "range", "Expected finite playback seconds 0 <= start < end <= duration, with at least 10us duration.");
            return result;
        }
        if (source.Size() > kMaxTrimTracks || source.SpriteTrack().Frames().size() + source.Events().size() > kMaxTrimKeys)
        {
            result.Error("capacity_exceeded", "source", "Trim source exceeds the bounded track/frame/event budget.");
            return result;
        }
        if (options._event_rule != ETrimEventRule::kKeepWindow && options._event_rule != ETrimEventRule::kDrop)
        {
            result.Error("invalid_event_rule", "event_rule", "Expected keep_window or drop.");
            return result;
        }
        result = Validate(source, resolve);
        if (!result.Succeeded())
            return result;
        u64 key_count = 0u;
        std::unordered_set<u16> ids;
        for (u32 index = 0u; index < source.Size(); ++index)
        {
            const auto &track = source.GetTrackAtIndex(index);
            const String path = "tracks[" + std::to_string(index) + "]";
            if (!ids.insert(track.GetId()).second)
                result.Error("unsupported_key_layout", path, "Trim requires unique native joint IDs.");
            CheckChannel(track.GetPositionTrack(), path + ".position", key_count, result);
            CheckChannel(track.GetRotationTrack(), path + ".rotation", key_count, result);
            CheckChannel(track.GetScaleTrack(), path + ".scale", key_count, result);
        }
        if (!result.Succeeded())
            return result;
        const f32 duration = end - start;
        const f64 frames = std::ceil(static_cast<f64>(duration) * source.FrameRate());
        if (!std::isfinite(frames) || frames > std::numeric_limits<u32>::max())
        {
            result.Error("invalid_duration", "frame_count", "Trim duration and source rate exceed supported frame metadata.");
            return result;
        }
        auto candidate = MakeRef<AnimationClip>();
        candidate->Name(source.Name() + "_trim");
        candidate->Duration(duration);
        candidate->StartTime(0.0f);
        candidate->EndTime(duration);
        candidate->FrameRate(source.FrameRate());
        candidate->FrameDuration(source.FrameDuration());
        candidate->FrameCount(std::max(1u, static_cast<u32>(frames)));
        candidate->IsLooping(options._loop);
        candidate->SkeletonGuid(source.SkeletonGuid());
        candidate->PreviewMeshGuid(source.PreviewMeshGuid());
        candidate->SetRootMotionSettings(source.GetRootMotionSettings());
        ClipTrimReport summary;
        summary._duration_seconds = duration;
        summary._terminal_source_seconds = source.SpriteTrack().Empty() ? end : std::nextafter(end, start);
        for (u32 index = 0u; index < source.Size(); ++index)
        {
            const auto &track = source.GetTrackAtIndex(index);
            auto &trimmed = (*candidate)[track.GetId()];
            CopyWindow(track.GetPositionTrack(), trimmed.GetPositionTrack(), start, end, summary);
            CopyWindow(track.GetRotationTrack(), trimmed.GetRotationTrack(), start, end, summary);
            CopyWindow(track.GetScaleTrack(), trimmed.GetScaleTrack(), start, end, summary);
            if (!SameBoundary(track.Evaluate(Transform{}, start, false), trimmed.Evaluate(Transform{}, 0.0f, false)) ||
                !SameBoundary(track.Evaluate(Transform{}, end, false), trimmed.Evaluate(Transform{}, duration, false)))
                result.Error("unsupported_boundary", "tracks", "Native boundary samples cannot be preserved within float precision for this range.");
        }
        if (!source.SpriteTrack().Empty())
        {
            candidate->SpriteTrack().AddFrame({0.0f, source.SpriteTrack().Sample(start, source.Duration(), false)});
            ++summary._output_key_count;
            for (const auto &frame : source.SpriteTrack().Frames())
            {
                if (frame._time > start && frame._time < end)
                {
                    candidate->SpriteTrack().AddFrame({frame._time - start, frame._sprite});
                    ++summary._output_key_count;
                }
            }
        }
        for (const auto &event : source.Events())
        {
            if (options._event_rule == ETrimEventRule::kKeepWindow && event._time >= start && event._time < end)
            {
                auto shifted = event;
                shifted._time -= start;
                candidate->AddEvent(shifted);
                ++summary._kept_event_count;
            }
            else
                ++summary._dropped_event_count;
        }
        if (result.Succeeded())
        {
            auto valid = Validate(*candidate, resolve);
            if (!valid.Succeeded())
                return valid;
            out = std::move(candidate);
            report = summary;
        }
        return result;
    }
}
