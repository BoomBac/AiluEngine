#pragma once

#include "RhiGpuHeapProductionValidation.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <d3dcompiler.h>
#include <fstream>
#include <string>
#include <vector>

namespace Ailu::Tests::GpuHeapShapeValidation
{
    using Microsoft::WRL::ComPtr;

    struct ShapePayload
    {
        std::string _name;
        RHI::TextureDesc _desc;
        std::shared_ptr<Render::Texture> _texture;
        bool _legacy_preinitialized = false;
        std::vector<RHI::DX12::GpuAllocationInfo> _allocations;
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> _footprints;
        std::vector<UINT> _rows;
        std::vector<UINT64> _row_bytes;
        std::vector<std::vector<u8>> _expected_subresources;
        std::vector<u8> _expected_samples;
        UINT64 _total_bytes = 0u;
    };

    inline void Check(u32 &checks, bool valid, const char *message)
    {
        ++checks;
        GpuHeapProductionValidation::RequireProduction(valid, message);
    }

    inline u32 MipDimension(u32 value, u32 mip) { return (std::max)(1u, value >> mip); }

    inline std::vector<u8> MakeSubresourceBytes(u32 seed, u32 subresource, u32 row_bytes, u32 rows, u32 depth)
    {
        std::vector<u8> result(static_cast<size_t>(row_bytes) * rows * depth);
        for (u32 z = 0u; z < depth; ++z)
            for (u32 y = 0u; y < rows; ++y)
                for (u32 x = 0u; x < row_bytes / 4u; ++x)
                {
                    const u32 pixel = (z * rows + y) * (row_bytes / 4u) + x;
                    const u32 key = seed * 13u + subresource * 41u + pixel * 17u;
                    const size_t offset = static_cast<size_t>(pixel) * 4u;
                    result[offset + 0u] = static_cast<u8>((key + 3u) & 255u);
                    result[offset + 1u] = static_cast<u8>((key * 3u + 19u) & 255u);
                    result[offset + 2u] = static_cast<u8>((key * 7u + 37u) & 255u);
                    result[offset + 3u] = 255u;
                }
        return result;
    }

