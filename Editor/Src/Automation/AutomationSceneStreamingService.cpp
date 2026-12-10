#include "Automation/AutomationSceneStreamingService.h"

#include "Automation/AutomationCommand.h"
#include "Common/SceneStreamingAuthoring.h"
#include "Common/Undo.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Application.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <map>
#include <optional>

namespace Ailu::Editor
{
    namespace
    {
        using namespace SceneManagement;
        using StreamingClock = std::chrono::steady_clock;
        inline constexpr size_t kMaxStreamingRequests = 64u;
        inline constexpr size_t kMaxStreamingRequestsPerSession = 16u;
        inline constexpr auto kStreamingRequestTtl = std::chrono::minutes(5);

        struct OwnedStreamingRequest
        {
            StreamingRequest _request;
            std::weak_ptr<SceneLifetimeReference> _scene_lifetime;
            ObjectId _scene_id = kInvalidObjectId;
            Guid _scene_asset_guid;
            String _caller;
            String _session_id;
            Guid _group_guid;
            String _terminal_state;
            StreamingClock::time_point _created = StreamingClock::now();
            u64 _coordinator_generation = 0u;
        };

        std::map<String, OwnedStreamingRequest> s_requests;
        struct OwnedSourceOverride
        {
            std::weak_ptr<SceneLifetimeReference> _scene_lifetime;
            ObjectId _scene_id = kInvalidObjectId;
            u64 _revision = 0u;
            String _caller;
            String _session_id;
            StreamingClock::time_point _created = StreamingClock::now();
            u64 _coordinator_generation = 0u;
        };
        std::map<String, OwnedSourceOverride> s_source_owners;

        String Caller(const EditorAutomationContext &context)
        {
            return context._request != nullptr ? context._request->_caller : String{};
        }

        String SourceOwnerKey(const String &caller, const String &session_id)
        {
            return std::to_string(caller.size()) + ":" + caller + session_id;
        }

        bool SameBudget(const SceneStreamingBudget &left, const SceneStreamingBudget &right)
        {
            return left._default_policy == right._default_policy &&
                   left._max_concurrent_groups == right._max_concurrent_groups &&
                   left._max_entity_creations_per_frame == right._max_entity_creations_per_frame &&
                   left._max_entity_destructions_per_frame == right._max_entity_destructions_per_frame &&
                   left._integration_budget_ms == right._integration_budget_ms &&
                   left._scan_interval_seconds == right._scan_interval_seconds &&
                   left._default_load_distance == right._default_load_distance &&
                   left._default_unload_distance == right._default_unload_distance;
        }

        bool SameSettings(const EntityStreamingSettings &left, const EntityStreamingSettings &right)
        {
            return left._policy == right._policy && left._world_bounds_min == right._world_bounds_min &&
                   left._world_bounds_max == right._world_bounds_max && left._bounds_valid == right._bounds_valid &&
                   left._load_distance == right._load_distance && left._unload_distance == right._unload_distance &&
                   left._use_scene_distances == right._use_scene_distances;
        }

        SceneStreamingSystem *RuntimeScheduler(Scene *scene)
        {
            auto &scenes = SceneMgr::Get();
            return scene != nullptr && scenes.ActiveScene() == scene &&
                (scene->IsStreamingRuntime() || scene->IsEditorStreaming()) ? scenes.Streaming() : nullptr;
        }

        void ReleaseSourceOwner(const String &owner_key)
        {
            const auto owner = s_source_owners.find(owner_key);
            if (owner == s_source_owners.end())
                return;
            Scene *scene = SceneMgr::Get().ActiveScene();
            SceneStreamingSystem *scheduler = RuntimeScheduler(scene);
            const auto lifetime = owner->second._scene_lifetime.lock();
            if (scene != nullptr && lifetime != nullptr && lifetime->_scene == scene && scene->ID() == owner->second._scene_id &&
                scheduler != nullptr &&
                SceneMgr::Get().StreamingCoordinatorGeneration() == owner->second._coordinator_generation &&
                scheduler->SourceOverrideRevision() == owner->second._revision)
                scheduler->ClearSourceOverride();
            s_source_owners.erase(owner);
        }

        String StateName(EEntityStreamingState state)
        {
            switch (state)
            {
            case EEntityStreamingState::kUnloaded: return "unloaded";
            case EEntityStreamingState::kQueued: return "queued";
            case EEntityStreamingState::kLoading: return "loading";
            case EEntityStreamingState::kReady: return "ready";
            case EEntityStreamingState::kLoaded: return "loaded";
            case EEntityStreamingState::kUnloading: return "unloading";
            case EEntityStreamingState::kFailed: return "failed";
            }
            return "unknown";
        }

        String PolicySourceName(EStreamingPolicySource source)
        {
            switch (source)
            {
            case EStreamingPolicySource::kScene: return "scene";
            case EStreamingPolicySource::kConfigurationGroup: return "configuration_group";
            case EStreamingPolicySource::kEntityOverride: return "entity_override";
            case EStreamingPolicySource::kRequiredResident: return "required_resident";
            }
            return "unknown";
        }

        String PolicyName(EEntityStreamingPolicy policy)
        {
            switch (policy)
            {
            case EEntityStreamingPolicy::kAlwaysLoaded: return "always_loaded";
            case EEntityStreamingPolicy::kDistance: return "distance";
            case EEntityStreamingPolicy::kManual: return "manual";
            case EEntityStreamingPolicy::kInherit: return "inherit";
            }
            return "unknown";
        }

        Scene *ValidateRuntimeScene(const AutomationObject &arguments, String &error)
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto scene_id = arguments.find("scene_instance_id");
            if (scene == nullptr || scene_id == arguments.end() || !scene_id->second.IsInt() ||
                scene_id->second.AsUInt() == 0u || scene->ID() != scene_id->second.AsUInt())
            {
                error = "scene_instance_id does not identify the active streaming Scene";
                return nullptr;
            }
            if ((!scene->IsStreamingRuntime() && !scene->IsEditorStreaming()) || RuntimeScheduler(scene) == nullptr)
            {
                error = "The active Scene has no streaming coordinator";
                return nullptr;
            }
            return scene;
        }

        AutomationObject GroupValue(const StreamingGroupSnapshot &group)
        {
            AutomationObject result{{"group_guid", AutomationValue(group._root_guid.ToString())},
                                    {"name", AutomationValue(group._name)},
                                    {"state", AutomationValue(StateName(group._state))},
                                    {"policy", AutomationValue(PolicyName(group._policy))},
                                    {"policy_source", AutomationValue(PolicySourceName(group._policy_source))},
                                    {"policy_reason", AutomationValue(group._policy_reason)},
                                    {"configuration_group_guid", AutomationValue(group._configuration_group_guid.ToString())},
                                    {"configuration_group_name", AutomationValue(group._configuration_group_name)},
                                    {"entity_count", AutomationValue(group._entity_count)},
                                    {"manual_request_count", AutomationValue(group._manual_request_count)},
                                    {"desired", AutomationValue(group._desired)},
                                    {"distance_desired", AutomationValue(group._distance_desired)},
                                    {"distance", AutomationValue(group._distance)},
                                    {"load_distance", AutomationValue(group._load_distance)},
                                    {"unload_distance", AutomationValue(group._unload_distance)},
                                    {"bounds_valid", AutomationValue(group._bounds_valid)},
                                    {"request_generation", AutomationValue(group._request_generation)},
                                    {"entity_guids", AutomationValue([&]
                                    {
                                        AutomationArray values;
                                        for (const Guid &guid : group._entity_guids)
                                            values.emplace_back(guid.ToString());
                                        return values;
                                    }())},
                                    {"required_dependencies", AutomationValue([&]
                                    {
                                        AutomationArray values;
                                        for (const Guid &guid : group._required_dependencies)
                                            values.emplace_back(guid.ToString());
                                        return values;
                                    }())},
                                    {"error", AutomationValue(group._error)}};
            if (group._bounds_valid)
            {
                result.emplace("world_bounds_min", AutomationValue(AutomationArray{AutomationValue(group._world_bounds._min.x),
                    AutomationValue(group._world_bounds._min.y), AutomationValue(group._world_bounds._min.z)}));
                result.emplace("world_bounds_max", AutomationValue(AutomationArray{AutomationValue(group._world_bounds._max.x),
                    AutomationValue(group._world_bounds._max.y), AutomationValue(group._world_bounds._max.z)}));
            }
            return result;
        }

