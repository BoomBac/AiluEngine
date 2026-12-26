#include "RHI/Types/CommandTypes.h"
#include <iostream>
#include <limits>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI command headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    unsigned s_checks = 0, s_failures = 0;
    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition) { ++s_failures; std::cerr << "FAIL " << name << '\n'; }
    }
    ResourceAccessDesc Access(EAccessType access, EPipelineStage stages, EQueueType queue = EQueueType::kGraphics)
    {
        ResourceAccessDesc desc;
        desc._access = access;
        desc._stages = stages;
        desc._queue = queue;
        return desc;
    }

    void Semantics()
    {
        Check(EAccessType::kCommon != EAccessType::kPresent, "Common and Present are separate identities");
        Check(ValidateAccess({}) == nullptr, "Common has no execution stage");
        Check(ValidateAccess(Access(EAccessType::kPresent, EPipelineStage::kNone)) == nullptr, "Present on graphics");
        Check(ValidateAccess(Access(EAccessType::kPresent, EPipelineStage::kNone, EQueueType::kCompute)) != nullptr, "Reject compute Present");
        Check(ValidateAccess(Access(EAccessType::kCommon | EAccessType::kPresent, EPipelineStage::kNone)) != nullptr, "Reject Common/Present union");
        Check(ValidateAccess(Access(EAccessType::kCommon, EPipelineStage::kCopy)) != nullptr, "Reject executing Common");
        Check(ValidateAccess(Access(EAccessType::kNone, EPipelineStage::kNone)) != nullptr, "Reject empty access");
        Check(ValidateAccess(Access(static_cast<EAccessType>(1u << 31), EPipelineStage::kCopy)) != nullptr, "Reject unknown access");
        Check(ValidateAccess(Access(EAccessType::kCopyRead, static_cast<EPipelineStage>(1u << 31))) != nullptr, "Reject unknown stages");
        Check(ValidateAccess(Access(EAccessType::kCopyRead, EPipelineStage::kCopy, static_cast<EQueueType>(255))) != nullptr, "Reject unknown queue");
        Check(ValidateAccess(Access(EAccessType::kShaderRead, EPipelineStage::kNone)) != nullptr, "Reject unstaged read");
        Check(ValidateAccess(Access(EAccessType::kCopyRead, EPipelineStage::kPixelShader)) != nullptr, "Reject incompatible stage");
        constexpr EAccessType kReads[] = {EAccessType::kShaderRead, EAccessType::kColorAttachmentRead, EAccessType::kDepthStencilRead,
            EAccessType::kCopyRead, EAccessType::kResolveRead, EAccessType::kVertexRead, EAccessType::kIndexRead,
            EAccessType::kUniformRead, EAccessType::kIndirectRead, EAccessType::kAccelerationStructureRead,
            EAccessType::kAccelerationStructureBuildRead, EAccessType::kStorageRead};
        constexpr EPipelineStage kStages[] = {EPipelineStage::kPixelShader, EPipelineStage::kColorAttachment, EPipelineStage::kDepthStencil,
            EPipelineStage::kCopy, EPipelineStage::kResolve, EPipelineStage::kVertexInput, EPipelineStage::kVertexInput,
            EPipelineStage::kVertexShader, EPipelineStage::kDrawIndirect, EPipelineStage::kRayTracingShader,
            EPipelineStage::kAccelerationStructureBuild, EPipelineStage::kComputeShader};
        for (unsigned index = 0; index < sizeof(kReads) / sizeof(kReads[0]); ++index)
        {
            Check(!IsWriteAccess(kReads[index]), "Read access classification");
            Check(ValidateAccess(Access(kReads[index], kStages[index])) == nullptr, "Read executing stage");
        }
        constexpr EAccessType kWrites[] = {EAccessType::kStorageWrite, EAccessType::kColorAttachmentWrite, EAccessType::kDepthStencilWrite,
            EAccessType::kCopyWrite, EAccessType::kResolveWrite, EAccessType::kAccelerationStructureWrite};
        for (auto write : kWrites)
        {
            Check(IsWriteAccess(write), "Write access classification");
            Check(ValidateAccess(Access(write, EPipelineStage::kAll)) == nullptr, "Write executing stage");
            for (auto other : kWrites)
                if (other != write) Check(ValidateAccess(Access(write | other, EPipelineStage::kAll)) != nullptr, "Reject independent writes");
        }
        Check(ValidateAccess(Access(EAccessType::kStorageWrite | EAccessType::kCopyRead, EPipelineStage::kAll)) != nullptr, "Reject write/unrelated read");
        Check(ValidateAccess(Access(EAccessType::kStorageWrite | EAccessType::kStorageRead, EPipelineStage::kComputeShader)) == nullptr,
              "Explicit UAV read/write");
        Check(ValidateAccess(Access(EAccessType::kStorageWrite | EAccessType::kShaderRead, EPipelineStage::kComputeShader)) == nullptr,
              "Compatibility UAV read/write");
        Check(ValidateAccess(Access(EAccessType::kStorageRead | EAccessType::kShaderRead, EPipelineStage::kComputeShader)) != nullptr,
              "Reject simultaneous UAV and sampled read states");
        Check(ValidateAccess(Access(EAccessType::kStorageRead | EAccessType::kStorageWrite, EPipelineStage::kAccelerationStructureBuild)) == nullptr,
              "Acceleration build scratch uses storage access at build stage");
        Check(ValidateAccess(Access(EAccessType::kStorageRead, EPipelineStage::kAccelerationStructureBuild)) == nullptr,
              "Acceleration build storage read");
        Check(ValidateAccess(Access(EAccessType::kStorageWrite, EPipelineStage::kAccelerationStructureBuild, EQueueType::kCompute)) == nullptr,
              "Compute queue supports acceleration build scratch storage writes");
        Check(ValidateAccess(Access(EAccessType::kStorageWrite, EPipelineStage::kCopy, EQueueType::kCopy)) != nullptr,
              "Copy queue rejects scratch storage writes");
        Check(ValidateAccess(Access(EAccessType::kShaderRead, EPipelineStage::kAccelerationStructureBuild)) != nullptr,
              "Shader read still requires a shader stage");
        Check(ValidateAccess(Access(EAccessType::kUniformRead, EPipelineStage::kAccelerationStructureBuild)) != nullptr,
              "Uniform read still requires a shader stage");
        Check(ValidateAccess(Access(EAccessType::kStorageWrite | EAccessType::kShaderRead,
                                   EPipelineStage::kAccelerationStructureBuild)) != nullptr,
              "Shader compatibility read/write pair cannot impersonate scratch access");
        Check(ValidateAccess(Access(EAccessType::kDepthStencilRead | EAccessType::kDepthStencilWrite, EPipelineStage::kDepthStencil)) == nullptr,
              "Depth/stencil read/write");
        const auto generic_read = EAccessType::kVertexRead | EAccessType::kIndexRead | EAccessType::kUniformRead |
            EAccessType::kShaderRead | EAccessType::kIndirectRead | EAccessType::kCopyRead;
        Check(ValidateAccess(Access(generic_read, EPipelineStage::kAll)) == nullptr, "Legacy generic read union");
        Check(ValidateAccess(Access(EAccessType::kShaderRead, EPipelineStage::kComputeShader, EQueueType::kCompute)) == nullptr, "Compute shader read");
        Check(ValidateAccess(Access(EAccessType::kShaderRead, EPipelineStage::kPixelShader, EQueueType::kCompute)) != nullptr, "Compute rejects graphics");
        Check(ValidateAccess(Access(EAccessType::kCopyWrite, EPipelineStage::kCopy, EQueueType::kCopy)) == nullptr, "Copy queue destination");
        Check(ValidateAccess(Access(EAccessType::kCopyRead, EPipelineStage::kCopy | EPipelineStage::kComputeShader, EQueueType::kCopy)) != nullptr,
              "Copy queue rejects shader stages");
        Check(ValidateAccess(Access(EAccessType::kIndirectRead, EPipelineStage::kDrawIndirect, EQueueType::kCopy)) != nullptr,
              "Copy queue rejects indirect");
    }

    void TextureAccess()
    {
        TextureDesc texture;
        texture._extent = {16, 16, 1}; texture._mip_levels = 4; texture._array_layers = 3;
        texture._usage = ETextureUsage::kSampled | ETextureUsage::kStorage | ETextureUsage::kColorAttachment |
            ETextureUsage::kCopySource | ETextureUsage::kCopyDestination;
        auto read = Access(EAccessType::kShaderRead, EPipelineStage::kPixelShader);
        read._texture_range = {EFormatAspect::kColor, 2, 2, 1, 2};
        Check(ValidateAccess(read, texture) == nullptr, "Explicit tail mip/layer range");
        auto view = DefaultTextureViewDesc(texture);
        Check(ValidateAccess(read, texture, view) == nullptr, "Access contained in sampled view");
        view._range._mip_count = 3;
        Check(ValidateAccess(read, texture, view) != nullptr, "Reject beyond view mip tail");
        view = DefaultTextureViewDesc(texture); view._range._base_layer = 2; view._range._layer_count = 1;
        Check(ValidateAccess(read, texture, view) != nullptr, "Reject before view base layer");
        auto invalid = read; invalid._texture_range._mip_count = 0;
        Check(ValidateAccess(invalid, texture) != nullptr, "Reject zero mip count");
        invalid = read; invalid._texture_range._base_mip = UINT32_MAX;
        Check(ValidateAccess(invalid, texture) != nullptr, "Reject overflow mip base");
        invalid = read; invalid._texture_range._layer_count = UINT32_MAX;
        Check(ValidateAccess(invalid, texture) != nullptr, "Reject overflow layer count");
        invalid = read; invalid._texture_range._aspect = EFormatAspect::kDepth;
        Check(ValidateAccess(invalid, texture) != nullptr, "Reject wrong resource aspect");
        invalid = read; invalid._texture_range._aspect = EFormatAspect::kNone;
        Check(ValidateAccess(invalid, texture) != nullptr, "Reject absent resource aspect");
        auto unsupported = texture; unsupported._usage = ETextureUsage::kCopySource;
        Check(ValidateAccess(read, unsupported) != nullptr, "Reject sampled access without usage");
        auto storage = Access(EAccessType::kStorageRead, EPipelineStage::kComputeShader);
        auto storage_texture = texture; storage_texture._usage = ETextureUsage::kStorage;
        Check(ValidateAccess(storage, storage_texture, DefaultTextureViewDesc(storage_texture, EViewType::kStorage)) == nullptr,
              "Read-only storage access needs no sampled permission");
        auto write = Access(EAccessType::kStorageWrite, EPipelineStage::kComputeShader);
        Check(ValidateAccess(write, texture, DefaultTextureViewDesc(texture)) != nullptr, "Reject storage write through sampled view");
        Check(ValidateAccess(Access(EAccessType::kVertexRead, EPipelineStage::kVertexInput), texture) != nullptr, "Reject texture vertex access");
        TextureDesc depth; depth._format = EPixelFormat::kD24UnormS8Uint;
        depth._usage = ETextureUsage::kSampled | ETextureUsage::kDepthStencilAttachment;
        auto depth_read = Access(EAccessType::kDepthStencilRead, EPipelineStage::kDepthStencil);
        depth_read._texture_range._aspect = EFormatAspect::kDepth;
        Check(ValidateAccess(depth_read, depth) == nullptr, "Depth plane independent access");
        depth_read._texture_range._aspect = EFormatAspect::kStencil;
        Check(ValidateAccess(depth_read, depth) == nullptr, "Stencil plane independent access");
        auto depth_view = DefaultTextureViewDesc(depth, EViewType::kDepthStencil);
        Check(ValidateAccess(depth_read, depth, depth_view) == nullptr, "DSV contains stencil plane access");
        auto read_only_view = depth_view;
        read_only_view._read_only_depth_stencil = true;
        Check(ValidateAccess(depth_read, depth, read_only_view) == nullptr, "Read-only DSV accepts stencil reads");
        auto depth_write = depth_read; depth_write._access = EAccessType::kDepthStencilWrite;
        Check(ValidateAccess(depth_write, depth, read_only_view) != nullptr, "Read-only DSV rejects writes");
        Check(!CanonicalTextureViewEqual(depth_view, read_only_view) && CanonicalTextureViewHash(depth_view) != CanonicalTextureViewHash(read_only_view),
              "Read-only DSV uses a different descriptor cache identity");
        auto bad_view = DefaultTextureViewDesc(depth); bad_view._read_only_depth_stencil = true;
        Check(ValidateTextureViewDesc(bad_view, depth) != nullptr, "Read-only depth/stencil flag is not valid on SRV");
        TextureDesc resolve_source; resolve_source._sample_count = 4; resolve_source._usage = ETextureUsage::kCopySource;
        Check(ValidateAccess(Access(EAccessType::kResolveRead, EPipelineStage::kResolve), resolve_source) == nullptr, "MSAA resolve source");
        resolve_source._sample_count = 1;
        Check(ValidateAccess(Access(EAccessType::kResolveRead, EPipelineStage::kResolve), resolve_source) != nullptr, "Reject single sample resolve source");
        TextureDesc resolve_destination; resolve_destination._usage = ETextureUsage::kCopyDestination;
        Check(ValidateAccess(Access(EAccessType::kResolveWrite, EPipelineStage::kResolve), resolve_destination) == nullptr, "Resolve destination");
        resolve_destination._sample_count = 4;
        Check(ValidateAccess(Access(EAccessType::kResolveWrite, EPipelineStage::kResolve), resolve_destination) != nullptr, "Reject MSAA destination");
        Check(ValidateAccess(Access(EAccessType::kPresent, EPipelineStage::kNone), TextureDesc{}) == nullptr, "Backbuffer shape access");
        Check(ValidateAccess(Access(EAccessType::kPresent, EPipelineStage::kNone), texture) != nullptr, "Reject array Present");
    }

    void BufferAccess()
    {
        BufferDesc buffer{256, EBufferUsage::kShaderResource | EBufferUsage::kStorage | EBufferUsage::kCopySource |
            EBufferUsage::kCopyDestination | EBufferUsage::kUniform | EBufferUsage::kVertex, EMemoryUsage::kGpuOnly};
        auto read = Access(EAccessType::kShaderRead, EPipelineStage::kComputeShader);
        read._buffer_range = {64, 192};
        Check(ValidateAccess(read, buffer) == nullptr, "Buffer exact requested tail");
        auto view = DefaultBufferViewDesc(buffer);
        Check(ValidateAccess(read, buffer, view) == nullptr, "Read through raw SRV");
        view._size = 128;
        Check(ValidateAccess(read, buffer, view) != nullptr, "Reject outside buffer view");
        auto invalid = read; invalid._buffer_range = {0, 0};
        Check(ValidateAccess(invalid, buffer) != nullptr, "Reject empty buffer range");
        invalid._buffer_range = {UINT64_MAX, 2};
        Check(ValidateAccess(invalid, buffer) != nullptr, "Reject overflow buffer range");
        invalid._buffer_range = {255, UINT64_MAX};
        Check(ValidateAccess(invalid, buffer) != nullptr, "Reject overflow size");
        auto unsupported = buffer; unsupported._usage = EBufferUsage::kCopySource;
        Check(ValidateAccess(read, unsupported) != nullptr, "Reject unauthorized buffer shader read");
        auto storage = Access(EAccessType::kStorageRead, EPipelineStage::kComputeShader); storage._buffer_range = {0, 256};
        auto storage_buffer = buffer; storage_buffer._usage = EBufferUsage::kStorage;
        Check(ValidateAccess(storage, storage_buffer, DefaultBufferViewDesc(storage_buffer, EBufferViewType::kStorage)) == nullptr,
              "Read-only storage buffer view");
        Check(ValidateAccess(storage, buffer, DefaultBufferViewDesc(buffer)) != nullptr, "Reject UAV access through SRV");
        auto uniform = Access(EAccessType::kUniformRead, EPipelineStage::kVertexShader); uniform._buffer_range = {0, 256};
        Check(ValidateAccess(uniform, buffer, DefaultBufferViewDesc(buffer, EBufferViewType::kConstant)) == nullptr, "Uniform view");
        Check(ValidateAccess(uniform, buffer, DefaultBufferViewDesc(buffer)) != nullptr, "Reject uniform through ordinary SRV");
        auto attachment = Access(EAccessType::kColorAttachmentWrite, EPipelineStage::kColorAttachment); attachment._buffer_range = {0, 256};
        Check(ValidateAccess(attachment, buffer) != nullptr, "Reject buffer attachment");
        BufferDesc upload{256, EBufferUsage::kVertex | EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload};
        auto vertex = Access(EAccessType::kVertexRead, EPipelineStage::kVertexInput); vertex._buffer_range = {0, 256};
        Check(ValidateAccess(vertex, upload) == nullptr, "Upload GPU read");
        BufferDesc readback{256, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback};
        auto copy_write = Access(EAccessType::kCopyWrite, EPipelineStage::kCopy, EQueueType::kCopy); copy_write._buffer_range = {0, 256};
        Check(ValidateAccess(copy_write, readback) == nullptr, "Readback GPU copy write");
        BufferDesc acceleration{256, EBufferUsage::kAccelerationStructure, EMemoryUsage::kGpuOnly};
        auto as_read = Access(EAccessType::kAccelerationStructureRead, EPipelineStage::kRayTracingShader); as_read._buffer_range = {0, 256};
        auto as_view = DefaultBufferViewDesc(acceleration, EBufferViewType::kShaderResource, EBufferViewMode::kAccelerationStructure);
        Check(ValidateAccess(as_read, acceleration, as_view) == nullptr, "Acceleration structure trace read view");
        auto as_write = Access(EAccessType::kAccelerationStructureWrite, EPipelineStage::kAccelerationStructureBuild);
        as_write._buffer_range = {0, 256};
        Check(ValidateAccess(as_write, acceleration) == nullptr, "Acceleration structure build destination");
        Check(ValidateAccess(as_write, buffer) != nullptr, "Reject acceleration write to ordinary buffer");
        auto build_input = Access(EAccessType::kAccelerationStructureBuildRead, EPipelineStage::kAccelerationStructureBuild);
        build_input._buffer_range = {0, 256};
        Check(ValidateAccess(build_input, buffer) == nullptr, "Acceleration structure ordinary build input");
        BufferDesc scratch_buffer{256, EBufferUsage::kStorage, EMemoryUsage::kGpuOnly};
        auto scratch = Access(EAccessType::kStorageRead | EAccessType::kStorageWrite, EPipelineStage::kAccelerationStructureBuild);
        scratch._buffer_range = {0, 256};
        Check(ValidateAccess(scratch, scratch_buffer) == nullptr, "AS scratch is ordinary storage, not an acceleration structure");
        auto non_storage = scratch_buffer; non_storage._usage = EBufferUsage::kShaderResource;
        Check(ValidateAccess(scratch, non_storage) != nullptr, "Reject AS scratch access without storage usage");
        Check(ValidateAccess(scratch, acceleration) != nullptr, "Acceleration structure usage alone does not authorize scratch UAV access");
        scratch._buffer_range = {128, 129};
        Check(ValidateAccess(scratch, scratch_buffer) != nullptr, "Reject scratch access beyond its buffer range");
    }

    void BarriersAndAttachments()
    {
        ResourceBarrierDesc barrier;
        barrier._before = Access(EAccessType::kCopyWrite, EPipelineStage::kCopy, EQueueType::kCopy);
        barrier._after = Access(EAccessType::kShaderRead, EPipelineStage::kComputeShader, EQueueType::kCompute);
        Check(ValidateBarrier(barrier) == nullptr, "Queue transfer transition metadata requires external fence");
        barrier._type = EResourceBarrierType::kUavOrdering;
        Check(ValidateBarrier(barrier) != nullptr, "Reject cross queue UAV ordering");
        barrier._before = Access(EAccessType::kStorageWrite, EPipelineStage::kComputeShader);
        barrier._after = Access(EAccessType::kStorageRead, EPipelineStage::kComputeShader);
        Check(ValidateBarrier(barrier) == nullptr, "Explicit UAV write-to-read ordering with same native state");
        barrier._before = barrier._after;
        Check(ValidateBarrier(barrier) != nullptr, "Reject UAV barrier without preceding write");
        barrier._before = Access(EAccessType::kAccelerationStructureWrite, EPipelineStage::kAccelerationStructureBuild);
        barrier._after = Access(EAccessType::kAccelerationStructureRead, EPipelineStage::kRayTracingShader);
        Check(ValidateBarrier(barrier) == nullptr, "Acceleration write-to-trace ordering");
        barrier._type = EResourceBarrierType::kAliasing;
        Check(ValidateBarrier(barrier) == nullptr, "Explicit backend aliasing metadata");
        barrier._type = static_cast<EResourceBarrierType>(255);
        Check(ValidateBarrier(barrier) != nullptr, "Reject unknown barrier");

        TextureDesc color; color._usage = ETextureUsage::kColorAttachment;
        RenderPassAttachmentDesc attachment; attachment._view = DefaultTextureViewDesc(color, EViewType::kColorAttachment);
        for (auto load : {ELoadOp::kLoad, ELoadOp::kClear, ELoadOp::kDontCare})
            for (auto store : {EStoreOp::kStore, EStoreOp::kDontCare})
            {
                attachment._load_op = load; attachment._store_op = store;
                Check(ValidateRenderPassAttachment(attachment, color) == nullptr, "Color load/store combinations");
            }
        attachment._load_op = ELoadOp::kClear; attachment._color_clear._rgba[0] = std::numeric_limits<float>::infinity();
        Check(ValidateRenderPassAttachment(attachment, color) != nullptr, "Reject nonfinite clear color");
        attachment._load_op = ELoadOp::kLoad;
        Check(ValidateRenderPassAttachment(attachment, color) == nullptr, "Dormant clear values do not affect load");
        attachment._read_only = true;
        Check(ValidateRenderPassAttachment(attachment, color) != nullptr, "Reject read-only color attachment");
        attachment._read_only = false; attachment._load_op = static_cast<ELoadOp>(255);
        Check(ValidateRenderPassAttachment(attachment, color) != nullptr, "Reject invalid load op");
        attachment._load_op = ELoadOp::kLoad; attachment._store_op = static_cast<EStoreOp>(255);
        Check(ValidateRenderPassAttachment(attachment, color) != nullptr, "Reject invalid store op");
        TextureDesc depth; depth._format = EPixelFormat::kD24UnormS8Uint; depth._usage = ETextureUsage::kDepthStencilAttachment;
        attachment = {}; attachment._view = DefaultTextureViewDesc(depth, EViewType::kDepthStencil);
        attachment._load_op = ELoadOp::kClear; attachment._depth_stencil_clear._depth = 0.0f;
        Check(ValidateRenderPassAttachment(attachment, depth) == nullptr, "Explicit reversed Z clear");
        attachment._depth_stencil_clear._depth = 1.0f;
        Check(ValidateRenderPassAttachment(attachment, depth) == nullptr, "Explicit forward Z clear");
        attachment._depth_stencil_clear._depth = -0.1f;
        Check(ValidateRenderPassAttachment(attachment, depth) != nullptr, "Reject out-of-range clear depth");
        attachment._depth_stencil_clear._depth = std::numeric_limits<float>::quiet_NaN();
        Check(ValidateRenderPassAttachment(attachment, depth) != nullptr, "Reject nonfinite depth");
        attachment._depth_stencil_clear._depth = 0.0f; attachment._depth_stencil_clear._stencil = 256;
        Check(ValidateRenderPassAttachment(attachment, depth) != nullptr, "Reject excessive stencil clear");
        attachment._load_op = ELoadOp::kLoad; attachment._read_only = true;
        Check(ValidateRenderPassAttachment(attachment, depth) == nullptr, "Preserved read-only DSV");
        attachment._load_op = ELoadOp::kClear;
        Check(ValidateRenderPassAttachment(attachment, depth) != nullptr, "Reject clearing read-only DSV");
        attachment._read_only = false; attachment._view._read_only_depth_stencil = true;
        Check(ValidateRenderPassAttachment(attachment, depth) != nullptr, "Reject clearing a read-only DSV descriptor");
        attachment._load_op = ELoadOp::kLoad;
        Check(ValidateRenderPassAttachment(attachment, depth) == nullptr, "Read-only descriptor preserves attachment");
    }
}

int main()
{
    Semantics(); TextureAccess(); BufferAccess(); BarriersAndAttachments();
    std::cout << "RhiCommandTypesSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
