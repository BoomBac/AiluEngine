#include <thread>
#include <chrono>
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include <Windows.h>
#include <DbgHelp.h>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string_view>

using namespace Ailu;

static LONG WINAPI WriteCrashDump(EXCEPTION_POINTERS *exception)
{
    const auto file = CreateFileW(L"JobGroupLifetimeSmoke.dmp", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), exception, FALSE};
    if (file != INVALID_HANDLE_VALUE)
    {
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal, &info, nullptr, nullptr);
        CloseHandle(file);
    }
    std::cerr << "CRASH code=0x" << std::hex << exception->ExceptionRecord->ExceptionCode
              << " address=" << exception->ExceptionRecord->ExceptionAddress << std::endl;
    return EXCEPTION_EXECUTE_HANDLER;
}

// The gate ensures a worker owns the job before Wait can execute it on the caller.
static bool RunIteration(JobSystem &system, bool guarded)
{
    std::atomic<bool> started{false};
    std::atomic<bool> release{false};
    std::atomic<u32> completed{0u};
    auto run = [&](JobGroup &group) -> bool
    {
        system.Dispatch(group, [&]()
        {
            started.store(true, std::memory_order_release);
            while (!release.load(std::memory_order_acquire))
                YieldProcessor();
            completed.fetch_add(1u, std::memory_order_relaxed);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!started.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        const bool worker_started = started.load(std::memory_order_acquire);
        release.store(true, std::memory_order_release);
        system.Wait(group);
        return worker_started;
    };
    if (guarded)
    {
        // Unmap immediately after destruction to expose late accesses to the group.
        // No scheduler hooks or changes to Engine are used.
        void *storage = VirtualAlloc(nullptr, sizeof(JobGroup), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (storage == nullptr)
            return false;
        auto *group = new (storage) JobGroup;
        const bool worker_started = run(*group);
        group->~JobGroup();
        if (!VirtualFree(storage, 0, MEM_RELEASE))
            return false;
        if (!worker_started)
            return false;
    }
    else
    {
        JobGroup group;
        if (!run(group))
            return false;
    }
    // Keep captured gate/counter state alive until job cleanup has completed.
    system.Wait();
    return completed.load(std::memory_order_relaxed) == 1u;
}

static bool IsUnavailable()
{
    try
    {
        static_cast<void>(JobSystem::Get());
    }
    catch (const std::logic_error &)
    {
        return true;
    }
    catch (...)
    {
    }
    return false;
}

struct StandaloneJobSystemScope
{
    ~StandaloneJobSystemScope() { JobSystem::Shutdown(); }
};

static bool RunLifecycleChecks()
{
    if (!IsUnavailable())
        return false;

    {
        JobSystem local_system(1u);
        if (local_system.GetWorkerCount() != 1u || !IsUnavailable())
            return false;
        std::atomic<bool> completed{false};
        auto handle = local_system.Dispatch([&completed] { completed.store(true, std::memory_order_release); });
        local_system.Wait(handle);
        handle.Get();
        if (!completed.load(std::memory_order_acquire) || !IsUnavailable())
            return false;
        auto failed_handle = local_system.Dispatch([] { throw std::runtime_error("expected test failure"); });
        local_system.Wait(failed_handle);
        bool observed_failure = false;
        try
        {
            failed_handle.Get();
        }
        catch (const std::runtime_error &)
        {
            observed_failure = true;
        }
        if (!observed_failure || !IsUnavailable())
            return false;
    }
    if (!IsUnavailable())
        return false;

    JobSystem::Init(1u);
    StandaloneJobSystemScope owned_system_scope;
    JobSystem *const owned_system = &JobSystem::Get();
    if (owned_system->GetWorkerCount() != 1u)
        return false;

    {
        JobSystem local_system(2u);
        if (local_system.GetWorkerCount() != 2u || &JobSystem::Get() != owned_system ||
            JobSystem::Get().GetWorkerCount() != 1u)
            return false;
        auto local_handle = local_system.Dispatch([] {});
        local_system.Wait(local_handle);
        local_handle.Get();
    }
    if (&JobSystem::Get() != owned_system || JobSystem::Get().GetWorkerCount() != 1u)
        return false;

    JobSystem::Init(4u);
    if (&JobSystem::Get() != owned_system || JobSystem::Get().GetWorkerCount() != 1u)
        return false;

    std::atomic<u32> completed{0u};
    JobSystem::Get().ParallelFor(32u, 1u, [&completed](u32, u32) { completed.fetch_add(1u); });
    if (completed.load(std::memory_order_relaxed) != 32u)
        return false;
    JobSystem::Shutdown();
    if (!IsUnavailable())
        return false;

    JobSystem::Init(2u);
    JobSystem *const restarted_system = &JobSystem::Get();
    if (restarted_system->GetWorkerCount() != 2u)
        return false;
    JobSystem::Shutdown();
    return IsUnavailable();
}

int main(int argc, char **argv)
{
    const bool lifecycle_mode = argc > 1 && std::string_view(argv[1]) == "lifecycle";
    const bool guarded = argc > 1 && std::string_view(argv[1]) == "guarded";
    const u32 iterations = argc > 2 ? static_cast<u32>(std::strtoul(argv[2], nullptr, 10)) : 200000u;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(WriteCrashDump);
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    if (lifecycle_mode)
    {
        const bool passed = RunLifecycleChecks();
        TimeMgr::Shutdown();
        LogMgr::Shutdown();
        std::cout << (passed ? "PASS lifecycle" : "FAIL lifecycle") << std::endl;
        return passed ? 0 : 1;
    }
    std::cout << "mode=" << (guarded ? "guarded" : "stack") << " iterations=" << iterations << std::endl;
    // One worker isolates group completion from unrelated work-stealing concurrency.
    JobSystem::Init(1u);
    bool passed = true;
    for (u32 iteration = 0u; iteration < iterations; ++iteration)
    {
        if (!RunIteration(JobSystem::Get(), guarded))
        {
            passed = false;
            break;
        }
        if ((iteration + 1u) % 10000u == 0u)
            std::cout << "completed=" << iteration + 1u << std::endl;
    }
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    std::cout << (passed ? "PASS (no crash observed; does not disprove the race)" : "FAIL") << std::endl;
    return passed ? 0 : 1;
}
