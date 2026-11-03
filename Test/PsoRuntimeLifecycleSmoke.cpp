#include "Render/GraphicsPipelineStateObject.h"
#include "Framework/Common/Log.h"

#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace Ailu;
using namespace Ailu::Render;

static void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static Ref<const GraphicsPsoRequest> MakeInvalidRequest(u64 value)
{
    auto request = MakeRef<GraphicsPsoRequest>();
    request->_key = {value, value ^ 0x5a5a5a5a5a5a5a5aull};
    request->_canonical_bytes = {static_cast<u8>(value)};
    request->_shader_name = "M2Lifecycle";
    request->_pass_name = "InvalidBackend";
    return request;
}

static void TestPendingSingleFlight(GraphicsPipelineStateMgr &manager)
{
    const auto request = MakeInvalidRequest(1u);
    const auto first = manager.GetOrRequest(request, EPsoRequestPolicy::kMayDefer);
    Require(first.IsValid(), "MayDefer returns a valid generation");
    Require(manager.GetStatus(first) == EPsoStatus::kPending, "MayDefer leaves the entry pending");

    std::vector<PsoHandle> handles(100u);
    std::vector<std::jthread> readers;
    readers.reserve(handles.size());
    for (u32 index = 0u; index < handles.size(); ++index)
    {
        readers.emplace_back([index, &handles, &manager, request]
        {
            handles[index] = manager.GetOrRequest(request, EPsoRequestPolicy::kMayDefer);
        });
    }
    readers.clear();
    for (const auto &handle : handles)
    {
        Require(handle._key == first._key && handle._generation == first._generation,
                "Concurrent same-key requests share one generation");
    }
    Require(manager.GetRuntimeStats()._native_create_count == 0u, "MayDefer does not create natively");
}

static void TestFailureAndRetry(GraphicsPipelineStateMgr &manager)
{
    const auto request = MakeInvalidRequest(2u);
    const auto first = manager.GetOrRequest(request, EPsoRequestPolicy::kMustComplete);
    Require(manager.GetStatus(first) == EPsoStatus::kFailed, "Invalid backend reaches Failed");
    Require(!manager.GetFailure(first).empty(), "Failed entry keeps a diagnostic");
    Require(manager.TryAcquireReady(first) == nullptr, "Failed entry cannot be acquired");

    const auto retried = manager.RetryFailed(request);
    Require(retried.IsValid() && retried._generation != first._generation, "Explicit retry advances generation");
    Require(manager.GetStatus(retried) == EPsoStatus::kFailed, "Retry failure is terminal and observable");

    std::atomic<u32> failed_requests = 0u;
    std::vector<std::jthread> readers;
    for (u32 index = 0u; index < 100u; ++index)
    {
        readers.emplace_back([&manager, request, &failed_requests]
        {
            const auto handle = manager.GetOrRequest(request, EPsoRequestPolicy::kMustComplete);
            if (manager.GetStatus(handle) == EPsoStatus::kFailed)
                failed_requests.fetch_add(1u, std::memory_order_relaxed);
        });
    }
    readers.clear();
    Require(failed_requests == 100u, "Failed entries do not retry on every frame");
}

