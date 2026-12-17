#include "Framework/Common/Log.h"
#include "Automation/AutomationGameplayService.h"

#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationPhysicsService.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/GameplayProbeSystem.h"
#include "Automation/AutomationUIService.h"
#include "Automation/ViewCaptureService.h"
#include "Common/EditorLogService.h"
#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Gameplay/GameplayRunSession.h"
#include "Input/InputSystem.h"
#include "Input/InputActionMap.h"
#include "Input/InputContext.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <initializer_list>
#include <limits>
#include <set>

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

            bool IsUIAssertion(StringView type)
            {
                return type == "ui_widget_visible" || type == "ui_text_equals" || type == "ui_value_near" ||
                       type == "ui_focus" || type == "ui_layout_valid" || type == "ui_event_occurred";
            }

            bool GameplayFields(const AutomationObject &arguments, std::initializer_list<StringView> allowed)
            {
                for (const auto &[key, value]: arguments)
                {
                    if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
                    {
                        return false;
                    }
                }
                return true;
            }

            bool GameplayUnsigned(const AutomationValue &value, u64 minimum, u64 maximum)
            {
                return value.IsInt() && value.AsFloat() >= 0.0 && value.AsUInt() >= minimum && value.AsUInt() <= maximum;
            }

            bool GameplayGuid(const AutomationValue &value)
            {
                if (!value.IsString())
                {
                    return false;
                }
                const String text = value.AsString();
                if (text.size() != 36u)
                {
                    return false;
                }
                bool nonzero = false;
                for (size_t index = 0; index < text.size(); ++index)
                {
                    const char ch = text[index];
                    if (index == 8u || index == 13u || index == 18u || index == 23u)
                    {
                        if (ch != '-')
                        {
                            return false;
                        }
                    }
                    else if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
                    {
                        return false;
                    }
                    else
                    {
                        nonzero = nonzero || ch != '0';
                    }
                }
                // Guid currently stores text verbatim; require lowercase/nonzero structure before its validity/round-trip check.
                const Guid guid(text);
                return nonzero && guid.IsValid() && guid.ToString() == text;
            }

            AutomationResult ReadDomains(const AutomationObject &arguments, const char *key, bool &physics, bool &animation, bool &ui)
            {
                physics = false;
                animation = false;
                ui = false;
                const auto it = arguments.find(key);
                if (it == arguments.end())
                {
                    return AutomationResult::Ok();
                }
                if (!it->second.IsArray() || it->second.AsArray().size() > 128u)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String(key) + " must be a bounded domain array");
                }
                for (const auto &domain: it->second.AsArray())
                {
                    if (!domain.IsString())
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String(key) + " must contain strings");
                    }
                    const String name = domain.AsString();
                    if (name != "physics" && name != "animation" && name != "ui")
                    {
                        return AutomationResult::Fail("unsupported_domain", "unsupported domain: " + name);
                    }
                    bool &selected = name == "physics" ? physics : name == "animation" ? animation : ui;
                    if (selected)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "duplicate domain: " + name);
                    }
                    selected = true;
                }
                return AutomationResult::Ok();
            }

            SceneManagement::Scene *GameplayRuntimeScene(const GameplayRunSession &session)
            {
                const auto *runtime_scene = session.RuntimeScene();
                auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();
                // Synchronous owner-thread borrow; never fall back to an unrelated authored Scene.
                return session.HasActiveRun() && runtime_scene != nullptr && active_scene == runtime_scene ? active_scene : nullptr;
            }

            AutomationResult GameplayIdentity(const GameplayRunSession &session, const AutomationObject &arguments, bool query, SceneManagement::Scene *&scene)
            {
                if (session.IsStepInProgress())
                {
                    return AutomationResult::Fail("not_ready", "domain observation requires the completed gameplay step");
                }
                scene = GameplayRuntimeScene(session);
                if (scene == nullptr)
                {
                    return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, "the exact active runtime Scene is unavailable");
                }
                const char *step_key = query ? "expected_step" : "step_index";
                const char *revision_key = query ? "expected_scene_revision" : "scene_revision";
                const auto run = arguments.find("run_id"), instance = arguments.find("run_instance"), guid = arguments.find("scene_guid");
                const auto step = arguments.find(step_key), revision = arguments.find(revision_key);
                if (instance == arguments.end() || !GameplayGuid(instance->second) || run == arguments.end() || !run->second.IsString() ||
                    run->second.AsString().empty() || guid == arguments.end() || !GameplayGuid(guid->second) || step == arguments.end() ||
                    !GameplayUnsigned(step->second, 0u, std::numeric_limits<u64>::max()) || revision == arguments.end() ||
                    !GameplayUnsigned(revision->second, 0u, std::numeric_limits<u64>::max()))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "domain observation requires run_id, run_instance, scene_guid and exact integer step/revision");
                }
                if (instance->second.AsString() != session.Status()._run_instance || run->second.AsString() != session.Status()._run_id ||
                    guid->second.AsString() != scene->AssetGuid().ToString() ||
                    step->second.AsUInt() != session.CurrentStep())
                {
                    return AutomationResult::Fail("stale_gameplay_identity", "run, runtime Scene or fixed step does not match");
                }
                if (revision->second.AsUInt() != scene->EditRevision())
                {
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "runtime Scene revision does not match");
                }
                return AutomationResult::Ok();
            }

            AutomationResult PhysicsContactTargets(const GameplayRunSession &session, SceneManagement::Scene *scene, u32 dimension, u64 epoch,
                                                   const String &entity, const String &other)
            {
                AutomationArray selectors;
                for (const auto &guid: {entity, other})
                {
                    if (guid.empty())
                    {
                        continue;
                    }
                    // A value event proves historical participation even after the body is removed. Check each filter independently.
                    const bool observed = std::any_of(session.Events().begin(), session.Events().end(),
                                                      [&](const auto &event)
                                                      {
                                                          return event._physics_event.has_value() && event._physics_event->_dimension == dimension &&
                                                                 event._physics_event->_world_epoch == epoch &&
                                                                 (event._entity_guid == guid || event._other_entity_guid == guid);
                                                      });
                    if (observed)
                    {
                        const auto current = scene->FindEntity(Guid(guid));
                        for (const auto &event : session.Events())
                        {
                            if (!event._physics_event || event._physics_event->_dimension != dimension ||
                                event._physics_event->_world_epoch != epoch)
                            {
                                continue;
                            }
                            const auto &physics = *event._physics_event;
                            if (scene->IsValidEntity(current) &&
                                ((event._entity_guid == guid && physics._entity != current) ||
                                 (event._other_entity_guid == guid && physics._other_entity != current)))
                            {
                                return AutomationResult::Fail("stale_gameplay_identity", "contact GUID belongs to another Entity generation");
                            }
                        }
                    }
                    else
                    {
                        selectors.emplace_back(guid);
                    }
                }
                if (selectors.empty())
                {
                    return AutomationResult::Ok();
                }
                const auto snapshot = AutomationPhysicsService::Snapshot(scene, {{"entity_guids", AutomationValue(selectors)}});
                if (!snapshot._success)
                {
                    return snapshot;
                }
                const auto &domain = snapshot._data.AsObject();
                for (const auto &selector: selectors)
                {
                    bool ready = false;
                    for (const auto &entry: domain.at("bodies").AsArray())
                    {
                        const auto &body = entry.AsObject();
                        if (body.at("entity_guid") == selector && body.at("dimension").AsUInt() == dimension)
                        {
                            ready = body.at("body_created").AsBool() && body.at("availability").AsString() == "available";
                            break;
                        }
                    }
                    if (!ready || !domain.at("available").AsBool() || domain.at("truncated").AsBool())
                    {
                        auto result = AutomationResult::Fail("not_ready", "contact filter target has no available body in the requested dimension");
                        result._error._details = {{"entity_guid", selector}, {"dimension", AutomationValue(dimension)}, {"snapshot", snapshot._data}};
                        return result;
                    }
                }
                return AutomationResult::Ok();
            }

            bool AnimationEventId(const AutomationValue &value, u32 &event_id)
            {
                if (!value.IsString())
                {
                    return false;
                }
                const String text = value.AsString();
                if (text.empty() || text.size() > 10u)
                {
                    return false;
                }
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), event_id);
                return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::to_string(event_id) == text;
            }

            bool AnimationText(const AutomationValue &value, size_t maximum, bool allow_empty)
            {
                return value.IsString() && (allow_empty || !value.AsString().empty()) && value.AsString().size() <= maximum &&
                       value.AsString().find('\0') == String::npos;
            }

            AutomationResult AnimationEventTarget(const GameplayRunSession &session, const SceneManagement::Scene *scene, const String &guid)
            {
                ECS::Entity observed = ECS::kInvalidEntity;
                for (const auto &event: session.Events())
                {
                    if (!event._animation_event.has_value() || event._entity_guid != guid)
                    {
                        continue;
                    }
                    const auto entity = event._animation_event->_entity;
                    if (entity == ECS::kInvalidEntity || (observed != ECS::kInvalidEntity && observed != entity))
                    {
                        return AutomationResult::Fail("identity_unavailable", "animation history contains multiple generations for the target GUID");
                    }
                    observed = entity;
                }
                if (observed != ECS::kInvalidEntity)
                {
                    const auto current = scene->FindEntity(Guid(guid));
                    if (current != ECS::kInvalidEntity && current != observed)
                    {
                        return AutomationResult::Fail("identity_unavailable", "target GUID now belongs to another entity generation");
                    }
                    return AutomationResult::Ok();
                }
                const auto snapshot = AutomationAnimationService::Snapshot(scene, {{"entity_guids", AutomationValue(AutomationArray{AutomationValue(guid)})}});
                if (!snapshot._success)
                {
                    return snapshot;
                }
                const auto &domain = snapshot._data.AsObject();
                const auto &animators = domain.at("animators").AsArray();
                const bool ready = domain.at("available").AsBool() && !domain.at("truncated").AsBool() && animators.size() == 1u &&
                                   animators[0].AsObject().at("available").AsBool() && !animators[0].AsObject().at("stale_asset").AsBool() &&
                                   !animators[0].AsObject().at("truncated").AsBool();
                if (!ready)
                {
                    auto result = AutomationResult::Fail("not_ready", "target has neither same-run animation participation nor a complete current animator");
                    result._error._details = {{"entity_guid", AutomationValue(guid)}, {"snapshot", snapshot._data}};
                    return result;
                }
                return AutomationResult::Ok();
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
                desc._input_schema.AddParam("observe_domains", "Explicit event observation domains: physics, animation and ui.", EAutomationValueType::kString,
                                            false, true);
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
                desc._input_schema.AddParam("domains", "Optional domain payloads: physics, animation and ui.", EAutomationValueType::kString, false, true);
                desc._input_schema.AddParam("max_items", "Per-domain items (default 64, range 1 to 128).", EAutomationValueType::kInteger);
                AutomationParamDesc &widgets = desc._input_schema.AddParam("widget_handles", "Optional full live UI handle whitelist; max 128.",
                                                                           EAutomationValueType::kObject, false, true);
                widgets.AddField("index", "Widget slot index (u32).", EAutomationValueType::kInteger, true);
                widgets.AddField("generation", "Widget generation (u32).", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("max_elements", "Total UI element budget (default 128, range 1 to 1024).",
                                            EAutomationValueType::kInteger);
                registry.Register("gameplay.snapshot", std::move(desc), [this](EditorAutomationContext &context,
                                                                                const AutomationObject &arguments)
                {
                    return HandleSnapshot(context, arguments);
                });
            }

            {
                AutomationMethodDesc desc;
                desc._name = "physics.query";
                desc._description = "Read a bounded physics query from the exact active gameplay Scene without synchronization or stepping.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("run_id", "Exact active run identity.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("run_instance", "Opaque current Start identity from status.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("scene_guid", "Exact runtime Scene asset identity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("expected_step", "Exact current fixed step.", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("expected_scene_revision", "Exact current runtime Scene revision.", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("dimension", "Physics dimension 2 or 3.", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("kind", "raycast, overlap_box, spherecast (3D) or circlecast (2D).", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("world_epoch", "Exact world epoch string from applied physics state.", EAutomationValueType::kString, true);
                for (const char *key: {"origin", "direction", "half_extents"})
                {
                    desc._input_schema.AddParam(key, "Finite numeric array with exactly dimension components.", EAutomationValueType::kArray);
                }
                desc._input_schema.AddParam("rotation", "Overlap-box rotation: finite radians number in 2D; unit xyzw quaternion array in 3D.",
                                            EAutomationValueType::kAny);
                for (const char *key: {"max_distance", "radius"})
                {
                    desc._input_schema.AddParam(key, "Positive finite query distance in meters.", EAutomationValueType::kFloat);
                }
                desc._input_schema.AddParam("layer_mask", "Exact uint32 layer mask.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("include_triggers", "Include trigger shapes.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("exclude_entity_guid", "Optional excluded entity (3D only).", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("max_items", "Maximum results (default 64, range 1 to 128).", EAutomationValueType::kInteger);
                registry.Register("physics.query", std::move(desc), [this](EditorAutomationContext &context, const AutomationObject &arguments)
                                  { return HandlePhysicsQuery(context, arguments); });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "gameplay.assert";
                desc._description = "Evaluate legacy assertions and independent physics_* / animation_* / ui_* predicates. "
                                    "Typed predicates require run_id, run_instance, scene_guid, step_index and actual scene_revision; "
                                    "numeric Physics near predicates and animation_time require explicit units.";
                desc._permission = EAutomationPermission::kReadOnly;
                AutomationParamDesc &assertions = desc._input_schema.AddParam("assertions", "Assertion objects.", EAutomationValueType::kObject, true, true);
                assertions.AddField("type", "Assertion type.", EAutomationValueType::kString, true);
                assertions.AddField("run_id", "Required for typed domain predicates: caller run correlation ID.", EAutomationValueType::kString);
                assertions.AddField("run_instance", "Required for typed domain predicates: exact server-created run instance.", EAutomationValueType::kGuid);
                assertions.AddField("scene_guid", "Required for typed domain predicates: exact runtime Scene GUID.", EAutomationValueType::kGuid);
                assertions.AddField("step_index", "Required for typed domain predicates: exact completed step.", EAutomationValueType::kInteger);
                assertions.AddField("scene_revision", "Required for typed domain predicates: actual runtime Scene edit revision.",
                                    EAutomationValueType::kInteger);
                assertions.AddField("units", "Required for physics near, character position/velocity or animation_time: m/s, m, s or unitless.", EAutomationValueType::kString);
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
                AutomationParamDesc &widgets = desc._input_schema.AddParam("widget_handles",
                    "Optional 1..128 live widget handles; game view only. Captures the actual composite and layout metadata.",
                    EAutomationValueType::kObject, false, true);
                widgets.AddField("index", "Widget slot index u32.", EAutomationValueType::kInteger, true);
                widgets.AddField("generation", "Live widget generation u32.", EAutomationValueType::kInteger, true);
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
            result.emplace("run_instance", AutomationValue(status._run_instance));
            result.emplace("state", AutomationValue(StateText(status._state)));
            result.emplace("active", AutomationValue(_session.HasActiveRun()));
            result.emplace("step_index", AutomationValue(status._step_index));
            result.emplace("steps_completed", AutomationValue(status._step_index));
            result.emplace("target_steps", AutomationValue(status._target_steps));
            result.emplace("scene_guid", AutomationValue(status._scene_guid));
            const auto *runtime_scene = _session.RuntimeScene();
            result.emplace("scene_revision", AutomationValue(runtime_scene != nullptr ? runtime_scene->EditRevision() : status._scene_revision));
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
            if (_session.IsStepInProgress())
            {
                return AutomationResult::Fail(AutomationErrors::kGameplayBusy, "cannot start a run during a gameplay step");
            }
            if (_session.HasActiveRun())
                return AutomationResult::Fail(AutomationErrors::kGameplayBusy, "a gameplay run is already active");
            GameplayRunConfig config;
            const auto observation =
                ReadDomains(arguments, "observe_domains", config._observe_physics_events, config._observe_animation_events, config._observe_ui_events);
            if (!observation._success)
            {
                return observation;
            }
            config._fixed_delta_time = static_cast<f32>(ReadFloatMember(arguments, "fixed_delta_time", 1.0f / 60.0f));
            config._max_steps = static_cast<u32>(ReadIntMember(arguments, "max_steps", 36000u));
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
            RemoveHarnessInput();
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

        AutomationResult AutomationGameplayService::HandleSnapshot(EditorAutomationContext &context, const AutomationObject &arguments)
        {
            bool include_physics = false;
            bool include_animation = false;
            bool include_ui = false;
            const bool include_domains = arguments.find("domains") != arguments.end();
            const auto selection = ReadDomains(arguments, "domains", include_physics, include_animation, include_ui);
            if (!selection._success)
            {
                return selection;
            }
            AutomationObject ui_arguments;
            if (!include_ui && (arguments.contains("max_elements") || arguments.contains("widget_handles")))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "UI selectors require domains containing ui");
            }
            if (include_ui)
            {
                if (const auto value = arguments.find("max_items"); value != arguments.end())
                {
                    ui_arguments.emplace("max_items", value->second);
                }
                if (const auto value = arguments.find("max_elements"); value != arguments.end())
                {
                    if (!GameplayUnsigned(value->second, 1u, 1024u))
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "max_elements must be integer 1 to 1024");
                    }
                    ui_arguments.emplace("max_elements", value->second);
                }
                if (const auto value = arguments.find("widget_handles"); value != arguments.end())
                {
                    ui_arguments.emplace("widget_handles", value->second);
                }
            }
            AutomationObject domain_arguments;
            if (const auto it = arguments.find("max_items"); it != arguments.end() && !GameplayUnsigned(it->second, 1u, 128u))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "max_items must be integer 1 to 128");
            }
            if (include_domains)
            {
                if (_session.IsStepInProgress())
                {
                    return AutomationResult::Fail("not_ready", "domain snapshots require the completed gameplay step");
                }
                if (!GameplayFields(arguments, {"domains", "max_items", "max_entities", "max_events", "entity_guids", "max_elements", "widget_handles"}))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown domain snapshot argument");
                }
                for (const char *key: {"max_items", "max_entities", "max_events"})
                {
                    const auto it = arguments.find(key);
                    if (it != arguments.end() && !GameplayUnsigned(it->second, 1u, 128u))
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String(key) + " must be integer 1 to 128");
                    }
                }
                if (const auto it = arguments.find("max_items"); it != arguments.end())
                {
                    domain_arguments.emplace("max_items", it->second);
                }
                if (const auto it = arguments.find("entity_guids"); it != arguments.end())
                {
                    if (!it->second.IsArray() || it->second.AsArray().size() > 128u)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guids must be a bounded GUID array");
                    }
                    std::set<String> selected;
                    for (const auto &guid: it->second.AsArray())
                    {
                        if (!GameplayGuid(guid) || !selected.insert(guid.AsString()).second)
                        {
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guids must contain unique GUIDs");
                        }
                    }
                    // Keep absent versus [] for the domain; legacy top-level entities/hash retain their existing empty-vector behavior.
                    domain_arguments.emplace("entity_guids", it->second);
                }
            }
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
            if (include_domains)
            {
                AutomationObject domains;
                if (include_physics)
                {
                    auto *runtime_scene = GameplayRuntimeScene(_session);
                    if (runtime_scene == nullptr)
                    {
                        return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, "the exact active runtime Scene is unavailable");
                    }
                    auto physics = AutomationPhysicsService::Snapshot(runtime_scene, domain_arguments);
                    if (!physics._success)
                    {
                        return physics;
                    }
                    domains.emplace("physics", std::move(physics._data));
                }
                if (include_animation)
                {
                    auto *runtime_scene = GameplayRuntimeScene(_session);
                    if (runtime_scene == nullptr)
                    {
                        return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, "the exact active runtime Scene is unavailable");
                    }
                    auto animation = AutomationAnimationService::Snapshot(runtime_scene, domain_arguments);
                    if (!animation._success)
                    {
                        return animation;
                    }
                    domains.emplace("animation", std::move(animation._data));
                }
                if (include_ui)
                {
                    auto ui_result = AutomationUIService::Snapshot(context, ui_arguments, _session.RuntimeScene());
                    if (!ui_result._success)
                    {
                        return ui_result;
                    }
                    domains.emplace("ui", std::move(ui_result._data));
                }
                result.emplace("schema_version", AutomationValue(1u));
                result.emplace("domains", AutomationValue(std::move(domains)));
            }
            AutomationArray entities;
            for (const GameplayEntitySnapshot &entity : snapshot._entities)
            {
                AutomationObject entry;
                entry.emplace("entity_guid", AutomationValue(entity._guid));
                entry.emplace("name", AutomationValue(entity._name));
                entry.emplace("enabled", AutomationValue(entity._enabled));
                entry.emplace("position", ToAutomationValue(entity._local_position));
                entry.emplace("rotation", AutomationValue(AutomationArray{
                    AutomationValue(static_cast<f64>(entity._local_rotation.x)),
                    AutomationValue(static_cast<f64>(entity._local_rotation.y)),
                    AutomationValue(static_cast<f64>(entity._local_rotation.z)),
                    AutomationValue(static_cast<f64>(entity._local_rotation.w))}));
                entry.emplace("scale", ToAutomationValue(entity._local_scale));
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
            bool events_truncated = _session.EventsTruncated();
            for (const GameplayEvent &event : _session.Events())
            {
                if (event._domain == "ui" && !include_ui)
                {
                    continue;
                }
                if (events.size() >= max_events)
                {
                    events_truncated = true;
                    break;
                }
                AutomationObject entry;
                entry.emplace("type", AutomationValue(event._type));
                entry.emplace("step", AutomationValue(event._step));
                entry.emplace("entity_guid", AutomationValue(event._entity_guid));
                entry.emplace("other_entity_guid", AutomationValue(event._other_entity_guid));
                entry.emplace("position", ToAutomationValue(event._position));
                entry.emplace("normal", AutomationValue(AutomationArray{
                    AutomationValue(static_cast<f64>(event._normal.x)),
                    AutomationValue(static_cast<f64>(event._normal.y))}));
                entry.emplace("payload", AutomationValue(event._payload));
                if (include_physics && event._physics_event.has_value())
                {
                    const auto &physics = *event._physics_event;
                    AutomationObject data{{"dimension", AutomationValue(physics._dimension)},
                                          {"phase", AutomationValue(physics._phase)},
                                          {"world_epoch", AutomationValue(std::to_string(physics._world_epoch))},
                                          {"is_trigger", AutomationValue(physics._is_trigger)}};
                    entry.emplace("domain", AutomationValue("physics"));
                    entry.emplace("sequence", AutomationValue(std::to_string(event._sequence)));
                    entry.emplace("dimension", AutomationValue(physics._dimension));
                    entry.emplace("schema_version", AutomationValue(1u));
                    if (physics._dimension == 3u)
                    {
                        entry.emplace("normal3", ToAutomationValue(physics._normal3));
                        data.emplace("normal3", ToAutomationValue(physics._normal3));
                    }
                    entry.emplace("data", AutomationValue(std::move(data)));
                }
                if (include_animation && event._animation_event.has_value())
                {
                    const auto &animation = *event._animation_event;
                    AutomationObject data{{"event_id", AutomationValue(std::to_string(animation._event_id))},
                                          {"kind", AutomationValue(animation._kind == EAnimationEventKind::kGameplay ? "gameplay" : "cosmetic")},
                                          {"clip_guid", AutomationValue(animation._clip.ToString())},
                                          {"state", AutomationValue(animation._state)},
                                          {"key_seconds", AutomationValue(animation._key_seconds)},
                                          {"sample_seconds", AutomationValue(animation._sample_seconds)},
                                          {"provenance_available", AutomationValue(animation._provenance_available)},
                                          {"event_name_available", AutomationValue(false)}};
                    entry.emplace("domain", AutomationValue("animation"));
                    entry.emplace("sequence", AutomationValue(std::to_string(event._sequence)));
                    entry.emplace("schema_version", AutomationValue(1u));
                    entry.emplace("data", AutomationValue(std::move(data)));
                }
                if (include_domains && include_ui)
                {
                    entry.emplace("domain", AutomationValue(event._domain));
                    entry.emplace("sequence", AutomationValue(std::to_string(event._sequence)));
                    if (event._ui_event.has_value())
                    {
                        const UI::GameUIObservationEvent &ui_event = *event._ui_event;
                        AutomationObject data;
                        AutomationObject handle;
                        handle.emplace("index", AutomationValue(ui_event._source._widget._index));
                        handle.emplace("generation", AutomationValue(ui_event._source._widget._generation));
                        data.emplace("widget_handle", AutomationValue(std::move(handle)));
                        data.emplace("element_guid", AutomationValue(ui_event._source._element.ToString()));
                        data.emplace("receipt_id", AutomationValue(ui_event._receipt_id));
                        data.emplace("layout_revision", AutomationValue(ui_event._layout_revision));
                        data.emplace("frame_index", AutomationValue(ui_event._frame_index));
                        data.emplace("type", AutomationValue(ui_event._type));
                        data.emplace("route", AutomationValue(ui_event._route));
                        data.emplace("layout_ready", AutomationValue(ui_event._layout_ready));
                        entry.emplace("schema_version", AutomationValue(1u));
                        entry.emplace("data", AutomationValue(std::move(data)));
                    }
                }
                events.emplace_back(AutomationValue(std::move(entry)));
            }
            result.emplace("events", AutomationValue(std::move(events)));
            result.emplace("events_truncated", AutomationValue(events_truncated));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }


        AutomationResult AutomationGameplayService::HandlePhysicsQuery(EditorAutomationContext &, const AutomationObject &arguments)
        {
            SceneManagement::Scene *scene = nullptr;
            const auto identity = GameplayIdentity(_session, arguments, true, scene);
            if (!identity._success)
            {
                return identity;
            }
            AutomationObject query = arguments;
            for (const char *key: {"run_id", "run_instance", "scene_guid", "expected_step", "expected_scene_revision"})
            {
                query.erase(key);
            }
            return AutomationPhysicsService::Query(scene, query);
        }

        AutomationResult AutomationGameplayService::AssertPhysics(const AutomationObject &assertion)
        {
            SceneManagement::Scene *scene = nullptr;
            const auto identity = GameplayIdentity(_session, assertion, false, scene);
            if (!identity._success)
            {
                return identity;
            }
            const String type = assertion.at("type").AsString();
            AutomationObject predicate = assertion;
            for (const char *key: {"type", "run_id", "run_instance", "scene_guid", "step_index", "scene_revision"})
            {
                predicate.erase(key);
            }
            if (type == "physics_body_created" || type == "physics_velocity_near" || type == "physics_pose_near" || type == "physics_query_hit" ||
                type == "physics_character_state")
            {
                // kind is derived exclusively from the registered predicate name, never supplied by the caller.
                if (predicate.find("kind") != predicate.end())
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "kind must not be supplied to a physics assertion");
                }
                if (type == "physics_character_state")
                {
                    const auto field = predicate.find("field");
                    if (field == predicate.end() || !field->second.IsString())
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "physics_character_state requires field");
                    }
                    const String name = field->second.AsString();
                    const bool numeric = name == "position" || name == "velocity";
                    const auto units = predicate.find("units");
                    if (numeric)
                    {
                        const char *expected = name == "position" ? "m" : "m/s";
                        if (units == predicate.end() || !units->second.IsString() || units->second.AsString() != expected)
                        {
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String("units must be ") + expected);
                        }
                        predicate.erase(units);
                    }
                    else if (units != predicate.end())
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "units are only valid for character position/velocity");
                    }
                }
                if (type == "physics_velocity_near" || type == "physics_pose_near")
                {
                    const char *units = type == "physics_velocity_near" ? "m/s" : "m";
                    const auto it = predicate.find("units");
                    if (it == predicate.end() || !it->second.IsString() || it->second.AsString() != units)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String("units must be ") + units);
                    }
                    predicate.erase(it);
                }
                predicate.emplace("kind", AutomationValue(type.substr(8u)));
                return AutomationPhysicsService::Assert(scene, predicate);
            }
            if (type != "physics_contact_count" && type != "physics_contact_occurred")
            {
                return AutomationResult::Fail("unsupported_assertion", "unsupported physics assertion type");
            }
            if (!GameplayFields(predicate, {"dimension", "phase", "from_step", "to_step", "entity_guid", "other_entity_guid", "is_trigger", "expected"}))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown physics contact assertion field");
            }
            const auto dim = predicate.find("dimension"), phase_it = predicate.find("phase"), from = predicate.find("from_step");
            const auto to = predicate.find("to_step"), expected = predicate.find("expected");
            if (dim == predicate.end() || !GameplayUnsigned(dim->second, 2u, 3u) || phase_it == predicate.end() || !phase_it->second.IsString() ||
                from == predicate.end() || !GameplayUnsigned(from->second, 0u, _session.CurrentStep()) || to == predicate.end() ||
                !GameplayUnsigned(to->second, 0u, _session.CurrentStep()) || from->second.AsUInt() > to->second.AsUInt() || expected == predicate.end())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                              "contact assertion requires dimension, phase, inclusive step range and expected");
            }
            const u32 dimension = static_cast<u32>(dim->second.AsUInt());
            const String phase = phase_it->second.AsString();
            if (phase != "begin" && phase != "end" && phase != "stay")
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "phase must be begin, end or stay");
            }
            if (dimension == 2u && phase == "stay")
            {
                return AutomationResult::Fail("unsupported_phase", "2D contact stay is unsupported");
            }
            const bool count = type == "physics_contact_count";
            if ((count && !GameplayUnsigned(expected->second, 0u, 128u)) || (!count && !expected->second.IsBool()))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "expected must be integer 0 to 128 for count or bool for occurred");
            }
            String entity, other;
            for (const char *key: {"entity_guid", "other_entity_guid"})
            {
                const auto it = predicate.find(key);
                if (it == predicate.end())
                {
                    continue;
                }
                if (!GameplayGuid(it->second))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String(key) + " must be a GUID");
                }
                (StringView(key) == "entity_guid" ? entity : other) = it->second.AsString();
            }
            if (!entity.empty() && entity == other)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "contact pair must contain distinct entities");
            }
            const auto trigger = predicate.find("is_trigger");
            if (trigger != predicate.end() && !trigger->second.IsBool())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "is_trigger must be bool");
            }
            const auto trace = _session.ReadPhysicsTraceStatus(dimension);
            if (!_session.IsPhysicsObservationEnabled() || !trace._complete || _session.EventsTruncated())
            {
                const String reason = !_session.IsPhysicsObservationEnabled() ? "not_ready" : _session.EventsTruncated() ? "truncated" : trace._reason;
                auto result = AutomationResult::Fail("physics_trace_incomplete", "contact trace cannot prove this assertion: " + reason);
                result._error._details = {{"reason", AutomationValue(reason)},
                                          {"dimension", AutomationValue(dimension)},
                                          {"world_epoch", AutomationValue(std::to_string(trace._world_epoch))},
                                          {"complete", AutomationValue(false)}};
                return result;
            }
            const auto targets = PhysicsContactTargets(_session, scene, dimension, trace._world_epoch, entity, other);
            if (!targets._success)
            {
                return targets;
            }
            u32 actual_count = 0u;
            for (const auto &event: _session.Events())
            {
                if (!event._physics_event.has_value() || event._physics_event->_dimension != dimension)
                {
                    continue;
                }
                const auto &physics = *event._physics_event;
                if (physics._world_epoch != trace._world_epoch)
                {
                    return AutomationResult::Fail("physics_trace_incomplete", "contact trace contains another world epoch");
                }
                if (physics._phase != phase || event._step < from->second.AsUInt() || event._step > to->second.AsUInt() ||
                    (trigger != predicate.end() && physics._is_trigger != trigger->second.AsBool()))
                {
                    continue;
                }
                const auto matches = [&](const String &first, const String &second)
                { return (entity.empty() || first == entity) && (other.empty() || second == other); };
                if (matches(event._entity_guid, event._other_entity_guid) || matches(event._other_entity_guid, event._entity_guid))
                {
                    ++actual_count;
                }
            }
            const AutomationValue actual = count ? AutomationValue(actual_count) : AutomationValue(actual_count != 0u);
            const bool passed = count ? actual_count == expected->second.AsUInt() : (actual_count != 0u) == expected->second.AsBool();
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"passed", AutomationValue(passed)},
                                                                         {"actual", actual},
                                                                         {"expected", expected->second},
                                                                         {"diagnostics", AutomationValue(AutomationArray{})}}));
        }

        AutomationResult AutomationGameplayService::AssertAnimation(const AutomationObject &assertion)
        {
            SceneManagement::Scene *scene = nullptr;
            const auto identity = GameplayIdentity(_session, assertion, false, scene);
            if (!identity._success)
            {
                return identity;
            }
            AutomationObject predicate = assertion;
            for (const char *key: {"run_id", "run_instance", "scene_guid", "step_index", "scene_revision"})
            {
                predicate.erase(key);
            }
            const String type = predicate.at("type").AsString();
            const auto entity = predicate.find("entity_guid");
            if (entity == predicate.end() || !GameplayGuid(entity->second))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid must be a canonical nonzero GUID");
            }
            if (const auto clip = predicate.find("clip_guid"); clip != predicate.end() && !GameplayGuid(clip->second))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "clip_guid must be a canonical nonzero GUID");
            }
            if (type != "animation_event")
            {
                bool fields = false;
                if (type == "animation_state")
                {
                    fields = GameplayFields(predicate, {"type", "entity_guid", "state", "slot"});
                }
                else if (type == "animation_parameter")
                {
                    fields = GameplayFields(predicate, {"type", "entity_guid", "name", "value", "tolerance"});
                }
                else if (type == "animation_transition")
                {
                    fields = GameplayFields(predicate, {"type", "entity_guid", "min", "max"});
                }
                else if (type == "animation_motion_weight")
                {
                    fields = GameplayFields(predicate, {"type", "entity_guid", "clip_guid", "value", "tolerance"});
                }
                else if (type == "animation_binding_valid")
                {
                    fields = GameplayFields(predicate, {"type", "entity_guid", "value"});
                }
                else if (type == "animation_time")
                {
                    fields = GameplayFields(predicate, {"type", "entity_guid", "field", "min", "max", "units"});
                    const auto field = predicate.find("field"), units = predicate.find("units");
                    if (field == predicate.end() || !field->second.IsString() || units == predicate.end() || !units->second.IsString())
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "animation_time requires field and units");
                    }
                    const String name = field->second.AsString();
                    const bool seconds = name == "state_seconds" || name == "motion_duration_seconds";
                    const bool unitless = name == "normalized_unwrapped" || name == "phase" || name == "exit_normalized";
                    if ((!seconds && !unitless) || units->second.AsString() != (seconds ? "s" : "unitless"))
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "animation_time field requires matching s or unitless units");
                    }
                    predicate.erase(units);
                }
                else
                {
                    return AutomationResult::Fail("unsupported_assertion", "unsupported animation assertion type");
                }
                if (!fields)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown field for the animation predicate");
                }
                // The owned domain API consumes type unchanged; only shared identity and validated units are stripped.
                return AutomationAnimationService::Assert(scene, predicate);
            }
            if (!GameplayFields(predicate,
                                {"type", "entity_guid", "name", "event_id", "clip_guid", "state", "min_count", "max_count", "first_step", "last_step"}))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown animation_event field");
            }
            const auto name = predicate.find("name"), id = predicate.find("event_id");
            if ((name == predicate.end()) == (id == predicate.end()))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "animation_event requires name XOR event_id");
            }
            u32 event_id = 0u;
            if (name != predicate.end())
            {
                if (!AnimationText(name->second, 1024u, false))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "name must be nonempty text of at most 1024 bytes without NUL");
                }
                event_id = AnimationEventNameHash(name->second.AsString());
            }
            else if (!AnimationEventId(id->second, event_id))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "event_id must be a canonical decimal uint32 string");
            }
            const auto state = predicate.find("state"), clip = predicate.find("clip_guid");
            if (state != predicate.end() && !AnimationText(state->second, 256u, true))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "state must be text of at most 256 bytes without NUL");
            }
            for (const char *key: {"min_count", "max_count", "first_step", "last_step"})
            {
                const auto it = predicate.find(key);
                const u64 maximum = StringView(key).ends_with("count") ? 128u : _session.CurrentStep();
                if (it != predicate.end() && !GameplayUnsigned(it->second, 0u, maximum))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String(key) + " is outside its integer bounds");
                }
            }
            const u64 minimum = predicate.contains("min_count") ? predicate.at("min_count").AsUInt() : 1u;
            const u64 maximum = predicate.contains("max_count") ? predicate.at("max_count").AsUInt() : 128u;
            const u64 first = predicate.contains("first_step") ? predicate.at("first_step").AsUInt() : 0u;
            const u64 last = predicate.contains("last_step") ? predicate.at("last_step").AsUInt() : _session.CurrentStep();
            if (minimum > maximum || first > last)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "animation event count and step ranges must be ordered");
            }
            const auto trace = _session.ReadAnimationTraceStatus();
            if (!_session.IsAnimationObservationEnabled() || !trace._complete || _session.EventsTruncated())
            {
                const String reason = !_session.IsAnimationObservationEnabled() ? "not_ready" : !trace._complete ? trace._reason : "truncated";
                auto result = AutomationResult::Fail("animation_trace_incomplete", "animation trace cannot prove this assertion: " + reason);
                result._error._details = {{"reason", AutomationValue(reason)}, {"complete", AutomationValue(false)}};
                return result;
            }
            const String guid = entity->second.AsString();
            const auto target = AnimationEventTarget(_session, scene, guid);
            if (!target._success)
            {
                return target;
            }
            u32 actual = 0u;
            for (const auto &event: _session.Events())
            {
                if (!event._animation_event.has_value() || event._entity_guid != guid)
                {
                    continue;
                }
                const auto &animation = *event._animation_event;
                if (!animation._provenance_available)
                {
                    return AutomationResult::Fail("animation_trace_incomplete", "target event provenance is unavailable");
                }
                if (animation._event_id != event_id || event._step < first || event._step > last ||
                    (clip != predicate.end() && animation._clip.ToString() != clip->second.AsString()) ||
                    (state != predicate.end() && animation._state != state->second.AsString()))
                {
                    continue;
                }
                ++actual;
            }
            const bool passed = actual >= minimum && actual <= maximum;
            return AutomationResult::Ok(AutomationValue(AutomationObject{
                    {"type", AutomationValue(type)},
                    {"passed", AutomationValue(passed)},
                    {"actual", AutomationValue(actual)},
                    {"expected", AutomationValue(AutomationObject{{"min_count", AutomationValue(minimum)}, {"max_count", AutomationValue(maximum)}})},
                    {"message", AutomationValue(passed ? "" : "Animation event count did not match the complete trace.")}}));
        }

        AutomationResult AutomationGameplayService::HandleAssert(EditorAutomationContext &context, const AutomationObject &arguments)
        {
            const auto assertions_it = arguments.find("assertions");
            if (assertions_it == arguments.end() || !assertions_it->second.IsArray() || assertions_it->second.AsArray().empty())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "assertions array is required");
            const bool has_domains =
                    std::any_of(assertions_it->second.AsArray().begin(), assertions_it->second.AsArray().end(),
                                [](const auto &value)
                                {
                                    const auto &object = value.AsObject();
                                    const auto type = object.find("type");
                                    return type != object.end() && type->second.IsString() &&
                                           (type->second.AsString().starts_with("physics_") || type->second.AsString().starts_with("animation_") ||
                                            IsUIAssertion(type->second.AsString()));
                                });
            if (has_domains && (assertions_it->second.AsArray().size() > 128u || !GameplayFields(arguments, {"assertions"})))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                              "typed domain assertions require at most 128 items and no extra batch fields");
            }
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

            const auto add_ui_failure = [&](u32 index, const String &type, String code, String message, AutomationObject details = {})
            {
                add_failure(index, type, std::move(message));
                AutomationObject &failure = failures.back().Object();
                failure.emplace("code", AutomationValue(std::move(code)));
                failure.emplace("details", AutomationValue(std::move(details)));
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
                if (IsUIAssertion(type))
                {
                    if (_session.IsStepInProgress())
                    {
                        add_ui_failure(index, type, "not_ready", "UI assertion is unavailable while a gameplay step is in progress");
                        continue;
                    }
                    const SceneManagement::Scene *runtime_scene = _session.RuntimeScene();
                    if (runtime_scene == nullptr)
                    {
                        add_ui_failure(index, type, "not_ready", "an active run with its original runtime scene is required");
                        continue;
                    }
                    const auto run_id = assertion.find("run_id");
                    const auto run_instance = assertion.find("run_instance");
                    const auto scene_guid = assertion.find("scene_guid");
                    const auto step = assertion.find("step_index");
                    if (run_id == assertion.end() || !run_id->second.IsString() || run_instance == assertion.end() || !run_instance->second.IsString() ||
                        run_instance->second.AsString().empty() || scene_guid == assertion.end() || !scene_guid->second.IsString() ||
                        step == assertion.end() || !step->second.IsInt() || step->second.AsInt() < 0 || !Guid(scene_guid->second.AsString()).IsValid())
                    {
                        add_ui_failure(index, type, "invalid_argument", "UI assertions require run_instance, run_id, scene_guid and integer step_index");
                        continue;
                    }
                    if (run_instance->second.AsString() != _session.Status()._run_instance || run_id->second.AsString() != _session.Status()._run_id ||
                        Guid(scene_guid->second.AsString()) != runtime_scene->AssetGuid() || step->second.AsUInt() != _session.CurrentStep())
                    {
                        add_ui_failure(index, type, "stale_state", "assertion identity does not match the active run instance, scene and step");
                        continue;
                    }
                    if (type == "ui_event_occurred" && !_session.IsUIObservationEnabled())
                    {
                        add_ui_failure(index, type, "not_ready", "UI event assertions require gameplay.start observe_domains containing ui");
                        continue;
                    }
                    if (type == "ui_event_occurred" && _session.EventsTruncated())
                    {
                        add_ui_failure(index, type, "truncated", "the run event queue lost observations");
                        continue;
                    }
                    AutomationResult ui_result = AutomationUIService::AssertOne(context, assertion, _session);
                    if (!ui_result._success)
                    {
                        add_ui_failure(index, type, ui_result._error._code, ui_result._error._message, std::move(ui_result._error._details));
                        continue;
                    }
                    const auto &data = ui_result._data.AsObject();
                    const auto passed = data.find("passed");
                    const auto code = data.find("code");
                    const auto message = data.find("message");
                    if (!ui_result._data.IsObject() || passed == data.end() || !passed->second.IsBool() || code == data.end() || !code->second.IsString() ||
                        message == data.end() || !message->second.IsString())
                    {
                        add_ui_failure(index, type, "internal_error", "UI assertion adapter returned an invalid result");
                    }
                    else if (!passed->second.AsBool())
                    {
                        const String failure_code = code->second.AsString();
                        add_ui_failure(index, type, failure_code.empty() ? "assertion_failed" : failure_code, message->second.AsString());
                    }
                    continue;
                }
                if (type.starts_with("physics_"))
                {
                    const auto assertion_result = AssertPhysics(assertion);
                    const auto &data = assertion_result._data.AsObject();
                    const auto passed = data.find("passed");
                    if (!assertion_result._success || passed == data.end() || !passed->second.IsBool() || !passed->second.AsBool())
                    {
                        AutomationObject failure{{"index", AutomationValue(index)}, {"type", AutomationValue(type)}};
                        failure.emplace("code", AutomationValue(assertion_result._success ? "physics_assertion_failed" : assertion_result._error._code));
                        failure.emplace("message",
                                        AutomationValue(assertion_result._success ? "physics assertion did not pass" : assertion_result._error._message));
                        failure.emplace("details", assertion_result._success ? assertion_result._data : AutomationValue(assertion_result._error._details));
                        failures.emplace_back(std::move(failure));
                    }
                }
                else if (type.starts_with("animation_"))
                {
                    const auto assertion_result = AssertAnimation(assertion);
                    const auto &data = assertion_result._data.AsObject();
                    const auto passed = data.find("passed");
                    if (!assertion_result._success || passed == data.end() || !passed->second.IsBool() || !passed->second.AsBool())
                    {
                        AutomationObject failure{{"index", AutomationValue(index)}, {"type", AutomationValue(type)}};
                        failure.emplace("code", AutomationValue(assertion_result._success ? "animation_assertion_failed" : assertion_result._error._code));
                        failure.emplace("message",
                                        AutomationValue(assertion_result._success ? "animation assertion did not pass" : assertion_result._error._message));
                        failure.emplace("details", assertion_result._success ? assertion_result._data : AutomationValue(assertion_result._error._details));
                        failures.emplace_back(std::move(failure));
                    }
                }
                else if (type == "entity_exists")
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
                    else if (field == "scene_revision")
                    {
                        const auto *runtime_scene = _session.RuntimeScene();
                        actual = static_cast<f64>(runtime_scene != nullptr ? runtime_scene->EditRevision() : _session.Status()._scene_revision);
                    }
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
            if (arguments.contains("widget_handles") && !GameplayFields(arguments, {"view_kind", "camera_guid", "width", "height", "widget_handles"}))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown gameplay capture field");
            if (const auto widgets = arguments.find("widget_handles"); widgets != arguments.end())
            {
                if (options._view_kind != ViewCaptureService::EViewKind::kGame || !widgets->second.IsArray() ||
                    widgets->second.AsArray().empty() || widgets->second.AsArray().size() > 128u)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "widget_handles requires game view and 1..128 full widget handles");
                if (_session.IsStepInProgress() || GameplayRuntimeScene(_session) == nullptr)
                    return AutomationResult::Fail("not_ready", "UI capture requires the completed step of the active runtime Scene");
                auto *ui = UI::GameUIService::Get();
                if (ui == nullptr)
                    return AutomationResult::Fail(AutomationErrors::kCaptureNotReady, "Game UI service is unavailable");
                std::set<std::pair<u32, u32>> unique;
                for (const AutomationValue &value: widgets->second.AsArray())
                {
                    if (!value.IsObject() || value.AsObject().size() != 2u || !value.AsObject().contains("index") ||
                        !value.AsObject().contains("generation"))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "each widget handle requires index and generation");
                    const auto &object = value.AsObject();
                    if (!GameplayUnsigned(object.at("index"), 0u, UI::GameUIHandle::kInvalidIndex - 1u) ||
                        !GameplayUnsigned(object.at("generation"), 1u, UINT32_MAX))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "widget handle values must be valid u32 integers");
                    const UI::GameUIHandle handle{static_cast<u32>(object.at("index").AsUInt()),
                                                  static_cast<u32>(object.at("generation").AsUInt())};
                    if (!unique.emplace(handle._index, handle._generation).second)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "duplicate widget handle");
                    if (ui->GetWidget(handle) == nullptr)
                    {
                        auto result = AutomationResult::Fail(AutomationErrors::kCaptureNotReady, "widget handle is stale");
                        result._error._details.emplace("index", AutomationValue(handle._index));
                        result._error._details.emplace("generation", AutomationValue(handle._generation));
                        return result;
                    }
                    options._widget_handles.push_back(handle);
                }
                options._include_ui_metadata = true;
                const std::weak_ptr<void> run_lifetime = _session.RunLifetime();
                const auto *session = &_session;
                const String run_id = session->Status()._run_id;
                const String run_instance = session->Status()._run_instance;
                const u64 step = session->CurrentStep();
                // The run token expires on stop and before session destruction. The callback runs on Main only.
                options._ui_source_valid = [run_lifetime, session, run_id, run_instance, step]()
                {
                    if (run_lifetime.expired())
                        return false;
                    return session->HasActiveRun() && !session->IsStepInProgress() && session->Status()._run_id == run_id &&
                           session->Status()._run_instance == run_instance && session->CurrentStep() == step &&
                           GameplayRuntimeScene(*session) != nullptr;
                };
            }
            options._run_id = _session.Status()._run_id;
            options._run_instance = _session.Status()._run_instance;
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
            {
                RemoveHarnessInput();
                return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, std::move(error));
            }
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
