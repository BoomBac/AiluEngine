#pragma once
#ifndef __ANIM_SYS_H__
#define __ANIM_SYS_H__

#include "Animation/AnimationController.h"
#include "Animation/AnimationEvent.h"
#include "Animation/AnimationInstance.h"
#include "Animation/AnimationRuntimeSnapshot.h"
#include "Framework/Core/Delegate.h"
#include "Animation/BlendSpace.h"
#include "Animation/SkeletonAsset.h"
#include "Animation/Skeleton/SkeletonAnimationBinding.h"
#include "Animation/SkinningTypes.h"
#include "Animation/SpriteAnimationBinding.h"
#include "Scene/Entity.h"
#include "Render/CullingTypes.h"
#include "Render/RenderGraph/RenderGraphFwd.h"
#include <span>

namespace Ailu
{
    namespace Render
    {
        struct RenderPassContext;
    }

    namespace ECS
    {
        struct AnimatorComponent;
        class SkinningSystem;

        class AILU_API AnimationSystem : public System
        {
            DECLARE_SYSTEM(AnimationSystem)

        public:
            AnimationSystem();
            ~AnimationSystem() override;
            AnimationSystem(const AnimationSystem &) = delete;
            AnimationSystem &operator=(const AnimationSystem &) = delete;
            AnimationSystem(AnimationSystem &&other);
            AnimationSystem &operator=(AnimationSystem &&other);

            inline static u32 s_vertex_num_per_skin_task = 2000u;

            void Update(Register &r, f32 delta_time) final;
            std::span<const AnimationEventMessage> Events() const { return _event_queue.Events(); }
            // Main owner thread only. Copies existing CPU evaluation; never advances, loads assets or waits for skinning.
            AnimationRuntimeSnapshot ReadSnapshot(const Register &registry, Entity entity) const;
            using EventObserver = Delegate<std::span<const AnimationEventMessage>>;
            EventObserver::EventView ObserveEvents() { return _on_observed_events.GetEventView(); }
            ESystemPhase GetPhase() const final { return ESystemPhase::kAnimation; }
            void OnPushEntity(Entity entity) final;
            Ref<System> Clone() final;
            void WaitFor() const final;

            void SetFloat(Entity entity, AnimationParameterId id, f32 value);
            void SetInt(Entity entity, AnimationParameterId id, i32 value);
            void SetBool(Entity entity, AnimationParameterId id, bool value);
            void SetTrigger(Entity entity, AnimationParameterId id);
            void ResetTrigger(Entity entity, AnimationParameterId id);
            void PlayState(Entity entity, u16 state_index);
            RootMotionDelta ConsumeRootMotion(Entity entity);
            void SetBindPoseValidationEnabled(bool enabled);
            void PrepareVisibleSkinning(const Render::CullResult &cull_results);
            void RecordSkinningRenderGraph(Render::RDG::RenderGraph &graph, Render::RenderPassContext &data);
            [[nodiscard]] const Vector<Render::RDG::RGHandle> &GetSkinningOutputHandles() const noexcept;

        private:
            enum class EParameterCommandType : u8
            {
                kFloat,
                kInt,
                kBool,
                kTrigger,
                kResetTrigger,
                kPlayState
            };

            struct ParameterCommand
            {
                EParameterCommandType _type = EParameterCommandType::kFloat;
                AnimationParameterId _parameter = kInvalidAnimationParameter;
                f32 _float_value = 0.0f;
                i32 _int_value = 0;
                bool _bool_value = false;
                u16 _state = kInvalidAnimationState;
            };

            void QueueCommand(Entity entity, ParameterCommand command);
            void RetireAnimatorRuntime(Entity entity);
            void ApplyCommands(Entity entity, AnimationInstance &instance, AnimatorComponent &animator,
                               const AnimationControllerAsset &controller_asset, bool observe);
            Ref<const AnimationClip> ResolveClipSnapshot(const Guid &clip_id);
            void ResolveMotionAssets(Entity entity, const AnimationControllerAsset &controller_asset,
                                     AnimationController &controller);

            struct SkeletonRuntimeGroup
            {
                Ref<SkeletonAsset> _skeleton_asset;
                SkeletonAnimationBinding _binding;
                SkeletonPose _pose;
                Vector<Matrix4x4f> _global_pose_palette;
                Vector<Entity> _consumers;
                Map<Entity, Ref<const Object>> _consumer_meshes;
            };

            struct BlendSnapshot
            {
                Guid _guid = Guid::EmptyGuid();
                Ref<const BlendSpaceAsset> _snapshot;
                u64 _revision = 0u;
            };

            struct AnimatorRuntime
            {
                AnimationEvaluation _evaluation;
                Array<Ref<const AnimationClip>, 4> _evaluated_clips;
                Array<u64, 4> _clip_revisions{};
                Ref<const Object> _source_snapshot;
                Guid _source = Guid::EmptyGuid();
                u64 _bound_asset_revision = 0u;
                u64 _evaluation_serial = 0u;
                AnimationInstanceHandle _instance = kInvalidAnimationInstanceHandle;
                bool _root_motion_consumed = false;
                bool _root_motion_evaluated = false;
                bool _root_motion_applied = false;
                bool _sprite_bound = false;
                Guid _sprite_guid = Guid::EmptyGuid();
                Ref<const Render::Sprite> _sprite_snapshot;
                bool _command_diagnostics_truncated = false;
                Vector<BlendSnapshot> _evaluated_blends;
                bool _observed = false;
                AnimationControllerObservation _observation;
                Vector<String> _command_diagnostics;
                RootMotionDelta _root_motion;
                Map<const SkeletonAsset *, SkeletonRuntimeGroup> _skeleton_groups;
            };

            struct FailedDirectClip
            {
                Guid _guid = Guid::EmptyGuid();
                String _asset_path;
                bool _file_exists = false;
            };

            Map<Entity, AnimatorRuntime> _animator_runtimes;
            Map<Entity, Vector<Matrix4x4f>> _matrix_palettes;
            Map<Entity, PoseHandle> _pose_handles;
            Map<Entity, SpriteAnimationBinding> _sprite_bindings;
            Map<Entity, AnimationController> _controllers;
            Map<Entity, Guid> _controller_ids;
            Map<Entity, Ref<AnimationControllerAsset>> _controller_assets;
            Map<Entity, FailedDirectClip> _failed_direct_clips;
            Map<Entity, Map<Guid, Ref<BlendSpaceAsset>>> _blend_space_assets;
            Map<Entity, Map<Guid, u64>> _blend_space_revisions;
            Map<Entity, Vector<ParameterCommand>> _pending_commands;
            AnimationInstancePool _animation_instances;
            Scope<SkinningSystem> _skinning_system;
            AnimationEventQueue _event_queue;
            EventObserver _on_observed_events;
            u64 _update_serial = 0u;
            bool _updating = false;
            Vector<AnimationEvent> _event_scratch;
        };
    }
}

#endif // __ANIM_SYS_H__
