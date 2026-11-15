#include "Automation/AgentSessionClient.h"

#include <algorithm>
#include <format>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            String ReadStringMember(const AutomationObject &object, const char *key)
            {
                const auto it = object.find(key);
                return it != object.end() && it->second.IsString() ? it->second.AsString() : String{};
            }

            bool IsDestructivePermission(EAutomationPermission permission)
            {
                return permission == EAutomationPermission::kDestructiveWrite ||
                       permission == EAutomationPermission::kExternalEffect;
            }
        }// namespace

        bool AgentSessionClient::PluginAvailable() const
        {
            return _registry != nullptr && _registry->Find("agent.session.state") != nullptr;
        }

        AutomationResult AgentSessionClient::InvokeMethod(StringView method, const AutomationObject &arguments,
                                                          AutomationPermissionSet policy) const
        {
            if (_registry == nullptr)
                return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "automation registry is unavailable");
            AutomationRequestContext request_context;
            request_context._caller = "agent-dock";
            request_context._interactive = true;
            EditorAutomationContext context;
            context._request = &request_context;
            context._policy = &policy;
            context._registry = _registry;
            return _registry->Invoke(method, context, arguments);
        }

        bool AgentSessionClient::Refresh()
        {
            _sessions.clear();
            _last_error.clear();
            if (!PluginAvailable())
            {
                _selected_session_id.clear();
                _last_error = "AiluAgentPlugin is not loaded";
                return false;
            }

            const AutomationResult result = InvokeMethod("agent.session.state", AutomationObject{},
                                                        AutomationPermissionSet::ReadOnly());
            if (!result._success)
            {
                _last_error = result._error._message;
                return false;
            }
            ParseState(result._data);
            return true;
        }

        void AgentSessionClient::ResolveStepPermission(AgentPlanStep &step) const
        {
            step._permission = "unknown";
            step._destructive = true;
            step._undoable = false;
            if (_registry == nullptr)
                return;
            const AutomationMethodDesc *desc = _registry->Find(step._operation);
            if (desc == nullptr)
                return;
            switch (desc->_permission)
            {
                case EAutomationPermission::kReadOnly:
                    step._permission = "read_only";
                    step._destructive = false;
                    step._undoable = true;
                    break;
                case EAutomationPermission::kSafeWrite:
                    step._permission = "safe_write";
                    step._destructive = false;
                    step._undoable = true;
                    break;
                case EAutomationPermission::kDestructiveWrite:
                    step._permission = "destructive_write";
                    step._destructive = true;
                    step._undoable = false;
                    break;
                case EAutomationPermission::kExternalEffect:
                    step._permission = "external_effect";
                    step._destructive = true;
                    step._undoable = false;
                    break;
            }
        }

        void AgentSessionClient::ParseState(const AutomationValue &value)
        {
            if (!value.IsObject())
                return;
            const AutomationObject &root = value.AsObject();
            if (const auto revision_it = root.find("revision");
                revision_it != root.end() && revision_it->second.IsInt())
                _revision = revision_it->second.AsUInt();
            const auto sessions_it = root.find("sessions");
            if (sessions_it == root.end() || !sessions_it->second.IsArray())
                return;

            for (const AutomationValue &session_value : sessions_it->second.AsArray())
            {
                if (_sessions.size() >= 8u)
                    break;
                if (!session_value.IsObject())
                    continue;
                const AutomationObject &session_object = session_value.AsObject();
                AgentSessionView session;
                session._session_id = ReadStringMember(session_object, "session_id");
                session._state = ReadStringMember(session_object, "state");
                session._request = ReadStringMember(session_object, "request");
                session._agent = ReadStringMember(session_object, "agent");
                session._response = ReadStringMember(session_object, "response");
                if (const auto revision_it = session_object.find("revision");
                    revision_it != session_object.end() && revision_it->second.IsInt())
                    session._revision = revision_it->second.AsUInt();

                if (const auto steps_it = session_object.find("steps");
                    steps_it != session_object.end() && steps_it->second.IsArray())
                {
                    for (const AutomationValue &step_value : steps_it->second.AsArray())
                    {
                        if (session._steps.size() >= 32u)
                            break;
                        if (!step_value.IsObject())
                            continue;
                        const AutomationObject &step_object = step_value.AsObject();
                        AgentPlanStep step;
                        step._operation = ReadStringMember(step_object, "operation");
                        step._summary = ReadStringMember(step_object, "summary");
                        if (const auto arguments_it = step_object.find("arguments");
                            arguments_it != step_object.end())
                        {
                            step._arguments = arguments_it->second.IsObject()
                                                  ? arguments_it->second
                                                  : AutomationValue(AutomationObject{});
                        }
                        else
                        {
                            step._arguments = AutomationValue(AutomationObject{});
                        }
                        if (const auto artifacts_it = step_object.find("artifacts");
                            artifacts_it != step_object.end() && artifacts_it->second.IsArray())
                        {
                            for (const AutomationValue &artifact_value : artifacts_it->second.AsArray())
                            {
                                if (!artifact_value.IsObject())
                                    continue;
                                const AutomationObject &artifact = artifact_value.AsObject();
                                const String kind = ReadStringMember(artifact, "kind");
                                const String path = ReadStringMember(artifact, "path");
                                const String run_id = ReadStringMember(artifact, "run_id");
                                u64 capture_id = 0u;
                                if (const auto capture_it = artifact.find("capture_id");
                                    capture_it != artifact.end() && capture_it->second.IsInt())
                                    capture_id = capture_it->second.AsUInt();
                                String label = kind.empty() ? String("artifact") : kind;
                                if (capture_id != 0u)
                                    label += std::format(" #{}", capture_id);
                                if (!run_id.empty())
                                    label += std::format(" run={}", run_id);
                                if (!path.empty())
                                    label += std::format(" {}", path);
                                step._artifact_labels.emplace_back(std::move(label));
                                if (!path.empty())
                                    step._artifact_paths.emplace_back(path);
                            }
                        }
                        ResolveStepPermission(step);
                        session._steps.emplace_back(std::move(step));
                    }
                }
                _sessions.emplace_back(std::move(session));
            }

            const AgentSessionView *selected = Selected();
            if (selected != nullptr)
                return;
            auto preferred = std::find_if(_sessions.begin(), _sessions.end(), [](const AgentSessionView &session)
                                          { return session._state == "needs_approval"; });
            if (preferred == _sessions.end())
                preferred = _sessions.begin();
            _selected_session_id = preferred != _sessions.end() ? preferred->_session_id : String{};
        }

        const AgentSessionView *AgentSessionClient::Selected() const
        {
            const auto it = std::find_if(_sessions.begin(), _sessions.end(), [this](const AgentSessionView &session)
                                         { return session._session_id == _selected_session_id; });
            return it != _sessions.end() ? &*it : nullptr;
        }

        bool AgentSessionClient::Select(StringView session_id)
        {
            const auto it = std::find_if(_sessions.begin(), _sessions.end(), [session_id](const AgentSessionView &session)
                                         { return session._session_id == session_id; });
            if (it == _sessions.end())
                return false;
            _selected_session_id = it->_session_id;
            return true;
        }

        bool AgentSessionClient::HasPendingApproval() const
        {
            const AgentSessionView *selected = Selected();
            return selected != nullptr && selected->_state == "needs_approval";
        }

        bool AgentSessionClient::HasDestructiveSteps() const
        {
            const AgentSessionView *selected = Selected();
            if (selected == nullptr)
                return false;
            return std::any_of(selected->_steps.begin(), selected->_steps.end(),
                               [](const AgentPlanStep &step) { return step._destructive; });
        }

        AutomationResult AgentSessionClient::Apply(bool allow_destructive)
        {
            const AgentSessionView *selected = Selected();
            if (selected == nullptr)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "no agent session is selected");
            if (selected->_state != "needs_approval")
                return AutomationResult::Fail(AutomationErrors::kCommandFailed,
                                              std::format("session state '{}' does not require approval", selected->_state));
            if (_registry == nullptr)
                return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "automation registry is unavailable");
            const String session_id = selected->_session_id;
            const size_t step_count = selected->_steps.size();

            for (const AgentPlanStep &step : selected->_steps)
            {
                if (_registry->Find(step._operation) == nullptr)
                    return AutomationResult::Fail(AutomationErrors::kActionNotFound,
                                                  std::format("step operation '{}' is not registered", step._operation));
                if (step._destructive && !allow_destructive)
                    return AutomationResult::Fail(
                        AutomationErrors::kApprovalRequired,
                        std::format("step '{}' requires explicit destructive approval", step._operation));
            }

            AutomationArray results;
            u32 executed = 0u;
            bool all_success = true;
            for (size_t index = 0u; index < selected->_steps.size(); ++index)
            {
                const AgentPlanStep &step = selected->_steps[index];
                const AutomationObject arguments = step._arguments.IsObject() ? step._arguments.AsObject()
                                                                               : AutomationObject{};
                const AutomationResult result = InvokeMethod(step._operation, arguments, AutomationPermissionSet::All());
                AutomationObject entry;
                entry.emplace("index", AutomationValue(static_cast<i64>(index)));
                entry.emplace("operation", AutomationValue(step._operation));
                entry.emplace("success", AutomationValue(result._success));
                if (!result._success)
                {
                    entry.emplace("error_code", AutomationValue(result._error._code));
                    entry.emplace("error_message", AutomationValue(result._error._message));
                }
                else if (!result._data.IsNull())
                {
                    entry.emplace("data", result._data);
                }
                results.emplace_back(AutomationValue(std::move(entry)));
                ++executed;
                if (!result._success)
                {
                    all_success = false;
                    break;
                }
            }

            AutomationObject complete_arguments;
            complete_arguments.emplace("session_id", AutomationValue(session_id));
            complete_arguments.emplace("success", AutomationValue(all_success));
            complete_arguments.emplace("results", AutomationValue(results));
            complete_arguments.emplace("response", AutomationValue(std::format(
                "Applied {}/{} step(s) from the Agent dock", executed, step_count)));
            const AutomationResult complete_result = InvokeMethod("agent.session.complete", complete_arguments,
                                                                  AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
            if (!complete_result._success)
            {
                _last_error = complete_result._error._message;
            }
            Refresh();
            AutomationObject summary;
            summary.emplace("session_id", AutomationValue(session_id));
            summary.emplace("executed", AutomationValue(executed));
            summary.emplace("success", AutomationValue(all_success));
            summary.emplace("results", AutomationValue(std::move(results)));
            return AutomationResult::Ok(AutomationValue(std::move(summary)));
        }

        AutomationResult AgentSessionClient::Reject(StringView reason)
        {
            const AgentSessionView *selected = Selected();
            if (selected == nullptr)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "no agent session is selected");
            AutomationObject arguments;
            arguments.emplace("session_id", AutomationValue(selected->_session_id));
            arguments.emplace("reason", AutomationValue(String(reason)));
            const AutomationResult result = InvokeMethod("agent.session.reject", arguments,
                                                         AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
            Refresh();
            return result;
        }

        AutomationResult AgentSessionClient::Cancel(StringView reason)
        {
            const AgentSessionView *selected = Selected();
            if (selected == nullptr)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "no agent session is selected");
            AutomationObject arguments;
            arguments.emplace("session_id", AutomationValue(selected->_session_id));
            arguments.emplace("reason", AutomationValue(String(reason)));
            const AutomationResult result = InvokeMethod("agent.session.cancel", arguments,
                                                         AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
            Refresh();
            return result;
        }
    }// namespace Editor
}// namespace Ailu
