#pragma once

#include "Animation/Clip.h"
#include "Assets/AnimationClipArtifact.h"

#include <cmath>
#include <utility>

namespace Ailu::Tests
{
    template<typename Check>
    void CheckAnimationEventOrdering(const AnimationClip &valid_prototype, Check check)
    {
        const f32 duration = valid_prototype.Duration();
        check(std::isfinite(duration) && duration > 0.0f, "event ordering fixture uses a finite positive-duration native Clip");
        if (!std::isfinite(duration) || duration <= 0.0f)
            return;
        const f32 early_time = duration * 0.2f;
        const f32 late_time = duration * 0.8f;
        check(early_time < late_time, "event ordering fixture has distinct early and late times");
        if (early_time >= late_time)
            return;
        constexpr u32 kLateId = 4100u;
        constexpr u32 kFirstSameTimeId = 4101u;
        constexpr u32 kSecondSameTimeId = 4102u;
        auto clip = MakeRef<AnimationClip>();
        clip->CopyFrom(valid_prototype);
        clip->Events().clear();
        clip->AddEvent({late_time, kLateId, EAnimationEventKind::kGameplay});
        clip->AddEvent({early_time, kFirstSameTimeId, EAnimationEventKind::kCosmetic});
        clip->AddEvent({early_time, kSecondSameTimeId, EAnimationEventKind::kGameplay});
        const auto matches = [&](const AnimationClip &actual)
        {
            const auto &events = actual.Events();
            return events.size() == 3u && events[0]._time == early_time && events[1]._time == early_time && events[2]._time == late_time &&
                   events[0]._event_id == kFirstSameTimeId && events[1]._event_id == kSecondSameTimeId && events[2]._event_id == kLateId &&
                   events[0]._kind == EAnimationEventKind::kCosmetic && events[1]._kind == EAnimationEventKind::kGameplay &&
                   events[2]._kind == EAnimationEventKind::kGameplay;
        };
        check(matches(*clip), "AddEvent sorts distinct times and preserves insertion order, identity and kind at the same time");
        AssetArtifactKey key;
        key._source_hash = 4103u;
        key._importer_version = kAnimationClipImporterVersion;
        key._artifact_version = kAnimationClipArtifactVersion;
        for (u32 round = 0u; round < 2u; ++round)
        {
            AnimationClipArtifact artifact;
            const bool built = BuildAnimationClipArtifact(*clip, artifact);
            check(built, "event ordering fixture builds the existing Clip artifact");
            if (!built)
                return;
            Vector<u8> bytes;
            const bool saved = SerializeAnimationClipArtifact(artifact, key, bytes);
            check(saved, "event ordering fixture serializes the existing artifact format");
            if (!saved)
                return;
            AnimationClipArtifact decoded;
            const bool loaded = DeserializeAnimationClipArtifact(bytes, key, decoded);
            check(loaded, "event ordering fixture reloads through the actual artifact decoder");
            if (!loaded)
                return;
            auto reopened = CreateAnimationClipFromArtifact(decoded);
            check(reopened != nullptr, "event ordering fixture reconstructs a runtime Clip from the actual artifact");
            if (reopened == nullptr)
                return;
            check(matches(*reopened), "each artifact roundtrip retains ascending times, same-time order and both event kinds");
            clip = std::move(reopened);
        }
    }
}
