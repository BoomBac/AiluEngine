#pragma once
#include "RHI/DX12/D3DQueueResourceStateTracker.h"
#include "RhiFramePoolValidation.h"
#include <array>
#include <map>
#include <string>

namespace Ailu::Tests
{
    struct BaselineExpectedFailure : std::runtime_error
    { using std::runtime_error::runtime_error; };

    inline bool EqualQueueStates(const RHI::DX12::D3DQueueResourceStateTracker::StateMap &a,
                                 const RHI::DX12::D3DQueueResourceStateTracker::StateMap &b)
    {
        if (a.size() != b.size()) return false;
        for (const auto &[id, state] : a)
        {
            const auto it = b.find(id);
            if (it == b.end() || state._state != it->second._state || state._subresource_states != it->second._subresource_states) return false;
        }
        return true;
    }

    inline bool EqualQueueBarriers(const Vector<D3D12_RESOURCE_BARRIER> &a, const Vector<D3D12_RESOURCE_BARRIER> &b)
    {
        if (a.size() != b.size()) return false;
        for (size_t index = 0u; index < a.size(); ++index)
        {
            const auto &left = a[index], &right = b[index];
            if (left.Type != right.Type || left.Flags != right.Flags) return false;
            if (left.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION)
            {
                if (left.Transition.pResource != right.Transition.pResource || left.Transition.Subresource != right.Transition.Subresource ||
                    left.Transition.StateBefore != right.Transition.StateBefore || left.Transition.StateAfter != right.Transition.StateAfter) return false;
            }
            else if (left.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV)
            { if (left.UAV.pResource != right.UAV.pResource) return false; }
            else if (left.Aliasing.pResourceBefore != right.Aliasing.pResourceBefore || left.Aliasing.pResourceAfter != right.Aliasing.pResourceAfter)
                return false;
        }
        return true;
    }

    inline RHI::DX12::D3DResource CreateBaselineResource(ID3D12Device *device, u32 id, bool texture = false,
                                                         D3D12_RESOURCE_STATES initial = D3D12_RESOURCE_STATE_COMMON)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = texture ? D3D12_RESOURCE_DIMENSION_TEXTURE2D : D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = texture ? 2u : 256u;
        desc.Height = texture ? 2u : 1u;
        desc.DepthOrArraySize = texture ? 2u : 1u;
        desc.MipLevels = texture ? 2u : 1u;
        desc.Format = texture ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1u;
        desc.Layout = texture ? D3D12_TEXTURE_LAYOUT_UNKNOWN : D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, initial, nullptr, IID_PPV_ARGS(&resource))),
                    "Baseline resource creation failed");
        RHI::DX12::D3DResource wrapped(resource, texture ? 4u : 1u);
        // Fixture-owned native resources use a disjoint identity range from Engine-created resources.
        wrapped._state_id = {0xF0000000u + id, 1u};
        return wrapped;
    }

    inline void FillUpload(ID3D12Resource *upload, u32 seed)
    {
        const D3D12_RANGE range{0u, 0u};
        u32 *words = nullptr;
        RequirePool(SUCCEEDED(upload->Map(0u, &range, reinterpret_cast<void **>(&words))), "Upload map failed");
        for (u32 index = 0u; index < 64u; ++index) words[index] = seed + index;
        upload->Unmap(0u, nullptr);
    }

    inline void CheckReadback(ID3D12Resource *readback, u32 seed)
    {
        const D3D12_RANGE range{0u, 256u}, no_write{0u, 0u};
        u32 *words = nullptr;
        RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&words))), "Readback map failed");
        bool valid = true;
        for (u32 index = 0u; index < 64u; ++index) valid &= words[index] == seed + index;
        readback->Unmap(0u, &no_write);
        RequirePool(valid, "GPU data differed from independent CPU payload");
    }

    inline void RunSubmissionBaseline(u32 seed, u32 iterations, const std::filesystem::path &directory)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        auto buffer = CreateBaselineResource(device, 1u);
        auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        std::ofstream csv(directory / "submission.csv");
        csv << "iteration,split,first_fence,last_fence,completed,words_checked\n";
        u64 previous = context.GetFenceValueCPU();
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
            for (u32 split = 0u; split < 2u; ++split)
            {
                FillUpload(upload.Get(), seed + iteration);
                auto first = RHICommandBufferPool::Get("BASE-01 producer"), second = RHICommandBufferPool::Get("BASE-01 consumer");
                auto *a = static_cast<D3DCommandBuffer *>(first.get()), *b = static_cast<D3DCommandBuffer *>(second.get());
                // Finish recording B before A; submission order alone defines execution order.
                b->RequireState(buffer, EResourceState::kAllShaderResource);
                b->RequireState(buffer, EResourceState::kCopySource);
                b->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, buffer.Get(), 0u, 256u);
                a->RequireState(buffer, EResourceState::kCopyDest);
                a->NativeCmdList()->CopyBufferRegion(buffer.Get(), 0u, upload.Get(), 0u, 256u);
                const u64 first_fence = split ? context.ExecuteRHICommandBuffers({first.get()}) : 0u;
                const u64 last_fence = context.ExecuteRHICommandBuffers(split ? Vector<RHICommandBuffer *>{second.get()}
                                                                              : Vector<RHICommandBuffer *>{first.get(), second.get()});
                RequirePool(last_fence > previous && (!split || (first_fence > previous && last_fence > first_fence)), "Fence was not monotonic");
                context.WaitForFence(last_fence);
                CheckReadback(readback.Get(), seed + iteration);
                csv << iteration << ',' << split << ',' << first_fence << ',' << last_fence << ',' << context.GetFenceValueGPU() << ",64\n";
                previous = last_fence;
                RHICommandBufferPool::Release(first);
                RHICommandBufferPool::Release(second);
            }
