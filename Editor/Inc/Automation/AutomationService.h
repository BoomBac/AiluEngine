#pragma once
#ifndef __AUTOMATION_SERVICE_H__
#define __AUTOMATION_SERVICE_H__

#include "Automation/AutomationRegistry.h"
#include "Automation/AutomationTypes.h"
#include "Automation/ConcurrentQueue.h"
#include "Framework/Common/NonCopyable.h"

#include <atomic>
#include <future>
#include <memory>

namespace Ailu
{
    namespace Editor
    {
        struct PendingAutomationRequest
        {
            AutomationRequest _request;
            AutomationPermissionSet _policy;
            std::shared_ptr<std::promise<AutomationResult>> _promise;
        };

        // Receives requests from transport threads, queues them, executes them on
        // the editor main thread during Tick() and completes the caller's future.
        class EditorAutomationService final : public NonCopyable
        {
        public:
            void Initialize();
            void Finalize();
            void Tick();
            void TickFrontend();

            // The trusted caller must supply its host-issued permission set.
            std::future<AutomationResult> Submit(AutomationRequest request, AutomationPermissionSet policy);

            EditorAutomationRegistry &Registry() { return _registry; }
            bool IsReady() const { return _is_initialized.load() && !_is_shutting_down.load(); }
            u32 PendingCount() const { return static_cast<u32>(_pending_requests.Size() + _frontend_requests.Size()); }

        private:
            void DrainRequests(bool frontend = false);
            AutomationResult Execute(const AutomationRequest &request, const AutomationPermissionSet &policy);

        private:
            EditorAutomationRegistry _registry;
            ConcurrentQueue<PendingAutomationRequest> _pending_requests;
            ConcurrentQueue<PendingAutomationRequest> _frontend_requests;
            std::atomic<bool> _is_initialized{false};
            std::atomic<bool> _is_shutting_down{false};
            u32 _max_requests_per_tick = 16u;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_SERVICE_H__
