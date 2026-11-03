#include "Framework/Common/Application.h"
#include "Framework/Common/Profiler.h"

#include <atomic>
#include <barrier>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

using namespace Ailu;

namespace
{
    class TestApplication final : public Application
    {
    public:
        TestApplication() { sp_instance = this; }
        ~TestApplication() { sp_instance = nullptr; }
    };

    void CompleteProfile(Profiler &profiler, u32 index)
    {
        profiler.EndCPUProfile(index);
        profiler.AddCPUProfilerHierarchy(false, index);
    }
}

int main()
{
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    TestApplication application;
    auto profiler = std::make_unique<Profiler>();
    profiler->StartRecord();
    profiler->BeginFrame();
    const u32 outer_index = profiler->StartCPUProfile("SceneLoad");
    profiler->AddCPUProfilerHierarchy(true, outer_index);
    const auto *outer_profile = profiler->GetCPUProfileData(outer_index);
    constexpr u32 kScopeCount = Profiler::kMaxProfileNum * 4u;
    std::vector<u32> indices;
    bool passed = true;
    for (u32 scope_index = 0; scope_index < kScopeCount; ++scope_index)
    {
        const auto name = "LoadResource_" + std::to_string(scope_index);
        const u32 index = profiler->StartCPUProfile(name);
        profiler->AddCPUProfilerHierarchy(true, index);
        indices.push_back(index);
        CompleteProfile(*profiler, index);
        passed &= profiler->GetCPUProfileData(index)->Name == name;
    }
    passed &= indices.back() >= Profiler::kMaxProfileNum;
    passed &= profiler->GetCPUProfileData(outer_index) == outer_profile && outer_profile->_is_start;
    for (u32 scope_index = 0; scope_index < kScopeCount; ++scope_index)
    {
        const u32 index = profiler->StartCPUProfile("LoadResource_" + std::to_string(scope_index));
        passed &= index == indices[scope_index];
        profiler->AddCPUProfilerHierarchy(true, index);
        CompleteProfile(*profiler, index);
    }
    CompleteProfile(*profiler, outer_index);
    passed &= outer_profile->_is_finished && !outer_profile->_is_start && outer_profile->_time >= 0.0f;

    // Concurrent/nested scopes with the same name must retain independent slots during growth.
    constexpr u32 kThreadCount = 4u;
    constexpr u32 kNestedScopeCount = Profiler::kMaxProfileNum / kThreadCount + 32u;
    std::barrier all_started(kThreadCount);
    std::atomic<bool> workers_passed = true;
    std::vector<std::thread> workers;
    for (u32 thread_index = 0; thread_index < kThreadCount; ++thread_index)
    {
        workers.emplace_back([&]()
        {
            std::vector<u32> active_indices;
            for (u32 scope_index = 0; scope_index < kNestedScopeCount; ++scope_index)
            {
                const u32 index = profiler->StartCPUProfile("ConcurrentLoad");
                profiler->AddCPUProfilerHierarchy(true, index);
                active_indices.push_back(index);
            }
            all_started.arrive_and_wait();
            for (auto it = active_indices.rbegin(); it != active_indices.rend(); ++it)
            {
                CompleteProfile(*profiler, *it);
                const auto *profile = profiler->GetCPUProfileData(*it);
                if (profile->Name != "ConcurrentLoad" || !profile->_is_finished || profile->_is_start)
                    workers_passed = false;
            }
        });
    }
    for (auto &worker : workers)
        worker.join();
    passed &= workers_passed.load();
    profiler->EndFrame();
    const auto &frames = profiler->GetFrameData();
    passed &= frames.size() == 1u;
    size_t record_count = 0u;
    if (!frames.empty())
        for (const auto &[thread_id, records] : frames.front()._data_threads)
            record_count += records.size();
    passed &= record_count == 1u + kScopeCount * 2u + kThreadCount * kNestedScopeCount;
    profiler.reset();
    TimeMgr::Shutdown();
    std::cout << (passed ? "PASS" : "FAIL") << ": CPU profiler capacity, reuse, stable addresses, concurrent nesting and frame records\n";
    return passed ? 0 : 1;
}