        AutomationObject StatsValue(const SceneStreamingStats &stats)
        {
            return AutomationObject{{"group_count", AutomationValue(stats._group_count)},
                                    {"queued_count", AutomationValue(stats._queued_count)},
                                    {"loading_count", AutomationValue(stats._loading_count)},
                                    {"ready_count", AutomationValue(stats._ready_count)},
                                    {"loaded_count", AutomationValue(stats._loaded_count)},
                                    {"failed_count", AutomationValue(stats._failed_count)},
                                    {"active_requests", AutomationValue(stats._active_requests)},
                                    {"peak_loading_count", AutomationValue(stats._peak_loading_count)},
                                    {"peak_pending_group_count", AutomationValue(stats._peak_pending_group_count)},
                                    {"last_created_entities", AutomationValue(stats._last_created_entities)},
                                    {"last_destroyed_entities", AutomationValue(stats._last_destroyed_entities)},
                                    {"last_tick_ms", AutomationValue(stats._last_tick_ms)},
                                    {"last_creation_ms", AutomationValue(stats._last_creation_ms)},
                                    {"last_destruction_ms", AutomationValue(stats._last_destruction_ms)},
                                    {"last_deferred_updates_ms", AutomationValue(stats._last_deferred_updates_ms)},
                                    {"oversized_load_groups", AutomationValue(stats._oversized_load_groups)},
                                    {"oversized_unload_groups", AutomationValue(stats._oversized_unload_groups)},
                                    {"integration_overruns", AutomationValue(stats._integration_overruns)},
                                    {"generation", AutomationValue(stats._generation)},
                                    {"document_entity_count", AutomationValue(stats._document_entity_count)},
                                    {"active_entity_count", AutomationValue(stats._active_entity_count)},
                                    {"unloading_count", AutomationValue(stats._unloading_count)},
                                    {"loaded_dependency_count", AutomationValue(stats._loaded_dependency_count)}};
        }

        bool SameAuthoredState(const SceneStreamingAuthoredState &left, const SceneStreamingAuthoredState &right)
        {
            if (left._enabled != right._enabled || !SameBudget(left._budget, right._budget) ||
                left._groups.size() != right._groups.size() || left._root_overrides.size() != right._root_overrides.size())
                return false;
            for (size_t index = 0u; index < left._groups.size(); ++index)
            {
                const auto &a = left._groups[index];
                const auto &b = right._groups[index];
                if (a._guid != b._guid || a._name != b._name || a._root_guids != b._root_guids ||
                    !SameSettings(a._settings, b._settings))
                    return false;
            }
            for (const auto &[root_guid, settings] : left._root_overrides)
            {
                const auto found = right._root_overrides.find(root_guid);
                if (found == right._root_overrides.end() || !SameSettings(settings, found->second))
                    return false;
            }
            return true;
        }

        class SceneStreamingAuthoredCommand final : public IEditorCommand
        {
        public:
            SceneStreamingAuthoredCommand(Scene &scene, SceneStreamingAuthoredState before, SceneStreamingAuthoredState after)
                : _lifetime(scene.LifetimeReference()), _scene_guid(scene.AssetGuid()), _expected(before),
                  _before(std::move(before)), _after(std::move(after))
            {
            }

            EditorCommandResult Validate(EditorCommandContext &context) override
            {
                SceneStreamingAuthoredState current;
                String error;
                Scene *scene = context._scene;
                const auto lifetime = _lifetime.lock();
                if (scene == nullptr || lifetime == nullptr || lifetime->_scene != scene || scene->AssetGuid() != _scene_guid ||
                    !SceneStreamingAuthoring::IsEditable(*scene, &error) ||
                    !SceneStreamingAuthoring::CaptureState(*scene, current, &error) || !SameAuthoredState(current, _expected))
                    return {false, AutomationErrors::kSceneRevisionConflict,
                            error.empty() ? "Scene identity or streaming authoring state changed" : error};
                return {true, {}, {}};
            }

            EditorCommandResult Execute(EditorCommandContext &context) override { return Apply(context, _after); }
            EditorCommandResult Undo(EditorCommandContext &context) override { return Apply(context, _before); }
            StringView Name() const override { return "SceneStreamingAuthoring"; }

        private:
            EditorCommandResult Apply(EditorCommandContext &context, const SceneStreamingAuthoredState &target)
            {
                const auto valid = Validate(context);
                if (!valid._success)
                    return valid;
                String error;
                if (!SceneStreamingAuthoring::ApplyState(*context._scene, target, &error) ||
                    !SceneStreamingAuthoring::CaptureState(*context._scene, _expected, &error))
                    return {false, "streaming_authoring_failed", error};
                return {true, {}, {}};
            }

            std::weak_ptr<SceneLifetimeReference> _lifetime;
            Guid _scene_guid;
            SceneStreamingAuthoredState _expected;
            SceneStreamingAuthoredState _before;
            SceneStreamingAuthoredState _after;
        };

        AutomationObject RootResultValue(const SceneStreamingRootView &root)
        {
            return AutomationObject{{"root_guid", AutomationValue(root._root_guid.ToString())},
                                    {"name", AutomationValue(root._name)},
                                    {"member_count", AutomationValue(root._entity_count)},
                                    {"effective_policy", AutomationValue(PolicyName(root._effective_policy))},
                                    {"policy_source", AutomationValue(PolicySourceName(root._policy_source))},
                                    {"policy_reason", AutomationValue(root._policy_reason)},
                                    {"configuration_group_guid", AutomationValue(root._configuration_group_guid.ToString())},
                                    {"configuration_group_name", AutomationValue(root._configuration_group_name)},
                                    {"load_distance", AutomationValue(root._load_distance)},
                                    {"unload_distance", AutomationValue(root._unload_distance)},
                                    {"bounds_valid", AutomationValue(root._bounds_valid)}};
        }

        bool ReadPolicy(StringView policy_name, EEntityStreamingPolicy &policy)
        {
            if (policy_name == "always_loaded")
                policy = EEntityStreamingPolicy::kAlwaysLoaded;
            else if (policy_name == "distance")
                policy = EEntityStreamingPolicy::kDistance;
            else if (policy_name == "manual")
                policy = EEntityStreamingPolicy::kManual;
            else if (policy_name == "inherit")
                policy = EEntityStreamingPolicy::kInherit;
            else
                return false;
            return true;
        }

        bool ReadGuidArray(const AutomationObject &arguments, StringView name, Vector<Guid> &out_guids,
                           bool required, String &error)
        {
            const auto found = arguments.find(String(name));
            if (found == arguments.end())
            {
                if (required)
                    error = std::format("{} is required", name);
                return !required;
            }
            if (!found->second.IsArray())
            {
                error = std::format("{} must be an array of GUIDs", name);
                return false;
            }
            out_guids.clear();
            for (const auto &value : found->second.AsArray())
            {
                if (!value.IsString() || value.AsString().empty())
                {
                    error = std::format("{} entries must be nonempty GUID strings", name);
                    return false;
                }
                out_guids.emplace_back(value.AsString());
            }
            if (required && out_guids.empty())
            {
                error = std::format("{} must contain at least one GUID", name);
                return false;
            }
            return true;
        }

        bool CommitAuthoredState(Scene &scene, const SceneStreamingAuthoredState &before, const SceneStreamingAuthoredState &after,
                                 bool &changed, String &error)
        {
            changed = !SameAuthoredState(before, after);
            if (!changed)
            {
                error.clear();
                return true;
            }
            const auto result = EditorCommandManager::Get().ExecuteCommand(
                MakeScope<SceneStreamingAuthoredCommand>(scene, before, after));
            if (!result._success)
            {
                error = result._message;
                return false;
            }
            return true;
        }

