#pragma once

#include <thread>
#include "Framework/Common/ThreadName.h"
#include <fstream>
#include "RhiBaselineValidation.h"
#include <algorithm>
#include <barrier>

namespace Ailu::Tests
{
    inline void RunStateChurn(bool submit_benchmark, u32 iterations, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        RequirePool(iterations == 1000u || iterations == 10000u, "Churn baseline requires --iterations 1000 or 10000");
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        if (submit_benchmark)
        {
            std::barrier start(8);
            std::atomic<u32> failures{0u};
            Vector<std::thread> workers;
            for (u32 worker = 0u; worker < 8u; ++worker)
                workers.emplace_back(
                        [&, worker]
                        {
                            start.arrive_and_wait();
                            for (u32 sample = 0u; sample < 10000u; ++sample)
                            {
                                (void) GetThreadName();
                                const String name = std::format("BaselineLookup_{}_{}", worker, sample % 2u);
                                SetThreadName(name);
                                if (GetThreadName() != name) ++failures;
                            }
                        });
            for (auto &worker: workers) worker.join();
            std::ofstream(directory / "thread-name-lookup.json") << "{\"workers\":8,\"lookups\":160000,\"failures\":" << failures.load() << "}\n";
            RequirePool(failures.load() == 0u, "Concurrent thread name lookup failed");
        }
        native_context.EnableValidationStatistics(true);
        std::ofstream csv(directory / "churn.csv"), timing(directory / "submit-samples.csv");
        csv << "created,active_resources,state_entries,peak_entries,submits,touches,resolve_cpu_ms,submit_cpu_ms\n";
        timing << "history_resources,sample,touched,queue_entries,submit_cpu_ms,resolve_cpu_ms,submitted,completed,unique_touched,new_states,retired,pending\n";
        u32 created = 0u;
        for (const u32 milestone: {1000u, 10000u})
        {
            if (milestone > iterations) break;
            while (created < milestone)
            {
                const u32 active = std::min(16u, milestone - created);
                Vector<D3DResource> resources;
                auto commands = RHICommandBufferPool::Get("BASE-06 resource churn");
                auto *native = static_cast<D3DCommandBuffer *>(commands.get());
                for (u32 index = 0u; index < active; ++index)
                {
                    resources.push_back(CreateBaselineResource(device, 0x10000u + created + index, true));
                    native->RequireState(resources.back(), EResourceState::kCopyDest);
                    native->RequireState(resources.back(), EResourceState::kAllShaderResource);
                }
                const u64 submitted = context.ExecuteRHICommandBuffers({commands.get()});
                context.WaitForFence(submitted);
                RHICommandBufferPool::Release(commands);
                RHICommandBufferPool::ReleaseCompletedTrackedResources();
                created += active;
                const auto stats = native_context.ReadValidationStatistics();
                RequirePool(resources.size() <= 16u && stats._resource_list_touches >= created, "Churn active-resource/touched observation mismatch");
                csv << created << ',' << resources.size() << ',' << stats._state_entries << ',' << stats._peak_state_entries << ',' << stats._submits << ','
                    << stats._resource_list_touches << ',' << stats._resolve_cpu_ms << ',' << stats._submit_cpu_ms << '\n';
                resources.clear();
            }
            if (submit_benchmark)
            {
                Vector<D3DResource> hot;
                for (u32 index = 0u; index < 4u; ++index) hot.push_back(CreateBaselineResource(device, 0x100000u + milestone + index, true));
                for (u32 touched: {1u, 4u})
                    for (u32 sample = 0u; sample < 110u; ++sample)
                    {
                        auto commands = RHICommandBufferPool::Get("BASE-07 fixed touched resources");
                        auto *native = static_cast<D3DCommandBuffer *>(commands.get());
                        for (u32 index = 0u; index < touched; ++index)
                        {
                            native->RequireState(hot[index], EResourceState::kCopyDest);
                            native->RequireState(hot[index], EResourceState::kAllShaderResource);
                        }
                        const auto before = native_context.ReadValidationStatistics();
                        const u64 submitted = context.ExecuteRHICommandBuffers({commands.get()});
                        const auto after = native_context.ReadValidationStatistics();
                        context.WaitForFence(submitted);
                        RequirePool(after._resource_list_touches - before._resource_list_touches == touched, "Submit touched count mismatch");
                        RequirePool(after._touched_states - before._touched_states == touched, "Submit unique touched count mismatch");
                        if (sample >= 10u)
                            timing << milestone << ',' << sample - 10u << ',' << touched << ',' << after._state_entries << ','
                                   << after._submit_cpu_ms - before._submit_cpu_ms << ',' << after._resolve_cpu_ms - before._resolve_cpu_ms << ',' << submitted
                                   << ',' << context.GetFenceValueGPU() << ',' << after._touched_states - before._touched_states << ','
                                   << after._new_state_entries - before._new_state_entries << ',' << after._retired_state_count << ','
                                   << after._pending_retire_count << '\n';
                        RHICommandBufferPool::Release(commands);
                    }
                RHICommandBufferPool::ReleaseCompletedTrackedResources();
            }
        }
        native_context.EnableValidationStatistics(false);
#endif
    }