#if defined(_DEBUG)
        // A real COPY queue consumes DIRECT output via explicit queue Fence waits, then hands completion back to DIRECT.
        auto producer = RHICommandBufferPool::Get("BASE-01 cross-queue producer");
        auto *producer_native = static_cast<D3DCommandBuffer *>(producer.get());
        FillUpload(upload.Get(), seed + 999u);
        producer_native->RequireState(buffer, EResourceState::kCopyDest);
        producer_native->NativeCmdList()->CopyBufferRegion(buffer.Get(), 0u, upload.Get(), 0u, 256u);
        producer_native->RequireState(buffer, EResourceState::kCommon);
        const u64 ready = context.ExecuteRHICommandBuffers({producer.get()});
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> copy_queue;
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> copy_allocator;
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> copy_list;
        Microsoft::WRL::ComPtr<ID3D12Fence> copy_fence;
        RequirePool(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&copy_queue))) &&
                            SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&copy_allocator))) &&
                            SUCCEEDED(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_COPY, copy_allocator.Get(), nullptr, IID_PPV_ARGS(&copy_list))) &&
                            SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&copy_fence))),
                    "Cross-queue fixture creation failed");
        copy_list->CopyBufferRegion(readback.Get(), 0u, buffer.Get(), 0u, 256u);
        RequirePool(SUCCEEDED(copy_list->Close()), "Copy list close failed");
        auto &native_context = static_cast<D3DContext &>(context);
        RequirePool(SUCCEEDED(copy_queue->Wait(native_context.SubmissionFence(), ready)), "Copy queue wait failed");
        ID3D12CommandList *copy_lists[] = {copy_list.Get()};
        copy_queue->ExecuteCommandLists(1u, copy_lists);
        RequirePool(SUCCEEDED(copy_queue->Signal(copy_fence.Get(), 1u)) && SUCCEEDED(native_context.GetValidationQueue()->Wait(copy_fence.Get(), 1u)),
                    "Cross-queue completion handoff failed");
        auto completion = RHICommandBufferPool::Get("BASE-01 cross-queue completion");
        const u64 completed = context.ExecuteRHICommandBuffers({completion.get()});
        context.WaitForFence(completed);
        RequirePool(copy_fence->GetCompletedValue() >= 1u && completed > ready, "Cross-queue Fence ordering failed");
        CheckReadback(readback.Get(), seed + 999u);
        csv << iterations << ",2," << ready << ',' << completed << ',' << context.GetFenceValueGPU() << ",64\n";
        RHICommandBufferPool::Release(producer);
        RHICommandBufferPool::Release(completion);
