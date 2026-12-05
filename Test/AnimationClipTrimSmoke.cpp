#include "AnimationRuntimeFixture.h"
#include "Animation/AnimationClipTrim.h"
#include "Assets/AnimationClipArtifact.h"

#include <limits>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    namespace Authoring = AnimationAuthoring;

    Authoring::AssetResolver Resolver()
    {
        return [](const Guid &guid) -> Ref<Object>
        {
            const auto *asset = ResourceMgr::Get().GetAsset(guid);
            return asset != nullptr ? asset->_p_obj : nullptr;
        };
    }

    Vector<u8> Bytes(const AnimationClip &clip)
    {
        AnimationClipArtifact artifact;
        Check(BuildAnimationClipArtifact(clip, artifact), "existing native artifact builder accepts the Clip");
        Vector<u8> bytes;
        Check(SerializeAnimationClipArtifact(artifact, {}, bytes), "existing artifact serializer persists the native candidate");
        return bytes;
    }

    void PoseOracle(const AnimationClip &clip, f32 source_start, f32 duration)
    {
        const auto &track = clip.GetTrackAtIndex(0u);
        for (u32 index = 0u; index <= 4u; ++index)
        {
            const f32 time = duration * static_cast<f32>(index) / 4.0f;
            const f32 source_time = source_start + time;
            const auto actual = track.Evaluate(Transform{}, time, false);
            constexpr f32 kSin45 = 0.7071067811865475f;
            const f32 raw_y = source_time * kSin45;
            const f32 raw_w = 1.0f - source_time + source_time * kSin45;
            const f32 length = std::sqrt(raw_y * raw_y + raw_w * raw_w);
            Check(Near(actual._position.x, source_time) && Near(actual._scale.x, 2.0f),
                "0/25/50/75/100 percent pose matches independent linear position and sparse scale oracle");
            Check(Near(actual._rotation.y, raw_y / length) && Near(actual._rotation.w, raw_w / length),
                "guarded native NLerp matches independent raw-linear quaternion oracle, including cut boundaries");
        }
    }

    void RunTrimChecks(const Assets &assets)
    {
        auto source = MakeRef<AnimationClip>();
        source->CopyFrom(*ResourceMgr::Get().GetRef<AnimationClip>(assets._skeleton_clip));
        auto &track = (*source)[0u];
        auto &rotation = track.GetRotationTrack();
        rotation.Resize(2u);
        rotation[0u] = TrackHelpers::FromQuaternion(Quaternion::Identity());
        rotation[1u] = TrackHelpers::FromQuaternion(Quaternion(0.0f, 0.7071067811865475f, 0.0f, 0.7071067811865475f));
        rotation[1u]._time = 1.0f;
        auto &scale = track.GetScaleTrack();
        scale.Resize(1u);
        scale[0u] = TrackHelpers::FromVector(Vector3f(2.0f, 2.0f, 2.0f));
        source->Events().clear();
        for (const f32 time : {0.0f, 0.15f, 0.5f, 0.85f, 1.0f})
            source->AddEvent({time, static_cast<u32>(time * 100.0f), EAnimationEventKind::kGameplay});
        const auto before = Bytes(*source);
        Authoring::ClipTrimOptions options{0.15f, 0.85f, false, Authoring::ETrimEventRule::kKeepWindow};
        Ref<AnimationClip> clipped;
        Authoring::ClipTrimReport report;
        Check(Authoring::TrimClip(*source, options, Resolver(), clipped, report).Succeeded(), "real editable Skeleton Clip range creates a pure candidate");
        Check(clipped != nullptr && Near(clipped->Duration(), 0.7f) && Near(clipped->GetStartTime(), 0.0f) &&
            Near(clipped->GetEndTime(), 0.7f) && !clipped->IsLooping(), "output playback metadata uses the requested range and explicit loop semantic");
        Check(clipped->SkeletonGuid() == source->SkeletonGuid() && clipped->PreviewMeshGuid() == source->PreviewMeshGuid() &&
            clipped->GetRootMotionSettings()._root_bone_name == "Root" && clipped->GetRootMotionSettings()._enabled,
            "skeleton identity, preview binding and actual root-motion configuration survive the trim");
        Check(clipped->Size() == 1u && clipped->GetIdAtIndex(0u) == 0u && clipped->GetTrackAtIndex(0u).GetScaleTrack().Size() == 1u,
            "native joint IDs and sparse single-key channel semantics are retained");
        Check(report._guard_key_count == 4u && report._output_key_count == 5u,
            "minimal bracketing position and quaternion keys preserve the native curve without a replacement evaluator");
        Check(clipped->Events().size() == 2u && Near(clipped->Events()[0u]._time, 0.0f) && Near(clipped->Events()[1u]._time, 0.35f) &&
            clipped->Events()[0u]._event_id == 15u && clipped->Events()[1u]._event_id == 50u && report._dropped_event_count == 3u,
            "inclusive-start exclusive-end event policy shifts only retained actual IDs/kinds");
        PoseOracle(*clipped, 0.15f, 0.7f);
        auto root = source->GetRootMotionSettings();
        root._root_bone_index = 0;
        const auto delta = clipped->ExtractRootMotion(0.0f, clipped->Duration(), root, false);
        Check(Near(std::sqrt(delta._translation.x * delta._translation.x + delta._translation.z * delta._translation.z), 0.7f),
            "trimmed actual root-motion translation magnitude follows the independent range length oracle");
        const auto original_delta = source->ExtractRootMotion(0.15f, 0.85f, root, false);
        Check(Near(delta._translation.x, original_delta._translation.x) && Near(delta._translation.z, original_delta._translation.z) &&
            Near(std::abs(Quaternion::Dot(delta._rotation, original_delta._rotation)), 1.0f),
            "existing root-motion sampler preserves relative source motion at the same range boundaries");
        AnimationClipArtifact artifact;
        Check(BuildAnimationClipArtifact(*clipped, artifact), "candidate uses the unchanged Cook artifact representation");
        const auto encoded = Bytes(*clipped);
        AnimationClipArtifact restored;
        Check(DeserializeAnimationClipArtifact(encoded, {}, restored), "persisted artifact decodes through the production format");
        const auto loaded = CreateAnimationClipFromArtifact(restored);
        Check(loaded != nullptr && Near(loaded->Duration(), 0.7f), "normal artifact load retains the clipped playable interval");
        PoseOracle(*loaded, 0.15f, 0.7f);
        Check(Bytes(*source) == before, "source Clip bytes/metadata/events are unchanged after candidate creation and artifact roundtrip");
        options._event_rule = Authoring::ETrimEventRule::kDrop;
        options._loop = true;
        Ref<AnimationClip> dropped;
        Authoring::ClipTrimReport drop_report;
        Check(Authoring::TrimClip(*source, options, Resolver(), dropped, drop_report).Succeeded() && dropped->Events().empty() && dropped->IsLooping(),
            "explicit drop-events and loop options do not inherit controller-state looping");
        auto sentinel = MakeRef<AnimationClip>();
        auto output = sentinel;
        Authoring::ClipTrimReport unchanged;
        unchanged._guard_key_count = 777u;
        for (const auto range : {Vector2f(-1.0f, 0.5f), Vector2f(0.7f, 0.2f), Vector2f(0.0f, 2.0f),
                                Vector2f(0.0f, 0.000001f), Vector2f(std::numeric_limits<f32>::quiet_NaN(), 0.5f)})
        {
            options._start_seconds = range.x;
            options._end_seconds = range.y;
            Check(!Authoring::TrimClip(*source, options, Resolver(), output, unchanged).Succeeded() && output == sentinel &&
                unchanged._guard_key_count == 777u, "invalid finite/range/minimum-duration input leaves both output values untouched");
        }
        options = {0.15f, 0.85f, false, Authoring::ETrimEventRule::kKeepWindow};
        rotation.SetInterpolation(EInterpolationType::kCubic);
        const auto unsupported = Authoring::TrimClip(*source, options, Resolver(), output, unchanged);
        Check(!unsupported.Succeeded() && output == sentinel && rotation.InterpolationType() == EInterpolationType::kCubic &&
            std::any_of(unsupported._diagnostics.begin(), unsupported._diagnostics.end(), [](const auto &value)
                { return value._code == "unsupported_interpolation"; }),
            "nonlinear channel is explicitly unsupported rather than silently damaged by the linear artifact");
        rotation.SetInterpolation(EInterpolationType::kLinear);
        const auto sprite = ResourceMgr::Get().GetRef<AnimationClip>(assets._idle);
        options = {0.25f, 0.75f, false, Authoring::ETrimEventRule::kKeepWindow};
        Ref<AnimationClip> flipbook;
        Authoring::ClipTrimReport sprite_report;
        Check(Authoring::TrimClip(*sprite, options, Resolver(), flipbook, sprite_report).Succeeded(),
            "real Sprite flipbook produces a native trimmed asset candidate");
        const auto &frames = sprite->SpriteTrack().Frames();
        constexpr u32 kExpectedIndices[] = {0u, 1u, 1u, 1u, 2u};
        for (u32 index = 0u; index <= 4u; ++index)
            Check(flipbook->SpriteTrack().Sample(0.5f * static_cast<f32>(index) / 4.0f, 0.5f, false) == frames[kExpectedIndices[index]]._sprite,
                "trimmed 0/25/50/75/100 percent Sprite frame follows predetermined frame-index oracle without loop-end wrap");
        options = {0.0f, frames[1u]._time, false, Authoring::ETrimEventRule::kDrop};
        Check(Authoring::TrimClip(*sprite, options, Resolver(), flipbook, sprite_report).Succeeded() &&
            flipbook->SpriteTrack().Sample(flipbook->Duration(), flipbook->Duration(), false) == frames[0u]._sprite &&
            sprite_report._terminal_source_seconds < frames[1u]._time,
            "exact Sprite end-key boundary holds the final frame inside the declared half-open source interval");
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    std::cout << std::unitbuf;
    try
    {
        Environment environment(CheckRoot(argc, argv));
        environment.Initialize();
        {
            Assets assets;
            assets.Create();
            RunTrimChecks(assets);
        }
        std::ofstream("report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}";
        std::cout << "AnimationClipTrimSmoke checks=" << s_checks << " result=PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AnimationClipTrimSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
