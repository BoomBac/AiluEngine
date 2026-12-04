#include "Render/FrameDebugger/FrameCaptureFinalizer.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#include <atomic>
#include <barrier>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render::FrameDebugger;
    using namespace Ailu::Render::RDG;

    constexpr u32 kWriterCount = 8u;
    constexpr u32 kDrawsPerWriter = 256u;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    RenderGraphDebugSnapshot MakeGraph(u64 execution)
    {
        RenderGraphDebugSnapshot graph;
        graph._execution_id = execution;
        graph._view_id = 5u;
        graph._execution_status = "Executed";
        RenderGraphPassSnapshot pass;
        pass._name = "OwnedBeforeProducerCleanup";
        pass._record_index = 7u;
        pass._sorted_index = 0u;
        RenderGraphPassAccessSnapshot access;
        access._resource_name = "OwnedResource";
        access._handle = {17u, 3u};
        access._is_output = true;
        access._is_texture = true;
        pass._accesses.push_back(access);
        graph._passes.push_back(pass);
        return graph;
    }

    void CheckConcurrentOwnedMetadata()
    {
        FrameCaptureOptions options;
        options._output_mode = EFrameCaptureOutputMode::kMetadataOnly;
        auto session = std::make_unique<FrameCaptureSession>(options);
        auto producer_graph = MakeGraph(91u);
        auto owned_graph = session->CaptureGraphSnapshot(producer_graph);
        Require(owned_graph != nullptr, "Capture rejected a matching graph snapshot");
        producer_graph._passes.front()._name = "ReusedProducerPass";
        producer_graph._passes.front()._accesses.clear();
        producer_graph._passes.clear();
        producer_graph._execution_status = "ProducerEnded";

        std::barrier gate(static_cast<std::ptrdiff_t>(kWriterCount + 1u));
        std::exception_ptr error;
        std::mutex error_mutex;
        std::vector<std::thread> workers;
        for (u32 index = 0u; index < kWriterCount; ++index)
        {
            workers.emplace_back([&, index, owned_graph]
            {
                gate.arrive_and_wait();
                try
                {
                    auto *writer = session->CreateWriter(index, "ConcurrentWriter");
                    Require(writer != nullptr, "Writer allocation failed within budget");
                    const auto &pass = owned_graph->_passes.front();
                    Require(pass._name == "OwnedBeforeProducerCleanup" && pass._accesses.size() == 1u &&
                            pass._accesses.front()._resource_name == "OwnedResource", "Producer cleanup changed queued metadata");
                    RenderGraphPassCapture captured_pass;
                    captured_pass._name = writer->InternString(pass._name);
                    captured_pass._submission_index = index;
                    captured_pass._view_id = owned_graph->_view_id;
                    captured_pass._graph_execution_id = owned_graph->_execution_id;
                    captured_pass._pass_record_index = pass._record_index;
                    captured_pass._sorted_index = pass._sorted_index;
                    writer->RecordRenderGraphPassEvent(captured_pass);
                    for (u32 draw_index = 0u; draw_index < kDrawsPerWriter; ++draw_index)
                    {
                        writer->SetCommandIndex(draw_index + 1u);
                        DrawEventCapture draw;
                        draw._vertex_count = 3u;
                        draw._instance_count = index + 1u;
                        writer->RecordDrawEvent(draw, 0u, 0u);
                        if ((draw_index & 31u) == 0u)
                        {
                            auto graph = MakeGraph(1000u + index * kDrawsPerWriter + draw_index);
                            Require(session->CaptureGraphSnapshot(graph) != nullptr, "Concurrent graph publication failed");
                            graph._passes.clear();
                        }
                    }
                }
                catch (...)
                {
                    std::lock_guard lock(error_mutex);
                    if (!error)
                        error = std::current_exception();
                }
            });
        }
        gate.arrive_and_wait();
        for (auto &worker : workers)
            worker.join();
        if (error)
            std::rethrow_exception(error);

        auto capture = std::make_unique<FrameCapture>();
        FrameCaptureFinalizer::Finalize(*session, *capture);
        capture->CalculateStatistics();
        Require(capture->RGPasses().size() == kWriterCount, "Parallel writers lost pass metadata");
        Require(capture->Draws().size() == kWriterCount * kDrawsPerWriter, "Parallel writers lost draw metadata");
        Require(capture->Events().size() == kWriterCount * (kDrawsPerWriter + 1u), "Parallel writers lost events");
        Require(capture->Graphs().size() == 1u + kWriterCount * (kDrawsPerWriter / 32u), "Parallel graph snapshots were lost");
        for (u32 index = 0u; index < kWriterCount; ++index)
        {
            const auto &pass = capture->RGPasses()[index];
            Require(pass._submission_index == index && pass._graph_execution_id == 91u && pass._pass_record_index == 7u,
                    "Finalizer reordered or mixed frame/pass identities");
            Require(capture->Strings().Get(pass._name) == "OwnedBeforeProducerCleanup", "Finalized pass name lost owned storage");
            for (u32 draw_index = 0u; draw_index < kDrawsPerWriter; ++draw_index)
                Require(capture->Draws()[index * kDrawsPerWriter + draw_index]._instance_count == index + 1u,
                        "Finalizer mixed writer payloads");
        }
        Require(!session->IsTruncated() && session->ArenaUsedSize() <= options._memory_budget, "Concurrent reservation exceeded capture budget");
    }

    void CheckBudgetFailure()
    {
        FrameCaptureOptions options;
        options._memory_budget = 1u;
        auto session = std::make_unique<FrameCaptureSession>(options);
        Require(session->CreateWriter(0u, "TooLarge") == nullptr, "Writer allocation ignored budget");
        auto graph = MakeGraph(1u);
        Require(session->CaptureGraphSnapshot(graph) == nullptr && session->IsTruncated() && session->ArenaUsedSize() <= 1u,
                "Failed metadata publication corrupted the capture budget");
    }
}

int main()
{
    try
    {
        CheckConcurrentOwnedMetadata();
        CheckBudgetFailure();
        std::cout << "FrameCaptureOwnershipSmoke PASS writers=" << kWriterCount << " draws=" << kWriterCount * kDrawsPerWriter << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FrameCaptureOwnershipSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
