#include "Render/PsoCompiler.h"
#include <algorithm>
#ifdef _WIN32
#include <Windows.h>
#endif

namespace Ailu::Render
{
    PsoCompiler::PsoCompiler(u32 max_concurrent) : _max_concurrent(std::clamp(max_concurrent, 1u, 16u))
    {
        try
        {
            for (u32 index = 0; index < _max_concurrent; ++index) _workers.emplace_back([this] { Run(); });
        }
        catch (...) { Shutdown(); throw; }
    }

    PsoCompiler::~PsoCompiler() { Shutdown(); }

    void PsoCompiler::Enqueue(Work work, bool asynchronous)
    {
        {
            std::lock_guard lock(_mutex);
            if (_closed) { work._cancel(); return; }
            ++_stats._submitted[static_cast<u8>(work._type)];
            if (asynchronous)
            {
                _pending.emplace_back(std::move(work));
                _wake.notify_one();
                return;
            }
            ++_synchronous;
        }
        Execute(work);
        std::lock_guard lock(_mutex);
        --_synchronous;
        _completion.notify_all();
    }

    void PsoCompiler::Execute(Work &work)
    {
        {
            std::lock_guard lock(_mutex);
            _stats._max_running = std::max(_stats._max_running, ++_stats._running);
        }
        const bool succeeded = work._run();
        std::lock_guard lock(_mutex);
        --_stats._running;
        if (succeeded) ++_stats._completed;
        else ++_stats._failed;
    }

    void PsoCompiler::Run()
    {
#ifdef _WIN32
        SetThreadDescription(GetCurrentThread(), L"PsoCompiler");
#endif
        for (;;)
        {
            Work work;
            {
                std::unique_lock lock(_mutex);
                _wake.wait(lock, [this] { return _closed || !_pending.empty(); });
                if (_pending.empty()) return;
                auto next = std::find_if(_pending.begin(), _pending.end(), [](const Work &pending)
                { return pending._required->load(std::memory_order_relaxed); });
                if (next == _pending.end()) next = _pending.begin();
                work = std::move(*next);
                _pending.erase(next);
            }
            Execute(work);
        }
    }

    void PsoCompiler::Shutdown()
    {
        std::lock_guard shutdown_lock(_shutdown_mutex);
        {
            std::unique_lock lock(_mutex);
            _closed = true;
            for (auto &work : _pending) { work._cancel(); ++_stats._canceled; }
            _pending.clear();
            _wake.notify_all();
            _completion.wait(lock, [this] { return _synchronous == 0u; });
        }
        for (auto &worker : _workers) if (worker.joinable()) worker.join();
        _workers.clear();
    }

    PsoCompilerStats PsoCompiler::GetStats() const { std::lock_guard lock(_mutex); return _stats; }
}
