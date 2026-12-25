#include "Automation/AutomationVfxService.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <initializer_list>
#include <stdexcept>

#include "Assets/AssetRegistry.h"
#include "Assets/VfxAuthoring.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Scene/Components/VfxComponents.h"
#include "Framework/Math/Guid.h"
#include "Scene/Scene.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxSystem.h"
#include "Vfx/VfxParameterAutomation.h"
#include "Vfx/VfxCompositionAutomation.h"
#include "Vfx/VfxGpuTelemetryAutomation.h"


namespace Ailu::Editor
{
    namespace
    {
        AutomationResult CodecFailure(const VfxCodecResult &result)
        {
            AutomationError error = AutomationError::Make(result._error_code.empty() ? "vfx_validation_failed" : result._error_code, result._message);
            AutomationArray diagnostics;
            for (const VfxDiagnostic &diagnostic: result._diagnostics)
            {
                AutomationObject item;
                item.emplace("code", AutomationValue(diagnostic._code));
                item.emplace("path", AutomationValue(diagnostic._path));
                item.emplace("message", AutomationValue(diagnostic._message));
                item.emplace("expected", AutomationValue(diagnostic._expected));
                item.emplace("actual", AutomationValue(diagnostic._actual));
                diagnostics.emplace_back(AutomationValue(std::move(item)));
            }
            error._details.emplace("diagnostics", AutomationValue(std::move(diagnostics)));
            return AutomationResult::Fail(std::move(error));
        }

        AutomationResult AuthoringFailure(const VfxAuthoring::Result &result)
        {
            VfxCodecResult codec;
            codec._error_code = result._code;
            codec._message = result._message;
            codec._diagnostics = result._diagnostics;
            return CodecFailure(codec);
        }
        AutomationResult ReferenceFailure(const String &message)
        {
            const size_t separator = message.find(" must refer to");
            const String path = separator == String::npos ? String{} : message.substr(0u, separator);
            AutomationError error = AutomationError::Make("asset_reference_invalid", message);
            AutomationObject diagnostic;
            diagnostic.emplace("code", AutomationValue("asset_reference_invalid"));
            diagnostic.emplace("path", AutomationValue(path));
            diagnostic.emplace("message", AutomationValue(message));
            diagnostic.emplace("expected", AutomationValue("registered asset of the declared type"));
            diagnostic.emplace("actual", AutomationValue("missing or wrong asset type"));
            error._details.emplace("diagnostics", AutomationValue(AutomationArray{AutomationValue(std::move(diagnostic))}));
            return AutomationResult::Fail(std::move(error));
        }
        AutomationValue JsonValue(StringView json)
        {
            AutomationValue value;
            if (!AutomationJson::Read(json, value)) return AutomationValue{};
            return value;
        }

        std::optional<AssetRecord> FindVfxAsset(const AutomationObject &arguments, String &error)
        {
            const auto guid_it = arguments.find("asset_guid");
            if (guid_it != arguments.end() && guid_it->second.IsString())
            {
                Guid guid(guid_it->second.AsString());
                if (!guid.IsValid())
                {
                    error = "asset_guid must be a valid GUID";
                    return std::nullopt;
                }
                auto asset = AssetSystem::Get().Database().Find(guid);
                if (!asset)
                {
                    error = "VFX asset was not found";
                    return std::nullopt;
                }
                if (asset->_type != VfxAsset::StaticType())
                {
                    error = "asset_guid does not refer to a VFX asset";
                    return std::nullopt;
                }
                return asset;
            }
            const auto path_it = arguments.find("asset_path");
            if (path_it != arguments.end() && path_it->second.IsString())
            {
                auto asset = AssetSystem::Get().Database().Find(path_it->second.AsString());
                if (!asset)
                {
                    error = "VFX asset was not found";
                    return std::nullopt;
                }
                if (asset->_type != VfxAsset::StaticType())
                {
                    error = "asset_path does not refer to a VFX asset";
                    return std::nullopt;
                }
                return asset;
            }
            error = "asset_guid or asset_path is required";
            return std::nullopt;
        }

        bool IsGuidText(StringView text, bool allow_empty)
        {
            if (text.empty()) return allow_empty;
            if (text.size() != 36u) return false;
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const char value = text[index];
                if (index == 8u || index == 13u || index == 18u || index == 23u)
                {
                    if (value != '-') return false;
                }
                else if (!((value >= '0' && value <= '9') || (value >= 'a' && value <= 'f') || (value >= 'A' && value <= 'F')))
                    return false;
            }
            return true;
        }

        bool ReadRuntimeTarget(const AutomationObject &arguments, SceneManagement::Scene *&scene, ECS::Entity &entity, String &error)
        {
            if (Application::Instance() != nullptr && !Application::IsMainThread())
            {
                error = "main_thread_required: VFX playback tools must run on the main thread";
                return false;
            }
            const auto scene_it = arguments.find("scene_guid");
            const auto entity_it = arguments.find("entity_guid");
            if (scene_it == arguments.end() || !scene_it->second.IsString() || entity_it == arguments.end() || !entity_it->second.IsString())
            {
                error = "invalid_argument: scene_guid and entity_guid strings are required";
                return false;
            }
            const String &scene_guid_text = scene_it->second.AsString();
            const String &entity_guid_text = entity_it->second.AsString();
            if (!IsGuidText(scene_guid_text, false) || !IsGuidText(entity_guid_text, false))
            {
                error = "invalid_guid: scene_guid and entity_guid must use 8-4-4-4-12 hexadecimal GUID text";
                return false;
            }
            const Guid scene_guid(scene_guid_text);
            const Guid entity_guid(entity_guid_text);
            if (!scene_guid.IsValid() || scene_guid.IsEmpty() || !entity_guid.IsValid() || entity_guid.IsEmpty())
            {
                error = "invalid_guid: scene_guid and entity_guid must be nonempty valid GUIDs";
                return false;
            }
            try
            {
                scene = SceneManagement::SceneMgr::Get().ActiveScene();
            }
            catch (const std::logic_error &)
            {
                error = "scene_not_open: Scene services are not initialized";
                return false;
            }
            if (scene == nullptr)
            {
                error = "scene_not_open: no active Scene is available";
                return false;
            }
            if (scene->AssetGuid() != scene_guid)
            {
                error = "scene_not_active: scene_guid does not identify the active Scene";
                return false;
            }
            entity = scene->FindEntity(entity_guid);
            if (entity == ECS::kInvalidEntity || !scene->IsValidEntity(entity))
            {
                error = "entity_not_found: entity_guid is not alive in the active Scene";
                return false;
            }
            if (!scene->GetRegister().HasComponent<ECS::VfxComponent>(entity))
            {
                error = "vfx_component_missing: entity has no VFX component";
                return false;
            }
            return true;
        }

