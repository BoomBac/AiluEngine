#pragma once

#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"
#include "Animation/SkeletonAsset.h"
#include "Audio/AudioClip.h"
#include "Input/InputActionAsset.h"
#include <type_traits>

namespace Ailu::CpuPayloadTests
{
    static_assert(std::is_base_of_v<ICpuPayloadProvider, AnimationClip>);
    static_assert(std::is_base_of_v<ICpuPayloadProvider, SkeletonAsset>);
    static_assert(std::is_base_of_v<ICpuPayloadProvider, AnimationControllerAsset>);
    static_assert(std::is_base_of_v<ICpuPayloadProvider, BlendSpaceAsset>);
    static_assert(std::is_base_of_v<ICpuPayloadProvider, InputActionAsset>);
    static_assert(std::is_base_of_v<ICpuPayloadProvider, AudioClip>);

    class UnknownPayloadInputProcessor final : public InputProcessor
    {
    public:
        InputValue Process(const InputValue &value) const override { return value; }
        Scope<InputProcessor> Clone() const override { return MakeScope<UnknownPayloadInputProcessor>(); }
    };

    inline void CheckAnimationPayload(void (*check)(bool, const char *))
    {
        AnimationClip clip;
        check(clip.GetCpuPayloadUsage()._available && clip.GetCpuPayloadUsage()._used_bytes == 0u,
              "Empty AnimationClip has known zero owned arrays");
        clip[3u].GetPositionTrack().Resize(3u);
        const auto keyed = clip.GetCpuPayloadUsage();
        check(keyed._used_bytes >= sizeof(TransformTrack) + 3u * sizeof(VectorFrame) && keyed._capacity_bytes >= keyed._used_bytes,
              "AnimationClip includes nested keyframes and outer track allocation");
        clip.SpriteTrack().Frames().reserve(16u);
        clip.SpriteTrack().Frames().resize(2u);
        clip.Events().reserve(8u);
        clip.Events().resize(1u);
        const auto animated = clip.GetCpuPayloadUsage();
        check(animated._used_bytes == keyed._used_bytes + 2u * sizeof(SpriteKeyFrame) + sizeof(AnimationEvent) &&
              animated._capacity_bytes >= keyed._capacity_bytes + 16u * sizeof(SpriteKeyFrame) + 8u * sizeof(AnimationEvent),
              "AnimationClip includes sprite/event used bytes and retained spare capacity");
        clip.GetRootMotionSettings()._root_bone_name = String(64u, 'r');
        const auto named = clip.GetCpuPayloadUsage();
        check(named._used_bytes == animated._used_bytes + 64u, "AnimationClip includes external root-motion bone name storage");

        SkeletonAsset skeleton;
        check(skeleton.GetCpuPayloadUsage()._available && skeleton.GetCpuPayloadUsage()._used_bytes == 0u,
              "Empty SkeletonAsset has known zero payload");
        Joint joint;
        joint._name = String(64u, 'j');
        joint._children.push_back(1u);
        skeleton.GetSkeletonMutable().AddJoint(joint);
        const auto skeleton_used = skeleton.GetCpuPayloadUsage();
        check(skeleton_used._used_bytes >= sizeof(Joint) + sizeof(Transform) + 2u * sizeof(u16) + 64u &&
              skeleton_used._capacity_bytes >= skeleton_used._used_bytes, "Skeleton includes joint names/children and bind-pose arrays");
        skeleton.GetSkeletonMutable().Clear();
        const auto skeleton_cleared = skeleton.GetCpuPayloadUsage();
        check(skeleton_cleared._used_bytes == 0u && skeleton_cleared._capacity_bytes > 0u,
              "Cleared Skeleton reports retained array capacity without counting destroyed joint storage");

        AnimationControllerAsset controller;
        controller.Parameters().reserve(4u);
        controller.AddParameter(String(48u, 'p'), EAnimationParameterType::kFloat);
        AnimationState state;
        state._name = String(48u, 's');
        state._transitions.reserve(8u);
        state._transitions.push_back(0u);
        controller.States().push_back(std::move(state));
        AnimationTransition transition;
        transition._conditions.reserve(8u);
        transition._conditions.resize(2u);
        controller.Transitions().push_back(std::move(transition));
        const auto controller_usage = controller.GetCpuPayloadUsage();
        check(controller_usage._available && controller_usage._used_bytes >= sizeof(AnimationParameterDesc) + sizeof(AnimationState) +
                  sizeof(AnimationTransition) + 2u * sizeof(AnimationCondition) + sizeof(u16) + 96u &&
              controller_usage._capacity_bytes > controller_usage._used_bytes, "Controller includes nested transitions/conditions, names and spare capacity");

        BlendSpaceAsset blend;
        blend.Samples().reserve(8u);
        blend.Samples().push_back({});
        const auto blend_usage = blend.GetCpuPayloadUsage();
        check(blend_usage._available && blend_usage._used_bytes == sizeof(BlendSpaceSample) &&
              blend_usage._capacity_bytes >= 8u * sizeof(BlendSpaceSample), "BlendSpace counts owned sample capacity");
        blend.Samples()[0]._clip = Guid::Generate();
        check(blend.GetCpuPayloadUsage()._used_bytes == blend_usage._used_bytes, "BlendSpace does not recursively charge referenced clips");

        InputActionAsset input;
        check(input.GetCpuPayloadUsage()._available && input.GetCpuPayloadUsage()._used_bytes == 0u, "Empty InputActionAsset has known zero payload");
        input.GetActionMaps().emplace_back("Gameplay");
        auto &map = input.GetActionMaps().back();
        map.GetActions().emplace_back(String(48u, 'a'));
        auto &action = map.GetActions().back();
        InputBinding binding;
        binding._control_path = String(96u, 'k');
        binding._processors.push_back(MakeScope<ScaleProcessor>());
        binding._interactions.push_back(MakeScope<HoldInteraction>());
        action.AddBinding(std::move(binding));
        const auto input_bound = input.GetCpuPayloadUsage();
        check(input_bound._available && input_bound._used_bytes >= sizeof(InputActionMap) + sizeof(InputAction) + sizeof(InputBinding) +
                  sizeof(ScaleProcessor) + sizeof(HoldInteraction) + 144u, "InputActionAsset includes nested bindings and owned built-in objects");
        auto composite = MakeScope<Axis2DCompositeBinding>();
        composite->_up._control_path = String(128u, 'u');
        action.SetComposite(std::move(composite));
        const auto input_composite = input.GetCpuPayloadUsage();
        check(input_composite._available && input_composite._used_bytes >= input_bound._used_bytes + sizeof(Axis2DCompositeBinding) + 128u,
              "InputActionAsset includes composite body and external child-binding storage");
        auto referenced_map = MakeRef<InputActionMap>("Referenced");
        InputContext context("UI");
        context.AddActionMap(referenced_map);
        input.AddContext(std::move(context));
        const auto input_context = input.GetCpuPayloadUsage();
        referenced_map->SetName(String(4096u, 'x'));
        check(input.GetCpuPayloadUsage()._used_bytes == input_context._used_bytes, "Input context map references do not recursively duplicate map storage");
        action.GetBindings()[0]._processors.push_back(MakeScope<UnknownPayloadInputProcessor>());
        check(!input.GetCpuPayloadUsage()._available && input.GetCpuPayloadUsage()._coverage_note != nullptr,
              "Custom input object without a payload query propagates explicit Unavailable");

        AudioClip audio;
        const auto audio_info = audio.GetCpuPayloadUsage();
        check(audio_info._available && audio_info._used_bytes > 0u, "AudioClip reports its owned fixed format/load metadata");
        audio._runtime_path = String(512u, 'w');
        const auto audio_path = audio.GetCpuPayloadUsage();
        check(audio_path._available && audio_path._used_bytes == audio_info._used_bytes + 512u && audio_path._capacity_bytes >= audio_path._used_bytes,
              "AudioClip includes external runtime-path storage");
        audio._duration = 100000.0f;
        audio._sample_rate = 192000u;
        audio._channel_count = 8u;
        check(audio.GetCpuPayloadUsage()._used_bytes == audio_path._used_bytes, "AudioClip does not invent PCM memory from duration/rate/channels");
    }
}
