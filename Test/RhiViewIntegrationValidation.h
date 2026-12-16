#pragma once
#include "RhiFramePoolValidation.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DTexture.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/DescriptorManager.h"
#include <d3dcompiler.h>
#include <array>
#include <cstring>
#include <future>

namespace Ailu::Tests
{
    namespace ViewIntegrationDetail
    {
        struct Shader
        {
            Microsoft::WRL::ComPtr<ID3D12RootSignature> _root;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> _pipeline;
            Shader(ID3D12Device *device, const char *source, D3D12_DESCRIPTOR_RANGE_TYPE input_type = D3D12_DESCRIPTOR_RANGE_TYPE_SRV)
            {
                const D3D12_DESCRIPTOR_RANGE range{input_type, 1, 0, 0, 0};
                D3D12_ROOT_PARAMETER parameters[2]{};
                parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                parameters[0].DescriptorTable = {1, &range};
                parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
                parameters[1].Descriptor.ShaderRegister = input_type == D3D12_DESCRIPTOR_RANGE_TYPE_UAV ? 1 : 0;
                const D3D12_ROOT_SIGNATURE_DESC root_desc{2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
                Microsoft::WRL::ComPtr<ID3DBlob> root_blob, shader_blob, errors;
                RequirePool(SUCCEEDED(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors)),
                            "VIEW root serialization failed");
                RequirePool(SUCCEEDED(device->CreateRootSignature(0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&_root))),
                            "VIEW root creation failed");
                const auto compiled = D3DCompile(source, std::strlen(source), "RhiViewIntegrationOracle", nullptr, nullptr, "main", "cs_5_1", 0, 0,
                                                 &shader_blob, &errors);
                if (FAILED(compiled)) throw std::runtime_error(errors ? static_cast<const char *>(errors->GetBufferPointer()) : "VIEW shader compile failed");
                D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
                pipeline.pRootSignature = _root.Get();
                pipeline.CS = {shader_blob->GetBufferPointer(), shader_blob->GetBufferSize()};
                RequirePool(SUCCEEDED(device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&_pipeline))), "VIEW compute PSO creation failed");
            }
            void Set(RHI::DX12::D3DCommandBuffer *command, ID3D12Resource *output) const
            {
                command->RetainPipelineObject(_root.Get());
                command->SetComputePipelineState(_pipeline.Get());
                command->NativeCmdList()->SetComputeRootSignature(_root.Get());
                command->NativeCmdList()->SetComputeRootUnorderedAccessView(1, output->GetGPUVirtualAddress());
            }
        };

        class Witness final : public IUnknown
        {
        public:
            explicit Witness(std::shared_ptr<std::atomic<bool>> retired) : _retired(std::move(retired)) {}
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **result) final
            {
                if (!result) return E_POINTER;
                *result = id == __uuidof(IUnknown) ? static_cast<IUnknown *>(this) : nullptr;
                if (!*result) return E_NOINTERFACE;
                AddRef(); return S_OK;
            }
            ULONG STDMETHODCALLTYPE AddRef() final { return ++_references; }
            ULONG STDMETHODCALLTYPE Release() final
            {
                const auto remaining = --_references;
                if (!remaining) { *_retired = true; delete this; }
                return remaining;
            }
        private:
            std::atomic<ULONG> _references{1};
            std::shared_ptr<std::atomic<bool>> _retired;
        };

        inline RHI::DX12::D3DResource CreateOutput(ID3D12Device *device)
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> resource;
            RequirePool(static_cast<bool>(RHI::DX12::CreateCommittedBuffer(device,
                {256, RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource, RHI::EMemoryUsage::kGpuOnly}, resource.GetAddressOf())),
                "VIEW output resource creation failed");
            RHI::DX12::D3DResource output(std::move(resource));
            // This executable has a separate inline native-ID source from Engine_d.dll; keep fixture identities disjoint.
            output._state_id = {0xF9000001u, 1u};
            return output;
        }
    }

    inline void RunViewIntegrationValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        namespace dx = RHI::DX12;
        auto &context = Render::GraphicsContext::Get();
        auto &native_context = static_cast<dx::D3DContext &>(context);
        auto *device = native_context.GetDevice();
        auto *descriptor_allocator = native_context.ValidationDescriptorAllocator();
        std::ofstream observations(directory / "view-integration.csv");
        observations << "case,check,result\n";
        u32 checks = 0;
        const auto check = [&](bool valid, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        const auto rejects = [&](auto &&operation, const char *name)
        {
            bool rejected = false;
            try { operation(); } catch (const std::invalid_argument &) { rejected = true; }
            check(rejected, name);
        };

        auto texture = Render::RenderTexture::Create(8, 8, "M9 exact texture views", Render::ERenderTargetFormat::kRGBAFloat, true, true, true);
        context.CreateResourceSync(texture.get());
        auto *native_texture = static_cast<dx::D3DRenderTexture *>(texture.get());
        const auto resource_desc = texture->GetPhysicalTextureDesc();
        check(resource_desc._mip_levels == 4, "VIEW-01 legacy selector boundary fixture has four mips");
        rejects([&] { (void)texture->CalculateViewIndex(Render::Texture::kSRV, 0, 2500); },
                "VIEW-01 legacy SRV selector cannot cross into another view-type partition");
        rejects([&] { (void)texture->CalculateViewIndex(Render::Texture::kSRV, 3, 2499); },
                "VIEW-01 legacy explicit SRV selector cannot alias reserved main SRV 9999");
        rejects([&] { (void)texture->CalculateViewIndex(Render::Texture::kRTV, 0, 2500); },
                "VIEW-01 legacy RTV selector cannot cross its ten-thousand-entry partition");
        rejects([&] { (void)texture->CalculateViewIndex(Render::Texture::kSRV, static_cast<Render::ECubemapFace>(255), 0, 0); },
                "VIEW-02 legacy cube selector rejects invalid face without wrapping its index");
        auto sampled = RHI::DefaultTextureViewDesc(resource_desc);
        const auto public_handle = texture->GetOrCreateTextureView(sampled);
        check(public_handle.IsValid() && texture->IsTextureViewValid(public_handle), "VIEW-09 wrapper returns valid structured handle");
        check(texture->GetOrCreateTextureView(sampled) == public_handle, "VIEW-09 wrapper repeated request returns same handle");
        dx::D3DTextureViewCache cache(true);
        auto *entry = cache.GetOrCreate(device, native_texture->Resource(), resource_desc, texture->Handle(), sampled);
        const auto main_handle = entry->_handle;
        for (unsigned index = 0; index < 64; ++index)
            check(cache.GetOrCreate(device, native_texture->Resource(), resource_desc, texture->Handle(), sampled) == entry,
                  "VIEW-09 repeated texture request does not allocate another descriptor");
        check(cache.Size() == 1, "VIEW-09 sixty-four repeats retain one cache entry");
        auto mip = sampled;
        mip._range._base_mip = 1;
        mip._range._mip_count = 1;
        auto *mip_entry = cache.GetOrCreate(device, native_texture->Resource(), resource_desc, texture->Handle(), mip);
        check(mip_entry != entry && mip_entry->_handle != main_handle && cache.Size() == 2,
              "VIEW-10 forced hash collision keeps different texture mip views distinct");
        check(entry->_native._srv.Texture2D.MipLevels == resource_desc._mip_levels && mip_entry->_native._srv.Texture2D.MostDetailedMip == 1,
              "VIEW-10 colliding entries retain their exact native mip descriptions");
        std::vector<std::future<bool>> futures;
        for (unsigned worker = 0; worker < 8; ++worker)
            futures.emplace_back(std::async(std::launch::async, [&]
            {
                for (unsigned index = 0; index < 128; ++index)
                    if (cache.GetOrCreate(device, native_texture->Resource(), resource_desc, texture->Handle(), mip) != mip_entry) return false;
                return true;
            }));
        for (auto &future : futures) check(future.get(), "VIEW-12 concurrent texture requests share exact immutable cache entry");
        check(cache.Size() == 2, "VIEW-12 concurrent texture hits allocate no descriptors");
        auto invalid = sampled;
        invalid._range._mip_count = UINT32_MAX;
        rejects([&] { cache.GetOrCreate(device, native_texture->Resource(), resource_desc, texture->Handle(), invalid); },
                "VIEW-01 invalid mip sentinel rejects before cache allocation");
        check(cache.Size() == 2, "VIEW-01 rejected texture request preserves cache count");
        auto foreign = main_handle;
        ++foreign._resource_generation;
        check(cache.Find(foreign, native_texture->Resource()) == nullptr, "VIEW-11 foreign registry generation cannot resolve cached view");
        foreign = main_handle;
        ++foreign._device_id;
        check(cache.Find(foreign, native_texture->Resource()) == nullptr, "VIEW-11 foreign device cannot resolve cached view");

        auto clear = Render::CommandBufferPool::Get("M9 fixture clear");
        clear->SetRenderTarget(texture.get());
        clear->ClearRenderTarget(Color(.25f, .5f, .75f, 1.f));
        context.ExecuteCommandBufferSync(clear);
        Render::CommandBufferPool::Release(clear);
        context.WaitForGpu();

        auto output = ViewIntegrationDetail::CreateOutput(device);
        auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        ViewIntegrationDetail::Shader texture_shader(device,
            "Texture2D<float4> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){"
            "float4 c=src.Load(int3(0,0,0));dst[0]=(uint)(c.r*100);dst[1]=(uint)(c.g*100);dst[2]=(uint)(c.b*100);dst[3]=(uint)(c.a*100);}");
        auto command = Render::RHICommandBufferPool::Get("M9 immutable texture view fence");
        auto *recording = static_cast<dx::D3DCommandBuffer *>(command.get());
        texture_shader.Set(recording, output.Get());
        recording->RequireState(output, Render::EResourceState::kUnorderedAccess);
        check(cache.Bind(main_handle, native_texture->Resource(), recording, 0, true), "VIEW-12 cached texture binds through production descriptor lease");
        recording->NativeCmdList()->Dispatch(1, 1, 1);
        recording->RequireState(output, Render::EResourceState::kCopySource);
        recording->RetainResource(readback.Get());
        recording->NativeCmdList()->CopyBufferRegion(readback.Get(), 0, output.Get(), 0, 16);
        const auto retired = std::make_shared<std::atomic<bool>>(false);
        constexpr GUID kWitnessKey{0xb4a81492, 0xdf05, 0x45ba, {0xb9, 0x6a, 0x92, 0x73, 0x10, 0xec, 0x75, 0x41}};
        auto *witness = new ViewIntegrationDetail::Witness(retired);
        const auto attached = native_texture->Resource()->SetPrivateDataInterface(kWitnessKey, witness);
        witness->Release();
        check(SUCCEEDED(attached), "VIEW-12 native lifetime witness attached");
        {
            QueueGate gate(device, native_context.GetValidationQueue());
            const auto submitted = context.ExecuteRHICommandBuffers({command.get()});
            check(context.GetFenceValueGPU() < submitted && !gate.Expired(), "VIEW-12 actual queue fence remains incomplete");
            cache.Clear();
            context.CreateResourceSync(texture.get());
            check(!texture->IsTextureViewValid(public_handle), "VIEW-11 wrapper recreation invalidates its previous public handle");
            check(cache.Find(main_handle, native_texture->Resource()) == nullptr && cache.Size() == 0,
                  "VIEW-11 old cache handle cannot resolve replacement native resource");
            check(!retired->load(), "VIEW-12 old texture remains alive after cache clear and wrapper recreation before Fence");
            std::vector<dx::GPUVisibleDescriptorAllocation> pressure;
            for (unsigned index = 0; index < 64; ++index)
            {
                auto allocation = descriptor_allocator->Allocate(1);
                D3D12_SHADER_RESOURCE_VIEW_DESC null_view{};
                null_view.Format = DXGI_FORMAT_R32_FLOAT;
                null_view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                null_view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                null_view.Texture2D.MipLevels = 1;
                device->CreateShaderResourceView(nullptr, &null_view, std::get<0>(allocation.At(0)));
                allocation.MarkWritten();
                pressure.emplace_back(std::move(allocation));
            }
            check(!gate.Expired() && context.GetFenceValueGPU() < submitted && !retired->load(),
                  "VIEW-12 descriptor staging pressure does not release in-flight native resource");
            for (auto &allocation : pressure) descriptor_allocator->Free(std::move(allocation));
            gate.Release();
            context.WaitForGpu();
            check(!gate.Expired(), "VIEW-12 queue watchdog was not used");
        }
        std::array<u32, 4> texture_values{};
        void *mapped = nullptr;
        const D3D12_RANGE read_range{0, sizeof(texture_values)}, no_write{};
        check(SUCCEEDED(readback->Map(0, &read_range, &mapped)), "VIEW-12 completed texture result maps");
        std::memcpy(texture_values.data(), mapped, sizeof(texture_values));
        readback->Unmap(0, &no_write);
        check(texture_values == std::array<u32, 4>{25, 50, 75, 100}, "VIEW-12 exact GPU view values survive cache clear and resource recreation");
        command->ReleaseTrackedResources();
        Render::RHICommandBufferPool::Release(command);
        descriptor_allocator->ReleaseSpace();

        const RHI::BufferDesc buffer_desc{256, RHI::EBufferUsage::kShaderResource | RHI::EBufferUsage::kStorage |
                                          RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                          RHI::EMemoryUsage::kGpuOnly};
        auto buffer = Render::GPUBuffer::CreateSync(buffer_desc, "M9 buffer cache");
        context.WaitForGpu();
        auto *native_buffer = static_cast<dx::D3DGPUBuffer *>(buffer.get());
        native_buffer->DebugForceBufferViewHashCollisions(true);
        auto buffer_view = RHI::DefaultBufferViewDesc(buffer_desc);
        buffer_view._offset = 16;
        buffer_view._size = 32;
        const auto buffer_handle = buffer->GetOrCreateBufferView(buffer_view);
        const auto before_count = native_buffer->GetBufferViewCount();
        for (unsigned index = 0; index < 64; ++index)
            check(buffer->GetOrCreateBufferView(buffer_view) == buffer_handle, "VIEW-09 repeated buffer request returns same view");
        check(native_buffer->GetBufferViewCount() == before_count, "VIEW-09 buffer repeated requests allocate no descriptor");
        auto different = buffer_view;
        different._offset = 32;
        const auto other_buffer_handle = buffer->GetOrCreateBufferView(different);
        check(other_buffer_handle != buffer_handle && native_buffer->GetBufferViewCount() == before_count + 1,
              "VIEW-10 forced collision keeps different buffer ranges distinct");
        futures.clear();
        for (unsigned worker = 0; worker < 8; ++worker)
            futures.emplace_back(std::async(std::launch::async, [&]
            {
                for (unsigned index = 0; index < 128; ++index) if (buffer->GetOrCreateBufferView(buffer_view) != buffer_handle) return false;
                return true;
            }));
        for (auto &future : futures) check(future.get(), "VIEW-12 parallel buffer requests share exact cache handle");
        check(native_buffer->GetBufferViewCount() == before_count + 1, "VIEW-12 parallel buffer hits preserve cache size");
        different._offset = UINT64_MAX - 3;
        const auto before_reject = native_buffer->GetBufferViewCount();
        rejects([&] { buffer->GetOrCreateBufferView(different); }, "VIEW-07 overflowing buffer range rejects before cache allocation");
        check(native_buffer->GetBufferViewCount() == before_reject, "VIEW-07 rejected buffer view preserves cache size");
        context.CreateResourceSync(buffer.get());
        check(!buffer->IsBufferViewValid(buffer_handle), "VIEW-11 buffer native recreation invalidates previous public handle");
        rejects([&] { native_buffer->GetBufferViewDescriptor(buffer_handle); }, "VIEW-11 stale buffer descriptor lookup rejects explicitly");

        const std::array<u32, 8> buffer_values{11, 23, 37, 41, 53, 67, 79, 83};
        buffer->SetData(reinterpret_cast<const u8 *>(buffer_values.data()), sizeof(buffer_values));
        const auto immutable_buffer_handle = buffer->GetOrCreateBufferView(buffer_view);
        ViewIntegrationDetail::Shader buffer_shader(device,
            "ByteAddressBuffer src:register(t0);RWStructuredBuffer<uint> dst:register(u0);"
            "[numthreads(1,1,1)]void main(){dst[0]=src.Load(0);dst[1]=src.Load(8);}");
        auto buffer_command = Render::RHICommandBufferPool::Get("M9 immutable buffer view fence");
        auto *buffer_recording = static_cast<dx::D3DCommandBuffer *>(buffer_command.get());
        buffer_shader.Set(buffer_recording, output.Get());
        buffer_recording->RequireState(output, Render::EResourceState::kUnorderedAccess);
        Render::BindParams buffer_parameters{};
        buffer_parameters._is_compute_pipeline = true;
        buffer->BindBufferView(buffer_command.get(), immutable_buffer_handle, buffer_parameters);
        buffer_recording->NativeCmdList()->Dispatch(1, 1, 1);
        buffer_recording->RequireState(output, Render::EResourceState::kCopySource);
        buffer_recording->RetainResource(readback.Get());
        buffer_recording->NativeCmdList()->CopyBufferRegion(readback.Get(), 0, output.Get(), 0, 8);
        const auto buffer_retired = std::make_shared<std::atomic<bool>>(false);
        auto *buffer_witness = new ViewIntegrationDetail::Witness(buffer_retired);
        const auto buffer_attached = buffer->NativeResource().As<ID3D12Resource>()->SetPrivateDataInterface(kWitnessKey, buffer_witness);
        buffer_witness->Release();
        check(SUCCEEDED(buffer_attached), "VIEW-12 buffer native lifetime witness attached");
        {
            QueueGate gate(device, native_context.GetValidationQueue());
            const auto submitted = context.ExecuteRHICommandBuffers({buffer_command.get()});
            check(context.GetFenceValueGPU() < submitted && !gate.Expired(), "VIEW-12 buffer queue Fence remains incomplete");
            context.CreateResourceSync(buffer.get());
            check(!buffer->IsBufferViewValid(immutable_buffer_handle) && !buffer_retired->load(),
                  "VIEW-11/12 recreated buffer invalidates old handle while old native snapshot remains alive");
            gate.Release();
            context.WaitForGpu();
            check(!gate.Expired(), "VIEW-12 buffer gate watchdog was not used");
        }
        const D3D12_RANGE buffer_range{0, 8};
        check(SUCCEEDED(readback->Map(0, &buffer_range, &mapped)), "VIEW-12 buffer GPU result maps after exact Fence");
        std::array<u32, 2> observed_buffer{};
        std::memcpy(observed_buffer.data(), mapped, 8);
        readback->Unmap(0, &no_write);
        check(observed_buffer == std::array<u32, 2>{53, 79}, "VIEW-12 old buffer descriptor reads exact subrange after wrapper recreation");
        buffer_command->ReleaseTrackedResources();
        Render::RHICommandBufferPool::Release(buffer_command);

        const RHI::BufferDesc counter_desc{8192, RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource |
                                               RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kGpuOnly};
        auto counter = Render::GPUBuffer::CreateSync(counter_desc, "M9 independent counter");
        auto counted = RHI::DefaultBufferViewDesc(buffer_desc, RHI::EBufferViewType::kStorage, RHI::EBufferViewMode::kStructured);
        counted._stride = 4;
        counted._counter = {counter->Handle()._index, counter->Handle()._generation, 4096};
        const auto counted_handle = buffer->GetOrCreateBufferView(counted, counter.get());
        check(buffer->IsBufferViewValid(counted_handle) && buffer->GetOrCreateBufferView(counted, counter.get()) == counted_handle,
              "VIEW-08 independent counter request caches exact resource identity");
        ++counted._counter._resource_generation;
        rejects([&] { buffer->GetOrCreateBufferView(counted, counter.get()); }, "VIEW-11 mismatched counter generation rejects");
        counted._counter._resource_generation = counter->Handle()._generation;
        counted._counter._offset = UINT64_MAX - 3;
        rejects([&] { buffer->GetOrCreateBufferView(counted, counter.get()); }, "VIEW-08 overflowing counter offset rejects");
        counted._counter._offset = 4096;
        auto *native_counter = static_cast<dx::D3DGPUBuffer *>(counter.get());
        const auto counter_retired = std::make_shared<std::atomic<bool>>(false);
        auto *counter_witness = new ViewIntegrationDetail::Witness(counter_retired);
        const auto counter_attached = counter->NativeResource().As<ID3D12Resource>()->SetPrivateDataInterface(kWitnessKey, counter_witness);
        counter_witness->Release();
        check(SUCCEEDED(counter_attached), "VIEW-08 counter native lifetime witness attached");
        auto counter_zero = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        const D3D12_RANGE no_counter_read{};
        check(SUCCEEDED(counter_zero->Map(0, &no_counter_read, &mapped)), "VIEW-08 counter initialization upload maps");
        std::memset(mapped, 0, 256);
        counter_zero->Unmap(0, nullptr);
        ViewIntegrationDetail::Shader counter_shader(device,
            "AppendStructuredBuffer<uint> src:register(u0);RWStructuredBuffer<uint> dst:register(u1);[numthreads(1,1,1)]void main(){"
            "src.Append(0x2468ace0);src.Append(0x13579bdf);dst[0]=1;}", D3D12_DESCRIPTOR_RANGE_TYPE_UAV);
        auto counter_command = Render::RHICommandBufferPool::Get("M9 independent counter snapshot fence");
        auto *counter_recording = static_cast<dx::D3DCommandBuffer *>(counter_command.get());
        counter_shader.Set(counter_recording, output.Get());
        counter_recording->RequireState(output, Render::EResourceState::kUnorderedAccess);
        counter_recording->RequireState(native_counter->Resource(), Render::EResourceState::kCopyDest);
        counter_recording->RetainResource(counter_zero.Get());
        counter_recording->NativeCmdList()->CopyBufferRegion(native_counter->GetD3DResource(), 4096, counter_zero.Get(), 0, 4);
        Render::BindParams counter_parameters{};
        counter_parameters._is_compute_pipeline = true;
        buffer->BindBufferView(counter_command.get(), counted_handle, counter_parameters);
        counter_recording->NativeCmdList()->Dispatch(1, 1, 1);
        counter_recording->RequireState(native_counter->Resource(), Render::EResourceState::kCopySource);
        buffer->RequireState(counter_command.get(), Render::EResourceState::kCopySource);
        counter_recording->RetainResource(readback.Get());
        counter_recording->NativeCmdList()->CopyBufferRegion(readback.Get(), 0, native_buffer->GetD3DResource(), 0, 8);
        counter_recording->NativeCmdList()->CopyBufferRegion(readback.Get(), 8, native_counter->GetD3DResource(), 4096, 4);
        {
            QueueGate gate(device, native_context.GetValidationQueue());
            const auto submitted = context.ExecuteRHICommandBuffers({counter_command.get()});
            check(context.GetFenceValueGPU() < submitted && !gate.Expired(), "VIEW-08 counter snapshot submission remains in flight");
            context.CreateResourceSync(counter.get());
            const auto replacement_counter_handle = buffer->GetOrCreateBufferView(counted, counter.get());
            check(replacement_counter_handle != counted_handle && !buffer->IsBufferViewValid(counted_handle) &&
                  buffer->IsBufferViewValid(replacement_counter_handle),
                  "VIEW-08 counter refresh invalidates old public handle while recorded work keeps its native snapshot");
            auto stale_command = Render::RHICommandBufferPool::Get("M9 stale counter view rejection");
            rejects([&] { buffer->BindBufferView(stale_command.get(), counted_handle, counter_parameters); },
                    "VIEW-11 refreshed counter view rejects old public handle at actual bind boundary");
            Render::RHICommandBufferPool::Release(stale_command);
            check(!counter_retired->load(), "VIEW-08 old counter retained while owning view and GPU command remain alive");
            gate.Release();
            context.WaitForGpu();
            check(!gate.Expired(), "VIEW-08 counter queue watchdog not used");
        }
        const D3D12_RANGE counter_range{0, 12};
        check(SUCCEEDED(readback->Map(0, &counter_range, &mapped)), "VIEW-08 counter snapshot readback maps after Fence");
        std::array<u32, 3> counter_values{};
        std::memcpy(counter_values.data(), mapped, 12);
        readback->Unmap(0, &no_write);
        check(counter_values == std::array<u32, 3>{0x2468ace0, 0x13579bdf, 2},
              "VIEW-08 independent counter/data GPU contents survive counter wrapper recreation");
        counter_command->ReleaseTrackedResources();
        Render::RHICommandBufferPool::Release(counter_command);
        auto previous_counter_handle = buffer->GetOrCreateBufferView(counted, counter.get());
        const auto counter_view_count = native_buffer->GetBufferViewCount();
        for (unsigned iteration = 0; iteration < 32; ++iteration)
        {
            context.CreateResourceSync(counter.get());
            const auto refreshed = buffer->GetOrCreateBufferView(counted, counter.get());
            check(native_buffer->GetBufferViewCount() == counter_view_count && refreshed._view_index == previous_counter_handle._view_index,
                  "VIEW-12 counter recreate refreshes the same descriptor cache slot without unbounded entries");
            check(refreshed._view_generation > previous_counter_handle._view_generation &&
                  !buffer->IsBufferViewValid(previous_counter_handle) && buffer->IsBufferViewValid(refreshed),
                  "VIEW-11 counter refresh advances slot generation and invalidates preceding handle");
            previous_counter_handle = refreshed;
        }
        context.CreateResourceSync(buffer.get());

        const RHI::BufferDesc uniform_desc{13, RHI::EBufferUsage::kUniform, RHI::EMemoryUsage::kCpuUpload};
        auto uniform_buffer = Render::GPUBuffer::CreateSync(uniform_desc, "M9 thirteen-byte explicit CBV");
        auto *uniform_native = uniform_buffer->NativeResource().As<ID3D12Resource>();
        check(uniform_native->GetDesc().Width == 256, "VIEW-08 thirteen logical CBV bytes allocate 256 native bytes");
        const std::array<u32, 3> uniform_values{0x12345678, 11, 29};
        const D3D12_RANGE no_read{}, written{0, sizeof(uniform_values)};
        check(SUCCEEDED(uniform_native->Map(0, &no_read, &mapped)), "VIEW-08 explicit CBV maps CPU upload allocation");
        std::memcpy(mapped, uniform_values.data(), sizeof(uniform_values));
        uniform_native->Unmap(0, &written);
        const auto uniform_view = RHI::DefaultBufferViewDesc(uniform_desc, RHI::EBufferViewType::kConstant);
        const auto uniform_handle = uniform_buffer->GetOrCreateBufferView(uniform_view);
        ViewIntegrationDetail::Shader uniform_shader(device,
            "cbuffer src:register(b0){uint4 value;}RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){dst[0]=value.x;}",
            D3D12_DESCRIPTOR_RANGE_TYPE_CBV);
        auto uniform_command = Render::RHICommandBufferPool::Get("M9 explicit CPU upload CBV binding");
        auto *uniform_recording = static_cast<dx::D3DCommandBuffer *>(uniform_command.get());
        uniform_shader.Set(uniform_recording, output.Get());
        uniform_recording->RequireState(output, Render::EResourceState::kUnorderedAccess);
        Render::BindParams uniform_parameters{};
        uniform_parameters._is_compute_pipeline = true;
        uniform_buffer->BindBufferView(uniform_command.get(), uniform_handle, uniform_parameters);
        uniform_recording->NativeCmdList()->Dispatch(1, 1, 1);
        uniform_recording->RequireState(output, Render::EResourceState::kCopySource);
        uniform_recording->RetainResource(readback.Get());
        uniform_recording->NativeCmdList()->CopyBufferRegion(readback.Get(), 0, output.Get(), 0, 4);
        const auto uniform_submitted = context.ExecuteRHICommandBuffers({uniform_command.get()});
        context.WaitForFence(uniform_submitted);
        const D3D12_RANGE uniform_range{0, 4};
        check(SUCCEEDED(readback->Map(0, &uniform_range, &mapped)), "VIEW-08 explicit CBV GPU result maps after Fence");
        u32 uniform_value;
        std::memcpy(&uniform_value, mapped, 4);
        readback->Unmap(0, &no_write);
        check(uniform_value == uniform_values[0], "VIEW-08 new native command binds explicit CPU upload CBV snapshot and reads exact value");
        Render::RHICommandBufferPool::Release(uniform_command);

        const RHI::BufferDesc upload_desc{256, RHI::EBufferUsage::kShaderResource, RHI::EMemoryUsage::kCpuUpload};
        auto upload_buffer = Render::GPUBuffer::CreateSync(upload_desc, "M9 explicit upload version");
        const auto upload_view = RHI::DefaultBufferViewDesc(upload_desc);
        const auto upload_handle = upload_buffer->GetOrCreateBufferView(upload_view);
        const std::array<u32, 4> update{5, 11, 17, 23};
        upload_buffer->SetData(reinterpret_cast<const u8 *>(update.data()), sizeof(update));
        auto version_command = Render::RHICommandBufferPool::Get("M9 upload native-version rejection");
        Render::BindParams parameters{};
        parameters._is_compute_pipeline = true;
        parameters._slot = 0;
        static_cast<dx::D3DCommandBuffer *>(version_command.get())->EnsureBufferVersion(
            static_cast<dx::D3DGPUBuffer *>(upload_buffer.get()), upload_buffer->CurrentDataVersion());
        rejects([&] { upload_buffer->BindBufferView(version_command.get(), upload_handle, parameters); },
                "VIEW-11 immutable upload data version cannot silently retarget an old explicit view handle");
        Render::RHICommandBufferPool::Release(version_command);
        context.EndFrame();
        context.WaitForGpu();
        descriptor_allocator->ReleaseSpace();
        check(retired->load(), "VIEW-12 old native resource retires after exact Fence and command references release");
        check(buffer_retired->load(), "VIEW-12 old buffer native retires after exact Fence and command references release");
        check(counter_retired->load(), "VIEW-08 old counter retires after owning view cache clears and command Fence completes");
        std::ofstream(directory / "view-integration.json") << "{\"status\":\"PASS\",\"checks\":" << checks
            << ",\"threads_per_resource\":8,\"concurrent_hits_per_resource\":1024,\"gated_recreates\":3,\"gpu_cases\":4,"
            << "\"coverage\":[\"VIEW-09\",\"VIEW-10\",\"VIEW-11\",\"VIEW-12\"],\"native_retired\":" << (retired->load() ? "true" : "false") << "}\n";
#else
        (void)directory;
        throw std::runtime_error("VIEW integration requires Debug");
#endif
    }
}
