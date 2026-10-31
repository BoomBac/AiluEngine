#pragma once
#include "RHI/DX12/DescriptorManager.h"
#include "RhiBaselineValidation.h"
#include <d3dcompiler.h>

namespace Ailu::Tests
{
    inline void RunRingApiChecks(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        GPUVisibleDescriptorAllocator allocator;
        allocator.ConfigureValidationRing(8u);
        allocator.EnableValidationStatistics(true);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1u;
        auto six = allocator.Allocate(6u), four = allocator.Allocate(4u), two = allocator.Allocate(2u);
        for (auto *allocation : {&six, &four, &two})
            for (u16 index = 0u; index < allocation->DescriptorNum(); ++index)
                device->CreateShaderResourceView(nullptr, &srv, std::get<0>(allocation->At(index)));
        auto a = RHICommandBufferPool::Get("DESC-01 pending A"), b = RHICommandBufferPool::Get("DESC-02 submitted B");
        const auto owner_a = static_cast<D3DCommandBuffer *>(a.get())->GetDescriptorRecording(allocator);
        const auto owner_b = static_cast<D3DCommandBuffer *>(b.get())->GetDescriptorRecording(allocator);
        const auto handle_a = allocator.GetBindGpuHandle(six, owner_a);
        bool overflow = false;
        try { allocator.GetBindGpuHandle(four, owner_b); }
        catch (const std::runtime_error &error) { overflow = String(error.what()).find("CapacityExceeded") != String::npos; }
        RequirePool(overflow && allocator.ReadValidationStatistics()._ring_used == 6u, "DESC-01: unsafe capacity failure");
        allocator.GetBindGpuHandle(two, owner_b);
        const u64 submitted = context.ExecuteRHICommandBuffers({b.get()});
        context.WaitForFence(submitted);
        allocator.CollectCompleted();
        RequirePool(allocator.ReadValidationStatistics()._ring_used == 8u, "DESC-02: completed B reclaimed pending A");
        RHICommandBufferPool::Release(b);
        RHICommandBufferPool::Release(a); // Pool return closes and cancels an unsubmitted recording.
        RequirePool(allocator.ReadValidationStatistics()._ring_used == 0u, "DESC-04: canceled ring reservation leaked");
        auto c = RHICommandBufferPool::Get("DESC-04 reuse after cancel");
        const auto owner_c = static_cast<D3DCommandBuffer *>(c.get())->GetDescriptorRecording(allocator);
        RequirePool(allocator.GetBindGpuHandle(six, owner_c).ptr == handle_a.ptr, "DESC-04: canceled range not reusable");
        RHICommandBufferPool::Release(c);
        allocator.Free(std::move(six)); allocator.Free(std::move(four)); allocator.Free(std::move(two));
        allocator.ReleaseSpace();

        auto anchor = allocator.Allocate();
        device->CreateShaderResourceView(nullptr, &srv, std::get<0>(anchor.At(0u)));
        anchor.MarkWritten();
        a = RHICommandBufferPool::Get("DESC-03 local cache A"); b = RHICommandBufferPool::Get("DESC-03 local cache B");
        const auto cache_a = static_cast<D3DCommandBuffer *>(a.get())->GetDescriptorRecording(allocator);
        const auto cache_b = static_cast<D3DCommandBuffer *>(b.get())->GetDescriptorRecording(allocator);
        const auto first = allocator.GetBindGpuHandle(anchor, cache_a);
        RequirePool(allocator.GetBindGpuHandle(anchor, cache_a).ptr == first.ptr, "DESC-03: local cache miss");
        RequirePool(allocator.GetBindGpuHandle(anchor, cache_b).ptr == first.ptr, "DESC-03: shared immutable copy was not reused");
        device->CreateShaderResourceView(nullptr, &srv, std::get<0>(anchor.At(0u)));
        anchor.MarkWritten();
        const auto rewritten = allocator.GetBindGpuHandle(anchor, cache_a);
        RequirePool(rewritten.ptr != first.ptr, "Staging rewrite did not invalidate local cache");
        const auto generation = anchor.Generation();
        allocator.Free(std::move(anchor)); allocator.ReleaseSpace();
        auto reused = allocator.Allocate();
        device->CreateShaderResourceView(nullptr, &srv, std::get<0>(reused.At(0u)));
        RequirePool(reused.Generation() != generation, "Page reuse collided with the previous written generation");
        RequirePool(allocator.GetBindGpuHandle(reused, cache_a).ptr != rewritten.ptr, "Page reuse returned a stale cached GPU handle");
        RHICommandBufferPool::Release(a); RHICommandBufferPool::Release(b);
        allocator.Free(std::move(reused)); allocator.ReleaseSpace(); allocator.CollectCompleted();
        const auto stats = allocator.ReadValidationStatistics();
        RequirePool(stats._ring_used == 0u && stats._recording_owners == 0u && stats._ring_overflow == 1u,
                    "DESC-08: pool cancellation leaked owners or reservation space");
        std::ofstream(directory / "ring-api.json") << "{\"status\":\"PASS\",\"capacity\":8,\"used\":" << stats._ring_used
            << ",\"peak\":" << stats._ring_peak << ",\"owners\":" << stats._recording_owners << ",\"overflow\":" << stats._ring_overflow
            << ",\"submitted\":" << stats._reservations_submitted << ",\"retired\":" << stats._reservations_retired
            << ",\"canceled\":" << stats._recordings_canceled << "}\n";

        GPUVisibleDescriptorAllocator full;
        auto full_owner = full.BeginRecording();
        auto block = full.Allocate(1024u), tail = full.Allocate(1023u);
        for (auto *allocation : {&block, &tail})
            for (u16 index = 0u; index < allocation->DescriptorNum(); ++index)
                device->CreateShaderResourceView(nullptr, &srv, std::get<0>(allocation->At(index)));
        constexpr u32 kCapacity = GPUVisibleDescriptorAllocator::kMainHeapDescriptorNum - 1u -
            GPUVisibleDescriptorAllocator::kBindlessSRVCapacity - GPUVisibleDescriptorAllocator::kBindlessUAVCapacity;
        for (u32 index = 0u; index < kCapacity / 1024u; ++index) full.GetBindGpuHandle(block, full_owner);
        full.GetBindGpuHandle(tail, full_owner);
        bool capacity_exceeded = false;
        auto *original_heap = full.GetBindHeap();
        try { full.GetBindGpuHandle(tail, full_owner); }
        catch (const std::runtime_error &error) { capacity_exceeded = String(error.what()).find("CapacityExceeded") != String::npos; }
        RequirePool(capacity_exceeded && original_heap == full.GetBindHeap() && full.ReadValidationStatistics()._ring_used == kCapacity,
            "DESC-07: real MainHeap capacity exhaustion overwrote or switched the heap");
        full.CancelRecording(full_owner);
        RequirePool(full.ReadValidationStatistics()._ring_used == 0u, "DESC-07: full ring failed to reclaim after cancel");
        full.Free(std::move(block)); full.Free(std::move(tail)); full.ReleaseSpace();
        std::ofstream(directory / "ring-full-capacity.json") << "{\"status\":\"PASS\",\"capacity\":" << kCapacity
            << ",\"overflow\":" << full.ReadValidationStatistics()._ring_overflow << ",\"used_after_cancel\":0}\n";
#endif
    }

