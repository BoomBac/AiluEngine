#pragma once

#include "LiveLinkCommandQueue.h"
#include "Framework/Common/Profiler.h"
#include <filesystem>

namespace Ailu
{
    // Owned by the plugin and used only by its Main-thread lifecycle. It never waits for GPU work.
    class LiveLinkDiagnostics final
    {
    public:
        ~LiveLinkDiagnostics();
        void Begin(const LiveLinkCommand &command) noexcept;
        void BeforeApply(const LiveLinkCommand &command) noexcept;
        void AfterApply(const LiveLinkCommand &command, bool success, u64 apply_us, u64 queue_wait_us) noexcept;
        void TickBoundary(const LiveLinkCommandQueue::Diagnostics &queue) noexcept;
        void TickFinished(u64 duration_us, u32 budget_ms, bool had_commands) noexcept;
        void UpdateQueue(const LiveLinkCommandQueue::Diagnostics &queue) noexcept { _queue = queue; }
        void Finish(const char *status, const char *reason) noexcept;
        bool Active() const noexcept { return _active; }
    private:
        void Write(bool force = false) noexcept;
        CpuDiagnosticCollector _collector;
        CpuDiagnosticCollector *_previous_collector = nullptr;
        LiveLinkCommandQueue::Diagnostics _queue;
        std::map<unsigned short, CpuDiagnosticCollector::Phase> _message_types;
        std::filesystem::path _output_path;
        std::string _run_id;
        std::string _session_guid;
        std::string _mode = "unavailable";
        std::string _status;
        std::string _reason;
        std::string _start_utc;
        std::string _end_utc;
        std::chrono::steady_clock::time_point _started{};
        std::chrono::steady_clock::time_point _received{};
        std::chrono::steady_clock::time_point _last_write{};
        u64 _end_applied_us = 0u;
        u64 _maintenance_boundary_us = 0u;
        u64 _receive_us = 0u;
        u64 _queue_wait_us = 0u;
        bool _active = false;
        bool _matched_run_id = false;
        bool _begin_applied = false;
        bool _end_applied = false;
        bool _failed = false;
        bool _has_expensive_checkpoint = false;
    };
}
