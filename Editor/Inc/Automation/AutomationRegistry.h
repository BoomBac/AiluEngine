#pragma once
#ifndef __AUTOMATION_REGISTRY_H__
#define __AUTOMATION_REGISTRY_H__

#include "Automation/AutomationTypes.h"
#include "Framework/Common/NonCopyable.h"

#include <functional>

namespace Ailu
{
    namespace Editor
    {
        class EditorAutomationRegistry;

        // Context handed to every automation handler. _policy is issued by the
        // trusted host/transport; a missing policy means read-only.
        struct EditorAutomationContext
        {
            const AutomationRequestContext *_request = nullptr;
            const AutomationPermissionSet *_policy = nullptr;
            EditorAutomationRegistry *_registry = nullptr;
        };

        struct AutomationMethodDesc
        {
            String _name;
            String _description;
            u32 _version = 1u;
            EAutomationPermission _permission = EAutomationPermission::kReadOnly;
            EAutomationRunMode _run_mode = EAutomationRunMode::kAny;
            bool _requires_frontend_upload = false;
            AutomationSchema _input_schema;
            AutomationSchema _output_schema;
            bool _strict_input = false;
        };

        using AutomationHandler = std::function<AutomationResult(
            EditorAutomationContext &,
            const AutomationObject &)>;

        using MethodVisitor = std::function<void(const AutomationMethodDesc &desc)>;

        // Holds method -> handler registrations. A single method description is
        // shared between invocation and MCP tool-schema generation. Invoke is
        // the only execution gateway: it validates the trusted permission set
        // and the declared argument schema before the handler runs.
        class EditorAutomationRegistry final : public NonCopyable
        {
        public:
            bool Register(String method, AutomationMethodDesc desc, AutomationHandler handler);
            bool Unregister(StringView method);

            const AutomationMethodDesc *Find(StringView method) const;
            bool Contains(StringView method) const;
            AutomationResult Invoke(StringView method, EditorAutomationContext &context, const AutomationObject &arguments) const;
            void ForEachMethod(const MethodVisitor &visitor) const;
            u64 Revision() const { return _revision; }

        private:
            struct MethodEntry
            {
                AutomationMethodDesc _desc;
                AutomationHandler _handler;
            };

            HashMap<String, MethodEntry> _methods;
            u64 _revision = 1u;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_REGISTRY_H__
