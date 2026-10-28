#pragma once

#include "Framework/Core/CoreMinimal.h"
#include <condition_variable>
#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <thread>
#include <vector>

namespace Ailu::Render
{
    enum class EPsoCompileType : u8 { kGraphics, kCompute, kRayTracing };

    template<typename Result>
    class PsoCompileFuture
    {
    public:
        PsoCompileFuture() = default;
        PsoCompileFuture(std::shared_future<Result> future, std::shared_ptr<std::atomic<bool>> required)
            : _future(std::move(future)), _required(std::move(required)) {}
        bool IsValid() const { return _future.valid(); }
        bool IsReady() const { return IsValid() && WaitFor(std::chrono::seconds(0)) == std::future_status::ready; }
        // Polling is passive. Required consumption promotes queued work without executing it on the caller.
        void Require() const { if (_required != nullptr) _required->store(true, std::memory_order_relaxed); }
        decltype(auto) Get() const { Require(); return _future.get(); }
        template<typename Rep, typename Period>
        std::future_status WaitFor(const std::chrono::duration<Rep, Period> &duration) const { return _future.wait_for(duration); }
    private:
        std::shared_future<Result> _future;
        std::shared_ptr<std::atomic<bool>> _required;
    };

    struct PsoCompilerStats
    {
        u64 _submitted[3]{};
        u64 _completed = 0u;
        u64 _failed = 0u;
        u64 _canceled = 0u;
        u32 _running = 0u;
        u32 _max_running = 0u;
    };

    // Context-owned workers never run through JobSystem waiters or occupy the shared resource-loading pool.
    class AILU_API PsoCompiler
    {
    public:
        explicit PsoCompiler(u32 max_concurrent = 1u);
        ~PsoCompiler();
        PsoCompiler(const PsoCompiler &) = delete;
        PsoCompiler &operator=(const PsoCompiler &) = delete;

        template<typename Callable>
        auto Submit(EPsoCompileType type, Callable work, bool asynchronous) -> PsoCompileFuture<std::invoke_result_t<Callable>>
        {
            using Result = std::invoke_result_t<Callable>;
            auto promise = std::make_shared<std::promise<Result>>();
            auto future = promise->get_future().share();
            auto required = std::make_shared<std::atomic<bool>>(false);
            Enqueue({type, required, [promise, work = std::move(work)]() mutable
            {
                try
                {
                    if constexpr (std::is_void_v<Result>) { work(); promise->set_value(); }
                    else promise->set_value(work());
                    return true;
                }
                catch (...) { promise->set_exception(std::current_exception()); return false; }
            }, [promise]
            {
                promise->set_exception(std::make_exception_ptr(std::runtime_error("PSO compilation canceled during shutdown")));
            }}, asynchronous);
            return {future, required};
        }

        void SetAsynchronous(bool enabled) { _asynchronous.store(enabled, std::memory_order_relaxed); }
        bool IsAsynchronous() const { return _asynchronous.load(std::memory_order_relaxed); }
        void Shutdown();
        PsoCompilerStats GetStats() const;

    private:
        struct Work
        {
            EPsoCompileType _type;
            std::shared_ptr<std::atomic<bool>> _required;
            std::function<bool()> _run;
            std::function<void()> _cancel;
        };
        void Enqueue(Work work, bool asynchronous);
        void Run();
        void Execute(Work &work);

        const u32 _max_concurrent;
        mutable std::mutex _mutex;
        std::condition_variable _completion;
        std::deque<Work> _pending;
        PsoCompilerStats _stats;
        std::condition_variable _wake;
        std::vector<std::thread> _workers;
        std::mutex _shutdown_mutex;
        u32 _synchronous = 0u;
        bool _closed = false;
        std::atomic<bool> _asynchronous{true};
    };
}
