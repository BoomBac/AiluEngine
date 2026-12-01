#include "Framework/Common/Log.h"
#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/ScenePreparationJobs.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <optional>
#include <thread>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    u32 s_checks = 0u;
    u32 s_failures = 0u;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL: " << message << '\n';
        }
    }

    BufferDesc LogicalBuffer()
    {
        BufferDesc desc;
        desc._size = 64u;
        desc._element_num = 16u;
        desc._element_size = 4u;
        desc._target = EGPUBufferTarget::kStructured;
        return desc;
    }

    void TestGraph()
    {
        auto &scratch = GetThreadScratchAllocator();
        ScratchScope owner(scratch);
        auto *sentinel = owner.Allocate<u64>();
        *sentinel = 0x123456789abcdef0u;
        const u64 baseline = scratch.UsedSize();
        RDG::PassDesc desc;
        desc._type = RDG::EPassType::kCompute;
        for (u32 iteration = 0u; iteration < 50u; ++iteration)
        {
            {
                RDG::RenderGraph graph;
                Check(graph.Compile() && graph.GetCompileStats()._compiled_pass_count == 0u, "empty graph compiles");
                Check(scratch.UsedSize() == baseline, "empty compile preserves outer scratch marker");
            }
            {
                RDG::RenderGraph graph;
                auto a = graph.CreateResource(LogicalBuffer(), "a");
                auto b = graph.CreateResource(LogicalBuffer(), "b");
                graph.AddPass("producer", desc,
                              [&](auto &builder)
                              {
                                  a = builder.Write(a, EResourceUsage::kWriteUAV);
                                  b = builder.Write(b, EResourceUsage::kWriteUAV);
                              },
                              {});
                graph.AddPass("consumer", desc,
                              [&](auto &builder)
                              {
                                  builder.Read(a, EResourceUsage::kReadSRV);
                                  builder.Read(b, EResourceUsage::kReadSRV);
                                  builder.Read(a, EResourceUsage::kReadSRV);
                              },
                              {});
                Check(graph.Compile(), "multiple resources and duplicate reads compile");
                Check(graph.GetCompileStats()._dependency_edge_count == 1u && graph.GetCompileStats()._compiled_pass_count == 2u,
                      "dependency pair is deduplicated across resources and duplicate reads");
                Check(scratch.UsedSize() == baseline, "successful compile preserves outer scratch marker");
            }
            {
                RDG::RenderGraph graph;
                auto a = graph.CreateResource(LogicalBuffer(), "cycle-a");
                auto b = graph.CreateResource(LogicalBuffer(), "cycle-b");
                std::optional<RDG::RenderGraphBuilder> first_builder;
                graph.AddPass("first", desc,
                              [&](auto &builder)
                              {
                                  first_builder.emplace(builder);
                                  a = builder.Write(a, EResourceUsage::kWriteUAV);
                              },
                              {});
                graph.AddPass("second", desc,
                              [&](auto &builder)
                              {
                                  builder.Read(a, EResourceUsage::kReadSRV);
                                  b = builder.Write(b, EResourceUsage::kWriteUAV);
                              },
                              {});
                first_builder->Read(b, EResourceUsage::kReadSRV);// Finish setup with an intentional reverse edge.
                Check(!graph.Compile(), "cycle is rejected");
                Check(scratch.UsedSize() == baseline, "failed compile preserves outer scratch marker");
            }
            Check(*sentinel == 0x123456789abcdef0u, "compile never overwrites outer scratch data");
        }
    }

    struct CaptureToken
    {
        std::atomic<u32> &_released;
        explicit CaptureToken(std::atomic<u32> &released) : _released(released) {}
        ~CaptureToken() { _released.fetch_add(1u); }
    };

    void TestTasks()
    {
        JobSystem jobs(4u);
        LinearAllocator arena(16384u);
        constexpr u32 kChunkCount = 8u;
        constexpr u32 kChunkSize = 257u;
        for (u32 iteration = 0u; iteration < 25u; ++iteration)
        {
            std::atomic<u32> completed = 0u, captures_released = 0u;
            {
                ScratchScope scope(arena);
                ScratchVector<ScratchVector<u64>> chunks(scope.Resource());
                chunks.resize(kChunkCount);
                Check(chunks.back().get_allocator().resource() == scope.Resource(), "nested chunk storage uses the task resource");
                for (auto &chunk: chunks) chunk.reserve(kChunkSize);
                ScenePreparationJobs batch(jobs, scope.Resource(), kChunkCount);
                for (u32 index = 0u; index < kChunkCount; ++index)
                {
                    auto token = MakeRef<CaptureToken>(captures_released);
                    batch.Dispatch(
                            [&, index, token = std::move(token)]
                            {
                                std::this_thread::sleep_for(std::chrono::milliseconds(index % 3u));
                                auto &chunk = chunks[index];
                                for (u32 element = 0u; element < kChunkSize; ++element) chunk.push_back(index * kChunkSize + element);
                                completed.fetch_add(1u);
                            });
                }
                batch.Complete();
                Check(completed.load() == kChunkCount && captures_released.load() == kChunkCount, "join retires jobs and their captures before merge");
                u64 expected = 0u;
                for (const auto &chunk: chunks)
                {
                    Check(chunk.capacity() == kChunkSize, "workers stay inside preallocated output capacity");
                    for (auto value: chunk) Check(value == expected++, "deterministic chunk-order merge preserves all outputs");
                }
            }
            Check(arena.UsedSize() == 0u, "task storage rewinds only after merge and container destruction");

            completed.store(0u);
            captures_released.store(0u);
            bool caught = false;
            try
            {
                ScratchScope scope(arena);
                ScenePreparationJobs batch(jobs, scope.Resource(), kChunkCount);
                for (u32 index = 0u; index < kChunkCount; ++index)
                {
                    auto token = MakeRef<CaptureToken>(captures_released);
                    batch.Dispatch(
                            [&, index, token = std::move(token)]
                            {
                                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                                completed.fetch_add(1u);
                                if (index == 0u) throw std::runtime_error("intentional worker failure");
                            });
                }
                batch.Complete();
            }
            catch (const std::runtime_error &)
            {
                caught = true;
            }
            Check(caught && completed.load() == kChunkCount && captures_released.load() == kChunkCount,
                  "worker exception is observed only after every job retires");
            Check(arena.UsedSize() == 0u, "worker-failure unwind rewinds safely");

            completed.store(0u);
            captures_released.store(0u);
            caught = false;
            try
            {
                ScratchScope scope(arena);
                ScenePreparationJobs batch(jobs, scope.Resource(), kChunkCount);
                for (u32 index = 0u; index < 3u; ++index)
                {
                    auto token = MakeRef<CaptureToken>(captures_released);
                    batch.Dispatch(
                            [&, token = std::move(token)]
                            {
                                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                                completed.fetch_add(1u);
                            });
                }
                throw std::runtime_error("intentional caller/submission failure");
            }
            catch (const std::runtime_error &)
            {
                caught = true;
            }
            Check(caught && completed.load() == 3u && captures_released.load() == 3u, "caller exception joins all previously submitted jobs before rewind");
            Check(arena.UsedSize() == 0u, "caller-failure unwind rewinds safely");
        }
        {
            ScratchScope scope(arena);
            ScenePreparationJobs empty(jobs, scope.Resource(), 0u);
            empty.Complete();
        }
        Check(arena.UsedSize() == 0u, "empty batch needs no output storage");
    }
}// namespace

int main()
{
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    try
    {
        TestGraph();
        TestTasks();
    }
    catch (const std::exception &error)
    {
        ++s_failures;
        std::cerr << error.what() << '\n';
    }
    Check(ShutdownThreadScratchAllocator(), "caller TLS scratch retires after all scopes");
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    std::cout << "RenderScratchSlicesSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0u ? 0 : 1;
}
