#pragma once
#include <d3dx12.h>
#include "Render/GraphicsContext.h"
#include "RhiSubmissionStress.h"

namespace Ailu::Tests
{
    // No QueueState tracker, retirement observer or RHI command pool in this control.
    inline void RunNativeStateControl(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace RHI::DX12;
        auto &context = Render::GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        context.WaitForGpu();
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> command;
        ComPtr<ID3D12Fence> fence;
        RequirePool(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
            SUCCEEDED(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&command))) &&
            SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))), "Native churn setup");
        std::ofstream csv(directory / "native-control.csv");
        csv << "created,closed,submitted,completed,device_removed\n";
        u64 submitted = 0u;
        for (u32 created = 0u; created < 100000u;)
        {
            Vector<D3DResource> resources;
            for (u32 index = 0u; index < std::min(16u, 100000u - created); ++index)
            {
                resources.push_back(CreateBaselineResource(device, 0x800000u + created + index, true));
                D3D12_RESOURCE_BARRIER barriers[] = {
                    CD3DX12_RESOURCE_BARRIER::Transition(resources.back().Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST),
                    CD3DX12_RESOURCE_BARRIER::Transition(resources.back().Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE)};
                command->ResourceBarrier(1u, &barriers[0]);
                command->ResourceBarrier(1u, &barriers[1]);
            }
            created += static_cast<u32>(resources.size());
            const auto closed = command->Close();
            csv << created << ',' << static_cast<u32>(closed) << ',' << submitted << ',' << fence->GetCompletedValue() << ','
                << static_cast<u32>(device->GetDeviceRemovedReason()) << std::endl;
            RequirePool(SUCCEEDED(closed), "Native churn close");
            ID3D12CommandList *lists[] = {command.Get()};
            native_context.GetValidationQueue()->ExecuteCommandLists(1u, lists);
            RequirePool(SUCCEEDED(native_context.GetValidationQueue()->Signal(fence.Get(), ++submitted)), "Native churn signal");
            HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            RequirePool(event != nullptr && SUCCEEDED(fence->SetEventOnCompletion(submitted, event)), "Native churn wait setup");
            const auto wait = WaitForSingleObject(event, 10000u);
            CloseHandle(event);
            RequirePool(wait == WAIT_OBJECT_0 && SUCCEEDED(device->GetDeviceRemovedReason()), "Native churn completion");
            resources.clear();
            RequirePool(SUCCEEDED(allocator->Reset()) && SUCCEEDED(command->Reset(allocator.Get(), nullptr)), "Native churn reset");
        }
        RequirePool(SUCCEEDED(command->Close()), "Native churn final close");
