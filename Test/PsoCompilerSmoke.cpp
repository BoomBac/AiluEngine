#include "Render/PsoCompiler.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

using namespace Ailu::Render;
using namespace std::chrono_literals;

static void Require(bool value, const char *message)
{
    if (!value) throw std::runtime_error(message);
}

template<typename Result>
static bool Failed(const PsoCompileFuture<Result> &future)
{
    try { future.Get(); return false; }
    catch (const std::exception &) { return true; }
}

int main()
{
    try
    {
        const auto caller = std::this_thread::get_id();
        {
            PsoCompiler compiler(1u);
            std::promise<void> started, release;
            auto gate = release.get_future().share();
            auto graphics = compiler.Submit(EPsoCompileType::kGraphics, [&]
            {
                Require(std::this_thread::get_id() != caller, "Async native creation ran on caller");
                started.set_value(); gate.wait(); return 10;
            }, true);
            started.get_future().wait();
            auto compute = compiler.Submit(EPsoCompileType::kCompute, [] { return 20; }, true);
            auto raytracing = compiler.Submit(EPsoCompileType::kRayTracing, [] { return 30; }, true);
            Require(graphics.WaitFor(0s) != std::future_status::ready, "Submission waited for slow driver");
            Require(compute.WaitFor(0s) != std::future_status::ready, "Concurrency bound ignored");
            release.set_value();
            Require(graphics.Get() + compute.Get() + raytracing.Get() == 60, "Shared pipeline results incorrect");
            auto failure = compiler.Submit(EPsoCompileType::kCompute, []() -> int { throw std::runtime_error("native failure"); }, true);
            Require(Failed(failure), "Native failure did not reach consumer");
            auto sync = compiler.Submit(EPsoCompileType::kGraphics, [&] { return std::this_thread::get_id(); }, false);
            Require(sync.Get() == caller, "Disabled switch failed to preserve synchronous path");
            compiler.Shutdown();
            const auto stats = compiler.GetStats();
            Require(stats._submitted[0] == 2 && stats._submitted[1] == 2 && stats._submitted[2] == 1, "Type accounting incorrect");
            Require(stats._completed == 4 && stats._failed == 1 && stats._running == 0, "Completion accounting incorrect");
            Require(Failed(compiler.Submit(EPsoCompileType::kGraphics, [] { return 1; }, true)), "Submission accepted after close");
        }
        {
            PsoCompiler compiler(1u);
            std::promise<void> started, release;
            auto gate = release.get_future().share();
            auto active = compiler.Submit(EPsoCompileType::kCompute, [&] { started.set_value(); gate.wait(); return 1; }, true);
            started.get_future().wait();
            std::atomic<bool> executed = false;
            auto pending = compiler.Submit(EPsoCompileType::kRayTracing, [&] { executed = true; return 2; }, true);
            auto shutdown = std::async(std::launch::async, [&] { compiler.Shutdown(); });
            Require(pending.WaitFor(2s) == std::future_status::ready && Failed(pending), "Shutdown did not cancel queued native creation");
            Require(!executed && shutdown.wait_for(0s) != std::future_status::ready, "Shutdown failed to retain running native inputs");
            release.set_value();
            shutdown.get();
            Require(active.Get() == 1 && compiler.GetStats()._canceled == 1, "Shutdown lost active result");
        }
        {
            PsoCompiler compiler(2u);
            std::promise<void> release, both_started;
            auto gate = release.get_future().share();
            std::atomic<unsigned> started = 0u;
            auto work = [&] { if (++started == 2u) both_started.set_value(); gate.wait(); return 1; };
            auto first = compiler.Submit(EPsoCompileType::kGraphics, work, true);
            auto second = compiler.Submit(EPsoCompileType::kRayTracing, work, true);
            both_started.get_future().wait();
            release.set_value();
            Require(first.Get() + second.Get() == 2, "Bounded parallel compilation failed");
            compiler.Shutdown();
            Require(compiler.GetStats()._max_running == 2u, "Configured worker limit not honored");
        }
        {
            PsoCompiler compiler(1u);
            std::promise<void> started, release;
            const auto gate = release.get_future().share();
            auto blocker = compiler.Submit(EPsoCompileType::kCompute, [&] { started.set_value(); gate.wait(); return 0; }, true);
            started.get_future().wait();
            std::atomic<unsigned> order = 0u;
            auto optional = compiler.Submit(EPsoCompileType::kCompute, [&] { return ++order; }, true);
            auto required = compiler.Submit(EPsoCompileType::kGraphics, [&] { return ++order; }, true);
            required.Require();
            release.set_value();
            Require(required.Get() == 1u && optional.Get() == 2u, "Required pipeline did not overtake queued optional prewarm");
            compiler.Shutdown();
        }
        std::cout << "PsoCompilerSmoke PASS: shared graphics/compute/DXR scheduling, async/sync, failure, bounded work, cancellation and drain\n";
        return 0;
    }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
