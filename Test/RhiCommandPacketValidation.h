#pragma once
#include "Render/Shader.h"
#include "RhiFramePoolValidation.h"
#include "RhiDescriptorWorkerValidation.h"
#include "RHI/DX12/DescriptorManager.h"
#include "Framework/Common/JobSystem.h"
#include "Render/GpuCommandWorker.h"
#include "Render/RenderTexturePool.h"
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#endif
#include <array>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>

namespace Ailu::Tests
{
    struct CommandCaptureProbe
    {
        std::atomic<u32> &_destroyed;
        std::atomic<u32> *_individual = nullptr;
        explicit CommandCaptureProbe(std::atomic<u32> &destroyed, std::atomic<u32> *individual = nullptr)
            : _destroyed(destroyed), _individual(individual) {}
        ~CommandCaptureProbe() { if (_individual) ++*_individual; ++_destroyed; }
    };

    inline void RunCommandFlushPrefixIntegration(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        app.SetMultiThreadRendering(false);
        context.EndFrame();
        context.WaitForGpu();
        struct RestoreJobs
        {
            Application &_app;
            bool _jobs;
            ~RestoreJobs() { _app.SetMultiThreadRendering(false); g_engine_config.enable_graphics_job = _jobs; }
        } restore{app, g_engine_config.enable_graphics_job};
        g_engine_config.enable_graphics_job = true;

        struct PrefixGate
        {
            std::mutex _mutex;
            std::condition_variable _condition;
            bool _entered = false;
            bool _release = false;
            std::atomic<bool> _prefix_recorded{false};
            std::atomic<bool> _later_recorded{false};
            std::atomic<bool> _later_published{false};
            std::exception_ptr _producer_failure;

            void EnterAndWait()
            {
                std::unique_lock lock(_mutex);
                _entered = true;
                _condition.notify_all();
                if (!_condition.wait_for(lock, std::chrono::seconds(8), [this] { return _release; }))
                    throw std::runtime_error("CMD-FLUSH prefix record gate timed out");
            }

            bool WaitUntilEntered()
            {
                std::unique_lock lock(_mutex);
                return _condition.wait_for(lock, std::chrono::seconds(8), [this] { return _entered; });
            }

            void Release()
            {
                std::lock_guard lock(_mutex);
                _release = true;
                _condition.notify_all();
            }
        } prefix_gate;
        struct PrefixGateRelease
        {
            PrefixGate &_gate;
            ~PrefixGateRelease() { _gate.Release(); }
        } release_prefix_on_exit{prefix_gate};

        auto prefix_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto prefix_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        auto later_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto later_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        constexpr u32 kPrefixSeed = 0x2a10u;
        constexpr u32 kLaterSeed = 0x7b20u;
        FillUpload(prefix_upload.Get(), kPrefixSeed);
        FillUpload(later_upload.Get(), kLaterSeed);
        const u64 frame_before = context.GetFrameCount();
        const auto display_before = RenderingStates::DisplayData();
        const u64 cpu_fence_before = context.GetFenceValueCPU();
        Ref<CommandBuffer> prefix_command;
        auto later_data_command = CommandBufferPool::Get("CMD-FLUSH later ingress readback");
        later_data_command->RecordNativeCallback([later_upload, later_readback, &prefix_gate](RHICommandBuffer *recording)
        {
            auto *native = static_cast<D3DCommandBuffer *>(recording);
            native->RetainResource(later_upload.Get());
            native->RetainResource(later_readback.Get());
            native->NativeCmdList()->CopyBufferRegion(later_readback.Get(), 0u, later_upload.Get(), 0u, 256u);
            prefix_gate._later_recorded.store(true, std::memory_order_release);
        });

        QueueGate queue_gate(device, native_context.GetValidationQueue());
        std::jthread producer;
        try
        {
            prefix_command = CommandBufferPool::Get("CMD-FLUSH blocked prefix readback");
            prefix_command->RecordNativeCallback([prefix_upload, prefix_readback, &prefix_gate](RHICommandBuffer *recording)
            {
                prefix_gate.EnterAndWait();
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(prefix_upload.Get());
                native->RetainResource(prefix_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(prefix_readback.Get(), 0u, prefix_upload.Get(), 0u, 256u);
                prefix_gate._prefix_recorded.store(true, std::memory_order_release);
            });
            context.ExecuteCommandBuffer(prefix_command);
            CommandBufferPool::Release(prefix_command);
            prefix_command.reset();
            producer = std::jthread([&]
            {
                try
                {
                    if (!prefix_gate.WaitUntilEntered())
                        throw std::runtime_error("CMD-FLUSH producer did not observe the blocked prefix recorder");
                    context.ExecuteCommandBuffer(later_data_command);
                    CommandBufferPool::Release(later_data_command);
                    later_data_command.reset();
                    prefix_gate._later_published.store(true, std::memory_order_release);
                }
                catch (...)
                {
                    prefix_gate._producer_failure = std::current_exception();
                    if (later_data_command)
                        CommandBufferPool::Release(later_data_command);
                }
                prefix_gate.Release();
            });

            // The later producer only enqueues after FlushPending has captured its prefix and started recording it.
            context.FlushPendingCommands();
            producer.join();
            if (prefix_gate._producer_failure)
                std::rethrow_exception(prefix_gate._producer_failure);
            const u64 prefix_fence = context.GetFenceValueCPU();
            RequirePool(prefix_gate._later_published.load(std::memory_order_acquire), "CMD-FLUSH later producer did not publish its group");
            RequirePool(prefix_gate._prefix_recorded.load(std::memory_order_acquire), "CMD-FLUSH prefix was not natively recorded");
            RequirePool(!prefix_gate._later_recorded.load(std::memory_order_acquire), "CMD-FLUSH consumed ingress published after its prefix snapshot");
            RequirePool(prefix_fence > cpu_fence_before, "CMD-FLUSH did not submit the captured native prefix");
            RequirePool(context.GetFenceValueGPU() < prefix_fence && !queue_gate.Expired(),
                        "CMD-FLUSH waited for the prefix GPU fence or the controlled queue gate expired");
            RequirePool(context.GetFrameCount() == frame_before && RenderingStates::DisplayData()._frame_id == display_before._frame_id,
                        "CMD-FLUSH sealed/completed the open frame while draining its prefix");

            // Wait only after proving the flush returned while this actual submitted fence was GPU-blocked.
            queue_gate.Release();
            context.WaitForFence(prefix_fence);
            CheckReadback(prefix_readback.Get(), kPrefixSeed);
            RequirePool(!prefix_gate._later_recorded.load(std::memory_order_acquire), "Later ingress ran before a subsequent drain");

            context.FlushPendingCommands();
            const u64 later_fence = context.GetFenceValueCPU();
            RequirePool(later_fence > prefix_fence && prefix_gate._later_recorded.load(std::memory_order_acquire),
                        "A later flush did not submit the excluded ingress group");
            RequirePool(context.GetFrameCount() == frame_before && RenderingStates::DisplayData()._frame_id == display_before._frame_id,
                        "A second prefix drain sealed/completed the open frame");
            context.WaitForFence(later_fence);
            CheckReadback(later_readback.Get(), kLaterSeed);

            // A blocked production recording exception must propagate through the synchronous flush and cancel its later prefix tail.
            PrefixGate failure_gate;
            std::atomic<bool> failure_later_recorded{false}, failure_later_published{false};
            Ref<CommandBuffer> failure_prefix_command = CommandBufferPool::Get("CMD-FLUSH injected failure prefix");
            failure_prefix_command->RecordNativeCallback([&failure_gate](RHICommandBuffer *)
            {
                failure_gate.EnterAndWait();
                throw std::runtime_error("CMD-FLUSH injected blocked prefix failure");
            });
            Ref<CommandBuffer> failure_later_command = CommandBufferPool::Get("CMD-FLUSH canceled later ingress");
            failure_later_command->RecordNativeCallback([&failure_later_recorded](RHICommandBuffer *)
            {
                failure_later_recorded.store(true, std::memory_order_release);
            });
            context.ExecuteCommandBuffer(failure_prefix_command);
            CommandBufferPool::Release(failure_prefix_command);
            failure_prefix_command.reset();
            std::exception_ptr failure_producer_error;
            std::jthread failure_producer([&]
            {
                try
                {
                    if (!failure_gate.WaitUntilEntered())
                        throw std::runtime_error("CMD-FLUSH failure producer did not observe the blocked prefix recorder");
                    context.ExecuteCommandBuffer(failure_later_command);
                    CommandBufferPool::Release(failure_later_command);
                    failure_later_command.reset();
                    failure_later_published.store(true, std::memory_order_release);
                }
                catch (...)
                {
                    failure_producer_error = std::current_exception();
                    if (failure_later_command)
                        CommandBufferPool::Release(failure_later_command);
                }
                failure_gate.Release();
            });
            struct FailureGateRelease
            {
                PrefixGate &_gate;
                ~FailureGateRelease() { _gate.Release(); }
            } release_failure_gate{failure_gate};
            const u64 cpu_fence_before_failure = context.GetFenceValueCPU();
            bool flush_failure_propagated = false;
            try
            {
                context.FlushPendingCommands();
            }
            catch (const std::runtime_error &error)
            {
                flush_failure_propagated = String(error.what()).find("CMD-FLUSH injected blocked prefix failure") != String::npos;
            }
            failure_producer.join();
            if (failure_producer_error)
                std::rethrow_exception(failure_producer_error);
            const bool failure_tail_canceled = failure_later_published.load(std::memory_order_acquire) &&
                !failure_later_recorded.load(std::memory_order_acquire);
            RequirePool(flush_failure_propagated, "CMD-FLUSH swallowed or changed a blocked prefix recording failure");
            RequirePool(failure_tail_canceled, "CMD-FLUSH submitted ingress after its failed prefix");
            RequirePool(context.GetFenceValueCPU() == cpu_fence_before_failure,
                        "CMD-FLUSH submitted an incomplete failed prefix or its tail");
            RequirePool(context.GetFrameCount() == frame_before && RenderingStates::DisplayData()._frame_id == display_before._frame_id,
                        "CMD-FLUSH failure sealed/completed the open frame");

            std::ofstream(directory / "command-flush-prefix.json")
                << "{\"passed\":true,\"actual_dx12_queue\":true,\"prefix_readback\":true,\"later_readback\":true,"
                   "\"later_excluded_until_second_flush\":true,\"flush_returned_while_gpu_blocked\":true,"
                   "\"record_failure_propagated\":true,\"failure_tail_canceled\":true,"
                   "\"open_frame_preserved\":true,\"cpu_fence_before\":" << cpu_fence_before
                << ",\"prefix_fence\":" << prefix_fence << ",\"later_fence\":" << later_fence << "}\n";
        }
        catch (...)
        {
            prefix_gate.Release();
            queue_gate.Release();
            if (producer.joinable())
                producer.join();
            if (prefix_command)
                CommandBufferPool::Release(prefix_command);
            if (later_data_command)
                CommandBufferPool::Release(later_data_command);
            throw;
        }
        if (later_data_command)
            CommandBufferPool::Release(later_data_command);
        // The injected prefix failure was verified above; only an explicit Stop acknowledges its sticky Worker outcome.
        context.SetMultiThreadRendering(false);
        context.EndFrame();
        context.WaitForGpu();
#else
        (void) app;
        (void) directory;
#endif
    }

    inline void RunCommandPacketWorker(Application &app, u32 seed, u32 iterations, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        context.EndFrame();
        context.WaitForGpu();
        struct RestoreJobs
        {
            Application &_app;
            bool _jobs;
            ~RestoreJobs() { _app.SetMultiThreadRendering(false); g_engine_config.enable_graphics_job = _jobs; }
        } restore{app, g_engine_config.enable_graphics_job};
        std::ofstream words(directory / "command-gpu-words.csv");
        words << "iteration,parallel,group,word,observed\n";
        const auto capture_words = [&](ID3D12Resource *readback, u32 iteration, i32 parallel, u32 group)
        {
            const D3D12_RANGE read_range{0u, 256u}, no_write{0u, 0u};
            u32 *data = nullptr;
            RequirePool(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&data))), "CMD GPU result map failed");
            for (u32 word = 0u; word < 64u; ++word) words << iteration << ',' << parallel << ',' << group << ',' << word << ',' << data[word] << '\n';
            readback->Unmap(0u, &no_write);
            words << std::flush;
        };
        std::ofstream ordering(directory / "command-ordering.csv");
        ordering << "iteration,parallel,completion_0,completion_1,completion_2,destroyed,words_checked,record_ms\n";
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
            for (const bool parallel : {false, true})
            {
                g_engine_config.enable_graphics_job = parallel;
                auto resource = CreateBaselineResource(device, 0x400000u + iteration * 2u + parallel);
                auto initial_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
                FillUpload(initial_upload.Get(), seed + iteration * 100u + 30000u);
                auto initial = RHICommandBufferPool::Get("CMD07 deterministic chain initializer");
                auto *initial_native = static_cast<D3DCommandBuffer *>(initial.get());
                initial_native->RequireState(resource, EResourceState::kCopyDest);
                initial_native->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, initial_upload.Get(), 0u, 256u);
                context.WaitForFence(context.ExecuteRHICommandBuffers({initial.get()}));
                RHICommandBufferPool::Release(initial);
                std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 3> uploads, readbacks;
                struct RecordingState
                {
                    std::atomic<i32> _turn{2};
                    std::atomic<u32> _completed{0u}, _destroyed{0u}, _timeouts{0u};
                    std::array<u32, 3> _completion{};
                };
                auto state = MakeRef<RecordingState>();
                for (u32 index = 0u; index < 3u; ++index)
                {
                    uploads[index] = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
                    readbacks[index] = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
                    FillUpload(uploads[index].Get(), seed + iteration * 100u + index * 10000u);
                    auto command = CommandBufferPool::Get("CMD07 ordered frontend group");
                    auto probe = MakeRef<CommandCaptureProbe>(state->_destroyed);
                    command->RecordNativeCallback([state, probe, resource, upload = uploads[index], readback = readbacks[index], index, parallel]
                        (RHICommandBuffer *recording)
                    {
                        if (parallel)
                        {
                            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                            while (state->_turn.load() != static_cast<i32>(index) && std::chrono::steady_clock::now() < deadline)
                                std::this_thread::yield();
                            if (state->_turn.load() != static_cast<i32>(index)) ++state->_timeouts;
                        }
                        auto *native = static_cast<D3DCommandBuffer *>(recording);
                        native->RequireState(resource, EResourceState::kCopySource);
                        native->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, resource.Get(), 0u, 256u);
                        native->RequireState(resource, EResourceState::kCopyDest);
                        native->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload.Get(), 0u, 256u);
                        state->_completion[index] = state->_completed.fetch_add(1u);
                        if (parallel) --state->_turn;
                    });
                    context.ExecuteCommandBuffer(command);
                    CommandBufferPool::Release(command);
                }
                const auto start = std::chrono::steady_clock::now();
                context.EndFrame();
                const double record_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                context.WaitForGpu();
                for (u32 index = 0u; index < 3u; ++index)
                {
                    capture_words(readbacks[index].Get(), iteration, parallel, index);
                    CheckReadback(readbacks[index].Get(), seed + iteration * 100u + (index ? index - 1u : 3u) * 10000u);
                }
                RequirePool(state->_timeouts.load() == 0u && state->_completed.load() == 3u && state->_destroyed.load() == 3u,
                    "CMD07 recording timeout or captured owner lifetime mismatch");
                RequirePool(state->_completion == (parallel ? std::array<u32, 3>{2u, 1u, 0u} : std::array<u32, 3>{0u, 1u, 2u}),
                    "CMD07 did not exercise opposite parallel completion order");
                const auto &display_stats = RenderingStates::DisplayData();
                RequirePool(display_stats._end_frame_ms > 0.0f &&
                    display_stats._first_submit_ms >= display_stats._first_record_begin_ms &&
                    display_stats._end_frame_ms >= display_stats._first_submit_ms &&
                    display_stats._seal_ms >= 0.0f &&
                    display_stats._submit_before_seal_count == 0u &&
                    display_stats._peak_ingress_queue_depth >= 4u,
                    std::format("CMD07 telemetry: end={} first_record={} first_submit={} seal={} before_seal={} peak_ingress={} parallel={}",
                        display_stats._end_frame_ms, display_stats._first_record_begin_ms, display_stats._first_submit_ms,
                        display_stats._seal_ms, display_stats._submit_before_seal_count, display_stats._peak_ingress_queue_depth, parallel).c_str());
                if (parallel)
                    RequirePool(display_stats._peak_in_flight_batches == 3u && display_stats._head_of_line_wait_count >= 1u,
                        "CMD07 parallel batch telemetry mismatch");
                RequirePool(RenderingStates::RenderData()._end_frame_ms == 0.0f &&
                    RenderingStates::RenderData()._peak_ingress_queue_depth == 0u,
                    "CMD07 worker telemetry was not reset for next frame");
                ordering << iteration << ',' << parallel << ',' << state->_completion[0] << ',' << state->_completion[1] << ','
                    << state->_completion[2] << ',' << state->_destroyed.load() << ",192," << record_ms << '\n' << std::flush;
            }

        g_engine_config.enable_graphics_job = false;
        std::ofstream fences(directory / "command-native-fence.csv");
        fences << "iteration,submitted,blocked_completed,completed,old_native,next_native,tracked_before,tracked_after,words_checked\n";
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            context.WaitForGpu();
            auto resource = CreateBaselineResource(device, 0x500000u + iteration);
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD), readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            FillUpload(upload.Get(), seed + iteration);
            auto recording = RHICommandBufferPool::Get("CMD08 gated native recording");
            auto *native = static_cast<D3DCommandBuffer *>(recording.get());
            native->RequireState(resource, EResourceState::kCopyDest);
            native->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload.Get(), 0u, 256u);
            native->RequireState(resource, EResourceState::kCopySource);
            native->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, resource.Get(), 0u, 256u);
            QueueGate gate(device, native_context.GetValidationQueue());
            const u64 submitted = context.ExecuteRHICommandBuffers({recording.get()});
            RHICommandBufferPool::Release(recording);
            // Exercise the public method directly: the pool's own IsReady gate would hide an incomplete method-level fence check.
            recording->ReleaseTrackedResources();
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            auto next = RHICommandBufferPool::Get("CMD08 must not reset in-flight allocator");
            const auto blocked_completed = context.GetFenceValueGPU();
            const bool tracked_before = static_cast<bool>(native->StateTracker().States().at(resource._state_id)._resource);
            RequirePool(!gate.Expired() && blocked_completed < submitted && next.get() != native && !recording->IsReady() && tracked_before,
                "CMD08 reused native allocator or released tracked resource before Fence");
            gate.Release();
            context.WaitForFence(submitted);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            const bool tracked_after = static_cast<bool>(native->StateTracker().States().at(resource._state_id)._resource);
            RequirePool(!gate.Expired() && recording->IsReady() && !tracked_after, "CMD08 completed native resource owner did not retire");
            capture_words(readback.Get(), iteration, -1, 3u);
            CheckReadback(readback.Get(), seed + iteration);
            fences << iteration << ',' << submitted << ',' << blocked_completed << ',' << context.GetFenceValueGPU() << ','
                << reinterpret_cast<uintptr_t>(native) << ',' << reinterpret_cast<uintptr_t>(next.get()) << ',' << tracked_before << ','
                << tracked_after << ",64\n" << std::flush;
            RHICommandBufferPool::Release(next);
        }

        g_engine_config.enable_graphics_job = true;
        auto &allocator = *native_context.ValidationDescriptorAllocator();
        std::ofstream stops(directory / "command-stop.csv");
        stops << "iteration,entered,destroyed_before,destroyed_after,queued_executed,early_destroy,submitted_delta,stop_ms\n";
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            struct StopState
            {
                std::atomic<bool> _release{false};
                std::atomic<u32> _entered{0u}, _destroyed{0u}, _queued_executed{0u}, _early_destroy{0u};
                std::array<std::atomic<u32>, 6> _individual_destroyed{};
            };
            auto state = MakeRef<StopState>();
            struct ReleaseStop
            {
                Application &_app;
                Ref<StopState> _state;
                ~ReleaseStop() { _state->_release.store(true); _app.SetMultiThreadRendering(false); }
            } release_stop{app, state};
            const auto before = allocator.ReadValidationStatistics();
            app.SetMultiThreadRendering(true);
            // Stream recorders before the terminal, then abort the still-unsealed frame without a Main self-wait.
            const u64 frame_id = context.ReserveSubmissionFrame();
            context.BeginSubmissionFrame(frame_id);
            for (u32 index = 0u; index < 6u; ++index)
            {
                auto command = CommandBufferPool::Get("CMD09 active recording");
                auto probe = MakeRef<CommandCaptureProbe>(state->_destroyed, &state->_individual_destroyed[index]);
                command->RecordNativeCallback([state, probe, index](RHICommandBuffer *)
                {
                    ++state->_entered;
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    while (!state->_release.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
                    if (!state->_release.load() || state->_individual_destroyed[index].load() != 0u) ++state->_early_destroy;
                });
                context.ExecuteCommandBuffer(command);
                CommandBufferPool::Release(command);
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (state->_entered.load() != 6u && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
            RequirePool(state->_entered.load() == 6u && state->_destroyed.load() == 0u, "CMD09 did not pause six live Packet owners");
            for (u32 index = 0u; index < 2u; ++index)
            {
                auto command = CommandBufferPool::Get("CMD09 queued cancellation");
                auto probe = MakeRef<CommandCaptureProbe>(state->_destroyed);
                command->RecordNativeCallback([state, probe](RHICommandBuffer *) { ++state->_queued_executed; });
                context.ExecuteCommandBuffer(command);
                CommandBufferPool::Release(command);
            }
            context.EndFrame(); // Queued cancellation packets belong before this unsealed terminal.
            const u32 destroyed_before = state->_destroyed.load();
            const auto start = std::chrono::steady_clock::now();
            std::jthread release_jobs([state] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); state->_release.store(true); });
            app.SetMultiThreadRendering(false);
            const double stop_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            const auto after = allocator.ReadValidationStatistics();
            RequirePool(state->_destroyed.load() == 8u && state->_queued_executed.load() == 0u && state->_early_destroy.load() == 0u &&
                after._reservations_submitted == before._reservations_submitted, "CMD09 Stop submitted or prematurely destroyed canceled Packets");
            stops << iteration << ',' << state->_entered.load() << ',' << destroyed_before << ',' << state->_destroyed.load() << ','
                << state->_queued_executed.load() << ',' << state->_early_destroy.load() << ','
                << after._reservations_submitted - before._reservations_submitted << ',' << stop_ms << '\n' << std::flush;
        }

        // The failed job must be joined, its captured Packet released, and its entire unsubmitted batch canceled.
        struct ExceptionState { std::atomic<u32> _destroyed{0u}, _entered{0u}, _recovered{0u}; };
        auto exception_state = MakeRef<ExceptionState>();
        const u64 before_failure = context.GetFenceValueCPU();
        for (u32 index = 0u; index < 3u; ++index)
        {
            auto command = CommandBufferPool::Get("CMD09 parallel recording exception");
            auto probe = MakeRef<CommandCaptureProbe>(exception_state->_destroyed);
            command->RecordNativeCallback([probe, exception_state, index](RHICommandBuffer *)
            {
                ++exception_state->_entered;
                if (index == 1u) throw std::runtime_error("CMD09 injected recording failure");
            });
            context.ExecuteCommandBuffer(command);
            CommandBufferPool::Release(command);
        }
        bool rejected = false;
        try { context.EndFrame(); }
        catch (const std::runtime_error &) { rejected = true; }
        const u64 after_failure = context.GetFenceValueCPU();
        RequirePool(rejected && exception_state->_entered.load() == 3u && exception_state->_destroyed.load() == 3u && before_failure == after_failure,
            "CMD09 recording exception did not join/cancel the entire unsubmitted batch");
        // Recording failure stays sticky until an explicit Stop resets the Worker lifecycle; a later Begin must not erase it.
        context.SetMultiThreadRendering(false);
        auto recovery = CommandBufferPool::Get("CMD09 retry healthy recording");
        recovery->RecordNativeCallback([exception_state](RHICommandBuffer *) { ++exception_state->_recovered; });
        context.ExecuteCommandBuffer(recovery);
        CommandBufferPool::Release(recovery);
        context.EndFrame();
        context.WaitForGpu();
        RequirePool(exception_state->_recovered.load() == 1u && !native_context.ValidationSubmissionStopped(), "CMD09 recording failure stopped a healthy queue");
        std::ofstream(directory / "command-exception.json") << "{\"rejected\":" << rejected << ",\"entered\":" << exception_state->_entered.load()
            << ",\"destroyed\":" << exception_state->_destroyed.load() << ",\"before_fence\":" << before_failure << ",\"after_fence\":" << after_failure
            << ",\"recovered\":" << exception_state->_recovered.load() << "}\n";

        struct CompletionState
        {
            std::atomic<bool> _entered{false}, _release{false}, _exited{false};
            std::atomic<u32> _timeouts{0u};
        };
        struct CompletionProbe
        {
            Ref<CompletionState> _state;
            explicit CompletionProbe(Ref<CompletionState> state) : _state(std::move(state)) {}
            ~CompletionProbe()
            {
                _state->_entered.store(true);
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (!_state->_release.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
                if (!_state->_release.load()) ++_state->_timeouts;
                _state->_exited.store(true);
            }
        };
        auto completion = MakeRef<CompletionState>();
        auto completion_probe = MakeRef<CompletionProbe>(completion);
        auto *job = JobSystem::Get().CreateJob("CMD09 completion owns captured Packet", [completion_probe] {});
        completion_probe.reset();
        auto handle = JobSystem::Get().Dispatch(job);
        const auto completion_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!completion->_entered.load() && std::chrono::steady_clock::now() < completion_deadline) std::this_thread::yield();
        const bool entered_destructor = completion->_entered.load(), ready_before = handle.IsReady();
        completion->_release.store(true);
        JobSystem::Get().Wait(handle);
        handle.Get();
        RequirePool(entered_destructor && !ready_before && completion->_exited.load() && completion->_timeouts.load() == 0u,
            "CMD09 Job completion became ready before captured Packet teardown finished");
        std::atomic<u32> abandoned_destroyed{0u};
        {
            auto abandoned = MakeRef<CommandBuffer>("CMD02 abandoned frontend owner");
            auto probe = MakeRef<CommandCaptureProbe>(abandoned_destroyed);
            abandoned->RecordNativeCallback([probe](RHICommandBuffer *) {});
        }
        RequirePool(abandoned_destroyed.load() == 1u, "CMD02 frontend destructor leaked an unsubmitted callback");
        std::ofstream(directory / "command-job-completion.json") << "{\"entered_destructor\":" << entered_destructor << ",\"ready_before\":"
            << ready_before << ",\"teardown_finished\":" << completion->_exited.load() << ",\"timeouts\":" << completion->_timeouts.load()
            << ",\"abandoned_destroyed\":" << abandoned_destroyed.load() << "}\n";

        auto mutation_state = MakeRef<CompletionState>();
        auto frontend = MakeRef<CommandBuffer>("CMD concurrent frontend mutation");
        auto mutation_probe = MakeRef<CompletionProbe>(mutation_state);
        frontend->RecordNativeCallback([mutation_probe](RHICommandBuffer *) {});
        mutation_probe.reset();
        std::exception_ptr clear_exception;
        std::jthread clearing([frontend, &clear_exception]
        {
            try { frontend->Clear(); }
            catch (...) { clear_exception = std::current_exception(); }
        });
        const auto mutation_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!mutation_state->_entered.load() && std::chrono::steady_clock::now() < mutation_deadline) std::this_thread::yield();
        bool mutation_rejected = false;
        try { frontend->SetViewport(Rect{}); }
        catch (const std::logic_error &) { mutation_rejected = true; }
        mutation_state->_release.store(true);
        clearing.join();
        RequirePool(mutation_state->_entered.load() && mutation_rejected && !clear_exception && mutation_state->_timeouts.load() == 0u,
            "Concurrent frontend mutation was not rejected before touching live storage");
        frontend->RecordNativeCallback([](RHICommandBuffer *) {});
        frontend->Clear();
        std::ofstream(directory / "command-mutation.json") << "{\"rejected\":" << mutation_rejected
            << ",\"clear_finished\":" << mutation_state->_exited.load() << ",\"recovered\":true}\n";

        struct ImmediateBorrowState
        {
            std::atomic<bool> _entered{false}, _release{false}, _clear_rejected{false};
            std::atomic<u32> _destroyed{0u}, _timeouts{0u};
        };
        auto borrow_state = MakeRef<ImmediateBorrowState>();
        auto borrowed_frontend = MakeRef<CommandBuffer>("CMD synchronous borrowed Packet guard");
        auto borrow_probe = MakeRef<CommandCaptureProbe>(borrow_state->_destroyed);
        borrowed_frontend->RecordNativeCallback([borrow_state, borrow_probe](RHICommandBuffer *)
        {
            auto state = borrow_state;
            state->_entered.store(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!state->_release.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
            if (!state->_release.load()) ++state->_timeouts;
        });
        borrow_probe.reset();
        std::exception_ptr borrow_exception;
        std::jthread conflicting_clear([borrowed_frontend, borrow_state, &borrow_exception]
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!borrow_state->_entered.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
            try { borrowed_frontend->Clear(); }
            catch (const std::logic_error &) { borrow_state->_clear_rejected.store(true); }
            catch (...) { borrow_exception = std::current_exception(); }
            borrow_state->_release.store(true);
        });
        context.ExecuteCommandBufferSync(borrowed_frontend);
        conflicting_clear.join();
        const u32 destroyed_before_clear = borrow_state->_destroyed.load();
        RequirePool(borrow_state->_entered.load() && borrow_state->_clear_rejected.load() && !borrow_exception &&
            borrow_state->_timeouts.load() == 0u && destroyed_before_clear == 0u,
            "Immediate recording allowed Clear to destroy its borrowed Packet during callback execution");
        borrowed_frontend->Clear();
        borrowed_frontend->RecordNativeCallback([](RHICommandBuffer *) {});
        borrowed_frontend->Clear();
        RequirePool(borrow_state->_destroyed.load() == 1u, "Immediate recording guard failed to restore normal Packet cleanup");
        std::ofstream(directory / "command-immediate-borrow.json") << "{\"entered\":" << borrow_state->_entered.load()
            << ",\"clear_rejected\":" << borrow_state->_clear_rejected.load() << ",\"timeouts\":" << borrow_state->_timeouts.load()
            << ",\"constructed\":1,\"destroyed_before_clear\":" << destroyed_before_clear << ",\"destroyed_after_clear\":"
            << borrow_state->_destroyed.load() << ",\"recovered\":true}\n";

        g_engine_config.enable_graphics_job = false;
        std::ofstream leases(directory / "command-temp-leases.csv");
        leases << "case,old_handle,reused_handle,recorded_native,reused_native,released_before_frame\n";
        const auto verify_lease = [&](const char *name, RTHandle old, u16 width, u16 height, uintptr_t native, uintptr_t reused)
        {
            auto *physical = g_pRenderTexturePool->Get(old);
            RequirePool(physical != nullptr, "Canceled CommandBuffer lost its still-unsealed physical lease");
            const auto physical_registry = physical->Handle();
            auto *physical_native = physical->NativeResource().As<ID3D12Resource>();
            bool released_before_frame = false;
            for (const auto &entry : *g_pRenderTexturePool)
            {
                if (entry.second._lease_id == old._id)
                    released_before_frame = entry.second._is_available;
            }
            RequirePool(released_before_frame, "Canceled CommandBuffer did not request its temporary lease return");
            // The real global terminal seals standalone leases and retires them only after CPU completion and its actual submit fence.
            context.EndFrame();
            context.WaitForGpu();
            const auto next = RenderTexture::GetTempRT(width, height, "CMD lease reuse", ERenderTargetFormat::kRGBAFloat, false, true, false);
            auto *next_physical = g_pRenderTexturePool->Get(next);
            const bool physical_reused = next_physical == physical && next_physical->Handle() == physical_registry &&
                                         next_physical->NativeResource().As<ID3D12Resource>() == physical_native;
            const bool fresh_lease = old._id != next._id && g_pRenderTexturePool->Get(old) == nullptr;
            RenderTexture::ReleaseTempRT(next);
            RequirePool(physical_reused && fresh_lease, "Canceled CommandBuffer failed exact physical reuse with a fresh lease generation");
            leases << name << ',' << old._id << ',' << next._id << ',' << native << ',' << reused << ',' << released_before_frame << '\n' << std::flush;
        };
        {
            auto command = MakeRef<CommandBuffer>("CMD abandoned TempRT");
            const auto handle = command->GetTempRT(43u, 13u, "CMD destructor lease", ERenderTargetFormat::kRGBAFloat, false, true, false);
            command.reset();
            verify_lease("frontend-destructor", handle, 43u, 13u, 0u, 0u);
        }
        {
            auto command = MakeRef<CommandBuffer>("CMD clear TempRT");
            const auto handle = command->GetTempRT(47u, 13u, "CMD clear lease", ERenderTargetFormat::kRGBAFloat, false, true, false);
            command->ReleaseTempRT(handle);
            command->Clear();
            verify_lease("frontend-clear", handle, 47u, 13u, 0u, 0u);
        }
        {
            // No NotifyRender: these packets stay queued and Stop must cancel the group-owned lease.
            app.SetMultiThreadRendering(true);
            auto command = CommandBufferPool::Get("CMD queued TempRT cancellation");
            const auto handle = command->GetTempRT(53u, 13u, "CMD queued lease", ERenderTargetFormat::kRGBAFloat, false, true, false);
            command->ReleaseTempRT(handle);
            context.ExecuteCommandBuffer(command);
            CommandBufferPool::Release(command);
            app.SetMultiThreadRendering(false);
            verify_lease("queued-stop", handle, 53u, 13u, 0u, 0u);
        }
        {
            auto command = MakeRef<CommandBuffer>("CMD immediate exception TempRT cancellation");
            const auto handle = command->GetTempRT(59u, 13u, "CMD immediate lease", ERenderTargetFormat::kRGBAFloat, false, true, false);
            command->ReleaseTempRT(handle);
            auto observed_native = MakeRef<std::atomic<uintptr_t>>(0u);
            command->RecordNativeCallback([observed_native](RHICommandBuffer *recording)
            {
                observed_native->store(reinterpret_cast<uintptr_t>(recording));
                throw std::runtime_error("CMD immediate recording failure");
            });
            const u64 before = context.GetFenceValueCPU();
            bool immediate_rejected = false;
            try { context.ExecuteCommandBufferSync(command); }
            catch (const std::runtime_error &) { immediate_rejected = true; }
            auto native = RHICommandBufferPool::Get("CMD immediate failure returned native");
            const auto reused_native = reinterpret_cast<uintptr_t>(native.get());
            const bool returned_native = observed_native->load() != 0u && observed_native->load() == reused_native;
            RHICommandBufferPool::Release(native);
            command->Clear();
            RequirePool(immediate_rejected && returned_native && context.GetFenceValueCPU() == before,
                "Immediate recording exception leaked or submitted a native command buffer");
            verify_lease("immediate-exception", handle, 59u, 13u, observed_native->load(), reused_native);
        }