    inline void PrepareShape(RHI::DX12::D3DContext &context, RHI::RHIDevice &device, ShapePayload &shape, u32 seed, u32 &checks,
                             std::vector<GpuHeapProductionValidation::NativeAllocationRecord> &records, std::ofstream &allocation_csv,
                             std::ofstream &payload_log)
    {
        if (shape._legacy_preinitialized)
        {
            auto cube = Render::CubeMap::Create(8u, true, Render::ETextureFormat::kRGBA32, true, false);
            GpuHeapProductionValidation::RequireProduction(cube != nullptr, "legacy CubeMap factory failed to create its production wrapper");
            cube->Name(shape._name);
            for (u32 face = 1u; face <= 6u; ++face)
                for (u32 mip = 0u; mip < shape._desc._mip_levels; ++mip)
                {
                    const u32 width = MipDimension(shape._desc._extent._width, mip);
                    const u32 height = MipDimension(shape._desc._extent._height, mip);
                    auto bytes = MakeSubresourceBytes(seed, mip + (face - 1u) * shape._desc._mip_levels, width * 4u, height, 1u);
                    cube->SetPixelData(static_cast<Render::ECubemapFace>(face), bytes.data(), static_cast<u16>(mip));
                    Check(checks, cube->TryGetCpuMipData(static_cast<Render::ECubemapFace>(face), static_cast<u16>(mip)).size() == bytes.size(),
                          "legacy CubeMap CPU face/mip payload did not preserve its exact RGBA8 size");
                }
            cube->ApplySync();
            shape._texture = cube;
        }
        else
            shape._texture = device.CreateTexture(shape._desc, shape._name);
        auto *native = shape._texture ? shape._texture->NativeResource().As<ID3D12Resource>() : nullptr;
        Check(checks, native != nullptr, "shape factory did not materialize its production native texture");
        Check(checks, RHI::CanonicalTextureEqual(shape._texture->GetPhysicalTextureDesc(), shape._desc),
              "shape factory changed the canonical physical descriptor");

        const auto native_desc = native->GetDesc();
        const bool is_volume = shape._desc._dimension == RHI::ETextureDimension::k3D;
        const u32 expected_layers = is_volume ? 1u : shape._desc._array_layers;
        Check(checks, (native_desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D) == is_volume,
              "shape native dimension differs from its explicit array/volume kind");
        Check(checks,
              native_desc.MipLevels == shape._desc._mip_levels && native_desc.DepthOrArraySize == (is_volume ? shape._desc._extent._depth : expected_layers),
              "shape native mip/layer/depth values differ from the requested descriptor");
        if (shape._desc._cube_compatible)
            Check(checks, native_desc.DepthOrArraySize == 6u && shape._desc._cube_compatible, "cube resource did not preserve all six faces");

        auto &allocator = context.GpuMemoryAllocator();
        const bool placed_enabled = context.GpuMemoryAllocatorForCreation() != nullptr;
        GpuHeapProductionValidation::VerifyAllocation(allocator, native, shape._name.c_str(), RHI::DX12::EGpuHeapClass::kTexture, true, placed_enabled,
                                                      RHI::DX12::EGpuFallbackReason::kNone, records, checks, allocation_csv, payload_log,
                                                      shape._legacy_preinitialized);
        shape._allocations.push_back(records.back()._allocation);

        const u32 subresource_count = is_volume ? shape._desc._mip_levels : shape._desc._mip_levels * expected_layers;
        shape._footprints.resize(subresource_count);
        shape._rows.resize(subresource_count);
        shape._row_bytes.resize(subresource_count);
        shape._expected_subresources.resize(subresource_count);
        context.GetDevice()->GetCopyableFootprints(&native_desc, 0u, subresource_count, 0u, shape._footprints.data(), shape._rows.data(),
                                                   shape._row_bytes.data(), &shape._total_bytes);
        const u32 mip_levels = shape._desc._mip_levels;
        for (u32 layer = 0u; layer < expected_layers; ++layer)
            for (u32 mip = 0u; mip < mip_levels; ++mip)
            {
                const u32 subresource = is_volume ? mip : mip + layer * mip_levels;
                const u32 depth = is_volume ? MipDimension(shape._desc._extent._depth, mip) : 1u;
                Check(checks,
                      shape._rows[subresource] == MipDimension(shape._desc._extent._height, mip) &&
                              shape._row_bytes[subresource] == static_cast<u64>(MipDimension(shape._desc._extent._width, mip)) * 4u &&
                              shape._footprints[subresource].Footprint.Depth == depth,
                      "shape subresource footprint differs from independently derived mip/layer/depth dimensions");
                shape._expected_subresources[subresource] =
                        MakeSubresourceBytes(seed, subresource, shape._row_bytes[subresource], shape._rows[subresource], depth);
            }

        for (u32 mip = 0u; mip < mip_levels; ++mip)
        {
            const u32 item_count = is_volume ? MipDimension(shape._desc._extent._depth, mip) : expected_layers;
            for (u32 item = 0u; item < item_count; ++item)
            {
                const u32 subresource = is_volume ? mip : mip + item * mip_levels;
                const auto &expected = shape._expected_subresources[subresource];
                const u64 sample_offset = is_volume ? static_cast<u64>(item) * shape._row_bytes[subresource] * shape._rows[subresource] : 0u;
                shape._expected_samples.insert(shape._expected_samples.end(), expected.begin() + sample_offset, expected.begin() + sample_offset + 4u);
            }
        }
    }

