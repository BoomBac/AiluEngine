#pragma once
#include "Framework/Math/Transform.h"
#include "Framework/Math/Guid.h"

#include "Animation/AnimationSystem.h"
#include "Render/Texture.h"
#include "Animation/Clip.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Objects/Type.h"
#include "Render/2D/Sprite.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/SpriteComponents.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <format>
#include <iostream>
#include <stdexcept>

namespace Ailu::Tests::AnimationRuntimeFixture
{
    namespace fs = std::filesystem;
    inline u32 s_checks = 0u;
    inline constexpr f32 kStep = 1.0f / 60.0f;

    inline void Check(bool value, StringView message)
    {
        ++s_checks;
        if (!value)
            throw std::runtime_error(String(message));
        std::cout << "PASS " << message << '\n';
    }

    inline bool Near(f32 a, f32 b, f32 tolerance = 0.0001f) { return std::isfinite(a) && std::abs(a - b) <= tolerance; }

    inline fs::path CheckRoot(int argc, char **argv)
    {
        if (argc != 4 || StringView(argv[2]) != "--expected-tests")
            throw std::invalid_argument("usage: <fresh-run> --expected-tests <task-tests>");
        const auto allowed = fs::weakly_canonical(fs::absolute(argv[3]));
        const auto suite = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204");
        const auto merge_suite = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01");
        const auto selected_suite = allowed.parent_path() == merge_suite ? merge_suite : suite;
        const auto task = allowed.lexically_relative(selected_suite);
        if (!fs::is_directory(allowed) || task.empty() || task.is_absolute() || std::distance(task.begin(), task.end()) != 1 || *task.begin() == "..")
            throw std::invalid_argument("expected-tests must be one existing private task root");
        const auto root = fs::weakly_canonical(fs::absolute(argv[1]));
        const auto relative = root.lexically_relative(allowed);
        const auto project = root.lexically_relative(allowed / "project");
        if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || fs::exists(root) ||
            (!project.empty() && !project.is_absolute() && *project.begin() != ".."))
            throw std::invalid_argument("fresh run must be private and outside the preserved task project");
        return root;
    }

    struct Environment
    {
        fs::path _root;
        bool _allocator = false, _log = false, _time = false, _jobs = false, _scenes = false, _io = false;
        explicit Environment(fs::path root) : _root(std::move(root)) {}
        void Initialize()
        {
            fs::create_directories(_root / "Engine");
            fs::create_directories(_root / "project/Assets");
            fs::create_directories(_root / "project/Library");
            std::ofstream(_root / "Engine/assetdb.alasset") << "{\"assets\":[]}";
            fs::current_path(_root);
            Allocator::Init();
            _allocator = true;
            LogMgr::Init();
            _log = true;
            TimeMgr::Init();
            _time = true;
            Check(TimeMgr::Get().Initialize() == 0, "private native clock initializes");
            Enum::InitTypeInfo();
            JobSystem::Init(2u);
            _jobs = true;
            Core::ThreadPool::Init(2u, "AnimationFixtureIO");
            _io = true;
            AssetSystem::Init();
            AssetSystemInitConfig config;
            config._engine_root = _root / "Engine";
            config._project_root = _root / "project";
            config._project_asset_root = config._project_root / "Assets";
            config._project_library_root = config._project_root / "Library";
            config._project_database_path = config._project_library_root / "AssetDatabase.json";
            config._cache_root = config._project_library_root;
            config._mount_project = true;
            config._mount_editor = false;
            config._cpu_only = true;
            config._validate_builtin_roots = true;
            Check(AssetSystem::Get().Initialize(config) == 0, "private CPU ResourceMgr initializes");
            SceneManagement::SceneMgr::Init();
            _scenes = true;
            g_engine_config._enable_compute_skinning = false;
        }
        ~Environment()
        {
            if (_scenes)
                SceneManagement::SceneMgr::Shutdown();
            if (AssetSystem::TryGet() != nullptr)
            {
                AssetSystem::Get().BeginShutdown();
                AssetSystem::Get().Drain();
                AssetSystem::Get().ReleaseRuntimeResources();
                AssetSystem::Shutdown();
            }
            if (_io)
                Core::ThreadPool::Shutdown();
            if (_jobs)
                JobSystem::Shutdown();
            if (_time)
            {
                TimeMgr::Get().Finalize();
                TimeMgr::Shutdown();
            }
            if (_allocator)
                Allocator::Shutdown();
            if (_log)
                LogMgr::Shutdown();
        }
    };

    template<class T> Guid Save(StringView name, const Ref<T> &object)
    {
        const auto saved = AssetSystem::Get().Authoring().CreateAndSave("project://Runtime/" + String(name) + ".alasset", object);
        Check(saved._success && !saved._guid.IsEmpty(), "real handler saves runtime fixture asset");
        return saved._guid;
    }

    struct Assets
    {
        Vector<Guid> _sprites;
        Guid _idle, _run, _attack, _controller, _blend, _blend_controller, _skeleton, _skeleton_clip;
        Ref<SkeletonAsset> _skeleton_object;
        AnimationParameterId _speed = kInvalidAnimationParameter;
        AnimationParameterId _trigger = kInvalidAnimationParameter;
        void Create()
        {
            Render::TextureDesc description;
            description._width = description._height = description._mip_num = 1u;
            description._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
            const Guid texture = Save("Texture", MakeRef<Render::Texture2D>(description));
            for (u32 index = 0u; index < 3u; ++index)
            {
                auto sprite = MakeRef<Render::Sprite>("Frame" + std::to_string(index));
                sprite->SetTexture(texture, AssetSystem::Get().GetHandle<Render::Texture2D>(texture).ResolveMutableSnapshot());
                _sprites.push_back(Save("Frame" + std::to_string(index), sprite));
            }
            const auto clip = [&](const char *name, f32 duration, bool loop, u32 event_id)
            {
                auto result = MakeRef<AnimationClip>();
                result->Name(name);
                result->Duration(duration);
                result->StartTime(0.0f);
                result->EndTime(duration);
                result->FrameCount(3u);
                result->FrameRate(3.0f / duration);
                result->FrameDuration(duration / 3.0f);
                result->IsLooping(loop);
                for (u32 index = 0u; index < 3u; ++index)
                    result->SpriteTrack().AddFrame({duration * static_cast<f32>(index) / 3.0f, _sprites[index]});
                result->AddEvent({duration * 0.25f, event_id, EAnimationEventKind::kGameplay});
                return Save(name, result);
            };
            _idle = clip("Idle", 1.0f, true, AnimationEventNameHash("IdleBeat"));
            _run = clip("Run", 1.0f, true, AnimationEventNameHash("Footstep"));
            _attack = clip("Attack", 0.2f, false, AnimationEventNameHash("Hit"));
            auto controller = MakeRef<AnimationControllerAsset>("Locomotion");
            _speed = controller->AddParameter("Speed", EAnimationParameterType::kFloat);
            _trigger = controller->AddParameter("Attack", EAnimationParameterType::kTrigger);
            controller->AddParameter("Mode", EAnimationParameterType::kInt);
            controller->AddParameter("Flag", EAnimationParameterType::kBool);
            for (const auto &[name, id] : Vector<std::pair<String, Guid>>{{"Idle", _idle}, {"Run", _run}, {"Attack", _attack}})
            {
                AnimationState state;
                state._name = name;
                state._motion._asset = id;
                state._loop = name != "Attack";
                controller->AddState(std::move(state));
            }
            AnimationTransition move;
            move._from_state = 0u;
            move._to_state = 1u;
            move._duration = 0.1f;
            move._conditions.push_back({_speed, EAnimationConditionOp::kGreater, 0.5f});
            controller->AddTransition(move);
            move._from_state = 1u;
            move._to_state = 0u;
            move._conditions[0]._op = EAnimationConditionOp::kLessEqual;
            controller->AddTransition(move);
            AnimationTransition attack;
            attack._to_state = 2u;
            attack._duration = 0.05f;
            attack._conditions.push_back({_trigger, EAnimationConditionOp::kTriggered});
            controller->AddTransition(attack);
            AnimationTransition exit;
            exit._from_state = 2u;
            exit._to_state = 0u;
            exit._duration = 0.0f;
            exit._has_exit_time = true;
            exit._exit_time = 1.0f;
            controller->AddTransition(exit);
            _controller = Save("Controller", controller);
            auto blend = MakeRef<BlendSpaceAsset>("Blend");
            blend->AddSample({_idle, {0.0f, 0.0f}});
            blend->AddSample({_run, {1.0f, 0.0f}});
            _blend = Save("Blend", blend);
            auto blend_controller = MakeRef<AnimationControllerAsset>("BlendController");
            const auto blend_parameter = blend_controller->AddParameter("BlendX", EAnimationParameterType::kFloat);
            AnimationState blend_state;
            blend_state._name = "Blend";
            blend_state._motion = {EAnimationMotionType::kBlendSpace, _blend, blend_parameter};
            blend_controller->AddState(blend_state);
            _blend_controller = Save("BlendController", blend_controller);
            _skeleton_object = MakeRef<SkeletonAsset>();
            Joint joint;
            joint._name = "Root";
            _skeleton_object->GetSkeletonMutable().AddJoint(joint);
            _skeleton_object->GetSkeletonMutable().SetBindPoseLocalTransform(0u, Transform{});
            _skeleton_object->Rebuild();
            _skeleton = Save("Skeleton", _skeleton_object);
            auto skeletal = MakeRef<AnimationClip>();
            skeletal->Duration(1.0f);
            skeletal->StartTime(0.0f);
            skeletal->EndTime(1.0f);
            skeletal->FrameRate(60.0f);
            skeletal->FrameCount(61u);
            skeletal->FrameDuration(kStep);
            skeletal->IsLooping(true);
            skeletal->SkeletonGuid(_skeleton);
            auto &position = (*skeletal)[0u].GetPositionTrack();
            position.Resize(2u);
            position.SetInterpolation(EInterpolationType::kLinear);
            position[0u] = {};
            position[1u] = {};
            position[1u]._time = 1.0f;
            position[1u]._value[0u] = 1.0f;
            skeletal->GetRootMotionSettings()._enabled = true;
            skeletal->GetRootMotionSettings()._root_bone_name = "Root";
            skeletal->AddEvent({0.25f, AnimationEventNameHash("BoneBeat"), EAnimationEventKind::kGameplay});
            _skeleton_clip = Save("SkeletalClip", skeletal);
        }
    };

    struct Actor
    {
        Ref<SceneManagement::Scene> _scene;
        ECS::AnimationSystem *_system = nullptr;
        ECS::Entity _entity = ECS::kInvalidEntity;
        Vector<AnimationEventMessage> _events;
        ECS::AnimationSystem::EventObserver::EventView _view;
        ECS::AnimationSystem::EventObserver::Handle _subscription = 0u;
        Actor(const Guid &source, bool direct, bool observe = true)
        {
            _scene = MakeRef<SceneManagement::Scene>("RuntimeFixture", false);
            auto &registry = _scene->GetRegister();
            ECS::Signature signature;
            signature.set(registry.GetComponentTypeID<ECS::AnimatorComponent>());
            _system = registry.RegisterSystem<ECS::AnimationSystem>(signature);
            _entity = _scene->AddObject("Actor");
            auto &animator = registry.AddComponent<ECS::AnimatorComponent>(_entity);
            if (direct)
                animator._clip = source;
            else
                animator._controller = source;
            registry.AddComponent<ECS::SpriteRendererComponent>(_entity);
            if (observe)
            {
                _view = _system->ObserveEvents();
                _subscription = _view.Subscribe([this](std::span<const AnimationEventMessage> batch)
                {
                    _events.insert(_events.end(), batch.begin(), batch.end());
                });
            }
        }
        ~Actor()
        {
            _view.Unsubscribe(_subscription);
            SceneManagement::SceneShutdownContext context;
            _scene->Shutdown(context);
        }
        void Tick(u32 count = 1u)
        {
            for (u32 index = 0u; index < count; ++index)
            {
                _system->Update(_scene->GetRegister(), kStep);
                _system->WaitFor();
            }
        }
        AnimationRuntimeSnapshot Snapshot() const { return _system->ReadSnapshot(_scene->GetRegister(), _entity); }
    };

    inline void PublishChangedBlend(const Assets &assets)
    {
        auto &resources = AssetSystem::Get();
        const auto edit = resources.Authoring().EditState(assets._blend);
        const auto handle = resources.GetHandle<BlendSpaceAsset>(assets._blend);
        auto candidate = MakeRef<BlendSpaceAsset>("RevisedBlend");
        candidate->AddSample({assets._idle, {0.0f, 0.0f}});
        candidate->AddSample({assets._run, {2.0f, 0.0f}});
        String error;
        Check(resources.Authoring().PublishEditedAsset(assets._blend, candidate, edit._revision, handle.GetRevision(), error),
            "real same-GUID BlendSpace publication succeeds through the existing asset boundary");
    }

    inline Vector<String> Replay(const Assets &assets)
    {
        Actor actor(assets._controller, false);
        Check(!actor.Snapshot()._available, "snapshot before first update is explicitly unavailable");
        actor.Tick();
        auto state = actor.Snapshot();
        Check(state._available && state._current_state == "Idle" && state._observation_available,
            "actual 60Hz controller begins Idle with observed predicates");
        Check(!state._observation._transitions.empty() && state._observation._transitions.front()._reason == "condition_not_met",
            "unmet real trigger is diagnosed by the existing condition predicate");
        actor._system->SetFloat(actor._entity, assets._speed, 1.0f);
        Check(actor.Snapshot()._pending_commands == 1u, "parameter command is visibly queued before actual evaluation");
        actor.Tick();
        Check(actor.Snapshot()._pending_commands == 0u && actor.Snapshot()._next_state == "Run", "real command consumption starts Idle to Run");
        actor.Tick(3u);
        state = actor.Snapshot();
        Check(state._in_transition && Near(state._transition_progress, 0.5f) && state._motions.size() == 2u,
            "independent 3/60 seconds midpoint oracle observes real transition");
        Check(Near(state._motions[0]._sample._weight, 0.5f) && Near(state._motions[1]._sample._weight, 0.5f),
            "actual AnimationEvaluation weights equal the predetermined midpoint oracle");
        Vector<String> replay{std::format("{}:{}:{}", state._current_state, state._next_state, state._transition_progress)};
        actor.Tick(4u);
        Check(actor.Snapshot()._current_state == "Run" && !actor.Snapshot()._in_transition, "Run becomes actual current state");
        actor._system->SetFloat(actor._entity, assets._speed, 0.0f);
        actor.Tick(8u);
        Check(actor.Snapshot()._current_state == "Idle", "Speed zero returns Run to Idle");
        actor._system->SetTrigger(actor._entity, assets._trigger);
        actor.Tick();
        Check(actor.Snapshot()._next_state == "Attack" && !actor.Snapshot()._parameters[1u]._bool_value, "actual trigger is consumed into Attack transition");
        actor.Tick(4u);
        Check(actor.Snapshot()._current_state == "Attack", "Attack transition completes with actual source state");
        actor.Tick(14u);
        Check(actor.Snapshot()._current_state == "Idle", "nonloop Attack exit-time rule returns to Idle");
        u32 hits = 0u;
        for (const auto &event : actor._events)
        {
            if (event._event_id == AnimationEventNameHash("Hit"))
            {
                ++hits;
                Check(event._clip == assets._attack && event._state == "Attack" && Near(event._key_seconds, 0.05f) && event._provenance_available,
                    "observed real Hit carries clip/state/key provenance before queue clear");
            }
            replay.push_back(std::format("{}:{}:{}", event._event_id, event._state, event._key_seconds));
        }
        Check(hits == 1u, "nonloop Attack emits Hit exactly once");
        replay.push_back(std::format("{}:{}", actor.Snapshot()._current_state, actor.Snapshot()._state_seconds));
        return replay;
    }

    inline void Run(const Assets &assets)
    {
        Check(Replay(assets) == Replay(assets), "two same-configuration 60Hz replays have identical behavior trace");
        Actor typed(assets._controller, false);
        typed._system->SetFloat(typed._entity, 2u, 7.0f);
        typed.Tick();
        const auto invalid_parameter = typed.Snapshot();
        Check(std::find(invalid_parameter._diagnostics.begin(), invalid_parameter._diagnostics.end(),
            "parameter_command_type_mismatch") != invalid_parameter._diagnostics.end() &&
            invalid_parameter._parameters[2u]._int_value == 0,
                "real wrong-type parameter command exposes a diagnostic without changing legacy typed storage behavior");
        typed._system->SetInt(typed._entity, 2u, 7);
        typed.Tick();
        Check(typed.Snapshot()._parameters[2u]._int_value == 7 && typed.Snapshot()._diagnostics.empty(),
            "correct native parameter command repairs the injected control fault");
        for (u32 index = 0u; index < 129u; ++index)
            typed._system->SetFloat(typed._entity, 2u, 8.0f);
        typed.Tick();
        Check(typed.Snapshot()._truncated && typed.Snapshot()._diagnostics.size() == 128u && typed.Snapshot()._parameters[2u]._int_value == 7,
            "129 real wrong-type commands mark dropped diagnostics without changing typed command behavior");
        typed._system->SetInt(typed._entity, 2u, 9);
        typed.Tick();
        Check(!typed.Snapshot()._truncated && typed.Snapshot()._parameters[2u]._int_value == 9,
            "next complete command batch repairs diagnostic truncation");
        Actor restarted(assets._controller, false);
        restarted.Tick(2u);
        restarted._system->SetTrigger(restarted._entity, assets._trigger);
        auto &restart_registry = restarted._scene->GetRegister();
        restart_registry.RemoveComponent<ECS::AnimatorComponent>(restarted._entity);
        restart_registry.AddComponent<ECS::AnimatorComponent>(restarted._entity)._controller = assets._controller;
        Check(!restarted.Snapshot()._available && restarted.Snapshot()._pending_commands == 0u,
            "same-entity Animator remove/re-add invalidates old evaluation and unconsumed trigger before Update");
        restarted.Tick();
        Check(restarted.Snapshot()._current_state == "Idle" && restarted.Snapshot()._next_state.empty() && Near(restarted.Snapshot()._state_seconds, kStep),
            "replacement Animator starts fresh even when removed and re-added between updates");
        Actor direct(assets._idle, true);
        direct.Tick(130u);
        auto state = direct.Snapshot();
        Check(state._available && state._direct_clip && state._current_state.empty() && state._next_state.empty(),
            "direct Clip never invents controller state names");
        Check(Near(state._normalized_unwrapped, 130.0f / 60.0f) && Near(state._phase, 1.0f / 6.0f), "loop reports separate unwrapped playback and phase");
        Check(state._sprite_bound && state._binding_valid, "Sprite binding snapshot is independent of visibility and skinning");
        auto &direct_registry = direct._scene->GetRegister();
        direct_registry.SetComponentEnabled<ECS::SpriteRendererComponent>(direct._entity, false);
        Check(!direct.Snapshot()._sprite_bound && !direct.Snapshot()._binding_valid,
            "disabling SpriteRenderer after Update invalidates binding without another tick");
        direct_registry.RemoveComponent<ECS::SpriteRendererComponent>(direct._entity);
        Check(!direct.Snapshot()._binding_valid, "removed SpriteRenderer cannot retain the last completed binding");
        direct_registry.AddComponent<ECS::SpriteRendererComponent>(direct._entity);
        Check(!direct.Snapshot()._binding_valid, "replacement SpriteRenderer is not certified before actual evaluation");
        direct.Tick();
        Check(direct.Snapshot()._binding_valid, "actual Sprite evaluation repairs replacement binding");
        Actor terminal(assets._attack, true);
        terminal.Tick(30u);
        Check(terminal.Snapshot()._available && !terminal.Snapshot()._loop && Near(terminal.Snapshot()._phase, 1.0f),
            "nonloop phase remains at terminal frame while raw time advances");
        Actor blend(assets._blend_controller, false);
        blend._system->SetFloat(blend._entity, 0u, 0.25f);
        blend.Tick();
        const auto weights = blend.Snapshot();
        Check(weights._motions.size() == 2u && Near(weights._motions[0]._sample._weight, 0.75f) && Near(weights._motions[1]._sample._weight, 0.25f),
            "actual 1D BlendSpace quarter-position weights follow independent 3:1 oracle");
        PublishChangedBlend(assets);
        Check(!blend.Snapshot()._available && blend.Snapshot()._stale_asset,
            "same-GUID BlendSpace publication invalidates retained evaluated weights immediately");
        blend.Tick();
        Check(!blend.Snapshot()._available && blend.Snapshot()._stale_asset,
            "evaluating retained old BlendSpace cannot erase its original binding revision");
        Actor rebound_blend(assets._blend_controller, false);
        rebound_blend._system->SetFloat(rebound_blend._entity, 0u, 0.25f);
        rebound_blend.Tick();
        Check(rebound_blend.Snapshot()._available && Near(rebound_blend.Snapshot()._motions[1u]._sample._weight, 0.125f),
            "new supported runtime binding uses published BlendSpace and independent revised weight oracle");
        Actor skeletal(assets._skeleton_clip, true);
        auto mesh = MakeRef<Render::SkeletonMesh>("InvisibleCpuSkeleton");
        mesh->SetSkeletonAsset(assets._skeleton, assets._skeleton_object);
        auto &registry = skeletal._scene->GetRegister();
        registry.RemoveComponent<ECS::SpriteRendererComponent>(skeletal._entity);
        registry.AddComponent<ECS::CSkeletonMesh>(skeletal._entity)._p_mesh = mesh;
        registry.GetComponent<ECS::AnimatorComponent>(skeletal._entity)->_root_motion_mode = ERootMotionMode::kExtractOnly;
        skeletal.Tick(2u);
        state = skeletal.Snapshot();
        Check(state._available && state._binding_valid && state._bindings.size() == 1u && state._bindings[0]._joint_count == 1u,
            "actual Skeleton CPU binding reports pose-independent facts without mesh visibility or GPU buffers");
        Check(state._root_motion_evaluated && !state._root_motion_consumed && Near(state._root_motion._translation.x, kStep),
            "real skeletal evaluation exposes unconsumed root translation");
        registry.SetComponentEnabled<ECS::CSkeletonMesh>(skeletal._entity, false);
        Check(!skeletal.Snapshot()._binding_valid && skeletal.Snapshot()._bindings[0u]._consumer_count == 0u,
            "disabled Skeleton consumer cannot retain a completed binding before next Update");
        registry.SetComponentEnabled<ECS::CSkeletonMesh>(skeletal._entity, true);
        registry.GetComponent<ECS::CSkeletonMesh>(skeletal._entity)->_p_mesh = MakeRef<Render::SkeletonMesh>("UnboundReplacement");
        Check(!skeletal.Snapshot()._binding_valid, "replacement Skeleton mesh cannot borrow old consumer binding");
        registry.GetComponent<ECS::CSkeletonMesh>(skeletal._entity)->_p_mesh = mesh;
        Check(skeletal.Snapshot()._binding_valid, "restoring exact evaluated Skeleton binding restores current validity");
        const auto delta = skeletal._system->ConsumeRootMotion(skeletal._entity);
        Check(Near(delta._translation.x, kStep) && skeletal.Snapshot()._root_motion_consumed && skeletal.Snapshot()._root_motion.IsIdentity(),
            "ConsumeRootMotion retains behavior and snapshot distinguishes consumption from identity output");
        registry.GetComponent<ECS::AnimatorComponent>(skeletal._entity)->_root_motion_mode = ERootMotionMode::kApply;
        skeletal.Tick();
        Check(skeletal.Snapshot()._root_motion_applied && Near(registry.GetComponent<ECS::TransformComponent>(skeletal._entity)->GetLocalPosition().x, kStep),
            "observed Apply mode preserves actual owner transform motion rather than consuming it in snapshot");
        auto unbound_clip = MakeRef<AnimationClip>();
        unbound_clip->CopyFrom(*AssetSystem::Get().GetHandle<AnimationClip>(assets._skeleton_clip).ResolveMutableSnapshot());
        unbound_clip->SetIdAtIndex(0u, 999u);
        const Guid unbound_guid = Save("UnboundSkeletonClip", unbound_clip);
        registry.GetComponent<ECS::AnimatorComponent>(skeletal._entity)->_clip = unbound_guid;
        skeletal.Tick();
        Check(skeletal.Snapshot()._available && !skeletal.Snapshot()._binding_valid && skeletal.Snapshot()._bindings[0u]._unbound_tracks == 1u,
            "real incompatible skeleton track is specifically diagnosed instead of treated as a valid bind");
        registry.GetComponent<ECS::AnimatorComponent>(skeletal._entity)->_clip = assets._skeleton_clip;
        skeletal.Tick();
        Check(skeletal.Snapshot()._binding_valid, "repairing the source through the existing binding path restores valid skeletal replay");
        registry.SetComponentEnabled<ECS::AnimatorComponent>(skeletal._entity, false);
        skeletal.Tick();
        Check(!skeletal.Snapshot()._available && skeletal.Snapshot()._reason == "disabled", "disabled Animator does not present a stale evaluation as current");
        registry.SetComponentEnabled<ECS::AnimatorComponent>(skeletal._entity, true);
        skeletal.Tick();
        Check(skeletal.Snapshot()._available, "reenabled Animator evaluates before becoming available");
        const auto before_unsubscribe = direct._events.size();
        direct._view.Unsubscribe(direct._subscription);
        direct._subscription = 0u;
        direct.Tick(70u);
        Check(direct._events.size() == before_unsubscribe && !direct.Snapshot()._observation_available,
            "observer removal disables trace/event provenance collection without changing animation");
        const auto old_entity = blend._entity;
        const auto guid = blend._scene->GetEntityGuid(old_entity);
        blend._scene->RemoveObject(old_entity);
        blend._scene->PrepareForRender();
        blend.Tick();
        Check(!blend._system->ReadSnapshot(blend._scene->GetRegister(), old_entity)._available, "deleted full Entity identity cannot read retired runtime");
        blend._entity = blend._scene->AddObject("Replacement", guid);
        auto &replacement = blend._scene->GetRegister().AddComponent<ECS::AnimatorComponent>(blend._entity);
        replacement._controller = assets._controller;
        blend._scene->GetRegister().AddComponent<ECS::SpriteRendererComponent>(blend._entity);
        Check(blend._entity != old_entity && !blend.Snapshot()._available, "persistent GUID reuse does not reuse old evaluation or queued parameter state");
        blend.Tick();
        Check(blend.Snapshot()._current_state == "Idle" && Near(blend.Snapshot()._parameters[0u]._float_value, 0.0f),
            "replacement generation starts a fresh actual animation instance");
        const auto source = AssetSystem::Get().GetHandle<AnimationControllerAsset>(assets._controller).ResolveMutableSnapshot();
        AssetSystem::Get().Authoring().MarkModified(assets._controller);
        Check(!blend.Snapshot()._available && blend.Snapshot()._stale_asset, "changed source revision is explicit stale, never a passing current snapshot");
        Actor repaired(assets._controller, false);
        repaired.Tick();
        Check(repaired.Snapshot()._available, "a new runtime binding observes the revised source at the supported clone boundary");
        Actor missing(Guid::Generate(), true);
        missing.Tick();
        Check(!missing.Snapshot()._available && missing.Snapshot()._reason == "source_not_ready", "missing Clip does not fabricate state or weights");
        auto large = MakeRef<AnimationControllerAsset>("LargeParameters");
        for (u32 index = 0u; index < 129u; ++index)
            large->AddParameter("Parameter" + std::to_string(index), EAnimationParameterType::kFloat);
        AnimationState large_state;
        large_state._name = "Idle";
        large_state._motion._asset = assets._idle;
        large->AddState(large_state);
        Actor bounded(Save("LargeParameters", large), false);
        bounded.Tick();
        Check(bounded.Snapshot()._truncated && bounded.Snapshot()._parameters.size() == 128u,
            "bounded parameter value copy explicitly marks truncation instead of certifying omitted data");
        Actor silent(assets._idle, true, false);
        silent.Tick(30u);
        Check(silent.Snapshot()._available && !silent.Snapshot()._observation_available && silent._events.empty(),
            "normal unobserved animation has no new trace or observer collection");
    }
}