#if AILU_ENABLE_FRAME_DEBUGGER
        using namespace FrameDebugger;
        context.EndFrame();
        context.WaitForGpu();
        TextureDesc capture_desc(16u, 16u, ERenderTargetFormat::kRGBAFloat);
        capture_desc._is_random_access = true;
        auto capture_target = RenderTexture::Create(capture_desc, "CMD frame capture target");
        auto capture_shader = ComputeShader::Create((std::filesystem::path(Application::GetWorkingPath()) / "RhiValidation.hlsl").wstring());
        RequirePool(capture_shader && capture_shader->Compile(EShaderCompilePolicy::kForceCompile), "FrameDebugger fixture shader compilation failed");
        const auto fill = capture_shader->FindKernel("Fill");
        RequirePool(capture_shader->IsKernelValid(fill), "FrameDebugger fixture kernel missing");
        context.EndFrame();
        context.WaitForGpu();
        g_engine_config.enable_graphics_job = true;
        auto capture_callbacks = MakeRef<std::atomic<u32>>(0u);
        FrameCaptureService::RequestCapture(FrameCaptureOptions{});
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        for (u32 index = 0u; index < 3u; ++index)
        {
            auto command = CommandBufferPool::Get(std::format("CMD frame group {}", index));
            capture_shader->SetInt("_Width", 16);
            capture_shader->SetInt("_Height", 16);
            capture_shader->SetInt("_Seed", static_cast<i32>(seed % 251u));
            capture_shader->SetInt("_Iteration", index);
            capture_shader->SetTexture(fill, "_Output", capture_target.get());
            command->Dispatch(capture_shader.get(), fill, 2u, 2u, 1u);
            command->RecordNativeCallback([capture_callbacks](RHICommandBuffer *recording)
            {
                if (recording->CaptureWriter() != nullptr) ++*capture_callbacks;
            });
            context.ExecuteCommandBuffer(command);
            CommandBufferPool::Release(command);
        }
        // The low-level fixture starts before enqueue, matching the safe RenderPipeline boundary; EndFrame finalizes joined recorders.
        context.EndFrame();
        context.WaitForGpu();
        auto capture = FrameCaptureService::LatestCapture();
        RequirePool(capture && FrameCaptureService::ActiveSession() == nullptr && FrameCaptureService::State() == EFrameCaptureState::kReady &&
            capture_callbacks->load() == 3u && !capture->Statistics()._is_truncated, "FrameDebugger did not finalize joined Worker metadata");
        u32 capture_groups = 0u, capture_dispatches = 0u;
        std::ofstream events(directory / "command-frame-events.csv");
        events << "event,parent,type,submission,command,name\n";
        for (const auto &event : capture->Events())
        {
            const bool group = event._type == EFrameEventType::kCommandGroup;
            capture_groups += group;
            capture_dispatches += event._type == EFrameEventType::kDispatch;
            if (!group)
            {
                const auto parent = std::find_if(capture->Events().begin(), capture->Events().end(),
                    [&](const FrameEvent &candidate) { return candidate._event_id == event._parent_event_id; });
                RequirePool(parent != capture->Events().end() && parent->_type == EFrameEventType::kCommandGroup &&
                    parent->_submission_index == event._submission_index, "FrameDebugger event lost its submitted Packet group parent");
            }
            events << event._event_id << ',' << event._parent_event_id << ',' << static_cast<u32>(event._type) << ','
                << event._submission_index << ',' << event._command_index << ',' << capture->Strings().Get(event._name) << '\n';
        }
        RequirePool(capture_groups == 4u && capture_dispatches == 3u, "FrameDebugger captured unexpected command group/dispatch counts");
        FrameCaptureService::RequestCapture(FrameCaptureOptions{});
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        auto canceled_capture = CommandBufferPool::Get("CMD canceled capture writer");
        canceled_capture->RecordNativeCallback([](RHICommandBuffer *) { throw std::runtime_error("CMD canceled metadata recording"); });
        context.ExecuteCommandBuffer(canceled_capture);
        CommandBufferPool::Release(canceled_capture);
        bool capture_rejected = false;
        try { context.EndFrame(); }
        catch (const std::runtime_error &) { capture_rejected = true; }
        const bool abort_idle = FrameCaptureService::State() == EFrameCaptureState::kIdle;
        RequirePool(capture_rejected && abort_idle && FrameCaptureService::ActiveSession() == nullptr && !FrameCaptureService::LatestCapture(),
            "Failed recording did not automatically discard its joined FrameDebugger session");
        context.SetMultiThreadRendering(false); // Reset the failed Worker lifecycle before arming a fresh capture.
        auto recovered_capture_callbacks = MakeRef<std::atomic<u32>>(0u);
        FrameCaptureService::RequestCapture(FrameCaptureOptions{});
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        auto recovered_capture = CommandBufferPool::Get("CMD healthy capture after canceled writer");
        recovered_capture->RecordNativeCallback([recovered_capture_callbacks](RHICommandBuffer *recording)
        {
            if (recording->CaptureWriter() != nullptr) ++*recovered_capture_callbacks;
        });
        context.ExecuteCommandBuffer(recovered_capture);
        CommandBufferPool::Release(recovered_capture);
        context.EndFrame();
        context.WaitForGpu();
        auto recovered_metadata = FrameCaptureService::LatestCapture();
        RequirePool(recovered_capture_callbacks->load() == 1u && FrameCaptureService::State() == EFrameCaptureState::kReady &&
            FrameCaptureService::ActiveSession() == nullptr && recovered_metadata && !recovered_metadata->Events().empty(),
            "Failed FrameDebugger session prevented a fresh production capture");
        auto stale_writers = MakeRef<std::atomic<u32>>(0u);
        for (u32 index = 0u; index < 3u; ++index)
        {
            auto command = CommandBufferPool::Get("CMD noncapture native reuse");
            command->RecordNativeCallback([stale_writers](RHICommandBuffer *recording)
            {
                if (recording->CaptureWriter() != nullptr) ++*stale_writers;
            });
            context.ExecuteCommandBuffer(command);
            CommandBufferPool::Release(command);
        }
        context.EndFrame();
        context.WaitForGpu();
        RequirePool(stale_writers->load() == 0u, "Reused native command retained a finalized/canceled capture writer");
        std::ofstream(directory / "command-frame-capture.json") << "{\"groups\":" << capture_groups << ",\"dispatches\":" << capture_dispatches
            << ",\"capture_callbacks\":" << capture_callbacks->load() << ",\"canceled_recording\":" << capture_rejected
            << ",\"abort_idle\":" << abort_idle << ",\"recovered_capture_callbacks\":" << recovered_capture_callbacks->load()
            << ",\"stale_writers\":" << stale_writers->load() << ",\"active_session\":false}\n";