        String PlaybackStateName(EVfxInstanceState state)
        {
            switch (state)
            {
                case EVfxInstanceState::kStopped:
                    return "stopped";
                case EVfxInstanceState::kPlaying:
                    return "playing";
                case EVfxInstanceState::kPaused:
                    return "paused";
                case EVfxInstanceState::kDraining:
                    return "draining";
                case EVfxInstanceState::kFinished:
                    return "finished";
                default:
                    return "unknown";
            }
        }

        AutomationValue LegacyRuntimeSnapshotValue(const ECS::VfxRuntimeSnapshot &snapshot)
        {
            const bool counts_available = !snapshot._gpu_backend || snapshot._gpu_counts_available;
            const auto count = [&](auto value) { return counts_available ? AutomationValue(value) : AutomationValue(nullptr); };
            AutomationArray emitters;
            for (const ECS::VfxEmitterRuntimeStats &emitter: snapshot._emitters)
                emitters.emplace_back(AutomationValue(AutomationObject{{"emitter_id", AutomationValue(emitter._emitter_id.ToString())},
                                                                       {"alive", count(emitter._alive)},
                                                                       {"capacity", AutomationValue(emitter._capacity)},
                                                                       {"peak_alive", count(emitter._peak_alive)},
                                                                       {"spawned", count(emitter._spawned)},
                                                                       {"died", count(emitter._died)},
                                                                       {"dropped_spawn", count(emitter._dropped_spawn)},
                                                                       {"allocated_bytes", count(emitter._allocated_bytes)},
                                                                       {"emission_elapsed", AutomationValue(emitter._emission_elapsed)},
                                                                       {"emitting", AutomationValue(emitter._emitting)}}));
            const VfxSimulationDiagnostics &diagnostics = snapshot._diagnostics;
            return AutomationValue(AutomationObject{{"source", AutomationValue(snapshot._gpu_backend ? "gpu" : "cpu")}, {"counts_available", AutomationValue(counts_available)},
                                                    {"count_scope", AutomationValue("cumulative_instance")},
                                                    {"step_count", AutomationValue(diagnostics._steps)},
                                                    {"spawn_requested", count(diagnostics._spawned + diagnostics._dropped_spawn)},
                                                    {"allocated_capacity_bytes", count(diagnostics._allocated_bytes)},
                                                    {"used_payload_bytes",
                                                     count(static_cast<u64>(diagnostics._alive) * diagnostics._particle_stride)},
                                                    {"cpu_sim_time", AutomationValue{}},
                                                    {"cpu_sort_time", AutomationValue{}},
                                                    {"gpu_render_time", AutomationValue{}},
                                                    {"render_frame", AutomationValue{}},
                                                    {"available", AutomationValue(snapshot._available)},
                                                    {"component_enabled", AutomationValue(snapshot._component_enabled)},
                                                    {"error_code", AutomationValue(snapshot._error_code)},
                                                    {"error_message", AutomationValue(snapshot._error_message)},
                                                    {"state", AutomationValue(PlaybackStateName(snapshot._state))},
                                                    {"simulation_time", AutomationValue(snapshot._simulation_time)},
                                                    {"tick", AutomationValue(diagnostics._tick)},
                                                    {"asset_guid", AutomationValue(snapshot._asset_guid.ToString())},
                                                    {"asset_revision", AutomationValue(snapshot._asset_revision)},
                                                    {"snapshot_revision", AutomationValue(snapshot._snapshot_revision)},
                                                    {"playback_speed", AutomationValue(snapshot._playback_speed)},
                                                    {"alive", count(diagnostics._alive)},
                                                    {"spawned", count(diagnostics._spawned)},
                                                    {"died", count(diagnostics._died)},
                                                    {"dropped_spawn", count(diagnostics._dropped_spawn)},
                                                    {"peak_alive", count(diagnostics._peak_alive)},
                                                    {"allocated_bytes", count(diagnostics._allocated_bytes)},
                                                    {"particle_stride", count(diagnostics._particle_stride)},
                    {"trail_points", count(diagnostics._trail_points)},
                    {"trail_capacity", count(diagnostics._trail_capacity)},
                    {"trail_allocated_bytes", count(diagnostics._trail_allocated_bytes)},
                    {"trail_dropped_points", count(diagnostics._trail_dropped_points)},
                                                    {"invalid_particles", count(diagnostics._invalid_particles)},
                                                    {"invalid_inputs", AutomationValue(diagnostics._invalid_inputs)},
                                                    {"budget_dropped_steps", AutomationValue(diagnostics._budget_dropped_steps)},
                                                    {"dropped_time", AutomationValue(diagnostics._dropped_time)},
                                                    {"last_error_code", AutomationValue(diagnostics._last_error_code)},
                                                    {"last_error_path", AutomationValue(diagnostics._last_error_path)},
                                                    {"emitters", AutomationValue(std::move(emitters))},
                                                    {"parameters", VfxParameterValues(snapshot._parameters)},
                                                    {"parameter_scope", AutomationValue("ephemeral_instance_step_boundary")}});
        }

