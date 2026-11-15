#pragma once
#ifndef __PLUGIN_AUTOMATION_HOST_H__
#define __PLUGIN_AUTOMATION_HOST_H__

#include "Automation/AutomationRegistry.h"
#include "Framework/Plugin/PluginApi.h"

namespace Ailu
{
    namespace Editor
    {
        // Host-side adapter between Engine PluginManager and EditorAutomationRegistry.
        // It owns only Engine strings/handles; plugin callbacks are removed before DLL unload.
        class EditorPluginAutomationHost final : public IPluginAutomationService
        {
        public:
            explicit EditorPluginAutomationHost(EditorAutomationRegistry &registry);
            ~EditorPluginAutomationHost() override;

            u64 RegisterAutomationMethod(u64 owner_token, const char *method, const char *description,
                                         EPluginAutomationPermission permission,
                                         PluginAutomationHandler handler, void *user_data) noexcept override;
            bool UnregisterAutomationMethod(u64 owner_token, u64 registration) noexcept override;
            u64 AutomationRegistryRevision() const noexcept override;

            // Safety valve for host shutdown; PluginManager normally releases every method first.
            void UnregisterAll();

        private:
            struct Entry
            {
                u64 _owner = 0u;
                String _method;
            };

            EditorAutomationRegistry &_registry;
            HashMap<u64, Entry> _entries;
            u64 _next_handle = 1u;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__PLUGIN_AUTOMATION_HOST_H__
