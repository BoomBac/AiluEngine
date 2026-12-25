#include "Framework/Common/Log.h"
#include "Framework/Common/StringConversion.h"
#include "Animation/AnimationSystem.h"
#include "Animation/SkinningSystem.h"
#include "Animation/Clip.h"
#include "Render/Mesh.h"
#include "Objects/Object.h"

#include "Framework/Common/FileManager.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "pch.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace Ailu::ECS
{
    AnimationSystem::AnimationSystem() : _skinning_system(MakeScope<SkinningSystem>()) {}

    AnimationSystem::~AnimationSystem() = default;
    AnimationSystem::AnimationSystem(AnimationSystem &&other) = default;
    AnimationSystem &AnimationSystem::operator=(AnimationSystem &&other) = default;

    Ref<System> AnimationSystem::Clone()
    {
        auto copy = MakeRef<AnimationSystem>();
        copy->_entities = _entities;
        return copy;
    }

    namespace
    {
        constexpr f32 kBindPoseMatrixTolerance = 1e-4f;
        bool s_validate_bind_pose = false;
        std::set<Entity> s_validated_bind_pose_entities;

        f32 GetMatrixIdentityError(const Matrix4x4f &matrix)
        {
            f32 max_error = 0.0f;
            for (u32 row = 0u; row < 4u; ++row)
            {
                for (u32 column = 0u; column < 4u; ++column)
                {
                    const f32 expected = row == column ? 1.0f : 0.0f;
                    max_error = std::max(max_error, std::abs(matrix[row][column] - expected));
                }
            }
            return max_error;
        }
    }

    void AnimationSystem::SetBindPoseValidationEnabled(bool enabled)
    {
        s_validate_bind_pose = enabled;
        s_validated_bind_pose_entities.clear();
    }

    void AnimationSystem::PrepareVisibleSkinning(const Render::CullResult &cull_results)
    {
        if (_skinning_system != nullptr)
            _skinning_system->PrepareVisibleSkinning(cull_results);
    }

    void AnimationSystem::RecordSkinningRenderGraph(Render::RDG::RenderGraph &graph, Render::RenderPassContext &data)
    {
        if (_skinning_system != nullptr)
            _skinning_system->RecordRenderGraph(graph, data);
    }

    const Vector<Render::RDG::RGHandle> &AnimationSystem::GetSkinningOutputHandles() const noexcept
    {
        static const Vector<Render::RDG::RGHandle> kEmptyHandles;
        return _skinning_system != nullptr ? _skinning_system->GetRenderGraphOutputHandles() : kEmptyHandles;
    }

    void AnimationSystem::QueueCommand(Entity entity, ParameterCommand command)
    {
        _pending_commands[entity].push_back(std::move(command));
    }

    void AnimationSystem::SetFloat(Entity entity, AnimationParameterId id, f32 value)
    {
        QueueCommand(entity, ParameterCommand{EParameterCommandType::kFloat, id, value});
    }

    void AnimationSystem::SetInt(Entity entity, AnimationParameterId id, i32 value)
    {
        ParameterCommand command;
        command._type = EParameterCommandType::kInt;
        command._parameter = id;
        command._int_value = value;
        QueueCommand(entity, std::move(command));
    }

    void AnimationSystem::SetBool(Entity entity, AnimationParameterId id, bool value)
    {
        ParameterCommand command;
        command._type = EParameterCommandType::kBool;
        command._parameter = id;
        command._bool_value = value;
        QueueCommand(entity, std::move(command));
    }

    void AnimationSystem::SetTrigger(Entity entity, AnimationParameterId id)
    {
        ParameterCommand command;
        command._type = EParameterCommandType::kTrigger;
        command._parameter = id;
        QueueCommand(entity, std::move(command));
    }

    void AnimationSystem::ResetTrigger(Entity entity, AnimationParameterId id)
    {
        ParameterCommand command;
        command._type = EParameterCommandType::kResetTrigger;
        command._parameter = id;
        QueueCommand(entity, std::move(command));
    }

    void AnimationSystem::PlayState(Entity entity, u16 state_index)
    {
        ParameterCommand command;
        command._type = EParameterCommandType::kPlayState;
        command._state = state_index;
        QueueCommand(entity, std::move(command));
    }

    RootMotionDelta AnimationSystem::ConsumeRootMotion(Entity entity)
    {
        auto runtime_iter = _animator_runtimes.find(entity);
        if (runtime_iter == _animator_runtimes.end())
            return {};
        RootMotionDelta result = runtime_iter->second._root_motion;
        runtime_iter->second._root_motion = {};
        runtime_iter->second._root_motion_consumed = true;
        return result;
    }

    void AnimationSystem::ApplyCommands(Entity entity, AnimationInstance &instance, AnimatorComponent &animator,
                                         const AnimationControllerAsset &controller_asset, bool observe)
    {
        auto &runtime = _animator_runtimes.at(entity);
        auto &diagnostics = runtime._command_diagnostics;
        diagnostics.clear();
        runtime._command_diagnostics_truncated = false;
        const auto diagnose = [&](const char *code)
        {
            if (diagnostics.size() < 128u)
                diagnostics.emplace_back(code);
            else
                runtime._command_diagnostics_truncated = true;
        };
        const auto commands_iter = _pending_commands.find(entity);
        if (commands_iter == _pending_commands.end())
            return;

        for (const ParameterCommand &command : commands_iter->second)
        {
            if (observe)
            {
                if (command._type == EParameterCommandType::kPlayState)
                {
                    if (command._state >= controller_asset.States().size())
                        diagnose("unknown_state_command");
                }
                else if (command._parameter >= controller_asset.Parameters().size())
                    diagnose("unknown_parameter_command");
                else
                {
                    const auto actual = controller_asset.Parameters()[command._parameter]._type;
                    const auto expected = command._type == EParameterCommandType::kFloat ? EAnimationParameterType::kFloat :
                        command._type == EParameterCommandType::kInt ? EAnimationParameterType::kInt :
                        command._type == EParameterCommandType::kBool ? EAnimationParameterType::kBool : EAnimationParameterType::kTrigger;
                    if (actual != expected)
                        diagnose("parameter_command_type_mismatch");
                    if (command._type == EParameterCommandType::kFloat && !std::isfinite(command._float_value))
                        diagnose("invalid_parameter_value");
                }
            }
            switch (command._type)
            {
            case EParameterCommandType::kFloat:
                instance.SetFloat(command._parameter, command._float_value);
                break;
            case EParameterCommandType::kInt:
                instance.SetInt(command._parameter, command._int_value);
                break;
            case EParameterCommandType::kBool:
                instance.SetBool(command._parameter, command._bool_value);
                break;
            case EParameterCommandType::kTrigger:
                instance.SetTrigger(command._parameter);
                break;
            case EParameterCommandType::kResetTrigger:
                instance.ResetTrigger(command._parameter);
                break;
            case EParameterCommandType::kPlayState:
                if (command._state < controller_asset.States().size())
                {
                    instance._current_state = command._state;
                    instance._next_state = kInvalidAnimationState;
                    instance._state_time = 0.0f;
                    instance._next_state_time = 0.0f;
                    instance._current_blend_phase = 0.0f;
                    instance._next_blend_phase = 0.0f;
                    instance._transition_time = 0.0f;
                    instance._transition_duration = 0.0f;
                    instance._in_transition = false;
                    instance._previous_state = command._state;
                    instance._previous_next_state = kInvalidAnimationState;
                    instance._previous_state_time = 0.0f;
                    instance._previous_next_state_time = 0.0f;
                    instance._previous_blend_phase = 0.0f;
                    instance._previous_next_blend_phase = 0.0f;
                    animator._started = true;
                }
                break;
            }
        }
        _pending_commands.erase(commands_iter);
    }

    Ref<const AnimationClip> AnimationSystem::ResolveClipSnapshot(const Guid &clip_id)
    {
        if (clip_id.IsEmpty())
            return nullptr;

        AssetSystem &resource_mgr = AssetSystem::Get();
        AssetHandle<AnimationClip> handle = resource_mgr.GetHandle<AnimationClip>(clip_id);
        Ref<const AnimationClip> loaded_clip = handle.Resolve();
        if (loaded_clip == nullptr)
        {
            resource_mgr.LoadSnapshot<AnimationClip>(clip_id);
            loaded_clip = handle.Resolve();
        }
        return loaded_clip;
    }

    void AnimationSystem::ResolveMotionAssets(Entity entity, const AnimationControllerAsset &controller_asset,
                                              AnimationController &controller)
    {
        controller.ClearBlendSpaces();
        auto &blend_space_assets = _blend_space_assets[entity];
        for (const auto &state : controller_asset.States())
        {
            if (state._motion._type != EAnimationMotionType::kBlendSpace || state._motion._asset.IsEmpty())
                continue;

            const Guid &asset_id = state._motion._asset;
            auto blend_space_iter = blend_space_assets.find(asset_id);
            if (blend_space_iter == blend_space_assets.end())
            {
                AssetSystem &resource_mgr = AssetSystem::Get();
                Ref<BlendSpaceAsset> blend_space = resource_mgr.GetHandle<BlendSpaceAsset>(asset_id).ResolveMutableSnapshot();
                if (blend_space == nullptr)
                    blend_space = resource_mgr.LoadSnapshot<BlendSpaceAsset>(asset_id);
                if (blend_space == nullptr)
                    continue;
                blend_space_iter = blend_space_assets.emplace(asset_id, std::move(blend_space)).first;
                _blend_space_revisions[entity][asset_id] = resource_mgr.Authoring().EditState(asset_id)._revision;
            }

            controller.BindBlendSpace(asset_id, blend_space_iter->second.get());
        }
    }

    void AnimationSystem::Update(Register &r, f32 delta_time)
    {
        PROFILE_BLOCK_CPU("AnimationSystem::Update")
        if (_skinning_system == nullptr)
            _skinning_system = MakeScope<SkinningSystem>();
        _skinning_system->BeginFrame();
        _event_queue.Clear();
        ++_update_serial;
        _updating = true;
        const bool observe = _on_observed_events.HasSubscribers();
        const f32 dt = delta_time * TimeMgr::s_time_scale;

        for (const Entity entity : _entities)
        {
            if (!r.IsEntityEnabled(entity) || !r.IsComponentEnabled<AnimatorComponent>(entity))
                continue;

            AnimatorComponent *animator = r.GetComponent<AnimatorComponent>(entity);
            if (animator == nullptr)
                continue;

            const bool use_direct_clip = animator->_controller.IsEmpty();
            const Guid source_id = use_direct_clip ? animator->_clip : animator->_controller;
            AnimatorRuntime &runtime = _animator_runtimes[entity];
            if (source_id.IsEmpty())
            {
                if (_controller_ids[entity] != source_id)
                {
                    if (animator->_instance != kInvalidAnimationInstanceHandle)
                        _animation_instances.Destroy(animator->_instance);
                    animator->_instance = kInvalidAnimationInstanceHandle;
                    _controller_ids[entity] = source_id;
                    _controller_assets.erase(entity);
                    _controllers.erase(entity);
                    _failed_direct_clips.erase(entity);
                    _blend_space_assets.erase(entity);
                    _blend_space_revisions.erase(entity);
                    _sprite_bindings.erase(entity);
                    _animator_runtimes.erase(entity);
                    _matrix_palettes.erase(entity);
                    _pose_handles.erase(entity);
                }
                continue;
            }

            if (_controller_ids[entity] != source_id)
            {
                if (animator->_instance != kInvalidAnimationInstanceHandle)
                    _animation_instances.Destroy(animator->_instance);
                animator->_instance = kInvalidAnimationInstanceHandle;
                animator->_started = animator->_play_on_awake;
                runtime._evaluation_serial = 0u;
                runtime._instance = kInvalidAnimationInstanceHandle;
                runtime._source_snapshot.reset();
                _controller_ids[entity] = source_id;
                _controller_assets.erase(entity);
                _controllers.erase(entity);
                _failed_direct_clips.erase(entity);
                _blend_space_assets.erase(entity);
                _blend_space_revisions.erase(entity);
            }

            if (_controller_assets[entity] == nullptr)
            {
                if (use_direct_clip)
                {
                    AssetSystem &resource_mgr = AssetSystem::Get();
                    const String &asset_path = resource_mgr.GuidToAssetPath(source_id);
                    const Path system_path = asset_path.empty() ? Path{} : AssetSystem::GetResSysPath(asset_path);
                    const bool file_exists = !system_path.empty() && FileManager::Exist(system_path);
                    auto failed_iter = _failed_direct_clips.find(entity);
                    if (failed_iter != _failed_direct_clips.end() && failed_iter->second._guid == source_id)
                    {
                        const bool asset_path_changed = asset_path != failed_iter->second._asset_path;
                        const bool file_restored = file_exists && !failed_iter->second._file_exists;
                        if (!asset_path_changed && !file_restored)
                            continue;
                        _failed_direct_clips.erase(failed_iter);
                    }

                    const Ref<AnimationClip> clip = resource_mgr.LoadSnapshot<AnimationClip>(source_id);
                    if (clip != nullptr)
                    {
                        auto direct_controller = MakeRef<AnimationControllerAsset>("DirectClipController");
                        AnimationState state;
                        state._motion._asset = source_id;
                        state._loop = clip->IsLooping();
                        direct_controller->AddState(std::move(state));
                        _controller_assets[entity] = std::move(direct_controller);
                    }
                    else
                    {
                        _failed_direct_clips[entity] = FailedDirectClip{source_id, asset_path, file_exists};
                        if (asset_path.empty())
                        {
                            LOG_ERROR("AnimationSystem: direct clip GUID {} is not registered in the asset database",
                                      source_id.ToString());
                        }
                        else
                        {
                            LOG_ERROR("AnimationSystem: failed to load direct clip {} from {}", source_id.ToString(),
                                      ToChar(system_path));
                        }
                    }
                }
                else
                {
                    AssetSystem::Get().LoadSnapshot<AnimationControllerAsset>(source_id);
                    _controller_assets[entity] = AssetSystem::Get().GetHandle<AnimationControllerAsset>(source_id).ResolveMutableSnapshot();
                }
            }
            if (_controller_assets[entity] == nullptr)
                continue;

            if (runtime._source_snapshot == nullptr)
            {
                const auto source_handle = AssetSystem::Get().GetHandle<Object>(source_id);
                runtime._source_snapshot = source_handle.Resolve();
                runtime._bound_asset_revision = AssetSystem::Get().Authoring().EditState(source_id)._revision;
                runtime._source = source_id;
            }
            const AnimationControllerAsset &controller_asset = *_controller_assets[entity];
            if (animator->_instance == kInvalidAnimationInstanceHandle)
                animator->_instance = _animation_instances.Create(controller_asset);
            runtime._instance = animator->_instance;
            AnimationInstance *instance = _animation_instances.Get(animator->_instance);
            if (instance == nullptr)
                continue;

            AnimationController &controller = _controllers[entity];
            controller.SetAsset(&controller_asset);
            {
                PROFILE_BLOCK_CPU("AnimationSystem::ApplyCommands")
                ApplyCommands(entity, *instance, *animator, controller_asset, observe);
            }
            if (!animator->_started)
                continue;

            instance->_speed = std::max(animator->_speed, 0.0f);
            {
                PROFILE_BLOCK_CPU("AnimationSystem::ResolveMotionAssets")
                ResolveMotionAssets(entity, controller_asset, controller);
            }
            const auto resolve_blend_space_position = [&](const AnimationMotion &motion) -> Vector2f
            {
                Vector2f position = Vector2f::kZero;
                u16 parameter_index = motion._parameter_index;
                u16 parameter_y_index = motion._parameter_y_index;
                for (u16 axis = 0u; axis < 2u; ++axis)
                {
                    u16 &axis_index = axis == 0u ? parameter_index : parameter_y_index;
                    if (axis_index != kInvalidAnimationParameter)
                        continue;
                    for (u16 index = 0u; index < controller_asset.Parameters().size(); ++index)
                    {
                        if (controller_asset.Parameters()[index]._type == EAnimationParameterType::kFloat &&
                            (axis == 0u || index != parameter_index))
                        {
                            axis_index = index;
                            break;
                        }
                    }
                }
                if (parameter_index < instance->_float_parameters.size())
                    position.x = instance->_float_parameters[parameter_index];
                if (parameter_y_index < instance->_float_parameters.size())
                    position.y = instance->_float_parameters[parameter_y_index];
                return position;
            };
            const auto resolve_motion_duration = [&](u16 state_index) -> f32
            {
                PROFILE_BLOCK_CPU("AnimationSystem::ResolveMotionDuration")
                if (state_index >= controller_asset.States().size())
                    return 0.0f;
                const auto &state = controller_asset.States()[state_index];
                const auto &motion = state._motion;
                if (motion._type == EAnimationMotionType::kClip)
                {
                    const auto clip = ResolveClipSnapshot(motion._asset);
                    return clip != nullptr ? clip->Duration() : 0.0f;
                }
                const auto blend_iter = _blend_space_assets[entity].find(motion._asset);
                if (blend_iter == _blend_space_assets[entity].end() || blend_iter->second == nullptr)
                    return 0.0f;
                const Vector2f position = resolve_blend_space_position(motion);
                AnimationEvaluation evaluation;
                blend_iter->second->AddSamples(position, 0.0f, 1.0f, state._loop, evaluation);
                f32 duration_sum = 0.0f;
                f32 weight_sum = 0.0f;
                for (const auto &sample : blend_iter->second->Samples())
                {
                    const auto clip = ResolveClipSnapshot(sample._clip);
                    if (clip == nullptr)
                        continue;
                    for (u8 sample_index = 0u; sample_index < evaluation._sample_count; ++sample_index)
                    {
                        const auto &evaluated_sample = evaluation._samples[sample_index];
                        if (evaluated_sample._clip != sample._clip || evaluated_sample._weight <= 0.0f)
                            continue;
                        duration_sum += clip->Duration() * evaluated_sample._weight;
                        weight_sum += evaluated_sample._weight;
                        break;
                    }
                }
                return weight_sum > 0.0f ? duration_sum / weight_sum : 0.0f;
            };

            instance->_previous_state = instance->_current_state;
            instance->_previous_next_state = instance->_next_state;
            instance->_previous_state_time = instance->_state_time;
            instance->_previous_next_state_time = instance->_next_state_time;
            instance->_previous_blend_phase = instance->_current_blend_phase;
            instance->_previous_next_blend_phase = instance->_next_blend_phase;
            instance->_current_motion_duration = resolve_motion_duration(instance->_current_state);
            if (instance->_in_transition)
                instance->_next_motion_duration = resolve_motion_duration(instance->_next_state);

            {
                PROFILE_BLOCK_CPU("AnimationSystem::ControllerUpdateAndEvaluate")
                controller.Update(*instance, dt, observe ? &runtime._observation : nullptr);
                runtime._evaluation = controller.Evaluate(*instance);
                runtime._evaluated_blends.clear();
                const auto capture_blend = [&](u16 state_index)
                {
                    if (state_index >= controller_asset.States().size())
                        return;
                    const auto &motion = controller_asset.States()[state_index]._motion;
                    if (motion._type != EAnimationMotionType::kBlendSpace)
                        return;
                    const auto found = _blend_space_assets[entity].find(motion._asset);
                    runtime._evaluated_blends.push_back({motion._asset,
                        found != _blend_space_assets[entity].end() ? found->second : nullptr, _blend_space_revisions[entity][motion._asset]});
                };
                capture_blend(instance->_current_state);
                if (instance->_in_transition)
                    capture_blend(instance->_next_state);
                runtime._evaluation._root_motion_mode = animator->_root_motion_mode;
                runtime._root_motion = {};
                runtime._root_motion_consumed = false;
                runtime._root_motion_evaluated = false;
                runtime._root_motion_applied = false;
                runtime._sprite_bound = false;
                runtime._sprite_guid = Guid::EmptyGuid();
                runtime._sprite_snapshot = nullptr;
                runtime._evaluation_serial = _update_serial;
                runtime._observed = observe;
            }
            {
                PROFILE_BLOCK_CPU("AnimationSystem::ResolveEvaluationClips")
                for (u8 sample_index = 0u; sample_index < runtime._evaluation._sample_count; ++sample_index)
                {
                    const Guid &guid = runtime._evaluation._samples[sample_index]._clip;
                    runtime._evaluated_clips[sample_index] = ResolveClipSnapshot(guid);
                    runtime._clip_revisions[sample_index] = AssetSystem::Get().Authoring().EditState(guid)._revision;
                }
            }

            const auto collect_state_events = [&](u16 state_index, f32 previous_time, f32 current_time,
                                                  bool allow_cosmetic)
            {
                if (state_index >= controller_asset.States().size())
                    return;
                const auto &state = controller_asset.States()[state_index];
                const f32 speed = state._speed * instance->_speed;
                if (state._motion._type == EAnimationMotionType::kClip)
                {
                    const auto clip = ResolveClipSnapshot(state._motion._asset);
                    if (clip == nullptr)
                        return;
                    _event_scratch.clear();
                    CollectAnimationEvents(*clip, previous_time * speed, current_time * speed, _event_scratch,
                                           state._loop);
                    for (const auto &event : _event_scratch)
                        if (event._kind == EAnimationEventKind::kGameplay || allow_cosmetic)
                        {
                            AnimationEventMessage message{entity, event._event_id, event._kind};
                            if (observe)
                            {
                                message._clip = state._motion._asset;
                                message._state = use_direct_clip || state._name.size() > 256u ? String{} : state._name;
                                message._key_seconds = event._time;
                                message._sample_seconds = current_time * speed;
                                message._provenance_available = state._name.size() <= 256u;
                            }
                            _event_queue.Push(message);
                        }
                    return;
                }

                const auto blend_iter = _blend_space_assets[entity].find(state._motion._asset);
                if (blend_iter == _blend_space_assets[entity].end() || blend_iter->second == nullptr)
                    return;
                const Vector2f position = resolve_blend_space_position(state._motion);
                const f32 motion_duration = resolve_motion_duration(state_index);
                const f32 previous_phase = motion_duration > 0.0f ? previous_time * speed / motion_duration : 0.0f;
                const f32 current_phase = motion_duration > 0.0f ? current_time * speed / motion_duration : 0.0f;
                AnimationEvaluation previous_evaluation;
                AnimationEvaluation current_evaluation;
                blend_iter->second->AddSamples(position, previous_phase, 1.0f, state._loop, previous_evaluation, true);
                blend_iter->second->AddSamples(position, current_phase, 1.0f, state._loop, current_evaluation, true);
                f32 dominant_weight = 0.0f;
                for (u8 sample_index = 0u; sample_index < current_evaluation._sample_count; ++sample_index)
                    dominant_weight = std::max(dominant_weight, current_evaluation._samples[sample_index]._weight);
                for (u8 sample_index = 0u; sample_index < current_evaluation._sample_count; ++sample_index)
                {
                    const AnimationSample &current_sample = current_evaluation._samples[sample_index];
                    const AnimationSample *previous_sample = nullptr;
                    for (u8 previous_index = 0u; previous_index < previous_evaluation._sample_count; ++previous_index)
                    {
                        if (previous_evaluation._samples[previous_index]._clip == current_sample._clip)
                        {
                            previous_sample = &previous_evaluation._samples[previous_index];
                            break;
                        }
                    }
                    const auto clip = ResolveClipSnapshot(current_sample._clip);
                    if (clip == nullptr)
                        continue;
                    _event_scratch.clear();
                    const f32 previous_sample_time = previous_sample != nullptr ?
                        (previous_sample->_normalized_time ? previous_sample->_time * clip->Duration() :
                                                             previous_sample->_time) : 0.0f;
                    const f32 current_sample_time = current_sample._normalized_time ?
                        current_sample._time * clip->Duration() : current_sample._time;
                    CollectAnimationEvents(*clip, previous_sample_time, current_sample_time, _event_scratch,
                                           state._loop);
                    const bool dominant = current_sample._weight >= dominant_weight;
                    for (const auto &event : _event_scratch)
                        if (event._kind == EAnimationEventKind::kGameplay || (allow_cosmetic && dominant))
                        {
                            AnimationEventMessage message{entity, event._event_id, event._kind};
                            if (observe)
                            {
                                message._clip = current_sample._clip;
                                message._state = use_direct_clip || state._name.size() > 256u ? String{} : state._name;
                                message._key_seconds = event._time;
                                message._sample_seconds = current_sample_time;
                                message._provenance_available = state._name.size() <= 256u;
                            }
                            _event_queue.Push(message);
                        }
                }
            };

            {
                PROFILE_BLOCK_CPU("AnimationSystem::CollectEvents")
                const u16 current_state = instance->_current_state;
                const f32 current_previous_time = instance->_previous_state == current_state ?
                    instance->_previous_state_time : instance->_previous_next_state_time;
                const bool in_transition = instance->_in_transition && instance->_next_state != kInvalidAnimationState;
                const f32 transition_weight = in_transition && instance->_transition_duration > 0.0f ?
                    std::clamp(instance->_transition_time / instance->_transition_duration, 0.0f, 1.0f) : 0.0f;
                collect_state_events(current_state, current_previous_time, instance->_state_time,
                                     !in_transition || transition_weight <= 0.5f);
                if (in_transition)
                {
                    const f32 next_previous_time = instance->_previous_next_state == instance->_next_state ?
                        instance->_previous_next_state_time : 0.0f;
                    collect_state_events(instance->_next_state, next_previous_time, instance->_next_state_time,
                                         transition_weight > 0.5f);
                }
            }

            bool root_motion_output_set = false;
            {
                PROFILE_BLOCK_CPU("AnimationSystem::CollectSkeletonMeshes")
                for (auto &[skeleton_key, group] : runtime._skeleton_groups)
                {
                    group._consumers.clear();
                    group._consumer_meshes.clear();
                }
                const auto collect_skeleton_meshes = [&](auto &&self, Entity current) -> void
                {
                    if (current != entity)
                    {
                        if (r.GetComponent<AnimatorComponent>(current) != nullptr)
                            return;
                        if (r.GetComponent<CSkeletonMesh>(current) != nullptr)
                        {
                            auto *component = r.GetComponent<CSkeletonMesh>(current);
                            if (r.IsComponentEnabled<CSkeletonMesh>(current) && component->_p_mesh != nullptr)
                            {
                                const Ref<SkeletonAsset> skeleton_asset = component->_p_mesh->SkeletonSnapshot();
                                if (skeleton_asset)
                                {
                                    auto [group_iter, inserted] = runtime._skeleton_groups.try_emplace(skeleton_asset.get());
                                    group_iter->second._skeleton_asset = skeleton_asset;
                                    group_iter->second._consumers.emplace_back(current);
                                    group_iter->second._consumer_meshes.emplace(current, component->_p_mesh);
                                }
                            }
                        }
                    }
                    else if (const auto *component = r.GetComponent<CSkeletonMesh>(current);
                             component != nullptr && r.IsComponentEnabled<CSkeletonMesh>(current) &&
                             component->_p_mesh != nullptr)
                    {
                        const Ref<SkeletonAsset> skeleton_asset = component->_p_mesh->SkeletonSnapshot();
                        if (skeleton_asset)
                        {
                            auto [group_iter, inserted] = runtime._skeleton_groups.try_emplace(skeleton_asset.get());
                            group_iter->second._skeleton_asset = skeleton_asset;
                            group_iter->second._consumers.emplace_back(current);
                            group_iter->second._consumer_meshes.emplace(current, component->_p_mesh);
                        }
                    }

                    const CHierarchy *hierarchy = r.GetComponent<CHierarchy>(current);
                    if (hierarchy == nullptr)
                        return;
                    for (Entity child = hierarchy->_first_child; child != kInvalidEntity;)
                    {
                        const CHierarchy *child_hierarchy = r.GetComponent<CHierarchy>(child);
                        const Entity next = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : kInvalidEntity;
                        self(self, child);
                        child = next;
                    }
                };
                collect_skeleton_meshes(collect_skeleton_meshes, entity);
                std::erase_if(runtime._skeleton_groups, [](const auto &entry)
                {
                    return entry.second._consumers.empty();
                });
            }

            {
                PROFILE_BLOCK_CPU("AnimationSystem::EvaluateSkeletonsAndSkinning")
                for (auto &[skeleton_key, group] : runtime._skeleton_groups)
                {
                    if (group._consumers.empty() || group._skeleton_asset == nullptr)
                        continue;
                    const Skeleton &skeleton = group._skeleton_asset->GetSkeleton();
                    {
                        PROFILE_BLOCK_CPU("AnimationSystem::ResolveSkeletonBindings")
                        for (u8 sample_index = 0u; sample_index < runtime._evaluation._sample_count; ++sample_index)
                        {
                            const Guid &clip_id = runtime._evaluation._samples[sample_index]._clip;
                            const Ref<const AnimationClip> clip = ResolveClipSnapshot(clip_id);
                            if (clip != nullptr)
                                group._binding.Resolve(clip_id, clip, skeleton);
                        }
                    }
                    {
                        PROFILE_BLOCK_CPU("AnimationSystem::EvaluateSkeletonPose")
                        if (group._pose.Size() != skeleton.JointNum())
                            group._pose = skeleton.GetBindPose();
                        const AnimationEvaluateResult evaluation_result = group._binding.Evaluate(runtime._evaluation, skeleton);
                        group._pose = evaluation_result._pose;
                        if (!root_motion_output_set)
                        {
                            runtime._root_motion = evaluation_result._root_motion;
                            root_motion_output_set = true;
                            runtime._root_motion_evaluated = true;
                        }
                        group._pose.GetMatrixPalette(group._global_pose_palette);
                    }

                    for (const Entity mesh_entity : group._consumers)
                    {
                        PROFILE_BLOCK_CPU("AnimationSystem::BuildMeshSkinPalette")
                        CSkeletonMesh *component = r.GetComponent<CSkeletonMesh>(mesh_entity);
                        if (component == nullptr || component->_p_mesh == nullptr)
                            continue;
                        const bool validate_bind_pose =
                            s_validate_bind_pose && !s_validated_bind_pose_entities.contains(mesh_entity);
                        Vector<Matrix4x4f> &palette = _matrix_palettes[mesh_entity];
                        component->_p_mesh->BuildSkinMatrixPalette(
                            std::span<const Matrix4x4f>(group._global_pose_palette.data(), group._global_pose_palette.size()),
                            palette);
                        if (validate_bind_pose)
                        {
                            f32 max_error = 0.0f;
                            Vector<Matrix4x4f> bind_palette;
                            skeleton.GetBindPose().GetMatrixPalette(bind_palette);
                            const Matrix4x4f &mesh_bind_global = component->_p_mesh->GetMeshBindGlobalTransform();
                            const Matrix4x4f &mesh_current_global_inv =
                                component->_p_mesh->GetMeshCurrentGlobalInverseTransform();
                            for (const Joint &joint : skeleton)
                                max_error = std::max(max_error, GetMatrixIdentityError(mesh_bind_global * joint._inv_bind_pos *
                                                                                        bind_palette[joint._self] * mesh_current_global_inv));
                            if (max_error < kBindPoseMatrixTolerance)
                            {
                                LOG_INFO("Skinning bind pose validation passed for entity {} (max error {})", mesh_entity,
                                         max_error);
                            }
                            else
                            {
                                LOG_ERROR("Skinning bind pose validation failed for entity {} (max error {})", mesh_entity,
                                          max_error);
                            }
                            s_validated_bind_pose_entities.emplace(mesh_entity);
                        }
                        if (_skinning_system->IsGpuSkinningEnabled())
                        {
                            PROFILE_BLOCK_CPU("AnimationSystem::UploadGpuSkinPose")
                            PoseHandle &pose_handle = _pose_handles[mesh_entity];
                            if (!pose_handle.IsValid())
                                pose_handle = _skinning_system->CreatePoseHandle();
                            _skinning_system->UploadPose(pose_handle,
                                                         std::span<const Matrix4x4f>(palette.data(), palette.size()));
                            _skinning_system->SetEntityPose(static_cast<u32>(mesh_entity), pose_handle);
                        }
                        else
                        {
                            PROFILE_BLOCK_CPU("AnimationSystem::SubmitCpuSkinning")
                            _skinning_system->Submit(component->_p_mesh.get(), palette, s_vertex_num_per_skin_task,
                                                      static_cast<u32>(mesh_entity));
                        }
                    }
                }
            }

            if (animator->_root_motion_mode == ERootMotionMode::kApply && !runtime._root_motion.IsIdentity())
            {
                if (TransformComponent *transform = r.GetComponent<TransformComponent>(entity); transform != nullptr)
                {
                    const Transform &current = transform->_local_transform;
                    const Vector3f position = current._position + current._rotation * runtime._root_motion._translation;
                    const Quaternion rotation = Quaternion::NormalizedQ(
                        runtime._root_motion._rotation * current._rotation);
                    transform->SetLocalPosition(position);
                    transform->SetLocalRotation(rotation);
                    runtime._root_motion_applied = true;
                }
            }

            if (SpriteRendererComponent *sprite_renderer = r.GetComponent<SpriteRendererComponent>(entity);
                sprite_renderer != nullptr && r.IsComponentEnabled<SpriteRendererComponent>(entity))
            {
                SpriteAnimationBinding &sprite_binding = _sprite_bindings[entity];
                for (u8 sample_index = 0u; sample_index < runtime._evaluation._sample_count; ++sample_index)
                {
                    const Guid &clip_id = runtime._evaluation._samples[sample_index]._clip;
                    const Ref<const AnimationClip> clip = ResolveClipSnapshot(clip_id);
                    if (clip != nullptr)
                        sprite_binding.Resolve(clip_id, clip);
                }
                runtime._sprite_bound = sprite_binding.EvaluateBinding(runtime._evaluation, *sprite_renderer);
                runtime._sprite_guid = sprite_renderer->_sprite_guid;
                runtime._sprite_snapshot = sprite_renderer->SpriteSnapshot();
            }
        }

        {
            PROFILE_BLOCK_CPU("AnimationSystem::Cleanup")
            for (auto runtime_iter = _animator_runtimes.begin(); runtime_iter != _animator_runtimes.end();)
            {
                if (!_entities.contains(runtime_iter->first))
                {
                    const Entity entity = runtime_iter->first;
                    ++runtime_iter;
                    RetireAnimatorRuntime(entity);
                }
                else
                    ++runtime_iter;
            }
            for (auto failed_iter = _failed_direct_clips.begin(); failed_iter != _failed_direct_clips.end();)
            {
                if (!_entities.contains(failed_iter->first))
                    failed_iter = _failed_direct_clips.erase(failed_iter);
                else
                    ++failed_iter;
            }
            for (auto pose_iter = _pose_handles.begin(); pose_iter != _pose_handles.end();)
            {
                // _entities only contains entities matching the AnimationSystem signature (AnimatorComponent).
                // Skinning poses are keyed by SkeletonMesh consumers, which may be hierarchy children instead.
                if (!r.IsAlive(pose_iter->first) || r.GetComponent<CSkeletonMesh>(pose_iter->first) == nullptr)
                    pose_iter = _pose_handles.erase(pose_iter);
                else
                    ++pose_iter;
            }
        }
        _updating = false;
        // Observer only copies this completed CPU value batch. It must not mutate Scene or re-enter Update.
        if (observe)
            _on_observed_events.Invoke(_event_queue.Events());
    }


    AnimationRuntimeSnapshot AnimationSystem::ReadSnapshot(const Register &registry, Entity entity) const
    {
        AnimationRuntimeSnapshot out;
        out._entity = entity;
        const auto unavailable = [&](const char *reason)
        {
            out._reason = reason;
            return out;
        };
        if (Application::Instance() != nullptr && !Application::IsMainThread())
            return unavailable("owner_thread_required");
        if (_updating)
            return unavailable("evaluation_in_progress");
        if (!registry.IsAlive(entity) || !_entities.contains(entity))
            return unavailable("animator_not_found");
        const auto *animator = registry.GetComponent<AnimatorComponent>(entity);
        if (animator == nullptr)
            return unavailable("animator_not_found");
        out._direct_clip = animator->_controller.IsEmpty();
        out._source = out._direct_clip ? animator->_clip : animator->_controller;
        if (!std::isfinite(animator->_speed))
            return unavailable("invalid_runtime_numeric");
        out._speed = animator->_speed;
        if (const auto commands = _pending_commands.find(entity); commands != _pending_commands.end())
            out._pending_commands = static_cast<u32>(commands->second.size());
        if (!registry.IsEntityEnabled(entity) || !registry.IsComponentEnabled<AnimatorComponent>(entity))
            return unavailable("disabled");
        if (out._source.IsEmpty())
            return unavailable("missing_source");
        const auto runtime_it = _animator_runtimes.find(entity);
        const auto controller_it = _controller_assets.find(entity);
        if (runtime_it == _animator_runtimes.end() || controller_it == _controller_assets.end() || controller_it->second == nullptr)
            return unavailable("source_not_ready");
        const auto &runtime = runtime_it->second;
        const auto &controller = *controller_it->second;
        const auto *instance = _animation_instances.Get(animator->_instance);
        if (instance == nullptr || !instance->_initialized)
            return unavailable("not_initialized");
        if (!animator->_started)
            return unavailable("not_started");
        if (runtime._source != out._source || runtime._evaluation_serial == 0u || runtime._evaluation_serial != _update_serial)
            return unavailable("evaluation_stale");
        out._bound_asset_revision = runtime._bound_asset_revision;
        const auto source_handle = AssetSystem::Get().GetHandle<Object>(out._source);
        out._current_asset_revision = AssetSystem::Get().Authoring().EditState(out._source)._revision;
        out._stale_asset = source_handle.Resolve().get() != runtime._source_snapshot.get() ||
            out._current_asset_revision != runtime._bound_asset_revision;
        for (const auto &blend : runtime._evaluated_blends)
        {
            const auto handle = AssetSystem::Get().GetHandle<BlendSpaceAsset>(blend._guid);
            out._stale_asset = out._stale_asset || blend._snapshot == nullptr ||
                handle.Resolve().get() != blend._snapshot.get() ||
                AssetSystem::Get().Authoring().EditState(blend._guid)._revision != blend._revision;
        }
        if (instance->_current_state >= controller.States().size())
            return unavailable("invalid_state");
        const auto &state = controller.States()[instance->_current_state];
        if (!std::isfinite(instance->_state_time) || !std::isfinite(instance->_next_state_time) || !std::isfinite(state._speed) ||
            !std::isfinite(instance->_speed) || !std::isfinite(instance->_current_motion_duration) ||
            !std::isfinite(instance->_transition_time) || !std::isfinite(instance->_transition_duration))
            return unavailable("invalid_runtime_numeric");
        const auto bounded_name = [&](const String &name)
        {
            out._truncated = out._truncated || name.size() > 256u;
            return name.size() <= 256u ? name : String{};
        };
        if (!out._direct_clip && std::count_if(controller.States().begin(), controller.States().end(),
            [&](const auto &candidate) { return candidate._name == state._name; }) != 1)
            return unavailable("ambiguous_current_state");
        out._current_state = out._direct_clip ? String{} : bounded_name(state._name);
        if (!out._direct_clip && instance->_next_state < controller.States().size())
            out._next_state = bounded_name(controller.States()[instance->_next_state]._name);
        out._state_seconds = instance->_state_time;
        out._next_state_seconds = instance->_next_state_time;
        out._motion_duration_seconds = instance->_current_motion_duration;
        out._loop = state._loop;
        const auto phase = [](f32 normalized, bool loop)
        {
            return loop ? normalized - std::floor(normalized) : std::clamp(normalized, 0.0f, 1.0f);
        };
        if (out._motion_duration_seconds > 0.0f)
        {
            out._exit_normalized = out._state_seconds / out._motion_duration_seconds;
            out._normalized_unwrapped = out._state_seconds * state._speed * instance->_speed / out._motion_duration_seconds;
            out._phase = phase(out._normalized_unwrapped, out._loop);
        }
        out._in_transition = instance->_in_transition;
        out._transition_elapsed_seconds = instance->_transition_time;
        out._transition_duration_seconds = instance->_transition_duration;
        out._transition_progress = out._in_transition && out._transition_duration_seconds > 0.0f ?
            std::clamp(out._transition_elapsed_seconds / out._transition_duration_seconds, 0.0f, 1.0f) : 0.0f;
        if (!std::isfinite(out._normalized_unwrapped) || !std::isfinite(out._phase) || !std::isfinite(out._exit_normalized))
        {
            out._exit_normalized = 0.0f;
            out._normalized_unwrapped = 0.0f;
            out._phase = 0.0f;
            return unavailable("invalid_runtime_numeric");
        }
        const auto &root = runtime._root_motion;
        if (!std::isfinite(root._translation.x) || !std::isfinite(root._translation.y) || !std::isfinite(root._translation.z) ||
            !std::isfinite(root._rotation.x) || !std::isfinite(root._rotation.y) || !std::isfinite(root._rotation.z) || !std::isfinite(root._rotation.w))
            return unavailable("invalid_runtime_numeric");
        out._root_motion = runtime._root_motion;
        out._root_motion_mode = animator->_root_motion_mode;
        out._root_motion_consumed = runtime._root_motion_consumed;
        out._root_motion_evaluated = runtime._root_motion_evaluated;
        out._root_motion_applied = runtime._root_motion_applied;
        out._diagnostics = runtime._command_diagnostics;
        out._truncated = out._truncated || runtime._command_diagnostics_truncated;
        out._observation_available = runtime._observed;
        if (runtime._observed)
        {
            out._observation = runtime._observation;
            out._truncated = out._truncated || out._observation._truncated;
        }
        out._truncated = out._truncated || controller.Parameters().size() > 128u;
        for (size_t index = 0u; index < controller.Parameters().size() && index < 128u; ++index)
        {
            const auto &parameter = controller.Parameters()[index];
            if (index >= instance->_float_parameters.size() || index >= instance->_int_parameters.size() ||
                index >= instance->_bool_parameters.size() || index >= instance->_triggers.size())
                return unavailable("parameter_storage_invalid");
            if (std::any_of(out._parameters.begin(), out._parameters.end(), [&](const auto &value) { return value._name == parameter._name; }))
                return unavailable("ambiguous_parameter");
            AnimationParameterSnapshot value;
            value._name = bounded_name(parameter._name);
            value._type = parameter._type;
            if (parameter._type == EAnimationParameterType::kFloat && !std::isfinite(instance->_float_parameters[index]))
                return unavailable("invalid_runtime_numeric");
            value._float_value = instance->_float_parameters[index];
            value._int_value = instance->_int_parameters[index];
            value._bool_value = parameter._type == EAnimationParameterType::kTrigger ?
                instance->_triggers[index] != 0u : instance->_bool_parameters[index] != 0u;
            out._parameters.push_back(std::move(value));
        }
        bool requires_sprite = false;
        bool requires_skeleton = false;
        bool resolved = runtime._evaluation._sample_count != 0u;
        for (u8 index = 0u; index < runtime._evaluation._sample_count; ++index)
        {
            AnimationMotionSnapshot motion;
            const auto &sample = runtime._evaluation._samples[index];
            if (!std::isfinite(sample._time) || !std::isfinite(sample._weight))
                return unavailable("invalid_runtime_numeric");
            motion._sample = sample;
            motion._evaluated_asset_revision = runtime._clip_revisions[index];
            const auto &clip = runtime._evaluated_clips[index];
            motion._resolved = clip != nullptr && std::isfinite(clip->Duration()) && clip->Duration() > 0.0f;
            if (motion._resolved)
            {
                motion._skeleton = clip->SkeletonGuid();
                motion._duration_seconds = clip->Duration();
                motion._sprite_track = !clip->SpriteTrack().Empty();
                motion._sample_seconds = motion._sample._normalized_time ? motion._sample._time * clip->Duration() : motion._sample._time;
                motion._normalized_unwrapped = clip->Duration() > 0.0f ? motion._sample_seconds / clip->Duration() : 0.0f;
                motion._phase = phase(motion._normalized_unwrapped, motion._sample._loop);
                if (!std::isfinite(motion._sample_seconds) || !std::isfinite(motion._normalized_unwrapped) || !std::isfinite(motion._phase))
                    return unavailable("invalid_runtime_numeric");
                requires_sprite = requires_sprite || motion._sprite_track;
                requires_skeleton = requires_skeleton || clip->Size() != 0u;
                const auto handle = AssetSystem::Get().GetHandle<AnimationClip>(motion._sample._clip);
                motion._current_asset_revision = AssetSystem::Get().Authoring().EditState(motion._sample._clip)._revision;
                out._stale_asset = out._stale_asset || handle.Resolve().get() != clip.get() ||
                    motion._current_asset_revision != motion._evaluated_asset_revision;
            }
            resolved = resolved && motion._resolved;
            out._motions.push_back(std::move(motion));
        }
        bool skeleton_bound = !runtime._skeleton_groups.empty();
        for (const auto &[key, group] : runtime._skeleton_groups)
        {
            (void)key;
            if (out._bindings.size() == 128u)
            {
                out._truncated = true;
                break;
            }
            AnimationBindingSnapshot binding;
            if (group._skeleton_asset != nullptr)
            {
                binding._skeleton = AssetSystem::Get().GetAssetRegistry().FindCurrent(group._skeleton_asset->ID())._guid;
                binding._joint_count = group._skeleton_asset->GetSkeleton().JointNum();
            }
            for (const Entity consumer : group._consumers)
            {
                const auto *component = registry.GetComponent<CSkeletonMesh>(consumer);
                const auto saved = group._consumer_meshes.find(consumer);
                bool valid = registry.IsAlive(consumer) && registry.IsEntityEnabled(consumer) &&
                    registry.IsComponentEnabled<CSkeletonMesh>(consumer) && component != nullptr && component->_p_mesh != nullptr &&
                    saved != group._consumer_meshes.end() && component->_p_mesh.get() == saved->second.get() &&
                    component->_p_mesh->SkeletonSnapshot().get() == group._skeleton_asset.get();
                Entity ancestor = consumer;
                u32 depth = 0u;
                while (valid && ancestor != entity)
                {
                    const auto *hierarchy = registry.GetComponent<CHierarchy>(ancestor);
                    if (++depth > 128u)
                        out._truncated = true;
                    valid = depth <= 128u && hierarchy != nullptr && registry.GetComponent<AnimatorComponent>(ancestor) == nullptr;
                    ancestor = valid ? hierarchy->_parent : kInvalidEntity;
                    valid = valid && registry.IsAlive(ancestor);
                }
                if (valid)
                    ++binding._consumer_count;
            }
            for (u8 index = 0u; index < runtime._evaluation._sample_count; ++index)
            {
                const auto *clip = group._binding.FindClip(runtime._evaluation._samples[index]._clip);
                if (clip == nullptr)
                {
                    ++binding._unbound_tracks;
                    continue;
                }
                for (u32 track = 0u; track < clip->Size(); ++track)
                    if (clip->GetIdAtIndex(track) >= binding._joint_count)
                        ++binding._unbound_tracks;
            }
            skeleton_bound = skeleton_bound && binding._consumer_count != 0u && binding._consumer_count == group._consumers.size() &&
                binding._unbound_tracks == 0u;
            out._bindings.push_back(binding);
        }
        if (const auto *sprite = registry.GetComponent<SpriteRendererComponent>(entity); sprite != nullptr)
            out._sprite = sprite->_sprite_guid;
        const auto *sprite = registry.GetComponent<SpriteRendererComponent>(entity);
        out._sprite_bound = runtime._sprite_bound && sprite != nullptr && registry.IsComponentEnabled<SpriteRendererComponent>(entity) &&
            sprite->_sprite_guid == runtime._sprite_guid && sprite->SpriteSnapshot().get() == runtime._sprite_snapshot.get();
        out._binding_valid = resolved && (!requires_sprite || out._sprite_bound) && (!requires_skeleton || skeleton_bound);
        if (!resolved)
            out._diagnostics.push_back("missing_motion");
        if (out._stale_asset)
            out._diagnostics.push_back("stale_asset_snapshot");
        if (!out._binding_valid)
            out._diagnostics.push_back("binding_unavailable_or_unbound_tracks");
        if (out._speed == 0.0f)
            out._diagnostics.push_back("speed_zero");
        if (out._diagnostics.size() > 128u)
        {
            out._diagnostics.resize(128u);
            out._truncated = true;
        }
        out._available = resolved && !out._stale_asset;
        out._reason = !resolved ? "missing_motion" : out._stale_asset ? "stale_asset_snapshot" : "";
        return out;
    }

    void AnimationSystem::RetireAnimatorRuntime(Entity entity)
    {
        if (const auto runtime = _animator_runtimes.find(entity); runtime != _animator_runtimes.end())
        {
            _animation_instances.Destroy(runtime->second._instance);
            _animator_runtimes.erase(runtime);
        }
        _matrix_palettes.erase(entity);
        _controllers.erase(entity);
        _controller_assets.erase(entity);
        _controller_ids.erase(entity);
        _blend_space_assets.erase(entity);
        _blend_space_revisions.erase(entity);
        _sprite_bindings.erase(entity);
        _failed_direct_clips.erase(entity);
        _pending_commands.erase(entity);
    }

    void AnimationSystem::OnPushEntity(Entity entity)
    {
        // Signature insertion also covers remove/re-add before another Update: no old instance or commands may survive.
        RetireAnimatorRuntime(entity);
        // Explicit commands create their own row; failed entity restoration must leave no empty pending-command sidecar.
    }

    void AnimationSystem::WaitFor() const
    {
        if (_skinning_system != nullptr)
            _skinning_system->WaitFor();
    }
}