        AutomationValue RuntimeSnapshotValue(const ECS::VfxRuntimeSnapshot &snapshot)
        {
            auto value = LegacyRuntimeSnapshotValue(snapshot);
            if (snapshot._gpu_backend)
                AppendVfxGpuTelemetry(value.Object(), snapshot);
            else
                AppendVfxCompositionFields(value.Object(), snapshot);
            return value;
        }
        bool ReadRuntimeSnapshot(SceneManagement::Scene &scene, ECS::Entity entity, ECS::VfxRuntimeSnapshot &snapshot, String &error)
        {
            const ECS::VfxSystem *system = scene.GetRegister().GetSystem<ECS::VfxSystem>();
            if (system == nullptr)
            {
                error = "vfx_system_unavailable: the active Scene has no VFX system";
                return false;
            }
            return system->Inspect(scene.GetRegister(), entity, snapshot, error);
        }

        AutomationResult RuntimeError(StringView message)
        {
            const size_t separator = message.find(": ");
            const String code = separator == StringView::npos ? String(message) : String(message.substr(0u, separator));
            const String detail = separator == StringView::npos ? String(message) : String(message.substr(separator + 2u));
            return AutomationResult::Fail(code, detail);
        }

        bool HasOnlyFields(const AutomationObject &arguments, std::initializer_list<StringView> allowed, String &unknown)
        {
            for (const auto &[key, value]: arguments)
            {
                (void) value;
                const StringView key_view(key);
                if (std::find(allowed.begin(), allowed.end(), key_view) == allowed.end())
                {
                    unknown = key;
                    return false;
                }
            }
            return true;
        }

