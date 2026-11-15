#pragma once
#ifndef __AUTOMATION_PIPE_SERVER_H__
#define __AUTOMATION_PIPE_SERVER_H__

#include "Automation/AutomationTypes.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/String.h"

#include <atomic>
#include <thread>

namespace Ailu
{
    namespace Editor
    {
        class EditorAutomationService;

        // Named-pipe transport. Accepts one client connection at a time, reads
        // length-prefixed JSON request messages, submits them to the automation
        // service and writes the JSON result back. The worker thread only touches
        // JSON and the service queue, never engine objects.
        class AutomationPipeServer final : public NonCopyable
        {
        public:
            ~AutomationPipeServer();

            // policy is host-issued; pipe requests can never elevate it.
            void Initialize(EditorAutomationService &service, AutomationPermissionSet policy,
                            i64 request_timeout_seconds = 30);
            void Finalize();

            const String &PipeName() const { return _pipe_name; }
            const String &SessionId() const { return _session_id; }
            bool IsRunning() const { return _running.load(); }

            // Framing helpers (u32 little-endian length prefix + UTF-8 payload).
            static bool WriteMessage(void *pipe_handle, const String &payload);
            static bool ReadMessage(void *pipe_handle, String &payload);

        private:
            void ServerLoop();
            void HandleConnection(void *pipe_handle);

        private:
            EditorAutomationService *_service = nullptr;
            AutomationPermissionSet _policy;
            i64 _request_timeout_seconds = 30;
            String _pipe_name;
            String _session_id;
            std::thread _thread;
            std::atomic<bool> _running = false;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_PIPE_SERVER_H__