#endif
        {
            g_engine_config.enable_graphics_job = true;
            app.SetMultiThreadRendering(true);
            for (u32 index = 0u; index < 3u; ++index)
            {
                auto command = CommandBufferPool::Get("CMD async telemetry probe");
                command->RecordNativeCallback([](RHICommandBuffer *) {});
                context.ExecuteCommandBuffer(command);
                CommandBufferPool::Release(command);
            }
            context.EndFrame();
            app.NotifyRender();
            app.WaitForRender();
            app.SetMultiThreadRendering(false);
            g_engine_config.enable_graphics_job = false;
            const auto &async_stats = RenderingStates::DisplayData();
            const bool telemetry_ok = async_stats._end_frame_ms > 0.0f &&
                async_stats._first_submit_ms >= async_stats._first_record_begin_ms &&
                async_stats._end_frame_ms >= async_stats._first_submit_ms &&
                async_stats._submit_before_seal_count == 0u &&
                async_stats._peak_ingress_queue_depth >= 4u &&
                async_stats._peak_in_flight_batches >= 1u;
            if (!telemetry_ok)
            {
                const auto msg = std::format(
                    "CMD async worker streaming telemetry mismatch: end_frame_ms={}, first_record_ms={}, first_submit_ms={}, seal_ms={}, submit_before_seal={}, peak_depth={}, peak_batches={}, hol_wait={}",
                    async_stats._end_frame_ms, async_stats._first_record_begin_ms, async_stats._first_submit_ms,
                    async_stats._seal_ms, async_stats._submit_before_seal_count, async_stats._peak_ingress_queue_depth,
                    async_stats._peak_in_flight_batches, async_stats._head_of_line_wait_count);
                RequirePool(false, msg.c_str());
            }
        }
        {
            // Exercise the real Application boundary: no terminal/Notify exists, so its finite prefix drain encounters the failure.
            std::atomic<u32> destroyed{0u}, entered{0u}, recovered{0u};
            constexpr const char *kModeFailure = "CMD09 mode boundary injected prefix failure";
            app.SetMultiThreadRendering(true);
            const u64 before_fence = context.GetFenceValueCPU();
            auto command = CommandBufferPool::Get("CMD09 Application mode boundary failure");
            auto probe = MakeRef<CommandCaptureProbe>(destroyed);
            command->RecordNativeCallback([probe, &entered](RHICommandBuffer *)
            {
                entered.fetch_add(1u, std::memory_order_release);
                throw std::runtime_error("CMD09 mode boundary injected prefix failure");
            });
            context.ExecuteCommandBuffer(command);
            CommandBufferPool::Release(command);
            command.reset();
            probe.reset();
            bool original_failure = false;
            try { app.SetMultiThreadRendering(false); }
            catch (const std::runtime_error &error) { original_failure = String(error.what()) == kModeFailure; }
            const auto stopped = context.CaptureSubmissionProtocolSnapshot();
            const u64 failure_fence = context.GetFenceValueCPU();
            RequirePool(original_failure && !app._is_multi_thread_rendering.load(std::memory_order_acquire) && entered.load(std::memory_order_acquire) == 1u &&
                            destroyed.load(std::memory_order_acquire) == 1u && failure_fence == before_fence &&
                            !native_context.ValidationSubmissionStopped() && stopped._admitted_frames == 0u && stopped._ordinary_groups == 0u &&
                            stopped._prelude_groups == 0u && stopped._terminal_groups == 0u,
                        "Application mode failure did not preserve the original error after Stop/join without a native submission");
            auto retry = CommandBufferPool::Get("CMD09 healthy sync retry after Application mode failure");
            retry->RecordNativeCallback([&recovered](RHICommandBuffer *) { recovered.fetch_add(1u, std::memory_order_release); });
            context.ExecuteCommandBuffer(retry);
            CommandBufferPool::Release(retry);
            context.EndFrame();
            context.WaitForGpu();
            RequirePool(recovered.load(std::memory_order_acquire) == 1u && !app._is_multi_thread_rendering.load(std::memory_order_acquire) &&
                            !native_context.ValidationSubmissionStopped(), "Application mode failure prevented a healthy synchronous retry");
            std::ofstream(directory / "command-mode-failure.json")
                << "{\"passed\":true,\"original_failure_preserved\":true,\"mode_disabled\":true,\"joined_owners\":" << destroyed.load()
                << ",\"before_fence\":" << before_fence << ",\"failure_fence\":" << failure_fence
                << ",\"healthy_sync_retry\":true,\"queue_stopped\":false}\n";
        }
