#include "Framework/Common/Application.h"
#include "Framework/Common/Profiler.h"

#include <atomic>
#include <barrier>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>
#include <stdexcept>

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

    bool CheckDiagnosticCollector()
    {
        bool passed = CpuDiagnosticCollector::Current() == nullptr;
        {
            CpuDiagnosticScope disabled_scope("disabled");
            CpuDiagnosticResourceScope disabled_resource("disabled");
            CpuDiagnosticCollector::Count("disabled");
        }
        CpuDiagnosticCollector collector;
        auto *previous = CpuDiagnosticCollector::Activate(&collector);
        collector.SetResource("fixture", 7u);
        {
            CpuDiagnosticScope parent("parent");
            {
                CpuDiagnosticScope child("child");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            CpuDiagnosticCollector::Count("packets", 2u);
        }
        try
        {
            CpuDiagnosticScope exception_scope("exception");
            CpuDiagnosticResourceScope resource_scope("exception_resource");
            throw std::runtime_error("controlled diagnostic unwind");
        }
        catch (const std::runtime_error &) {}
        passed &= collector.Resource() == "fixture" && collector.Sequence() == 7u;
        passed &= collector.Phases().at("parent")._total_us >= collector.Phases().at("child")._total_us;
        passed &= collector.Phases().at("parent")._count == 1u && collector.Phases().at("exception")._count == 1u;
        passed &= collector.Counters().at("packets") == 2u && !collector.Counters().contains("disabled");
        bool worker_is_unassociated = false;
        std::thread worker([&] { worker_is_unassociated = CpuDiagnosticCollector::Current() == nullptr; });
        worker.join();
        passed &= worker_is_unassociated;
        for (u64 index = 0u; index < 30u; ++index)
            collector.Record("bounded", index + 1000000u);
        passed &= collector.SlowItems().size() == 10u;
        passed &= collector.SlowItems().front()._duration_us == 1000029u && collector.SlowItems().back()._duration_us == 1000020u;
        // A scope spanning deactivation/unload must not dereference a destroyed collector or publish into its successor.
        auto lifetime_collector = std::make_unique<CpuDiagnosticCollector>();
        CpuDiagnosticCollector::Activate(lifetime_collector.get());
        CpuDiagnosticScope crossing_scope("unloaded");
        CpuDiagnosticCollector::Activate(previous);
        lifetime_collector.reset();
        crossing_scope.Finish();
        passed &= CpuDiagnosticCollector::Current() == previous;
        std::cout << (passed ? "PASS" : "FAIL") << ": diagnostics inclusive nesting, unwind, owner context, bounded TopK and unload lifetime\n";
        return passed;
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
    bool passed = CheckDiagnosticCollector();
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
