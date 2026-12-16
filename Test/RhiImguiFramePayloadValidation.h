#include "Render/GpuResourceRegistry.h"
#pragma once

#include "RhiDescriptorImguiValidation.h"
#include "RhiFramePoolValidation.h"
#include "RHI/DX12/DescriptorManager.h"
#if AILU_RHI_VALIDATE_IMGUI
#include "Framework/ImGui/ImGuiBackendBridge.h"
#if !defined(IMGUI_DISABLE_DEBUG_TOOLS)
#include "imgui_internal.h"
#endif
#endif

namespace Ailu::Tests
{
    inline void RunImguiFramePayloadValidation(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_RHI_VALIDATE_IMGUI
        using namespace Render;
        using namespace RHI::DX12;
        std::ofstream stages(directory / "imgui-frame-payload-stages.csv");
        RequirePool(static_cast<bool>(stages), "ImGui payload stage trace could not be opened");
        stages << "stage,index,value" << std::endl;
        const auto stage = [&stages](const char *name, u32 index = ~u32(0), u64 value = 0u)
        {
            stages << name << ',' << index << ',' << value << std::endl;
        };
        stage("start");
        auto &context = GraphicsContext::Get();
        StopRenderWorkerForValidation(app, context);
        context.EndFrame();
        context.WaitForGpu();
        RequirePool(ImGui::GetCurrentContext() != nullptr && ImGuiRenderer::IsInitialized(), "ImGui payload fixture requires a native context");
        RequirePool(RenderConstants::kFrameCount == 2u, "ImGui upload-ring wrap fixture requires the existing two-slot backend");
        auto &renderer = ImGuiRenderer::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto &allocator = *native_context.ValidationDescriptorAllocator();
        auto *device = native_context.GetDevice();
        auto &io = ImGui::GetIO();
        struct RestoreIo
        {
            ImGuiIO &_io;
            ImGuiConfigFlags _flags;
            ImVec2 _display_size, _scale;
            float _delta_time;
            ~RestoreIo()
            {
                _io.ConfigFlags = _flags;
                _io.DisplaySize = _display_size;
                _io.DisplayFramebufferScale = _scale;
                _io.DeltaTime = _delta_time;
            }
        } restore_io{io, io.ConfigFlags, io.DisplaySize, io.DisplayFramebufferScale, io.DeltaTime};
        io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
        EnsureImGuiBackendDeviceObjects();
        const auto backend_owner = CurrentImGuiBackendOwner();
        RequirePool(backend_owner != nullptr && ImGuiBackendOutstandingSnapshotCount(backend_owner) == 0u,
                    "ImGui payload fixture requires an idle captured-backend owner");
        const DXGI_FORMAT format = ConvertToDXGIFormat(RenderConstants::kColorRange == EColorRange::kLDR
            ? RenderConstants::kLDRFormat : RenderConstants::kHDRFormat);
        RequirePool(format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_R8G8B8A8_UNORM,
                    "ImGui payload numeric oracle requires an HDR-half or RGBA8 native target");
        const auto target_desc = CD3DX12_RESOURCE_DESC::Tex2D(format, 64u, 64u, 1u, 1u, 1u, 0u, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        auto default_heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
        auto readback_heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        ComPtr<ID3D12Resource> target_resource;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &target_desc, D3D12_RESOURCE_STATE_COMMON,
            nullptr, IID_PPV_ARGS(&target_resource))), "ImGui payload target allocation failed");
        D3DResource target(target_resource);
        target._state_id = {0xF0001500u, 1u};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        u64 readback_size = 0u;
        device->GetCopyableFootprints(&target_desc, 0u, 1u, 0u, &footprint, nullptr, nullptr, &readback_size);
        std::array<ComPtr<ID3D12Resource>, 3u> readbacks;
        const auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(readback_size);
        for (auto &readback : readbacks)
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "ImGui payload readback allocation failed");
        D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
        rtv_desc.NumDescriptors = 1u;
        rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        ComPtr<ID3D12DescriptorHeap> rtv;
        RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv))), "ImGui payload RTV allocation failed");
        const auto rtv_handle = rtv->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(target.Get(), nullptr, rtv_handle);
        std::array<Ref<Texture2D>, 3u> textures;
        for (u32 index = 0u; index < textures.size(); ++index)
        {
            TextureDesc desc;
            desc._width = desc._height = 4u;
            desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
            desc._mip_num = 1u;
            desc._is_readable = true;
            textures[index] = Texture2D::Create(desc);
            std::array<u8, 64u> pixels{};
            for (u32 pixel = 0u; pixel < 16u; ++pixel)
            {
                pixels[pixel * 4u + index] = 255u;
                pixels[pixel * 4u + 3u] = 255u;
            }
            textures[index]->SetPixelData(pixels.data(), 0u, 0u);
            textures[index]->ApplySync();
        }
        context.WaitForGpu();
        allocator.CollectCompleted();
        const auto baseline = allocator.ReadValidationStatistics();
        stage("baseline", 0u, baseline._ring_used);
        std::array<Ref<ImGuiFramePayload>, 3u> payloads;
        std::array<ImGuiFrameInfo, 3u> infos;
        std::array<u64, 3u> texture_handles{};
        const std::array<ImVec2, 3u> image_positions{ImVec2(8.f, 8.f), ImVec2(32.f, 8.f), ImVec2(8.f, 32.f)};
        u64 last_owners = baseline._recording_owners;
        u64 last_canceled = baseline._recordings_canceled;
        // These immutable standalone payloads exercise conflicting preparation while real Worker frame credit remains one.
        for (u32 index = 0u; index < payloads.size(); ++index)
        {
            stage("prepare_begin", index);
            renderer.BeginFrame();
            ImGui_ImplDX12_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DisplaySize = ImVec2(64.f, 64.f);
            io.DisplayFramebufferScale = ImVec2(1.f, 1.f);
            io.DeltaTime = 1.f / 60.f;
            ImGui::NewFrame();
            auto *viewport = ImGui::GetMainViewport();
            auto *draw = ImGui::GetForegroundDrawList(viewport);
            texture_handles[index] = textures[index]->GetNativeTextureHandle();
            RequirePool(texture_handles[index] != 0u, "ImGui payload source did not allocate its descriptor recording");
            const ImVec2 position(viewport->Pos.x + image_positions[index].x, viewport->Pos.y + image_positions[index].y);
            draw->AddImage((ImTextureID)(uintptr_t)texture_handles[index], position, ImVec2(position.x + 16.f, position.y + 16.f));
            for (u32 extra = 0u; extra < index; ++extra)
            {
                const ImVec2 corner(viewport->Pos.x + 2.f + extra * 5.f, viewport->Pos.y + 2.f);
                draw->AddRectFilled(corner, ImVec2(corner.x + 3.f, corner.y + 3.f), IM_COL32_WHITE);
            }
            draw->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
            ImGui::Render();
            stage("seal_begin", index);
            renderer.SealFrame();
            payloads[index] = renderer.TakeFramePayload();
            infos[index] = ImGuiRenderer::FrameInfo(payloads[index]);
            RequirePool(payloads[index] != nullptr && infos[index]._payload_id != 0u && infos[index]._vertices != 0u &&
                infos[index]._indices != 0u && !infos[index]._requires_owner_thread, "ImGui seal did not produce an owned native-compatible draw payload");
            RequirePool(!renderer.TakeFramePayload(), "ImGui terminal handoff returned the same payload twice");
            const auto prepared = allocator.ReadValidationStatistics();
            RequirePool(prepared._recording_owners == last_owners + 1u && prepared._recordings_canceled == last_canceled,
                        "A later ImGui Begin/Seal canceled or reused an older transferred descriptor token");
            last_owners = prepared._recording_owners;
            last_canceled = prepared._recordings_canceled;
            if (index != 0u)
                RequirePool(infos[index]._payload_id > infos[index - 1u]._payload_id && infos[index]._vertices > infos[index - 1u]._vertices,
                            "Consecutive ImGui payloads lost their distinct identity or geometry");
            stage("sealed", index, infos[index]._payload_id);
        }
        RequirePool(infos[0]._frame_id == kInvalidRenderingFrameId && infos[1]._frame_id == kInvalidRenderingFrameId &&
                    infos[2]._frame_id == kInvalidRenderingFrameId, "Standalone payload fixture unexpectedly admitted a producing frame");
        RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 3u,
                    "Captured ImGui snapshots were not retained through all three Main handoffs");
        const auto expect_mutation_rejected = [](const auto &operation)
        {
            bool rejected = false;
            try
            {
                operation();
            }
            catch (const std::logic_error &)
            {
                rejected = true;
            }
            RequirePool(rejected, "ImGui device/font mutation rewrote state while a captured payload remained unsubmitted");
        };
        // Probe while GPU-idle, before the gate: waiting for a gated queue here would mask a missing snapshot guard.
        stage("invalidate_reject_begin");
        expect_mutation_rejected([] { ImGui_ImplDX12_InvalidateDeviceObjects(); });
        stage("invalidate_rejected");
        stage("create_reject_begin");
        expect_mutation_rejected([] { (void)ImGui_ImplDX12_CreateDeviceObjects(); });
        stage("create_rejected");
        RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 3u,
                    "Rejected device mutation changed captured ImGui snapshot ownership");
        const auto sealed = allocator.ReadValidationStatistics();
        RequirePool(sealed._ring_used >= baseline._ring_used + 3u, "Transferred ImGui payloads did not retain separate descriptor reservations");
        for (auto &texture : textures)
        {
            // Release staging and wrapper state before any payload is consumed. Descriptor/native versions must travel with the payload.
            texture->ReleaseView(Texture::kSRV, 0u);
            texture->Release();
            texture.reset();
        }
        std::array<Ref<std::atomic<u64>>, 3u> callback_fences;
        std::array<Ref<RHICommandBuffer>, 3u> commands;
        struct ReleaseCommands
        {
            std::array<Ref<RHICommandBuffer>, 3u> &_commands;
            ~ReleaseCommands()
            {
                for (auto &command : _commands)
                    if (command)
                    {
                        RHICommandBufferPool::Release(command);
                        command.reset();
                    }
            }
        } release_commands{commands};
        std::atomic<bool> ring_entered{false}, ring_returned{false};
        std::atomic<u64> completed_on_wrap{0u};
        const auto record_payload = [&](u32 index)
        {
            stage("record_begin", index);
            commands[index] = RHICommandBufferPool::Get("M3 sealed ImGui payload");
            auto *native = static_cast<D3DCommandBuffer *>(commands[index].get());
            native->RequireState(target, EResourceState::kRenderTarget);
            native->NativeCmdList()->OMSetRenderTargets(1u, &rtv_handle, FALSE, nullptr);
            constexpr float kBlack[4]{0.f, 0.f, 0.f, 1.f};
            native->NativeCmdList()->ClearRenderTargetView(rtv_handle, kBlack, 0u, nullptr);
            std::exception_ptr failure;
            std::thread recording([&]
            {
                try
                {
                    GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
                    if (index == 2u)
                        ring_entered.store(true, std::memory_order_release);
                    renderer.Render(commands[index].get(), payloads[index]);
                    if (index == 2u)
                    {
                        completed_on_wrap.store(context.GetFenceValueGPU(), std::memory_order_release);
                        ring_returned.store(true, std::memory_order_release);
                    }
                }
                catch (...)
                {
                    failure = std::current_exception();
                }
            });
            recording.join();
            if (failure)
                std::rethrow_exception(failure);
            RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 3u - index,
                        "Native recording completed an ImGui snapshot before actual submission");
            stage("recorded", index, ImGuiBackendOutstandingSnapshotCount(backend_owner));
            if (index == 0u)
            {
                bool duplicate_rejected = false;
                try
                {
                    renderer.Render(commands[index].get(), payloads[index]);
                }
                catch (const std::logic_error &)
                {
                    duplicate_rejected = true;
                }
                RequirePool(duplicate_rejected, "The same ImGui payload was recorded twice");
            }
            native->RequireState(target, EResourceState::kCopySource);
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = target.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.pResource = readbacks[index].Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            native->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
            callback_fences[index] = MakeRef<std::atomic<u64>>(0u);
            native->AddPostSubmitCallback([fence = callback_fences[index]](u64 actual_fence)
            {
                fence->store(actual_fence, std::memory_order_release);
            });
        };
        const auto submit_payload = [&](u32 index)
        {
            stage("submit_begin", index);
            const u64 submitted = context.ExecuteRHICommandBuffers({commands[index].get()});
            const u64 actual = callback_fences[index]->load(std::memory_order_acquire);
            RequirePool(actual != 0u && actual != ~u64(0) && actual == submitted, "ImGui payload did not publish its actual native fence");
            RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 2u - index,
                        "Actual ImGui submission did not close exactly its captured snapshot");
            RHICommandBufferPool::Release(commands[index]);
            commands[index].reset();
            stage("submitted", index, actual);
            return actual;
        };
        std::array<u64, 3u> submitted{};
        bool wrap_wait_observed = false;
        GPUVisibleDescriptorAllocator::ValidationStatistics pending;
        {
            QueueGate gate(device, native_context.GetValidationQueue());
            record_payload(0u);
            submitted[0] = submit_payload(0u);
            record_payload(1u);
            submitted[1] = submit_payload(1u);
            allocator.CollectCompleted();
            pending = allocator.ReadValidationStatistics();
            RequirePool(!gate.Expired() && context.GetFenceValueGPU() < submitted[0] && pending._ring_used >= sealed._ring_used,
                        "A gated native submission released a transferred ImGui descriptor before its actual GPU fence");
            stage("gpu_pending", 0u, pending._ring_used);
            std::atomic<bool> observed{false};
            std::jthread release_gate([&](std::stop_token stop)
            {
                while (!ring_entered.load(std::memory_order_acquire) && !stop.stop_requested())
                    std::this_thread::yield();
                if (stop.stop_requested())
                    return;
                // Time only creates an observation window. Actual fence state and three independent pixel readbacks decide correctness.
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
                observed.store(!ring_returned.load(std::memory_order_acquire) && context.GetFenceValueGPU() < submitted[0],
                               std::memory_order_release);
                gate.Release();
            });
            record_payload(2u);
            release_gate.join();
            wrap_wait_observed = observed.load(std::memory_order_acquire);
            RequirePool(wrap_wait_observed && completed_on_wrap.load(std::memory_order_acquire) >= submitted[0] && !gate.Expired(),
                        "ImGui upload-ring wrap overwrote the first in-flight payload or failed to wait for its actual fence");
            stage("ring_wrap_verified", 2u, completed_on_wrap.load(std::memory_order_acquire));
            submitted[2] = submit_payload(2u);
        }
        RequirePool(submitted[0] < submitted[1] && submitted[1] < submitted[2], "ImGui payload native fences are not ordered");
        context.WaitForFence(submitted[2]);
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        allocator.CollectCompleted();
        const auto completed = allocator.ReadValidationStatistics();
        RequirePool(completed._ring_used == baseline._ring_used && completed._recording_owners == baseline._recording_owners,
                    "Completed ImGui payloads leaked descriptor ring reservations or recording tokens");
        stage("ring_collected", 0u, completed._ring_used);
        u32 checked_pixels = 0u;
        for (u32 frame = 0u; frame < readbacks.size(); ++frame)
        {
            stage("pixel_begin", frame);
            u8 *mapped = nullptr;
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(readback_size)}, no_write{0u, 0u};
            RequirePool(SUCCEEDED(readbacks[frame]->Map(0u, &range, reinterpret_cast<void **>(&mapped))), "ImGui payload readback map failed");
            bool matches = true;
            for (u32 region = 0u; region < image_positions.size(); ++region)
            {
                for (u32 y = 2u; y < 14u; ++y)
                {
                    for (u32 x = 2u; x < 14u; ++x)
                    {
                        const u32 pixel_x = static_cast<u32>(image_positions[region].x) + x;
                        const u32 pixel_y = static_cast<u32>(image_positions[region].y) + y;
                        const u8 *pixel = mapped + footprint.Offset + pixel_y * footprint.Footprint.RowPitch +
                            pixel_x * (format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u : 4u);
                        for (u32 channel = 0u; channel < 4u; ++channel)
                        {
                            const bool one = channel == 3u || (region == frame && channel == frame);
                            if (format == DXGI_FORMAT_R16G16B16A16_FLOAT)
                                matches &= reinterpret_cast<const u16 *>(pixel)[channel] == (one ? 0x3C00u : 0u);
                            else
                                matches &= pixel[channel] == (one ? 255u : 0u);
                        }
                        ++checked_pixels;
                    }
                }
            }
            readbacks[frame]->Unmap(0u, &no_write);
            RequirePool(matches, "An older ImGui payload consumed later live draw data or a replaced/freed descriptor");
            stage("pixel_verified", frame, checked_pixels);
        }
        RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 0u,
                    "Submitted ImGui payload references incorrectly kept the device-mutation guard active");
        const auto make_cancel_payload = [&]()
        {
            renderer.BeginFrame();
            ImGui_ImplDX12_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DisplaySize = ImVec2(64.f, 64.f);
            io.DisplayFramebufferScale = ImVec2(1.f, 1.f);
            io.DeltaTime = 1.f / 60.f;
            ImGui::NewFrame();
            auto *viewport = ImGui::GetMainViewport();
            ImGui::GetForegroundDrawList(viewport)->AddRectFilled(ImVec2(viewport->Pos.x + 8.f, viewport->Pos.y + 8.f),
                ImVec2(viewport->Pos.x + 24.f, viewport->Pos.y + 24.f), IM_COL32_WHITE);
            ImGui::Render();
            renderer.SealFrame();
            return renderer.TakeFramePayload();
        };
        stage("unrendered_capture_begin");
        auto unrendered = make_cancel_payload();
        RequirePool(unrendered != nullptr && ImGuiBackendOutstandingSnapshotCount(backend_owner) == 1u,
                    "An unrendered sealed payload did not guard device/font mutation");
        stage("unrendered_cancel_begin");
        unrendered.reset();
        RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 0u,
                    "Canceling an unrendered payload leaked its outstanding snapshot count");
        stage("unrendered_canceled");
        auto worker_unrendered = make_cancel_payload();
        RequirePool(worker_unrendered != nullptr && worker_unrendered.use_count() == 1u &&
                    ImGuiBackendOutstandingSnapshotCount(backend_owner) == 1u,
                    "Worker payload cancellation fixture must transfer the final unrendered owner");
        bool worker_destructor_debug_checked = false;
