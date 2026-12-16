#pragma once

#include "LiveLinkCommandQueue.h"
#include "Framework/Core/Types.h"
#include <atomic>
#include <thread>
#include <deque>
#include <mutex>
#include <string>

namespace Ailu
{
    struct LiveLinkConnectionState
    {
        u64 _epoch = 0u;
        bool _connected = false;
        bool _control_supported = false;
        bool _sync_modes_supported = false;
    };

    class LiveLinkServer final
    {
    public:
        LiveLinkServer() = default;
        ~LiveLinkServer();
        LiveLinkServer(const LiveLinkServer&) = delete;
        LiveLinkServer& operator=(const LiveLinkServer&) = delete;

        bool Start(u16 port = 17777u);
        void Stop() noexcept;
        bool TryPopCommand(LiveLinkCommand& command);
        LiveLinkConnectionState ConnectionState();
        bool QueueControlRequest(u64 epoch, const std::string& payload);
        LiveLinkCommandQueue::Diagnostics SnapshotDiagnostics(bool reset = false) { return _commands.SnapshotDiagnostics(reset); }

    private:
        void WorkerMain() noexcept;
        void ProcessClient(unsigned long long client_socket) noexcept;
        bool SendPendingControls(unsigned long long client_socket) noexcept;
        void SetConnection(bool connected, bool control_supported = false, bool sync_modes_supported = false);

        std::atomic<bool> _stopping{false};
        std::atomic<unsigned long long> _listen_socket{~0ull};
        std::atomic<unsigned long long> _client_socket{~0ull};
        std::thread _worker;
        LiveLinkCommandQueue _commands;
        bool _winsock_started = false;
        std::mutex _control_mutex;
        LiveLinkConnectionState _connection;
        struct OutgoingControl
        {
            u64 _epoch = 0u;
            std::string _payload;
        };
        std::deque<OutgoingControl> _outgoing_controls;
        u64 _outgoing_sequence = 0u;
    };
}
