#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#pragma once

#include "RhiFramePoolValidation.h"
#include "Framework/Common/EngineConfig.h"
#include "Render/GpuCommandWorker.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/RenderFrameCompletion.h"
#include "Render/FrameAllocator.h"
#include "Render/Shader.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>

namespace Ailu::Tests
{
    inline Render::FrameTicket BeginTicketFrameForValidation()
    {
        auto &context = Render::GraphicsContext::Get();
        auto &manager = Render::FrameResourceManager::Get();
        const u64 frame_id = context.ReserveSubmissionFrame();
        manager.NewFrame(frame_id);
        context.BindSubmissionFrameResource(nullptr);
        context.BeginSubmissionFrame(frame_id);
        return manager.GetActiveFrameTicket();
    }

    inline void RecordTicketUploadForValidation(const Render::FrameTicket &ticket, ID3D12Resource *readback, bool large = false,
                                               std::function<void()> before_record = {})
    {
        using namespace Render;
        const u32 size = large ? 4u * 1024u * 1024u : 256u;
        auto upload = FrameResourceManager::Get().AllocFrameUpload(ticket, size, 256u);
        const u32 seed = 0x51f30000u ^ static_cast<u32>(ticket._frame_id);
        auto *first = static_cast<u32 *>(upload._cpu_ptr);
        auto *last = reinterpret_cast<u32 *>(static_cast<u8 *>(upload._cpu_ptr) + size - 128u);
        for (u32 word = 0u; word < 32u; ++word)
        {
            first[word] = seed + word;
            last[word] = seed + 32u + word;
        }
        auto *cpu_key = FrameResourceManager::Get().GetActiveFrameAllocator()->Allocate<u64>(2u);
        RequirePool(cpu_key != nullptr, "Ticket CPU snapshot allocation failed");
        cpu_key[0] = ticket._frame_id;
        cpu_key[1] = ticket._slot_epoch;
        auto commands = CommandBufferPool::Get("M2 ticket-owned upload head and tail");
        const auto frame = commands->FrameContext();
        commands->RecordNativeCallback([upload, readback, size, ticket, cpu_key, frame, before_record = std::move(before_record)]
                                      (RHICommandBuffer *recording)
        {
            if (before_record)
                before_record();
            RequirePool(frame._frame_index == ticket._frame_id && frame._frame_slot == ticket._slot_index &&
                            frame._slot_epoch == ticket._slot_epoch && frame._frame_allocator != nullptr,
                        "Native upload consumed a different immutable frame/slot/epoch context");
            RequirePool(cpu_key[0] == ticket._frame_id && cpu_key[1] == ticket._slot_epoch,
                        "Frame allocator storage was reset before its recording consumer finished");
            auto *native = static_cast<RHI::DX12::D3DCommandBuffer *>(recording);
            auto *source = upload._native_page.As<ID3D12Resource>();
            native->RetainResource(source);
            native->RetainResource(readback);
            native->NativeCmdList()->CopyBufferRegion(readback, 0u, source, upload._offset, 128u);
            native->NativeCmdList()->CopyBufferRegion(readback, 128u, source, upload._offset + size - 128u, 128u);
        });
        GraphicsContext::Get().ExecuteCommandBuffer(commands);
        CommandBufferPool::Release(commands);
    }

    inline void CheckTicketUploadForValidation(ID3D12Resource *readback, const Render::FrameTicket &ticket)
    {
        u32 *words = nullptr;
        const D3D12_RANGE read{0u, 256u}, no_write{0u, 0u};
        RequirePool(SUCCEEDED(readback->Map(0u, &read, reinterpret_cast<void **>(&words))), "Ticket upload readback mapping failed");
        const u32 seed = 0x51f30000u ^ static_cast<u32>(ticket._frame_id);
        bool correct = true;
        for (u32 word = 0u; word < 64u; ++word)
            correct &= words[word] == seed + word;
        readback->Unmap(0u, &no_write);
        RequirePool(correct, "Frame slot reuse corrupted ticket-owned upload head/tail bytes");
    }

    inline Render::FrameSlotState FinishTicketFrameForValidation(const Render::FrameTicket &ticket, bool present = false)
    {
        auto &context = Render::GraphicsContext::Get();
        if (present)
            context.Present();
        else
            context.EndFrame();
        context.SealSubmissionFrame();
        context.WaitForSubmissionFrame(ticket._frame_id);
        const auto state = Render::FrameResourceManager::Get().CaptureSlotState(ticket);
        RequirePool(state._ticket == ticket && state._occupied && state._sealed && state._upload_closed && state._cpu_complete &&
                        !state._failed && state._terminal_sequence != 0u && state._submitted_fence != 0u && state._submitted_fence != ~u64(0),
                    "Successful terminal did not publish the matching slot generation and actual final queue fence");
        return state;
    }

