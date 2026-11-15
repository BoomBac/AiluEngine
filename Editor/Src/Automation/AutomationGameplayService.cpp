#include "Automation/AutomationGameplayService.h"

#include "Automation/GameplayProbeSystem.h"
#include "Automation/ViewCaptureService.h"
#include "Common/EditorLogService.h"
#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Gameplay/GameplayRunSession.h"
#include "Input/InputActionMap.h"
#include "Input/InputContext.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            const char *StateText(EGameplayRunState state)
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

            bool ParseInputValue(const AutomationValue &value, InputValue &out, String &error)
            {
                if (!value.IsObject())
                {
                    error = "value must be an object {type, value}";
                    return false;
                }
                const AutomationObject &object = value.AsObject();
                const auto type_it = object.find("type");
                const auto payload_it = object.find("value");
                if (type_it == object.end() || !type_it->second.IsString() || payload_it == object.end())
                {
                    error = "value requires string 'type' and 'value'";
                    return false;
                }
                const String type = type_it->second.AsString();
                const AutomationValue &payload = payload_it->second;
                if (type == "button")
                {
                    if (!payload.IsBool())
                    {
                        error = "button value must be boolean";
                        return false;
                    }
                    out = InputValue::MakeButton(payload.AsBool());
                    return true;
                }
                if (type == "axis1d")
                {
                    if (!payload.IsNumber())
                    {
                        error = "axis1d value must be a number";
                        return false;
                    }
                    out = InputValue::MakeAxis1D(static_cast<f32>(payload.AsFloat()));
                    return true;
                }
                if (type == "axis2d" || type == "axis3d")
                {
                    if (!payload.IsArray() || payload.AsArray().size() != (type == "axis2d" ? 2u : 3u))
                    {
                        error = type + " value must be a number array";
                        return false;
                    }
                    for (const AutomationValue &component : payload.AsArray())
                        if (!component.IsNumber())
                        {
                            error = type + " components must be numbers";
                            return false;
                        }
                    const auto &values = payload.AsArray();
                    if (type == "axis2d")
                        out = InputValue::MakeAxis2D({static_cast<f32>(values[0].AsFloat()),
                                                      static_cast<f32>(values[1].AsFloat())});
                    else
                        out = InputValue::MakeAxis3D({static_cast<f32>(values[0].AsFloat()),
                                                      static_cast<f32>(values[1].AsFloat()),
                                                      static_cast<f32>(values[2].AsFloat())});
                    return true;
                }
                error = "unsupported input value type";
                return false;
            }

            bool ParseGuid(const AutomationObject &arguments, const char *key, Guid &out, String &error)
            {
                const auto it = arguments.find(key);
                if (it == arguments.end() || !it->second.IsString())
                {
                    error = std::format("{} is required", key);
                    return false;
                }
                out = Guid(it->second.AsString());
                if (!out.IsValid())
                {
                    error = std::format("{} is invalid", key);
                    return false;
                }
                return true;
            }

            AutomationValue Vector3Value(const Vector3f &value)
            {
                return AutomationValue(AutomationArray{AutomationValue(static_cast<f64>(value.x)),
                                                       AutomationValue(static_cast<f64>(value.y)),
                                                       AutomationValue(static_cast<f64>(value.z))});
            }
        }// namespace

        AutomationGameplayService::AutomationGameplayService(GameplayRunSession &session, ViewCaptureService *view_capture)
            : _session(session), _view_capture(view_capture)
        {
        }

        AutomationGameplayService::~AutomationGameplayService()
        {
            Shutdown();
        }

        void AutomationGameplayService::Register(EditorAutomationRegistry &registry)
        {
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.start";
                desc._description =
                    "Start an isolated Play-mode fixed-step gameplay run. Returns run_id and status; poll gameplay.status.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("scene_guid", "Expected active scene GUID; omit to use the active scene.",
                                            EAutomationValueType::kGuid);
                desc._input_schema.AddParam("seed", "Deterministic seed metadata.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("fixed_delta_time", "Fixed simulation delta (default 1/60, range 0.0001 to 0.1).",
                                            EAutomationValueType::kFloat);
                desc._input_schema.AddParam("max_steps", "Maximum fixed steps (default 36000).", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("run_id", "Optional caller correlation id.", EAutomationValueType::kString);
                AutomationParamDesc &actions = desc._input_schema.AddParam(
                    "input_actions", "Runtime action names for injection; defaults to HarnessMove/Jump/Attack.",
                    EAutomationValueType::kObject, false, true);
                actions.AddField("name", "Action name.", EAutomationValueType::kString, true);
                actions.AddField("type", "button, axis1d, axis2d or axis3d.", EAutomationValueType::kEnum, true);
                actions._fields.back()._enum_values = {"button", "axis1d", "axis2d", "axis3d"};
                desc._input_schema.AddParam("render_policy", "Metadata only: normal.", EAutomationValueType::kString);
                desc._input_schema.AddParam("artifact_policy", "Metadata only: none.", EAutomationValueType::kString);
                registry.Register("gameplay.start", std::move(desc), [this](EditorAutomationContext &context, const AutomationObject &arguments)
                {
                    return HandleStart(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.step";
                desc._description = "Queue N fixed simulation steps; progress is reported by gameplay.status.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("steps", "Positive fixed-step count.", EAutomationValueType::kInteger, true);
                registry.Register("gameplay.step", std::move(desc), [this](EditorAutomationContext &context, const AutomationObject &arguments)
                {
                    return HandleStep(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.pause";
                desc._description = "Pause fixed-step advancement while keeping the run active.";
                desc._permission = EAutomationPermission::kSafeWrite;
                registry.Register("gameplay.pause", std::move(desc), [this](EditorAutomationContext &context,
                                                                              const AutomationObject &arguments)
                {
                    return HandlePause(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.resume";
                desc._description = "Resume a paused fixed-step run.";
                desc._permission = EAutomationPermission::kSafeWrite;
                registry.Register("gameplay.resume", std::move(desc), [this](EditorAutomationContext &context,
                                                                               const AutomationObject &arguments)
                {
                    return HandleResume(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.input";
                desc._description =
                    "Queue an action-layer input for a fixed step. value={type:button|axis1d|axis2d|axis3d, value:...}.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("action", "Action name declared by gameplay.start input_actions.",
                                            EAutomationValueType::kString, true);
                AutomationParamDesc &value = desc._input_schema.AddParam("value", "Input value object.", EAutomationValueType::kObject, true);
                value.AddField("type", "button, axis1d, axis2d or axis3d.", EAutomationValueType::kEnum, true);
                value._fields.back()._enum_values = {"button", "axis1d", "axis2d", "axis3d"};
                desc._input_schema.AddParam("step", "Absolute fixed step; omit for current+1.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("hold_steps", "Apply for this many steps (default 1).", EAutomationValueType::kInteger);
                registry.Register("gameplay.input", std::move(desc), [this](EditorAutomationContext &context,
                                                                             const AutomationObject &arguments)
                {
                    return HandleInput(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.status";
                desc._description = "Read run state, fixed-step counters, scene revision and errors.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("gameplay.status", std::move(desc), [this](EditorAutomationContext &context,
                                                                              const AutomationObject &arguments)
                {
                    return HandleStatus(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.snapshot";
                desc._description = "Read a bounded state snapshot with transform, 2D velocity, events and a stable hash.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("max_entities", "Maximum entity summaries (default 64, max 128).",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("entity_guids", "Optional entity GUID whitelist.", EAutomationValueType::kGuid, false, true);
                desc._input_schema.AddParam("max_events", "Maximum events (default 64, max 128).", EAutomationValueType::kInteger);
                registry.Register("gameplay.snapshot", std::move(desc), [this](EditorAutomationContext &context,
                                                                                const AutomationObject &arguments)
                {
                    return HandleSnapshot(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.assert";
                desc._description =
                    "Evaluate assertions: entity_exists, position_near, value_within, event_occurred, scene_error_count.";
                desc._permission = EAutomationPermission::kReadOnly;
                AutomationParamDesc &assertions = desc._input_schema.AddParam("assertions", "Assertion objects.", EAutomationValueType::kObject, true, true);
                assertions.AddField("type", "Assertion type.", EAutomationValueType::kString, true);
                registry.Register("gameplay.assert", std::move(desc), [this](EditorAutomationContext &context,
                                                                              const AutomationObject &arguments)
                {
                    return HandleAssert(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.capture";
                desc._description =
                    "Request a View Capture bound to the active run_id and current fixed step. "
                    "Poll render.capture_view_status/read.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("view_kind", "scene, game or camera.", EAutomationValueType::kString);
                desc._input_schema.AddParam("camera_guid", "Camera entity GUID for view_kind=camera.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("width", "Output width (8 to 4095); 0 uses current size.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("height", "Output height (8 to 4095); 0 uses current size.", EAutomationValueType::kInteger);
                registry.Register("gameplay.capture", std::move(desc), [this](EditorAutomationContext &context,
                                                                               const AutomationObject &arguments)
                {
                    return HandleCapture(context, arguments);
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.stop";
                desc._description = "Stop the run, restore Play mode/scene and clear injected input.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("cancel", "True marks the run cancelled.", EAutomationValueType::kBool);
                registry.Register("gameplay.stop", std::move(desc), [this](EditorAutomationContext &context,
                                                                            const AutomationObject &arguments)
                {
                    return HandleStop(context, arguments);
                });
            }
        }

        void AutomationGameplayService::SetDefaultHarnessActions()
        {
            _harness_actions = {{"HarnessMove", EInputValueType::kAxis1D},
                                {"HarnessJump", EInputValueType::kButton},
                                {"HarnessAttack", EInputValueType::kButton}};
        }

        bool AutomationGameplayService::ParseHarnessActions(const AutomationObject &arguments, String &error)
        {
            SetDefaultHarnessActions();
            const auto actions_it = arguments.find("input_actions");
            if (actions_it == arguments.end())
                return true;
            if (!actions_it->second.IsArray() || actions_it->second.AsArray().empty() ||
                actions_it->second.AsArray().size() > 32u)
            {
                error = "input_actions must be a non-empty array with at most 32 entries";
                return false;
            }
            _harness_actions.clear();
            HashMap<String, bool> names;
            for (const AutomationValue &entry : actions_it->second.AsArray())
            {
                if (!entry.IsObject())
                {
                    error = "each input_actions entry must be an object {name,type}";
                    return false;
                }
                const AutomationObject &object = entry.AsObject();
                const auto name_it = object.find("name");
                const auto type_it = object.find("type");
                if (name_it == object.end() || !name_it->second.IsString() || name_it->second.AsString().empty() ||
                    type_it == object.end() || !type_it->second.IsString())
                {
                    error = "input_actions entries require non-empty name and type";
                    return false;
                }
                const String name = name_it->second.AsString();
                const String type = type_it->second.AsString();
                EInputValueType value_type = EInputValueType::kButton;
                if (type == "axis1d")
                    value_type = EInputValueType::kAxis1D;
                else if (type == "axis2d")
                    value_type = EInputValueType::kAxis2D;
                else if (type == "axis3d")
                    value_type = EInputValueType::kAxis3D;
                else if (type != "button")
                {
                    error = std::format("input action '{}' has unsupported type '{}'", name, type);
                    return false;
                }
                if (!names.emplace(name, true).second)
                {
                    error = std::format("duplicate input action '{}'", name);
                    return false;
                }
                _harness_actions.push_back({name, value_type});
            }
            return true;
        }

        bool AutomationGameplayService::InstallHarnessInput(String &error)
        {
            if (_input_installed)
                return true;
            InputSystem *input = Application::Get().GetInputSystemPtr();
            if (input == nullptr)
            {
                error = "InputSystem is unavailable";
                return false;
            }
            if (_harness_actions.empty())
                SetDefaultHarnessActions();
            _harness_map = MakeRef<InputActionMap>("GameplayHarness");
            u32 action_id = 9001u;
            for (const HarnessActionSpec &spec : _harness_actions)
            {
                InputAction action(spec._name);
                action.SetId(action_id++);
                action.SetActionType(spec._type == EInputValueType::kButton ? EInputActionType::kButton
                                                                            : EInputActionType::kValue);
                action.SetValueType(spec._type);
                _harness_map->AddAction(std::move(action));
            }

            _harness_context = MakeRef<InputContext>("GameplayHarness");
            _harness_context->SetPriority(1000);
            _harness_context->SetConsumeInput(false);
            _harness_context->SetBlocksLowerContexts(false);
            _harness_context->AddActionMap(_harness_map);
            input->AddRuntimeActionMap(_harness_map);
            input->PushContext(_harness_context);
            _input_installed = true;
            return true;
        }

        void AutomationGameplayService::RemoveHarnessInput()
        {
            if (!_input_installed)
                return;
            InputSystem *input = Application::Get().GetInputSystemPtr();
            if (input != nullptr)
            {
                input->ClearActionOverrides();
                input->PopContext("GameplayHarness");
                input->RemoveRuntimeActionMap("GameplayHarness");
            }
            _harness_context.reset();
            _harness_map.reset();
            _input_installed = false;
        }

        bool AutomationGameplayService::RegisterProbeSystem(String &error)
        {
            SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
            {
                error = "play-mode scene is unavailable";
                return false;
            }
            ECS::Register &registry = scene->GetRegister();
            if (registry.GetSystem<ECS::GameplayProbeSystem>() != nullptr)
                return true;
            ECS::Signature signature;
            signature.set(ECS::TagComponent::StaticComponentTypeId(), true);
            signature.set(ECS::TransformComponent::StaticComponentTypeId(), true);
            ECS::GameplayProbeSystem *probe = registry.RegisterSystem<ECS::GameplayProbeSystem>(signature);
            if (probe == nullptr)
            {
                error = "failed to register GameplayProbeSystem";
                return false;
            }
            probe->_session = &_session;
            return true;
        }

        void AutomationGameplayService::RefreshLogSequence()
        {
            _run_start_log_sequence = 0u;
            if (EditorApp::GetEditor() == nullptr)
                return;
            EditorLogService *log = EditorApp::GetEditor()->GetLogService();
            if (log == nullptr)
                return;
            log->DrainPending(128u, std::chrono::microseconds(1000));
            Vector<EditorLogRecord> records;
            log->GetSnapshot(records);
            if (!records.empty())
                _run_start_log_sequence = records.back()._sequence;
        }

        u32 AutomationGameplayService::CountErrorsSinceRunStart() const
        {
            if (EditorApp::GetEditor() == nullptr)
                return 0u;
            EditorLogService *log = EditorApp::GetEditor()->GetLogService();
            if (log == nullptr)
                return 0u;
            Vector<EditorLogRecord> records;
            log->GetSnapshot(records);
            u32 count = 0u;
            for (const EditorLogRecord &record : records)
                if (record._level == ELogLevel::kError && record._sequence > _run_start_log_sequence)
                    ++count;
            return count;
        }

        AutomationValue AutomationGameplayService::BuildStatus() const
        {
            const GameplayRunStatus &status = _session.Status();
            AutomationObject result;
            result.emplace("run_id", AutomationValue(status._run_id));
            result.emplace("state", AutomationValue(StateText(status._state)));
            result.emplace("active", AutomationValue(_session.HasActiveRun()));
            result.emplace("step_index", AutomationValue(status._step_index));
            result.emplace("steps_completed", AutomationValue(status._step_index));
            result.emplace("target_steps", AutomationValue(status._target_steps));
            result.emplace("scene_guid", AutomationValue(status._scene_guid));
            result.emplace("scene_revision", AutomationValue(status._scene_revision));
            result.emplace("fixed_delta_time", AutomationValue(static_cast<f64>(status._fixed_delta_time)));
            result.emplace("seed", AutomationValue(status._seed));
            result.emplace("play_mode", AutomationValue(Application::Get()._is_playing_mode));
            if (!status._error_code.empty())
            {
                result.emplace("error_code", AutomationValue(status._error_code));
                result.emplace("error_message", AutomationValue(status._error_message));
            }
            return AutomationValue(std::move(result));
        }

        AutomationResult AutomationGameplayService::HandleStart(EditorAutomationContext &, const AutomationObject &arguments)
        {
            if (_session.HasActiveRun())
                return AutomationResult::Fail(AutomationErrors::kGameplayBusy, "a gameplay run is already active");
            GameplayRunConfig config;
            const auto arg_float = [&arguments](const char *key, f32 fallback)
            {
                const auto it = arguments.find(key);
                return it != arguments.end() && it->second.IsNumber() ? static_cast<f32>(it->second.AsFloat()) : fallback;
            };
            const auto arg_uint = [&arguments](const char *key, u32 fallback)
            {
                const auto it = arguments.find(key);
                return it != arguments.end() && it->second.IsInt() ? static_cast<u32>(it->second.AsInt()) : fallback;
            };
            config._fixed_delta_time = arg_float("fixed_delta_time", 1.0f / 60.0f);
            config._max_steps = arg_uint("max_steps", 36000u);
            const auto seed = arguments.find("seed");
            config._seed = seed != arguments.end() ? seed->second.AsUInt() : 0u;
            if (const auto scene = arguments.find("scene_guid"); scene != arguments.end())
                config._scene_guid = scene->second.AsString();
            if (const auto run_id = arguments.find("run_id"); run_id != arguments.end())
                config._run_id = run_id->second.AsString();
            if (const auto render_policy = arguments.find("render_policy"); render_policy != arguments.end())
                config._render_policy = render_policy->second.AsString();
            if (const auto artifact_policy = arguments.find("artifact_policy"); artifact_policy != arguments.end())
                config._artifact_policy = artifact_policy->second.AsString();

            String error;
            if (!ParseHarnessActions(arguments, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            if (!InstallHarnessInput(error))
                return AutomationResult::Fail(AutomationErrors::kEditorNotReady, std::move(error));
            if (!_session.Start(config, error))
            {
                RemoveHarnessInput();
                return AutomationResult::Fail(AutomationErrors::kGameplayStartFailed, std::move(error));
            }
            if (!RegisterProbeSystem(error))
            {
                String ignored;
                _session.Stop(true, ignored);
                RemoveHarnessInput();
                return AutomationResult::Fail(AutomationErrors::kGameplayStartFailed, std::move(error));
            }
            RefreshLogSequence();
            return AutomationResult::Ok(BuildStatus());
        }

        AutomationResult AutomationGameplayService::HandleStep(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto steps = arguments.find("steps");
            if (steps == arguments.end() || !steps->second.IsInt() || steps->second.AsInt() <= 0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "steps must be positive");
            String error;
            if (!_session.RequestSteps(static_cast<u32>(steps->second.AsInt()), error))
                return AutomationResult::Fail(_session.HasActiveRun() ? AutomationErrors::kInvalidArgument :
                                              AutomationErrors::kGameplayNotRunning, std::move(error));
            return AutomationResult::Ok(BuildStatus());
        }

        AutomationResult AutomationGameplayService::HandlePause(EditorAutomationContext &, const AutomationObject &arguments)
        {
            (void) arguments;
            String error;
            if (!_session.Pause(error))
                return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, std::move(error));
            return AutomationResult::Ok(BuildStatus());
        }

        AutomationResult AutomationGameplayService::HandleResume(EditorAutomationContext &, const AutomationObject &arguments)
        {
            (void) arguments;
            String error;
            if (!_session.Resume(error))
                return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, std::move(error));
            return AutomationResult::Ok(BuildStatus());
        }

        AutomationResult AutomationGameplayService::HandleInput(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto action = arguments.find("action");
            const auto value = arguments.find("value");
            if (action == arguments.end() || !action->second.IsString() || value == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "action and value are required");
            InputSystem *input = Application::Get().GetInputSystemPtr();
            if (input == nullptr || input->FindAction(action->second.AsString()) == nullptr)
                return AutomationResult::Fail(AutomationErrors::kActionNotFound,
                                              std::format("action '{}' is not declared by the active run",
                                                          action->second.AsString()));
            InputValue parsed;
            String error;
            if (!ParseInputValue(value->second, parsed, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            GameplayRunSession::InputCommand command;
            command._action = action->second.AsString();
            command._value = parsed;
            const auto step = arguments.find("step");
            command._step = step != arguments.end() ? static_cast<u64>(step->second.AsUInt()) : _session.CurrentStep() + 1u;
            const auto hold = arguments.find("hold_steps");
            command._hold_steps = hold != arguments.end() ? static_cast<u32>(std::max<i64>(1, hold->second.AsInt())) : 1u;
            if (!_session.QueueInput(command, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            AutomationObject result;
            result.emplace("action", AutomationValue(command._action));
            result.emplace("step", AutomationValue(command._step));
            result.emplace("hold_steps", AutomationValue(command._hold_steps));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationGameplayService::HandleStatus(EditorAutomationContext &, const AutomationObject &arguments) const
        {
            (void) arguments;
            return AutomationResult::Ok(BuildStatus());
        }

        AutomationResult AutomationGameplayService::HandleSnapshot(EditorAutomationContext &, const AutomationObject &arguments)
        {
            u32 max_entities = 64u;
            if (const auto it = arguments.find("max_entities"); it != arguments.end() && it->second.IsInt())
                max_entities = static_cast<u32>(std::clamp<i64>(it->second.AsInt(), 1, 128));
            u32 max_events = 64u;
            if (const auto it = arguments.find("max_events"); it != arguments.end() && it->second.IsInt())
                max_events = static_cast<u32>(std::clamp<i64>(it->second.AsInt(), 1, 128));
            Vector<String> entity_guids;
            if (const auto it = arguments.find("entity_guids"); it != arguments.end() && it->second.IsArray())
                for (const AutomationValue &guid : it->second.AsArray())
                    entity_guids.emplace_back(guid.AsString());

            GameplayRunSnapshot snapshot;
            String error;
            if (!_session.Snapshot(snapshot, max_entities, entity_guids, max_events, error))
                return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, std::move(error));

            AutomationObject result;
            result.emplace("status", BuildStatus());
            result.emplace("state_hash", AutomationValue(snapshot._state_hash));
            result.emplace("events_truncated", AutomationValue(snapshot._events_truncated));
            AutomationArray entities;
            for (const GameplayEntitySnapshot &entity : snapshot._entities)
            {
                AutomationObject entry;
                entry.emplace("entity_guid", AutomationValue(entity._guid));
                entry.emplace("name", AutomationValue(entity._name));
                entry.emplace("enabled", AutomationValue(entity._enabled));
                entry.emplace("position", Vector3Value(entity._local_position));
                entry.emplace("rotation", AutomationValue(AutomationArray{
                    AutomationValue(static_cast<f64>(entity._local_rotation.x)),
                    AutomationValue(static_cast<f64>(entity._local_rotation.y)),
                    AutomationValue(static_cast<f64>(entity._local_rotation.z)),
                    AutomationValue(static_cast<f64>(entity._local_rotation.w))}));
                entry.emplace("scale", Vector3Value(entity._local_scale));
                entry.emplace("has_rigidbody2d", AutomationValue(entity._has_rigidbody2d));
                if (entity._has_rigidbody2d)
                {
                    entry.emplace("linear_velocity", AutomationValue(AutomationArray{
                        AutomationValue(static_cast<f64>(entity._linear_velocity.x)),
                        AutomationValue(static_cast<f64>(entity._linear_velocity.y))}));
                    entry.emplace("angular_velocity", AutomationValue(static_cast<f64>(entity._angular_velocity)));
                }
                entities.emplace_back(AutomationValue(std::move(entry)));
            }
            result.emplace("entities", AutomationValue(std::move(entities)));
            AutomationArray events;
            for (const GameplayEvent &event : snapshot._events)
            {
                AutomationObject entry;
                entry.emplace("type", AutomationValue(event._type));
                entry.emplace("step", AutomationValue(event._step));
                entry.emplace("entity_guid", AutomationValue(event._entity_guid));
                entry.emplace("other_entity_guid", AutomationValue(event._other_entity_guid));
                entry.emplace("position", Vector3Value(event._position));
                entry.emplace("normal", AutomationValue(AutomationArray{
                    AutomationValue(static_cast<f64>(event._normal.x)),
                    AutomationValue(static_cast<f64>(event._normal.y))}));
                entry.emplace("payload", AutomationValue(event._payload));
                events.emplace_back(AutomationValue(std::move(entry)));
            }
            result.emplace("events", AutomationValue(std::move(events)));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationGameplayService::HandleAssert(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto assertions_it = arguments.find("assertions");
            if (assertions_it == arguments.end() || !assertions_it->second.IsArray() || assertions_it->second.AsArray().empty())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "assertions array is required");
            SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            AutomationArray failures;
            u32 total = 0u;
            const auto add_failure = [&failures](u32 index, String type, String message)
            {
                AutomationObject failure;
                failure.emplace("index", AutomationValue(index));
                failure.emplace("type", AutomationValue(std::move(type)));
                failure.emplace("message", AutomationValue(std::move(message)));
                failures.emplace_back(AutomationValue(std::move(failure)));
            };

            GameplayRunSnapshot snapshot;
            bool has_snapshot = false;
            const auto ensure_snapshot = [&]() -> bool
            {
                if (has_snapshot)
                    return true;
                String error;
                has_snapshot = _session.Snapshot(snapshot, 1u, {}, 1u, error);
                return has_snapshot;
            };

            for (const AutomationValue &assertion_value : assertions_it->second.AsArray())
            {
                ++total;
                const u32 index = total - 1u;
                if (!assertion_value.IsObject())
                {
                    add_failure(index, "invalid_assertion", "assertion must be an object");
                    continue;
                }
                const AutomationObject &assertion = assertion_value.AsObject();
                const auto type_it = assertion.find("type");
                const String type = type_it != assertion.end() ? type_it->second.AsString() : String{};
                if (type == "entity_exists")
                {
                    Guid guid;
                    String error;
                    if (!ParseGuid(assertion, "entity_guid", guid, error) || scene == nullptr ||
                        scene->FindEntity(guid) == ECS::kInvalidEntity)
                        add_failure(index, type, error.empty() ? "entity was not found" : error);
                }
                else if (type == "position_near")
                {
                    Guid guid;
                    String error;
                    const auto position_it = assertion.find("position");
                    const auto tolerance_it = assertion.find("tolerance");
                    const f64 tolerance = tolerance_it != assertion.end() ? tolerance_it->second.AsFloat(0.001) : 0.001;
                    if (!ParseGuid(assertion, "entity_guid", guid, error) ||
                        position_it == assertion.end() || !position_it->second.IsArray() ||
                        position_it->second.AsArray().size() != 3u)
                    {
                        add_failure(index, type, error.empty() ? "position must be [x,y,z]" : error);
                        continue;
                    }
                    const ECS::Entity entity = scene != nullptr ? scene->FindEntity(guid) : ECS::kInvalidEntity;
                    const auto *transform = entity != ECS::kInvalidEntity && scene != nullptr
                        ? scene->GetRegister().GetComponent<ECS::TransformComponent>(entity) : nullptr;
                    if (transform == nullptr)
                    {
                        add_failure(index, type, "entity transform was not found");
                        continue;
                    }
                    const Vector3f actual = transform->GetLocalPosition();
                    const auto &expected_values = position_it->second.AsArray();
                    const Vector3f expected(static_cast<f32>(expected_values[0].AsFloat()),
                                            static_cast<f32>(expected_values[1].AsFloat()),
                                            static_cast<f32>(expected_values[2].AsFloat()));
                    if (Math::Magnitude(actual - expected) > tolerance)
                        add_failure(index, type, std::format("actual=({},{},{}), expected=({},{},{}), tolerance={}",
                            actual.x, actual.y, actual.z, expected.x, expected.y, expected.z, tolerance));
                }
                else if (type == "value_within")
                {
                    const auto field_it = assertion.find("field");
                    const auto value_it = assertion.find("value");
                    const auto tolerance_it = assertion.find("tolerance");
                    const String field = field_it != assertion.end() ? field_it->second.AsString() : String{};
                    const f64 expected = value_it != assertion.end() ? value_it->second.AsFloat() : 0.0;
                    const f64 tolerance = tolerance_it != assertion.end() ? tolerance_it->second.AsFloat(0.0) : 0.0;
                    f64 actual = 0.0;
                    bool known = true;
                    if (field == "steps_completed") actual = static_cast<f64>(_session.Status()._step_index);
                    else if (field == "target_steps") actual = static_cast<f64>(_session.Status()._target_steps);
                    else if (field == "scene_revision") actual = static_cast<f64>(_session.Status()._scene_revision);
                    else if (field == "seed") actual = static_cast<f64>(_session.Status()._seed);
                    else if (field == "event_count") actual = static_cast<f64>(_session.Events().size());
                    else if (field == "state_hash")
                    {
                        if (!ensure_snapshot())
                        {
                            add_failure(index, type, "snapshot is unavailable");
                            continue;
                        }
                        actual = static_cast<f64>(snapshot._state_hash);
                    }
                    else known = false;
                    if (!known)
                        add_failure(index, type, "unknown field '" + field + "'");
                    else if (std::fabs(actual - expected) > tolerance)
                        add_failure(index, type, std::format("field={}, actual={}, expected={}, tolerance={}",
                            field, actual, expected, tolerance));
                }
                else if (type == "event_occurred")
                {
                    const auto event_it = assertion.find("event_type");
                    const auto entity_it = assertion.find("entity_guid");
                    const String event_type = event_it != assertion.end() ? event_it->second.AsString() : String{};
                    const String entity_guid = entity_it != assertion.end() ? entity_it->second.AsString() : String{};
                    bool found = false;
                    for (const GameplayEvent &event : _session.Events())
                    {
                        if (event._type == event_type &&
                            (entity_guid.empty() || event._entity_guid == entity_guid))
                        {
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                        add_failure(index, type, "event was not observed: " + event_type);
                }
                else if (type == "scene_error_count")
                {
                    const auto max_it = assertion.find("max");
                    const u32 maximum = max_it != assertion.end() ? static_cast<u32>(std::max<i64>(0, max_it->second.AsInt())) : 0u;
                    const u32 actual = CountErrorsSinceRunStart();
                    if (actual > maximum)
                        add_failure(index, type, std::format("errors={}, maximum={}", actual, maximum));
                }
                else
                {
                    add_failure(index, type.empty() ? "unknown" : type, "unsupported assertion type");
                }
            }

            AutomationObject result;
            result.emplace("passed", AutomationValue(failures.empty()));
            result.emplace("total", AutomationValue(total));
            result.emplace("failures", AutomationValue(std::move(failures)));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationGameplayService::HandleCapture(EditorAutomationContext &, const AutomationObject &arguments)
        {
            if (!_session.HasActiveRun())
                return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, "no gameplay run is active");
            if (_view_capture == nullptr)
                return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "view capture service is unavailable");
            ViewCaptureService::RequestOptions options;
            const auto view_kind = arguments.find("view_kind");
            if (view_kind != arguments.end() &&
                (!view_kind->second.IsString() ||
                 !ViewCaptureService::ParseViewKind(view_kind->second.AsString(), options._view_kind)))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                              "view_kind must be scene, game or camera");
            if (const auto camera = arguments.find("camera_guid"); camera != arguments.end())
                options._camera_guid = camera->second.AsString();
            if (options._view_kind == ViewCaptureService::EViewKind::kCamera && options._camera_guid.empty())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                              "camera_guid is required for camera capture");
            for (const char *key : {"width", "height"})
            {
                const auto it = arguments.find(key);
                if (it == arguments.end())
                    continue;
                if (!it->second.IsInt() || it->second.AsInt() < 0 || it->second.AsInt() > 4095)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  std::format("{} must be 0 to 4095", key));
                (String(key) == "width" ? options._width : options._height) = static_cast<u32>(it->second.AsInt());
            }
            options._run_id = _session.Status()._run_id;
            options._gameplay_step = _session.CurrentStep();
            AutomationResult result = _view_capture->Request(options);
            if (result._success && result._data.IsObject())
            {
                const auto id = result._data.AsObject().find("capture_id");
                _last_gameplay_capture_id = id != result._data.AsObject().end() ? id->second.AsUInt() : 0u;
            }
            return result;
        }

        AutomationResult AutomationGameplayService::HandleStop(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto cancel_it = arguments.find("cancel");
            const bool cancel = cancel_it != arguments.end() && cancel_it->second.AsBool();
            if (_view_capture != nullptr && _last_gameplay_capture_id != 0u)
                _view_capture->Cancel(_last_gameplay_capture_id);
            _last_gameplay_capture_id = 0u;
            String error;
            if (!_session.Stop(cancel, error))
                return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, std::move(error));
            RemoveHarnessInput();
            return AutomationResult::Ok(BuildStatus());
        }

        void AutomationGameplayService::Shutdown()
        {
            if (_view_capture != nullptr && _last_gameplay_capture_id != 0u)
                _view_capture->Cancel(_last_gameplay_capture_id);
            _last_gameplay_capture_id = 0u;
            if (_session.HasActiveRun())
            {
                String ignored;
                _session.Stop(true, ignored);
            }
            RemoveHarnessInput();
        }
    }// namespace Editor
}// namespace Ailu
