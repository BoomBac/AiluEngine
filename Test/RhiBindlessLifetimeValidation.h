#pragma once
#include "RhiDescriptorValidation.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DTexture.h"
#include "RHI/DX12/DescriptorManager.h"
#include <bit>
#include <unordered_set>

namespace Ailu::Tests
{
    inline void RunBindlessLimits(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace RHI::DX12;
        GPUVisibleDescriptorAllocator allocator;
        const auto expect_failure = [](auto function)
        {
            bool failed = false;
            try { function(); } catch (const std::exception &) { failed = true; }
            RequirePool(failed, "Invalid bindless operation was accepted");
        };
        expect_failure([&] { allocator.AllocBindlessSRVIndex(0u); });
        expect_failure([&] { allocator.AllocBindlessSRVIndex(2u); });
        expect_failure([&] { allocator.AllocBindlessUAVIndex(UINT32_MAX); });
        for (u32 index = 0u; index < allocator.BindlessSRVCapacity(); ++index)
            RequirePool(allocator.AllocBindlessSRVIndex() == index, "SRV region allocation mismatch");
        for (u32 index = 0u; index < allocator.BindlessUAVCapacity(); ++index)
            RequirePool(allocator.AllocBindlessUAVIndex() == index, "UAV region allocation mismatch");
        expect_failure([&] { allocator.AllocBindlessSRVIndex(); });
        expect_failure([&] { allocator.AllocBindlessUAVIndex(); });
        for (u32 index = 0u; index < allocator.BindlessSRVCapacity(); ++index) allocator.ReleaseBindlessSRVIndex(index);
        for (u32 index = 0u; index < allocator.BindlessUAVCapacity(); ++index) allocator.ReleaseBindlessUAVIndex(index);
        expect_failure([&] { allocator.ReleaseBindlessSRVIndex(0u); });
        allocator.CollectCompleted();
        const auto stats = allocator.ReadValidationStatistics();
        RequirePool(stats._srv_active + stats._uav_active + stats._srv_pending + stats._uav_pending == 0u &&
                    stats._srv_free == allocator.BindlessSRVCapacity() && stats._uav_free == allocator.BindlessUAVCapacity(),
                    "Bindless full-region retirement did not conserve slots");
        std::ofstream(directory / "bindless-limits.json") << "{\"status\":\"PASS\",\"srv_capacity\":" << stats._srv_free
            << ",\"uav_capacity\":" << stats._uav_free << ",\"rejected\":6}\n";
#endif
    }

    inline void RunBindlessTextureChurn(u32 iterations, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        GPUVisibleDescriptorAllocator allocator;
        auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
        const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM, 4u, 4u, 1u, 1u);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = desc.Format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1u;
        std::ofstream trace(directory / "bindless-churn.csv");
        trace << "created,active,pending,free,peak_pending,submitted,completed,recording_owners\n";
        Ref<RHICommandBuffer> command;
        std::unordered_set<u32> live_indices;
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            if (!command) command = RHICommandBufferPool::Get("DESC-06 texture churn");
            static_cast<D3DCommandBuffer *>(command.get())->GetDescriptorRecording(allocator);
            ComPtr<ID3D12Resource> texture;
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                nullptr, IID_PPV_ARGS(&texture))), "Texture churn resource creation failed");
            const u32 index = allocator.AllocBindlessSRVIndex();
            RequirePool(live_indices.insert(index).second, "DESC-06: recording-owned texture index reused");
            allocator.WriteBindlessSRV(index, texture.Get(), srv);
            allocator.ReleaseBindlessSRVIndex(index);
            texture.Reset();
            if ((iteration + 1u) % 32u == 0u || iteration + 1u == iterations)
            {
                const u64 submitted = context.ExecuteRHICommandBuffers({command.get()});
                context.WaitForFence(submitted);
                RHICommandBufferPool::Release(command);
                command.reset();
                allocator.CollectCompleted();
                live_indices.clear();
                const auto stats = allocator.ReadValidationStatistics();
                RequirePool(stats._srv_active == 0u && stats._srv_pending == 0u && stats._srv_free == allocator.BindlessSRVCapacity() &&
                    stats._recording_owners == 0u && stats._bindless_pending_peak <= 32u, "DESC-06: texture slot/native retention is unbounded");
                trace << iteration + 1u << ',' << stats._srv_active << ',' << stats._srv_pending << ',' << stats._srv_free << ','
                    << stats._bindless_pending_peak << ',' << submitted << ',' << context.GetFenceValueGPU() << ',' << stats._recording_owners << '\n';
            }
        }
