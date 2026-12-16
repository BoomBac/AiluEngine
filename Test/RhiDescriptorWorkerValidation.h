#pragma once
#include "RhiFramePoolValidation.h"
#include "RhiDescriptorValidation.h"
#include "RHI/DX12/DescriptorManager.h"
#include "Framework/Common/EngineConfig.h"

namespace Ailu::Tests
{
    inline void RunDescriptorWorkerStop(Application &app, u32 iterations, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &allocator = *static_cast<D3DContext &>(context).ValidationDescriptorAllocator();
        // Finish startup shader/material publication before installing jobs deliberately gated on Main's Stop.
        context.EndFrame();
        context.WaitForGpu(); allocator.CollectCompleted();
        const auto baseline = allocator.ReadValidationStatistics();
        std::atomic<bool> release{false};
        struct RestoreRendering
        {
            Application &_app;
            GraphicsContext &_context;
            std::atomic<bool> &_release;
            bool _jobs;
            ~RestoreRendering()
            {
                _release.store(true);
                StopRenderWorkerForValidation(_app, _context);
                g_engine_config.enable_graphics_job = _jobs;
            }
        } restore{app, context, release, g_engine_config.enable_graphics_job};
        g_engine_config.enable_graphics_job = true;
        auto staging = allocator.Allocate();
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1u;
        static_cast<D3DContext &>(context).GetDevice()->CreateShaderResourceView(nullptr, &srv, std::get<0>(staging.At(0u)));
        staging.MarkWritten();
        std::ofstream trace(directory / "worker-stop.csv");
        trace << "iteration,entered,before_used,before_owners,after_used,after_owners,canceled_delta,submitted_delta,stop_ms\n";
        constexpr u32 kRecordings = 6u;
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            release.store(false);
            std::atomic<u32> entered{0u}, timed_out{0u};
            struct StopIteration
            {
                Application &_app;
                GraphicsContext &_context;
                std::atomic<bool> &_release;
                ~StopIteration()
                {
                    _release.store(true);
                    StopRenderWorkerForValidation(_app, _context);
                }
            } stop_iteration{app, context, release};
            const auto before = allocator.ReadValidationStatistics();
            app.SetMultiThreadRendering(true);
            for (u32 index = 0u; index < kRecordings; ++index)
            {
                auto command = CommandBufferPool::Get("DESC-08 recording paused before submit");
                command->RecordNativeCallback([&](RHICommandBuffer *native_command)
                {
                    auto owner = static_cast<D3DCommandBuffer *>(native_command)->GetDescriptorRecording(allocator);
                    allocator.GetBindGpuHandle(staging, owner);
                    ++entered;
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    while (!release.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
                    if (!release.load()) ++timed_out;
                });
                context.ExecuteCommandBuffer(command);
                CommandBufferPool::Release(command);
            }
            context.EndFrame();
            app.NotifyRender();
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (entered.load() != kRecordings && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
            if (entered.load() != kRecordings)
            {
                release.store(true);
                StopRenderWorkerForValidation(app, context);
                throw std::runtime_error("DESC-08 did not reach all native recording owners before Stop");
            }
            const auto paused = allocator.ReadValidationStatistics();
            RequirePool(paused._ring_used >= 1u && paused._recording_owners >= baseline._recording_owners + kRecordings,
                std::format("DESC-08 pending reservations: used={} owners={} baseline_owners={} entered={} timeouts={}",
                    paused._ring_used, paused._recording_owners, baseline._recording_owners, entered.load(), timed_out.load()).c_str());
            const auto start = std::chrono::steady_clock::now();
            // Release the jobs only after Stop has had time to request cancellation and join the render worker.
            std::jthread release_jobs([&] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); release.store(true); });
            StopRenderWorkerForValidation(app, context);
            const double stop_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            allocator.CollectCompleted();
            const auto after = allocator.ReadValidationStatistics();
            RequirePool(timed_out.load() == 0u && after._ring_used == baseline._ring_used &&
                after._recording_owners == baseline._recording_owners && after._recordings_canceled >= before._recordings_canceled + kRecordings &&
                after._reservations_submitted == before._reservations_submitted, "DESC-08 leaked, submitted or double-retired a canceled recording");
            trace << iteration << ',' << entered.load() << ',' << paused._ring_used << ',' << paused._recording_owners << ','
                << after._ring_used << ',' << after._recording_owners << ',' << after._recordings_canceled - before._recordings_canceled << ','
                << after._reservations_submitted - before._reservations_submitted << ',' << stop_ms << '\n' << std::flush;
        }
        allocator.Free(std::move(staging)); allocator.ReleaseSpace();
        context.WaitForGpu();
#endif
    }
}
