#pragma once

#include "Framework/Common/JobSystem.h"
#include "Render/GraphicsPipelineStateObject.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <type_traits>

namespace Ailu::Tests
{
    inline void RunBindingReplayValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        static_assert(std::is_trivially_copyable_v<ResolvedPipelineBinding>);
        static_assert(sizeof(ResolvedPipelineBinding) < sizeof(PipelineResource));
        const auto check = [](bool valid, const char *message)
        {
            if (!valid) throw std::runtime_error(message);
        };
        CommandRecordingContext recording;
        recording.Clear();
        // Duplicate CBVs may be appended after other slots; retain more entries than the number of unique root slots.
        for (u16 index = 0u; index < 65u; ++index)
        {
            PipelineResource::AddiInfo info;
            info._gpu_handle = 256u * (index + 1u);
            info._view_index = index;
            info._sub_res = index + 1u;
            recording.SubmitBindResource({nullptr, EBindResDescType::kConstBufferRaw, static_cast<u16>(index % 32u),
                                          PipelineResource::kPriorityCmd, info});
        }
        const auto &bindings = recording.ResolvedBindResources();
        check(bindings.size() == 65u && recording.RenderingStatesData().PipelineResourceSubmitCount == 65u,
              "Replay preserves duplicate slots without a 32-entry truncation");
        for (u16 index = 0u; index < bindings.size(); ++index)
        {
            const auto &binding = bindings[index];
            check(binding._slot == index % 32u && binding._addi_info._gpu_handle == 256u * (index + 1u) &&
                  binding._addi_info._view_index == index && binding._addi_info._sub_res == index + 1u,
                  "Replay preserves CBV order and exact selectors across vector growth");
        }
        recording.ClearResolvedBindResources();
        check(recording.ResolvedBindResources().empty(), "Draw-local replay entries do not leak into the next draw");

        // Completion must still release callable captures before publishing both success and failure.
        struct CaptureLifetime
        {
            std::atomic<bool> &_released;
            ~CaptureLifetime() { _released.store(true); }
        };
        auto &jobs = JobSystem::Get();
        for (const bool fail : {false, true})
        {
            std::atomic<bool> released = false;
            auto lifetime = std::make_shared<CaptureLifetime>(released);
            auto handle = jobs.Dispatch([lifetime = std::move(lifetime), fail]()
            {
                if (fail) throw std::runtime_error("Expected wait diagnostics failure");
            });
            JobSystem::WaitStats stats;
            jobs.Wait(handle, stats);
            check(released.load() && handle.IsReady(), "Instrumented wait preserves capture-release completion");
            check(stats._help_time_ms >= 0.0, "Wait help wall time is nonnegative");
            bool failed = false;
            try { handle.Get(); } catch (const std::runtime_error &) { failed = true; }
            check(failed == fail, "Wait diagnostics preserve future exception propagation");
        }
        std::promise<void> ready;
        auto future = MakeRef<std::future<void>>(ready.get_future());
        ready.set_value();
        WaitHandle ready_handle(future);
        JobSystem::WaitStats ready_stats;
        jobs.Wait(ready_handle, ready_stats);
        check(ready_stats._help_job_count == 0u && ready_stats._yield_count == 0u && ready_stats._help_time_ms == 0.0,
              "An already completed wait does not report help or yield work");
        ready_handle.Get();
        std::ofstream(directory / "binding-replay-validation.json")
            << "{\"passed\":true,\"ordered_duplicate_entries\":65,\"compact_binding_bytes\":" << sizeof(ResolvedPipelineBinding)
            << ",\"previous_binding_bytes\":" << sizeof(PipelineResource) << ",\"wait_capture_release_and_exceptions\":true}\n";
    }
}