    inline void UploadEverySubresource(RHI::DX12::D3DContext &context, ShapePayload &shape)
    {
        auto upload = GpuHeapProductionValidation::CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, shape._total_bytes);
        std::vector<u8> packed(static_cast<size_t>(shape._total_bytes), 0u);
        for (u32 subresource = 0u; subresource < shape._footprints.size(); ++subresource)
        {
            const auto &footprint = shape._footprints[subresource];
            const auto &expected = shape._expected_subresources[subresource];
            const u32 row_bytes = static_cast<u32>(shape._row_bytes[subresource]);
            for (u32 z = 0u; z < footprint.Footprint.Depth; ++z)
                for (u32 row = 0u; row < shape._rows[subresource]; ++row)
                    std::memcpy(packed.data() + footprint.Offset + (static_cast<u64>(z) * shape._rows[subresource] + row) * footprint.Footprint.RowPitch,
                                expected.data() + (static_cast<u64>(z) * shape._rows[subresource] + row) * row_bytes, row_bytes);
        }
        GpuHeapProductionValidation::FillUploadBuffer(upload.Get(), packed.data(), shape._total_bytes);
        auto command = Render::RHICommandBufferPool::Get("M4 GPU heap shape texture upload");
        auto *recording = static_cast<RHI::DX12::D3DCommandBuffer *>(command.get());
        recording->RetainResource(upload.Get());
        shape._texture->RequireState(command.get(), Render::EResourceState::kCopyDest);
        auto *native = shape._texture->NativeResource().As<ID3D12Resource>();
        for (u32 subresource = 0u; subresource < shape._footprints.size(); ++subresource)
        {
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = upload.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = shape._footprints[subresource];
            destination.pResource = native;
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.SubresourceIndex = subresource;
            recording->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
        }
        Render::GraphicsContext::Get().ExecuteRHICommandBuffer(command.get());
        Render::RHICommandBufferPool::Release(command);
        const u64 submitted = Render::GraphicsContext::Get().GetFenceValueCPU();
        Render::GraphicsContext::Get().WaitForFence(submitted);
        GpuHeapProductionValidation::RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= submitted,
                                                       "shape upload completed before the actual production queue fence");
    }

    inline void ComputeSampleEveryMipItem(RHI::DX12::D3DContext &context, RHI::RHIDevice &device, ShapePayload &shape, u32 &checks,
                                          const std::filesystem::path &directory)
    {
        const bool is_volume = shape._desc._dimension == RHI::ETextureDimension::k3D;
        const char *shader_source = is_volume ? "Texture3D<float4> source_texture:register(t0);RWByteAddressBuffer output_buffer:register(u0);"
                                                "cbuffer Params:register(b0){uint mip;uint count;uint output_base;uint unused;}"
                                                "[numthreads(64,1,1)]void main(uint3 id:SV_DispatchThreadID){if(id.x>=count)return;"
                                                "float4 c=source_texture.Load(int4(0,0,id.x,mip));uint4 b=(uint4)round(saturate(c)*255.0);"
                                                "uint p=b.x|(b.y<<8)|(b.z<<16)|(b.w<<24);output_buffer.Store((output_base+id.x)*4,p);}"
                                              : "Texture2DArray<float4> source_texture:register(t0);RWByteAddressBuffer output_buffer:register(u0);"
                                                "cbuffer Params:register(b0){uint mip;uint count;uint output_base;uint unused;}"
                                                "[numthreads(64,1,1)]void main(uint3 id:SV_DispatchThreadID){if(id.x>=count)return;"
                                                "float4 c=source_texture.Load(int4(0,0,id.x,mip));uint4 b=(uint4)round(saturate(c)*255.0);"
                                                "uint p=b.x|(b.y<<8)|(b.z<<16)|(b.w<<24);output_buffer.Store((output_base+id.x)*4,p);}";

        ComPtr<ID3DBlob> root_blob, shader_blob, errors;
        const D3D12_DESCRIPTOR_RANGE ranges[2]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, 0u}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1u, 0u, 0u, 0u}};
        D3D12_ROOT_PARAMETER parameters[3]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable = {1u, &ranges[0]};
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants = {0u, 0u, 4u};
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[2].DescriptorTable = {1u, &ranges[1]};
        D3D12_ROOT_SIGNATURE_DESC root_desc{3u, parameters, 0u, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        GpuHeapProductionValidation::RequireProduction(SUCCEEDED(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors)),
                                                       "shape compute root signature serialization failed");
        ComPtr<ID3D12RootSignature> root;
        GpuHeapProductionValidation::RequireProduction(
                SUCCEEDED(context.GetDevice()->CreateRootSignature(0u, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&root))),
                "shape compute root signature creation failed");
        GpuHeapProductionValidation::RequireProduction(SUCCEEDED(D3DCompile(shader_source, std::strlen(shader_source), "GpuHeapShapeSample", nullptr, nullptr,
                                                                            "main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0u, &shader_blob, &errors)),
                                                       "shape sample compute shader compilation failed");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc{};
        pipeline_desc.pRootSignature = root.Get();
        pipeline_desc.CS = {shader_blob->GetBufferPointer(), shader_blob->GetBufferSize()};
        ComPtr<ID3D12PipelineState> pipeline;
        GpuHeapProductionValidation::RequireProduction(SUCCEEDED(context.GetDevice()->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline))),
                                                       "shape sample compute pipeline creation failed");

        const u32 sample_words = static_cast<u32>(shape._expected_samples.size() / 4u);
        const RHI::BufferDesc output_desc{sample_words * 4u, RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                          RHI::EMemoryUsage::kGpuOnly};
        auto output_resource = device.CreateBuffer(output_desc, shape._name + " compute sample output");
        auto *output = dynamic_cast<RHI::DX12::D3DGPUBuffer *>(output_resource.get());
        GpuHeapProductionValidation::RequireProduction(output != nullptr, "shape compute sample output is not the production DX12 buffer wrapper");
        D3D12_DESCRIPTOR_HEAP_DESC descriptor_desc{};
        descriptor_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        descriptor_desc.NumDescriptors = 2u;
        descriptor_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        ComPtr<ID3D12DescriptorHeap> descriptor_heap;
        GpuHeapProductionValidation::RequireProduction(SUCCEEDED(context.GetDevice()->CreateDescriptorHeap(&descriptor_desc, IID_PPV_ARGS(&descriptor_heap))),
                                                       "shape compute descriptor heap creation failed");
        const UINT stride = context.GetDevice()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (is_volume)
        {
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            srv.Texture3D.MipLevels = shape._desc._mip_levels;
        }
        else
        {
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            srv.Texture2DArray.MipLevels = shape._desc._mip_levels;
            srv.Texture2DArray.ArraySize = shape._desc._array_layers;
        }
        auto *native_texture = shape._texture->NativeResource().As<ID3D12Resource>();
        context.GetDevice()->CreateShaderResourceView(native_texture, &srv, descriptor_heap->GetCPUDescriptorHandleForHeapStart());
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = DXGI_FORMAT_R32_TYPELESS;
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Buffer.NumElements = sample_words;
        uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
        auto uav_cpu = descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        uav_cpu.ptr += stride;
        context.GetDevice()->CreateUnorderedAccessView(output->Resource().Get(), nullptr, &uav, uav_cpu);
        auto readback = GpuHeapProductionValidation::CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, sample_words * 4u);

        auto command = Render::RHICommandBufferPool::Get("M4 GPU heap shape compute sample/readback");
        auto *recording = static_cast<RHI::DX12::D3DCommandBuffer *>(command.get());
        recording->RetainPipelineObject(root.Get());
        recording->RetainPipelineObject(pipeline.Get());
        recording->RetainResource(readback.Get());
        shape._texture->RequireState(command.get(), Render::EResourceState::kNonPixelShaderResource);
        output_resource->RequireState(command.get(), Render::EResourceState::kUnorderedAccess);
        ID3D12DescriptorHeap *heaps[] = {descriptor_heap.Get()};
        auto *list = recording->NativeCmdList();
        list->SetDescriptorHeaps(1u, heaps);
        list->SetComputeRootSignature(root.Get());
        recording->SetComputePipelineState(pipeline.Get());
        auto srv_gpu = descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        list->SetComputeRootDescriptorTable(0u, srv_gpu);
        auto uav_gpu = srv_gpu;
        uav_gpu.ptr += stride;
        list->SetComputeRootDescriptorTable(2u, uav_gpu);
        u32 output_offset = 0u;
        for (u32 mip = 0u; mip < shape._desc._mip_levels; ++mip)
        {
            const u32 count = is_volume ? MipDimension(shape._desc._extent._depth, mip) : shape._desc._array_layers;
            const u32 constants[] = {mip, count, output_offset, 0u};
            list->SetComputeRoot32BitConstants(1u, 4u, constants, 0u);
            list->Dispatch((count + 63u) / 64u, 1u, 1u);
            output_offset += count;
        }
        output_resource->UavBarrier(command.get());
        output_resource->RequireState(command.get(), Render::EResourceState::kCopySource);
        recording->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, output->Resource().Get(), 0u, sample_words * 4u);
        Render::GraphicsContext::Get().ExecuteRHICommandBuffer(command.get());
        Render::RHICommandBufferPool::Release(command);
        const u64 submitted = Render::GraphicsContext::Get().GetFenceValueCPU();
        Render::GraphicsContext::Get().WaitForFence(submitted);
        GpuHeapProductionValidation::RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= submitted,
                                                       "shape compute sample readback preceded its actual queue fence");
        std::vector<u8> actual(shape._expected_samples.size());
        const D3D12_RANGE read_range{0u, actual.size()}, no_write{0u, 0u};
        u8 *mapped = nullptr;
        GpuHeapProductionValidation::RequireProduction(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))),
                                                       "shape compute readback Map failed");
        std::memcpy(actual.data(), mapped, actual.size());
        readback->Unmap(0u, &no_write);
        std::ofstream csv(directory / (shape._name + "-sample-compute.csv"));
        csv << "index,expected_rgba,actual_rgba\n";
        bool matches = actual == shape._expected_samples;
        for (u32 index = 0u; index < sample_words; ++index)
        {
            const u32 byte = index * 4u;
            csv << index << ',' << static_cast<u32>(shape._expected_samples[byte]) << ':' << static_cast<u32>(shape._expected_samples[byte + 1u]) << ':'
                << static_cast<u32>(shape._expected_samples[byte + 2u]) << ':' << static_cast<u32>(shape._expected_samples[byte + 3u]) << ','
                << static_cast<u32>(actual[byte]) << ':' << static_cast<u32>(actual[byte + 1u]) << ':' << static_cast<u32>(actual[byte + 2u]) << ':'
                << static_cast<u32>(actual[byte + 3u]) << '\n';
            ++checks;
        }
        GpuHeapProductionValidation::RequireProduction(matches, "shape Texture2DArray/Texture3D.Load returned different pattern bytes");
    }

    inline void ReadbackEverySubresource(RHI::DX12::D3DContext &context, ShapePayload &shape, u32 &checks, const std::filesystem::path &directory)
    {
        auto readback = GpuHeapProductionValidation::CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, shape._total_bytes);
        auto command = Render::RHICommandBufferPool::Get("M4 GPU heap shape texture readback");
        auto *recording = static_cast<RHI::DX12::D3DCommandBuffer *>(command.get());
        recording->RetainResource(readback.Get());
        shape._texture->RequireState(command.get(), Render::EResourceState::kCopySource);
        auto *native = shape._texture->NativeResource().As<ID3D12Resource>();
        for (u32 subresource = 0u; subresource < shape._footprints.size(); ++subresource)
        {
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = native;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = subresource;
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = shape._footprints[subresource];
            recording->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
        }
        shape._texture->RequireState(command.get(), Render::EResourceState::kCommon);
        Render::GraphicsContext::Get().ExecuteRHICommandBuffer(command.get());
        Render::RHICommandBufferPool::Release(command);
        const u64 submitted = Render::GraphicsContext::Get().GetFenceValueCPU();
        Render::GraphicsContext::Get().WaitForFence(submitted);
        GpuHeapProductionValidation::RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= submitted,
                                                       "shape texture readback preceded its actual queue fence");
        const D3D12_RANGE read_range{0u, static_cast<SIZE_T>(shape._total_bytes)}, no_write{0u, 0u};
        u8 *mapped = nullptr;
        GpuHeapProductionValidation::RequireProduction(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))),
                                                       "shape texture readback Map failed");
        const bool is_volume = shape._desc._dimension == RHI::ETextureDimension::k3D;
        const u32 layers = is_volume ? 1u : shape._desc._array_layers;
        std::ofstream csv(directory / (shape._name + "-all-subresources.csv"));
        csv << "shape,mip,layer_or_depth,y,x,expected_rgba,actual_rgba\n";
        bool matches = true;
        for (u32 layer = 0u; layer < layers; ++layer)
            for (u32 mip = 0u; mip < shape._desc._mip_levels; ++mip)
            {
                const u32 subresource = is_volume ? mip : mip + layer * shape._desc._mip_levels;
                const auto &footprint = shape._footprints[subresource];
                const auto &expected = shape._expected_subresources[subresource];
                const u32 row_bytes = static_cast<u32>(shape._row_bytes[subresource]);
                for (u32 z = 0u; z < footprint.Footprint.Depth; ++z)
                    for (u32 y = 0u; y < shape._rows[subresource]; ++y)
                        for (u32 x = 0u; x < row_bytes / 4u; ++x)
                        {
                            const u64 byte_offset = static_cast<u64>(z) * shape._rows[subresource] * row_bytes + static_cast<u64>(y) * row_bytes + x * 4u;
                            const auto *actual =
                                    mapped + footprint.Offset + (static_cast<u64>(z) * shape._rows[subresource] + y) * footprint.Footprint.RowPitch + x * 4u;
                            const auto *wanted = expected.data() + byte_offset;
                            matches &= std::memcmp(actual, wanted, 4u) == 0;
                            csv << shape._name << ',' << mip << ',' << (is_volume ? z : layer) << ',' << y << ',' << x << ',' << static_cast<u32>(wanted[0])
                                << ':' << static_cast<u32>(wanted[1]) << ':' << static_cast<u32>(wanted[2]) << ':' << static_cast<u32>(wanted[3]) << ','
                                << static_cast<u32>(actual[0]) << ':' << static_cast<u32>(actual[1]) << ':' << static_cast<u32>(actual[2]) << ':'
                                << static_cast<u32>(actual[3]) << '\n';
                            ++checks;
                        }
            }
        readback->Unmap(0u, &no_write);
        GpuHeapProductionValidation::RequireProduction(matches, "shape upload and exact all-mips/layers/depth readback differ");
    }

    inline u32 RunGpuHeapShapeValidation(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        auto &graphics = Render::GraphicsContext::Get();
        auto &context = static_cast<RHI::DX12::D3DContext &>(graphics);
        auto &device = graphics.Device();
        auto &allocator = context.GpuMemoryAllocator();
        const bool placed_enabled = context.GpuMemoryAllocatorForCreation() != nullptr;
        std::ofstream allocation_csv(directory / "shape-allocation-records.csv");
        std::ofstream payload_log(directory / "shape-payload-index.csv");
        allocation_csv << "name,id,heap_id,offset,size,alignment,heap_class,kind,reason,activated,width,height,layers,mips,samples,format,flags\n";
        payload_log << "case,index,expected,actual\n";
        std::vector<GpuHeapProductionValidation::NativeAllocationRecord> records;
        std::vector<ShapePayload> shapes(4u);
        shapes[0]._name = "array_rgba8";
        shapes[0]._desc = {RHI::ETextureDimension::k2D,
                           RHI::EPixelFormat::kRGBA8Unorm,
                           {8u, 8u, 1u},
                           3u,
                           4u,
                           1u,
                           RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination};
        shapes[1]._name = "cube_rgba8";
        shapes[1]._desc = {RHI::ETextureDimension::k2D,
                           RHI::EPixelFormat::kRGBA8Unorm,
                           {8u, 8u, 1u},
                           6u,
                           4u,
                           1u,
                           RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination};
        shapes[1]._desc._cube_compatible = true;
        shapes[2]._name = "volume_rgba8";
        shapes[2]._desc = {RHI::ETextureDimension::k3D,
                           RHI::EPixelFormat::kRGBA8Unorm,
                           {8u, 8u, 4u},
                           1u,
                           3u,
                           1u,
                           RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination};
        shapes[3]._name = "legacy_cube_rgba8";
        shapes[3]._desc = shapes[1]._desc;
        shapes[3]._legacy_preinitialized = true;
        u32 checks = 0u;
        const auto before = allocator.GetStats();
        for (u32 index = 0u; index < shapes.size(); ++index)
        {
            PrepareShape(context, device, shapes[index], seed + index * 97u, checks, records, allocation_csv, payload_log);
            if (!shapes[index]._legacy_preinitialized) UploadEverySubresource(context, shapes[index]);
            ComputeSampleEveryMipItem(context, device, shapes[index], checks, directory);
            ReadbackEverySubresource(context, shapes[index], checks, directory);
        }
        for (u32 left = 0u; left < records.size(); ++left)
            for (u32 right = left + 1u; right < records.size(); ++right)
            {
                const auto &a = records[left]._allocation;
                const auto &b = records[right]._allocation;
                Check(checks,
                      a._allocation_id != b._allocation_id &&
                              (a._heap_id != b._heap_id || a._offset + a._size <= b._offset || b._offset + b._size <= a._offset),
                      "simultaneously live shape texture allocations reused identity or overlapped in a shared heap");
            }
        for (auto &shape: shapes)
        {
            RHI::DX12::GpuAllocationInfo info;
            auto *native = shape._texture->NativeResource().As<ID3D12Resource>();
            Check(checks, allocator.TryGetAllocationInfo(native, info), "shape native allocation metadata disappeared during use");
            Check(checks,
                  placed_enabled ? info._kind == RHI::DX12::EGpuAllocationKind::kPlaced && info._activated
                                 : info._kind == RHI::DX12::EGpuAllocationKind::kCommitted && info._activated,
                  "shape texture allocation kind or first-use activation differs from startup mode");
        }
        const auto after = allocator.GetStats();
        Check(checks,
              placed_enabled ? after._activation_commit_count > before._activation_commit_count
                             : after._activation_commit_count == before._activation_commit_count,
              "shape mode activation counters differ from the committed/placed startup policy");
        if (placed_enabled)
            Check(checks, after._classes[static_cast<size_t>(RHI::DX12::EGpuHeapClass::kTexture)]._heap_count > 0u,
                  "shape workload did not use a shared texture backing Heap");
        std::ofstream(directory / "shape-payload-summary.json")
                << "{\"status\":\"PASS\",\"mode\":\"" << (placed_enabled ? "placed-enabled" : "committed-only") << "\",\"checks\":" << checks
                << ",\"shapes\":[\"2D array: 3 layers x 4 mips\","
                   "\"RHIDevice cube: 6 faces x 4 mips\",\"legacy CubeMap: 6 faces x 4 mips\",\"3D: 4-depth x 3 mips\"],"
                   "\"payload\":\"all subresources upload and byte-exact readback; Texture2DArray.Load/Texture3D.Load samples every mip layer/depth\"}\n";
        graphics.EndFrame();
        graphics.WaitForGpu();
        return checks;
#else
        (void) seed;
        (void) directory;
        throw std::runtime_error("GPU-HEAP-SHAPES requires a Debug build");
#endif
    }
}// namespace Ailu::Tests::GpuHeapShapeValidation