#endif
    }

    inline void RunBindlessRenameExhaustion(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &allocator = *static_cast<D3DContext &>(context).ValidationDescriptorAllocator();
        context.EndFrame(); context.WaitForGpu(); allocator.CollectCompleted();
        const auto before = allocator.ReadValidationStatistics();
        auto texture = RenderTexture::Create(TextureDesc(4u, 4u, ERenderTargetFormat::kRFloat), "DESC rename exhaustion");
        context.EndFrame(); context.WaitForGpu();
        Vector<u32> indices;
        for (;;)
        {
            try { indices.push_back(allocator.AllocBindlessSRVIndex()); }
            catch (const std::runtime_error &error)
            {
                RequirePool(String(error.what()).find("CapacityExceeded") != String::npos, "Unexpected bindless allocation failure");
                break;
            }
        }
        auto update = RHICommandBufferPool::Get("DESC rename exhausted heap");
        bool rejected = false;
        try { texture->Upload(&context, update.get(), nullptr); }
        catch (const std::runtime_error &error) { rejected = String(error.what()).find("CapacityExceeded") != String::npos; }
        const i32 index_after_failure = texture->GetBindlessSRVIndex();
        RequirePool(rejected && index_after_failure == -1, "Failed rename retained a retired index for double release");
        texture.reset(); // Must safely destroy the partially recreated production object.
        RHICommandBufferPool::Release(update);
        for (u32 index : indices) allocator.ReleaseBindlessSRVIndex(index);
        context.EndFrame(); context.WaitForGpu(); allocator.CollectCompleted();
        const auto after = allocator.ReadValidationStatistics();
        RequirePool(after._srv_active == before._srv_active && after._srv_pending == 0u, "Failed rename leaked bindless ownership");
        std::ofstream(directory / "rename-exhaustion.json") << "{\"status\":\"PASS\",\"rejected\":true,\"index_after_failure\":"
            << index_after_failure << ",\"filled\":" << indices.size() << ",\"active_before\":" << before._srv_active
            << ",\"active_after\":" << after._srv_active << ",\"pending_after\":" << after._srv_pending << "}\n";
#endif
    }

    inline void RunBindlessResourceRename(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        BufferDesc buffer_desc;
        buffer_desc._target = EGPUBufferTarget::kRaw;
        buffer_desc._size = 256u;
        buffer_desc._element_size = sizeof(u32);
        buffer_desc._element_num = 64u;
        auto buffer = GPUBuffer::CreateSync(buffer_desc, "DESC-05 production buffer");
        auto texture = RenderTexture::Create(TextureDesc(4u, 4u, ERenderTargetFormat::kRFloat), "DESC-05 production texture");
        context.EndFrame(); context.WaitForGpu();
        auto *native_buffer = static_cast<D3DGPUBuffer *>(buffer.get());
        auto *native_texture = static_cast<D3DRenderTexture *>(texture.get());
        const auto old_buffer = native_buffer->Resource(), old_texture = native_texture->Resource();
        auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD), readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        FillUpload(upload.Get(), seed);
        auto output = CreateBaselineResource(device, 1100u);
        D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
        rtv_desc.NumDescriptors = 1u;
        rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        ComPtr<ID3D12DescriptorHeap> rtv;
        RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv))), "Rename RTV creation failed");
        const auto rtv_handle = rtv->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(old_texture.Get(), nullptr, rtv_handle);
        auto setup = RHICommandBufferPool::Get("DESC-05 initialize old versions");
        auto *setup_native = static_cast<D3DCommandBuffer *>(setup.get());
        setup_native->RequireState(old_buffer, EResourceState::kCopyDest);
        setup_native->NativeCmdList()->CopyBufferRegion(old_buffer.Get(), 0u, upload.Get(), 0u, 256u);
        setup_native->RequireState(old_buffer, EResourceState::kNonPixelShaderResource);
        setup_native->RequireState(old_texture, EResourceState::kRenderTarget);
        constexpr float kColor[4]{0.25f, 0.0f, 0.0f, 1.0f};
        setup_native->NativeCmdList()->ClearRenderTargetView(rtv_handle, kColor, 0u, nullptr);
        setup_native->RequireState(old_texture, EResourceState::kNonPixelShaderResource);
        setup_native->RequireState(output, EResourceState::kUnorderedAccess);
        context.WaitForFence(context.ExecuteRHICommandBuffers({setup.get()}));
        RHICommandBufferPool::Release(setup);

        constexpr const char *kShader = R"(
