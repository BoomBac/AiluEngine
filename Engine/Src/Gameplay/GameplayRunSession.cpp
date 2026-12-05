#include "Framework/Core/FnvHash.h"
#include "Gameplay/GameplayRunSession.h"

#include "Animation/AnimationSystem.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Math/Guid.h"
#include "Framework/Script/ScriptSystem.h"
#include "Input/InputSystem.h"
#include "Physics/2D/Physics2DSystem.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace Ailu
{
    namespace
    {
        constexpr u32 kMaxInputCommands = 1024u;
        constexpr u32 kMaxEvents = 128u;
        constexpr size_t kMaxPhysicsIdentityCache = 256u;

        bool AnimationGuidAvailable(const Guid &guid)
        {
            const auto &text = guid.ToString();
            if (!guid.IsValid() || text.size() != 36u)
            {
                return false;
            }
            bool nonzero = false;
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const char ch = text[index];
                if (index == 8u || index == 13u || index == 18u || index == 23u)
                {
                    if (ch != '-')
                    {
                        return false;
                    }
                }
                else if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))
                {
                    nonzero = nonzero || ch != '0';
                }
                else
                {
                    return false;
                }
            }
            return nonzero;
        }

        Ref<ECS::AnimationSystem> AnimationOwner(const SceneManagement::Scene *scene)
        {
            if (scene != nullptr)
            {
                for (const auto &system: scene->GetRegister().SystemView())
                {
                    if (system != nullptr && system->GetSystemTypeId() == ECS::AnimationSystem::StaticSystemTypeId())
                    {
                        return std::static_pointer_cast<ECS::AnimationSystem>(system);
                    }
                }
            }
            return {};
        }

        bool AnimationGuidAvailable(const Guid &guid)
        {
            const auto &text = guid.ToString();
            if (!guid.IsValid() || text.size() != 36u)
            {
                return false;
            }
            bool nonzero = false;
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const char ch = text[index];
                if (index == 8u || index == 13u || index == 18u || index == 23u)
                {
                    if (ch != '-')
                    {
                        return false;
                    }
                }
                else if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))
                {
                    nonzero = nonzero || ch != '0';
                }
                else
                {
                    return false;
                }
            }
            return nonzero;
        }

        Ref<ECS::AnimationSystem> AnimationOwner(const SceneManagement::Scene *scene)
        {
            if (scene != nullptr)
            {
                for (const auto &system: scene->GetRegister().SystemView())
                {
                    if (system != nullptr && system->GetSystemTypeId() == ECS::AnimationSystem::StaticSystemTypeId())
                    {
                        return std::static_pointer_cast<ECS::AnimationSystem>(system);
                    }
                }
            }
            return {};
        }

        const char *ContactTypeToString(EPhysicsContact2DType type)
        {
            switch (type)
            {
                case EPhysicsContact2DType::kCollisionBegin: return "collision_begin";
                case EPhysicsContact2DType::kCollisionEnd: return "collision_end";
                case EPhysicsContact2DType::kTriggerBegin: return "trigger_begin";
                case EPhysicsContact2DType::kTriggerEnd: return "trigger_end";
            }
            return "contact";
        }

        void HashBytes(u64 &hash, const void *data, size_t size)
        {
            hash = Hash::Fnv1a64(data, size, hash);
        }

        void HashString(u64 &hash, StringView text)
        {
            HashBytes(hash, text.data(), text.size());
            const u8 separator = 0u;
            HashBytes(hash, &separator, sizeof(separator));
        }

        void HashFloat(u64 &hash, f32 value)
        {
            const i64 quantized = static_cast<i64>(std::llround(static_cast<f64>(value) * 1000.0));
            HashBytes(hash, &quantized, sizeof(quantized));
        }

        String EntityGuidString(const SceneManagement::Scene *scene, ECS::Entity entity)
        {
            const Guid *guid = scene != nullptr && entity != ECS::kInvalidEntity
                ? scene->FindEntityGuid(entity) : nullptr;
            return guid != nullptr ? guid->ToString() : String{};
        }
    }// namespace

    const char *GameplayRunSession::StateToString(EGameplayRunState state)
    {
        switch (state)
        {
            case EGameplayRunState::kIdle: return "idle";
            case EGameplayRunState::kRunning: return "running";
            case EGameplayRunState::kPaused: return "paused";
            case EGameplayRunState::kCompleted: return "completed";
            case EGameplayRunState::kFailed: return "failed";
            case EGameplayRunState::kCancelled: return "cancelled";
        }
        return "failed";
    }

    GameplayRunSession::~GameplayRunSession()
    {
        if (HasActiveRun())
        {
            String ignored;
            Stop(true, ignored);
        }
        DetachRunEvents();
    }

    const SceneManagement::Scene *GameplayRunSession::RuntimeScene() const
    {
        const auto lifetime = _scene_lifetime.lock();
        if (!HasActiveRun() || _runtime_scene == nullptr || lifetime == nullptr || lifetime->_scene != _runtime_scene ||
            SceneManagement::SceneMgr::Get().ActiveScene() != _runtime_scene || !SceneManagement::SceneMgr::Get().IsPlaying() ||
            _runtime_scene->ID() != _runtime_scene_id || _runtime_scene->AssetGuid().ToString() != _status._scene_guid)
        {
            return nullptr;
        }
        return _runtime_scene;
    }

    bool GameplayRunSession::Start(const GameplayRunConfig &config, String &error)
    {
        if (_step_in_progress)
        {
            error = "cannot start a gameplay run while the previous step is in progress";
            return false;
        }
        if (HasActiveRun())
        {
            error = "a gameplay run is already active";
            return false;
        }

        Application &application = Application::Get();
        InputSystem *input_system = application.GetInputSystemPtr();
        SceneManagement::Scene *source_scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (input_system == nullptr || source_scene == nullptr)
        {
            error = "application input system or active scene is unavailable";
            return false;
        }
        if (config._observe_ui_events && UI::GameUIService::Get() == nullptr)
        {
            error = "UI observation requires an initialized GameUIService";
            return false;
        }
        if (SceneManagement::SceneMgr::Get().IsPlaying() || SceneManagement::SceneMgr::Get().IsSimulating())
        {
            error = "editor play/simulate mode is already active";
            return false;
        }
        if (!config._scene_guid.empty() && source_scene->AssetGuid().ToString() != config._scene_guid)
        {
            error = "scene_guid does not match the active scene";
            return false;
        }
        if (!std::isfinite(config._fixed_delta_time) || config._fixed_delta_time < 0.0001f ||
            config._fixed_delta_time > 0.1f)
        {
            error = "fixed_delta_time must be within [0.0001, 0.1]";
            return false;
        }

        _config = config;
        _config._steps_per_tick = std::clamp(_config._steps_per_tick == 0u ? 16u : _config._steps_per_tick, 1u, 256u);
        _config._max_steps = _config._max_steps == 0u ? 36000u : _config._max_steps;
        if (_config._run_id.empty())
            _config._run_id = std::format("gameplay_{}", _next_run_serial++);

        _status = {};
        _status._run_id = _config._run_id;
        _status._run_instance = Guid::Generate().ToString();
        _status._fixed_delta_time = _config._fixed_delta_time;
        _status._seed = _config._seed;
        _status._scene_guid = source_scene->AssetGuid().ToString();
        _status._state = EGameplayRunState::kRunning;
        _input_commands.clear();
        _events.clear();
        _events_truncated = false;
        _next_event_sequence = 1u;
        _animation_trace_reason.clear();
        _animation_last_completed_step = 0u;
        _animation_step_in_progress = false;
        _callback_lifetime = std::make_shared<u8>(0u);
        const std::weak_ptr<u8> weak_run = _callback_lifetime;
        if (ScriptSystem *scripts = ScriptSystem::TryGet())
        {
            scripts->SetGameplayEventSink([this, weak_run](StringView type, StringView entity_guid, StringView payload)
            {
                if (weak_run.expired())
                {
                    return;
                }
                RecordEvent(String(type), String(entity_guid), {}, Vector3f::kZero, Vector2f::kZero, String(payload));
            });
        }

        _automatic_input_was_enabled = application.IsAutomaticInputUpdateEnabled();
        _automatic_scene_was_enabled = application.IsAutomaticSceneUpdateEnabled();
        _device_polling_was_enabled = input_system->IsDevicePollingEnabled();
        _application_state_saved = true;
        application.SetAutomaticInputUpdateEnabled(false);
        application.SetAutomaticSceneUpdateEnabled(false);
        input_system->SetDevicePollingEnabled(false);
        input_system->ClearActionOverrides();

        SceneManagement::SceneMgr::Get().EnterPlayMode();
        SceneManagement::Scene *runtime_scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (runtime_scene == nullptr || runtime_scene == source_scene || !SceneManagement::SceneMgr::Get().IsPlaying())
        {
            error = "failed to enter play mode";
            _status._state = EGameplayRunState::kFailed;
            _status._error_code = "play_mode_failed";
            _status._error_message = error;
            ResetRuntimeState(true, false);
            return false;
        }
        _runtime_scene = runtime_scene;
        _scene_lifetime = runtime_scene->LifetimeReference();
        _runtime_scene_id = runtime_scene->ID();
        if (RuntimeScene() == nullptr)
        {
            error = "runtime scene identity does not match the started run";
            return Fail("scene_identity_mismatch", error);
        }
        _status._scene_revision = runtime_scene->EditRevision();
        if (ECS::Physics2DSystem *physics = runtime_scene->GetRegister().GetSystem<ECS::Physics2DSystem>())
        {
            _contact_events = physics->World()._OnContact;
            _contact_handle = _contact_events.Subscribe([this, weak_run](const PhysicsContact2D &contact)
            {
                if (weak_run.expired())
                {
                    return;
                }
                const SceneManagement::Scene *scene = RuntimeScene();
                if (scene == nullptr)
                {
                    return;
                }
                if (_config._observe_physics_events)
                {
                    RecordPhysics2D(contact);
                    return;
                }
                RecordEvent(ContactTypeToString(contact._type),
                            EntityGuidString(scene, contact._entity_a),
                            EntityGuidString(scene, contact._entity_b),
                            Vector3f(contact._point.x, contact._point.y, 0.0f),
                            contact._normal,
                            std::format("object_types={},{}", static_cast<u32>(contact._object_type_a),
                                        static_cast<u32>(contact._object_type_b)));
            });
        }
        AttachPhysicsObservation();
        AttachAnimationEvents();
        if (_config._observe_ui_events)
        {
            UI::GameUIService *game_ui = UI::GameUIService::Get();
            if (game_ui == nullptr)
            {
                error = "GameUIService became unavailable while starting the run";
                return Fail("not_ready", error);
            }
            _ui_events = game_ui->GetObservationEventView();
            _ui_event_handle = _ui_events.Subscribe([this, weak_run](const UI::GameUIObservationEvent &value)
            {
                if (weak_run.expired())
                {
                    return;
                }
                const SceneManagement::Scene *scene = RuntimeScene();
                if (scene == nullptr || value._scene_guid != scene->AssetGuid() || value._scene_instance_id != _runtime_scene_id)
                {
                    return;
                }
                GameplayEvent event;
                event._type = value._type;
                event._domain = "ui";
                event._ui_event = value;
                AppendEvent(std::move(event));
            });
            if (_ui_event_handle == Delegate<const UI::GameUIObservationEvent &>::kInvalidHandle)
            {
                error = "UI observation channel is unavailable";
                return Fail("not_ready", error);
            }
        }
        RecordEvent("run_start", {}, {}, Vector3f::kZero);
        LOG_INFO("[Gameplay] run started: id={} scene={} fixed_dt={} max_steps={}", _status._run_id,
                 _status._scene_guid, _status._fixed_delta_time, _config._max_steps);
        return true;
    }

    bool GameplayRunSession::RequestSteps(u32 steps, String &error)
    {
        if (_status._state != EGameplayRunState::kRunning)
        {
            error = "gameplay run is not running";
            return false;
        }
        if (steps == 0u)
        {
            error = "steps must be positive";
            return false;
        }
        const u64 target = _status._step_index + steps;
        if (target > _config._max_steps)
        {
            error = std::format("requested target step {} exceeds max_steps {}", target, _config._max_steps);
            return false;
        }
        _status._target_steps = target;
        return true;
    }

    bool GameplayRunSession::Pause(String &error)
    {
        if (_status._state != EGameplayRunState::kRunning)
        {
            error = "gameplay run is not running";
            return false;
        }
        _status._state = EGameplayRunState::kPaused;
        return true;
    }

    bool GameplayRunSession::Resume(String &error)
    {
        if (_status._state != EGameplayRunState::kPaused)
        {
            error = "gameplay run is not paused";
            return false;
        }
        _status._state = EGameplayRunState::kRunning;
        return true;
    }

    bool GameplayRunSession::Stop(bool cancel, String &error)
    {
        if (!HasActiveRun())
        {
            error = "no gameplay run is active";
            return false;
        }
        ResetRuntimeState(true, cancel);
        _status._state = cancel ? EGameplayRunState::kCancelled : EGameplayRunState::kCompleted;
        LOG_INFO("[Gameplay] run stopped: id={} state={} step={}", _status._run_id,
                 StateToString(_status._state), _status._step_index);
        return true;
    }

    bool GameplayRunSession::Fail(String code, String message)
    {
        _status._state = EGameplayRunState::kFailed;
        _status._error_code = std::move(code);
        _status._error_message = std::move(message);
        ResetRuntimeState(true, false);
        LOG_ERROR("[Gameplay] run failed: id={} code={} message={}", _status._run_id, _status._error_code,
                  _status._error_message);
        return false;
    }

    bool GameplayRunSession::QueueInput(const InputCommand &command, String &error)
    {
        if (!HasActiveRun())
        {
            error = "no gameplay run is active";
            return false;
        }
        if (command._action.empty() || command._hold_steps == 0u)
        {
            error = "action must be nonempty and hold_steps positive";
            return false;
        }
        if (_input_commands.size() >= kMaxInputCommands)
        {
            error = "input command limit exceeded";
            return false;
        }
        InputCommand queued = command;
        queued._step = queued._step == 0u ? _status._step_index + 1u : queued._step;
        if (queued._step <= _status._step_index)
        {
            error = "input step must be in the future";
            return false;
        }
        _input_commands.emplace_back(std::move(queued));
        std::sort(_input_commands.begin(), _input_commands.end(),
                  [](const InputCommand &lhs, const InputCommand &rhs) { return lhs._step < rhs._step; });
        return true;
    }

    void GameplayRunSession::Tick()
    {
        if (_step_in_progress)
        {
            return;
        }
        if (HasActiveRun() && RuntimeScene() == nullptr)
        {
            Fail("scene_identity_mismatch", "the runtime scene for this run is no longer active");
            return;
        }
        if (HasActiveRun())
        {
            RefreshPhysicsObservation();
        }
        if (_status._state != EGameplayRunState::kRunning || _status._step_index >= _status._target_steps)
        {
            return;
        }

        try
        {
            Application &application = Application::Get();
            InputSystem &input_system = application.GetInputSystem();
            _step_in_progress = true;
            struct StepGuard
            {
                bool &_active;
                ~StepGuard() { _active = false; }
            } step_guard{_step_in_progress};
            u32 steps_this_tick = 0u;
            const auto scene_is_current = [this]()
            {
                if (RuntimeScene() != nullptr)
                {
                    return true;
                }
                return Fail("scene_identity_mismatch", "the runtime scene changed during the gameplay step");
            };
            // Match automatic scene scheduling: drain script reloads before advancing this manual batch.
            const String run_instance = _status._run_instance;
            if (!application.IsCpuOnly())
            {
                ScriptSystem::Get().Tick(_config._fixed_delta_time);
            }
            if (!HasActiveRun() || _status._run_instance != run_instance)
            {
                return;
            }
            if (!scene_is_current())
            {
                return;
            }
            while (_status._state == EGameplayRunState::kRunning && _status._step_index < _status._target_steps &&
                   steps_this_tick < _config._steps_per_tick)
            {
                if (_status._step_index >= _config._max_steps)
                {
                    Fail("max_steps_exceeded", "gameplay run exceeded max_steps");
                    return;
                }
                ++_status._step_index;
                ApplyInputsForStep(_status._step_index);
                input_system.Update(_config._fixed_delta_time);
                if (!scene_is_current())
                {
                    return;
                }
                SceneManagement::SceneMgr::Get().FixedUpdate(_config._fixed_delta_time);
                RefreshPhysicsObservation();
                if (!scene_is_current())
                {
                    return;
                }
                {
                    _animation_step_in_progress = true;
                    struct AnimationStepGuard
                    {
                        bool &_active;
                        ~AnimationStepGuard() { _active = false; }
                    } animation_step_guard{_animation_step_in_progress};
                    SceneManagement::SceneMgr::Get().Update(_config._fixed_delta_time);
                }
                if (_config._observe_animation_events && HasActiveRun() && _animation_last_completed_step != CurrentStep() && _animation_trace_reason.empty())
                {
                    _animation_trace_reason = "completed_batch_missing";
                }
                if (!scene_is_current())
                {
                    return;
                }
                SceneManagement::SceneMgr::Get().LateUpdate(_config._fixed_delta_time, 0.0f);
                if (!scene_is_current())
                {
                    return;
                }
                _status._scene_revision = _runtime_scene->EditRevision();
                ++steps_this_tick;
            }
        }
        catch (const std::exception &exception)
        {
            Fail("internal_error", std::format("gameplay step threw: {}", exception.what()));
        }
        catch (...)
        {
            Fail("internal_error", "gameplay step threw an unknown exception");
        }
    }

    void GameplayRunSession::ApplyInputsForStep(u64 step)
    {
        InputSystem &input_system = Application::Get().GetInputSystem();
        input_system.ClearActionOverrides();
        for (const InputCommand &command : _input_commands)
        {
            if (step < command._step)
                break;
            if (step < command._step + command._hold_steps)
                input_system.SetActionOverride(command._action, command._value);
        }
    }

    bool GameplayRunSession::Snapshot(GameplayRunSnapshot &out, u32 max_entities,
                                      const Vector<String> &entity_guids, u32 max_events, String &error) const
    {
        if (!HasActiveRun())
        {
            error = "no gameplay run is active";
            return false;
        }
        const SceneManagement::Scene *scene = RuntimeScene();
        if (scene == nullptr)
        {
            error = "the runtime scene for this run is no longer active";
            return false;
        }
        out = {};
        out._status = _status;
        out._status._scene_revision = scene->EditRevision();
        out._events_truncated = _events_truncated;
        CaptureEntities(out, max_entities, entity_guids);
        const u32 event_limit = std::clamp(max_events == 0u ? 64u : max_events, 1u, kMaxEvents);
        for (size_t index = 0u; index < _events.size() && out._events.size() < event_limit; ++index)
            out._events.emplace_back(_events[index]);
        out._events_truncated = out._events_truncated || out._events.size() < _events.size();
        out._state_hash = HashSnapshot(out);
        return true;
    }

    void GameplayRunSession::CaptureEntities(GameplayRunSnapshot &out, u32 max_entities,
                                             const Vector<String> &entity_guids) const
    {
        if (RuntimeScene() == nullptr)
        {
            return;
        }
        SceneManagement::Scene *scene = _runtime_scene;
        const u32 limit = std::clamp(max_entities == 0u ? 64u : max_entities, 1u, 128u);
        ECS::Register &registry = scene->GetRegister();
        ECS::Physics2DSystem *physics = registry.GetSystem<ECS::Physics2DSystem>();

        const auto append_entity = [&](ECS::Entity entity)
        {
            if (entity == ECS::kInvalidEntity || entity == scene->SceneRoot() || out._entities.size() >= limit)
                return;
            const Guid *guid = scene->FindEntityGuid(entity);
            if (guid == nullptr)
                return;
            GameplayEntitySnapshot snapshot;
            snapshot._guid = guid->ToString();
            if (const auto *tag = registry.GetComponent<ECS::TagComponent>(entity))
                snapshot._name = tag->_name;
            snapshot._enabled = scene->IsEntityEnabled(entity);
            if (const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity))
            {
                snapshot._local_position = transform->GetLocalPosition();
                snapshot._local_rotation = transform->GetLocalRotation();
                snapshot._local_scale = transform->GetLocalScale();
            }
            if (registry.GetComponent<ECS::RigidBody2DComponent>(entity) != nullptr && physics != nullptr)
            {
                snapshot._has_rigidbody2d = true;
                if (physics->World().IsValidBody(entity))
                {
                    snapshot._linear_velocity = physics->World().GetLinearVelocity(entity);
                    snapshot._angular_velocity = physics->World().GetAngularVelocity(entity);
                }
            }
            out._entities.emplace_back(std::move(snapshot));
        };

        if (!entity_guids.empty())
        {
            for (const String &guid_text : entity_guids)
            {
                const Guid guid(guid_text);
                if (guid.IsValid())
                    append_entity(scene->FindEntity(guid));
            }
        }
        else
        {
            for (const ECS::Entity entity : scene->EntityView())
                append_entity(entity);
        }
    }

    u64 GameplayRunSession::HashSnapshot(const GameplayRunSnapshot &snapshot)
    {
        u64 hash = 1469598103934665603ull;
        HashBytes(hash, &snapshot._status._step_index, sizeof(snapshot._status._step_index));
        HashFloat(hash, snapshot._status._fixed_delta_time);
        HashBytes(hash, &snapshot._status._seed, sizeof(snapshot._status._seed));
        for (const GameplayEntitySnapshot &entity : snapshot._entities)
        {
            HashString(hash, entity._guid);
            HashString(hash, entity._name);
            const u8 enabled = entity._enabled ? 1u : 0u;
            HashBytes(hash, &enabled, sizeof(enabled));
            HashFloat(hash, entity._local_position.x);
            HashFloat(hash, entity._local_position.y);
            HashFloat(hash, entity._local_position.z);
            HashFloat(hash, entity._local_rotation.x);
            HashFloat(hash, entity._local_rotation.y);
            HashFloat(hash, entity._local_rotation.z);
            HashFloat(hash, entity._local_rotation.w);
            HashFloat(hash, entity._local_scale.x);
            HashFloat(hash, entity._local_scale.y);
            HashFloat(hash, entity._local_scale.z);
            HashFloat(hash, entity._linear_velocity.x);
            HashFloat(hash, entity._linear_velocity.y);
            HashFloat(hash, entity._angular_velocity);
        }
        return hash;
    }

    void GameplayRunSession::RecordEvent(String type, String entity_guid, String other_entity_guid,
                                         const Vector3f &position, const Vector2f &normal, String payload)
    {
        GameplayEvent event;
        event._type = std::move(type);
        event._entity_guid = std::move(entity_guid);
        event._other_entity_guid = std::move(other_entity_guid);
        event._position = position;
        event._normal = normal;
        event._payload = std::move(payload);
        event._domain = "gameplay";
        AppendEvent(std::move(event));
    }

    void GameplayRunSession::AppendEvent(GameplayEvent event)
    {
        if (!HasActiveRun())
        {
            return;
        }
        event._sequence = _next_event_sequence++;
        event._step = _status._step_index;
        if (_events.size() >= kMaxEvents)
        {
            _events_truncated = true;
            return;
        }
        _events.emplace_back(std::move(event));
    }

    std::shared_ptr<ECS::System> GameplayRunSession::PhysicsOwner(u32 dimension) const
    {
        const auto lifetime = _scene_lifetime.lock();
        if (lifetime == nullptr || _runtime_scene == nullptr || lifetime->_scene != _runtime_scene ||
            _runtime_scene->ID() != _runtime_scene_id || _runtime_scene->AssetGuid().ToString() != _status._scene_guid)
        {
            return {};
        }
        const auto owner = dimension == 2u ? _physics_2d_owner.lock() : dimension == 3u ? _physics_3d_owner.lock() : nullptr;
        ECS::System *current = dimension == 2u ? static_cast<ECS::System *>(_runtime_scene->GetRegister().GetSystem<ECS::Physics2DSystem>()) :
            dimension == 3u ? static_cast<ECS::System *>(_runtime_scene->GetRegister().GetSystem<ECS::Physics3DSystem>()) : nullptr;
        return owner != nullptr && owner.get() == current ? owner : nullptr;
    }

    void GameplayRunSession::AttachPhysicsObservation()
    {
        _physics_2d_owner.reset();
        _physics_3d_owner.reset();
        _physics_observer_token = _physics_2d_epoch = _physics_3d_epoch = _physics_2d_loss_baseline = 0u;
        _physics_2d_incomplete.clear();
        _physics_3d_incomplete.clear();
        _physics_entity_guids.clear();
        _physics_identity_cache_exhausted = false;
        if (!_config._observe_physics_events || RuntimeScene() == nullptr)
        {
            return;
        }
        auto &registry = _runtime_scene->GetRegister();
        const auto *physics_2d = registry.GetSystem<ECS::Physics2DSystem>();
        const auto *physics_3d = registry.GetSystem<ECS::Physics3DSystem>();
        // Bind existing shared System ownership once; never scan entities or synchronize a World for observation.
        for (const auto &owner : registry.SystemView())
        {
            if (owner.get() == physics_2d)
            {
                _physics_2d_owner = owner;
            }
            if (owner.get() == physics_3d)
            {
                _physics_3d_owner = owner;
            }
        }
        if (const auto owner = PhysicsOwner(2u))
        {
            auto &world = static_cast<ECS::Physics2DSystem *>(owner.get())->World();
            _physics_2d_loss_baseline = world.GetEpoch() != 0u ? world.GetEventLossCount() : 0u;
        }
        if (const auto owner = PhysicsOwner(3u))
        {
            auto *physics = static_cast<ECS::Physics3DSystem *>(owner.get());
            const std::weak_ptr<u8> weak_run = _callback_lifetime;
            const auto observed = physics->ObserveContacts([this, weak_run](const Physics3DEntityContact &contact)
            {
                if (!weak_run.expired())
                {
                    RecordPhysics3D(contact);
                }
            }, _physics_observer_token);
            if (!observed)
            {
                _physics_3d_incomplete = observed._error == EPhysics3DError::kCapacity ? "truncated" : "observer_unavailable";
            }
        }
        RefreshPhysicsObservation();
    }

    void GameplayRunSession::RefreshPhysicsObservation()
    {
        if (!IsPhysicsObservationEnabled() || RuntimeScene() == nullptr)
        {
            return;
        }
        if (const auto owner = PhysicsOwner(2u))
        {
            auto &world = static_cast<ECS::Physics2DSystem *>(owner.get())->World();
            const u64 epoch = world.GetEpoch();
            if (epoch != 0u && world.GetEventLossCount() != _physics_2d_loss_baseline && _physics_2d_incomplete.empty())
            {
                _physics_2d_incomplete = "native_event_loss";
            }
            if (_physics_2d_epoch == 0u)
            {
                _physics_2d_epoch = epoch;
            }
            else if (epoch != _physics_2d_epoch && _physics_2d_incomplete.empty())
            {
                _physics_2d_incomplete = "world_epoch_changed";
            }
        }
        if (const auto owner = PhysicsOwner(3u))
        {
            auto *physics = static_cast<ECS::Physics3DSystem *>(owner.get());
            const u64 epoch = physics->GetWorldEpoch();
            if (physics->HasSimulationFailed())
            {
                _physics_3d_incomplete = "native_failure";
            }
            else if (_physics_observer_token != 0u && !physics->IsContactObserverActive(_physics_observer_token))
            {
                _physics_3d_incomplete = "observer_lost";
            }
            else if (_physics_3d_epoch == 0u)
            {
                _physics_3d_epoch = epoch;
            }
            else if (epoch != _physics_3d_epoch && _physics_3d_incomplete.empty())
            {
                _physics_3d_incomplete = "world_epoch_changed";
            }
        }
    }

    GameplayPhysicsTraceStatus GameplayRunSession::ReadPhysicsTraceStatus(u32 dimension) const
    {
        GameplayPhysicsTraceStatus status;
        status._reason = "not_ready";
        if (dimension != 2u && dimension != 3u)
        {
            status._reason = "unsupported_dimension";
            return status;
        }
        if (!IsPhysicsObservationEnabled() || RuntimeScene() == nullptr || _step_in_progress)
        {
            return status;
        }
        const auto owner = PhysicsOwner(dimension);
        if (owner == nullptr)
        {
            status._reason = "system_unavailable";
            return status;
        }
        const String &incomplete = dimension == 2u ? _physics_2d_incomplete : _physics_3d_incomplete;
        const u64 bound_epoch = dimension == 2u ? _physics_2d_epoch : _physics_3d_epoch;
        status._world_epoch = dimension == 2u ? static_cast<ECS::Physics2DSystem *>(owner.get())->World().GetEpoch() :
            static_cast<ECS::Physics3DSystem *>(owner.get())->GetWorldEpoch();
        if (dimension == 3u)
        {
            const auto *physics = static_cast<ECS::Physics3DSystem *>(owner.get());
            if (physics->HasSimulationFailed())
            {
                status._reason = "native_failure";
                return status;
            }
            if (physics->IsDispatching())
            {
                return status; // Counts are not complete in the middle of native event dispatch.
            }
            if (!incomplete.empty())
            {
                status._reason = incomplete;
                return status;
            }
            if (_physics_observer_token == 0u || !physics->IsContactObserverActive(_physics_observer_token))
            {
                status._reason = "observer_lost";
                return status;
            }
            if (!physics->IsSimulating())
            {
                return status;
            }
        }
        if (!incomplete.empty())
        {
            status._reason = incomplete;
            return status;
        }
        if (bound_epoch == 0u || status._world_epoch == 0u)
        {
            return status;
        }
        if (status._world_epoch != bound_epoch)
        {
            status._reason = "world_epoch_changed";
            return status;
        }
        if (_events_truncated || _physics_identity_cache_exhausted)
        {
            status._reason = "truncated";
            return status;
        }
        if (dimension == 2u && static_cast<ECS::Physics2DSystem *>(owner.get())->World().GetEventLossCount() != _physics_2d_loss_baseline)
        {
            status._reason = "native_event_loss";
            return status;
        }
        status._complete = true;
        status._reason.clear();
        return status;
    }

    bool GameplayRunSession::ResolvePhysicsGuid(u64 entity, String &guid)
    {
        const auto *scene = RuntimeScene();
        if (scene == nullptr || entity == ECS::kInvalidEntity)
        {
            return false;
        }
        const auto found = _physics_entity_guids.find(entity);
        if (scene->IsValidEntity(entity))
        {
            const Guid *current = scene->FindEntityGuid(entity);
            if (current == nullptr || !current->IsValid())
            {
                return false;
            }
            guid = current->ToString();
            if (found != _physics_entity_guids.end())
            {
                return found->second == guid;
            }
            if (_physics_entity_guids.size() >= kMaxPhysicsIdentityCache)
            {
                _physics_identity_cache_exhausted = true;
                return false;
            }
            for (const auto &[cached_entity, cached_guid] : _physics_entity_guids)
            {
                if (cached_entity != entity && cached_guid == guid)
                {
                    return false; // A reused GUID cannot borrow a different full Entity's earlier events.
                }
            }
            _physics_entity_guids.emplace(entity, guid);
            return true;
        }
        if (found == _physics_entity_guids.end())
        {
            return false;
        }
        guid = found->second;
        return true;
    }

    void GameplayRunSession::RecordPhysics2D(const PhysicsContact2D &contact)
    {
        const auto owner = PhysicsOwner(2u);
        const u64 epoch = owner != nullptr ? static_cast<ECS::Physics2DSystem *>(owner.get())->World().GetEpoch() : 0u;
        if (RuntimeScene() == nullptr || epoch == 0u || (_physics_2d_epoch != 0u && epoch != _physics_2d_epoch))
        {
            _physics_2d_incomplete = "world_epoch_changed";
            ++_next_event_sequence;
            return;
        }
        _physics_2d_epoch = epoch;
        if (_events.size() >= kMaxEvents)
        {
            _events_truncated = true;
            ++_next_event_sequence;
            return;
        }
        GameplayEvent event;
        if (!ResolvePhysicsGuid(contact._entity_a, event._entity_guid) || !ResolvePhysicsGuid(contact._entity_b, event._other_entity_guid))
        {
            _physics_2d_incomplete = "identity_unavailable";
            ++_next_event_sequence;
            return;
        }
        const bool ended = contact._type == EPhysicsContact2DType::kCollisionEnd || contact._type == EPhysicsContact2DType::kTriggerEnd;
        const bool trigger = contact._type == EPhysicsContact2DType::kTriggerBegin || contact._type == EPhysicsContact2DType::kTriggerEnd;
        event._type = ContactTypeToString(contact._type);
        event._domain = "physics";
        event._position = Vector3f(contact._point.x, contact._point.y, 0.0f);
        event._normal = contact._normal;
        event._payload = std::format("object_types={},{}", static_cast<u32>(contact._object_type_a), static_cast<u32>(contact._object_type_b));
        event._physics_event = GameplayPhysicsEventData{2u, ended ? "end" : "begin", epoch, trigger,
                                                       Vector3f(contact._normal.x, contact._normal.y, 0.0f),
                                                       contact._entity_a, contact._entity_b};
        AppendEvent(std::move(event));
    }

    void GameplayRunSession::RecordPhysics3D(const Physics3DEntityContact &contact)
    {
        const auto owner = PhysicsOwner(3u);
        const u64 epoch = owner != nullptr ? static_cast<ECS::Physics3DSystem *>(owner.get())->GetWorldEpoch() : 0u;
        if (RuntimeScene() == nullptr || epoch == 0u || contact._world_epoch != epoch || (_physics_3d_epoch != 0u && epoch != _physics_3d_epoch))
        {
            _physics_3d_incomplete = "world_epoch_changed";
            ++_next_event_sequence;
            return;
        }
        _physics_3d_epoch = epoch;
        if (_events.size() >= kMaxEvents)
        {
            _events_truncated = true;
            ++_next_event_sequence;
            return;
        }
        GameplayEvent event;
        if (contact._self > contact._other || !ResolvePhysicsGuid(contact._self, event._entity_guid) ||
            !ResolvePhysicsGuid(contact._other, event._other_entity_guid))
        {
            _physics_3d_incomplete = "identity_unavailable";
            ++_next_event_sequence;
            return;
        }
        const char *phase = contact._type == EPhysics3DContactType::kBegin ? "begin" : contact._type == EPhysics3DContactType::kStay ? "stay" : "end";
        event._type = std::format("{}_{}", contact._is_trigger ? "trigger" : "collision", phase);
        event._domain = "physics";
        event._position = contact._point;
        event._physics_event = GameplayPhysicsEventData{3u, phase, epoch, contact._is_trigger, contact._normal, contact._self, contact._other};
        AppendEvent(std::move(event));
    }

    GameplayAnimationTraceStatus GameplayRunSession::ReadAnimationTraceStatus() const
    {
        GameplayAnimationTraceStatus status;
        const auto unavailable = [&](const char *reason)
        {
            status._reason = reason;
            return status;
        };
        if (!_config._observe_animation_events || IsStepInProgress())
        {
            return unavailable("not_ready");
        }
        const auto *scene = RuntimeScene();
        if (scene == nullptr)
        {
            return unavailable("scene_identity_mismatch");
        }
        const auto owner = _animation_system.lock();
        if (owner == nullptr || AnimationOwner(scene) != owner || _animation_handle == Delegate<std::span<const AnimationEventMessage>>::kInvalidHandle)
        {
            return unavailable("observer_lost");
        }
        if (!_animation_trace_reason.empty())
        {
            status._reason = _animation_trace_reason;
            return status;
        }
        if (_events_truncated)
        {
            return unavailable("truncated");
        }
        if (_animation_step_in_progress || CurrentStep() == 0u || _animation_last_completed_step != CurrentStep())
        {
            return unavailable("not_ready");
        }
        status._complete = true;
        return status;
    }

    void GameplayRunSession::AttachAnimationEvents()
    {
        if (!_config._observe_animation_events)
        {
            return;
        }
        const auto owner = AnimationOwner(RuntimeScene());
        if (owner == nullptr)
        {
            _animation_trace_reason = "system_unavailable";
            return;
        }
        _animation_system = owner;
        _animation_events = owner->ObserveEvents();
        const std::weak_ptr<u8> weak_run = _callback_lifetime;
        const auto weak_scene = _scene_lifetime;
        const auto weak_system = _animation_system;
        _animation_handle = _animation_events.Subscribe(
                [this, weak_run, weak_scene, weak_system](std::span<const AnimationEventMessage> events)
                {
                    if (weak_run.expired())
                    {
                        return;
                    }
                    const auto lifetime = weak_scene.lock();
                    const auto system = weak_system.lock();
                    const auto *scene = RuntimeScene();
                    if (lifetime == nullptr || scene == nullptr || lifetime->_scene != scene || system == nullptr || AnimationOwner(scene) != system)
                    {
                        _animation_trace_reason = "observer_identity_lost";
                        for (size_t index = 0u; index < events.size(); ++index)
                        {
                            ++_next_event_sequence;
                        }
                        _events_truncated = _events_truncated || !events.empty();
                        return;
                    }
                    RecordAnimationEvents(events);
                });
        if (_animation_handle == Delegate<std::span<const AnimationEventMessage>>::kInvalidHandle)
        {
            _animation_trace_reason = "observer_unavailable";
        }
    }

    void GameplayRunSession::RecordAnimationEvents(std::span<const AnimationEventMessage> events)
    {
        const auto *scene = RuntimeScene();
        if (scene == nullptr || !_animation_step_in_progress || CurrentStep() == 0u || _animation_last_completed_step == CurrentStep())
        {
            _animation_trace_reason = "unexpected_animation_batch";
            for (const auto &event: events)
            {
                (void) event;
                ++_next_event_sequence;
            }
            _events_truncated = _events_truncated || !events.empty();
            return;
        }
        // The native callback is a completed CPU batch, including when its event span is empty.
        _animation_last_completed_step = CurrentStep();
        for (const auto &native: events)
        {
            const Guid *guid = scene->GetRegister().IsAlive(native._entity) ? scene->FindEntityGuid(native._entity) : nullptr;
            const bool identity_available = scene->GetRegister().IsAlive(native._entity) && guid != nullptr && AnimationGuidAvailable(*guid) &&
                                            scene->FindEntity(*guid) == native._entity;
            bool generation_changed = false;
            if (identity_available)
            {
                for (const auto &prior: _events)
                {
                    if (prior._animation_event.has_value() && prior._entity_guid == guid->ToString() && prior._animation_event->_entity != native._entity)
                    {
                        generation_changed = true;
                        break;
                    }
                }
            }
            const bool provenance_available = native._provenance_available && AnimationGuidAvailable(native._clip) && native._state.size() <= 256u &&
                                              native._state.find('\0') == String::npos && std::isfinite(native._key_seconds) &&
                                              std::isfinite(native._sample_seconds) &&
                                              (native._kind == EAnimationEventKind::kGameplay || native._kind == EAnimationEventKind::kCosmetic);
            if (!identity_available || generation_changed || !provenance_available)
            {
                if (_animation_trace_reason.empty())
                {
                    _animation_trace_reason = !identity_available || generation_changed ? "identity_unavailable" : "provenance_unavailable";
                }
                ++_next_event_sequence;
                _events_truncated = true;
                continue;
            }
            GameplayEvent event;
            event._type = "animation_event";
            event._domain = "animation";
            event._entity_guid = guid->ToString();
            event._animation_event = GameplayAnimationEventData{native._entity, native._event_id,    native._kind,           native._clip,
                                                                native._state,  native._key_seconds, native._sample_seconds, native._provenance_available};
            AppendEvent(std::move(event));
        }
    }

    void GameplayRunSession::DetachRunEvents()
    {
        const bool had_callbacks = _callback_lifetime != nullptr;
        _callback_lifetime.reset();
        _ui_events.Unsubscribe(_ui_event_handle);
        _ui_event_handle = Delegate<const UI::GameUIObservationEvent &>::kInvalidHandle;
        _ui_events = {};
        _animation_events.Unsubscribe(_animation_handle);
        _animation_handle = Delegate<std::span<const AnimationEventMessage>>::kInvalidHandle;
        _animation_events = {};
        _animation_system.reset();
        _animation_step_in_progress = false;
        if (_physics_observer_token != 0u)
        {
            if (const auto owner = PhysicsOwner(3u))
            {
                static_cast<ECS::Physics3DSystem *>(owner.get())->Unsubscribe(_physics_observer_token);
            }
        }
        _physics_observer_token = 0u;
        _physics_3d_owner.reset();
        _physics_2d_owner.reset();
        _physics_entity_guids.clear();
        _contact_events.Unsubscribe(_contact_handle);
        _contact_handle = Delegate<const PhysicsContact2D &>::kInvalidHandle;
        _contact_events = {};
        if (had_callbacks)
        {
            if (ScriptSystem *scripts = ScriptSystem::TryGet())
            {
                scripts->SetGameplayEventSink({});
            }
        }
    }

    void GameplayRunSession::ResetRuntimeState(bool restore_application, bool cancel)
    {
        (void) cancel;
        DetachRunEvents();
        InputSystem *input_system = Application::Instance() != nullptr ? Application::Get().GetInputSystemPtr() : nullptr;
        if (input_system != nullptr)
            input_system->ClearActionOverrides();
        const auto lifetime = _scene_lifetime.lock();
        if (lifetime != nullptr && lifetime->_scene == _runtime_scene && _runtime_scene != nullptr &&
            _runtime_scene->ID() == _runtime_scene_id && SceneManagement::SceneMgr::Get().ActiveScene() == _runtime_scene &&
            SceneManagement::SceneMgr::Get().IsPlaying())
        {
            SceneManagement::SceneMgr::Get().ExitPlayMode();
        }
        _runtime_scene = nullptr;
        _runtime_scene_id = 0u;
        _scene_lifetime.reset();
        if (restore_application && _application_state_saved && Application::Instance() != nullptr)
        {
            Application &application = Application::Get();
            if (input_system != nullptr)
                input_system->SetDevicePollingEnabled(_device_polling_was_enabled);
            application.SetAutomaticInputUpdateEnabled(_automatic_input_was_enabled);
            application.SetAutomaticSceneUpdateEnabled(_automatic_scene_was_enabled);
            _application_state_saved = false;
        }
    }
}// namespace Ailu