        void RegisterVfxComponentDescriptor()
        {
            const String stable_type(ECS::VfxComponent::StaticTypeName());
            auto &registry = ComponentDescriptorRegistry::Get();
            if (registry.Find(stable_type) != nullptr) return;

            ComponentDescriptor descriptor;
            descriptor._stable_type = stable_type;
            descriptor._display_name = "VFX";
            auto add_field =
                    [&descriptor](String path, String display_name, EAutomationValueType value_type, ComponentFieldReader reader, ComponentFieldWriter writer)
            {
                ComponentFieldDesc field;
                field._path = path;
                field._display_name = display_name;
                field._value_type = value_type;
                field._category = "VFX";
                descriptor._fields.push_back(std::move(field));
                descriptor._readers.emplace(std::move(path), std::move(reader));
                if (writer != nullptr) descriptor._writers.emplace(descriptor._fields.back()._path, std::move(writer));
            };
            add_field(
                    "_asset_guid", "Registered VFX Asset GUID (empty clears)", EAutomationValueType::kGuid,
                    [](const void *instance) { return ToAutomationValue(static_cast<const ECS::VfxComponent *>(instance)->_asset_guid); },
                    [](void *instance, const AutomationValue &value)
                    {
                        if (!value.IsString()) return false;
                        const String &guid_text = value.AsString();
                        if (!IsGuidText(guid_text, true)) return false;
                        Guid guid(guid_text);
                        if (!guid.IsEmpty())
                        {
                            AssetSystem *resource_manager = AssetSystem::TryGet();
                            const auto asset = resource_manager ? resource_manager->Database().Find(guid) : std::optional<AssetRecord>{};
                            if (!guid.IsValid() || !asset || asset->_type != VfxAsset::StaticType())
                                return false;
                        }
                        static_cast<ECS::VfxComponent *>(instance)->_asset_guid = std::move(guid);
                        return true;
                    });
            add_field(
                    "_seed_override", "Seed Override", EAutomationValueType::kInteger,
                    [](const void *instance) { return AutomationValue(static_cast<const ECS::VfxComponent *>(instance)->_seed_override); },
                    [](void *instance, const AutomationValue &value)
                    {
                        if (const auto *unsigned_value = std::get_if<u64>(&value.StorageRef()))
                        {
                            static_cast<ECS::VfxComponent *>(instance)->_seed_override = *unsigned_value;
                            return true;
                        }
                        const auto *signed_value = std::get_if<i64>(&value.StorageRef());
                        if (signed_value == nullptr || *signed_value < 0) return false;
                        static_cast<ECS::VfxComponent *>(instance)->_seed_override = static_cast<u64>(*signed_value);
                        return true;
                    });
            add_field(
                    "_has_seed_override", "Use Seed Override", EAutomationValueType::kBool,
                    [](const void *instance) { return AutomationValue(static_cast<const ECS::VfxComponent *>(instance)->_has_seed_override); },
                    [](void *instance, const AutomationValue &value)
                    {
                        if (!value.IsBool()) return false;
                        static_cast<ECS::VfxComponent *>(instance)->_has_seed_override = value.AsBool();
                        return true;
                    });
            add_field(
                    "_play_on_awake", "Play On Awake", EAutomationValueType::kBool,
                    [](const void *instance) { return AutomationValue(static_cast<const ECS::VfxComponent *>(instance)->_play_on_awake); },
                    [](void *instance, const AutomationValue &value)
                    {
                        if (!value.IsBool()) return false;
                        static_cast<ECS::VfxComponent *>(instance)->_play_on_awake = value.AsBool();
                        return true;
                    });
            add_field(
                    "_playback_speed", "Playback Speed", EAutomationValueType::kFloat,
                    [](const void *instance) { return AutomationValue(static_cast<const ECS::VfxComponent *>(instance)->_playback_speed); },
                    [](void *instance, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()) || value.AsFloat() < 0.0 || value.AsFloat() > 64.0) return false;
                        const f32 speed = static_cast<f32>(value.AsFloat());
                        if (!std::isfinite(speed)) return false;
                        static_cast<ECS::VfxComponent *>(instance)->_playback_speed = speed;
                        return true;
                    });
            add_field(
                    "_auto_destroy", "Auto Destroy", EAutomationValueType::kBool,
                    [](const void *instance) { return AutomationValue(static_cast<const ECS::VfxComponent *>(instance)->_auto_destroy); },
                    [](void *instance, const AutomationValue &value)
                    {
                        if (!value.IsBool()) return false;
                        static_cast<ECS::VfxComponent *>(instance)->_auto_destroy = value.AsBool();
                        return true;
                    });
            add_field(
                    "_visible", "Visible", EAutomationValueType::kBool,
                    [](const void *instance) { return AutomationValue(static_cast<const ECS::VfxComponent *>(instance)->_visible); },
                    [](void *instance, const AutomationValue &value)
                    {
                        if (!value.IsBool()) return false;
                        static_cast<ECS::VfxComponent *>(instance)->_visible = value.AsBool();
                        return true;
                    });
            registry.Register(std::move(descriptor));
        }
    }// namespace

    void AutomationVfxService::Register(EditorAutomationRegistry &registry, AutomationHandler preview_inspector)
    {
        RegisterVfxComponentDescriptor();
        {
            AutomationMethodDesc desc;
            desc._name = "vfx.describe";
            desc._description = "Describe canonical VFX authoring fields, patch grammar, limits and executable capabilities.";
            desc._permission = EAutomationPermission::kReadOnly;
            AutomationParamDesc &stage = desc._input_schema.AddParam("stage", "Filter canonical fields by simulation stage.", EAutomationValueType::kString);
            stage._enum_values = {"spawn", "initialize", "update", "output", "composition"};
            AutomationParamDesc &module = desc._input_schema.AddParam("module", "Filter canonical fields by module.", EAutomationValueType::kString);
            module._enum_values = {"backend", "bounds", "rate",
                                   "bursts",
                                   "start_delay",
                                   "duration",
                                   "loop",
                                   "shape",
                                   "lifetime",
                                   "speed",
                                   "size",
                                   "rotation",
                                   "color",
                                   "direction",
                                   "gravity",
                                   "acceleration",
                                   "drag",
                                   "angular_velocity_degrees", "wind_strength", "collision_plane",
                                   "size_over_lifetime",
                                   "color_over_lifetime",
                                   "renderer", "medium_fog", "events", "parameters"};
            AutomationParamDesc &type =
                    desc._input_schema.AddParam("type", "Filter canonical fields by value or renderer type.", EAutomationValueType::kString);
            type._enum_values = {"cpu", "gpu",      "point", "sphere", "box",    "cone",  "circle",  "billboard", "stretched_billboard",
                                 "flipbook", "mesh",  "trail",  "scalar", "curve", "gradient"};
            registry.Register("vfx.describe", std::move(desc), HandleDescribe);
        }
        {
            AutomationMethodDesc desc;
            desc._name = "vfx.validate";
            desc._description = "Validate and normalize a VFX effect description without changing project state.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("vfx", "Canonical VFX description object for a new draft.", EAutomationValueType::kObject);
            desc._input_schema.AddParam("asset_guid", "Existing VFX asset GUID for patch validation.", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("expected_revision", "Expected editor asset revision for patch validation.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("expected_snapshot_revision", "Expected published snapshot revision for patch validation.",
                                        EAutomationValueType::kInteger);
            desc._input_schema.AddParam("operations", "Patch operations to validate without applying; grammar: vfx.describe.patch_operations and patch_usage.",
                                        EAutomationValueType::kObject, false, true);
            registry.Register("vfx.validate", std::move(desc), HandleValidate);
        }
        {
            AutomationMethodDesc desc;
            desc._name = "vfx.patch";
            desc._description = "Apply an atomic, revision-checked, undoable VFX asset patch.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("asset_guid", "Persistent VFX asset GUID.", EAutomationValueType::kGuid, true);
            desc._input_schema.AddParam("expected_revision", "Expected editor asset revision.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("expected_snapshot_revision", "Expected published asset snapshot revision.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("operations", "Atomic VFX patch operations; grammar: vfx.describe.patch_operations and patch_usage.",
                                        EAutomationValueType::kObject, true, true);
            registry.Register("vfx.patch", std::move(desc), HandlePatch);
        }
        {
            AutomationMethodDesc desc;
            desc._name = "vfx.control";
            desc._description = "Control playback for one VFX component in the identified active Scene.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._run_mode = EAutomationRunMode::kAny;
            desc._input_schema.AddParam("scene_guid", "Persistent GUID of the active Scene asset.", EAutomationValueType::kGuid, true);
            desc._input_schema.AddParam("entity_guid", "Persistent GUID of an entity with a VFX component.", EAutomationValueType::kGuid, true);
            AutomationParamDesc &action =
                    desc._input_schema.AddParam("action",
                            "play, pause, resume, restart, stop, stop_clear, trigger, set_speed, set_parameter or clear_parameter.",
                            EAutomationValueType::kEnum, true);
            action._enum_values = {"play", "pause", "resume", "restart", "stop", "stop_clear", "trigger", "set_speed", "set_parameter", "clear_parameter"};
            desc._input_schema.AddParam("playback_speed", "Finite playback multiplier in [0,64]; required only for set_speed.", EAutomationValueType::kFloat)
                    .SetRange(0.0, 64.0);
            desc._input_schema.AddParam("event_id", "Stable gameplay event GUID; trigger only, dispatched at the next simulation step.",
                                        EAutomationValueType::kGuid);
            desc._input_schema.AddParam("parameter_id", "Stable public parameter GUID; set/clear only. Overrides are ephemeral to this instance.",
                                        EAutomationValueType::kGuid);
            desc._input_schema.AddParam("value", "Typed value (number/vector3/linear RGBA/bool), validated against asset definition; set_parameter only.",
                                        EAutomationValueType::kAny);
            registry.Register("vfx.control", std::move(desc), HandleControl);
        }
        {
            AutomationMethodDesc desc;
            desc._name = "vfx.inspect_runtime";
            desc._description = "Inspect VFX playback state and per-emitter CPU or completed GPU diagnostics for one component or an independent preview session.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._run_mode = EAutomationRunMode::kAny;
            desc._input_schema.AddParam("scene_guid", "Persistent GUID of the active Scene asset.", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("entity_guid", "Persistent GUID of an entity with a VFX component.", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("session_id", "Independent VFX preview session; excludes scene/entity targets.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("instance_serial", "Preview observation node: 0=root, positive child serial from children[].",
                                        EAutomationValueType::kInteger);
            registry.Register("vfx.inspect_runtime", std::move(desc),
                              [preview_inspector = std::move(preview_inspector)](EditorAutomationContext &context, const AutomationObject &arguments)
                              {
                                  if (arguments.contains("session_id"))
                                  {
                                      if (!preview_inspector)
                                          return AutomationResult::Fail("preview_unavailable", "Independent preview services are not initialized");
                                      return preview_inspector(context, arguments);
                                  }
                                  return HandleInspectRuntime(context, arguments);
                              });
        }
    }

    AutomationResult AutomationVfxService::Create(EditorAutomationContext &, const AutomationObject &arguments)
    {
        for (const auto &[key, value]: arguments)
        {
            (void) value;
            if (key != "kind" && key != "asset_path" && key != "vfx")
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown VFX asset.create field: " + key);
        }
        const auto kind_it = arguments.find("kind");
        if (kind_it == arguments.end() || !kind_it->second.IsString() || kind_it->second.AsString() != "vfx")
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "kind must be vfx");
        const auto path_it = arguments.find("asset_path");
        const auto vfx_it = arguments.find("vfx");
        if (path_it == arguments.end() || !path_it->second.IsString() || (vfx_it != arguments.end() && !vfx_it->second.IsObject()))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_path is required; vfx must be an object when provided");
        VfxEffectDesc description;
        if (vfx_it == arguments.end())
        {
            const auto default_asset = AssetSystem::Get().LoadSnapshot<VfxAsset>(VfxAsset::kDefaultTemplatePath);
            if (default_asset == nullptr)
                return AutomationResult::Fail("vfx_template_missing", "Default particle template could not be loaded");
            description = default_asset->GetDescription();
        }
        else
        {
            const String body = AutomationJson::Write(vfx_it->second);
            VfxCodecResult codec;
            if (!DecodeVfxEffect(body, description, &codec))
                return CodecFailure(codec);
        }
        String reference_error;
        if (!VfxAuthoring::ValidateResourceReferences(description, reference_error)) return ReferenceFailure(reference_error);
        String uri;
        Path system_path;
        String path_error;
        if (!AssetSystem::Get().Authoring().ResolveWritablePath(path_it->second.AsString(), uri, system_path, path_error) || !uri.starts_with("project://") ||
            !uri.ends_with(".alasset"))
            return AutomationResult::Fail("vfx_path_invalid", "expected a writable project://*.alasset path: " + path_error);
        auto asset = MakeRef<VfxAsset>(PathUtils::ToUtf8(system_path.stem()));
        asset->SetDescription(std::move(description));
        const AssetOperationResult create = AssetSystem::Get().Authoring().CreateAndSave(uri, std::static_pointer_cast<Object>(asset));
        if (!create._success) return AutomationResult::Fail(create._code, create._message);
        return Inspect(create._guid);
    }

    AutomationResult AutomationVfxService::Inspect(const Guid &guid, bool load_if_missing)
    {
        const auto asset = AssetSystem::Get().Database().Find(guid);
        if (!asset || asset->_type != VfxAsset::StaticType())
            return AutomationResult::Fail(AutomationErrors::kInvalidType, "asset is not a VFX asset");
        const auto handle = AssetSystem::Get().GetHandle<VfxAsset>(asset->_guid);
        auto vfx = handle.ResolveMutableSnapshot();
        if (vfx == nullptr && load_if_missing)
            vfx = AssetSystem::Get().LoadSnapshot<VfxAsset>(asset->_guid);
        if (vfx == nullptr) return AutomationResult::Fail(AutomationErrors::kInvalidType, "VFX asset object is unavailable");
        AutomationObject result;
        result.emplace("asset_guid", AutomationValue(asset->_guid.ToString()));
        result.emplace("asset_path", AutomationValue(asset->_uri));
        result.emplace("path", AutomationValue(asset->_uri));
        result.emplace("name", AutomationValue(vfx->Name()));
        result.emplace("type", AutomationValue(NormalizeTypeName(asset->_type->FullName())));
        result.emplace("revision", AutomationValue(AssetSystem::Get().Authoring().EditState(asset->_guid)._revision));
        result.emplace("snapshot_revision", AutomationValue(handle.GetRevision()));
        result.emplace("vfx", JsonValue(EncodeVfxEffect(vfx->GetDescription())));
        const AutomationValue schema = JsonValue(DescribeVfxSchema());
        if (schema.IsObject())
        {
            const AutomationObject &metadata = schema.AsObject();
            for (StringView field: {"supported_backends", "authorable_renderers", "executable_renderers", "gpu_m3"})
            {
                const auto capability = metadata.find(String(field));
                if (capability != metadata.end()) result.emplace(String(field), capability->second);
            }
        }
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }

    AutomationResult AutomationVfxService::HandleDescribe(EditorAutomationContext &context, const AutomationObject &arguments)
    {
        for (const auto &[key, value]: arguments)
        {
            (void) value;
            if (key != "stage" && key != "module" && key != "type")
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown VFX schema filter: " + key);
        }
        const auto stage_it = arguments.find("stage");
        const auto module_it = arguments.find("module");
        const auto type_it = arguments.find("type");
        if ((stage_it != arguments.end() && (!stage_it->second.IsString() || module_it != arguments.end() || type_it != arguments.end())) ||
            (module_it != arguments.end() && (!module_it->second.IsString() || stage_it != arguments.end() || type_it != arguments.end())) ||
            (type_it != arguments.end() && (!type_it->second.IsString() || stage_it != arguments.end() || module_it != arguments.end())))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "provide at most one valid stage, module or type filter");
        const Vector<String> spawn{"backend", "bounds", "rate", "bursts", "start_delay", "duration", "loop"};
        const Vector<String> initialize{"shape", "lifetime", "speed", "size", "rotation", "color", "direction"};
        const Vector<String> update{"gravity", "acceleration", "drag", "angular_velocity_degrees", "wind_strength", "collision_plane", "size_over_lifetime", "color_over_lifetime"};
        const Vector<String> output{"renderer", "medium_fog"};
        const Vector<String> composition{"events", "parameters"};
        String filter_stage;
        Vector<String> filtered_fields;
        if (stage_it != arguments.end())
        {
            filter_stage = stage_it->second.AsString();
            if (filter_stage == "spawn") filtered_fields = spawn;
            else if (filter_stage == "initialize")
                filtered_fields = initialize;
            else if (filter_stage == "update")
                filtered_fields = update;
            else if (filter_stage == "composition")
                filtered_fields = composition;
            else
                filtered_fields = output;
        }
        else if (module_it != arguments.end())
        {
            const String module = module_it->second.AsString();
            const Vector<std::pair<String, Vector<String>>> stages{
                    {"spawn", spawn}, {"initialize", initialize}, {"update", update}, {"output", output}, {"composition", composition}};
            for (const auto &[stage_name, modules]: stages)
                if (std::find(modules.begin(), modules.end(), module) != modules.end())
                {
                    filter_stage = stage_name;
                    filtered_fields.push_back(module);
                    break;
                }
            if (filter_stage.empty()) return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown VFX module filter");
        }
        else if (type_it != arguments.end())
        {
            const String type_name = type_it->second.AsString();
            if (type_name == "cpu" || type_name == "gpu")
            {
                filter_stage = "spawn";
                filtered_fields = {"backend"};
            }
            else if (type_name == "point" || type_name == "sphere" || type_name == "box" || type_name == "cone" || type_name == "circle")
            {
                filter_stage = "initialize";
                filtered_fields = {"shape.type"};
            }
            else if (type_name == "billboard" || type_name == "stretched_billboard" || type_name == "flipbook" || type_name == "mesh" || type_name == "trail")
            {
                filter_stage = "output";
                filtered_fields = {"renderer.type"};
            }
            else if (type_name == "scalar")
            {
                filter_stage = "initialize";
                filtered_fields = {"lifetime", "speed", "size", "rotation"};
            }
            else if (type_name == "curve")
            {
                filter_stage = "update";
                filtered_fields = {"size_over_lifetime"};
            }
            else
            {
                filter_stage = "update";
                filtered_fields = {"color_over_lifetime"};
            }
        }
        AutomationObject result;
        const AutomationValue schema_value = JsonValue(DescribeVfxSchema());
        result.emplace("schema", schema_value);
        const AutomationObject patch = VfxAuthoring::DescribePatchOperations();
        result.emplace("patch_operations", patch.at("operations"));
        result.emplace("patch_usage", patch.at("usage"));
        AutomationArray templates;
        for (const String &name : VfxAuthoring::TemplateNames())
        {
            VfxEffectDesc description;
            VfxAuthoring::CreateTemplate(name, description);
            templates.emplace_back(AutomationValue(AutomationObject{{"name", AutomationValue(name)},
                                                                     {"vfx", JsonValue(EncodeVfxEffect(description))}}));
        }
        result.emplace("templates", AutomationValue(std::move(templates)));
        result.emplace("template_usage", AutomationValue("Pass a templates[].vfx body to asset.create(kind=vfx); each describe call creates fresh IDs."));

        AutomationObject capabilities{{"cross_domain_transactions", AutomationValue(false)},
                                      {"preview_tools_available", AutomationValue(context._registry != nullptr && context._registry->Contains("vfx.preview"))},
                                      {"capture_tools_available", AutomationValue(context._registry != nullptr && context._registry->Contains("vfx.capture"))},
                                      {"sample_tools_available", AutomationValue(context._registry != nullptr && context._registry->Contains("vfx.sample"))}};
        if (schema_value.IsObject())
        {
            const AutomationObject &metadata = schema_value.AsObject();
            for (StringView field: {"supported_backends", "authorable_renderers", "executable_renderers", "gpu_m3"})
            {
                const auto capability = metadata.find(String(field));
                if (capability != metadata.end()) capabilities.emplace(String(field), capability->second);
            }
        }
        capabilities.emplace("capture_required_permissions",
                             AutomationValue(AutomationArray{AutomationValue("safe_write"), AutomationValue("external_effect")}));
        result.emplace("capabilities", AutomationValue(std::move(capabilities)));
        AutomationArray selected;
        for (const String &field: filtered_fields) selected.emplace_back(AutomationValue(field));
        result.emplace("filtered_fields", AutomationValue(std::move(selected)));
        if (!filter_stage.empty()) result.emplace("stage", AutomationValue(filter_stage));
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }
    AutomationResult AutomationVfxService::HandleValidate(EditorAutomationContext &, const AutomationObject &arguments)
    {
        const auto operations_it = arguments.find("operations");
        if (operations_it != arguments.end())
        {
            for (const auto &[key, value]: arguments)
            {
                (void) value;
                if (key != "asset_guid" && key != "asset_path" && key != "expected_revision" && key != "expected_snapshot_revision" && key != "operations")
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown VFX patch validation field: " + key);
            }
            String error;
            auto asset = FindVfxAsset(arguments, error);
            if (!asset) return AutomationResult::Fail(AutomationErrors::kAssetNotFound, error);
            const auto edit_it = arguments.find("expected_revision");
            const auto snapshot_it = arguments.find("expected_snapshot_revision");
            if (edit_it == arguments.end() || !edit_it->second.IsInt() || edit_it->second.AsInt() < 0 || snapshot_it == arguments.end() ||
                !snapshot_it->second.IsInt() || snapshot_it->second.AsInt() < 0 || !operations_it->second.IsArray())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                              "patch validation requires expected_revision, expected_snapshot_revision and operations array");
            const Guid asset_guid = asset->_guid;
            const u64 expected_revision = edit_it->second.AsUInt();
            const u64 expected_snapshot_revision = snapshot_it->second.AsUInt();
            const auto handle = AssetSystem::Get().GetHandle<Object>(asset_guid);
            if (AssetSystem::Get().Authoring().EditState(asset->_guid)._revision != expected_revision || handle.GetRevision() != expected_snapshot_revision)
                return AutomationResult::Fail("asset_revision_conflict", "VFX asset revisions do not match the validation request");
            VfxEffectDesc source;
            if (!VfxAuthoring::ReadDescription(asset->_guid, source, error)) return AutomationResult::Fail("vfx_asset_invalid", error);
            const VfxAuthoring::Result patched = VfxAuthoring::ApplyPatch(source, operations_it->second.AsArray());
            if (!patched._success) return AuthoringFailure(patched);
            VfxEffectDesc description;
            VfxCodecResult codec;
            if (!DecodeVfxEffect(patched._normalized_json, description, &codec)) return CodecFailure(codec);
            if (!VfxAuthoring::ValidateResourceReferences(description, error, asset_guid)) return ReferenceFailure(error);
            AutomationObject result;
            result.emplace("valid", AutomationValue(true));
            result.emplace("vfx", JsonValue(patched._normalized_json));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        if (arguments.size() != 1u) return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "draft validation accepts only the vfx field");
        const auto vfx_it = arguments.find("vfx");
        if (vfx_it == arguments.end() || !vfx_it->second.IsObject())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "vfx object is required");
        const String json = AutomationJson::Write(vfx_it->second);
        VfxEffectDesc description;
        VfxCodecResult codec;
        if (!DecodeVfxEffect(json, description, &codec)) return CodecFailure(codec);
        String error;
        if (!VfxAuthoring::ValidateResourceReferences(description, error)) return ReferenceFailure(error);
        AutomationObject result;
        result.emplace("valid", AutomationValue(true));
        result.emplace("vfx", JsonValue(EncodeVfxEffect(description)));
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }
    AutomationResult AutomationVfxService::HandlePatch(EditorAutomationContext &, const AutomationObject &arguments)
    {
        for (const auto &[key, value]: arguments)
        {
            (void) value;
            if (key != "asset_guid" && key != "expected_revision" && key != "expected_snapshot_revision" && key != "operations")
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown VFX patch field: " + key);
        }
        String error;
        auto asset = FindVfxAsset(arguments, error);
        if (!asset) return AutomationResult::Fail(AutomationErrors::kAssetNotFound, error);
        const Guid asset_guid = asset->_guid;
        const auto expected_it = arguments.find("expected_revision");
        const auto expected_snapshot_it = arguments.find("expected_snapshot_revision");
        const auto operations_it = arguments.find("operations");
        if (expected_it == arguments.end() || !expected_it->second.IsInt() || expected_it->second.AsInt() < 0 || expected_snapshot_it == arguments.end() ||
            !expected_snapshot_it->second.IsInt() || expected_snapshot_it->second.AsInt() < 0 || operations_it == arguments.end() ||
            !operations_it->second.IsArray())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                          "expected_revision, expected_snapshot_revision and operations array are required");
        const u64 expected_revision = expected_it->second.AsUInt();
        const u64 expected_snapshot_revision = expected_snapshot_it->second.AsUInt();
        const auto handle = AssetSystem::Get().GetHandle<Object>(asset_guid);
        if (AssetSystem::Get().Authoring().EditState(asset->_guid)._revision != expected_revision || handle.GetRevision() != expected_snapshot_revision)
            return AutomationResult::Fail("asset_revision_conflict", "VFX asset revisions do not match");
        VfxEffectDesc before;
        if (!VfxAuthoring::ReadDescription(asset->_guid, before, error)) return AutomationResult::Fail("vfx_asset_invalid", error);
        const VfxAuthoring::Result patched = VfxAuthoring::ApplyPatch(before, operations_it->second.AsArray());
        if (!patched._success) return AuthoringFailure(patched);
        const VfxAuthoring::Result committed = VfxAuthoring::CommitPatch(asset->_guid, patched._normalized_json, expected_revision, expected_snapshot_revision);
        if (!committed._success) return AutomationResult::Fail(committed._code, committed._message);
        const auto updated = AssetSystem::Get().Database().Find(asset_guid);
        if (!updated)
        {
            AutomationObject result;
            result.emplace("asset_guid", AutomationValue(asset_guid.ToString()));
            result.emplace("committed", AutomationValue(true));
            result.emplace("asset_removed_after_publication", AutomationValue(true));
            result.emplace("revision", AutomationValue(committed._new_revision));
            result.emplace("snapshot_revision", AutomationValue(committed._new_snapshot_revision));
            result.emplace("normalized_values", JsonValue(committed._normalized_json));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }
        AutomationResult inspected = Inspect(updated ? updated->_guid : Guid::EmptyGuid());
        if (!inspected._success || !inspected._data.IsObject()) return inspected;
        AutomationObject response = inspected._data.AsObject();
        response.emplace("new_revision", AutomationValue(committed._new_revision));
        response.emplace("new_snapshot_revision", AutomationValue(committed._new_snapshot_revision));
        response.emplace("normalized_values", JsonValue(committed._normalized_json));
        AutomationArray changed_paths;
        for (const String &path: patched._changed_paths) changed_paths.emplace_back(AutomationValue(path));
        response.emplace("changed_paths", AutomationValue(std::move(changed_paths)));
        return AutomationResult::Ok(AutomationValue(std::move(response)));
    }

    AutomationResult AutomationVfxService::HandleControl(EditorAutomationContext &, const AutomationObject &arguments)
    {
        String unknown;
        if (!HasOnlyFields(arguments, {"scene_guid", "entity_guid", "action", "playback_speed", "parameter_id", "value", "event_id"}, unknown))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown vfx.control field: " + unknown);
        SceneManagement::Scene *scene = nullptr;
        ECS::Entity entity = ECS::kInvalidEntity;
        String error;
        if (!ReadRuntimeTarget(arguments, scene, entity, error)) return RuntimeError(error);
        const auto action_it = arguments.find("action");
        if (action_it == arguments.end() || !action_it->second.IsString())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "action is required");
        const String action = action_it->second.AsString();
        ECS::VfxSystem *system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (system == nullptr) return AutomationResult::Fail("vfx_system_unavailable", "the active Scene has no VFX system");
        bool succeeded = false;
        if (action == "trigger")
        {
            if (!HasOnlyFields(arguments, {"scene_guid", "entity_guid", "action", "event_id"}, unknown) ||
                !arguments.contains("event_id") || !arguments.at("event_id").IsString() ||
                !IsGuidText(arguments.at("event_id").AsString(), false))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "trigger requires only a nonempty gameplay event_id");
            succeeded = system->Trigger(scene->GetRegister(), entity, Guid(arguments.at("event_id").AsString()), error);
        }
        else if (arguments.contains("event_id"))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "event_id requires action=trigger");
        else if (action == "set_parameter" || action == "clear_parameter")
        {
            if (arguments.contains("playback_speed") || !arguments.contains("parameter_id") || !arguments.at("parameter_id").IsString() ||
                !IsGuidText(arguments.at("parameter_id").AsString(), false) ||
                (action == "set_parameter" ? !arguments.contains("value") : arguments.contains("value")))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "parameter control requires parameter_id and a value only for set_parameter");
            const Guid parameter_id(arguments.at("parameter_id").AsString());
            if (action == "clear_parameter")
                succeeded = system->ClearParameter(scene->GetRegister(), entity, parameter_id, error);
            else
            {
                const auto *component = scene->GetRegister().GetComponent<ECS::VfxComponent>(entity);
                const auto asset = component ? AssetSystem::Get().GetHandle<VfxAsset>(component->_asset_guid).Resolve() : nullptr;
                if (!asset)
                    return AutomationResult::Fail("asset_pending", "play the VFX component before setting an instance parameter");
                const auto &parameters = asset->GetDescription()._parameters;
                const auto found = std::find_if(parameters.begin(), parameters.end(), [&](const auto &parameter) { return parameter._id == parameter_id; });
                if (found == parameters.end())
                    return AutomationResult::Fail("parameter_not_found", "parameter_id is not defined by this VFX asset");
                VfxParameterValue value;
                VfxCodecResult validation;
                if (!DecodeVfxParameterValue(AutomationJson::Write(arguments.at("value")), *found, value, &validation))
                    return CodecFailure(validation);
                succeeded = system->SetParameter(scene->GetRegister(), entity, parameter_id, value, error);
            }
        }
        else if (arguments.contains("parameter_id") || arguments.contains("value"))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "parameter_id/value require set_parameter or clear_parameter");
        else if (action == "set_speed")
        {
            const auto speed_it = arguments.find("playback_speed");
            if (speed_it == arguments.end() || !speed_it->second.IsNumber() || !std::isfinite(speed_it->second.AsFloat()) || speed_it->second.AsFloat() < 0.0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "set_speed requires a finite playback_speed in [0,64]");
            const f32 speed = static_cast<f32>(speed_it->second.AsFloat());
            if (!std::isfinite(speed)) return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "playback_speed is outside the supported range");
            succeeded = system->SetPlaybackSpeed(scene->GetRegister(), entity, speed, error);
        }
        else
        {
            if (arguments.contains("playback_speed"))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "playback_speed is only valid with action=set_speed");
            ECS::EVfxPlaybackAction runtime_action;
            if (action == "play") runtime_action = ECS::EVfxPlaybackAction::kPlay;
            else if (action == "pause")
                runtime_action = ECS::EVfxPlaybackAction::kPause;
            else if (action == "resume")
                runtime_action = ECS::EVfxPlaybackAction::kResume;
            else if (action == "restart")
                runtime_action = ECS::EVfxPlaybackAction::kRestart;
            else if (action == "stop")
                runtime_action = ECS::EVfxPlaybackAction::kStopEmitting;
            else if (action == "stop_clear")
                runtime_action = ECS::EVfxPlaybackAction::kStopAndClear;
            else
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unsupported vfx.control action");
            succeeded = system->Control(scene->GetRegister(), entity, runtime_action, error);
        }
        if (!succeeded) return RuntimeError(error);
        ECS::VfxRuntimeSnapshot snapshot;
        if (!ReadRuntimeSnapshot(*scene, entity, snapshot, error)) return RuntimeError(error);
        AutomationObject response{{"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                                  {"entity_guid", AutomationValue(scene->GetEntityGuid(entity).ToString())},
                                  {"action", AutomationValue(action)},
                                  {"runtime", RuntimeSnapshotValue(snapshot)}};
        Vector<ECS::VfxPinnedAssetSnapshot> pins;
        String pin_error;
        const bool pins_available = system->CopyPinnedAssets(entity, pins, pin_error);
        response.emplace("pinned_assets_available", AutomationValue(pins_available));
        response.emplace("pinned_assets", VfxPinnedAssetsValue(pins));
        return AutomationResult::Ok(AutomationValue(std::move(response)));
    }

    AutomationResult AutomationVfxService::HandleInspectRuntime(EditorAutomationContext &, const AutomationObject &arguments)
    {
        String unknown;
        if (!HasOnlyFields(arguments, {"scene_guid", "entity_guid"}, unknown))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown vfx.inspect_runtime field: " + unknown);
        SceneManagement::Scene *scene = nullptr;
        ECS::Entity entity = ECS::kInvalidEntity;
        String error;
        if (!ReadRuntimeTarget(arguments, scene, entity, error)) return RuntimeError(error);
        ECS::VfxRuntimeSnapshot snapshot;
        if (!ReadRuntimeSnapshot(*scene, entity, snapshot, error)) return RuntimeError(error);
        AutomationObject response{{"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                                  {"entity_guid", AutomationValue(scene->GetEntityGuid(entity).ToString())}};
        const AutomationObject runtime = RuntimeSnapshotValue(snapshot).AsObject();
        response.insert(runtime.begin(), runtime.end());
        Vector<ECS::VfxPinnedAssetSnapshot> pins;
        String pin_error;
        const auto *system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
        response.emplace("pinned_assets_available", AutomationValue(system && system->CopyPinnedAssets(entity, pins, pin_error)));
        response.emplace("pinned_assets", VfxPinnedAssetsValue(pins));
        return AutomationResult::Ok(AutomationValue(std::move(response)));
    }
}// namespace Ailu::Editor