#if !defined(IMGUI_DISABLE_DEBUG_TOOLS)
        auto *debug_context = ImGui::GetCurrentContext();
        const int debug_alloc_before = debug_context->DebugAllocInfo.TotalAllocCount;
        const int debug_free_before = debug_context->DebugAllocInfo.TotalFreeCount;
#endif
        stage("worker_cancel_begin");
        std::thread cancel_on_worker([payload = std::move(worker_unrendered)]() mutable { payload.reset(); });
        // Main performs no ImGui preparation/input/cleanup while the final payload reference is destroyed elsewhere.
        cancel_on_worker.join();
        RequirePool(!worker_unrendered && ImGuiBackendOutstandingSnapshotCount(backend_owner) == 0u,
                    "Worker destruction of an unrendered payload did not cancel exactly its outstanding snapshot");
#if !defined(IMGUI_DISABLE_DEBUG_TOOLS)
        RequirePool(debug_context->DebugAllocInfo.TotalAllocCount == debug_alloc_before &&
                    debug_context->DebugAllocInfo.TotalFreeCount == debug_free_before,
                    "Worker payload destruction invoked ImGui allocation hooks and mutated Main context debug counters");
        worker_destructor_debug_checked = true;
#endif
        stage("worker_canceled", 0u, worker_destructor_debug_checked ? 1u : 0u);
        stage("recorded_cancel_capture_begin");
        auto canceled = make_cancel_payload();
        auto cancel_command = RHICommandBufferPool::Get("M3 ImGui recorded payload safe cancellation");
        struct ReleaseCancelCommand
        {
            Ref<RHICommandBuffer> &_command;
            ~ReleaseCancelCommand()
            {
                if (_command)
                {
                    RHICommandBufferPool::Release(_command);
                    _command.reset();
                }
            }
        } release_cancel_command{cancel_command};
        auto *cancel_native = static_cast<D3DCommandBuffer *>(cancel_command.get());
        cancel_native->RequireState(target, EResourceState::kRenderTarget);
        cancel_native->NativeCmdList()->OMSetRenderTargets(1u, &rtv_handle, FALSE, nullptr);
        renderer.Render(cancel_command.get(), canceled);
        RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 1u,
                    "An unsubmitted native ImGui recording stopped guarding device/font mutation");
        stage("native_cancel_begin");
        RHICommandBufferPool::Release(cancel_command);
        cancel_command.reset();
        RequirePool(canceled != nullptr && ImGuiBackendOutstandingSnapshotCount(backend_owner) == 0u,
                    "Safe native cancellation failed to close the snapshot while its consumed payload remained referenced");
        stage("native_canceled");
        canceled.reset();
        stage("consumed_payload_released");
        stage("legal_rebuild_begin");
        ImGui_ImplDX12_InvalidateDeviceObjects();
        RequirePool(ImGui_ImplDX12_CreateDeviceObjects(), "Legal device/font rebuilding failed after both safe cancellation routes");
        RequirePool(ImGuiBackendOutstandingSnapshotCount(backend_owner) == 0u,
                    "Legal device/font rebuilding created an unowned captured snapshot");
        stage("legal_rebuild_complete");
        stage("payload_release_begin");
        payloads = {};
        stage("payloads_released");
        context.EndFrame();
        context.WaitForGpu();
        stage("complete");
        std::ofstream trace(directory / "imgui-frame-payloads.csv");
        trace << "payload,frame_id,lists,vertices,indices,texture_handle,actual_fence\n";
        for (u32 index = 0u; index < payloads.size(); ++index)
            trace << infos[index]._payload_id << ',' << infos[index]._frame_id << ',' << infos[index]._draw_lists << ','
                << infos[index]._vertices << ',' << infos[index]._indices << ',' << texture_handles[index] << ',' << submitted[index] << '\n';
        std::ofstream(directory / "imgui-frame-payload-summary.json")
            << "{\"status\":\"PASS\",\"payloads\":3,\"pixels_checked\":" << checked_pixels << ",\"format\":" << static_cast<u32>(format)
            << ",\"wrap_wait_observed\":" << wrap_wait_observed << ",\"wrap_completed\":" << completed_on_wrap.load()
            << ",\"ring_baseline\":" << baseline._ring_used << ",\"ring_sealed\":" << sealed._ring_used
            << ",\"ring_pending\":" << pending._ring_used << ",\"ring_completed\":" << completed._ring_used
            << ",\"owners_completed\":" << completed._recording_owners << ",\"standalone_payloads\":true"
            << ",\"mutation_rejections\":2,\"unrendered_cancel\":true,\"recorded_cancel\":true,\"rebuild_after_cancel\":true"
            << ",\"worker_payload_cancel\":true,\"worker_destructor_debug_checked\":" << worker_destructor_debug_checked << "}\n";
#else
        throw std::runtime_error("IMGUI-FRAME-PAYLOAD requires a Debug build with the native ImGui backend");
#endif
    }
}
