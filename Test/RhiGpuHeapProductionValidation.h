#pragma once

#include "Framework/Common/Application.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/D3DTexture.h"
#include "RHI/Device.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "RhiFramePoolValidation.h"
#include "RhiGpuHeapTelemetryValidation.h"
#include <array>
#include <cstring>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

namespace Ailu::Tests
{
    namespace GpuHeapProductionValidation
    {
        using Microsoft::WRL::ComPtr;
        using namespace RHI::DX12;

        inline void RequireProduction(bool valid, const char *message)
        {
            if (!valid) std::cerr << "GPU-HEAP-PRODUCTION assertion: " << message << std::endl;
            RequirePool(valid, message);
        }

        struct NativeAllocationRecord
        {
            std::string _name;
            ComPtr<ID3D12Resource> _resource;
            RHI::DX12::GpuAllocationInfo _allocation{};
            D3D12_RESOURCE_DESC _desc{};
        };

        inline ComPtr<ID3D12Resource> CreateCpuBuffer(ID3D12Device *device, D3D12_HEAP_TYPE heap_type, u64 size)
        {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = heap_type;
            heap.CreationNodeMask = heap.VisibleNodeMask = 1u;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = size;
            desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1u;
            desc.SampleDesc.Count = 1u;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> result;
            const auto initial_state = heap_type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST;
            RequireProduction(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, initial_state, nullptr, IID_PPV_ARGS(&result))),
                              "production oracle staging resource creation failed");
            return result;
        }

        inline void FillUploadBuffer(ID3D12Resource *resource, const u8 *bytes, u64 size)
        {
            const D3D12_RANGE no_read{0u, 0u};
            u8 *mapped = nullptr;
            RequireProduction(SUCCEEDED(resource->Map(0u, &no_read, reinterpret_cast<void **>(&mapped))), "production oracle upload Map failed");
            std::memcpy(mapped, bytes, static_cast<size_t>(size));
            resource->Unmap(0u, nullptr);
        }

        inline std::vector<u8> MakeRgbaPayload(u32 seed, u32 pixel_count)
        {
            std::vector<u8> result(pixel_count * 4u);
            for (u32 pixel = 0u; pixel < pixel_count; ++pixel)
            {
                result[pixel * 4u + 0u] = static_cast<u8>((seed + pixel * 7u) & 255u);
                result[pixel * 4u + 1u] = static_cast<u8>((seed * 3u + pixel * 11u) & 255u);
                result[pixel * 4u + 2u] = static_cast<u8>((seed * 5u + pixel * 13u) & 255u);
                result[pixel * 4u + 3u] = 255u;
            }
            return result;
        }

        inline void VerifyAllocation(RHI::DX12::D3DGpuMemoryAllocator &allocator, ID3D12Resource *resource, const char *name,
                                     RHI::DX12::EGpuHeapClass heap_class, bool eligible, bool placed_enabled,
                                     RHI::DX12::EGpuFallbackReason expected_special_reason, std::vector<NativeAllocationRecord> &records, u32 &checks,
                                     std::ofstream &allocations, std::ofstream &payload_log, bool has_gpu_initialization = false)
        {
            auto fail = [&](bool valid, const char *message)
            {
                ++checks;
                if (!valid) payload_log << "ASSERT," << name << ',' << message << '\n' << std::flush;
                RequireProduction(valid, message);
            };
            fail(resource != nullptr, "production factory returned no native resource");
            RHI::DX12::GpuAllocationInfo info;
            fail(allocator.TryGetAllocationInfo(resource, info), "factory did not tag native allocation before publication");
            const auto desc = resource->GetDesc();
            fail(info._allocation_id != 0u, "factory allocation ID is missing or reused sentinel zero");
            if (info._kind == RHI::DX12::EGpuAllocationKind::kPlaced)
                fail(info._activated == has_gpu_initialization, "placed activation state differs from the factory GPU initialization contract");
            if (eligible && placed_enabled)
            {
                fail(info._kind == RHI::DX12::EGpuAllocationKind::kPlaced && info._fallback_reason == RHI::DX12::EGpuFallbackReason::kNone,
                     "eligible resource did not use its production Placed path");
                fail(info._heap_id != 0u && info._size != 0u && info._alignment != 0u && info._offset % info._alignment == 0u,
                     "Placed allocation identity, range size or API alignment is invalid");
            }
            else
            {
                fail(info._kind == RHI::DX12::EGpuAllocationKind::kCommitted, "committed-only or special resource was unexpectedly placed");
                if (eligible && !placed_enabled)
                    fail(info._fallback_reason == RHI::DX12::EGpuFallbackReason::kDisabled, "committed-only mode did not report the explicit disabled reason");
                else
                    fail(info._fallback_reason == expected_special_reason, "special resource did not report its explicit committed reason");
            }
            allocations << name << ',' << info._allocation_id << ',' << info._heap_id << ',' << info._offset << ',' << info._size << ',' << info._alignment
                        << ',' << static_cast<u32>(heap_class) << ',' << static_cast<u32>(info._kind) << ',' << static_cast<u32>(info._fallback_reason) << ','
                        << (info._activated ? 1 : 0) << ',' << desc.Width << ',' << desc.Height << ',' << desc.DepthOrArraySize << ',' << desc.MipLevels << ','
                        << desc.SampleDesc.Count << ',' << static_cast<u32>(desc.Format) << ',' << static_cast<u32>(desc.Flags) << '\n';
            NativeAllocationRecord record;
            record._name = name;
            record._resource = resource;
            record._allocation = info;
            record._desc = desc;
            records.push_back(std::move(record));
        }

        inline void VerifyPair(const NativeAllocationRecord &left, const NativeAllocationRecord &right, bool placed_enabled, u32 &checks,
                               std::ofstream &payload_log)
        {
            ++checks;
            const bool valid = left._allocation._allocation_id != right._allocation._allocation_id &&
                               (!placed_enabled || left._allocation._kind != RHI::DX12::EGpuAllocationKind::kPlaced ||
                                right._allocation._kind != RHI::DX12::EGpuAllocationKind::kPlaced ||
                                (left._allocation._heap_id == right._allocation._heap_id &&
                                 (left._allocation._offset + left._allocation._size <= right._allocation._offset ||
                                  right._allocation._offset + right._allocation._size <= left._allocation._offset)));
            if (!valid) payload_log << "ASSERT," << left._name << ',' << "same-class pair reused identity or overlapped\n" << std::flush;
            RequireProduction(valid, "same-compatible-class allocations reused identity or overlapping live ranges");
        }

        inline void RecordTextureUpload(RHI::DX12::D3DContext &context, Render::Texture &texture, ID3D12Resource *native, ID3D12Resource *upload,
                                        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT &footprint)
        {
            auto command = Render::RHICommandBufferPool::Get("M4 production texture upload");
            auto *d3d_command = static_cast<RHI::DX12::D3DCommandBuffer *>(command.get());
            texture.RequireState(command.get(), Render::EResourceState::kCopyDest);
            d3d_command->RetainResource(upload);
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = upload;
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = native;
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.SubresourceIndex = 0u;
            d3d_command->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
            Render::GraphicsContext::Get().ExecuteRHICommandBuffer(command.get());
            Render::RHICommandBufferPool::Release(command);
            const auto submitted = Render::GraphicsContext::Get().GetFenceValueCPU();
            Render::GraphicsContext::Get().WaitForFence(submitted);
            RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= submitted,
                              "texture upload returned before its production submission completed");
        }

        inline void RecordTextureReadback(RHI::DX12::D3DContext &context, Render::Texture &texture, ID3D12Resource *native, ID3D12Resource *readback,
                                          const D3D12_PLACED_SUBRESOURCE_FOOTPRINT &footprint)
        {
            auto command = Render::RHICommandBufferPool::Get("M4 production texture readback");
            auto *d3d_command = static_cast<RHI::DX12::D3DCommandBuffer *>(command.get());
            texture.RequireState(command.get(), Render::EResourceState::kCopySource);
            d3d_command->RetainResource(readback);
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = native;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = 0u;
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback;
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            d3d_command->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
            texture.RequireState(command.get(), Render::EResourceState::kCommon);
            Render::GraphicsContext::Get().ExecuteRHICommandBuffer(command.get());
            Render::RHICommandBufferPool::Release(command);
            const auto submitted = Render::GraphicsContext::Get().GetFenceValueCPU();
            Render::GraphicsContext::Get().WaitForFence(submitted);
            RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= submitted,
                              "texture readback mapped before its production submission completed");
        }

        inline void VerifyTexturePayload(RHI::DX12::D3DContext &context, Render::Texture &texture, const std::vector<u8> &expected, const char *label,
                                         u32 &checks, const std::filesystem::path &directory, std::ofstream &payload_log)
        {
            auto *device = context.GetDevice();
            auto *native = texture.NativeResource().As<ID3D12Resource>();
            RequireProduction(native != nullptr, "native texture payload oracle has no allocation");
            const auto native_desc = native->GetDesc();
            UINT rows = 0u;
            u64 row_bytes = 0u;
            u64 total_bytes = 0u;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            device->GetCopyableFootprints(&native_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &total_bytes);
            RequireProduction(rows == native_desc.Height && row_bytes == static_cast<u64>(native_desc.Width) * 4u,
                              "RGBA8 production texture footprint differs from the declared descriptor");
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, total_bytes);
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, total_bytes);
            std::vector<u8> packed(static_cast<size_t>(total_bytes), 0u);
            for (u32 row = 0u; row < rows; ++row)
                std::memcpy(packed.data() + footprint.Offset + row * footprint.Footprint.RowPitch, expected.data() + row * row_bytes,
                            static_cast<size_t>(row_bytes));
            FillUploadBuffer(upload.Get(), packed.data(), total_bytes);
            RecordTextureUpload(context, texture, native, upload.Get(), footprint);
            RecordTextureReadback(context, texture, native, readback.Get(), footprint);
            std::vector<u8> actual(expected.size(), 0u);
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(total_bytes)}, no_write{0u, 0u};
            u8 *mapped = nullptr;
            RequireProduction(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&mapped))), "production readback Map failed");
            for (u32 row = 0u; row < rows; ++row)
                std::memcpy(actual.data() + row * row_bytes, mapped + footprint.Offset + row * footprint.Footprint.RowPitch, static_cast<size_t>(row_bytes));
            readback->Unmap(0u, &no_write);
            std::ofstream csv(directory / (std::string(label) + "-texture-readback.csv"));
            csv << "case,index,expected,actual\n";
            bool matches = actual == expected;
            for (u32 index = 0u; index < actual.size(); ++index)
            {
                csv << label << ',' << index << ',' << static_cast<u32>(expected[index]) << ',' << static_cast<u32>(actual[index]) << '\n';
                ++checks;
            }
            if (!matches) payload_log << "ASSERT," << label << ",RGBA8 upload/copy/readback sentinel mismatch\n" << std::flush;
            RequireProduction(matches, "production texture upload/copy/readback sentinel mismatch");
        }

        inline void VerifyFramePoolTexturesInRenderGraph(RHI::DX12::D3DContext &context, RHI::DX12::D3DGpuMemoryAllocator &allocator,
                                                         const Render::TextureDesc &pool_desc, const std::vector<u8> &expected, bool placed_enabled,
                                                         std::vector<NativeAllocationRecord> &allocations, u32 &checks, const std::filesystem::path &directory,
                                                         std::ofstream &allocation_csv, std::ofstream &payload_log)
        {
            auto &pool = Render::FrameResourceManager::Get();
            auto pool_texture_a = pool.AllocTexture(pool_desc);
            auto pool_texture_b = pool.AllocTexture(pool_desc);
            RequireProduction(pool_texture_a._res != nullptr && pool_texture_b._res != nullptr && pool_texture_a._res != pool_texture_b._res,
                              "two active ordinary RenderGraph pool leases aliased one wrapper");

            auto *native_a = pool_texture_a._res->NativeResource().As<ID3D12Resource>();
            auto *native_b = pool_texture_b._res->NativeResource().As<ID3D12Resource>();
            RequireProduction(native_a && native_b, "ordinary FrameResourceManager pool textures lack native resources");
            VerifyAllocation(allocator, native_a, "frame_pool_texture_a", EGpuHeapClass::kTexture, true, placed_enabled, EGpuFallbackReason::kNone, allocations,
                             checks, allocation_csv, payload_log);
            VerifyAllocation(allocator, native_b, "frame_pool_texture_b", EGpuHeapClass::kTexture, true, placed_enabled, EGpuFallbackReason::kNone, allocations,
                             checks, allocation_csv, payload_log);
            VerifyPair(allocations[allocations.size() - 2u], allocations.back(), placed_enabled, checks, payload_log);

            const auto upload_texture = [&](Render::Texture *texture, ID3D12Resource *native)
            {
                UINT rows = 0u;
                u64 row_bytes = 0u;
                u64 total_bytes = 0u;
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
                const auto native_desc = native->GetDesc();
                context.GetDevice()->GetCopyableFootprints(&native_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &total_bytes);
                RequireProduction(rows == native_desc.Height && row_bytes == static_cast<u64>(native_desc.Width) * 4u,
                                  "RenderGraph pool upload footprint differs from its exact ordinary texture descriptor");
                auto upload = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, total_bytes);
                std::vector<u8> packed(static_cast<size_t>(total_bytes), 0u);
                for (u32 row = 0u; row < rows; ++row)
                    std::memcpy(packed.data() + footprint.Offset + row * footprint.Footprint.RowPitch, expected.data() + row * row_bytes,
                                static_cast<size_t>(row_bytes));
                FillUploadBuffer(upload.Get(), packed.data(), total_bytes);
                RecordTextureUpload(context, *texture, native, upload.Get(), footprint);
            };
            upload_texture(pool_texture_a._res, native_a);
            upload_texture(pool_texture_b._res, native_b);

            const auto copy_footprint = [&](ID3D12Resource *native, ID3D12Resource *readback, const char *label)
            {
                UINT row_count = 0u;
                u64 row_size = 0u;
                u64 total_bytes = 0u;
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
                const auto desc = native->GetDesc();
                context.GetDevice()->GetCopyableFootprints(&desc, 0u, 1u, 0u, &footprint, &row_count, &row_size, &total_bytes);
                RequireProduction(row_count == desc.Height && row_size == static_cast<u64>(desc.Width) * 4u,
                                  "RenderGraph pool footprint differs from its exact ordinary texture descriptor");
                return std::tuple<ID3D12Resource *, u64, u64, D3D12_PLACED_SUBRESOURCE_FOOTPRINT, const char *>{native, total_bytes, row_size, footprint,
                                                                                                                label};
            };

            auto readback_a = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, 2048u);
            auto readback_b = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, 2048u);
            const auto [resource_a, total_a, row_size_a, footprint_a, label_a] = copy_footprint(native_a, readback_a.Get(), "frame_pool_a");
            const auto [resource_b, total_b, row_size_b, footprint_b, label_b] = copy_footprint(native_b, readback_b.Get(), "frame_pool_b");
            (void) total_a;
            (void) total_b;

            Render::RDG::RenderGraph graph;
            // Handle zero is reserved by the existing graph contract.
            graph.CreateResource(Render::TextureDesc(1u, 1u, Render::ERenderTargetFormat::kRGBAFloat), "M4 reserved handle");
            const auto handle_a = graph.Import(pool_texture_a._res);
            const auto handle_b = graph.Import(pool_texture_b._res);
            graph.AddPass(
                    "M4 RenderGraph reads placed ordinary pool textures", Render::RDG::PassDesc{Render::RDG::EPassType::kCopy},
                    [handle_a](Render::RDG::RenderGraphBuilder &builder) { builder.Read(handle_a, Render::EResourceUsage::kCopySrc); },
                    [handle_a, resource_a, readback_a, footprint_a](Render::RDG::RenderGraph &render_graph, Render::CommandBuffer *command,
                                                                    const Render::RenderPassContext &)
                    {
                        auto *source_texture = render_graph.Resolve<Render::Texture>(handle_a);
                        RequireProduction(source_texture && source_texture->NativeResource().As<ID3D12Resource>() == resource_a,
                                          "RenderGraph imported pool texture A changed native identity");
                        command->RecordNativeCallback(
                                [resource_a, readback_a, footprint_a](Render::RHICommandBuffer *recording)
                                {
                                    auto *native_command = static_cast<RHI::DX12::D3DCommandBuffer *>(recording);
                                    native_command->RetainResource(readback_a.Get());
                                    D3D12_TEXTURE_COPY_LOCATION source{};
                                    source.pResource = resource_a;
                                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                                    D3D12_TEXTURE_COPY_LOCATION destination{};
                                    destination.pResource = readback_a.Get();
                                    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                                    destination.PlacedFootprint = footprint_a;
                                    native_command->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
                                });
                    });
            graph.AddPass(
                    "M4 RenderGraph reads second placed ordinary pool texture", Render::RDG::PassDesc{Render::RDG::EPassType::kCopy},
                    [handle_b](Render::RDG::RenderGraphBuilder &builder) { builder.Read(handle_b, Render::EResourceUsage::kCopySrc); },
                    [handle_b, resource_b, readback_b, footprint_b](Render::RDG::RenderGraph &render_graph, Render::CommandBuffer *command,
                                                                    const Render::RenderPassContext &)
                    {
                        auto *source_texture = render_graph.Resolve<Render::Texture>(handle_b);
                        RequireProduction(source_texture && source_texture->NativeResource().As<ID3D12Resource>() == resource_b,
                                          "RenderGraph imported pool texture B changed native identity");
                        command->RecordNativeCallback(
                                [resource_b, readback_b, footprint_b](Render::RHICommandBuffer *recording)
                                {
                                    auto *native_command = static_cast<RHI::DX12::D3DCommandBuffer *>(recording);
                                    native_command->RetainResource(readback_b.Get());
                                    D3D12_TEXTURE_COPY_LOCATION source{};
                                    source.pResource = resource_b;
                                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                                    D3D12_TEXTURE_COPY_LOCATION destination{};
                                    destination.pResource = readback_b.Get();
                                    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                                    destination.PlacedFootprint = footprint_b;
                                    native_command->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
                                });
                    });
            RequireProduction(graph.Compile(), "RenderGraph pool import/copy validation failed to compile");
            Render::RenderPassContext pass_context{};
            RequireProduction(graph.Execute(context, pass_context), "RenderGraph pool import/copy validation failed to execute");
            // Graph execution enqueues frontend packets; EndFrame performs their ordinary submission before taking the fence.
            Render::GraphicsContext::Get().EndFrame();
            const u64 graph_fence = Render::GraphicsContext::Get().GetFenceValueCPU();
            Render::GraphicsContext::Get().WaitForFence(graph_fence);
            RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= graph_fence, "RenderGraph pool readback Fence did not complete");

            const auto verify = [&](ID3D12Resource *readback, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT &footprint, u64 row_size, const char *label)
            {
                std::vector<u8> actual(expected.size());
                const D3D12_RANGE read_range{0u, 2048u}, no_write{0u, 0u};
                u8 *mapped = nullptr;
                RequireProduction(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))), "RenderGraph pool readback Map failed");
                for (u32 row = 0u; row < 4u; ++row)
                    std::memcpy(actual.data() + row * row_size, mapped + footprint.Offset + row * footprint.Footprint.RowPitch, static_cast<size_t>(row_size));
                readback->Unmap(0u, &no_write);
                std::ofstream csv(directory / (std::string(label) + "-rendergraph-pool-readback.csv"));
                csv << "case,index,expected,actual\n";
                bool matches = actual == expected;
                for (u32 index = 0u; index < actual.size(); ++index)
                {
                    csv << label << ',' << index << ',' << static_cast<u32>(expected[index]) << ',' << static_cast<u32>(actual[index]) << '\n';
                    ++checks;
                }
                RequireProduction(matches, "RenderGraph FrameResourceManager pool texture bytes differ from upload oracle");
            };
            verify(readback_a.Get(), footprint_a, row_size_a, label_a);
            verify(readback_b.Get(), footprint_b, row_size_b, label_b);
            graph.EndFrame();
            pool.FreeTexture(pool_texture_a);
            pool.FreeTexture(pool_texture_b);
        }

        inline void RecordBufferRoundTrip(RHI::DX12::D3DContext &context, RHI::DX12::D3DGPUBuffer &buffer, const std::vector<u8> &expected, const char *label,
                                          u32 &checks, const std::filesystem::path &directory, std::ofstream &payload_log)
        {
            auto *device = context.GetDevice();
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected.size());
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size());
            FillUploadBuffer(upload.Get(), expected.data(), expected.size());
            auto command = Render::RHICommandBufferPool::Get("M4 production buffer upload/readback");
            auto *d3d_command = static_cast<RHI::DX12::D3DCommandBuffer *>(command.get());
            const auto &resource = buffer.Resource();
            d3d_command->RetainResource(upload.Get());
            d3d_command->RetainResource(readback.Get());
            d3d_command->RequireState(resource, Render::EResourceState::kCopyDest);
            d3d_command->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload.Get(), 0u, expected.size());
            d3d_command->RequireState(resource, Render::EResourceState::kCopySource);
            d3d_command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, resource.Get(), 0u, expected.size());
            Render::GraphicsContext::Get().ExecuteRHICommandBuffer(command.get());
            Render::RHICommandBufferPool::Release(command);
            const auto submitted = Render::GraphicsContext::Get().GetFenceValueCPU();
            Render::GraphicsContext::Get().WaitForFence(submitted);
            RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= submitted,
                              "buffer oracle readback ran before the production Fence completed");
            std::vector<u8> actual(expected.size());
            const D3D12_RANGE range{0u, expected.size()}, no_write{0u, 0u};
            u8 *mapped = nullptr;
            RequireProduction(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&mapped))), "production buffer readback Map failed");
            std::memcpy(actual.data(), mapped, actual.size());
            readback->Unmap(0u, &no_write);
            std::ofstream csv(directory / (std::string(label) + "-buffer-readback.csv"));
            csv << "case,index,expected,actual\n";
            const bool matches = actual == expected;
            for (u32 index = 0u; index < actual.size(); ++index)
            {
                csv << label << ',' << index << ',' << static_cast<u32>(expected[index]) << ',' << static_cast<u32>(actual[index]) << '\n';
                ++checks;
            }
            if (!matches) payload_log << "ASSERT," << label << ",buffer upload/copy/readback sentinel mismatch\n" << std::flush;
            RequireProduction(matches, "production buffer upload/copy/readback sentinel mismatch");
        }

        struct SampleShader
        {
            ComPtr<ID3D12RootSignature> _root;
            ComPtr<ID3D12PipelineState> _pipeline;
        };

        inline SampleShader CreateSampleShader(ID3D12Device *device)
        {
            D3D12_DESCRIPTOR_RANGE ranges[2]{};
            ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, 0u};
            ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1u, 0u, 0u, 0u};
            D3D12_ROOT_PARAMETER parameters[2]{};
            for (u32 index = 0u; index < 2u; ++index)
            {
                parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                parameters[index].DescriptorTable.NumDescriptorRanges = 1u;
                parameters[index].DescriptorTable.pDescriptorRanges = &ranges[index];
                parameters[index].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            }
            D3D12_ROOT_SIGNATURE_DESC root_desc{2u, parameters, 0u, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
            ComPtr<ID3DBlob> serialized, errors, bytecode;
            RequireProduction(SUCCEEDED(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors)),
                              "production compute root signature serialization failed");
            SampleShader result;
            RequireProduction(
                    SUCCEEDED(device->CreateRootSignature(0u, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&result._root))),
                    "production compute root signature creation failed");
            constexpr const char *kShaderSource = "Texture2D<float4> source_texture : register(t0);"
                                                  "RWByteAddressBuffer output_buffer : register(u0);"
                                                  "[numthreads(4,4,1)] void main(uint3 id : SV_DispatchThreadID) {"
                                                  "float4 color = source_texture.Load(int3(id.xy,0));"
                                                  "uint4 bytes = (uint4)round(saturate(color) * 255.0);"
                                                  "uint packed = bytes.x | (bytes.y << 8) | (bytes.z << 16) | (bytes.w << 24);"
                                                  "output_buffer.Store((id.y * 4 + id.x) * 4, packed); }";
            RequireProduction(SUCCEEDED(D3DCompile(kShaderSource, std::strlen(kShaderSource), "GpuHeapProductionTextureSample", nullptr, nullptr, "main",
                                                   "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0u, &bytecode, &errors)),
                              "production texture sample shader compile failed");
            D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc{};
            pipeline_desc.pRootSignature = result._root.Get();
            pipeline_desc.CS = {bytecode->GetBufferPointer(), bytecode->GetBufferSize()};
            RequireProduction(SUCCEEDED(device->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&result._pipeline))),
                              "production texture sample compute PSO creation failed");
            return result;
        }

        inline std::pair<std::array<u32, 16>, std::array<u32, 16>>
        RunTextureLoadCompute(RHI::DX12::D3DContext &context, RHI::RHIDevice &device_service, Render::Texture &texture, ID3D12Resource *native_texture,
                              const std::vector<u8> &expected, bool placed_enabled, std::vector<NativeAllocationRecord> &allocations,
                              std::ofstream &allocation_csv, u32 &checks, const std::filesystem::path &directory, std::ofstream &payload_log)
        {
            const RHI::BufferDesc output_desc{expected.size(),
                                              RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                              RHI::EMemoryUsage::kGpuOnly};
            auto output_resource = device_service.CreateBuffer(output_desc, "M4 production sample output");
            auto *output = dynamic_cast<RHI::DX12::D3DGPUBuffer *>(output_resource.get());
            RequireProduction(output != nullptr, "RHIDevice compute output did not use the DX12 GPUBuffer production wrapper");
            VerifyAllocation(context.GpuMemoryAllocator(), output->Resource().Get(), "device_compute_output", EGpuHeapClass::kBuffer, true, placed_enabled,
                             EGpuFallbackReason::kNone, allocations, checks, allocation_csv, payload_log);
            RHI::DX12::GpuAllocationInfo output_info;
            RequireProduction(context.GpuMemoryAllocator().TryGetAllocationInfo(output->Resource().Get(), output_info),
                              "compute output did not retain native allocation metadata");
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            heap_desc.NumDescriptors = 2u;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            ComPtr<ID3D12DescriptorHeap> shader_heap;
            auto *native_device = context.GetDevice();
            RequireProduction(SUCCEEDED(native_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&shader_heap))),
                              "production sample descriptor heap creation failed");
            const UINT descriptor_stride = native_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
            srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv_desc.Texture2D.MipLevels = 1u;
            native_device->CreateShaderResourceView(native_texture, &srv_desc, shader_heap->GetCPUDescriptorHandleForHeapStart());
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
            uav_desc.Format = DXGI_FORMAT_R32_TYPELESS;
            uav_desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            uav_desc.Buffer.NumElements = static_cast<UINT>(expected.size() / sizeof(u32));
            uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
            auto uav_cpu = shader_heap->GetCPUDescriptorHandleForHeapStart();
            uav_cpu.ptr += descriptor_stride;
            native_device->CreateUnorderedAccessView(output->Resource().Get(), nullptr, &uav_desc, uav_cpu);
            const auto program = CreateSampleShader(native_device);
            auto readback = CreateCpuBuffer(native_device, D3D12_HEAP_TYPE_READBACK, expected.size());
            auto command = Render::RHICommandBufferPool::Get("M4 production upload/sample/readback");
            auto *d3d_command = static_cast<RHI::DX12::D3DCommandBuffer *>(command.get());
            d3d_command->RetainPipelineObject(program._root.Get());
            d3d_command->RetainPipelineObject(program._pipeline.Get());
            d3d_command->RetainResource(readback.Get());
            texture.RequireState(command.get(), Render::EResourceState::kNonPixelShaderResource);
            output_resource->RequireState(command.get(), Render::EResourceState::kUnorderedAccess);
            ID3D12DescriptorHeap *heaps[] = {shader_heap.Get()};
            auto *native_list = d3d_command->NativeCmdList();
            native_list->SetDescriptorHeaps(1u, heaps);
            native_list->SetComputeRootSignature(program._root.Get());
            d3d_command->SetComputePipelineState(program._pipeline.Get());
            auto gpu_start = shader_heap->GetGPUDescriptorHandleForHeapStart();
            native_list->SetComputeRootDescriptorTable(0u, gpu_start);
            gpu_start.ptr += descriptor_stride;
            native_list->SetComputeRootDescriptorTable(1u, gpu_start);
            native_list->Dispatch(1u, 1u, 1u);
            output_resource->UavBarrier(command.get());
            output_resource->RequireState(command.get(), Render::EResourceState::kCopySource);
            native_list->CopyBufferRegion(readback.Get(), 0u, output->Resource().Get(), 0u, expected.size());
            Render::GraphicsContext::Get().ExecuteRHICommandBuffer(command.get());
            Render::RHICommandBufferPool::Release(command);
            const u64 submitted = Render::GraphicsContext::Get().GetFenceValueCPU();
            Render::GraphicsContext::Get().WaitForFence(submitted);
            RequireProduction(Render::GraphicsContext::Get().GetFenceValueGPU() >= submitted,
                              "production compute output read before its actual submission completed");
            std::array<u32, 16> actual{}, expected_words{};
            for (u32 pixel = 0u; pixel < actual.size(); ++pixel)
            {
                const u32 offset = pixel * 4u;
                expected_words[pixel] = static_cast<u32>(expected[offset]) | (static_cast<u32>(expected[offset + 1u]) << 8u) |
                                        (static_cast<u32>(expected[offset + 2u]) << 16u) | (static_cast<u32>(expected[offset + 3u]) << 24u);
            }
            const D3D12_RANGE read_range{0u, expected.size()}, no_write{0u, 0u};
            u32 *mapped = nullptr;
            RequireProduction(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))), "production compute output Map failed");
            std::memcpy(actual.data(), mapped, expected.size());
            readback->Unmap(0u, &no_write);
            std::ofstream csv(directory / "production-texture-sample-compute.csv");
            csv << "pixel,expected,actual\n";
            bool matches = actual == expected_words;
            for (u32 pixel = 0u; pixel < actual.size(); ++pixel)
            {
                csv << pixel << ',' << expected_words[pixel] << ',' << actual[pixel] << '\n';
                ++checks;
            }
            if (!matches) payload_log << "ASSERT,compute_sample,texel-load sentinel mismatch\n" << std::flush;
            RequireProduction(matches, "production compute Texture2D::Load sentinel output mismatch");
            return {actual, expected_words};
        }
    }// namespace GpuHeapProductionValidation

    inline void RunGpuHeapProductionValidation(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace GpuHeapProductionValidation;
        using namespace Render;
        using namespace RHI::DX12;
        auto &graphics = GraphicsContext::Get();
        auto &context = static_cast<D3DContext &>(graphics);
        auto &device = graphics.Device();
        auto &allocator = context.GpuMemoryAllocator();
        const bool placed_enabled = context.GpuMemoryAllocatorForCreation() != nullptr;
        const auto before = allocator.GetStats();
        u32 checks = 0u;
        std::vector<NativeAllocationRecord> allocations;
        std::ofstream allocation_csv(directory / "production-allocation-records.csv");
        std::ofstream payload_log(directory / "production-payload-index.csv");
        allocation_csv << "name,id,heap_id,offset,size,alignment,heap_class,kind,reason,activated,width,height,layers,mips,samples,format,flags\n";
        payload_log << "case,index,expected,actual\n";
        const auto inspect = [&](const char *name, ID3D12Resource *resource, EGpuHeapClass heap_class, bool eligible,
                                 EGpuFallbackReason special_reason = EGpuFallbackReason::kNone, bool has_gpu_initialization = false)
        {
            VerifyAllocation(allocator, resource, name, heap_class, eligible, placed_enabled, special_reason, allocations, checks, allocation_csv, payload_log,
                             has_gpu_initialization);
        };

        const RHI::BufferDesc physical_desc{1024u, RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                            RHI::EMemoryUsage::kGpuOnly};
        auto device_buffer_a = device.CreateBuffer(physical_desc, "M4 production physical buffer A");
        auto device_buffer_b = device.CreateBuffer(physical_desc, "M4 production physical buffer B");
        auto *native_buffer_a = dynamic_cast<D3DGPUBuffer *>(device_buffer_a.get());
        auto *native_buffer_b = dynamic_cast<D3DGPUBuffer *>(device_buffer_b.get());
        RequireProduction(native_buffer_a != nullptr && native_buffer_b != nullptr, "RHIDevice buffer adapters are not DX12 GPUBuffer wrappers");
        inspect("device_buffer_a", native_buffer_a->GetD3DResource(), EGpuHeapClass::kBuffer, true);
        inspect("device_buffer_b", native_buffer_b->GetD3DResource(), EGpuHeapClass::kBuffer, true);
        VerifyPair(allocations[0], allocations[1], placed_enabled, checks, payload_log);

        Render::BufferDesc legacy_desc;
        legacy_desc._size = 1024u;
        legacy_desc._element_num = 256u;
        legacy_desc._element_size = sizeof(u32);
        legacy_desc._target = EGPUBufferTarget::kStructured | EGPUBufferTarget::kCopySource | EGPUBufferTarget::kCopyDestination;
        legacy_desc._is_random_write = true;
        legacy_desc._is_create_srv = false;
        legacy_desc._is_create_uav = false;
        auto legacy_buffer = GPUBuffer::CreateSync(legacy_desc, "M4 production legacy structured buffer");
        auto *native_legacy_buffer = dynamic_cast<D3DGPUBuffer *>(legacy_buffer.get());
        RequireProduction(native_legacy_buffer != nullptr, "legacy GPUBuffer is not a DX12 production wrapper");
        inspect("legacy_structured_buffer", native_legacy_buffer->GetD3DResource(), EGpuHeapClass::kBuffer, true);

        Render::BufferDesc counter_desc = legacy_desc;
        counter_desc._target |= EGPUBufferTarget::kCounter;
        auto legacy_counter = GPUBuffer::CreateSync(counter_desc, "M4 production legacy counter buffer");
        auto *native_counter_owner = dynamic_cast<D3DGPUBuffer *>(legacy_counter.get());
        RequireProduction(native_counter_owner && native_counter_owner->CounterResource(), "legacy counter path failed to create its native counter");
        inspect("legacy_counter_parent", native_counter_owner->GetD3DResource(), EGpuHeapClass::kBuffer, true);
        // Counter creation already submits its zero initialization through the production queue.
        inspect("legacy_counter_native", native_counter_owner->CounterResource().Get(), EGpuHeapClass::kBuffer, true, EGpuFallbackReason::kNone, true);
        RequireProduction(allocations[allocations.size() - 1u]._allocation._allocation_id != allocations[allocations.size() - 2u]._allocation._allocation_id,
                          "legacy counter shares its parent's allocation identity");

        const RHI::BufferDesc vertex_desc{512u, RHI::EBufferUsage::kVertex | RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                          RHI::EMemoryUsage::kGpuOnly};
        const RHI::BufferDesc index_desc{512u, RHI::EBufferUsage::kIndex | RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                         RHI::EMemoryUsage::kGpuOnly};
        const RHI::BufferDesc indirect_desc{512u, RHI::EBufferUsage::kIndirect | RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                            RHI::EMemoryUsage::kGpuOnly};
        auto vertex_buffer = device.CreateBuffer(vertex_desc, "M4 production vertex allocation");
        auto index_buffer = device.CreateBuffer(index_desc, "M4 production index allocation");
        auto indirect_buffer = device.CreateBuffer(indirect_desc, "M4 production indirect allocation");
        for (const auto &[name, resource]: std::array<std::pair<const char *, std::shared_ptr<GPUBuffer>>, 3>{std::pair{"device_vertex_buffer", vertex_buffer},
                                                                                                              {"device_index_buffer", index_buffer},
                                                                                                              {"device_indirect_buffer", indirect_buffer}})
        {
            auto *native = dynamic_cast<D3DGPUBuffer *>(resource.get());
            RequireProduction(native != nullptr, "RHIDevice typed buffer wrapper is not DX12");
            inspect(name, native->GetD3DResource(), EGpuHeapClass::kBuffer, true);
        }

        const RHI::TextureDesc base_texture_desc{RHI::ETextureDimension::k2D,
                                                 RHI::EPixelFormat::kRGBA8Unorm,
                                                 {4u, 4u, 1u},
                                                 1u,
                                                 1u,
                                                 1u,
                                                 RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination};
        auto device_texture = device.CreateTexture(base_texture_desc, "M4 production sampled physical texture");
        auto *device_texture_native = device_texture->NativeResource().As<ID3D12Resource>();
        RequireProduction(device_texture_native != nullptr && RHI::CanonicalTextureEqual(device_texture->GetPhysicalTextureDesc(), base_texture_desc),
                          "RHIDevice physical Texture descriptor did not survive production creation");
        inspect("device_texture_2d", device_texture_native, EGpuHeapClass::kTexture, true);
        const auto typed_view_desc = RHI::DefaultTextureViewDesc(base_texture_desc);
        const auto typed_view = device.CreateView(*device_texture, typed_view_desc);
        RHI::TextureViewDesc returned_view;
        const bool view_valid = typed_view.IsValid() && device_texture->IsTextureViewValid(typed_view) &&
                                device_texture->TryGetTextureViewDesc(typed_view, returned_view) &&
                                RHI::CanonicalTextureViewEqual(typed_view_desc, returned_view);
        ++checks;
        RequireProduction(view_valid, "placed/committed physical texture lost its typed view identity/range");

        Render::TextureDesc legacy_texture_desc;
        legacy_texture_desc._width = 4u;
        legacy_texture_desc._height = 4u;
        legacy_texture_desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        legacy_texture_desc._mip_num = 1u;
        legacy_texture_desc._is_linear = true;
        auto legacy_texture = Texture2D::Create(legacy_texture_desc);
        Render::GraphicsContext::Get().CreateResourceSync(legacy_texture.get());
        auto *native_legacy_texture = legacy_texture->NativeResource().As<ID3D12Resource>();
        RequireProduction(native_legacy_texture != nullptr, "legacy Texture2D production wrapper failed to materialize native resource");
        inspect("legacy_texture_2d", native_legacy_texture, EGpuHeapClass::kTexture, true);
        VerifyPair(allocations[allocations.size() - 2u], allocations.back(), placed_enabled, checks, payload_log);

        std::vector<std::pair<const char *, RHI::TextureDesc>> texture_shapes;
        auto array_desc = base_texture_desc;
        array_desc._array_layers = 2u;
        texture_shapes.emplace_back("device_texture_array", array_desc);
        auto cube_desc = base_texture_desc;
        cube_desc._cube_compatible = true;
        cube_desc._array_layers = 6u;
        texture_shapes.emplace_back("device_texture_cube", cube_desc);
        auto volume_desc = base_texture_desc;
        volume_desc._dimension = RHI::ETextureDimension::k3D;
        volume_desc._extent = {4u, 4u, 4u};
        texture_shapes.emplace_back("device_texture_3d", volume_desc);
        for (const auto &[name, shape]: texture_shapes)
        {
            auto resource = device.CreateTexture(shape, name);
            auto *native = resource->NativeResource().As<ID3D12Resource>();
            RequireProduction(native && RHI::CanonicalTextureEqual(resource->GetPhysicalTextureDesc(), shape),
                              "physical array/cube/volume shape changed at the native boundary");
            inspect(name, native, EGpuHeapClass::kTexture, true);
            const auto native_desc = native->GetDesc();
            const auto expected_depth = shape._dimension == RHI::ETextureDimension::k3D ? shape._extent._depth : shape._array_layers;
            ++checks;
            RequireProduction(native_desc.DepthOrArraySize == expected_depth && native_desc.MipLevels == shape._mip_levels,
                              "native array/volume depth or mip count differs from API descriptor");
        }

        const RHI::BufferDesc upload_desc{256u, RHI::EBufferUsage::kCopySource, RHI::EMemoryUsage::kCpuUpload};
        const RHI::BufferDesc readback_desc{256u, RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kCpuReadback};
        auto upload_resource = device.CreateBuffer(upload_desc, "M4 production CPU upload exclusion");
        auto readback_resource = device.CreateBuffer(readback_desc, "M4 production CPU readback exclusion");
        auto *native_upload = dynamic_cast<D3DGPUBuffer *>(upload_resource.get());
        auto *native_readback = dynamic_cast<D3DGPUBuffer *>(readback_resource.get());
        RequireProduction(native_upload && native_readback, "CPU heap factory paths did not materialize DX12 GPUBuffer wrappers");
        inspect("cpu_upload_excluded", native_upload->GetD3DResource(), EGpuHeapClass::kBuffer, false, EGpuFallbackReason::kUpload);
        inspect("cpu_readback_excluded", native_readback->GetD3DResource(), EGpuHeapClass::kBuffer, false, EGpuFallbackReason::kReadback);
        D3D12_HEAP_PROPERTIES actual_upload_heap{};
        D3D12_HEAP_FLAGS actual_upload_flags{};
        ++checks;
        RequireProduction(SUCCEEDED(native_upload->GetD3DResource()->GetHeapProperties(&actual_upload_heap, &actual_upload_flags)) &&
                                  actual_upload_heap.Type == D3D12_HEAP_TYPE_UPLOAD,
                          "CPU upload path was no longer on an UPLOAD heap");
        D3D12_HEAP_PROPERTIES actual_readback_heap{};
        D3D12_HEAP_FLAGS actual_readback_flags{};
        ++checks;
        RequireProduction(SUCCEEDED(native_readback->GetD3DResource()->GetHeapProperties(&actual_readback_heap, &actual_readback_flags)) &&
                                  actual_readback_heap.Type == D3D12_HEAP_TYPE_READBACK,
                          "CPU readback path was no longer on a READBACK heap");

        Render::TextureDesc attachment_desc;
        attachment_desc._width = 4u;
        attachment_desc._height = 4u;
        attachment_desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        attachment_desc._is_color_target = true;
        attachment_desc._is_linear = true;
        auto attachment = RenderTexture::Create(attachment_desc, "M4 production RTDS committed exclusion");
        Render::GraphicsContext::Get().WaitForGpu();
        auto *native_attachment = attachment->NativeResource().As<ID3D12Resource>();
        RequireProduction(native_attachment != nullptr, "production RTDS wrapper has no native texture");
        inspect("rtds_committed", native_attachment, EGpuHeapClass::kRTDS, false, EGpuFallbackReason::kRTDS);
        ++checks;
        RequireProduction((native_attachment->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0u,
                          "legacy attachment factory lost render-target resource flags");

        std::string unsupported_special = "none";
        RHI::FormatCapabilities sample_caps;
        const auto msaa_query = device.QueryFormat(RHI::EPixelFormat::kRGBA8Unorm, RHI::ETextureDimension::k2D, RHI::EFormatAspect::kColor, sample_caps);
        if (msaa_query == RHI::EFormatStatus::kSuccess && (sample_caps._msaa_sample_counts & 2u) != 0u)
        {
            auto msaa_desc = base_texture_desc;
            msaa_desc._usage = RHI::ETextureUsage::kColorAttachment;
            msaa_desc._sample_count = 2u;
            auto msaa = device.CreateTexture(msaa_desc, "M4 production MSAA committed exclusion");
            auto *native_msaa = msaa->NativeResource().As<ID3D12Resource>();
            inspect("msaa_committed", native_msaa, EGpuHeapClass::kRTDS, false, EGpuFallbackReason::kMSAA);
            RequireProduction(native_msaa->GetDesc().SampleDesc.Count == 2u, "MSAA native sample count changed during exclusion routing");
            unsupported_special = "msaa_created_committed";
        }
        else
            unsupported_special = "msaa_sample2_not_supported_by_adapter";

        auto expected_texture_bytes = MakeRgbaPayload(seed + 43u, 16u);
        VerifyTexturePayload(context, *device_texture, expected_texture_bytes, "rhi_device", checks, directory, payload_log);
        RunTextureLoadCompute(context, device, *device_texture, device_texture_native, expected_texture_bytes, placed_enabled, allocations, allocation_csv,
                              checks, directory, payload_log);
        VerifyTexturePayload(context, *legacy_texture, expected_texture_bytes, "legacy_texture2d", checks, directory, payload_log);

        Render::TextureDesc pool_desc;
        pool_desc._width = 4u;
        pool_desc._height = 4u;
        pool_desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        pool_desc._mip_num = 1u;
        pool_desc._is_linear = true;
        VerifyFramePoolTexturesInRenderGraph(context, allocator, pool_desc, expected_texture_bytes, placed_enabled, allocations, checks, directory,
                                             allocation_csv, payload_log);

        std::vector<NativeAllocationRecord> placed_buffers, placed_textures;
        for (const auto &entry: allocations)
        {
            if (entry._allocation._kind != EGpuAllocationKind::kPlaced) continue;
            const auto native_desc = entry._resource->GetDesc();
            const auto requirement = context.GetDevice()->GetResourceAllocationInfo(0u, 1u, &native_desc);
            ++checks;
            RequireProduction(entry._allocation._size == requirement.SizeInBytes && entry._allocation._alignment == requirement.Alignment &&
                                      entry._allocation._offset % requirement.Alignment == 0u &&
                                      entry._allocation._size <= std::numeric_limits<u64>::max() - entry._allocation._offset,
                              "production placed metadata differs from native resource allocation requirements");
            (native_desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER ? placed_buffers : placed_textures).push_back(entry);
        }
        const auto verify_unique_ranges = [&](const std::vector<NativeAllocationRecord> &group, const char *message)
        {
            for (u32 left = 0u; left < group.size(); ++left)
                for (u32 right = left + 1u; right < group.size(); ++right)
                {
                    ++checks;
                    const auto &a = group[left]._allocation;
                    const auto &b = group[right]._allocation;
                    const bool unique_nonoverlap = a._allocation_id != b._allocation_id &&
                                                   (a._heap_id != b._heap_id || a._offset + a._size <= b._offset || b._offset + b._size <= a._offset);
                    if (!unique_nonoverlap) payload_log << "ASSERT," << group[left]._name << "," << message << '\n' << std::flush;
                    RequireProduction(unique_nonoverlap, message);
                }
        };
        if (placed_enabled)
        {
            verify_unique_ranges(placed_buffers, "production buffer ranges overlap in a live Heap");
            verify_unique_ranges(placed_textures, "production texture ranges overlap in a live Heap");
            ++checks;
            RequireProduction(placed_buffers.size() >= 5u && placed_textures.size() >= 6u,
                              "production policy did not actually place the eligible buffer and texture matrix");
            ++checks;
            RequireProduction(allocator.GetStats()._classes[0]._heap_count != 0u && allocator.GetStats()._classes[1]._heap_count != 0u,
                              "production allocator has no shared buffer/texture backing heaps");
        }
        else
        {
            ++checks;
            RequireProduction(placed_buffers.empty() && placed_textures.empty(), "committed-only mode created placed production resources");
        }

        std::unordered_set<u64> native_ids;
        for (const auto &entry: allocations)
        {
            ++checks;
            RequireProduction(native_ids.insert(entry._allocation._allocation_id).second, "two live production native resources share one allocation ID");
        }

        std::vector<u8> expected_buffer_bytes(physical_desc._size);
        for (u32 index = 0u; index < expected_buffer_bytes.size(); ++index) expected_buffer_bytes[index] = static_cast<u8>((seed * 11u + index * 17u) & 255u);
        RecordBufferRoundTrip(context, *native_buffer_a, expected_buffer_bytes, "rhi_device", checks, directory, payload_log);
        RecordBufferRoundTrip(context, *native_legacy_buffer, expected_buffer_bytes, "legacy_buffer", checks, directory, payload_log);
        u32 initial_counter = ~0u;
        context.ReadBack(native_counter_owner->CounterResource(), reinterpret_cast<u8 *>(&initial_counter), sizeof(initial_counter));
        ++checks;
        RequireProduction(initial_counter == 0u, "legacy counter zero initialization changed during allocation routing");

        const auto after = allocator.GetStats();
        const auto fallback_count = [&](EGpuFallbackReason reason)
        { return after._fallback_allocation_counts[static_cast<size_t>(reason)] - before._fallback_allocation_counts[static_cast<size_t>(reason)]; };
        ++checks;
        if (placed_enabled)
            RequireProduction(after._activation_commit_count > before._activation_commit_count,
                              "placed-enabled production uses did not commit an activation plan");
        else
        {
            RequireProduction(after._activation_commit_count == before._activation_commit_count,
                              "committed-only mode auto-activated resources through the placed allocator");
            ++checks;
            RequireProduction(fallback_count(EGpuFallbackReason::kDisabled) >= 10u,
                              "committed-only factory control did not count eligible production resources");
        }
        ++checks;
        RequireProduction(fallback_count(EGpuFallbackReason::kUpload) > 0u && fallback_count(EGpuFallbackReason::kReadback) > 0u &&
                                  fallback_count(EGpuFallbackReason::kRTDS) > 0u,
                          "production fallback counters lost upload/readback/RTDS reasons");

        // Keep exact native owners alive while comparing physical ledger with the logical wrapper inventory.
        const auto physical_inventory = MemoryDebugService::Get().CaptureEngineInventory(0u, 0u, true);
        GpuHeapTelemetryValidation::DumpSnapshot(physical_inventory._stats._gpu_memory, directory, "production-ledger");
        GpuHeapTelemetryValidation::CheckSnapshot(physical_inventory._stats._gpu_memory);
        std::ofstream inventory_csv(directory / "production-inventory.csv");
        inventory_csv << "native_id,allocation_id,managed,placed,heap_id,offset,allocation_size,heap_capacity,logical_bytes\n";
        for (const auto &entry : physical_inventory._gpu_resources)
        {
            const auto &a = entry._allocation;
            inventory_csv << entry._native_resource_id << ',' << a._allocation_id << ',' << a._managed << ',' << a._placed << ',' << a._heap_id << ','
                << a._heap_offset << ',' << a._allocation_size << ',' << a._heap_capacity << ',' << entry._logical_bytes << '\n';
        }
        std::ofstream(directory / "production-results.json")
                << "{\"status\":\"PASS\",\"mode\":\"" << (placed_enabled ? "placed-enabled" : "committed-only") << "\",\"checks\":" << checks
                << ",\"record_count\":" << allocations.size() << ",\"placed_buffer_count\":" << placed_buffers.size()
                << ",\"placed_texture_count\":" << placed_textures.size() << ",\"activation_commits_before\":" << before._activation_commit_count
                << ",\"activation_commits_after\":" << after._activation_commit_count
                << ",\"disabled_fallbacks\":" << fallback_count(EGpuFallbackReason::kDisabled)
                << ",\"upload_fallbacks\":" << fallback_count(EGpuFallbackReason::kUpload)
                << ",\"readback_fallbacks\":" << fallback_count(EGpuFallbackReason::kReadback)
                << ",\"rtds_reason\":" << static_cast<u32>(EGpuFallbackReason::kRTDS) << ",\"msaa_coverage\":\"" << unsupported_special
                << "\",\"gpu_payload_cases\":[\"RHIDevice Buffer\","
                << "\"legacy GPUBuffer\",\"RHIDevice Texture upload/compute/readback\",\"legacy Texture2D copy/readback\","
                << "\"FrameResourceManager ordinary RG-pool Texture2D copy/readback\"]}\n";
        std::cout << "GPU-HEAP-PRODUCTION mode=" << (placed_enabled ? "placed-enabled" : "committed-only") << " checks=" << checks
                  << " records=" << allocations.size() << '\n';
        graphics.EndFrame();
        graphics.WaitForGpu();
#else
        throw std::runtime_error("GPU-HEAP-PRODUCTION requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
