#pragma once

#include "AnimationRuntimeFixture.h"
#include "Animation/AnimationPreviewSample.h"
#include "Assets/AnimationClipArtifact.h"

#include <limits>

namespace Ailu::Tests::AnimationPreviewFixture
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    using namespace Ailu::Tests::AnimationRuntimeFixture;

    inline Vector<u8> ClipBytes(const AnimationClip &clip)
    {
        AnimationClipArtifact artifact;
        Vector<u8> bytes;
        Check(BuildAnimationClipArtifact(clip, artifact) && SerializeAnimationClipArtifact(artifact, {}, bytes),
              "existing artifact serializes the preview source");
        return bytes;
    }

    inline void PreviewChecks(const Assets &assets)
    {
        const AnimationAuthoring::AssetResolver resolve = [](const Guid &guid) -> Ref<Object>
        {
            const Asset *asset = ResourceMgr::Get().GetAsset(guid);
            return asset == nullptr ? nullptr : asset->_p_obj;
        };
        const auto skeletal = std::dynamic_pointer_cast<AnimationClip>(resolve(assets._skeleton_clip));
        const auto sprite = std::dynamic_pointer_cast<AnimationClip>(resolve(assets._idle));
        const auto source_bytes = ClipBytes(*skeletal);
        const auto sprite_bytes = ClipBytes(*sprite);
        Actor runtime(assets._controller, false);
        runtime.Tick(3u);
        const auto runtime_before = runtime.Snapshot();
        const u64 scene_revision = runtime._scene->EditRevision();
        const size_t event_count = runtime._events.size();
        AnimationPreviewOptions options;
        options._normalized = true;
        AnimationPreviewSample actual;
        String code, error;
        const u32 expected_sprites[] = {0u, 0u, 1u, 2u, 2u};
        for (u32 index = 0u; index <= 4u; ++index)
        {
            const f32 time = static_cast<f32>(index) / 4.0f;
            Check(SampleAnimationPreview(*skeletal, assets._skeleton_clip, options, time, resolve,
                  &assets._skeleton_object->GetSkeleton(), actual, code, error), "actual Skeleton binding produces a preview sample");
            Check(Near(actual._seconds, time) && Near(actual._duration_seconds, 1.0f) && actual._pose.Size() == 1u &&
                  Near(actual._pose.GetLocalTransform(0u)._position.x, time),
                  "five fixed samples match independent x=t position oracle including nonloop terminal");
            Check(actual._skeleton == assets._skeleton && actual._evaluation._sample_count == 1u &&
                  actual._evaluation._samples[0u]._clip == assets._skeleton_clip && !actual._evaluation._samples[0u]._loop,
                  "actual sample records matching source binding and explicit nonloop policy");
            Check(SampleAnimationPreview(*sprite, assets._idle, options, time, resolve, nullptr, actual, code, error),
                  "actual Sprite binding produces a preview sample");
            Check(actual._sprite == assets._sprites[expected_sprites[index]], "five Sprite indices match independent frame boundary oracle");
        }
        options._loop = true;
        Check(SampleAnimationPreview(*sprite, assets._idle, options, 1.0f, resolve, nullptr, actual, code, error) &&
              actual._sprite == assets._sprites[0u], "explicit loop100 percent wraps through the native sampler");
        options._loop = false;
        options._state = "Run";
        AnimationParameterSnapshot speed;
        speed._name = "Speed";
        speed._type = EAnimationParameterType::kFloat;
        speed._float_value = 0.875f;
        options._parameters = {speed};
        const auto controller = resolve(assets._controller);
        Check(SampleAnimationPreview(*controller, assets._controller, options, 0.5f, resolve, nullptr, actual, code, error) &&
              actual._state == "Run" && actual._controller_clock && actual._parameters.size() == 4u &&
              Near(actual._parameters[0u]._float_value, 0.875f) && actual._evaluation._samples[0u]._clip == assets._run &&
              actual._sprite == assets._sprites[1u], "explicit state/typed parameters use a private real Controller evaluation");
        options._state = "Blend";
        speed._name = "BlendX";
        speed._float_value = 0.25f;
        options._parameters = {speed};
        const auto blended = resolve(assets._blend_controller);
        Check(SampleAnimationPreview(*blended, assets._blend_controller, options, 0.5f, resolve, nullptr, actual, code, error) &&
              actual._evaluation._sample_count == 2u && Near(actual._evaluation._samples[0u]._weight, 0.75f) &&
              Near(actual._evaluation._samples[1u]._weight, 0.25f), "Controller BlendSpace preserves native0.75/0.25 weights");
        options._state.clear();
        options._parameters.clear();
        options._blend_position = {0.25f, 0.0f};
        const auto blend = resolve(assets._blend);
        Check(SampleAnimationPreview(*blend, assets._blend, options, 0.5f, resolve, nullptr, actual, code, error) &&
              actual._evaluation._sample_count == 2u && Near(actual._evaluation._samples[0u]._weight, 0.75f) &&
              Near(actual._evaluation._samples[1u]._weight, 0.25f), "direct BlendSpace position uses the same native weights");
        AnimationPreviewSample sentinel;
        sentinel._state = "unchanged";
        sentinel._seconds = 123.0f;
        const auto rejected = [&](const Object &source, const Guid &guid, const AnimationPreviewOptions &input, f32 time, const Skeleton *skeleton)
        {
            const bool success = SampleAnimationPreview(source, guid, input, time, resolve, skeleton, sentinel, code, error);
            Check(!success && !code.empty() && sentinel._state == "unchanged" && Near(sentinel._seconds, 123.0f),
                  "invalid preview has explicit error and leaves owning output unchanged");
        };
        rejected(*controller, assets._controller, options, 0.0f, nullptr);
        options._state = "Absent";
        rejected(*controller, assets._controller, options, 0.0f, nullptr);
        options._state = "Run";
        speed._name = "Speed";
        speed._type = EAnimationParameterType::kInt;
        options._parameters = {speed};
        rejected(*controller, assets._controller, options, 0.0f, nullptr);
        options._parameters.clear();
        options._state.clear();
        rejected(*skeletal, assets._skeleton_clip, options, 0.5f, nullptr);
        rejected(*sprite, assets._run, options, 0.5f, nullptr);
        for (const f32 invalid : {-1.0f, 1.01f, std::numeric_limits<f32>::quiet_NaN()})
            rejected(*sprite, assets._idle, options, invalid, nullptr);
        Check(ClipBytes(*skeletal) == source_bytes && ClipBytes(*sprite) == sprite_bytes,
              "preview does not mutate real source asset bytes");
        const auto runtime_after = runtime.Snapshot();
        Check(runtime_after._current_state == runtime_before._current_state && runtime_after._next_state == runtime_before._next_state &&
              runtime_after._state_seconds == runtime_before._state_seconds && runtime_after._next_state_seconds == runtime_before._next_state_seconds &&
              runtime_after._pending_commands == runtime_before._pending_commands && runtime_after._sprite == runtime_before._sprite &&
              runtime_after._bound_asset_revision == runtime_before._bound_asset_revision && runtime._scene->EditRevision() == scene_revision &&
              runtime._events.size() == event_count, "preview does not advance a running Animator, Scene revision or event history");
        Check(runtime_after._parameters.size() == runtime_before._parameters.size(), "runtime parameter list is preserved");
        for (size_t index = 0u; index < runtime_before._parameters.size(); ++index)
        {
            const auto &before = runtime_before._parameters[index];
            const auto &after = runtime_after._parameters[index];
            Check(before._name == after._name && before._type == after._type && before._float_value == after._float_value &&
                  before._int_value == after._int_value && before._bool_value == after._bool_value, "runtime typed parameter value is preserved");
        }
    }
}