    inline Microsoft::WRL::ComPtr<ID3D12Resource> CreateReadbackBuffer(ID3D12Device *device, u64 size)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1u;
        desc.SampleDesc.Count = 1u;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                              IID_PPV_ARGS(&resource))),
                    "Readback resource allocation failed");
        return resource;
    }

    inline void RunAsyncResize(u32 iterations, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        auto *window = Application::Get().GetWindowPtr();
        std::ofstream csv(directory / "async-resize.csv");
        csv << "iteration,old_width,old_height,new_width,new_height,submitted,blocked_completed,completed,pixels_checked\n";
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            auto *backbuffer = RenderTexture::WindowBackBuffer(window);
            RequirePool(backbuffer != nullptr, "Missing window backbuffer");
            auto clear = CommandBufferPool::Get("BASE-08 clear source");
            clear->SetRenderTarget(backbuffer);
            clear->ClearRenderTarget(Color(.25f, .5f, .75f, 1.f));
            context.ExecuteCommandBufferSync(clear);
            CommandBufferPool::Release(clear);
            context.WaitForGpu();
            auto *source = backbuffer->NativeResource().As<ID3D12Resource>();
            const auto source_desc = source->GetDesc();
            RequirePool(source_desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT, "BASE-08 expected current HDR swapchain format");
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            u32 rows = 0u;
            u64 row_bytes = 0u, total_bytes = 0u;
            device->GetCopyableFootprints(&source_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &total_bytes);
            auto readback = CreateReadbackBuffer(device, total_bytes);
            auto copy = CommandBufferPool::Get("BASE-08 pending readback");
            copy->RequireState(backbuffer, EResourceState::kCopySource);
            copy->RecordNativeCallback(
                    [source, readback, footprint](RHICommandBuffer *rhi)
                    {
                        D3D12_TEXTURE_COPY_LOCATION from{}, to{};
                        from.pResource = source;
                        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        to.pResource = readback.Get();
                        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                        to.PlacedFootprint = footprint;
                        static_cast<D3DCommandBuffer *>(rhi)->NativeCmdList()->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
                    });
            const u32 width = iteration % 2u ? 127u : 63u, height = iteration % 2u ? 65u : 33u;
            u64 submitted = 0u, blocked = 0u;
            {
                QueueGate gate(device, native_context.GetValidationQueue());
                context.ExecuteCommandBufferSync(copy);
                CommandBufferPool::Release(copy);
                submitted = context.GetFenceValueCPU();
                blocked = context.GetFenceValueGPU();
                RequirePool(blocked < submitted, "Readback was not pending when resize was requested");
                context.ResizeSwapChain(window->GetNativeWindowPtr(), width, height);
                // Release only after the resize request has been enqueued; ApplyPending must still retire the command's old backbuffer references.
                gate.Release();
                context.ApplyPendingSwapChainResizes();
                RequirePool(!gate.Expired() && context.GetFenceValueGPU() >= submitted, "Resize did not wait for pending readback");
            }
            backbuffer = RenderTexture::WindowBackBuffer(window);
            RequirePool(backbuffer && backbuffer->Width() == width && backbuffer->Height() == height, "Async resize dimensions mismatch");
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(total_bytes)}, no_write{0u, 0u};
            u8 *data = nullptr;
            RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&data))), "Async readback map failed");
            bool correct = true;
            for (u32 y = 0u; y < source_desc.Height; ++y)
            {
                const auto *pixels = reinterpret_cast<const u16 *>(data + footprint.Offset + y * footprint.Footprint.RowPitch);
                for (u32 x = 0u; x < source_desc.Width; ++x)
                    correct &= pixels[x * 4u] == 0x3400u && pixels[x * 4u + 1u] == 0x3800u && pixels[x * 4u + 2u] == 0x3A00u && pixels[x * 4u + 3u] == 0x3C00u;
            }
            readback->Unmap(0u, &no_write);
            RequirePool(correct, "Readback content changed across swapchain resize");
            csv << iteration << ',' << source_desc.Width << ',' << source_desc.Height << ',' << width << ',' << height << ',' << submitted << ',' << blocked
                << ',' << context.GetFenceValueGPU() << ',' << source_desc.Width * source_desc.Height << '\n';
        }
#endif
    }
}// namespace Ailu::Tests
