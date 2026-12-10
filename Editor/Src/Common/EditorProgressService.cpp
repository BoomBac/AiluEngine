#include "Common/EditorProgressService.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/GraphicsPipelineStateObject.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <limits>

namespace Ailu::Editor
{
    using ProgressClock = std::chrono::steady_clock;
    struct ProgressTask
    {
        u64 _id = 0;
        String _title;
        String _message;
        bool _can_cancel = false;
        std::atomic<u64> _completed{0}, _total{0};
        std::atomic<EProgressState> _state{EProgressState::kRunning};
        std::atomic<bool> _cancel_requested{false};
        mutable std::mutex _mutex;
        ProgressClock::time_point _finished_at{};
    };
    namespace
    {
        bool IsActive(EProgressState state) { return state == EProgressState::kRunning || state == EProgressState::kCancelling; }
        void RequestCancellation(ProgressTask &task)
        {
            std::lock_guard lock(task._mutex);
            if (IsActive(task._state.load()))
            {
                task._cancel_requested.store(true);
                task._state.store(EProgressState::kCancelling);
            }
        }
    }
    void EditorProgressHandle::SetTotal(u64 total)
    {
        if (!_task) return;
        std::lock_guard lock(_task->_mutex);
        if (IsActive(_task->_state.load())) _task->_total.store(total);
    }
    void EditorProgressHandle::SetCompleted(u64 completed)
    {
        if (!_task) return;
        std::lock_guard lock(_task->_mutex);
        if (IsActive(_task->_state.load())) _task->_completed.store(completed);
    }
    void EditorProgressHandle::Advance(u64 count)
    {
        if (!_task) return;
        std::lock_guard lock(_task->_mutex);
        if (!IsActive(_task->_state.load())) return;
        const u64 completed = _task->_completed.load();
        _task->_completed.store(completed + std::min(count, std::numeric_limits<u64>::max() - completed));
    }
    void EditorProgressHandle::SetMessage(StringView message)
    {
        if (!_task) return;
        std::lock_guard lock(_task->_mutex);
        if (IsActive(_task->_state.load())) _task->_message.assign(message);
    }
    bool EditorProgressHandle::IsCancellationRequested() const { return _task && _task->_cancel_requested.load(); }
    u64 EditorProgressHandle::Id() const { return _task ? _task->_id : 0; }
    void EditorProgressHandle::Finish(EProgressState state, StringView reason)
    {
        if (!_task) return;
        std::lock_guard lock(_task->_mutex);
        if (!IsActive(_task->_state.load())) return;
        if (state == EProgressState::kFailed) _task->_message.assign(reason);
        _task->_finished_at = ProgressClock::now();
        _task->_state.store(state);
    }
    void EditorProgressHandle::Complete() { Finish(EProgressState::kCompleted); }
    void EditorProgressHandle::Fail(StringView reason) { Finish(EProgressState::kFailed, reason); }
    void EditorProgressHandle::Cancel() { Finish(EProgressState::kCancelled); }
    EditorProgressService::~EditorProgressService() { Shutdown(); }
    EditorProgressHandle EditorProgressService::BeginTask(StringView title, u64 total, bool can_cancel)
    {
        std::lock_guard lock(_mutex);
        if (!_accepting) return {};
        auto task = std::make_shared<ProgressTask>();
        task->_id = _next_id++;
        task->_title.assign(title);
        task->_total.store(total);
        task->_can_cancel = can_cancel;
        _tasks.push_back(task);
        return EditorProgressHandle(std::move(task));
    }
    void EditorProgressService::TrackAssetLoad(const AssetLoadTicket &ticket, StringView title)
    {
        if (!ticket)
            return;
        auto progress = BeginTask(title);
        if (!progress.Id())
            return;
        progress.SetMessage("Queued");
        std::lock_guard lock(_mutex);
        _asset_load_pollers.emplace_back([ticket, progress]() mutable
        {
            const String asset_id = ticket._guid.ToString();
            try
            {
                const auto status = AssetSystem::Get().QueryLoad(ticket);
                switch (status._state)
                {
                case EAssetRequestState::kQueued:
                    progress.SetMessage(std::format("Queued {}", asset_id));
                    return false;
                case EAssetRequestState::kLoading:
                    progress.SetMessage(std::format("Loading {}", asset_id));
                    return false;
                case EAssetRequestState::kReady:
                    progress.Complete();
                    return true;
                case EAssetRequestState::kFailed:
                    progress.Fail(status._error.empty() ? "Asset load failed" : status._error);
                    return true;
                case EAssetRequestState::kCancelled:
                    progress.Cancel();
                    return true;
                }
            }
            catch (const std::exception &error)
            {
                progress.Fail(error.what());
                return true;
            }
            progress.Fail("Unknown asset load state");
            return true;
        });
    }
    void EditorProgressService::RequestCancel(u64 task_id)
    {
        std::shared_ptr<ProgressTask> task;
        {
            std::lock_guard lock(_mutex);
            for (const auto &candidate : _tasks) if (candidate->_id == task_id) { task = candidate; break; }
        }
        if (task && task->_can_cancel) RequestCancellation(*task);
    }
    void EditorProgressService::DismissTask(u64 task_id)
    {
        std::lock_guard lock(_mutex);
        std::erase_if(_tasks, [task_id](const auto &task) { return task->_id == task_id && !IsActive(task->_state.load()); });
    }
    void EditorProgressService::GetSnapshots(Vector<ProgressSnapshot> &out_snapshots) const
    {
        Vector<std::shared_ptr<ProgressTask>> tasks;
        {
            std::lock_guard lock(_mutex);
            if (_tasks.empty()) { out_snapshots.clear(); return; }
            tasks = _tasks;
        }
        out_snapshots.resize(tasks.size());
        for (size_t index = 0; index < tasks.size(); ++index)
        {
            const auto &task = tasks[index];
            std::lock_guard lock(task->_mutex);
            out_snapshots[index] = {task->_id, task->_title, task->_message, task->_completed.load(), task->_total.load(),
                task->_state.load(), task->_can_cancel};
        }
    }
    void EditorProgressService::Tick(f32 delta_time)
    {
        (void)delta_time;
        {
            std::lock_guard lock(_mutex);
            std::erase_if(_asset_load_pollers, [](auto &poll) { return poll(); });
        }
        Render::PsoPrewarmStats prewarm_stats;
        if (auto *pso_manager = Render::GraphicsPipelineStateMgr::TryGet(); pso_manager != nullptr)
            prewarm_stats = pso_manager->GetPrewarmStats();
        bool start_prewarm_task = false;
        {
            std::lock_guard lock(_mutex);
            start_prewarm_task = prewarm_stats._seen_count != 0u && !_pso_prewarm_active && !prewarm_stats._complete;
        }
        if (start_prewarm_task)
        {
            auto progress = BeginTask("PSO recipe prewarm", prewarm_stats._seen_count);
            if (progress.Id())
            {
                std::lock_guard lock(_mutex);
                if (!_pso_prewarm_active)
                {
                    _pso_prewarm_progress = progress;
                    _pso_prewarm_active = true;
                }
            }
        }
        EditorProgressHandle prewarm_progress;
        bool prewarm_active = false;
        {
            std::lock_guard lock(_mutex);
            prewarm_progress = _pso_prewarm_progress;
            prewarm_active = _pso_prewarm_active;
        }
        if (prewarm_active)
        {
            const u64 completed = std::min(prewarm_stats._seen_count,
                prewarm_stats._ready_count + prewarm_stats._stale_count + prewarm_stats._failed_count);
            prewarm_progress.SetTotal(prewarm_stats._seen_count);
            prewarm_progress.SetCompleted(completed);
            prewarm_progress.SetMessage(std::format("Ready {} / {} | queued {}", completed, prewarm_stats._seen_count,
                                                     prewarm_stats._queued_count));
            if (prewarm_stats._complete)
            {
                prewarm_progress.SetCompleted(prewarm_stats._seen_count);
                const String summary = std::format("{} ready, {} stale, {} failed", prewarm_stats._ready_count,
                                                   prewarm_stats._stale_count, prewarm_stats._failed_count);
                prewarm_progress.SetMessage(summary);
                prewarm_stats._failed_count == 0u ? prewarm_progress.Complete() : prewarm_progress.Fail(summary);
                std::lock_guard lock(_mutex);
                _pso_prewarm_active = false;
            }
        }
        const auto now = ProgressClock::now();
        std::lock_guard lock(_mutex);
        std::erase_if(_tasks, [now](const auto &task)
        {
            std::lock_guard task_lock(task->_mutex);
            const auto state = task->_state.load();
            return (state == EProgressState::kCompleted || state == EProgressState::kCancelled) &&
                now - task->_finished_at >= std::chrono::seconds(2);
        });
        constexpr size_t kMaxFailures = 16;
        size_t failure_count = 0;
        for (const auto &task : _tasks) if (task->_state.load() == EProgressState::kFailed) ++failure_count;
        std::erase_if(_tasks, [&failure_count](const auto &task)
        {
            if (failure_count <= kMaxFailures || task->_state.load() != EProgressState::kFailed) return false;
            --failure_count;
            return true;
        });
    }
    void EditorProgressService::Shutdown()
    {
        Vector<std::shared_ptr<ProgressTask>> tasks;
        {
            std::lock_guard lock(_mutex);
            _accepting = false;
            tasks.swap(_tasks);
            _asset_load_pollers.clear();
            _pso_prewarm_active = false;
        }
        for (const auto &task : tasks) RequestCancellation(*task);
    }
}