#endif
    }

    inline void RunStateLifetime(u32 max_churn, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = Render::GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        RequirePool(max_churn == 10000u || max_churn == 100000u, "LIFE requires 10000 or 100000 churn resources");
        const auto collect = [&]
        {
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            native_context.CollectRetiredResourceStates();
        };
        context.WaitForGpu();
        collect();
        native_context.EnableValidationStatistics(true);
        const u64 resident = native_context.ReadValidationStatistics()._state_entries;
        std::ofstream checks(directory / "lifetime.csv"), churn(directory / "lifetime-churn.csv");
        checks << "test,passed\n";
        churn << "created,active,state_entries,resident,retired,pending,submitted,completed\n";
        const auto check = [&](const char *name, bool valid)
        {
            checks << name << ',' << valid << std::endl;
            RequirePool(valid, name);
        };
        u32 created = 0u;
        for (const u32 milestone : {1000u, 10000u, 100000u})
        {
            if (milestone > max_churn) break;
            while (created < milestone)
            {
                Vector<D3DResource> resources;
                auto recording = RHICommandBufferPool::Get("LIFE-01 fixed live set");
                auto *native = static_cast<D3DCommandBuffer *>(recording.get());
                const u32 count = std::min(16u, milestone - created);
                for (u32 index = 0u; index < count; ++index)
                {
                    resources.push_back(CreateBaselineResource(device, 0x200000u + created + index, true));
                    native->RequireState(resources.back(), EResourceState::kCopyDest);
                    native->RequireState(resources.back(), EResourceState::kAllShaderResource);
                }
                context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
                RHICommandBufferPool::Release(recording);
                resources.clear();
                collect();
                created += count;
            }
            context.WaitForGpu();
            collect();
            const auto stats = native_context.ReadValidationStatistics();
            churn << created << ",0," << stats._state_entries << ',' << resident << ',' << stats._retired_state_count << ','
                  << stats._pending_retire_count << ',' << context.GetFenceValueCPU() << ',' << context.GetFenceValueGPU() << std::endl;
            check("LIFE-01", stats._state_entries == resident && stats._pending_retire_count == 0u && stats._retired_state_count >= created);
        }
        {
            D3DQueueResourceStateTracker queue;
            auto resource = CreateBaselineResource(device, 0x400010u);
            const auto id = resource._state_id;
            auto invalid = resource;
            invalid._state_id = {};
            bool rejected = false;
            try { queue.SetExternalState(invalid, EResourceState::kCommon); }
            catch (const std::logic_error &) { rejected = true; }
            check("LIFE-invalid-id", rejected && queue.States().empty());
            invalid.Reset();
            queue.SetExternalState(resource, EResourceState::kCommon);
            resource.Reset();
            queue.CollectRetiredStates(9u, 10u);
            check("LIFE-collect-pending", queue.States().contains(id) && queue.PendingRetireCount() == 1u);
            queue.CollectRetiredStates(10u, 11u);
            check("LIFE-collect-fence", queue.States().empty() && queue.PendingRetireCount() == 0u && queue.RetiredStateCount() == 1u);
        }
        {
            auto resource = CreateBaselineResource(device, 0x400011u);
            { D3DQueueResourceStateTracker queue; queue.SetExternalState(resource, EResourceState::kCommon); }
            resource.Reset(); // Native notification after its tracker is gone must not access the destroyed owner.
            check("LIFE-late-notification", true);
        }
        {
            auto resource = CreateBaselineResource(device, 0x400000u, true);
            const auto id = resource._state_id;
            auto first = RHICommandBufferPool::Get("LIFE-02 first"), delayed = RHICommandBufferPool::Get("LIFE-02 delayed");
            auto *a = static_cast<D3DCommandBuffer *>(first.get()), *b = static_cast<D3DCommandBuffer *>(delayed.get());
            a->RequireState(resource, EResourceState::kCopyDest);
            b->RequireState(resource, EResourceState::kAllShaderResource);
            b->RequireState(resource, EResourceState::kCopySource);
            context.WaitForFence(context.ExecuteRHICommandBuffers({first.get()}));
            RHICommandBufferPool::Release(first);
            resource.Reset();
            collect();
            check("LIFE-02-recording", native_context.ValidationHasResourceState(id));
            {
                QueueGate gate(device, native_context.GetValidationQueue());
                const u64 submitted = context.ExecuteRHICommandBuffers({delayed.get()});
                RHICommandBufferPool::Release(delayed);
                collect();
                check("LIFE-02-inflight", context.GetFenceValueGPU() < submitted && native_context.ValidationHasResourceState(id));
                gate.Release();
                context.WaitForFence(submitted);
                check("LIFE-02-gate", !gate.Expired());
            }
            collect();
            check("LIFE-02-retired", !native_context.ValidationHasResourceState(id));
        }
        {
            auto resource = CreateBaselineResource(device, 0x400012u);
            const auto id = resource._state_id;
            native_context.SetExternalState(resource, EResourceState::kCommon);
            auto canceled = RHICommandBufferPool::Get("LIFE-02 canceled recording");
            static_cast<D3DCommandBuffer *>(canceled.get())->RequireState(resource, EResourceState::kCopyDest);
            resource.Reset();
            collect();
            check("LIFE-02-before-cancel", native_context.ValidationHasResourceState(id));
            RHICommandBufferPool::Release(canceled);
            collect();
            check("LIFE-02-canceled", !native_context.ValidationHasResourceState(id));
        }
        {
            auto resource = CreateBaselineResource(device, 0x400001u);
            const auto old_id = resource._state_id;
            auto old_native = resource._resource;
            native_context.SetExternalState(resource, EResourceState::kCommon);
            resource = CreateBaselineResource(device, 0x400002u);
            const auto new_id = resource._state_id;
            native_context.SetExternalState(resource, EResourceState::kCommon);
            collect();
            check("LIFE-03-held", old_id != new_id && native_context.ValidationHasResourceState(old_id) && native_context.ValidationHasResourceState(new_id));
            old_native.Reset();
            collect();
            check("LIFE-03-replaced", !native_context.ValidationHasResourceState(old_id) && native_context.ValidationHasResourceState(new_id));
            // Rewrapping the same still-live native pointer has a new exact identity; old callbacks cannot erase it.
            D3DResource rewrapped(resource.Get());
            const auto rewrapped_id = rewrapped._state_id;
            native_context.SetExternalState(rewrapped, EResourceState::kCommon);
            resource.Reset();
            collect();
            check("LIFE-03-rewrap", rewrapped_id != new_id && native_context.ValidationHasResourceState(new_id) &&
                native_context.ValidationHasResourceState(rewrapped_id));
            rewrapped.Reset();
            collect();
            check("LIFE-03-final", !native_context.ValidationHasResourceState(new_id) && !native_context.ValidationHasResourceState(rewrapped_id));
        }
        {
            // An external COPY queue keeps only the raw COM resource, without any D3DResource wrapper.
            auto resource = CreateBaselineResource(device, 0x400003u);
            const auto id = resource._state_id;
            native_context.SetExternalState(resource, EResourceState::kCommon);
            auto external_resource = resource._resource;
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD), readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            FillUpload(upload.Get(), 91u);
            ComPtr<ID3D12CommandQueue> queue;
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> commands;
            ComPtr<ID3D12Fence> completion;
            D3D12_COMMAND_QUEUE_DESC desc{};
            desc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
            RequirePool(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))) &&
                SUCCEEDED(device->CreateCommandAllocator(desc.Type, IID_PPV_ARGS(&allocator))) &&
                SUCCEEDED(device->CreateCommandList(0u, desc.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&commands))) &&
                SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&completion))), "LIFE-05 external setup");
            commands->CopyBufferRegion(external_resource.Get(), 0u, upload.Get(), 0u, 256u);
            const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(external_resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
            commands->ResourceBarrier(1u, &barrier);
            commands->CopyBufferRegion(readback.Get(), 0u, external_resource.Get(), 0u, 256u);
            RequirePool(SUCCEEDED(commands->Close()), "LIFE-05 external close");
            {
                QueueGate gate(device, queue.Get());
                ID3D12CommandList *lists[] = {commands.Get()};
                queue->ExecuteCommandLists(1u, lists);
                RequirePool(SUCCEEDED(queue->Signal(completion.Get(), 1u)), "LIFE-05 external signal");
                resource.Reset();
                context.WaitForGpu();
                collect();
                check("LIFE-05-external-pending", completion->GetCompletedValue() == 0u && native_context.ValidationHasResourceState(id));
                gate.Release();
                HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                RequirePool(event != nullptr && SUCCEEDED(completion->SetEventOnCompletion(1u, event)), "LIFE-05 external wait");
                const auto wait = WaitForSingleObject(event, 10000u);
                CloseHandle(event);
                RequirePool(wait == WAIT_OBJECT_0 && !gate.Expired(), "LIFE-05 external completion");
            }
            CheckReadback(readback.Get(), 91u);
            commands.Reset();
            external_resource.Reset();
            collect();
            check("LIFE-05-external-retired", !native_context.ValidationHasResourceState(id));
        }
        RunAsyncResize(4u, directory);
        collect();
        check("LIFE-04", true); // RunAsyncResize checks real ResizeBuffers, pending Fence and every old-buffer pixel.
        native_context.EnableValidationStatistics(false);
#endif
    }
}
