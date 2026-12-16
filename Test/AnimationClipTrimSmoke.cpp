#include <algorithm>
#include "Framework/Common/StringConversion.h"
#include <fstream>
#include <iostream>
#include "AnimationRuntimeFixture.h"
#include "Animation/Clip.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Animation/AnimationClipTrim.h"
#include "Assets/AnimationClipArtifact.h"
#include "BuildPipeline/CookPipeline.h"

#include <iterator>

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
            return AssetSystem::Get().GetHandle<Object>(guid).ResolveMutableSnapshot();
        };
    }

    AssetArtifactKey FixtureArtifactKey()
    {
        AssetArtifactKey key;
        key._importer_version = kAnimationClipImporterVersion;
        key._artifact_version = kAnimationClipArtifactVersion;
        return key;
    }

    Vector<u8> Bytes(const AnimationClip &clip)
    {
        AnimationClipArtifact artifact;
        Check(BuildAnimationClipArtifact(clip, artifact), "existing native artifact builder accepts the Clip");
        Vector<u8> bytes;
        Check(SerializeAnimationClipArtifact(artifact, FixtureArtifactKey(), bytes), "existing artifact serializer persists the native candidate");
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
        source->CopyFrom(*AssetSystem::Get().GetHandle<AnimationClip>(assets._skeleton_clip).ResolveMutableSnapshot());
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
        // RootMotion is expressed relative to the first root transform, including its inverse scale and inverse yaw.
        // The fixture root scale is2: the old0.7 world-space expectation was incorrect and was never reached/passed.
        constexpr f32 kSin45 = 0.7071067811865475f;
        const f32 raw_y = 0.15f * kSin45;
        const f32 raw_w = 1.0f - 0.15f + 0.15f * kSin45;
        const f32 length = std::sqrt(raw_y * raw_y + raw_w * raw_w);
        const f32 qy = raw_y / length;
        const f32 qw = raw_w / length;
        const f32 expected_distance = (0.85f - 0.15f) / 2.0f;
        const f32 expected_x = expected_distance * (1.0f - 2.0f * qy * qy);
        const f32 expected_z = expected_distance * 2.0f * qy * qw;
        Check(Near(std::sqrt(delta._translation.x * delta._translation.x + delta._translation.z * delta._translation.z), expected_distance) &&
            Near(delta._translation.x, expected_x) && Near(delta._translation.y, 0.0f) && Near(delta._translation.z, expected_z),
            "trimmed local RootMotion matches independent inverse-scale/inverse-start-yaw x/z/y0 and0.35 magnitude oracles");
        const auto original_delta = source->ExtractRootMotion(0.15f, 0.85f, root, false);
        Check(Near(delta._translation.x, original_delta._translation.x) && Near(delta._translation.z, original_delta._translation.z) &&
            Near(std::abs(Quaternion::Dot(delta._rotation, original_delta._rotation)), 1.0f),
            "existing root-motion sampler preserves relative source motion at the same range boundaries");
        AnimationClipArtifact artifact;
        Check(BuildAnimationClipArtifact(*clipped, artifact), "candidate uses the unchanged Cook artifact representation");
        const auto encoded = Bytes(*clipped);
        AnimationClipArtifact restored;
        Check(DeserializeAnimationClipArtifact(encoded, FixtureArtifactKey(), restored), "persisted artifact decodes through the production format");
        const auto loaded = CreateAnimationClipFromArtifact(restored);
        Check(loaded != nullptr && Near(loaded->Duration(), 0.7f), "normal artifact load retains the clipped playable interval");
        PoseOracle(*loaded, 0.15f, 0.7f);
        const Guid trimmed_guid = Save("TrimmedCook", clipped);
        Build::BuildGraphResult graph;
        graph._success = true;
        for (const Guid &guid : {trimmed_guid, assets._skeleton})
        {
            const auto saved = AssetSystem::Get().Database().Find(guid);
            Check(saved && saved->_type != nullptr, "Cook closure resolves real persisted native identities");
            Build::BuildAssetNode node;
            node._guid = guid;
            node._domain = EAssetDomain::kProject;
            node._type = AssetTypeName(saved->_type);
            node._logical_path = ToWChar(saved->_uri);
            Vector<Build::BuildDiagnostic> diagnostics;
            Check(Build::BuildAssetGraphCollector::CollectDocumentReferences(AssetSystem::GetResSysPath(saved->_uri).wstring(), node, diagnostics),
                  "production graph extractor reads real trimmed Clip/Skeleton documents");
            if (guid == trimmed_guid)
                Check(std::any_of(node._references.begin(), node._references.end(), [&](const auto &reference)
                      { return reference._guid == assets._skeleton; }), "trimmed Clip retains its real Skeleton Cook closure reference");
            graph._nodes.push_back(std::move(node));
        }
        Build::CookRequest cook;
        cook._project_asset_root = (std::filesystem::current_path() / "project/Assets").wstring();
        cook._engine_asset_root = (std::filesystem::current_path() / "Engine").wstring();
        cook._project_library_root = (std::filesystem::current_path() / "project/Library").wstring();
        cook._intermediate_root = (std::filesystem::current_path() / "trim-cook").wstring();
        cook._platform = "windows_x64";
        cook._configuration = "debug";
        const auto cooked = Build::CookPipeline::Execute(graph, cook);
        Check(cooked._success, "production CookPipeline accepts the saved guarded-key Clip and Skeleton closure");
        const auto record = std::find_if(cooked._records.begin(), cooked._records.end(), [&](const auto &value) { return value._guid == trimmed_guid; });
        Check(record != cooked._records.end() && record->_is_cooked && record->_has_artifact_key &&
              record->_format == Build::ECookFormat::kAnimationPayload, "actual Cook emits typed animation payload rather than compatibility fallback");
        std::ifstream payload_file(std::filesystem::path(record->_payload_path), std::ios::binary);
        Vector<u8> payload((std::istreambuf_iterator<char>(payload_file)), std::istreambuf_iterator<char>());
        AnimationClipArtifact cooked_artifact;
        Check(!payload.empty() && DeserializeAnimationClipArtifact(payload, record->_artifact_key, cooked_artifact),
              "actual cooked payload decodes with its production artifact key");
        const auto cooked_clip = CreateAnimationClipFromArtifact(cooked_artifact);
        Check(cooked_clip != nullptr && Near(cooked_clip->Duration(), 0.7f) && cooked_clip->SkeletonGuid() == assets._skeleton &&
              cooked_clip->Events().size() == 2u, "actual Cook roundtrip preserves duration, Skeleton and retained events");
        PoseOracle(*cooked_clip, 0.15f, 0.7f);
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
        const auto sprite = AssetSystem::Get().GetHandle<AnimationClip>(assets._idle).ResolveMutableSnapshot();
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