    inline void RunDescriptorBaseline(bool bindless, u32 seed, const std::filesystem::path &directory, bool reverse = false)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        auto input_a = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD), input_b = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        auto sentinel = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        constexpr u32 kSentinel = 0xDEAD0000u;
        FillUpload(sentinel.Get(), kSentinel);
        FillUpload(input_a.Get(), seed);
        FillUpload(input_b.Get(), seed + 100u);
        auto output = CreateBaselineResource(device, bindless ? 7u : 4u);
        auto persistent_a = CreateBaselineResource(device, bindless ? 8u : 5u);
        auto persistent_b = CreateBaselineResource(device, bindless ? 9u : 6u);
        Microsoft::WRL::ComPtr<ID3DBlob> shader, errors, signature_blob;
        const auto shader_path = std::filesystem::path(Application::GetWorkingPath()) / "RhiDescriptorBaseline.hlsl";
        RequirePool(SUCCEEDED(D3DCompileFromFile(shader_path.c_str(), nullptr, nullptr, "Main", "cs_5_1", 0u, 0u, &shader, &errors)),
                    "Descriptor baseline shader failed to compile");
        D3D12_DESCRIPTOR_RANGE1 ranges[2]{};
        ranges[0] = {
                D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE, 0u};
        ranges[1] = {
                D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1u, 1u, 0u, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE, 0u};
        D3D12_ROOT_PARAMETER1 parameters[4]{};
        for (u32 index = 0u; index < 2u; ++index)
        {
            parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[index].DescriptorTable = {1u, &ranges[index]};
        }
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[2].Descriptor = {0u, 0u, D3D12_ROOT_DESCRIPTOR_FLAG_DATA_VOLATILE};
        parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[3].Constants = {0u, 0u, 1u};
        D3D12_VERSIONED_ROOT_SIGNATURE_DESC signature{};
        signature.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
        signature.Desc_1_1.NumParameters = 4u;
        signature.Desc_1_1.pParameters = parameters;
        RequirePool(SUCCEEDED(D3D12SerializeVersionedRootSignature(&signature, &signature_blob, &errors)), "Descriptor root signature serialization failed");
        Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
        RequirePool(SUCCEEDED(device->CreateRootSignature(0u, signature_blob->GetBufferPointer(), signature_blob->GetBufferSize(), IID_PPV_ARGS(&root))),
                    "Descriptor root signature creation failed");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
        pso_desc.pRootSignature = root.Get();
        pso_desc.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pso;
        RequirePool(SUCCEEDED(device->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&pso))), "Descriptor pipeline creation failed");
        GPUVisibleDescriptorAllocator allocator;
        allocator.ConfigureValidationRing(4u);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Buffer.NumElements = 64u;
        srv.Buffer.StructureByteStride = 4u;
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Buffer.NumElements = 64u;
        uav.Buffer.StructureByteStride = 4u;
        const u32 old_srv = allocator.AllocBindlessSRVIndex(), old_uav = allocator.AllocBindlessUAVIndex();
        allocator.WriteBindlessSRV(old_srv, input_a.Get(), srv);
        allocator.WriteBindlessUAV(old_uav, persistent_a.Get(), uav);
        auto staging = allocator.Allocate();
        device->CreateShaderResourceView(input_a.Get(), &srv, std::get<0>(staging.At(0u)));
        auto first = RHICommandBufferPool::Get("Descriptor oldest recording");
        auto second = RHICommandBufferPool::Get("Descriptor younger recording");
        auto pressure = RHICommandBufferPool::Get("Descriptor capacity pressure");
        auto *a = static_cast<D3DCommandBuffer *>(first.get()), *b = static_cast<D3DCommandBuffer *>(second.get());
        auto owner_a = a->GetDescriptorRecording(allocator), owner_b = b->GetDescriptorRecording(allocator);
        auto owner_pressure = static_cast<D3DCommandBuffer *>(pressure.get())->GetDescriptorRecording(allocator);
        const auto input_handle = bindless ? allocator.GetMainHeapGpuHandle(allocator.BindlessSRVBaseIndex() + old_srv)
                                          : allocator.GetBindGpuHandle(staging, owner_a);
        const auto second_input_handle = bindless ? input_handle : allocator.GetBindGpuHandle(staging, owner_b);
        const auto persistent_handle = allocator.GetMainHeapGpuHandle(allocator.BindlessUAVBaseIndex() + old_uav);
        for (auto *resource: {&persistent_a, &persistent_b})
        {
            a->RequireState(*resource, EResourceState::kCopyDest);
            a->NativeCmdList()->CopyBufferRegion(resource->Get(), 0u, sentinel.Get(), 0u, 256u);
        }
        // Both persistent UAV targets are made valid before the descriptor is deliberately replaced.
        for (auto *resource: {&output, &persistent_a, &persistent_b}) a->RequireState(*resource, EResourceState::kUnorderedAccess);
        const auto record_dispatch = [&](D3DCommandBuffer *cmd, u32 offset)
        {
            auto *native = cmd->NativeCmdList();
            ID3D12DescriptorHeap *heap = allocator.GetBindHeap();
            native->SetDescriptorHeaps(1u, &heap);
            native->SetComputeRootSignature(root.Get());
            native->SetPipelineState(pso.Get());
            native->SetComputeRootDescriptorTable(0u, cmd == a ? input_handle : second_input_handle);
            native->SetComputeRootDescriptorTable(1u, persistent_handle);
            native->SetComputeRootUnorderedAccessView(2u, output->GetGPUVirtualAddress());
            native->SetComputeRoot32BitConstant(3u, offset, 0u);
            native->Dispatch(1u, 1u, 1u);
        };
        record_dispatch(a, 0u);
        for (auto *resource: {&output, &persistent_a, &persistent_b}) b->RequireState(*resource, EResourceState::kUnorderedAccess);
        record_dispatch(b, 1u);
        b->FinishValidationRecording();// Completion order differs from allocation/submission order.
        context.WaitForGpu();
        u64 submitted = 0u, blocked_completed = 0u;
        u32 next_srv = old_srv, next_uav = old_uav;
        bool reused = false;
        u32 capacity_failures = 0u;
        u32 rewrite_rejections = 0u;
        Vector<GPUVisibleDescriptorAllocation> scratch;
        std::ofstream trace(directory / "descriptor-events.csv");
        trace << "sequence,phase,owner,begin,end,epoch,submitted,completed\n";
        const auto heap_start = allocator.GetBindHeap()->GetGPUDescriptorHandleForHeapStart().ptr;
        const u32 descriptor_stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const auto write_span = [&](u32 sequence, const char *phase, const char *owner, D3D12_GPU_DESCRIPTOR_HANDLE handle, u64 fence)
        {
            const u64 begin = (handle.ptr - heap_start) / descriptor_stride;
            trace << sequence << ',' << phase << ',' << owner << ',' << begin << ',' << begin + 1u << ',' << allocator.ValidationRingEpoch() << ',' << fence
                  << ',' << context.GetFenceValueGPU() << '\n';
        };
        write_span(0u, "recording-owned", "A", input_handle, 0u);
        write_span(1u, "recording-owned", "A+B", persistent_handle, 0u);
        {
            QueueGate gate(device, native_context.GetValidationQueue());
            submitted = context.ExecuteRHICommandBuffers({reverse ? second.get() : first.get()});
            blocked_completed = context.GetFenceValueGPU();
            RequirePool(blocked_completed < submitted && !gate.Expired(), "Descriptor fixture has no in-flight work");
            write_span(2u, "submitted", reverse ? "B" : "A", reverse ? second_input_handle : input_handle, submitted);
            write_span(3u, "recording-owned", reverse ? "A" : "B", reverse ? input_handle : second_input_handle, submitted);
            if (bindless)
            {
                try { allocator.WriteBindlessSRV(old_srv, input_b.Get(), srv); }
                catch (const std::logic_error &) { ++rewrite_rejections; }
                try { allocator.WriteBindlessUAV(old_uav, persistent_b.Get(), uav); }
                catch (const std::logic_error &) { ++rewrite_rejections; }
                RequirePool(rewrite_rejections == 2u, "In-place descriptor rewrite was accepted");
                allocator.ReleaseBindlessSRVIndex(old_srv);
                allocator.ReleaseBindlessUAVIndex(old_uav);
                next_srv = allocator.AllocBindlessSRVIndex();
                next_uav = allocator.AllocBindlessUAVIndex();
                reused = next_srv == old_srv || next_uav == old_uav;
                allocator.WriteBindlessSRV(next_srv, input_b.Get(), srv);
                allocator.WriteBindlessUAV(next_uav, persistent_b.Get(), uav);
                input_a.Reset(); // The old SRV slot must keep its native resource alive independently of this CPU reference.
                write_span(4u, "srv-reallocate", "allocator", allocator.GetMainHeapGpuHandle(allocator.BindlessSRVBaseIndex() + next_srv), submitted);
                write_span(5u, "uav-reallocate", "allocator", allocator.GetMainHeapGpuHandle(allocator.BindlessUAVBaseIndex() + next_uav), submitted);
            }
            else
            {
                for (u32 index = 0u; index < 4u; ++index)
                {
                    auto descriptor = allocator.Allocate();
                    device->CreateShaderResourceView(input_b.Get(), &srv, std::get<0>(descriptor.At(0u)));
                    try
                    {
                        const auto handle = allocator.GetBindGpuHandle(descriptor, owner_pressure);
                        reused |= handle.ptr == input_handle.ptr || handle.ptr == second_input_handle.ptr;
                        write_span(index + 4u, "ring-allocate", "allocator", handle, submitted);
                    }
                    catch (const std::runtime_error &error)
                    {
                        if (String(error.what()).find("CapacityExceeded") == String::npos) throw;
                        ++capacity_failures;
                        // This is the protected interval, not a returned allocation.
                        write_span(index + 4u, "capacity-exceeded-protected", "allocator", input_handle, submitted);
                    }
                    scratch.push_back(std::move(descriptor));
                }
            }
            RequirePool(!gate.Expired() && context.GetFenceValueGPU() < submitted, "Descriptor gate was released too early");
            // A and B write overlapping persistent UAV data; explicitly order them without changing allocator policy.
            // B is already closed, so append an independent barrier list between A and B.
            auto order = RHICommandBufferPool::Get("Descriptor UAV ordering");
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            static_cast<D3DCommandBuffer *>(order.get())->NativeCmdList()->ResourceBarrier(1u, &barrier);
            const u64 final = context.ExecuteRHICommandBuffers({order.get(), reverse ? first.get() : second.get()});
            gate.Release();
            context.WaitForFence(final);
            RequirePool(!gate.Expired(), "Descriptor queue gate watchdog expired");
            RHICommandBufferPool::Release(order);
        }
        auto copy = RHICommandBufferPool::Get("Descriptor readback");
        auto *copy_native = static_cast<D3DCommandBuffer *>(copy.get());
        copy_native->RequireState(output, EResourceState::kCopySource);
        copy_native->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, output.Get(), 0u, 8u);
        copy_native->RequireState(persistent_a, EResourceState::kCopySource);
        copy_native->RequireState(persistent_b, EResourceState::kCopySource);
        copy_native->NativeCmdList()->CopyBufferRegion(readback.Get(), 8u, persistent_a.Get(), 0u, 4u);
        copy_native->NativeCmdList()->CopyBufferRegion(readback.Get(), 12u, persistent_b.Get(), 0u, 4u);
        const u64 copied = context.ExecuteRHICommandBuffers({copy.get()});
        context.WaitForFence(copied);
        u32 *actual = nullptr;
        const D3D12_RANGE read_range{0u, 16u}, no_write{0u, 0u};
        RequirePool(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&actual))), "Descriptor readback map failed");
        const u32 observed_a = actual[0], observed_b = actual[1];
        const u32 observed_uav_a = actual[2], observed_uav_b = actual[3];
        readback->Unmap(0u, &no_write);
        write_span(99u, "completed", "A+B", input_handle, submitted);
        trace.close();
        const u64 first_heap_index = (input_handle.ptr - allocator.GetBindHeap()->GetGPUDescriptorHandleForHeapStart().ptr) /
                                     device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        std::ofstream(directory / "finding.json") << "{\"seed\":" << seed << ",\"first_iteration\":0,\"ring_capacity\":4,\"begin\":" << first_heap_index
                                                  << ",\"end\":" << first_heap_index + 1u << ",\"submitted\":" << submitted
                                                  << ",\"blocked_completed\":" << blocked_completed << ",\"readback_fence\":" << copied
                                                  << ",\"old_srv\":" << old_srv << ",\"new_srv\":" << next_srv << ",\"old_uav\":" << old_uav
                                                  << ",\"new_uav\":" << next_uav << ",\"capacity_failures\":" << capacity_failures << ",\"rewrite_rejections\":" << rewrite_rejections << ",\"overlap\":" << (reused ? "true" : "false")
                                                  << ",\"expected_read\":" << seed << ",\"observed_a\":" << observed_a << ",\"observed_b\":" << observed_b
                                                  << ",\"observed_uav_a\":" << observed_uav_a << ",\"observed_uav_b\":" << observed_uav_b
                                                  << ",\"sentinel\":" << kSentinel << "}\n";
        RHICommandBufferPool::Release(pressure);
        RHICommandBufferPool::Release(first);
        RHICommandBufferPool::Release(second);
        RHICommandBufferPool::Release(copy);
        allocator.ReleaseBindlessSRVIndex(bindless ? next_srv : old_srv);
        allocator.ReleaseBindlessUAVIndex(bindless ? next_uav : old_uav);
        allocator.Free(std::move(staging));
        for (auto &descriptor: scratch) allocator.Free(std::move(descriptor));
        allocator.ReleaseSpace();
        allocator.CollectCompleted();
        RequirePool(bindless || capacity_failures == 1u, "Small ring must reject the over-capacity request without copying");
        const bool uav_replaced = bindless && next_uav == old_uav;
        const u32 observed_value = reused && (!bindless || next_srv == old_srv) ? seed + 100u : seed;
        RequirePool(observed_uav_a == (uav_replaced ? kSentinel : observed_value) && observed_uav_b == (uav_replaced ? observed_value : kSentinel),
                    "Persistent UAV wrote an unexpected resource/value");
        if (reused && observed_a == seed + 100u && observed_b == seed + 100u)
            throw BaselineExpectedFailure(bindless ? "BASE-05: released SRV/UAV slots reused while old GPU work remained pending; GPU read replacement data"
                                                   : "BASE-04: ring wrapped onto submitted and recording-owned descriptors; GPU read replacement data");
        RequirePool(!reused && observed_a == seed && observed_b == seed, "Unexpected descriptor corruption or incomplete reproduction");
#endif
    }
}// namespace Ailu::Tests
