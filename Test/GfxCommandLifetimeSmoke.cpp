#include "Framework/Common/Log.h"
#include "Render/GfxCommand.h"
#include <algorithm>
#include <barrier>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_set>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    using CommandTypes = std::tuple<CommandSetTarget, CommandClearTarget, CommandDraw, CommandDispatch, CommandGpuResourceUpload,
                                    CommandRequireResourceState, CommandUavBarrier, CommandAllocConstBuffer, CommandProfiler, CommandCopyCounter,
                                    CommandReadBack, CommandReadBackTexture, CommandPresent, CommandEndFrame, CommandScissor, CommandBuildAS,
                                    CommandDispatchRays, CommandDestroyGpuResource, CommandCustom>;
    static_assert(std::tuple_size_v<CommandTypes> == static_cast<size_t>(EGpuCommandType::kCount), "Audit every added GPU packet type");

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    template<size_t... Indices>
    void TestAllTypes(std::index_sequence<Indices...>)
    {
        static_assert(((std::tuple_element_t<Indices, CommandTypes>::GetStaticType() == static_cast<EGpuCommandType>(Indices)) && ...),
                      "Command matrix must cover every enum value exactly once");
        CommandPayload storage;
        const auto test_type = [&]<typename T>()
        {
            static_assert(sizeof(T) <= kCommandPayloadSize && alignof(T) <= kCommandPayloadAlign);
            auto command = ConstructCommand<T>(&storage);
            Require(static_cast<void *>(static_cast<GfxCommand *>(command)) == storage.Data(), "Packet base address differs from payload storage");
            Require(command->GetCmdType() == T::GetStaticType(), "Placement construction lost packet type");
            Require(std::string_view(command->GetName()) != "Unknown", "Packet has no diagnostic name");
            DestroyCommand(command);
            command = CommandPool::Get().Alloc<T>();
            Require(command->GetCmdType() == T::GetStaticType(), "Pool construction lost packet type");
            CommandPool::Get().DeAlloc(command);
            std::cout << "type=" << GfxCommandTypeName(T::GetStaticType()) << " size=" << sizeof(T) << " align=" << alignof(T)
                      << " trivial_copy=" << std::is_trivially_copyable_v<T> << " trivial_dtor=" << std::is_trivially_destructible_v<T>
                      << " trivial_default=" << std::is_trivially_default_constructible_v<T> << '\n';
        };
        (test_type.template operator()<std::tuple_element_t<Indices, CommandTypes>>(), ...);
    }

    struct LifetimeProbe
    {
        std::atomic<u32> &_destroy_count;
        std::thread::id &_destroy_thread;
        ~LifetimeProbe()
        {
            _destroy_thread = std::this_thread::get_id();
            _destroy_count.fetch_add(1u);
        }
    };

    struct UploadProbe : UploadParams
    {
        explicit UploadProbe(u32 *destroy_count) : _destroy_count(destroy_count) {}
        ~UploadProbe() override { ++*_destroy_count; }
        u32 *_destroy_count;
    };

    // Its constructor always throws, so no unregistered derived object can reach typed destruction.
    struct ThrowingCommand : CommandCustom
    {
        ThrowingCommand() { throw std::runtime_error("injected packet construction failure"); }
    };

    void TestCapturesAndUpload()
    {
        auto &pool = CommandPool::Get();
        std::atomic<u32> destroy_count{0u};
        std::thread::id destroy_thread;
        auto probe = std::make_shared<LifetimeProbe>(destroy_count, destroy_thread);
        auto weak_probe = std::weak_ptr(probe);
        auto command = pool.Alloc<CommandCustom>();
        command->_func = [probe](RHICommandBuffer *) {};
        probe.reset();
        Require(!weak_probe.expired(), "Callback did not retain its value-owned capture");
        pool.DeAlloc(command);
        Require(weak_probe.expired() && destroy_count == 1u, "Cancelled callback capture must be destroyed exactly once");
        Require(destroy_thread == std::this_thread::get_id(), "Cancellation released capture on an unexpected thread");
        pool.DeAlloc(command);
        Require(destroy_count == 1u, "Duplicate return destroyed callback twice");

        auto buffer_probe = std::make_shared<LifetimeProbe>(destroy_count, destroy_thread);
        std::weak_ptr<LifetimeProbe> weak_buffer_probe(buffer_probe);
        auto readback = pool.Alloc<CommandReadBack>();
        readback->_callback = [buffer_probe](const u8 *, u32) {};
        buffer_probe.reset();
        pool.DeAlloc(readback);
        Require(weak_buffer_probe.expired() && destroy_count == 2u, "Buffer readback callback capture leaked");

        auto profiler = pool.Alloc<CommandProfiler>();
        profiler->_name.assign(4096u, 'p');
        pool.DeAlloc(profiler);

        u32 upload_destroy_count = 0u;
        for (u32 iteration = 0u; iteration < 256u; ++iteration)
        {
            auto upload = pool.Alloc<CommandGpuResourceUpload>();
            Require(upload->_params == nullptr, "Fresh upload packet must not own an indeterminate pointer");
            upload->_params = AL_NEW(UploadProbe, &upload_destroy_count);
            Require(upload->_params != nullptr, "Upload probe allocation failed");
            pool.DeAlloc(upload);
        }
        Require(upload_destroy_count == 256u, "Upload params were not deleted exactly once");

        try
        {
            pool.Alloc<ThrowingCommand>();
            Require(false, "Injected command constructor did not throw");
        }
        catch (const std::runtime_error &error)
        {
            Require(std::string_view(error.what()) == "injected packet construction failure", "Unexpected construction exception");
        }
    }

    void TestReadbacksAndRayPackets()
    {
        auto &pool = CommandPool::Get();
        std::atomic<u32> destroy_count{0u};
        std::thread::id destroy_thread;
        for (u32 iteration = 0u; iteration < 1000u; ++iteration)
        {
            auto readback = pool.Alloc<CommandReadBackTexture>();
            const u32 count = 33u + (iteration * 17u) % 1024u;
            readback->_sub_resources.resize(count);
            readback->_sub_resources.back()._subresource = iteration;
            auto probe = std::make_shared<LifetimeProbe>(destroy_count, destroy_thread);
            std::weak_ptr<LifetimeProbe> weak_probe(probe);
            readback->_callback = [probe](ImageCaptureReadbackData &&) {};
            probe.reset();
            pool.DeAlloc(readback);
            Require(weak_probe.expired(), "Readback callback capture leaked");
        }
        Require(destroy_count == 1000u, "Readback callbacks were not destroyed exactly once");
        for (u32 iteration = 0u; iteration < 10000u; ++iteration)
        {
            auto rays = pool.Alloc<CommandDispatchRays>();
            rays->_bindings._entry_count = 32u;
            rays->_bindings._entries.back()._slot = static_cast<u16>(iteration);
            rays->_bindings._cbuf_data.back() = static_cast<u8>(iteration);
            pool.DeAlloc(rays);
            auto build = pool.Alloc<CommandBuildAS>();
            build->_scratch_size = iteration;
            pool.DeAlloc(build);
        }
    }

    void TestConcurrentGrowth()
    {
        constexpr u32 kThreadCount = 8u;
        constexpr u32 kCommandsPerThread = 900u;
        std::barrier ready(kThreadCount);
        Array<std::thread, kThreadCount> workers;
        Array<std::vector<CommandCustom *>, kThreadCount> commands;
        std::atomic<u32> executed{0u};
        for (u32 worker_index = 0u; worker_index < kThreadCount; ++worker_index)
        {
            workers[worker_index] = std::thread([&, worker_index]
            {
                auto &local = commands[worker_index];
                local.reserve(kCommandsPerThread);
                for (u32 command_index = 0u; command_index < kCommandsPerThread; ++command_index)
                {
                    auto command = CommandPool::Get().Alloc<CommandCustom>();
                    command->_func = [&executed](RHICommandBuffer *) { executed.fetch_add(1u); };
                    local.push_back(command);
                }
                ready.arrive_and_wait();
                for (auto command : local)
                {
                    command->_func(nullptr);
                    CommandPool::Get().DeAlloc(command);
                }
            });
        }
        for (auto &worker : workers) worker.join();
        std::unordered_set<CommandCustom *> unique;
        for (const auto &local : commands)
            for (auto command : local) Require(unique.insert(command).second, "Concurrent acquire returned an active payload twice");
        Require(executed == kThreadCount * kCommandsPerThread, "Concurrent packet contents changed before consumption");
    }
}

