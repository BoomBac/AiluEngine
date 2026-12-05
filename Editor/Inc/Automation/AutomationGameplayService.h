#pragma once
#ifndef __AUTOMATION_GAMEPLAY_SERVICE_H__
#define __AUTOMATION_GAMEPLAY_SERVICE_H__

#include "Automation/AutomationRegistry.h"
#include "Framework/Common/NonCopyable.h"
#include "Input/InputTypes.h"

namespace Ailu
{
    class GameplayRunSession;
    class InputActionMap;
    class InputContext;

    namespace Editor
    {
        class ViewCaptureService;

        // M3 adapter: exposes the Engine deterministic run session through
        // Automation/MCP and owns the harness action map + probe system.
        class AutomationGameplayService final : public NonCopyable
        {
        public:
            AutomationGameplayService(GameplayRunSession &session, ViewCaptureService *view_capture);
            ~AutomationGameplayService();

            void Register(EditorAutomationRegistry &registry);
            void Shutdown();

        private:
            AutomationResult HandleStart(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandleStep(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandlePause(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandleResume(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandleInput(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandleStatus(EditorAutomationContext &context, const AutomationObject &arguments) const;
            AutomationResult HandleSnapshot(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandlePhysicsQuery(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult AssertPhysics(const AutomationObject &assertion);
            AutomationResult AssertAnimation(const AutomationObject &assertion);
            AutomationResult HandleAssert(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandleCapture(EditorAutomationContext &context, const AutomationObject &arguments);
            AutomationResult HandleStop(EditorAutomationContext &context, const AutomationObject &arguments);

            bool InstallHarnessInput(String &error);
            void RemoveHarnessInput();
            bool RegisterProbeSystem(String &error);
            void RefreshLogSequence();
            AutomationValue BuildStatus() const;
            u32 CountErrorsSinceRunStart() const;

            struct HarnessActionSpec
            {
                String _name;
                EInputValueType _type = EInputValueType::kButton;
            };

            bool ParseHarnessActions(const AutomationObject &arguments, String &error);
            void SetDefaultHarnessActions();

            GameplayRunSession &_session;
            ViewCaptureService *_view_capture = nullptr;
            Vector<HarnessActionSpec> _harness_actions;
            Ref<InputActionMap> _harness_map;
            Ref<InputContext> _harness_context;
            bool _input_installed = false;
            u64 _run_start_log_sequence = 0u;
            u64 _last_gameplay_capture_id = 0u;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_GAMEPLAY_SERVICE_H__