static void TestRuntimeAliases()
{
    GraphicsPipelineStateMgr manager;
    RuntimePsoKey first_key;
    first_key._snapshot_id = 100u;
    const auto request = MakeInvalidRequest(100u);
    Require(manager.FindRuntimeRequest(first_key) == nullptr, "Runtime key initially misses");
    manager.RegisterRuntimeRequest(first_key, request);
    for (u32 index = 0; index < 1000u; ++index)
        Require(manager.FindRuntimeRequest(first_key) == request, "Runtime hits reuse the immutable request");

    auto second_key = first_key;
    ++second_key._snapshot_id;
    Require(manager.FindRuntimeRequest(second_key) == nullptr, "New shader snapshot misses runtime cache");
    manager.RegisterRuntimeRequest(second_key, request);
    Require(manager.GetRuntimeStats()._new_request_count == 1u, "Runtime aliases share one canonical entry");
    auto topology_key = first_key;
    topology_key._topology = ETopology::kLine;
    Require(manager.FindRuntimeRequest(topology_key) == nullptr, "Topology is part of runtime identity");
    auto format_key = first_key;
    format_key._rt_state._depth_rt = EALGFormat::kALGFormatR32_FLOAT;
    Require(manager.FindRuntimeRequest(format_key) == nullptr, "RT formats are part of runtime identity");
    auto blend_key = first_key;
    blend_key._blend_state._b_enable = !blend_key._blend_state._b_enable;
    Require(manager.FindRuntimeRequest(blend_key) == nullptr, "Blend fields are part of runtime identity");
    auto raster_key = first_key;
    raster_key._raster_state._is_conservative = !raster_key._raster_state._is_conservative;
    Require(manager.FindRuntimeRequest(raster_key) == nullptr, "Raster fields are part of runtime identity");
    auto depth_key = first_key;
    depth_key._depth_stencil_state._b_depth_write = !depth_key._depth_stencil_state._b_depth_write;
    Require(manager.FindRuntimeRequest(depth_key) == nullptr, "Depth fields are part of runtime identity");

    std::vector<std::jthread> writers;
    for (u32 index = 0; index < 16u; ++index)
        writers.emplace_back([&manager, first_key, request] { manager.RegisterRuntimeRequest(first_key, request); });
    writers.clear();
    Require(manager.GetRuntimeStats()._new_request_count == 1u, "Concurrent aliases retain canonical single-flight");
    manager.EnsureReady(manager.GetOrRequest(request, EPsoRequestPolicy::kMayDefer));
    Require(manager.FindRuntimeRequest(first_key) == request, "Failed entries retain runtime aliases");
    auto replacement = MakeInvalidRequest(100u);
    manager.RetryFailed(replacement, EPsoRequestPolicy::kMayDefer);
    Require(manager.FindRuntimeRequest(first_key) == replacement, "Aliases observe explicit retry request replacement");
    manager.Close();
    Require(manager.FindRuntimeRequest(first_key) == nullptr, "Shutdown rejects runtime lookups");
}

static void TestShutdownWakesPending()
{
    GraphicsPipelineStateMgr manager;
    const auto request = MakeInvalidRequest(3u);
    const auto handle = manager.GetOrRequest(request, EPsoRequestPolicy::kMayDefer);
    Ref<GraphicsPipelineStateObject> result;
    std::jthread waiter([&manager, handle, &result]
    {
        result = manager.EnsureReady(handle);
    });
    manager.Close();
    waiter.join();
    Require(result == nullptr, "Shutdown does not publish an invalid PSO");
    Require(manager.GetStatus(handle) == EPsoStatus::kFailed, "Shutdown terminates Pending as Failed");
    Require(!manager.GetFailure(handle).empty(), "Shutdown preserves a failure diagnostic");
    Require(!manager.GetOrRequest(request).IsValid(), "Shutdown rejects new PSO requests");
}

static void TestCommandTopology()
{
    CommandRecordingContext context;
    context.ConfigureTopology(RHI::EPrimitiveTopology::kLineStrip);
    Require(context._current_topology == ETopology::kLine &&
            context._current_primitive_topology == RHI::EPrimitiveTopology::kLineStrip, "Line strip retains exact command-local IA topology");
    context.ConfigureTopology(ETopology::kLine);
    Require(context._current_primitive_topology == RHI::EPrimitiveTopology::kLineList,
            "Legacy line setter restores list even when the native PSO family is unchanged");
    context.ConfigureTopology(RHI::EPrimitiveTopology::kTriangleStrip);
    context.Clear();
    Require(context._current_primitive_topology == RHI::EPrimitiveTopology::kTriangleList, "Context reset restores triangle list");
    bool rejected = false;
    try { context.ConfigureTopology(RHI::EPrimitiveTopology::kPatchList); }
    catch (const std::invalid_argument &) { rejected = true; }
    Require(rejected, "Unsupported tessellation cannot silently bind triangle topology");
}

int main()
{
    bool log_initialized = false;
    try
    {
        LogMgr::Init();
        log_initialized = true;
        GraphicsPipelineStateMgr manager;
        TestPendingSingleFlight(manager);
        TestFailureAndRetry(manager);
        TestRuntimeAliases();
        TestShutdownWakesPending();
        TestCommandTopology();
        LogMgr::Shutdown();
        log_initialized = false;
        std::cout << "PsoRuntimeLifecycleSmoke PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        if (log_initialized)
            LogMgr::Shutdown();
        std::cerr << "PsoRuntimeLifecycleSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