int main()
{
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    LogMgr::Init();
    try
    {
        std::cout << "stage=pool-init\n";
        CommandPool::Init();
        auto *initial_pool = &CommandPool::Get();
        CommandPool::Init();
        Require(&CommandPool::Get() == initial_pool, "Repeated Init replaced a live pool");
        CommandPool::Get().DeAlloc(nullptr);
        Require(std::string_view(GfxCommandTypeName(EGpuCommandType::kCount)) == "Unknown", "Sentinel must not name a submit-capable packet");
        Require(std::string_view(GfxCommandTypeName(static_cast<EGpuCommandType>(255u))) == "Unknown", "Invalid enum must not name a valid packet");
        TestAllTypes(std::make_index_sequence<std::tuple_size_v<CommandTypes>>{});
        std::cout << "stage=captures-upload\n";
        TestCapturesAndUpload();
        std::cout << "stage=readbacks-rays\n";
        TestReadbacksAndRayPackets();
        std::cout << "stage=concurrent-growth\n";
        TestConcurrentGrowth();
#if defined(_DEBUG)
        const auto statistics = CaptureCommandPoolStatistics();
        Require(statistics._construct_count == statistics._destruct_count && statistics._live_count == 0u, "Packet ctor/dtor totals differ");
        Require(statistics._acquire_count == statistics._release_count, "Payload acquire/release totals differ");
        Require(statistics._construction_failure_count == 1u && statistics._duplicate_return_count == 1u, "Exception/duplicate diagnostics differ");
        Require(statistics._peak_live_count >= 7200u && statistics._payload_capacity >= 7200u, "Concurrent test did not force pool growth");
        std::cout << "construct=" << statistics._construct_count << " destruct=" << statistics._destruct_count
                  << " acquire=" << statistics._acquire_count << " release=" << statistics._release_count
                  << " live=" << statistics._live_count << " peak=" << statistics._peak_live_count
                  << " capacity=" << statistics._payload_capacity << " constructor_failures=" << statistics._construction_failure_count
                  << " duplicate_returns=" << statistics._duplicate_return_count << '\n';
#endif
        CommandPool::Shutdown();
        CommandPool::Shutdown();
        CommandPool::Init();
        auto command = CommandPool::Get().Alloc<CommandCustom>();
        CommandPool::Get().DeAlloc(command);
        CommandPool::Shutdown();
        LogMgr::Shutdown();
        std::cout << "PASS GfxCommandLifetimeSmoke\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL " << error.what() << '\n';
        CommandPool::Shutdown();
        LogMgr::Shutdown();
        return 1;
    }
}