#endif
    }

    // A physical-state oracle independent of CommitFinalStates: replay only barriers actually emitted by the backend.
    inline bool ReplayBarriers(const Vector<D3D12_RESOURCE_BARRIER> &barriers, std::array<D3D12_RESOURCE_STATES, 4> &physical, u32 subresources,
                               std::ofstream &csv, u32 list, const char *phase)
    {
        bool valid = true;
        for (const auto &barrier: barriers)
        {
            if (barrier.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) continue;
            const auto &transition = barrier.Transition;
            const u32 begin = transition.Subresource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES ? 0u : transition.Subresource;
            const u32 end = transition.Subresource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES ? subresources : begin + 1u;
            RequirePool(end <= subresources, "Barrier subresource out of bounds");
            for (u32 subresource = begin; subresource < end; ++subresource)
            {
                const bool matches = physical[subresource] == transition.StateBefore;
                csv << list << ',' << phase << ',' << subresource << ',' << physical[subresource] << ',' << transition.StateBefore << ','
                    << transition.StateAfter << ',' << matches << '\n';
                valid &= matches;
                physical[subresource] = transition.StateAfter;
            }
        }
        return valid;
    }

    inline void RunStateBaseline(bool generic_read, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        RequirePool(EResourceState::kPresent != EResourceState::kCommon &&
                    D3DConvertUtils::FromALResState(EResourceState::kPresent) == D3D12_RESOURCE_STATE_COMMON, "Present/Common mapping changed");
        auto resource = CreateBaselineResource(device, generic_read ? 3u : 2u, !generic_read,
                                               generic_read ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON);
        D3DQueueResourceStateTracker queue;
        const auto initial = generic_read ? EResourceState::kGenericRead : EResourceState::kCommon;
        queue.SetExternalState(resource, initial);
        std::array<D3D12_RESOURCE_STATES, 4> physical;
        physical.fill(D3DConvertUtils::FromALResState(initial));
        std::ofstream csv(directory / "barriers.csv");
        csv << "list,phase,subresource,oracle_before,emitted_before,emitted_after,matches\n";
        bool valid = true;
        Vector<Ref<RHICommandBuffer>> lists;
        for (u32 list = 0u; list < (generic_read ? 3u : 2u); ++list)
        {
            auto commands = RHICommandBufferPool::Get("Baseline local states");
            auto boundary = RHICommandBufferPool::Get("Baseline queue states");
            auto *local = static_cast<D3DCommandBuffer *>(commands.get()), *prelude = static_cast<D3DCommandBuffer *>(boundary.get());
            local->CaptureValidationBarriers(true);
            prelude->CaptureValidationBarriers(true);
            if (generic_read)
            {
                if (list == 0u)
                {
                    local->RequireState(resource, EResourceState::kGenericRead);
                    local->RequireState(resource, EResourceState::kPixelShaderResource);
                    local->RequireState(resource, EResourceState::kUnorderedAccess);
                }
                else if (list == 1u)
                {
                    // Import an explicitly known physical GenericRead state; compatible PixelSRV must not narrow it.
                    queue.SetExternalState(resource, EResourceState::kGenericRead);
                    physical.fill(D3D12_RESOURCE_STATE_GENERIC_READ);
                    local->RequireState(resource, EResourceState::kPixelShaderResource);
                }
                else
                    local->RequireState(resource, EResourceState::kUnorderedAccess);
            }
            else if (list == 0u)
            {
                local->RequireState(resource, EResourceState::kCopyDest, 0u);
                local->RequireState(resource, EResourceState::kCopyDest, 2u);
                local->RequireState(resource, EResourceState::kAllShaderResource);
            }
            else
            {
                local->RequireState(resource, EResourceState::kCopyDest, 1u);
                local->RequireState(resource, EResourceState::kCopySource, 1u);
                local->RequireState(resource, EResourceState::kUnorderedAccess);
                commands->UavBarrier();
                local->RequireState(resource, EResourceState::kUnorderedAccess);
                local->RequireState(resource, EResourceState::kAllShaderResource);
                const auto uav_count = std::count_if(local->ValidationBarriers().begin(), local->ValidationBarriers().end(),
                                                     [](const D3D12_RESOURCE_BARRIER &barrier) { return barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV; });
                RequirePool(uav_count == 1u, "Explicit UAV write ordering barrier missing");
            }
            queue.ResolveInitialBarriers(*prelude, local->StateTracker());
            valid &= ReplayBarriers(prelude->ValidationBarriers(), physical, resource._subresource_count, csv, list, "queue");
            valid &= ReplayBarriers(local->ValidationBarriers(), physical, resource._subresource_count, csv, list, "local");
            queue.CommitFinalStates(local->StateTracker());
            for (u32 subresource = 0u; subresource < resource._subresource_count; ++subresource)
            {
                const auto committed = D3DConvertUtils::FromALResState(GetSubresourceState(queue.States().at(resource._state_id), subresource));
                const bool matches = committed == physical[subresource];
                csv << list << ",commit," << subresource << ',' << physical[subresource] << ',' << committed << ',' << committed << ',' << matches << '\n';
                valid &= matches;
            }
            // The GenericRead probe intentionally imports logical states and is not submitted. BASE-02 executes real GPU transitions.
            if (!generic_read) lists.push_back(commands);
            else
            {
                local->FinishValidationRecording();
                RHICommandBufferPool::Release(commands);
            }
            prelude->FinishValidationRecording();
            RHICommandBufferPool::Release(boundary);
        }
        if (!generic_read)
        {
            RequirePool(valid, "Subresource oracle mismatch");
            Vector<RHICommandBuffer *> submit;
            for (auto &list: lists) submit.push_back(list.get());
            const u64 fence = context.ExecuteRHICommandBuffers(submit);
            context.WaitForFence(fence);
            for (auto &list: lists) RHICommandBufferPool::Release(list);
        }
        csv.close();
        if (!valid && generic_read)
            throw BaselineExpectedFailure("BASE-03: compatible first-use PixelSRV narrowed queue GenericRead without a physical transition");
        RequirePool(valid, "State oracle mismatch");
#endif
    }
}// namespace Ailu::Tests