ByteAddressBuffer _Buffer : register(t0);
Texture2D<float> _Texture : register(t1);
RWByteAddressBuffer _Output : register(u0);
cbuffer Params : register(b0) { uint _Offset; };
[numthreads(1,1,1)] void Main() {
    _Output.Store(_Offset * 8, _Buffer.Load(0));
    _Output.Store(_Offset * 8 + 4, asuint(_Texture.Load(int3(0,0,0))));
})";
        ComPtr<ID3DBlob> shader, errors, signature_blob;
        RequirePool(SUCCEEDED(D3DCompile(kShader, strlen(kShader), "RhiBindlessResourceRename", nullptr, nullptr, "Main", "cs_5_1",
            0u, 0u, &shader, &errors)), "Rename shader failed to compile");
        D3D12_DESCRIPTOR_RANGE1 ranges[2]{};
        D3D12_ROOT_PARAMETER1 parameters[4]{};
        for (u32 index = 0u; index < 2u; ++index)
        {
            ranges[index] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, index, 0u,
                D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE, 0u};
            parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[index].DescriptorTable = {1u, &ranges[index]};
        }
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[2].Descriptor = {0u, 0u, D3D12_ROOT_DESCRIPTOR_FLAG_DATA_VOLATILE};
        parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[3].Constants = {0u, 0u, 1u};
        D3D12_VERSIONED_ROOT_SIGNATURE_DESC signature{};
        signature.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
        signature.Desc_1_1.NumParameters = 4u; signature.Desc_1_1.pParameters = parameters;
        RequirePool(SUCCEEDED(D3D12SerializeVersionedRootSignature(&signature, &signature_blob, &errors)), "Rename root serialization failed");
        ComPtr<ID3D12RootSignature> root;
        RequirePool(SUCCEEDED(device->CreateRootSignature(0u, signature_blob->GetBufferPointer(), signature_blob->GetBufferSize(),
            IID_PPV_ARGS(&root))), "Rename root creation failed");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
        pso_desc.pRootSignature = root.Get(); pso_desc.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
        ComPtr<ID3D12PipelineState> pso;
        RequirePool(SUCCEEDED(device->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&pso))), "Rename pipeline creation failed");
        auto &allocator = *native_context.ValidationDescriptorAllocator();
        const u32 old_buffer_index = buffer->GetBindlessSRVIndex(), old_texture_index = texture->GetBindlessSRVIndex();
        const auto record = [&](RHICommandBuffer *command, u32 offset)
        {
            auto *native = static_cast<D3DCommandBuffer *>(command);
            native->RequireState(old_buffer, EResourceState::kNonPixelShaderResource);
            native->RequireState(old_texture, EResourceState::kNonPixelShaderResource);
            native->RequireState(output, EResourceState::kUnorderedAccess);
            if (offset != 0u) command->UavBarrier();
            auto *list = native->NativeCmdList();
            auto *heap = allocator.GetBindHeap();
            list->SetDescriptorHeaps(1u, &heap); list->SetComputeRootSignature(root.Get()); list->SetPipelineState(pso.Get());
            list->SetComputeRootDescriptorTable(0u, allocator.GetMainHeapGpuHandle(allocator.BindlessSRVBaseIndex() + old_buffer_index));
            list->SetComputeRootDescriptorTable(1u, allocator.GetMainHeapGpuHandle(allocator.BindlessSRVBaseIndex() + old_texture_index));
            list->SetComputeRootUnorderedAccessView(2u, output->GetGPUVirtualAddress());
            list->SetComputeRoot32BitConstant(3u, offset, 0u); list->Dispatch(1u, 1u, 1u);
        };
        auto a = RHICommandBufferPool::Get("DESC-05 submitted old indices");
        record(a.get(), 0u);
        u64 submitted = 0u, blocked_completed = 0u, final = 0u;
        {
            QueueGate gate(device, native_context.GetValidationQueue());
            submitted = context.ExecuteRHICommandBuffers({a.get()});
            blocked_completed = context.GetFenceValueGPU();
            auto update = RHICommandBufferPool::Get("DESC-05 recreate physical resource versions");
            buffer->Upload(&context, update.get(), nullptr);
            texture->Upload(&context, update.get(), nullptr);
            RequirePool(buffer->GetBindlessSRVIndex() != static_cast<i32>(old_buffer_index) &&
                texture->GetBindlessSRVIndex() != static_cast<i32>(old_texture_index), "Production resource update overwrote an active bindless slot");
            const u64 updated = context.ExecuteRHICommandBuffers({update.get()});
            RequirePool(blocked_completed < submitted && !gate.Expired() && context.GetFenceValueGPU() < submitted,
                "Rename fixture did not keep old GPU work in flight");
            gate.Release(); context.WaitForFence(updated);
            RHICommandBufferPool::Release(update);
            allocator.CollectCompleted();
            // All old native lists have completed. Only the prepared integer payload still needs these slots.
            const u32 probe = allocator.AllocBindlessSRVIndex();
            RequirePool(probe != old_buffer_index && probe != old_texture_index, "Preparation owner failed to protect future-recorded indices");
            allocator.ReleaseBindlessSRVIndex(probe);
            auto b = RHICommandBufferPool::Get("DESC-05 future recording of prepared old indices");
            record(b.get(), 1u);
            context.ExecuteRHICommandBuffers({b.get()});
            context.EndFrame();
            final = context.GetFenceValueCPU();
            context.WaitForFence(final);
            RequirePool(!gate.Expired(), "Rename queue gate watchdog expired");
            RHICommandBufferPool::Release(b);
        }
        RHICommandBufferPool::Release(a);
        auto copy = RHICommandBufferPool::Get("DESC-05 rename readback");
        auto *native_copy = static_cast<D3DCommandBuffer *>(copy.get());
        native_copy->RequireState(output, EResourceState::kCopySource);
        native_copy->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, output.Get(), 0u, 16u);
        context.WaitForFence(context.ExecuteRHICommandBuffers({copy.get()}));
        RHICommandBufferPool::Release(copy);
        u32 *actual = nullptr;
        const D3D12_RANGE range{0u, 16u}, no_write{0u, 0u};
        RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&actual))), "Rename readback map failed");
        const std::array<u32, 4> values{actual[0], actual[1], actual[2], actual[3]};
        readback->Unmap(0u, &no_write);
        RequirePool(values == std::array<u32, 4>{seed, std::bit_cast<u32>(0.25f), seed, std::bit_cast<u32>(0.25f)},
            "Buffer/Texture rename corrupted a submitted or future-recorded old-index payload");
        std::ofstream(directory / "resource-rename.json") << "{\"status\":\"PASS\",\"seed\":" << seed << ",\"old_buffer\":"
            << old_buffer_index << ",\"new_buffer\":" << buffer->GetBindlessSRVIndex() << ",\"old_texture\":" << old_texture_index
            << ",\"new_texture\":" << texture->GetBindlessSRVIndex() << ",\"submitted\":" << submitted << ",\"blocked_completed\":"
            << blocked_completed << ",\"completed\":" << context.GetFenceValueGPU() << ",\"values\":[" << values[0] << ',' << values[1]
            << ',' << values[2] << ',' << values[3] << "]}\n";
        buffer.reset(); texture.reset(); context.EndFrame(); context.WaitForGpu();
        RunBindlessRenameExhaustion(directory);
#endif
    }
}