        bool UpdateOverridePolicy(SceneStreamingAuthoredState &state, const Vector<Guid> &roots,
                                  EEntityStreamingPolicy policy, const AutomationObject &arguments, String &error)
        {
            const auto use_scene_distances = arguments.find("use_scene_distances");
            if (use_scene_distances != arguments.end())
            {
                if (!use_scene_distances->second.IsBool())
                {
                    error = "use_scene_distances must be boolean";
                    return false;
                }
            }

            auto read_distance = [&](const char *name, f32 &value, bool &supplied)
            {
                const auto it = arguments.find(name);
                if (it == arguments.end())
                    return true;
                if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()))
                    return false;
                value = static_cast<f32>(it->second.AsFloat());
                supplied = true;
                return std::isfinite(value) && value >= 0.0f;
            };
            bool load_supplied = false;
            bool unload_supplied = false;
            f32 load_distance = 0.0f;
            f32 unload_distance = 0.0f;
            if (!read_distance("load_distance", load_distance, load_supplied) ||
                !read_distance("unload_distance", unload_distance, unload_supplied))
            {
                error = "Distances must be finite and nonnegative";
                return false;
            }
            const bool has_distance_override = load_supplied || unload_supplied;

            for (const Guid &root_guid : roots)
            {
                auto current = state._root_overrides.find(root_guid);
                EntityStreamingSettings settings = current == state._root_overrides.end()
                    ? EntityStreamingSettings{} : current->second;
                if (policy == EEntityStreamingPolicy::kInherit)
                {
                    if (load_supplied || unload_supplied || use_scene_distances != arguments.end())
                    {
                        error = "inherit clears the entity override; distance fields must be omitted";
                        return false;
                    }
                    if (current != state._root_overrides.end() && current->second._bounds_valid)
                    {
                        settings._policy = static_cast<u8>(EEntityStreamingPolicy::kInherit);
                        settings._use_scene_distances = true;
                        state._root_overrides.insert_or_assign(root_guid, settings);
                    }
                    else
                        state._root_overrides.erase(root_guid);
                    continue;
                }
                settings._policy = static_cast<u8>(policy);
                if (use_scene_distances != arguments.end())
                    settings._use_scene_distances = use_scene_distances->second.AsBool();
                else if (has_distance_override)
                    settings._use_scene_distances = false;
                if (load_supplied)
                    settings._load_distance = load_distance;
                if (unload_supplied)
                    settings._unload_distance = unload_distance;
                state._root_overrides.insert_or_assign(root_guid, settings);
            }
            return true;
        }

        bool UpdateConfigurationSettings(EntityStreamingSettings &settings, const AutomationObject &arguments, String &error)
        {
            const auto policy_it = arguments.find("policy");
            if (policy_it != arguments.end())
            {
                EEntityStreamingPolicy policy;
                if (!policy_it->second.IsString() || !ReadPolicy(policy_it->second.AsString(), policy))
                {
                    error = "policy must be always_loaded, distance, manual, or inherit";
                    return false;
                }
                settings._policy = static_cast<u8>(policy);
            }
            const bool inherit = settings.Policy() == EEntityStreamingPolicy::kInherit;
            if (inherit)
                settings._use_scene_distances = true;
            const bool has_load = arguments.contains("load_distance");
            const bool has_unload = arguments.contains("unload_distance");
            const bool has_scene_distances = arguments.contains("use_scene_distances");
            if (inherit && (has_load || has_unload || has_scene_distances))
            {
                error = "inherit uses Scene defaults; omit group distance fields or select an explicit policy";
                return false;
            }
            if (const auto it = arguments.find("use_scene_distances"); it != arguments.end())
            {
                if (!it->second.IsBool())
                {
                    error = "use_scene_distances must be boolean";
                    return false;
                }
                settings._use_scene_distances = it->second.AsBool();
            }
            auto set_distance = [&](const char *name, f32 &field)
            {
                const auto it = arguments.find(name);
                if (it == arguments.end())
                    return true;
                if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()))
                    return false;
                field = static_cast<f32>(it->second.AsFloat());
                return std::isfinite(field) && field >= 0.0f;
            };
            if (!set_distance("load_distance", settings._load_distance) || !set_distance("unload_distance", settings._unload_distance))
            {
                error = "group distances must be finite and nonnegative";
                return false;
            }
            if ((has_load || has_unload) && !has_scene_distances)
                settings._use_scene_distances = false;
            return true;
        }

        AutomationArray RootsResult(const Scene &scene, const Vector<Guid> &roots, String *error);

        AutomationObject ConfigurationGroupValue(const Scene &scene, const SceneStreamingConfigurationGroup &group,
                                                 const Vector<Guid> &roots, String *error)
        {
            AutomationArray root_values;
            if (!roots.empty())
                root_values = RootsResult(scene, roots, error);
            return AutomationObject{{"group_guid", AutomationValue(group._guid.ToString())},
                                    {"name", AutomationValue(group._name)},
                                    {"policy", AutomationValue(group._settings.Policy() == EEntityStreamingPolicy::kInherit
                                        ? "inherit" : PolicyName(group._settings.Policy()))},
                                    {"use_scene_distances", AutomationValue(group._settings._use_scene_distances)},
                                    {"load_distance", AutomationValue(group._settings._load_distance)},
                                    {"unload_distance", AutomationValue(group._settings._unload_distance)},
                                    {"root_guids", AutomationValue([&]
                                    {
                                        AutomationArray values;
                                        for (const Guid &guid : group._root_guids)
                                            values.emplace_back(guid.ToString());
                                        return values;
                                    }())},
                                    {"roots", AutomationValue(std::move(root_values))}};
        }

        AutomationArray RootsResult(const Scene &scene, const Vector<Guid> &roots, String *error)
        {
            Vector<SceneStreamingRootView> descriptions;
            if (!SceneStreamingAuthoring::DescribeRoots(scene, roots, descriptions, error))
                return {};
            AutomationArray result;
            result.reserve(descriptions.size());
            for (const auto &root : descriptions)
                result.emplace_back(RootResultValue(root));
            return result;
        }

        bool OwnsRequest(const EditorAutomationContext &context, const AutomationObject &arguments,
                         std::map<String, OwnedStreamingRequest>::iterator &request, String &request_id)
        {
            const auto id = arguments.find("request_id");
            const auto session = arguments.find("session_id");
            const String caller = Caller(context);
            if (caller.empty() || id == arguments.end() || !id->second.IsString() || session == arguments.end() ||
                !session->second.IsString())
                return false;
            request_id = id->second.AsString();
            request = s_requests.find(request_id);
            return request != s_requests.end() && request->second._caller == caller &&
                   request->second._session_id == session->second.AsString();
        }

        bool RequestSceneMatches(const OwnedStreamingRequest &request, Scene *scene)
        {
            const auto lifetime = request._scene_lifetime.lock();
            return lifetime != nullptr && lifetime->_scene == scene && scene != nullptr &&
                   scene->ID() == request._scene_id && scene->AssetGuid() == request._scene_asset_guid &&
                   SceneMgr::Get().StreamingCoordinatorGeneration() == request._coordinator_generation;
        }

        void ReleaseRequest(std::map<String, OwnedStreamingRequest>::iterator request, bool retain_canceled = false)
        {
            if (auto *scene = SceneMgr::Get().ActiveScene(); RequestSceneMatches(request->second, scene) && RuntimeScheduler(scene) != nullptr)
                RuntimeScheduler(scene)->ReleaseRequest(request->second._request);
            if (retain_canceled)
            {
                request->second._request = {};
                request->second._terminal_state = "canceled";
            }
            else
            {
                s_requests.erase(request);
            }
        }

        AutomationResult RuntimeSceneError(const String &error)
        {
            return AutomationResult::Fail("invalid_scene_instance", error);
        }
    }

    void AutomationSceneStreamingService::Register(EditorAutomationRegistry &registry)
    {
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.configure";
            desc._description = "Configure the Scene default streaming policy and budgets, or a streaming-instance budget override.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("scope", "authoring persists through the Scene; runtime changes only this streaming Edit/Play instance.",
                                        EAutomationValueType::kString, true);
            desc._input_schema.AddParam("scene_guid", "Exact active authored Scene GUID (authoring scope).", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("expected_scene_revision", "Current Scene edit revision (authoring scope).", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("scene_instance_id", "Current streaming Edit/Play Scene object ID (runtime scope).", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("enabled", "Enable or disable opt-in streaming (authoring scope).", EAutomationValueType::kBool);
            desc._input_schema.AddParam("default_policy", "always_loaded, distance, or manual; authoring scope only.", EAutomationValueType::kString);
            desc._input_schema.AddParam("max_concurrent_groups", "Maximum simultaneous dependency preparations.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("max_entity_creations_per_frame", "Hard entity creation count per frame.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("max_entity_destructions_per_frame", "Hard entity destruction count per frame.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("integration_budget_ms", "Soft per-frame integration time budget.", EAutomationValueType::kFloat);
            desc._input_schema.AddParam("scan_interval_seconds", "Distance-source scan interval.", EAutomationValueType::kFloat);
            desc._input_schema.AddParam("default_load_distance", "Default distance group's load radius.", EAutomationValueType::kFloat);
            desc._input_schema.AddParam("default_unload_distance", "Default distance group's unload radius.", EAutomationValueType::kFloat);
            registry.Register("scene.streaming.configure", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                const String scope = ReadStringMember(arguments, "scope");
                Scene *scene = nullptr;
                SceneStreamingBudget budget;
                bool enabled = false;
                SceneStreamingAuthoredState before;
                SceneStreamingAuthoredState after;
                if (scope == "authoring")
                {
                    scene = SceneMgr::Get().ActiveScene();
                    if (scene == nullptr || !SceneStreamingAuthoring::IsEditable(*scene))
                        return AutomationResult::Fail("scene_not_editable", "Authoring configuration requires the active Edit Scene");
                    if (!arguments.contains("scene_guid") || Guid(ReadStringMember(arguments, "scene_guid")) != scene->AssetGuid() ||
                        !arguments.contains("expected_scene_revision") ||
                        ReadIntMember(arguments, "expected_scene_revision", -1) != static_cast<i64>(scene->EditRevision()))
                        return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene GUID or expected_scene_revision changed");
                    String error;
                    if (!SceneStreamingAuthoring::CaptureState(*scene, before, &error))
                        return AutomationResult::Fail("scene_not_editable", error);
                    after = before;
                    budget = after._budget;
                    enabled = after._enabled;
                    if (const auto it = arguments.find("enabled"); it != arguments.end())
                    {
                        if (!it->second.IsBool())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "enabled must be boolean");
                        enabled = it->second.AsBool();
                    }
                    if (const auto it = arguments.find("default_policy"); it != arguments.end())
                    {
                        if (!it->second.IsString())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "default_policy must be a policy string");
                        EEntityStreamingPolicy policy;
                        if (!ReadPolicy(it->second.AsString(), policy) || policy == EEntityStreamingPolicy::kInherit)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                "default_policy must be always_loaded, distance, or manual");
                        budget._default_policy = static_cast<u8>(policy);
                    }
                }
                else if (scope == "runtime")
                {
                    String error;
                    scene = ValidateRuntimeScene(arguments, error);
                    if (scene == nullptr)
                        return RuntimeSceneError(error);
                    if (arguments.contains("enabled") || arguments.contains("default_policy"))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                            "enabled and default_policy are authored configuration; runtime scope accepts budget overrides only");
                    budget = RuntimeScheduler(scene)->GetBudget();
                }
                else
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "scope must be authoring or runtime");

                auto set_uint = [&](const char *name, u32 &field)
                {
                    const auto it = arguments.find(name);
                    if (it == arguments.end())
                        return true;
                    if (!it->second.IsInt() || it->second.AsInt() < 0 || it->second.AsUInt() > 1000000u)
                        return false;
                    field = static_cast<u32>(it->second.AsUInt());
                    return true;
                };
                auto set_float = [&](const char *name, f32 &field)
                {
                    const auto it = arguments.find(name);
                    if (it == arguments.end())
                        return true;
                    if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()))
                        return false;
                    field = static_cast<f32>(it->second.AsFloat());
                    return std::isfinite(field);
                };
                if (!set_uint("max_concurrent_groups", budget._max_concurrent_groups) ||
                    !set_uint("max_entity_creations_per_frame", budget._max_entity_creations_per_frame) ||
                    !set_uint("max_entity_destructions_per_frame", budget._max_entity_destructions_per_frame) ||
                    !set_float("integration_budget_ms", budget._integration_budget_ms) ||
                    !set_float("scan_interval_seconds", budget._scan_interval_seconds) ||
                    !set_float("default_load_distance", budget._default_load_distance) ||
                    !set_float("default_unload_distance", budget._default_unload_distance))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Budget fields must be finite and within supported integer ranges");
                const bool has_config_field = arguments.contains("enabled") || arguments.contains("default_policy") ||
                    arguments.contains("max_concurrent_groups") || arguments.contains("max_entity_creations_per_frame") ||
                    arguments.contains("max_entity_destructions_per_frame") || arguments.contains("integration_budget_ms") ||
                    arguments.contains("scan_interval_seconds") || arguments.contains("default_load_distance") ||
                    arguments.contains("default_unload_distance");
                if (!has_config_field)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "At least one streaming setting must be supplied");
                String budget_error;
                if (!SceneStreamingSystem::ValidateBudget(budget, &budget_error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, budget_error);
                if (scope == "runtime")
                {
                    const bool changed = !SameBudget(RuntimeScheduler(scene)->GetBudget(), budget);
                    if (changed && !RuntimeScheduler(scene)->SetBudget(budget))
                        return AutomationResult::Fail("streaming_configure_failed", "Runtime scheduler rejected the budget override");
                }
                else
                {
                    after._enabled = enabled;
                    after._budget = budget;
                    String error;
                    bool changed = false;
                    if (!CommitAuthoredState(*scene, before, after, changed, error))
                        return AutomationResult::Fail("streaming_configure_failed", error);
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"scope", AutomationValue(scope)},
                    {"enabled", AutomationValue(scope == "authoring" ? scene->StreamingEnabled() : true)},
                    {"scene_instance_id", AutomationValue(scene->ID())},
                    {"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                    {"default_policy", AutomationValue(scope == "authoring"
                        ? PolicyName(static_cast<EEntityStreamingPolicy>(scene->GetStreamingBudget()._default_policy))
                        : PolicyName(static_cast<EEntityStreamingPolicy>(budget._default_policy)))}
                }));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.set_policy";
            desc._description = "Set an undoable override on one or more selected atomic subtree roots; inherit clears the override.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._run_mode = EAutomationRunMode::kEdit;
            desc._input_schema.AddParam("scene_guid", "Exact active authored Scene GUID.", EAutomationValueType::kGuid, true);
            desc._input_schema.AddParam("expected_scene_revision", "Current Scene edit revision.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("entity_guid", "One entity or descendant whose atomic root receives the override.", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("entity_guids", "Nonempty batch of entity GUIDs normalized to unique atomic roots.", EAutomationValueType::kArray);
            desc._input_schema.AddParam("policy", "always_loaded, distance, manual, or inherit.", EAutomationValueType::kString, true);
            desc._input_schema.AddParam("load_distance", "Load radius for Distance policy.", EAutomationValueType::kFloat);
            desc._input_schema.AddParam("unload_distance", "Unload radius, strictly greater than load_distance.", EAutomationValueType::kFloat);
            desc._input_schema.AddParam("use_scene_distances", "Use the configured Scene default radii.", EAutomationValueType::kBool);
            registry.Register("scene.streaming.set_policy", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                Scene *scene = SceneMgr::Get().ActiveScene();
                String error;
                if (scene == nullptr || !SceneStreamingAuthoring::IsEditable(*scene, &error))
                    return AutomationResult::Fail("scene_not_editable", error.empty() ? "Open an authored Edit Scene" : error);
                if (!arguments.contains("scene_guid") || Guid(ReadStringMember(arguments, "scene_guid")) != scene->AssetGuid() ||
                    !arguments.contains("expected_scene_revision") ||
                    ReadIntMember(arguments, "expected_scene_revision", -1) != static_cast<i64>(scene->EditRevision()))
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene GUID or expected_scene_revision changed");
                const bool has_one = arguments.contains("entity_guid");
                const bool has_many = arguments.contains("entity_guids");
                if (has_one == has_many)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Supply exactly one of entity_guid or entity_guids");
                Vector<Guid> selected_guids;
                if (has_one)
                {
                    const String guid = ReadStringMember(arguments, "entity_guid");
                    if (guid.empty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid must be nonempty");
                    selected_guids.emplace_back(guid);
                }
                else if (!ReadGuidArray(arguments, "entity_guids", selected_guids, true, error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);

                EEntityStreamingPolicy policy;
                if (!ReadPolicy(ReadStringMember(arguments, "policy"), policy))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                        "policy must be always_loaded, distance, manual, or inherit");
                SceneStreamingAuthoredState before;
                if (!SceneStreamingAuthoring::CaptureState(*scene, before, &error))
                    return AutomationResult::Fail("scene_not_editable", error);
                SceneStreamingAuthoredState after = before;
                Vector<Guid> roots;
                if (!SceneStreamingAuthoring::ResolveSelectionRoots(*scene, selected_guids, roots, &error))
                    return AutomationResult::Fail("invalid_streaming_group", error);
                if (!UpdateOverridePolicy(after, roots, policy, arguments, error))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);
                bool changed = false;
                if (!CommitAuthoredState(*scene, before, after, changed, error))
                    return AutomationResult::Fail("streaming_policy_failed", error);
                const auto root_values = RootsResult(*scene, roots, &error);
                if (!error.empty())
                    return AutomationResult::Fail("streaming_query_failed", error);
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"changed", AutomationValue(changed)},
                    {"scene_revision", AutomationValue(scene->EditRevision())}, {"root_count", AutomationValue(static_cast<u32>(roots.size()))},
                    {"roots", AutomationValue(root_values)}}));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.groups";
            desc._description = "List and edit named policy groups or atomically assign selected subtree roots.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("scene_guid", "Exact active authored Scene GUID.", EAutomationValueType::kGuid, true);
            desc._input_schema.AddParam("expected_scene_revision", "Required current edit revision for mutations.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("action", "list, create, update, remove, assign, or unassign.", EAutomationValueType::kString, true);
            desc._input_schema.AddParam("group_guid", "Existing group GUID for update/remove/assign/unassign.", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("name", "Unique configuration group name (1..128 characters).", EAutomationValueType::kString);
            desc._input_schema.AddParam("policy", "always_loaded, distance, manual, or inherit.", EAutomationValueType::kString);
            desc._input_schema.AddParam("load_distance", "Optional group load radius.", EAutomationValueType::kFloat);
            desc._input_schema.AddParam("unload_distance", "Optional group unload radius; strictly greater than load distance.",
                                        EAutomationValueType::kFloat);
            desc._input_schema.AddParam("use_scene_distances", "Use Scene default distances for this group.", EAutomationValueType::kBool);
            desc._input_schema.AddParam("entity_guids", "Selected entities or descendants; normalized to unique atomic roots.",
                                        EAutomationValueType::kArray);
            registry.Register("scene.streaming.groups", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                Scene *scene = SceneMgr::Get().ActiveScene();
                String error;
                if (scene == nullptr || !SceneStreamingAuthoring::IsEditable(*scene, &error))
                    return AutomationResult::Fail("scene_not_editable", error.empty() ? "Open an authored Edit Scene" : error);
                if (!arguments.contains("scene_guid") || Guid(ReadStringMember(arguments, "scene_guid")) != scene->AssetGuid())
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "scene_guid does not identify the active authored Scene");
                const String action = ReadStringMember(arguments, "action");
                if (action != "list" && action != "create" && action != "update" && action != "remove" &&
                    action != "assign" && action != "unassign")
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown groups action");
                const bool accepts_entities = action == "create" || action == "assign" || action == "unassign";
                if (arguments.contains("entity_guids") && !accepts_entities)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                        "entity_guids is supported only by create, assign, and unassign");

                SceneStreamingAuthoredState before;
                if (!SceneStreamingAuthoring::CaptureState(*scene, before, &error))
                    return AutomationResult::Fail("scene_not_editable", error);
                if (action == "list")
                {
                    AutomationArray groups;
                    groups.reserve(before._groups.size());
                    for (const auto &group : before._groups)
                        groups.emplace_back(ConfigurationGroupValue(*scene, group, group._root_guids, &error));
                    if (!error.empty())
                        return AutomationResult::Fail("streaming_group_query_failed", error);
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"action", AutomationValue(action)},
                        {"changed", AutomationValue(false)}, {"scene_revision", AutomationValue(scene->EditRevision())},
                        {"groups", AutomationValue(std::move(groups))}, {"affected_roots", AutomationValue(AutomationArray{})}}));
                }
                if (!arguments.contains("expected_scene_revision") ||
                    ReadIntMember(arguments, "expected_scene_revision", -1) != static_cast<i64>(scene->EditRevision()))
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "expected_scene_revision changed or is missing");
                SceneStreamingAuthoredState after = before;
                const String group_guid_text = ReadStringMember(arguments, "group_guid");
                auto find_group = [&](Vector<SceneStreamingConfigurationGroup> &groups)
                {
                    return std::find_if(groups.begin(), groups.end(), [&](const SceneStreamingConfigurationGroup &group)
                    { return group._guid == Guid(group_guid_text); });
                };
                auto fold_name = [](String value)
                {
                    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character)
                    { return static_cast<char>(std::tolower(character)); });
                    return value;
                };
                auto validate_name = [&](StringView name, Guid ignore_guid)
                {
                    if (name.empty() || name.size() > 128u)
                    {
                        error = "Group name must contain 1..128 characters";
                        return false;
                    }
                    const String folded = fold_name(String(name));
                    for (const auto &group : after._groups)
                    {
                        if (group._guid != ignore_guid && fold_name(group._name) == folded)
                        {
                            error = std::format("Configuration group name '{}' already exists", name);
                            return false;
                        }
                    }
                    return true;
                };
                auto normalize_roots = [&](Vector<Guid> &roots)
                {
                    Vector<Guid> normalized;
                    if (!SceneStreamingAuthoring::ResolveSelectionRoots(*scene, roots, normalized, &error))
                        return false;
                    roots = std::move(normalized);
                    return true;
                };
                if (action == "create")
                {
                    const String name = ReadStringMember(arguments, "name");
                    if (!validate_name(name, Guid::EmptyGuid()))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);
                    SceneStreamingConfigurationGroup group;
                    group._guid = Guid::Generate();
                    group._name = name;
                    if (!UpdateConfigurationSettings(group._settings, arguments, error))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);
                    if (arguments.contains("entity_guids"))
                    {
                        Vector<Guid> selected;
                        if (!ReadGuidArray(arguments, "entity_guids", selected, true, error) || !normalize_roots(selected))
                            return AutomationResult::Fail("invalid_streaming_group", error);
                        group._root_guids = std::move(selected);
                    }
                    after._groups.push_back(std::move(group));
                }
                else if (action == "update")
                {
                    if (group_guid_text.empty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "group_guid is required");
                    auto group = find_group(after._groups);
                    if (group == after._groups.end())
                        return AutomationResult::Fail("streaming_group_not_found", "Configuration group does not exist");
                    if (const auto it = arguments.find("name"); it != arguments.end())
                    {
                        if (!it->second.IsString() || !validate_name(it->second.AsString(), group->_guid))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                error.empty() ? "name must be a string" : error);
                        group->_name = it->second.AsString();
                    }
                    if (!UpdateConfigurationSettings(group->_settings, arguments, error))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);
                }
                else if (action == "remove")
                {
                    if (group_guid_text.empty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "group_guid is required");
                    auto group = find_group(after._groups);
                    if (group == after._groups.end())
                        return AutomationResult::Fail("streaming_group_not_found", "Configuration group does not exist");
                    after._groups.erase(group);
                }
                else
                {
                    if (group_guid_text.empty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "group_guid is required");
                    auto group = find_group(after._groups);
                    if (group == after._groups.end())
                        return AutomationResult::Fail("streaming_group_not_found", "Configuration group does not exist");
                    Vector<Guid> selected;
                    if (!ReadGuidArray(arguments, "entity_guids", selected, true, error) || !normalize_roots(selected))
                        return AutomationResult::Fail("invalid_streaming_group", error);
                    if (action == "assign")
                    {
                        for (auto &candidate : after._groups)
                            std::erase_if(candidate._root_guids, [&](const Guid &root) { return std::find(selected.begin(), selected.end(), root) != selected.end(); });
                        group = find_group(after._groups);
                        for (const Guid &root : selected)
                            group->_root_guids.push_back(root);
                        std::sort(group->_root_guids.begin(), group->_root_guids.end(), [](const Guid &left, const Guid &right)
                        { return left.ToString() < right.ToString(); });
                    }
                    else
                    {
                        std::erase_if(group->_root_guids, [&](const Guid &root) { return std::find(selected.begin(), selected.end(), root) != selected.end(); });
                    }
                }

                if (!SceneStreamingAuthoring::ValidateConfigurationGroups(*scene, after._groups, &error))
                    return AutomationResult::Fail("invalid_streaming_group", error);
                bool changed = false;
                if (!CommitAuthoredState(*scene, before, after, changed, error))
                    return AutomationResult::Fail("streaming_group_update_failed", error);
                AutomationArray groups;
                groups.reserve(scene->StreamingGroups().size());
                for (const auto &group : scene->StreamingGroups())
                    groups.emplace_back(ConfigurationGroupValue(*scene, group, group._root_guids, &error));
                if (!error.empty())
                    return AutomationResult::Fail("streaming_group_query_failed", error);
                Vector<Guid> selected_roots;
                if (arguments.contains("entity_guids"))
                {
                    Vector<Guid> selected;
                    if (ReadGuidArray(arguments, "entity_guids", selected, true, error) &&
                        SceneStreamingAuthoring::ResolveSelectionRoots(*scene, selected, selected_roots, &error))
                    {
                    }
                    else
                        selected_roots.clear();
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"action", AutomationValue(action)},
                    {"changed", AutomationValue(changed)}, {"scene_revision", AutomationValue(scene->EditRevision())},
                    {"groups", AutomationValue(std::move(groups))}, {"affected_roots", AutomationValue(RootsResult(*scene, selected_roots, &error))}}));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.validate";
            desc._description = "Validate authored streaming groups and bounds without instantiating entities or loading assets.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("scene_guid", "Optional exact active authored Scene GUID.", EAutomationValueType::kGuid);
            registry.Register("scene.streaming.validate", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                Scene *scene = SceneMgr::Get().ActiveScene();
                if (scene == nullptr || !SceneStreamingAuthoring::IsEditable(*scene))
                    return AutomationResult::Fail("scene_not_editable", "Validation requires the active authored Edit Scene");
                if (arguments.contains("scene_guid") && Guid(ReadStringMember(arguments, "scene_guid")) != scene->AssetGuid())
                    return AutomationResult::Fail(AutomationErrors::kSceneNotFound, "scene_guid does not match the active authored Scene");
                String error;
                const bool valid = SceneStreamingAuthoring::Validate(*scene, &error);
                Vector<SceneStreamingGroupDescriptor> groups;
                HashMap<Guid, Guid, GuidHasher> entity_to_root;
                SceneStreamingAuthoring::BuildGroups(*scene, groups, entity_to_root, nullptr);
                AutomationArray group_values;
                for (const auto &group : groups)
                    group_values.emplace_back(AutomationObject{{"group_guid", AutomationValue(group._root_guid.ToString())},
                        {"name", AutomationValue(group._name)}, {"policy", AutomationValue(PolicyName(group._policy))},
                        {"member_count", AutomationValue(static_cast<u32>(group._entity_guids.size()))},
                        {"bounds_valid", AutomationValue(group._bounds_valid)}});
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"valid", AutomationValue(valid)},
                    {"scene_guid", AutomationValue(scene->AssetGuid().ToString())}, {"error", AutomationValue(error)},
                    {"group_count", AutomationValue(static_cast<u32>(groups.size()))}, {"groups", AutomationValue(std::move(group_values))}}));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.rebuild_bounds";
            desc._description = "Rebuild baked distance-group bounds for one root or the active authored Scene.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._run_mode = EAutomationRunMode::kEdit;
            desc._input_schema.AddParam("scene_guid", "Exact active authored Scene GUID.", EAutomationValueType::kGuid, true);
            desc._input_schema.AddParam("expected_scene_revision", "Current Scene edit revision.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("entity_guid", "Optional Distance group root; omit to rebuild all Distance groups.", EAutomationValueType::kGuid);
            registry.Register("scene.streaming.rebuild_bounds", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                Scene *scene = SceneMgr::Get().ActiveScene();
                String error;
                if (scene == nullptr || !SceneStreamingAuthoring::IsEditable(*scene, &error))
                    return AutomationResult::Fail("scene_not_editable", error.empty() ? "Bounds rebuild requires the active authored Edit Scene" : error);
                if (Guid(ReadStringMember(arguments, "scene_guid")) != scene->AssetGuid() ||
                    ReadIntMember(arguments, "expected_scene_revision", -1) != static_cast<i64>(scene->EditRevision()))
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene GUID or expected_scene_revision changed");
                const Guid root_guid(ReadStringMember(arguments, "entity_guid"));
                SceneStreamingAuthoredState before;
                if (!SceneStreamingAuthoring::CaptureState(*scene, before, &error))
                    return AutomationResult::Fail("scene_not_editable", error);
                HashMap<Guid, EntityStreamingSettings, GuidHasher> bounds;
                if (!SceneStreamingAuthoring::BuildBounds(*scene, root_guid, bounds, &error))
                    return AutomationResult::Fail("streaming_bounds_rebuild_failed", error);
                SceneStreamingAuthoredState after = before;
                for (const auto &[guid, settings] : bounds)
                    after._root_overrides.insert_or_assign(guid, settings);
                bool changed = false;
                if (!CommitAuthoredState(*scene, before, after, changed, error))
                    return AutomationResult::Fail("streaming_bounds_rebuild_failed", error);
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                    {"scene_revision", AutomationValue(scene->EditRevision())}, {"group_guid", AutomationValue(root_guid.ToString())},
                    {"rebuilt", AutomationValue(true)}, {"changed", AutomationValue(changed)}}));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.request_load";
            desc._description = "Queue a nonblocking Manual group load owned by this automation session.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("scene_instance_id", "Current runtime Scene object ID from scene.streaming.stats.",
                                        EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("entity_guid", "Entity GUID identifying the group or one of its members.",
                                        EAutomationValueType::kGuid, true);
            desc._input_schema.AddParam("session_id", "Caller-owned session key for request cleanup.", EAutomationValueType::kString, true);
            registry.Register("scene.streaming.request_load", std::move(desc), [](EditorAutomationContext &context,
                                                                                   const AutomationObject &arguments)
            {
                String error;
                Scene *scene = ValidateRuntimeScene(arguments, error);
                if (scene == nullptr)
                    return RuntimeSceneError(error);
                const String caller = Caller(context);
                const String session_id = ReadStringMember(arguments, "session_id");
                const String guid_text = ReadStringMember(arguments, "entity_guid");
                if (caller.empty() || session_id.empty() || session_id.size() > 128u || guid_text.empty())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "caller, entity_guid and bounded session_id are required");
                if (s_requests.size() >= kMaxStreamingRequests)
                {
                    const auto canceled = std::find_if(s_requests.begin(), s_requests.end(), [](const auto &entry)
                    {
                        return !entry.second._terminal_state.empty();
                    });
                    if (canceled != s_requests.end())
                        s_requests.erase(canceled);
                    if (s_requests.size() >= kMaxStreamingRequests)
                        return AutomationResult::Fail("streaming_request_limit", "Streaming request table is full");
                }
                const size_t count = std::count_if(s_requests.begin(), s_requests.end(), [&](const auto &entry)
                {
                    return entry.second._terminal_state.empty() && entry.second._caller == caller &&
                           entry.second._session_id == session_id;
                });
                if (count >= kMaxStreamingRequestsPerSession)
                    return AutomationResult::Fail("streaming_session_request_limit", "This session already owns the maximum streaming requests");
                const Guid entity_guid(guid_text);
                const auto group = RuntimeScheduler(scene)->Query(entity_guid);
                if (group._root_guid.IsEmpty() || group._policy == EEntityStreamingPolicy::kAlwaysLoaded)
                    return AutomationResult::Fail("invalid_streaming_group", "entity_guid must identify an optional Distance or Manual group");
                const StreamingRequest request = RuntimeScheduler(scene)->RequestLoad(entity_guid);
                if (!request)
                    return AutomationResult::Fail("invalid_streaming_group", "The scheduler rejected this optional group request");
                const auto requested_group = RuntimeScheduler(scene)->Query(entity_guid);
                String request_id = Guid::Generate().ToString();
                while (s_requests.contains(request_id))
                    request_id = Guid::Generate().ToString();
                auto [request_it, inserted] = s_requests.emplace(request_id, OwnedStreamingRequest{request, scene->LifetimeReference(),
                    scene->ID(), scene->AssetGuid(), caller, session_id, requested_group._root_guid});
                (void)inserted;
                request_it->second._coordinator_generation = SceneMgr::Get().StreamingCoordinatorGeneration();
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"request_id", AutomationValue(request_id)},
                    {"session_id", AutomationValue(session_id)}, {"scene_instance_id", AutomationValue(scene->ID())},
                    {"group", AutomationValue(GroupValue(requested_group))}}));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.request_unload";
            desc._description = "Release one owned request or all streaming requests for the caller session.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("session_id", "Owning caller session.", EAutomationValueType::kString, true);
            desc._input_schema.AddParam("request_id", "Optional request token; omit to release the caller session.", EAutomationValueType::kString);
            registry.Register("scene.streaming.request_unload", std::move(desc), [](EditorAutomationContext &context,
                                                                                     const AutomationObject &arguments)
            {
                const String caller = Caller(context);
                const String session = ReadStringMember(arguments, "session_id");
                if (caller.empty() || session.empty())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "caller and session_id are required");
                if (arguments.contains("request_id"))
                {
                    std::map<String, OwnedStreamingRequest>::iterator request;
                    String request_id;
                    if (!OwnsRequest(context, arguments, request, request_id))
                        return AutomationResult::Fail("streaming_request_not_found", "Request does not belong to this caller and session");
                    Scene *scene = SceneMgr::Get().ActiveScene();
                    const bool same_scene = RequestSceneMatches(request->second, scene);
                    const Guid group_guid = request->second._group_guid;
                    ReleaseRequest(request, true);
                    AutomationObject result{{"released_count", AutomationValue(1u)}};
                    if (same_scene && RuntimeScheduler(scene) != nullptr)
                    {
                        const auto group = RuntimeScheduler(scene)->Query(group_guid);
                        result.emplace("group_guid", AutomationValue(group_guid.ToString()));
                        result.emplace("remaining_manual_request_count", AutomationValue(group._manual_request_count));
                        result.emplace("remaining_demand", AutomationValue(group._desired));
                        result.emplace("state", AutomationValue(StateName(group._state)));
                    }
                    result.insert_or_assign("state", AutomationValue("canceled"));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                }
                Vector<String> owned;
                for (const auto &[request_id, request] : s_requests)
                    if (request._caller == caller && request._session_id == session)
                        owned.push_back(request_id);
                for (const String &request_id : owned)
                    if (auto request = s_requests.find(request_id); request != s_requests.end())
                        ReleaseRequest(request);
                ReleaseSourceOwner(SourceOwnerKey(caller, session));
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"released_count", AutomationValue(static_cast<u32>(owned.size()))}}));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.set_source";
            desc._description = "Set or clear the distance-source override for a runtime Scene.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("scene_instance_id", "Current runtime Scene object ID.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("session_id", "Caller-owned session key for override cleanup.", EAutomationValueType::kString, true);
            desc._input_schema.AddParam("position", "Override world position [x,y,z]; omit with clear=true to restore the host source.",
                                        EAutomationValueType::kVector);
            desc._input_schema.AddParam("clear", "Clear the automation override.", EAutomationValueType::kBool);
            registry.Register("scene.streaming.set_source", std::move(desc), [](EditorAutomationContext &context, const AutomationObject &arguments)
            {
                String error;
                Scene *scene = ValidateRuntimeScene(arguments, error);
                if (scene == nullptr)
                    return RuntimeSceneError(error);
                const String caller = Caller(context);
                const String session_id = ReadStringMember(arguments, "session_id");
                if (caller.empty() || session_id.empty() || session_id.size() > 128u)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "caller and bounded session_id are required");
                const String owner_key = SourceOwnerKey(caller, session_id);
                const auto owner = s_source_owners.find(owner_key);
                const bool clear = ReadBoolMember(arguments, "clear");
                if (clear && arguments.contains("position"))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "clear and position are mutually exclusive");
                if (clear)
                {
                    if (owner == s_source_owners.end() || owner->second._scene_id != scene->ID() ||
                        owner->second._coordinator_generation != SceneMgr::Get().StreamingCoordinatorGeneration() ||
                        owner->second._revision != RuntimeScheduler(scene)->SourceOverrideRevision())
                        return AutomationResult::Fail("streaming_source_not_owned", "This session does not own the current source override");
                    RuntimeScheduler(scene)->ClearSourceOverride();
                    s_source_owners.erase(owner);
                }
                else
                {
                    const auto it = arguments.find("position");
                    if (it == arguments.end() || !it->second.IsArray() || it->second.AsArray().size() != 3u)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "position must be a three-value vector or clear=true");
                    const auto &values = it->second.AsArray();
                    if (!values[0].IsNumber() || !values[1].IsNumber() || !values[2].IsNumber())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "position must contain numeric coordinates");
                    const Vector3f position(static_cast<f32>(values[0].AsFloat()), static_cast<f32>(values[1].AsFloat()),
                                            static_cast<f32>(values[2].AsFloat()));
                    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "position must be finite");
                    RuntimeScheduler(scene)->SetSourceOverride(position);
                    OwnedSourceOverride source_owner{scene->LifetimeReference(), scene->ID(), RuntimeScheduler(scene)->SourceOverrideRevision(),
                        caller, session_id, StreamingClock::now()};
                    source_owner._coordinator_generation = SceneMgr::Get().StreamingCoordinatorGeneration();
                    s_source_owners.insert_or_assign(owner_key, std::move(source_owner));
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"override", AutomationValue(RuntimeScheduler(scene)->HasSourceOverride())},
                    {"has_source", AutomationValue(RuntimeScheduler(scene)->HasSource())}}));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.query";
            desc._description = "Read one entity streaming group state without changing demand.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("scene_instance_id", "Current runtime Scene object ID.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("entity_guid", "Entity GUID of a group or member.", EAutomationValueType::kGuid, true);
            registry.Register("scene.streaming.query", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                String error;
                Scene *scene = ValidateRuntimeScene(arguments, error);
                if (scene == nullptr)
                    return RuntimeSceneError(error);
                const auto group = RuntimeScheduler(scene)->Query(Guid(ReadStringMember(arguments, "entity_guid")));
                if (group._root_guid.IsEmpty())
                    return AutomationResult::Fail("invalid_streaming_group", "Entity GUID is not indexed in this runtime Scene");
                return AutomationResult::Ok(AutomationValue(GroupValue(group)));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.retry";
            desc._description = "Retry a failed runtime group without creating an additional request owner.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("scene_instance_id", "Current runtime Scene object ID.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("entity_guid", "Entity GUID identifying the failed group or member.", EAutomationValueType::kGuid, true);
            registry.Register("scene.streaming.retry", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                String error;
                Scene *scene = ValidateRuntimeScene(arguments, error);
                if (scene == nullptr)
                    return RuntimeSceneError(error);
                const Guid entity_guid(ReadStringMember(arguments, "entity_guid"));
                const bool retried = RuntimeScheduler(scene)->Retry(entity_guid);
                if (!retried)
                    return AutomationResult::Fail("streaming_retry_rejected", "The group is unknown or not currently failed");
                return AutomationResult::Ok(AutomationValue(GroupValue(RuntimeScheduler(scene)->Query(entity_guid))));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.stats";
            desc._description = "Read streaming state and budget counters for the active runtime Scene.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("scene_instance_id", "Current runtime Scene object ID; query may omit it to discover the active instance.",
                                        EAutomationValueType::kInteger);
            registry.Register("scene.streaming.stats", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
            {
                String error;
                AutomationObject checked = arguments;
                Scene *scene = nullptr;
                if (!checked.contains("scene_instance_id"))
                {
                    auto *active = SceneMgr::Get().ActiveScene();
                    if (active == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "No active Scene");
                    checked.emplace("scene_instance_id", AutomationValue(active->ID()));
                }
                scene = ValidateRuntimeScene(checked, error);
                if (scene == nullptr)
                    return RuntimeSceneError(error);
                const SceneStreamingStats stats = RuntimeScheduler(scene)->GetStats();
                AutomationObject result = StatsValue(stats);
                result.emplace("scene_instance_id", AutomationValue(scene->ID()));
                result.emplace("scene_asset_guid", AutomationValue(scene->AssetGuid().ToString()));
                const auto asset_stats = AssetSystem::Get().GetAssetDiagnostics(true)._stats;
                result.emplace("asset_resident_count", AutomationValue(asset_stats._resident_count));
                result.emplace("asset_evictable_count", AutomationValue(asset_stats._evictable_count));
                result.emplace("asset_payload_measurement_available", AutomationValue(asset_stats._payload_measurement_available));
                result.emplace("asset_cpu_live_payload_bytes", asset_stats._payload_measurement_available ?
                    AutomationValue(asset_stats._cpu_live_payload_bytes) : AutomationValue{});
                result.emplace("asset_gpu_live_payload_bytes", asset_stats._gpu_payload_available ?
                    AutomationValue(asset_stats._gpu_live_payload_bytes) : AutomationValue{});
                result.emplace("has_source", AutomationValue(RuntimeScheduler(scene)->HasSource()));
                result.emplace("source_override", AutomationValue(RuntimeScheduler(scene)->HasSourceOverride()));
                const auto &budget = RuntimeScheduler(scene)->GetBudget();
                result.emplace("budget", AutomationValue(AutomationObject{{"max_concurrent_groups", AutomationValue(budget._max_concurrent_groups)},
                    {"max_entity_creations_per_frame", AutomationValue(budget._max_entity_creations_per_frame)},
                    {"max_entity_destructions_per_frame", AutomationValue(budget._max_entity_destructions_per_frame)},
                    {"integration_budget_ms", AutomationValue(budget._integration_budget_ms)},
                    {"scan_interval_seconds", AutomationValue(budget._scan_interval_seconds)},
                    {"default_load_distance", AutomationValue(budget._default_load_distance)},
                    {"default_unload_distance", AutomationValue(budget._default_unload_distance)},
                    {"default_policy", AutomationValue(PolicyName(static_cast<EEntityStreamingPolicy>(budget._default_policy)))}}));
                if (RuntimeScheduler(scene)->HasSource())
                {
                    const auto p = RuntimeScheduler(scene)->SourcePosition();
                    result.emplace("source_position", AutomationValue(AutomationArray{AutomationValue(p.x), AutomationValue(p.y), AutomationValue(p.z)}));
                }
                result.emplace("groups", AutomationValue::MakeArray());
                auto &groups = result.at("groups").Array();
                for (const auto &group : RuntimeScheduler(scene)->GetGroups())
                    groups.emplace_back(GroupValue(group));
                return AutomationResult::Ok(AutomationValue(std::move(result)));
            });
        }
        {
            AutomationMethodDesc desc;
            desc._name = "scene.streaming.await_ready";
            desc._description = "Poll an owned load request; returns immediately and never blocks the owner tick.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("request_id", "Request token from scene.streaming.request_load.", EAutomationValueType::kString, true);
            desc._input_schema.AddParam("session_id", "Owning caller session.", EAutomationValueType::kString, true);
            desc._input_schema.AddParam("timeout_ms", "Maximum request age (1..300000); default 30000.", EAutomationValueType::kInteger);
            registry.Register("scene.streaming.await_ready", std::move(desc), [](EditorAutomationContext &context,
                                                                                 const AutomationObject &arguments)
            {
                std::map<String, OwnedStreamingRequest>::iterator request;
                String request_id;
                if (!OwnsRequest(context, arguments, request, request_id))
                    return AutomationResult::Fail("streaming_request_not_found", "Request does not belong to this caller and session");
                if (request->second._terminal_state == "canceled")
                {
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"request_id", AutomationValue(request_id)},
                        {"state", AutomationValue("canceled")}, {"ready", AutomationValue(false)},
                        {"timed_out", AutomationValue(false)}}));
                }
                Scene *scene = SceneMgr::Get().ActiveScene();
                if (!RequestSceneMatches(request->second, scene) || RuntimeScheduler(scene) == nullptr)
                {
                    ReleaseRequest(request);
                    return AutomationResult::Fail("invalid_scene_instance", "The request's runtime Scene expired or was replaced");
                }
                const auto group = RuntimeScheduler(scene)->Query(request->second._group_guid);
                const bool loaded = group._state == EEntityStreamingState::kLoaded;
                const bool failed = group._state == EEntityStreamingState::kFailed;
                if (loaded || failed)
                {
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"request_id", AutomationValue(request_id)},
                        {"scene_instance_id", AutomationValue(scene->ID())},
                        {"state", AutomationValue(loaded ? "ready" : "failed")}, {"ready", AutomationValue(loaded)},
                        {"group", AutomationValue(GroupValue(group))}, {"timed_out", AutomationValue(false)}}));
                }
                const auto age = StreamingClock::now() - request->second._created;
                const i64 timeout_ms = std::clamp<i64>(ReadIntMember(arguments, "timeout_ms", 30000), 1, 300000);
                if (age >= std::chrono::milliseconds(timeout_ms))
                {
                    ReleaseRequest(request);
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"request_id", AutomationValue(request_id)},
                        {"state", AutomationValue("timeout")}, {"timed_out", AutomationValue(true)}}));
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"request_id", AutomationValue(request_id)},
                    {"scene_instance_id", AutomationValue(scene->ID())}, {"state", AutomationValue("pending")},
                    {"ready", AutomationValue(false)},
                    {"group", AutomationValue(GroupValue(group))}, {"timed_out", AutomationValue(false)}}));
            });
        }
    }

    void AutomationSceneStreamingService::Tick()
    {
        const auto now = StreamingClock::now();
        Vector<String> expired;
        for (const auto &[request_id, request] : s_requests)
        {
            const auto lifetime = request._scene_lifetime.lock();
            Scene *active_scene = SceneMgr::Get().ActiveScene();
            const bool owner_invalid = request._terminal_state.empty() &&
                (request._request._owner.expired() || lifetime == nullptr || lifetime->_scene == nullptr ||
                 !RequestSceneMatches(request, active_scene) || RuntimeScheduler(active_scene) == nullptr);
            if (now - request._created >= kStreamingRequestTtl || owner_invalid)
                expired.push_back(request_id);
        }
        for (const String &request_id : expired)
            if (const auto request = s_requests.find(request_id); request != s_requests.end())
                ReleaseRequest(request);
        Vector<String> expired_sources;
        for (const auto &[owner_key, owner] : s_source_owners)
        {
            const auto lifetime = owner._scene_lifetime.lock();
            Scene *active_scene = SceneMgr::Get().ActiveScene();
            if (lifetime == nullptr || lifetime->_scene == nullptr || active_scene != lifetime->_scene ||
                active_scene == nullptr || active_scene->ID() != owner._scene_id || RuntimeScheduler(active_scene) == nullptr)
            {
                expired_sources.push_back(owner_key);
            }
            else if (now - owner._created >= kStreamingRequestTtl)
            {
                if (owner._coordinator_generation == SceneMgr::Get().StreamingCoordinatorGeneration() &&
                    RuntimeScheduler(active_scene)->SourceOverrideRevision() == owner._revision)
                    RuntimeScheduler(active_scene)->ClearSourceOverride();
                expired_sources.push_back(owner_key);
            }
            else if (owner._coordinator_generation != SceneMgr::Get().StreamingCoordinatorGeneration() ||
                     RuntimeScheduler(active_scene)->SourceOverrideRevision() != owner._revision)
            {
                expired_sources.push_back(owner_key);
            }
        }
        for (const String &owner_key : expired_sources)
            ReleaseSourceOwner(owner_key);
    }

    void AutomationSceneStreamingService::Shutdown()
    {
        while (!s_requests.empty())
            ReleaseRequest(s_requests.begin());
        Vector<String> source_owner_keys;
        source_owner_keys.reserve(s_source_owners.size());
        for (const auto &[owner_key, owner] : s_source_owners)
        {
            (void)owner;
            source_owner_keys.push_back(owner_key);
        }
        for (const String &owner_key : source_owner_keys)
            ReleaseSourceOwner(owner_key);
    }
}
