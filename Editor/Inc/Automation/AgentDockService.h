#pragma once
#ifndef __AGENT_DOCK_SERVICE_H__
#define __AGENT_DOCK_SERVICE_H__

#include "Automation/AutomationRegistry.h"
#include "Framework/Common/NonCopyable.h"

namespace Ailu
{
    namespace Editor
    {
        class DockWindow;

        // Adds/removes the core-owned Agent dock in response to the optional
        // AiluAgentPlugin exposing agent.session.*. It never owns plugin state.
        class AgentDockService final : public NonCopyable
        {
        public:
            void SetRegistry(EditorAutomationRegistry *registry) { _registry = registry; }
            void Tick();
            void Shutdown();

        private:
            void RemoveDock(bool synchronous);

            EditorAutomationRegistry *_registry = nullptr;
            DockWindow *_dock = nullptr; // Owned by DockManager; never retained across removal.
            String _dock_id;
            bool _removal_pending = false;
            bool _last_desired = false;
            bool _add_requested = false;
            bool _remove_requested = false;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AGENT_DOCK_SERVICE_H__
