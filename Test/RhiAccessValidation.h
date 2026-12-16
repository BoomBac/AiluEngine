#include "Render/GpuResourceRegistry.h"
#pragma once
#include "RhiBaselineValidation.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DTexture.h"
#include "RHI/Types/CommandTypes.h"
#include "Render/GfxCommand.h"

namespace Ailu::Tests
{
    inline void RunAccessValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        namespace dx = RHI::DX12;
        using A = RHI::EAccessType;
        using S = RHI::EPipelineStage;
        auto &context = Render::GraphicsContext::Get();
        std::ofstream results(directory / "access-cases.csv");
        results << "test,passed\n";
        const auto check = [&](bool valid, const char *name)
        {
            results << name << ',' << valid << '\n' << std::flush;
            RequirePool(valid, name);
        };
        const RHI::BufferDesc buffer_desc{256, RHI::EBufferUsage::kShaderResource | RHI::EBufferUsage::kStorage |
            RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kGpuOnly};
        auto buffer = Render::GPUBuffer::CreateSync(buffer_desc, "M12 typed access buffer");
        RHI::ResourceAccessDesc copy;
        copy._access = A::kCopyWrite;
        copy._stages = S::kCopy;
        copy._buffer_range = {0, 256};
        auto shader_read = copy;
        shader_read._access = A::kShaderRead;
        shader_read._stages = S::kPixelShader | S::kComputeShader;
        auto storage = copy;
        storage._access = A::kStorageWrite;
        storage._stages = S::kComputeShader;
        const auto submit = [&](Ref<Render::RHICommandBuffer> &recording)
        {
            context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
            Render::RHICommandBufferPool::Release(recording);
        };
        {
            auto recording = Render::RHICommandBufferPool::Get("M12 typed buffer access");
            auto *native = static_cast<dx::D3DCommandBuffer *>(recording.get());
            native->CaptureValidationBarriers(true);
            native->RequireAccess(buffer.get(), copy);
            native->RequireAccess(buffer.get(), shader_read);
            const auto &barriers = native->ValidationBarriers();
            check(barriers.size() == 1 && barriers[0].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                barriers[0].Transition.StateBefore == D3D12_RESOURCE_STATE_COPY_DEST &&
                barriers[0].Transition.StateAfter == (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                "SYNC-01 typed CopyWrite to combined-stage ShaderRead exact native transition");
            native->RequireAccess(buffer.get(), storage);
            native->CaptureValidationBarriers(true);
            buffer->UavBarrier(recording.get());
            native->RequireAccess(buffer.get(), storage);
            check(barriers.size() == 1 && barriers[0].Type == D3D12_RESOURCE_BARRIER_TYPE_UAV &&
                barriers[0].UAV.pResource == buffer->NativeResource().As<ID3D12Resource>(),
                "SYNC-02 explicit UAV ordering survives repeated typed same-state access");
            submit(recording);
        }
        {
            // Immediate fixture recording is quiescent: publish pending handles at the worker's existing synchronization boundary.
            Render::GpuResourceRegistry::Get().Sync(context.GetFenceValueGPU());
            auto frontend = Render::CommandBufferPool::Get("M12 typed packet transfer");
            frontend->RequireAccess(buffer.get(), copy);
            frontend->RequireAccess(buffer.get(), shader_read);
            auto packets = frontend->TakeCommands();
            check(packets.size() == 2 && frontend->GetCommands().empty() &&
                static_cast<Render::CommandRequireResourceState *>(packets[0])->_uses_access &&
                static_cast<Render::CommandRequireResourceState *>(packets[1])->_access._stages == shader_read._stages,
                "SYNC-01 frontend typed access packets retain descriptors after TakeCommands");
            auto recording = Render::RHICommandBufferPool::Get("M12 backend typed packet execution");
            auto *native = static_cast<dx::D3DCommandBuffer *>(recording.get());
            native->CaptureValidationBarriers(true);
            try
            {
                for (auto *packet : packets) context.ProcessGpuCommand(packet, recording.get());
            }
            catch (...)
            {
                for (auto *packet : packets) Render::CommandPool::Get().DeAlloc(packet);
                Render::CommandBufferPool::Release(frontend);
                throw;
            }
            for (auto *packet : packets) Render::CommandPool::Get().DeAlloc(packet);
            Render::CommandBufferPool::Release(frontend);
            const auto &barriers = native->ValidationBarriers();
            check(barriers.size() == 1 && barriers[0].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                barriers[0].Transition.StateBefore == D3D12_RESOURCE_STATE_COPY_DEST &&
                barriers[0].Transition.StateAfter == (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                "SYNC-01 backend ProcessGpuCommand executes the typed access packet path");
            submit(recording);
        }
        {
            auto *device = static_cast<dx::D3DContext &>(context).GetDevice();
            dx::D3DResource upload(CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD));
            dx::D3DResource readback(CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK));
            FillUpload(upload.Get(), 23);
            auto recording = Render::RHICommandBufferPool::Get("M12 raw fixed heap access");
            auto *native = static_cast<dx::D3DCommandBuffer *>(recording.get());
            native->CaptureValidationBarriers(true);
            native->RequireAccess(upload, {A::kAccelerationStructureBuildRead, S::kAccelerationStructureBuild});
            native->RequireAccess(upload, {A::kCopyRead, S::kCopy});
            native->RequireAccess(readback, {A::kCopyWrite, S::kCopy});
            check(native->StateTracker().States().empty() && native->ValidationBarriers().empty(),
                "SYNC-10 raw Upload and Readback accesses retain their immutable heap states without transitions");
            for (const bool upload_write : {true, false})
            {
                bool rejected = false;
                try
                {
                    if (upload_write) native->RequireAccess(upload, {A::kCopyWrite, S::kCopy});
                    else native->RequireAccess(readback, {A::kShaderRead, S::kComputeShader});
                }
                catch (const std::invalid_argument &) { rejected = true; }
                check(rejected && native->StateTracker().States().empty() && native->ValidationBarriers().empty(),
                    upload_write ? "SYNC-10 raw Upload write rejected before tracker mutation" :
                        "SYNC-10 raw Readback shader read rejected before tracker mutation");
            }
            native->NativeCmdList()->CopyBufferRegion(readback.Get(), 0, upload.Get(), 0, 256);
            submit(recording);
            CheckReadback(readback.Get(), 23);
            check(true, "SYNC-01 raw fixed heap access preserves exact GPU copy payload");
        }
        auto array = Render::RenderTexture::Create(8, 8, 2, "M12 typed mip array", Render::ERenderTargetFormat::kRGBAFloat, true, true, true);
        context.CreateResourceSync(array.get());
        const auto physical = array->GetPhysicalTextureDesc();
        check(physical._mip_levels == 4 && physical._array_layers == 2, "SYNC-04 real four-mip two-layer fixture");
        {
            auto recording = Render::RHICommandBufferPool::Get("M12 typed mip array selection");
            auto *native = static_cast<dx::D3DCommandBuffer *>(recording.get());
            native->CaptureValidationBarriers(true);
            auto texture_copy = copy;
            texture_copy._texture_range = {RHI::EFormatAspect::kColor, 1, 1, 1, 1};
            auto texture_read = texture_copy;
            texture_read._access = A::kShaderRead;
            texture_read._stages = S::kComputeShader;
            native->RequireAccess(array.get(), texture_copy);
            native->RequireAccess(array.get(), texture_read);
            const auto &barriers = native->ValidationBarriers();
            const auto &states = native->StateTracker().States();
            const auto &state = states.at(static_cast<dx::D3DRenderTexture *>(array.get())->Resource()._state_id);
            check(barriers.size() == 1 && barriers[0].Transition.Subresource == 5 &&
                barriers[0].Transition.StateBefore == D3D12_RESOURCE_STATE_COPY_DEST &&
                barriers[0].Transition.StateAfter == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE &&
                state.IsInitialized(5) && !state.IsInitialized(0) && !state.IsInitialized(4) && !state.IsInitialized(6),
                "SYNC-04 typed layer-one mip-one addresses only native subresource five");
            submit(recording);
        }
        auto depth = Render::RenderTexture::Create(8, 8, "M12 typed depth stencil", Render::ERenderTargetFormat::kDepth, false, true, false);
        context.CreateResourceSync(depth.get());
        check(RHI::HasAnyFlags(RHI::GetFormatInfo(depth->GetPhysicalTextureDesc()._format)._aspects, RHI::EFormatAspect::kStencil),
            "SYNC-03 real depth stencil fixture contains both native planes");
        {
            auto recording = Render::RHICommandBufferPool::Get("M12 typed depth stencil planes");
            auto *native = static_cast<dx::D3DCommandBuffer *>(recording.get());
            native->CaptureValidationBarriers(true);
            RHI::ResourceAccessDesc write;
            write._access = A::kDepthStencilWrite;
            write._stages = S::kDepthStencil;
            write._texture_range._aspect = RHI::EFormatAspect::kDepth | RHI::EFormatAspect::kStencil;
            native->RequireAccess(depth.get(), write);
            auto read = write;
            read._access = A::kShaderRead;
            read._stages = S::kComputeShader;
            read._texture_range._aspect = RHI::EFormatAspect::kDepth;
            native->RequireAccess(depth.get(), read);
            const auto &barriers = native->ValidationBarriers();
            check(barriers.size() == 1 && barriers[0].Transition.Subresource == 0 &&
                barriers[0].Transition.StateBefore == D3D12_RESOURCE_STATE_DEPTH_WRITE &&
                barriers[0].Transition.StateAfter == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                "SYNC-03 typed depth-only read transitions native depth plane zero");
            read._texture_range._aspect = RHI::EFormatAspect::kStencil;
            native->RequireAccess(depth.get(), read);
            check(barriers.size() == 2 && barriers[1].Transition.Subresource == 1 &&
                barriers[1].Transition.StateBefore == D3D12_RESOURCE_STATE_DEPTH_WRITE &&
                barriers[1].Transition.StateAfter == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                "SYNC-03 typed stencil-only read transitions native stencil plane one");
            submit(recording);
        }
        const auto rejects = [&](Render::GpuResource *resource, const RHI::ResourceAccessDesc &access, const char *name)
        {
            auto recording = Render::RHICommandBufferPool::Get("M12 reject before state mutation");
            auto *native = static_cast<dx::D3DCommandBuffer *>(recording.get());
            native->CaptureValidationBarriers(true);
            bool rejected = false;
            try { native->RequireAccess(resource, access); }
            catch (const std::invalid_argument &) { rejected = true; }
            check(rejected && native->StateTracker().States().empty() && native->ValidationBarriers().empty(), name);
            native->FinishValidationRecording();
            Render::RHICommandBufferPool::Release(recording);
        };
        auto invalid = copy;
        invalid._buffer_range = {256, 4};
        rejects(buffer.get(), invalid, "SYNC-10 out-of-bounds buffer access rejected before tracker mutation");
        invalid = copy;
        invalid._queue = RHI::EQueueType::kCopy;
        rejects(buffer.get(), invalid, "SYNC-10 foreign queue rejected before tracker mutation");
        invalid = copy;
        invalid._access = A::kVertexRead;
        invalid._stages = S::kVertexInput;
        rejects(buffer.get(), invalid, "SYNC-10 missing creation usage rejected before tracker mutation");
        invalid = copy;
        invalid._texture_range._base_mip = physical._mip_levels;
        rejects(array.get(), invalid, "SYNC-10 out-of-bounds texture mip rejected before tracker mutation");
        invalid = copy;
        invalid._texture_range._base_layer = physical._array_layers;
        rejects(array.get(), invalid, "SYNC-10 out-of-bounds texture layer rejected before tracker mutation");
        invalid = copy;
        invalid._texture_range._aspect = RHI::EFormatAspect::kDepth;
        rejects(array.get(), invalid, "SYNC-10 wrong texture aspect rejected before tracker mutation");
#endif
    }
}