    inline void RunFrameTicketDelayValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &manager = FrameResourceManager::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        auto readback = CreateCpuBuffer(native.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        struct CpuGate
        {
            std::mutex _mutex;
            std::condition_variable _condition;
            bool _entered = false, _released = false;
            void Open()
            {
                std::lock_guard lock(_mutex);
                _released = true;
                _condition.notify_all();
            }
        };
        auto cpu_gate = MakeRef<CpuGate>();
        struct ReleaseCpuGate
        {
            Ref<CpuGate> _gate;
            ~ReleaseCpuGate() { _gate->Open(); }
        } release_cpu{cpu_gate};
        app.SetMultiThreadRendering(true);
        const auto cpu_ticket = BeginTicketFrameForValidation();
        RecordTicketUploadForValidation(cpu_ticket, readback.Get());
        auto delayed = CommandBufferPool::Get("M2 delayed final backend consumer");
        delayed->RecordNativeCallback([cpu_gate](RHICommandBuffer *)
        {
            std::unique_lock lock(cpu_gate->_mutex);
            cpu_gate->_entered = true;
            cpu_gate->_condition.notify_all();
            RequirePool(cpu_gate->_condition.wait_for(lock, std::chrono::seconds(10), [&] { return cpu_gate->_released; }),
                        "Delayed backend gate watchdog expired");
        });
        context.ExecuteCommandBuffer(delayed);
        CommandBufferPool::Release(delayed);
        {
            std::unique_lock lock(cpu_gate->_mutex);
            RequirePool(cpu_gate->_condition.wait_for(lock, std::chrono::seconds(5), [&] { return cpu_gate->_entered; }),
                        "Backend did not enter its controlled delayed recorder");
        }
        std::atomic<bool> foreign_upload_rejected{false};
        std::jthread foreign_upload([&]
        {
            try { (void) manager.AllocFrameUpload(16u, 16u); }
            catch (const std::logic_error &) { foreign_upload_rejected.store(true, std::memory_order_release); }
        });
        foreign_upload.join();
        RequirePool(foreign_upload_rejected.load(), "An arbitrary backend/foreign thread borrowed the active frontend upload slot");
        context.EndFrame();
        context.SealSubmissionFrame();
        const auto cpu_pending = manager.CaptureSlotState(cpu_ticket);
        RequirePool(cpu_pending._sealed && !cpu_pending._cpu_complete && !cpu_pending._failed && cpu_pending._submitted_fence == 0u,
                    "Slot fabricated CPU completion or a final fence while its backend consumer was delayed");
        cpu_gate->Open();
        context.WaitForSubmissionFrame();
        const auto cpu_done = manager.CaptureSlotState(cpu_ticket);
        RequirePool(cpu_done._cpu_complete && cpu_done._submitted_fence != 0u, "Delayed backend did not publish its actual terminal completion");
        bool late_upload_rejected = false;
        try { (void) manager.AllocFrameUpload(cpu_ticket, 16u, 16u); }
        catch (const std::logic_error &) { late_upload_rejected = true; }
        RequirePool(late_upload_rejected && !manager.CaptureSlotState(cpu_ticket)._failed,
                    "A closed ticket accepted a late upload or poisoned its successful completion");
        context.WaitForFence(cpu_done._submitted_fence);
        CheckTicketUploadForValidation(readback.Get(), cpu_ticket);
        StopRenderWorkerForValidation(app, context);

        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 4u> readbacks;
        std::array<FrameTicket, 4u> tickets{};
        for (auto &buffer : readbacks)
            buffer = CreateCpuBuffer(native.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        QueueGate gpu_gate(native.GetDevice(), native.GetValidationQueue());
        for (u32 index = 0u; index < 3u; ++index)
        {
            tickets[index] = BeginTicketFrameForValidation();
            RecordTicketUploadForValidation(tickets[index], readbacks[index].Get());
            const auto submitted = FinishTicketFrameForValidation(tickets[index]);
            RequirePool(!submitted._gpu_complete && context.GetFenceValueGPU() < submitted._submitted_fence && !gpu_gate.Expired(),
                        "GPU delay did not retain an actually submitted slot fence");
        }
        const auto pinned = manager.CaptureSlotState(tickets[0]);
        std::atomic<bool> entering_wrap{false}, wrap_returned{false}, observed_wait{false};
        std::exception_ptr observer_failure;
        std::jthread release_gpu([&]
        {
            const auto start_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!entering_wrap.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < start_deadline)
                std::this_thread::yield();
            const auto hold_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
            while (!wrap_returned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < hold_deadline)
                std::this_thread::yield();
            try
            {
                const auto state = manager.CaptureSlotState(tickets[0]);
                observed_wait.store(entering_wrap.load() && !wrap_returned.load() && state._cpu_complete && !state._gpu_complete &&
                                        context.GetFenceValueGPU() < state._submitted_fence, std::memory_order_release);
            }
            catch (...)
            {
                observer_failure = std::current_exception();
            }
            gpu_gate.Release();
        });
        struct ReleaseGpuGate
        {
            QueueGate &_gate;
            std::atomic<bool> &_entering;
            ~ReleaseGpuGate() { _entering.store(true, std::memory_order_release); _gate.Release(); }
        } release_on_error{gpu_gate, entering_wrap};
        entering_wrap.store(true, std::memory_order_release);
        tickets[3] = BeginTicketFrameForValidation();
        wrap_returned.store(true, std::memory_order_release);
        release_gpu.join();
        if (observer_failure)
            std::rethrow_exception(observer_failure);
        RequirePool(observed_wait.load() && !gpu_gate.Expired() && tickets[3]._slot_index == tickets[0]._slot_index &&
                        tickets[3]._slot_epoch == tickets[0]._slot_epoch + 1u && context.GetFenceValueGPU() >= pinned._submitted_fence,
                    "GPU-pending slot was reset before its exact fence or remained locked against the completion observer");
        RecordTicketUploadForValidation(tickets[3], readbacks[3].Get());
        const auto last = FinishTicketFrameForValidation(tickets[3]);
        context.WaitForFence(last._submitted_fence);
        for (u32 index = 0u; index < tickets.size(); ++index)
            CheckTicketUploadForValidation(readbacks[index].Get(), tickets[index]);
        std::ofstream(directory / "frame-ticket-delay.json")
            << "{\"passed\":true,\"backend_pending_cpu_complete\":false,\"backend_pending_final_fence\":" << cpu_pending._submitted_fence
            << ",\"backend_actual_terminal_fence\":" << cpu_done._submitted_fence << ",\"gpu_pinned_fence\":" << pinned._submitted_fence
            << ",\"gpu_wrap_epoch\":" << tickets[3]._slot_epoch << ",\"completion_observer_entered_slot_lock\":true,\"upload_readbacks\":5}\n";
    }

    inline void RunFrameTicketPresentValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        RequirePool(app.GetWindowPtr() != nullptr && context.GetSwapchainCount() != 0u, "Present ticket validation requires its real fixture swapchain");
        auto readback = CreateCpuBuffer(native.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        std::ofstream rows(directory / "frame-ticket-terminals.csv");
        rows << "async,present,frame_id,slot,epoch,terminal_sequence,actual_terminal_fence,completed,latest_queue_fence\n";
        for (const bool asynchronous : {false, true})
        {
            app.SetMultiThreadRendering(asynchronous);
            for (const bool present : {false, true})
            {
                const auto ticket = BeginTicketFrameForValidation();
                RecordTicketUploadForValidation(ticket, readback.Get());
                if (present)
                {
                    auto clear = CommandBufferPool::Get("M2 actual swapchain terminal source");
                    auto *backbuffer = RenderTexture::WindowBackBuffer(app.GetWindowPtr());
                    RequirePool(backbuffer != nullptr, "Present fixture did not expose its actual backbuffer");
                    clear->SetRenderTarget(backbuffer);
                    clear->ClearRenderTarget(Color(.2f, .3f, .4f, 1.f));
                    context.ExecuteCommandBuffer(clear);
                    CommandBufferPool::Release(clear);
                }
                const auto completed = FinishTicketFrameForValidation(ticket, present);
                context.WaitForFence(completed._submitted_fence);
                CheckTicketUploadForValidation(readback.Get(), ticket);
                rows << asynchronous << ',' << present << ',' << ticket._frame_id << ',' << ticket._slot_index << ',' << ticket._slot_epoch << ','
                     << completed._terminal_sequence << ',' << completed._submitted_fence << ',' << context.GetFenceValueGPU() << ','
                     << context.GetFenceValueCPU() << '\n';
            }
            StopRenderWorkerForValidation(app, context);
        }
    }

    inline void RunJoinedBlurTicketValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        const auto shader_root = AssetSystem::EngineResRootPath() / "Shaders/hlsl/Compute";
        auto blur = ComputeShader::Create((shader_root / "blur.hlsl").wstring(), true);
        auto max_z = ComputeShader::Create((shader_root / "max_z.hlsl").wstring(), true);
        RequirePool(blur && max_z && blur->Compile(EShaderCompilePolicy::kForceCompile) && max_z->Compile(EShaderCompilePolicy::kForceCompile),
                    "Joined regression production blur/MaxZ compute compilation failed");
        const auto blur_x = blur->FindKernel("blur_x"), blur_y = blur->FindKernel("blur_y"), max_kernel = max_z->FindKernel("MaxZ");
        RequirePool(blur->IsKernelValid(blur_x) && blur->IsKernelValid(blur_y) && max_z->IsKernelValid(max_kernel),
                    "Joined regression production compute kernels are unavailable");
        const auto *layout = max_z->GetBindingLayout(max_kernel, max_z->ActiveVariant(max_kernel));
        const auto *radius = layout != nullptr ? layout->FindConstant(ShaderPropertyRegistry::Get().Intern("_radius"), ComputeShader::kCBufferSize) : nullptr;
        bool has_internal_constants = false;
        if (layout != nullptr)
        {
            for (const auto &[property, binding] : layout->Bindings())
                has_internal_constants |= binding._resource_type == EBindResDescType::kConstBuffer &&
                                          (binding._bind_flag & ShaderBindResourceInfo::kBindFlagInternal) != 0u;
        }
        RequirePool(radius != nullptr && radius->_buffer_size >= 8u && has_internal_constants,
                    "Joined regression must exercise a real reflected internal constant buffer");
        auto source = RenderTexture::Create(32u, 32u, "M2 joined blur uniform source", ERenderTargetFormat::kRGBAFloat, false, true, false);
        auto horizontal = RenderTexture::Create(32u, 32u, "M2 joined blur horizontal", ERenderTargetFormat::kRGBAFloat, false, true, true);
        auto vertical = RenderTexture::Create(32u, 32u, "M2 joined blur vertical", ERenderTargetFormat::kRGBAFloat, false, true, true);
        auto reduced = RenderTexture::Create(16u, 16u, "M2 joined MaxZ constants", ERenderTargetFormat::kRFloat, false, true, true);
        RequirePool(source && horizontal && vertical && reduced, "Joined blur targets were not created");
        for (auto *texture : {source.get(), horizontal.get(), vertical.get(), reduced.get()})
            context.CreateResourceSync(texture);
        context.FlushPendingCommands();
        context.WaitForGpu();
        struct Readback
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _source, _bytes;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT _footprint{};
            u64 _size = 0u;
        };
        std::array<Readback, 2u> readbacks;
        for (u32 index = 0u; index < readbacks.size(); ++index)
        {
            auto &readback = readbacks[index];
            readback._source = (index == 0u ? vertical.get() : reduced.get())->NativeResource().As<ID3D12Resource>();
            const auto desc = readback._source->GetDesc();
            RequirePool(desc.Format == (index == 0u ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R32_FLOAT),
                        "Joined blur readback must use exact float32 physical storage");
            UINT rows = 0u;
            UINT64 row_bytes = 0u;
            native.GetDevice()->GetCopyableFootprints(&desc, 0u, 1u, 0u, &readback._footprint, &rows, &row_bytes, &readback._size);
            const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
            const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(readback._size);
            RequirePool(SUCCEEDED(native.GetDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback._bytes))), "Joined blur readback allocation failed");
        }
        app.SetMultiThreadRendering(true);
        const auto ticket = BeginTicketFrameForValidation();
        auto commands = CommandBufferPool::Get("M2 actual joined UI blur and internal compute constants");
        struct ReleaseCommands
        {
            Ref<CommandBuffer> &_commands;
            ~ReleaseCommands()
            {
                if (_commands)
                {
                    _commands->Clear();
                    CommandBufferPool::Release(_commands);
                }
            }
        } release_commands{commands};
        const auto &record_context = commands->FrameContext();
        RequirePool(commands->SubmissionFrameId() == ticket._frame_id && record_context._frame_slot == ticket._slot_index &&
                    record_context._slot_epoch == ticket._slot_epoch, "Joined blur buffer did not capture its admitted frame ticket");
        commands->SetRenderTarget(source.get());
        commands->ClearRenderTarget(Color(.375f, .25f, .625f, .5f));
        for (auto *target : {horizontal.get(), vertical.get(), reduced.get()})
        {
            commands->SetRenderTarget(target);
            commands->ClearRenderTarget(Color(.91f, .13f, .71f, .25f));
        }
        const auto owner_thread = std::this_thread::get_id();
        std::atomic<bool> job_started{false};
        auto record_job = JobSystem::Get().Dispatch([commands, blur, max_z, source, horizontal, vertical, reduced,
                                                    blur_x, blur_y, max_kernel, owner_thread, &job_started]
        {
            job_started.store(true, std::memory_order_release);
            RequirePool(std::this_thread::get_id() != owner_thread, "Joined blur regression accidentally recorded on the Main owner");
            commands->RequireState(source.get(), EResourceState::kNonPixelShaderResource);
            commands->RequireState(horizontal.get(), EResourceState::kUnorderedAccess);
            blur->SetTexture(blur_x, "_BlurSource", source.get());
            blur->SetTexture(blur_x, "_BlurResult", horizontal.get());
            commands->Dispatch(blur.get(), blur_x, 2u, 2u, 1u);
            commands->RequireState(horizontal.get(), EResourceState::kNonPixelShaderResource);
            commands->RequireState(vertical.get(), EResourceState::kUnorderedAccess);
            blur->SetTexture(blur_y, "_BlurSource", horizontal.get());
            blur->SetTexture(blur_y, "_BlurResult", vertical.get());
            commands->Dispatch(blur.get(), blur_y, 2u, 2u, 1u);
            commands->RequireState(vertical.get(), EResourceState::kNonPixelShaderResource);
            commands->RequireState(reduced.get(), EResourceState::kUnorderedAccess);
            max_z->SetInts("_radius", Vector<i32>{2, 2});
            max_z->SetTexture(max_kernel, "_CameraDepthTexture", vertical.get());
            max_z->SetTexture(max_kernel, "_MaxZ_Texture", reduced.get());
            commands->Dispatch(max_z.get(), max_kernel, 1u, 1u, 1u);
        });
        // Wait without job-help until a worker has claimed this job, then use the ordinary joined-job completion contract.
        const auto start_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!job_started.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < start_deadline)
            std::this_thread::yield();
        const bool started_on_worker = job_started.load(std::memory_order_acquire);
        JobSystem::Get().Wait(record_job);
        record_job.Get();
        RequirePool(started_on_worker, "Joined blur worker did not claim its recording job before Main joined");
        commands->RequireState(vertical.get(), EResourceState::kCopySource);
        commands->RequireState(reduced.get(), EResourceState::kCopySource);
        commands->RecordNativeCallback([readbacks](RHICommandBuffer *recording)
        {
            auto *native_recording = static_cast<RHI::DX12::D3DCommandBuffer *>(recording);
            for (const auto &readback : readbacks)
            {
                native_recording->RetainResource(readback._source.Get());
                native_recording->RetainResource(readback._bytes.Get());
                D3D12_TEXTURE_COPY_LOCATION from{}, to{};
                from.pResource = readback._source.Get();
                from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                to.pResource = readback._bytes.Get();
                to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                to.PlacedFootprint = readback._footprint;
                native_recording->NativeCmdList()->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
            }
        });
        context.ExecuteCommandBuffer(commands);
        const auto completed = FinishTicketFrameForValidation(ticket);
        context.WaitForFence(completed._submitted_fence);
        std::array<f32, 4u> expected{.375f, .25f, .625f, 1.f};
        u64 verified_values = 0u;
        for (u32 index = 0u; index < readbacks.size(); ++index)
        {
            const auto &readback = readbacks[index];
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(readback._size)}, no_write{0u, 0u};
            u8 *mapped = nullptr;
            RequirePool(SUCCEEDED(readback._bytes->Map(0u, &range, reinterpret_cast<void **>(&mapped))), "Joined blur readback Map failed");
            bool valid = true;
            const u32 channels = index == 0u ? 4u : 1u;
            for (u32 y = 0u; y < readback._footprint.Footprint.Height; ++y)
            {
                for (u32 x = 0u; x < readback._footprint.Footprint.Width; ++x)
                {
                    for (u32 channel = 0u; channel < channels; ++channel)
                    {
                        f32 actual = 0.f;
                        std::memcpy(&actual, mapped + readback._footprint.Offset + u64(y) * readback._footprint.Footprint.RowPitch +
                                    (u64(x) * channels + channel) * sizeof(f32), sizeof(actual));
                        valid &= std::isfinite(actual) && std::abs(actual - expected[channel]) <= 2e-5f;
                        ++verified_values;
                    }
                }
            }
            readback._bytes->Unmap(0u, &no_write);
            RequirePool(valid, index == 0u ? "Production joined blur did not preserve finite uniform RGB/forced alpha" :
                                          "Production MaxZ did not consume the joined internal uint2 radius constants");
        }
        StopRenderWorkerForValidation(app, context);
        std::ofstream(directory / "frame-ticket-joined-blur.json")
            << "{\"passed\":true,\"recorded_on_joined_worker\":true,\"production_blur_dispatches\":2,\"production_internal_constant_dispatches\":1,"
               "\"max_z_radius\":[2,2],\"float_values_checked\":" << verified_values << ",\"actual_terminal_fence\":" << completed._submitted_fence
            << ",\"tolerance\":0.00002}\n";
    }
    inline void RunFrameTicketMetadataValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        context.WaitForGpu();
        const u64 actual_completed_fence = context.GetFenceValueGPU();
        RequirePool(actual_completed_fence != 0u && actual_completed_fence != ~u64(0), "Metadata fixture has no real completed native fence");
        // No GPU borrower is attached to these isolated managers. This is only a metadata/lock fault test;
        // the queue's real completed value is not claimed to be these synthetic tickets' causal terminal fence.
        FrameResourceManager metadata;
        metadata.NewFrame(0u);
        const auto delayed = metadata.GetActiveFrameTicket();
        metadata.CloseFrontendUploadPhase(delayed);
        metadata.SealFrameResources(delayed);
        for (u64 frame = 1u; frame < FrameResourceManager::kFrameResourceSlotCount; ++frame)
        {
            metadata.NewFrame(frame);
            const auto ticket = metadata.GetActiveFrameTicket();
            metadata.CloseFrontendUploadPhase(ticket);
            metadata.SealFrameResources(ticket);
            metadata.PublishFrameCompletion(ticket, frame + 1u, actual_completed_fence);
        }
        std::exception_ptr publisher_failure;
        std::atomic<bool> entering{false}, returned{false}, lock_observed{false};
        std::jthread publisher([&]
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!entering.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            const auto hold_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
            while (!returned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < hold_deadline)
                std::this_thread::yield();
            try
            {
                const auto state = metadata.CaptureSlotState(delayed);
                lock_observed.store(entering.load() && !returned.load() && state._sealed && !state._cpu_complete, std::memory_order_release);
                metadata.PublishFrameCompletion(delayed, 1u, actual_completed_fence);
            }
            catch (...)
            {
                publisher_failure = std::current_exception();
                metadata.FailFrameResources(delayed);
            }
        });
        entering.store(true, std::memory_order_release);
        metadata.NewFrame(3u);
        returned.store(true, std::memory_order_release);
        publisher.join();
        if (publisher_failure)
            std::rethrow_exception(publisher_failure);
        RequirePool(lock_observed.load(), "CPU-pending slot wait retained its mutex or reset a generation before completion");
        metadata.FailFrameResources(metadata.GetActiveFrameTicket());
        for (const u64 invalid_fence : {0ull, ~u64(0)})
        {
            FrameResourceManager invalid;
            invalid.NewFrame(0u);
            const auto ticket = invalid.GetActiveFrameTicket();
            invalid.CloseFrontendUploadPhase(ticket);
            invalid.SealFrameResources(ticket);
            bool rejected = false;
            try { invalid.PublishFrameCompletion(ticket, 1u, invalid_fence); }
            catch (const std::exception &) { rejected = true; }
            const auto state = invalid.CaptureSlotState(ticket);
            RequirePool(rejected && state._failed && !state._cpu_complete && state._submitted_fence == 0u,
                        "Missing or invalid fence fabricated a successful reusable slot");
        }
        FrameResourceManager failed;
        FrameTicket first_failed;
        for (u64 frame = 0u; frame < FrameResourceManager::kFrameResourceSlotCount; ++frame)
        {
            failed.NewFrame(frame);
            const auto ticket = failed.GetActiveFrameTicket();
            if (frame == 0u)
                first_failed = ticket;
            failed.FailFrameResources(ticket);
        }
        bool pinned = false;
        try { failed.NewFrame(3u); }
        catch (const std::runtime_error &) { pinned = true; }
        const auto state = failed.CaptureSlotState(first_failed);
        RequirePool(pinned && state._failed && !state._cpu_complete && state._ticket == first_failed,
                    "Failed slot was reset or silently returned to the available ring");
        FrameSubmissionCompletion record(first_failed);
        record.PublishSubmittedFence(actual_completed_fence);
        bool duplicate = false;
        try { record.PublishSubmittedFence(actual_completed_fence); }
        catch (const std::logic_error &) { duplicate = true; }
        RequirePool(duplicate && record._submitted_fence.load() == actual_completed_fence, "Duplicate callback changed the first actual submitted fence");
        std::ofstream(directory / "frame-ticket-metadata.json")
            << "{\"passed\":true,\"scope\":\"synthetic no-GPU-borrower metadata and lock tests; not causal terminal proof\","
               "\"cpu_wait_releases_lock\":true,\"invalid_fences_rejected\":true,\"failed_slots_pinned\":true,\"duplicate_callback_rejected\":true}\n";
    }

    inline void RunFrameTicketWrapValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &manager = FrameResourceManager::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        auto readback = CreateCpuBuffer(native.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        std::array<FrameTicket, FrameResourceManager::kFrameResourceSlotCount> tickets{};
        std::array<u64, FrameResourceManager::kFrameResourceSlotCount> capacity{}, warm_capacity{};
        std::ofstream rows(directory / "frame-ticket-wrap.csv");
        rows << "iteration,verified,async,frame_id,slot,epoch,prior_frame,prior_epoch,prior_cpu_complete,prior_fence,completed_before_reset,"
                "terminal_sequence,actual_terminal_fence,completed_after,allocator_capacity,upload_capacity,large_upload\n";
        u64 previous_terminal = 0u, previous_fence = 0u, warm_upload_peak = 0u;
        constexpr u32 kWarmupSlots = FrameResourceManager::kFrameResourceSlotCount, kVerifiedFrames = 1000u;
        for (u32 iteration = 0u; iteration < kWarmupSlots + kVerifiedFrames; ++iteration)
        {
            const bool asynchronous = iteration >= kWarmupSlots + kVerifiedFrames / 2u;
            if (iteration == 0u || iteration == kWarmupSlots + kVerifiedFrames / 2u)
                app.SetMultiThreadRendering(asynchronous);
            const auto active = manager.GetActiveFrameTicket();
            const u32 target_slot = active.IsValid() ? (active._slot_index + 1u) % FrameResourceManager::kFrameResourceSlotCount : 0u;
            const auto old_ticket = tickets[target_slot];
            FrameSlotState old_state;
            if (old_ticket.IsValid())
            {
                old_state = manager.CaptureSlotState(old_ticket);
                RequirePool(old_state._cpu_complete && !old_state._failed && old_state._submitted_fence != 0u,
                            "Prior occupied slot had no matching CPU completion before reuse");
            }
            const auto ticket = BeginTicketFrameForValidation();
            const u64 completed_before_reset = context.GetFenceValueGPU();
            if (old_ticket.IsValid())
            {
                RequirePool(ticket._slot_index == old_ticket._slot_index && ticket._slot_epoch == old_ticket._slot_epoch + 1u &&
                                completed_before_reset != ~u64(0) && completed_before_reset >= old_state._submitted_fence,
                            "Slot reset preceded the prior generation's exact completed queue fence");
                bool stale_rejected = false;
                try { (void) manager.CaptureSlotState(old_ticket); }
                catch (const std::logic_error &) { stale_rejected = true; }
                RequirePool(stale_rejected, "A reused slot still accepted the old generation's ticket");
            }
            RequirePool(iteration < kWarmupSlots || old_ticket.IsValid(), "Verified wrap had no recorded previous slot generation");
            const bool large = iteration % 64u == 0u;
            RecordTicketUploadForValidation(ticket, readback.Get(), large);
            const auto state = FinishTicketFrameForValidation(ticket);
            RequirePool(state._terminal_sequence > previous_terminal && state._submitted_fence > previous_fence,
                        "Terminal completion was duplicated or did not advance the actual ordered queue timeline");
            context.WaitForFence(state._submitted_fence);
            CheckTicketUploadForValidation(readback.Get(), ticket);
            tickets[ticket._slot_index] = ticket;
            previous_terminal = state._terminal_sequence;
            previous_fence = state._submitted_fence;
            capacity[ticket._slot_index] = manager.GetActiveFrameAllocator()->TotalSize();
            Vector<MemoryPoolStats> pools;
            manager.CapturePoolStats(pools);
            u64 upload_capacity = 0u;
            for (const auto &pool : pools)
            {
                if (pool._domain == EMemoryPoolDomain::kGpuUpload && pool._name.find("FrameUploadBuffer.Slot") == 0u)
                    upload_capacity += pool._capacity_bytes;
            }
            RequirePool(capacity[ticket._slot_index] != 0u && upload_capacity != 0u, "Ticket-owned CPU/upload storage was not represented in telemetry");
            if (iteration <= 386u)
                warm_upload_peak = std::max(warm_upload_peak, upload_capacity);
            else
                RequirePool(upload_capacity <= warm_upload_peak, "Frame upload backing grew beyond its warmed large/small allocation plateau");
            if (iteration == 386u)
                warm_capacity = capacity;
            if (iteration > 386u)
                RequirePool(capacity[ticket._slot_index] == warm_capacity[ticket._slot_index], "Frame allocator storage grew after the upload warm-up plateau");
            rows << iteration << ',' << (iteration >= kWarmupSlots) << ',' << asynchronous << ',' << ticket._frame_id << ',' << ticket._slot_index
                 << ',' << ticket._slot_epoch << ',' << old_ticket._frame_id << ',' << old_ticket._slot_epoch << ',' << old_state._cpu_complete << ','
                 << old_state._submitted_fence << ',' << completed_before_reset << ',' << state._terminal_sequence << ',' << state._submitted_fence
                 << ',' << context.GetFenceValueGPU() << ',' << capacity[ticket._slot_index] << ',' << upload_capacity << ',' << large << '\n';
        }
        // A later queue submission cannot retroactively change a ticket's already published terminal fence.
        const auto last_ticket = manager.GetActiveFrameTicket();
        const auto before = manager.CaptureSlotState(last_ticket);
        bool duplicate_rejected = false, wrong_rejected = false;
        try { manager.PublishFrameCompletion(last_ticket, before._terminal_sequence, before._submitted_fence); }
        catch (const std::logic_error &) { duplicate_rejected = true; }
        auto wrong_ticket = last_ticket;
        ++wrong_ticket._slot_epoch;
        try { manager.PublishFrameCompletion(wrong_ticket, before._terminal_sequence, before._submitted_fence); }
        catch (const std::logic_error &) { wrong_rejected = true; }
        const auto after = manager.CaptureSlotState(last_ticket);
        RequirePool(duplicate_rejected && wrong_rejected && after._cpu_complete && !after._failed && after._submitted_fence == before._submitted_fence,
                    "Duplicate or wrong-ticket completion changed a successfully completed slot");
        StopRenderWorkerForValidation(app, context);
        std::ofstream(directory / "frame-ticket-wrap.json")
            << "{\"passed\":true,\"verified_frames\":1000,\"warmup_frames\":3,\"sync_verified\":500,\"async_verified\":500,"
               "\"actual_upload_readbacks\":1003,\"duplicate_and_wrong_generation_rejected\":true,\"allocator_plateau\":true}\n";
    }
    inline void RunInterFrameTicketDelayValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &manager = FrameResourceManager::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        (void) app;
        // Startup shader publication is a legitimate destructive boundary. Retire it before installing either artificial gate.
        context.ProcessPendingShaderUpdates();
        RequirePool(!GraphicsPipelineStateMgr::Get().HasPendingShaderCompiles(), "Startup shader notifications were not drained before the delay fixture");
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2u> readbacks;
        for (auto &readback : readbacks)
            readback = CreateCpuBuffer(native.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        struct CpuGate
        {
            std::mutex _mutex;
            std::condition_variable _condition;
            bool _entered = false;
            bool _released = false;
            void Open()
            {
                std::lock_guard lock(_mutex);
                _released = true;
                _condition.notify_all();
            }
        };
        auto cpu_gate = MakeRef<CpuGate>();
        QueueGate gpu_gate(native.GetDevice(), native.GetValidationQueue());
        struct ReleaseCpuGate
        {
            Ref<CpuGate> _gate;
            ~ReleaseCpuGate() { _gate->Open(); }
        } release_cpu{cpu_gate};
        try
        {
            const auto first = BeginTicketFrameForValidation();
            RecordTicketUploadForValidation(first, readbacks[0].Get(), true, [cpu_gate]
            {
                std::unique_lock lock(cpu_gate->_mutex);
                cpu_gate->_entered = true;
                cpu_gate->_condition.notify_all();
                RequirePool(cpu_gate->_condition.wait_for(lock, std::chrono::seconds(10), [&] { return cpu_gate->_released; }),
                            "Inter-frame immutable payload gate watchdog expired");
            });
            {
                std::unique_lock lock(cpu_gate->_mutex);
                RequirePool(cpu_gate->_condition.wait_for(lock, std::chrono::seconds(5), [&] { return cpu_gate->_entered; }),
                            "Native frame did not enter its controlled immutable-payload consumer");
            }
            context.EndFrame();
            context.SealSubmissionFrame();
            const auto delayed = manager.CaptureSlotState(first);
            RequirePool(delayed._sealed && !delayed._cpu_complete && !delayed._failed && delayed._submitted_fence == 0u,
                        "Delayed real ticket fabricated completion or its terminal queue fence");

            // This is another real slot/allocation epoch, not a mock frame with an invalid CPU/GPU ticket.
            const auto second = BeginTicketFrameForValidation();
            const auto second_context = context.GetProducingFrameContext();
            const auto second_upload_canary = manager.AllocFrameUpload(second, 16u, 16u);
            auto *second_mapped_canary = static_cast<u64 *>(second_upload_canary._cpu_ptr);
            auto *second_cpu_canary = manager.GetActiveFrameAllocator()->Allocate<u64>(2u);
            RequirePool(second_mapped_canary != nullptr && second_cpu_canary != nullptr, "Producing slot canary allocation failed");
            second_mapped_canary[0] = second_cpu_canary[0] = second._frame_id;
            second_mapped_canary[1] = second_cpu_canary[1] = second._slot_epoch;
            RecordTicketUploadForValidation(second, readbacks[1].Get());
            const auto overlap = context.CaptureSubmissionProtocolSnapshot();
            RequirePool(first.IsValid() && second.IsValid() && first._slot_index != second._slot_index &&
                            first._slot_epoch != 0u && second._slot_epoch != 0u && second._frame_id > first._frame_id &&
                            overlap._frame_capacity == 2u && overlap._admitted_frames == 2u && overlap._reserved_frames == 0u &&
                            overlap._consumer_frame_id == first._frame_id && overlap._producer_frame_id == second._frame_id,
                        "Actual capacity two did not retain the delayed native N consumer while Main produced N+1");
            RequirePool(!manager.CaptureSlotState(first)._cpu_complete && manager.IsFrameUploadPhaseOpen(second),
                        "Preparing N+1 completed N or closed the new producing upload window");
            cpu_gate->Open();
            context.WaitForSubmissionFrame(first._frame_id);
            const auto first_done = manager.CaptureSlotState(first);
            const auto after_cleanup = context.GetProducingFrameContext();
            RequirePool(first_done._cpu_complete && !first_done._failed && first_done._submitted_fence != 0u &&
                            context.GetFenceValueGPU() < first_done._submitted_fence && !gpu_gate.Expired(),
                        "CPU completion did not precede the actual gated GPU completion");
            RequirePool(after_cleanup._frame_index == second._frame_id && after_cleanup._frame_slot == second._slot_index &&
                            after_cleanup._slot_epoch == second._slot_epoch &&
                            after_cleanup._frame_allocator == second_context._frame_allocator &&
                            after_cleanup._frame_resource == second_context._frame_resource && manager.IsFrameUploadPhaseOpen(second),
                        "Worker N cleanup changed Main N+1 context or its still-producing upload window");
            const auto late_upload = manager.AllocFrameUpload(second, 16u, 16u);
            RequirePool(late_upload._cpu_ptr != nullptr && late_upload._frame_slot == second._slot_index,
                        "N+1 could not continue real upload production after N cleanup");
            auto *late_mapped = static_cast<u64 *>(late_upload._cpu_ptr);
            auto *late_cpu = manager.GetActiveFrameAllocator()->Allocate<u64>(2u);
            RequirePool(late_cpu != nullptr, "N+1 could not continue CPU snapshot allocation after N cleanup");
            late_mapped[0] = late_cpu[0] = ~second._frame_id;
            late_mapped[1] = late_cpu[1] = ~second._slot_epoch;
            RequirePool(second_mapped_canary[0] == second._frame_id && second_mapped_canary[1] == second._slot_epoch &&
                            second_cpu_canary[0] == second._frame_id && second_cpu_canary[1] == second._slot_epoch,
                        "Worker N cleanup reset or reused Main N+1 mapped/CPU allocation storage");
            context.EndFrame();
            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame(second._frame_id);
            const auto second_done = manager.CaptureSlotState(second);
            RequirePool(second_done._cpu_complete && !second_done._failed && second_done._terminal_sequence > first_done._terminal_sequence &&
                            second_done._submitted_fence > first_done._submitted_fence &&
                            context.GetFenceValueGPU() < second_done._submitted_fence && !gpu_gate.Expired(),
                        "Actual N/N+1 terminal sequence/fence ordering or independent GPU lifetime was lost");
            gpu_gate.Release();
            context.WaitForFence(second_done._submitted_fence);
            RequirePool(!gpu_gate.Expired(), "Inter-frame GPU queue gate watchdog expired");
            CheckTicketUploadForValidation(readbacks[0].Get(), first);
            CheckTicketUploadForValidation(readbacks[1].Get(), second);
            std::ofstream(directory / "frame-inter-delay.json")
                << "{\"passed\":true,\"actual_capacity\":2,\"real_tickets\":2,\"peak_admitted\":2,\"gpu_words_checked\":128,"
                   "\"producer_canary_words_checked\":4,\"diagnostic_delay_not_performance\":true,"
                   "\"main_n_plus_1_prepared_before_n_cpu_complete\":true,\"n_cleanup_preserved_producer\":true,"
                   "\"first_frame\":" << first._frame_id << ",\"second_frame\":" << second._frame_id
                << ",\"first_slot\":" << first._slot_index << ",\"second_slot\":" << second._slot_index
                << ",\"first_epoch\":" << first._slot_epoch << ",\"second_epoch\":" << second._slot_epoch
                << ",\"first_terminal_fence\":" << first_done._submitted_fence
                << ",\"second_terminal_fence\":" << second_done._submitted_fence << "}\n";
        }
        catch (...)
        {
            cpu_gate->Open();
            gpu_gate.Release();
            context.SetMultiThreadRendering(false);
            throw;
        }
    }

    inline void RunInterFrameTicketStressValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &manager = FrameResourceManager::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        constexpr u32 kWarmupFrames = FrameResourceManager::kFrameResourceSlotCount;
        constexpr u32 kVerifiedFrames = 1000u;
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, FrameResourceManager::kFrameResourceSlotCount> readbacks;
        std::array<FrameTicket, FrameResourceManager::kFrameResourceSlotCount> tickets{};
        std::array<u64, FrameResourceManager::kFrameResourceSlotCount> capacities{}, warm_capacities{}, last_epochs{};
        for (auto &readback : readbacks)
            readback = CreateCpuBuffer(native.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        u64 previous_frame = kInvalidRenderingFrameId, previous_terminal = 0u, previous_fence = 0u;
        u64 checked_frames = 0u, warm_upload_peak = 0u;
        u32 peak_occupied = 0u;
        std::ofstream rows(directory / "frame-inter-stress.csv");
        rows << "frame_id,slot,epoch,terminal_sequence,terminal_fence,gpu_completed_at_read,phase\n";
        const auto observe_bound = [&]
        {
            const auto snapshot = context.CaptureSubmissionProtocolSnapshot();
            const u32 occupied = snapshot._reserved_frames + snapshot._admitted_frames;
            RequirePool(snapshot._frame_capacity == 2u && occupied <= 2u && snapshot._ordinary_groups <= 512u &&
                            snapshot._prelude_groups <= 4096u && snapshot._terminal_groups <= 2u,
                        "Native inter-frame stress exceeded its CPU/group/Prelude/terminal bounds");
            peak_occupied = std::max(peak_occupied, occupied);
        };
        const auto verify_retired = [&](const FrameTicket &ticket, const FrameSlotState &state, u64 completed, const char *phase)
        {
            RequirePool(state._ticket == ticket && state._sealed && state._upload_closed && state._cpu_complete && !state._failed &&
                            state._terminal_sequence > previous_terminal && state._submitted_fence > previous_fence &&
                            state._submitted_fence != ~u64(0) && completed != ~u64(0) && completed >= state._submitted_fence &&
                            (previous_frame == kInvalidRenderingFrameId || ticket._frame_id > previous_frame),
                        "Real slot retirement/readback did not follow exact CPU completion and terminal fence order");
            CheckTicketUploadForValidation(readbacks[ticket._slot_index].Get(), ticket);
            previous_frame = ticket._frame_id;
            previous_terminal = state._terminal_sequence;
            previous_fence = state._submitted_fence;
            ++checked_frames;
            rows << ticket._frame_id << ',' << ticket._slot_index << ',' << ticket._slot_epoch << ',' << state._terminal_sequence << ','
                 << state._submitted_fence << ',' << completed << ',' << phase << std::endl;
        };
        for (u32 iteration = 0u; iteration < kWarmupFrames + kVerifiedFrames; ++iteration)
        {
            const auto active = manager.GetActiveFrameTicket();
            const u32 target_slot = active.IsValid() ? (active._slot_index + 1u) % FrameResourceManager::kFrameResourceSlotCount : 0u;
            const auto old_ticket = tickets[target_slot];
            FrameSlotState old_state;
            if (old_ticket.IsValid())
                old_state = manager.CaptureSlotState(old_ticket);
            // Reserve may wait CPU credit; NewFrame may wait this slot's exact GPU fence. No unconditional per-frame wait is added.
            const auto ticket = BeginTicketFrameForValidation();
            observe_bound();
            const u64 completed = context.GetFenceValueGPU();
            if (old_ticket.IsValid())
            {
                RequirePool(ticket._slot_index == old_ticket._slot_index && ticket._slot_epoch == old_ticket._slot_epoch + 1u,
                            "Slot wrap did not advance the actual occupied generation");
                verify_retired(old_ticket, old_state, completed, "before_slot_overwrite");
            }
            RequirePool(ticket.IsValid() && ticket._slot_index < tickets.size() && ticket._slot_epoch > last_epochs[ticket._slot_index],
                        "Inter-frame stress did not acquire a real unique slot generation");
            last_epochs[ticket._slot_index] = ticket._slot_epoch;
            RecordTicketUploadForValidation(ticket, readbacks[ticket._slot_index].Get(), iteration % 64u == 0u);
            context.EndFrame();
            context.SealSubmissionFrame();
            observe_bound();
            tickets[ticket._slot_index] = ticket;
            capacities[ticket._slot_index] = manager.GetActiveFrameAllocator()->TotalSize();
            Vector<MemoryPoolStats> pools;
            manager.CapturePoolStats(pools);
            u64 upload_capacity = 0u;
            for (const auto &pool : pools)
            {
                if (pool._domain == EMemoryPoolDomain::kGpuUpload && pool._name.find("FrameUploadBuffer.Slot") == 0u)
                    upload_capacity += pool._capacity_bytes;
            }
            RequirePool(capacities[ticket._slot_index] != 0u && upload_capacity != 0u, "Real slot/upload backing was absent from telemetry");
            if (iteration <= 386u)
                warm_upload_peak = std::max(warm_upload_peak, upload_capacity);
            else
            {
                RequirePool(upload_capacity <= warm_upload_peak && capacities == warm_capacities,
                            "Inter-frame CPU/upload storage exceeded its warmed three-slot plateau");
            }
            if (iteration == 386u)
                warm_capacities = capacities;
        }
        context.DrainSubmissionFrames();
        std::sort(tickets.begin(), tickets.end(), [](const auto &left, const auto &right) { return left._frame_id < right._frame_id; });
        const auto last = manager.CaptureSlotState(tickets.back());
        context.WaitForFence(last._submitted_fence);
        for (const auto &ticket : tickets)
            verify_retired(ticket, manager.CaptureSlotState(ticket), context.GetFenceValueGPU(), "final_tail");
        RequirePool(checked_frames == kWarmupFrames + kVerifiedFrames &&
                        std::all_of(last_epochs.begin(), last_epochs.end(), [](u64 epoch) { return epoch > 300u; }),
                    "Continuous stress omitted a real upload readback or one of the three slots");
        std::ofstream(directory / "frame-inter-stress.json")
            << "{\"passed\":true,\"actual_capacity\":2,\"gpu_slots\":3,\"verified_frames\":1000,\"warmup_frames\":3,"
               "\"actual_upload_readbacks\":" << checked_frames << ",\"gpu_words_checked\":" << checked_frames * 64u
            << ",\"peak_cpu_occupied\":" << peak_occupied << ",\"per_frame_explicit_cpu_gpu_wait\":false,"
               "\"allocator_upload_plateau\":true,\"special_mode_resize_cycles\":0}\n";
    }

    inline void RunInterFrameModeCycleValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &manager = FrameResourceManager::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        RequirePool(FrameResourceManager::kFrameResourceSlotCount == 3u && !context.HasProducingFrame(),
                    "Mode cycle requires the unchanged three GPU slots and a post-Seal boundary");
        auto readback = CreateCpuBuffer(native.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        std::array<u64, FrameResourceManager::kFrameResourceSlotCount> epochs{};
        u64 previous_frame = kInvalidRenderingFrameId, previous_sequence = 0u, previous_fence = 0u;
        u32 checked_frames = 0u;
        std::ofstream rows(directory / "frame-inter-mode-cycles.csv");
        rows << "cycle,mode,requested,effective,multi_thread,frame_id,slot,epoch,terminal_sequence,final_fence,completed_fence\n";
        const auto verify_frame = [&](u32 cycle, const char *mode, bool multi_thread, u32 capacity)
        {
            const auto before = context.CaptureSubmissionModeState();
            RequirePool(!context.HasProducingFrame() && before._requested_capacity == capacity && before._effective_capacity == capacity &&
                            app._is_multi_thread_rendering.load(std::memory_order_acquire) == multi_thread,
                        "Application mode API did not establish the requested/effective frame capacity");
            const auto ticket = BeginTicketFrameForValidation();
            RequirePool(ticket.IsValid() && ticket._slot_index < epochs.size() && ticket._slot_epoch > epochs[ticket._slot_index] &&
                            (previous_frame == kInvalidRenderingFrameId || ticket._frame_id > previous_frame),
                        "Mode switch reused a frame identity or stale slot generation");
            RecordTicketUploadForValidation(ticket, readback.Get());
            context.EndFrame();
            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame(ticket._frame_id);
            const auto state = manager.CaptureSlotState(ticket);
            RequirePool(state._ticket == ticket && state._sealed && state._upload_closed && state._cpu_complete && !state._failed &&
                            state._terminal_sequence > previous_sequence && state._submitted_fence > previous_fence &&
                            state._submitted_fence != ~u64(0), "Mode cycle did not publish exact CPU completion and actual terminal fence");
            context.WaitForFence(state._submitted_fence); // Exact per-mode readback oracle; this is not a performance workload.
            CheckTicketUploadForValidation(readback.Get(), ticket);
            const auto after = context.CaptureSubmissionModeState();
            const auto completed = context.GetFenceValueGPU();
            RequirePool(after._requested_capacity == capacity && after._effective_capacity == capacity && completed != ~u64(0) &&
                            completed >= state._submitted_fence && manager.CaptureSlotState(ticket)._gpu_complete,
                        "Mode cycle lost its mode or exact GPU completion after the readback");
            epochs[ticket._slot_index] = ticket._slot_epoch;
            previous_frame = ticket._frame_id;
            previous_sequence = state._terminal_sequence;
            previous_fence = state._submitted_fence;
            ++checked_frames;
            rows << cycle << ',' << mode << ',' << after._requested_capacity << ',' << after._effective_capacity << ',' << multi_thread << ','
                 << ticket._frame_id << ',' << ticket._slot_index << ',' << ticket._slot_epoch << ',' << state._terminal_sequence << ','
                 << state._submitted_fence << ',' << completed << std::endl;
        };
        for (u32 cycle = 0u; cycle < 20u; ++cycle)
        {
            verify_frame(cycle, "inter2-before", true, 2u);
            app.SetInterFrameStreaming(false);
            verify_frame(cycle, "intra1", true, 1u);
            app.SetMultiThreadRendering(false);
            verify_frame(cycle, "single1", false, 1u);
            app.SetInterFrameStreaming(true);
            RequirePool(context.RequestedSubmissionFrameCapacity() == 1u && context.SubmissionFrameCapacity() == 1u &&
                            !app._is_multi_thread_rendering.load(std::memory_order_acquire),
                        "A latent inter-frame request incorrectly started an asynchronous worker in SingleThread mode");
            app.SetMultiThreadRendering(true);
            verify_frame(cycle, "inter2-after", true, 2u);
        }
        RequirePool(checked_frames == 80u && std::all_of(epochs.begin(), epochs.end(), [](u64 epoch) { return epoch != 0u; }),
                    "Mode cycles omitted a requested readback or one of the three GPU slots");
        std::ofstream(directory / "frame-inter-mode-cycles.json")
            << "{\"passed\":true,\"cycles\":20,\"mode_transitions\":60,\"ticket_frames\":" << checked_frames
            << ",\"gpu_words_checked\":" << checked_frames * 64u << ",\"gpu_slots\":3,\"requested_effective_match\":true,"
               "\"scope\":\"Application mode APIs and exact ticket upload readbacks; no scene or resize acceptance\"}\n";
    }

    inline void RunFrameInterValidation(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        const bool previous_multi_thread = app._is_multi_thread_rendering.load();
        const bool previous_inter_frame = g_engine_config._enable_inter_frame_streaming;
        const bool previous_graphics_jobs = g_engine_config.enable_graphics_job;
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        g_engine_config._enable_inter_frame_streaming = true;
        g_engine_config.enable_graphics_job = true;
        try
        {
            app.SetMultiThreadRendering(true);
            RequirePool(context.SubmissionFrameCapacity() == 2u,
                        "FRAME-INTER requires actual opt-in capacity two; deferred/single-thread fallback is not this test");
            RunInterFrameTicketDelayValidation(app, directory);
            RunInterFrameTicketStressValidation(directory);
            RunInterFrameModeCycleValidation(app, directory);
            context.DrainSubmissionFrames();
            context.FlushPendingCommands();
            app.SetMultiThreadRendering(false);
            context.WaitForGpu();
            g_engine_config._enable_inter_frame_streaming = previous_inter_frame;
            g_engine_config.enable_graphics_job = previous_graphics_jobs;
            app.SetMultiThreadRendering(previous_multi_thread);
        }
        catch (...)
        {
            // Controlled delay helpers open their gates before this abort/join, so a failure cannot strand the recording owner.
            context.SetMultiThreadRendering(false);
            app.SetMultiThreadRendering(false);
            context.WaitForGpu();
            g_engine_config._enable_inter_frame_streaming = previous_inter_frame;
            g_engine_config.enable_graphics_job = previous_graphics_jobs;
            throw;
        }
#else
        (void) app;
        (void) directory;
#endif
    }

    inline void RunFrameSlotValidation(Application &app, const std::filesystem::path &directory)
    {
        try
        {
            RunFrameTicketWrapValidation(app, directory);
            RunFrameTicketDelayValidation(app, directory);
            RunFrameTicketPresentValidation(app, directory);
            RunJoinedBlurTicketValidation(app, directory);
            RunFrameTicketMetadataValidation(directory);
        }
        catch (...)
        {
            Render::GraphicsContext::Get().SetMultiThreadRendering(false);
            if (auto *pipeline = Render::RenderPipeline::Instance())
                pipeline->SetRenderThreadFramePending(false);
            app.SetMultiThreadRendering(false);
            Render::GraphicsContext::Get().WaitForGpu();
            throw;
        }
    }
}
