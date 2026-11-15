#pragma once
#ifndef __AGENT_SESSION_CLIENT_H__
#define __AGENT_SESSION_CLIENT_H__

#include "Automation/AutomationRegistry.h"
#include "Framework/Common/NonCopyable.h"

namespace Ailu
{
    namespace Editor
    {
        // One bounded plan step as reported by the optional AiluAgentPlugin.
        struct AgentPlanStep
        {
            String _operation;
            String _summary;
            AutomationValue _arguments;
            String _permission;
            bool _destructive = false;
            bool _undoable = true;
            Vector<String> _artifact_labels;
            Vector<String> _artifact_paths;
        };

        struct AgentSessionView
        {
            String _session_id;
            String _state;
            String _request;
            String _agent;
            String _response;
            u64 _revision = 0u;
            Vector<AgentPlanStep> _steps;
        };

        // Editor-side adapter for agent.session.*. It validates methods against
        // the Automation registry and executes an approved plan through the same
        // trusted gateway used by the built-in assistant. The plugin remains a
        // bounded JSON state store; no Editor pointer crosses the DLL boundary.
        class AgentSessionClient final : public NonCopyable
        {
        public:
            void SetRegistry(EditorAutomationRegistry *registry) { _registry = registry; }

            bool PluginAvailable() const;
            bool Refresh();
            const Vector<AgentSessionView> &Sessions() const { return _sessions; }
            const AgentSessionView *Selected() const;
            bool Select(StringView session_id);

            bool HasPendingApproval() const;
            bool HasDestructiveSteps() const;
            [[nodiscard]] const String &LastError() const { return _last_error; }
            [[nodiscard]] u64 Revision() const { return _revision; }
            [[nodiscard]] const String &SelectedSessionId() const { return _selected_session_id; }

            // Applies the selected pending plan step by step. Destructive or
            // external steps require allow_destructive; the default is false.
            AutomationResult Apply(bool allow_destructive);
            AutomationResult Reject(StringView reason);
            AutomationResult Cancel(StringView reason);

        private:
            AutomationResult InvokeMethod(StringView method, const AutomationObject &arguments,
                                          AutomationPermissionSet policy) const;
            void ParseState(const AutomationValue &value);
            void ResolveStepPermission(AgentPlanStep &step) const;

            EditorAutomationRegistry *_registry = nullptr;
            Vector<AgentSessionView> _sessions;
            String _selected_session_id;
            String _last_error;
            u64 _revision = 0u;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AGENT_SESSION_CLIENT_H__
