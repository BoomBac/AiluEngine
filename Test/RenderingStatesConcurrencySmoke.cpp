#include "Render/RenderingStates.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>

static_assert(std::is_same_v<decltype(Ailu::Render::RenderingStates::DisplayData()), Ailu::Render::RenderingStatesData>);

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    class Gate
    {
    public:
        void Open()
        {
            std::lock_guard lock(_mutex);
            _open = true;
            _condition.notify_all();
        }

        void Wait()
        {
            std::unique_lock lock(_mutex);
            Require(_condition.wait_for(lock, std::chrono::seconds(10), [this] { return _open; }), "Statistics gate timed out");
        }

    private:
        std::mutex _mutex;
        std::condition_variable _condition;
        bool _open = false;
    };

    void CheckSnapshot(const RenderingStatesData &snapshot)
    {
        const auto frame = static_cast<u32>(snapshot._frame_id);
        Require(frame > 0u && snapshot.DrawCall == frame && snapshot.DispatchCall == frame * 3u &&
                    snapshot.VertexNum == frame * 5u && snapshot.TriangleNum == frame * 7u &&
                    snapshot.CommandListCount == frame * 11u && snapshot.FrameTime == static_cast<f32>(frame) &&
                    snapshot.FrameRate == static_cast<f32>(frame + 1u),
                "Display snapshot contains counters from different publications");
    }

    void TestOwnedFrontendAndSnapshotReaders()
    {
        RenderingStates::DiscardFrontendData();
        auto &frontend = RenderingStates::FrontendData(1u);
        frontend.CpuRenderRecordingTimeMs = 1.25f;
        frontend.CpuRenderRecordingFrameCount = 1u;
        const auto first_frame = RenderingStates::TakeFrontendData(1u);

        Gate backend_merged;
        Gate next_frontend_ready;
        Gate first_snapshot_ready;
        Gate reader_observed;
        std::atomic<bool> done{false};
        std::exception_ptr backend_failure;
        constexpr u32 kPublications = 20000u;

        std::jthread backend([&]
        {
            try
            {
                RenderingStates::RenderData() = {};
                RenderingStates::BeginBackendFrame(1u);
                first_frame.MergeTo(RenderingStates::RenderData());
                backend_merged.Open();
                next_frontend_ready.Wait();
                Require(RenderingStates::RenderData().CpuRenderRecordingTimeMs == 1.25f &&
                            RenderingStates::RenderData().CpuRenderRecordingFrameCount == 1u,
                        "Frontend writes modified an already sealed packet");

                for (u32 frame = 1u; frame <= kPublications; ++frame)
                {
                    RenderingStates::BeginBackendFrame(frame);
                    auto &data = RenderingStates::RenderData();
                    data.DrawCall = frame;
                    data.DispatchCall = frame * 3u;
                    data.VertexNum = frame * 5u;
                    data.TriangleNum = frame * 7u;
                    data.CommandListCount = frame * 11u;
                    data.FrameTime = static_cast<f32>(frame);
                    data.FrameRate = static_cast<f32>(frame + 1u);
                    RenderingStates::Reset();
                    if (frame == 1u)
                    {
                        first_snapshot_ready.Open();
                        reader_observed.Wait();
                    }
                }
            }
            catch (...)
            {
                backend_failure = std::current_exception();
                backend_merged.Open();
                first_snapshot_ready.Open();
            }
            done.store(true, std::memory_order_release);
        });

        backend_merged.Wait();
        auto &next_frontend = RenderingStates::FrontendData(2u);
        next_frontend.CpuRenderRecordingTimeMs = 8.0f;
        next_frontend.CpuRenderRecordingFrameCount = 2u;
        next_frontend_ready.Open();
        first_snapshot_ready.Wait();
        const auto retained_snapshot = RenderingStates::DisplayData();
        CheckSnapshot(retained_snapshot);
        Require(retained_snapshot.CpuRenderRecordingTimeMs == 1.25f && retained_snapshot.CpuRenderRecordingFrameCount == 1u,
                "Published frame lost the owned frontend counters");
        reader_observed.Open();

        u32 observations = 0u;
        do
        {
            CheckSnapshot(RenderingStates::DisplayData());
            ++observations;
            next_frontend.CpuRenderRecordingTimeMs = static_cast<f32>(observations);
            if ((observations & 255u) == 0u)
                std::this_thread::yield();
        } while (!done.load(std::memory_order_acquire));
        backend.join();
        if (backend_failure)
            std::rethrow_exception(backend_failure);
        CheckSnapshot(retained_snapshot);
        Require(retained_snapshot._frame_id == 1u, "Retained value snapshot changed after later publications");
        const auto final_snapshot = RenderingStates::DisplayData();
        CheckSnapshot(final_snapshot);
        Require(final_snapshot._frame_id == kPublications, "Final completed frame was not published");
        const auto second_frame = RenderingStates::TakeFrontendData(2u);
        Require(second_frame._frontend_frame_id == 2u && second_frame.CpuRenderRecordingTimeMs == static_cast<f32>(observations) &&
                    second_frame.CpuRenderRecordingFrameCount == 2u,
                "Backend publication reset the next frontend frame");
        std::cout << "Statistics publications=" << kPublications << " reader_observations=" << observations << '\n';
    }

    void TestFrameIdentityAndPartialDrains()
    {
        RenderingStates::DiscardFrontendData();
        RenderingStates::FrontendData(11u).CpuRenderRecordingFrameCount = 3u;
        bool rejected = false;
        try
        {
            (void) RenderingStates::TakeFrontendData(12u);
        }
        catch (const std::logic_error &)
        {
            rejected = true;
        }
        Require(rejected, "Cross-frame frontend seal was accepted");
        const auto first = RenderingStates::TakeFrontendData(11u);
        const auto empty = RenderingStates::TakeFrontendData(11u);
        Require(first.CpuRenderRecordingFrameCount == 3u && empty.CpuRenderRecordingFrameCount == 0u &&
                    empty._frontend_frame_id == kInvalidRenderingFrameId,
                "Sealed frontend counters were counted twice");

        RenderingStates::FrontendData(12u).CpuRenderRecordingFrameCount = 5u;
        const auto second = RenderingStates::TakeFrontendData(12u);
        auto mixed = first;
        rejected = false;
        try
        {
            mixed.Accumulate(second);
        }
        catch (const std::logic_error &)
        {
            rejected = true;
        }
        Require(rejected && mixed.CpuRenderRecordingFrameCount == 3u, "Cross-frame batch merge modified counters");
        RenderingStatesData wrong_frame;
        wrong_frame._frame_id = 13u;
        rejected = false;
        try
        {
            first.MergeTo(wrong_frame);
        }
        catch (const std::logic_error &)
        {
            rejected = true;
        }
        Require(rejected && wrong_frame.CpuRenderRecordingFrameCount == 0u, "Cross-frame backend merge was accepted");

        RenderingStates::RenderData() = {};
        RenderingStates::BeginBackendFrame(12u);
        RenderingStates::RenderData().DrawCall = 42u;
        second.MergeTo(RenderingStates::RenderData());
        RenderingStates::BeginBackendFrame(12u);
        Require(RenderingStates::RenderData().DrawCall == 42u && RenderingStates::RenderData().CpuRenderRecordingFrameCount == 5u,
                "Partial drain entry reset frame counters");
        RenderingStates::Reset();
        const auto snapshot = RenderingStates::DisplayData();
        Require(snapshot._frame_id == 12u && snapshot.DrawCall == 42u && snapshot.CpuRenderRecordingFrameCount == 5u,
                "Completed frame publication lost accumulated partial-drain counters");
        Require(RenderingStates::RenderData().DrawCall == 0u && RenderingStates::RenderData().CpuRenderRecordingFrameCount == 0u,
                "Backend counters survived completed-frame reset");
    }

    void TestAbortedPartialDrainDoesNotPublishOrLeakCounters()
    {
        RenderingStates::DiscardFrontendData();
        RenderingStates::DiscardBackendData();
        RenderingStates::BeginBackendFrame(41u);
        RenderingStates::RenderData().DrawCall = 41u;
        RenderingStates::RenderData().CpuRenderRecordingTimeMs = 4.25f;
        RenderingStates::RenderData().CpuRenderRecordingFrameCount = 1u;
        RenderingStates::Reset();
        const auto good = RenderingStates::DisplayData();

        RenderingStates::BeginBackendFrame(42u);
        RenderingStates::RenderData().DrawCall = 999u;
        RenderingStates::RenderData()._record_batch_count = 3u;
        RenderingStates::RenderData().CpuRenderRecordingTimeMs = 88.0f;
        RenderingStates::FrontendData(42u).CpuRenderRecordingTimeMs = 17.0f;
        RenderingStates::FrontendData(42u).CpuRenderRecordingFrameCount = 2u;
        RenderingStates::DiscardBackendData();
        const auto after_abort = RenderingStates::DisplayData();
        Require(after_abort._frame_id == good._frame_id && after_abort.DrawCall == good.DrawCall &&
                    after_abort.CpuRenderRecordingTimeMs == good.CpuRenderRecordingTimeMs &&
                    after_abort.CpuRenderRecordingFrameCount == good.CpuRenderRecordingFrameCount,
                "Aborted partial drain replaced the last completed display snapshot");
        Require(RenderingStates::RenderData()._frame_id == kInvalidRenderingFrameId && RenderingStates::RenderData().DrawCall == 0u &&
                    RenderingStates::RenderData()._record_batch_count == 0u && RenderingStates::RenderData().CpuRenderRecordingTimeMs == 0.0f,
                "Aborted partial drain retained backend counters or a valid frame identity");
        Require(RenderingStates::FrontendData(42u).CpuRenderRecordingTimeMs == 17.0f,
                "Backend discard modified Main-owned frontend accumulation");
        RenderingStates::DiscardFrontendData();

        RenderingStates::BeginBackendFrame(43u);
        RenderingStates::FrontendData(43u).CpuRenderRecordingTimeMs = 3.0f;
        RenderingStates::FrontendData(43u).CpuRenderRecordingFrameCount = 1u;
        RenderingStates::TakeFrontendData(43u).MergeTo(RenderingStates::RenderData());
        RenderingStates::RenderData().DrawCall = 43u;
        RenderingStates::Reset();
        const auto recovered = RenderingStates::DisplayData();
        Require(recovered._frame_id == 43u && recovered.DrawCall == 43u && recovered._record_batch_count == 0u &&
                    recovered.CpuRenderRecordingTimeMs == 3.0f && recovered.CpuRenderRecordingFrameCount == 1u,
                "Recovered frame was contaminated by aborted backend/frontend counters");
        Require(good._frame_id == 41u && good.DrawCall == 41u && good.CpuRenderRecordingTimeMs == 4.25f,
                "Retained last-good value snapshot changed after failure and recovery");
    }
}

int main()
{
    try
    {
        TestOwnedFrontendAndSnapshotReaders();
        TestFrameIdentityAndPartialDrains();
        TestAbortedPartialDrainDoesNotPublishOrLeakCounters();
        std::cout << "RenderingStatesConcurrencySmoke PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "RenderingStatesConcurrencySmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