#endif
    }

    inline void RunCommandPostSubmitFailure(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        context.EndFrame();
        context.WaitForGpu();
        auto *device = native_context.GetDevice();
        std::array<D3DResource, 2> resources{CreateBaselineResource(device, 0x600000u), CreateBaselineResource(device, 0x600001u)};
        std::array<Ref<RHICommandBuffer>, 2> recordings;
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> uploads, readbacks;
        auto callback_count = MakeRef<std::atomic<u32>>(0u);
        for (u32 index = 0u; index < 2u; ++index)
        {
            uploads[index] = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
            readbacks[index] = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            FillUpload(uploads[index].Get(), seed + index * 1000u);
            recordings[index] = RHICommandBufferPool::Get("CMD postsubmit failure native list");
            auto *native = static_cast<D3DCommandBuffer *>(recordings[index].get());
            native->RequireState(resources[index], EResourceState::kCopyDest);
            native->NativeCmdList()->CopyBufferRegion(resources[index].Get(), 0u, uploads[index].Get(), 0u, 256u);
            native->RequireState(resources[index], EResourceState::kCopySource);
            native->NativeCmdList()->CopyBufferRegion(readbacks[index].Get(), 0u, resources[index].Get(), 0u, 256u);
            if (index == 0u) native->AddPostSubmitCallback([callback_count](u64)
            {
                ++*callback_count;
                throw std::runtime_error("CMD injected postsubmit callback failure");
            });
            native->AddPostSubmitCallback([callback_count](u64) { ++*callback_count; });
        }
        QueueGate gate(device, native_context.GetValidationQueue());
        bool rejected = false;
        try { context.ExecuteRHICommandBuffers({recordings[0].get(), recordings[1].get()}); }
        catch (const std::runtime_error &) { rejected = true; }
        const u64 submitted = context.GetFenceValueCPU(), blocked = context.GetFenceValueGPU();
        bool all_pinned = true, all_published = true;
        for (u32 index = 0u; index < 2u; ++index)
        {
            recordings[index]->ReleaseTrackedResources();
            auto *native = static_cast<D3DCommandBuffer *>(recordings[index].get());
            all_pinned &= !recordings[index]->IsReady() && static_cast<bool>(native->StateTracker().States().at(resources[index]._state_id)._resource);
            all_published &= recordings[index]->IsExecuted();
            RHICommandBufferPool::Release(recordings[index]);
        }
        RequirePool(rejected && !native_context.ValidationSubmissionStopped() && blocked < submitted && all_pinned && all_published &&
            callback_count->load() == 3u && !gate.Expired(),
            "Throwing postsubmit callback left a later executed list reusable or its resources unpinned");
        gate.Release();
        context.WaitForGpu();
        for (u32 index = 0u; index < 2u; ++index) CheckReadback(readbacks[index].Get(), seed + index * 1000u);
        auto retry = RHICommandBufferPool::Get("CMD postsubmit healthy retry");
        context.WaitForFence(context.ExecuteRHICommandBuffers({retry.get()}));
        RHICommandBufferPool::Release(retry);
        std::ofstream(directory / "command-postsubmit.json") << "{\"rejected\":" << rejected << ",\"stopped\":"
            << native_context.ValidationSubmissionStopped() << ",\"submitted\":" << submitted << ",\"blocked_completed\":" << blocked
            << ",\"completed\":" << context.GetFenceValueGPU() << ",\"all_published\":" << all_published << ",\"all_pinned\":" << all_pinned
            << ",\"callbacks\":" << callback_count->load() << ",\"words_checked\":128,\"healthy_retry\":true}\n";
#endif
    }

    inline void RunCommandResizeStop(Application &app, u32 iterations, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        auto *window = app.GetWindowPtr();
        struct RestoreJobs
        {
            Application &_app;
            bool _jobs;
            ~RestoreJobs() { _app.SetMultiThreadRendering(false); g_engine_config.enable_graphics_job = _jobs; }
        } restore{app, g_engine_config.enable_graphics_job};
        std::ofstream trace(directory / "command-resize-stop.csv"), pixels(directory / "command-resize-pixels.csv");
        trace << "iteration,old_width,old_height,new_width,new_height,submitted,stop_completed,release_completed,resize_completed,entered,destroyed,queued_executed,pinned_at_stop,ready_at_release,pixels_checked\n";
        pixels << "iteration,x,y,r,g,b,a\n";
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            g_engine_config.enable_graphics_job = false;
            context.EndFrame();
            context.WaitForGpu();
            auto *backbuffer = RenderTexture::WindowBackBuffer(window);
            RequirePool(backbuffer != nullptr, "CMD resize/Stop missing window backbuffer");
            auto clear = CommandBufferPool::Get("CMD resize/Stop initialize old backbuffer");
            clear->SetRenderTarget(backbuffer);
            clear->ClearRenderTarget(Color(.25f, .5f, .75f, 1.f));
            context.ExecuteCommandBufferSync(clear);
            CommandBufferPool::Release(clear);
            clear.reset();
            context.WaitForGpu();
            // Keep only a borrowed pointer: an independent fixture ComPtr would itself prevent DXGI ResizeBuffers.
            auto *source = backbuffer->NativeResource().As<ID3D12Resource>();
            const auto source_desc = source->GetDesc();
            RequirePool(source_desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT, "CMD resize/Stop expects current HDR backbuffer format");
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            u32 rows = 0u;
            u64 row_bytes = 0u, total_bytes = 0u;
            device->GetCopyableFootprints(&source_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &total_bytes);
            auto readback = CreateReadbackBuffer(device, total_bytes);
            auto recording = RHICommandBufferPool::Get("CMD resize/Stop in-flight backbuffer copy");
            auto *native = static_cast<D3DCommandBuffer *>(recording.get());
            backbuffer->RequireState(native, EResourceState::kCopySource);
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = source;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.pResource = readback.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = footprint;
            native->NativeCmdList()->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
            QueueGate gate(device, native_context.GetValidationQueue());
            const u64 submitted = context.ExecuteRHICommandBuffers({recording.get()});
            RHICommandBufferPool::Release(recording);
            struct StopState
            {
                std::atomic<bool> _release{false};
                std::atomic<u32> _entered{0u}, _destroyed{0u}, _queued_executed{0u}, _timeouts{0u};
            };
            auto state = MakeRef<StopState>();
            struct ReleaseJobs
            {
                Application &_app;
                GraphicsContext &_context;
                Ref<StopState> _state;
                ~ReleaseJobs()
                {
                    _state->_release.store(true);
                    StopRenderWorkerForValidation(_app, _context);
                }
            } release_jobs{app, context, state};
            g_engine_config.enable_graphics_job = true;
            app.SetMultiThreadRendering(true);
            const u64 frame_id = context.ReserveSubmissionFrame();
            context.BeginSubmissionFrame(frame_id);
            for (u32 index = 0u; index < 6u; ++index)
            {
                auto command = CommandBufferPool::Get("CMD resize/Stop active old-backbuffer recorder");
                auto probe = MakeRef<CommandCaptureProbe>(state->_destroyed);
                command->RequireState(backbuffer, EResourceState::kCopySource);
                command->RecordNativeCallback([state, probe](RHICommandBuffer *)
                {
                    ++state->_entered;
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    while (!state->_release.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
                    if (!state->_release.load()) ++state->_timeouts;
                });
                context.ExecuteCommandBuffer(command);
                CommandBufferPool::Release(command);
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (state->_entered.load() != 6u && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
            RequirePool(state->_entered.load() == 6u && state->_destroyed.load() == 0u, "CMD resize/Stop did not hold six active Packet owners");
            auto queued = CommandBufferPool::Get("CMD resize/Stop queued old-backbuffer owner");
            auto queued_probe = MakeRef<CommandCaptureProbe>(state->_destroyed);
            queued->RequireState(backbuffer, EResourceState::kCopySource);
            queued->RecordNativeCallback([state, queued_probe](RHICommandBuffer *) { ++state->_queued_executed; });
            context.ExecuteCommandBuffer(queued);
            CommandBufferPool::Release(queued);
            queued.reset();
            queued_probe.reset();
            context.EndFrame(); // Stop cancels this terminal and its preceding queued owner; it is deliberately not sealed.
            std::jthread release_recorders([state] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); state->_release.store(true); });
            StopRenderWorkerForValidation(app, context);
            const u64 stop_completed = context.GetFenceValueGPU();
            recording->ReleaseTrackedResources();
            const bool pinned_at_stop = std::any_of(native->StateTracker().States().begin(), native->StateTracker().States().end(),
                [source](const auto &entry) { return entry.second._resource.Get() == source; });
            RequirePool(stop_completed < submitted && context.GetFenceValueCPU() == submitted && !recording->IsReady() && pinned_at_stop &&
                state->_destroyed.load() == 7u && state->_queued_executed.load() == 0u && state->_timeouts.load() == 0u && !gate.Expired(),
                "CMD resize/Stop canceled owners submitted work or released the in-flight old backbuffer");
            auto next = RHICommandBufferPool::Get("CMD resize/Stop cannot reset in-flight allocator");
            RequirePool(next.get() != recording.get(), "CMD resize/Stop reset an in-flight native allocator");
            RHICommandBufferPool::Release(next);
            const u32 width = iteration % 2u ? 127u : 63u, height = iteration % 2u ? 65u : 33u;
            context.ResizeSwapChain(window->GetNativeWindowPtr(), width, height);
            RequirePool(backbuffer->Width() == source_desc.Width && backbuffer->Height() == source_desc.Height,
                "CMD resize/Stop request changed backbuffer before the safe resize boundary");
            std::atomic<u64> release_completed{UINT64_MAX};
            std::atomic<bool> ready_at_release{true};
            std::jthread release_gpu([&]
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                release_completed.store(context.GetFenceValueGPU());
                ready_at_release.store(recording->IsReady());
                gate.Release();
            });
            context.ApplyPendingSwapChainResizes();
            release_gpu.join();
            const u64 resize_completed = context.GetFenceValueGPU();
            auto *resized = RenderTexture::WindowBackBuffer(window);
            RequirePool(release_completed.load() < submitted && !ready_at_release.load() && resize_completed >= submitted && !gate.Expired() &&
                resized && resized->Width() == width && resized->Height() == height, "CMD resize/Stop did not wait for its old backbuffer Fence");
            const auto resized_desc = resized->NativeResource().As<ID3D12Resource>()->GetDesc();
            RequirePool(resized_desc.Width == width && resized_desc.Height == height, "CMD resize/Stop native dimensions disagree after resize");
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(total_bytes)}, no_write{0u, 0u};
            u8 *data = nullptr;
            RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&data))), "CMD resize/Stop readback map failed");
            bool correct = true;
            for (u32 y = 0u; y < source_desc.Height; ++y)
            {
                const auto *row = reinterpret_cast<const u16 *>(data + footprint.Offset + y * footprint.Footprint.RowPitch);
                for (u32 x = 0u; x < source_desc.Width; ++x)
                {
                    correct &= row[x * 4u] == 0x3400u && row[x * 4u + 1u] == 0x3800u && row[x * 4u + 2u] == 0x3A00u && row[x * 4u + 3u] == 0x3C00u;
                    pixels << iteration << ',' << x << ',' << y << ',' << row[x * 4u] << ',' << row[x * 4u + 1u] << ','
                        << row[x * 4u + 2u] << ',' << row[x * 4u + 3u] << '\n';
                }
            }
            readback->Unmap(0u, &no_write);
            RequirePool(correct, "CMD resize/Stop GPU readback changed across cancellation and pending resize");
            trace << iteration << ',' << source_desc.Width << ',' << source_desc.Height << ',' << width << ',' << height << ',' << submitted << ','
                << stop_completed << ',' << release_completed.load() << ',' << resize_completed << ',' << state->_entered.load() << ','
                << state->_destroyed.load() << ',' << state->_queued_executed.load() << ',' << pinned_at_stop << ',' << ready_at_release.load() << ','
                << source_desc.Width * source_desc.Height << '\n' << std::flush;
            pixels << std::flush;
        }
#endif
    }
}
