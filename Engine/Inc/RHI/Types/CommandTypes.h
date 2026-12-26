#pragma once

#include "RHI/Types/BufferView.h"
#include "RHI/Types/TextureView.h"
#include <cmath>

namespace Ailu::RHI
{
    enum class EQueueType : std::uint8_t { kGraphics, kCompute, kCopy };

    // Execution semantics, never native state values. Common and Present have distinct public identities.
    enum class EAccessType : std::uint32_t
    {
        kNone = 0,
        kCommon = 1u << 0,
        kPresent = 1u << 1,
        kShaderRead = 1u << 2,
        // Storage access is independent of its producer: shaders and acceleration builds may both use UAV memory.
        kStorageWrite = 1u << 3,
        kColorAttachmentRead = 1u << 4,
        kColorAttachmentWrite = 1u << 5,
        kDepthStencilRead = 1u << 6,
        kDepthStencilWrite = 1u << 7,
        kCopyRead = 1u << 8,
        kCopyWrite = 1u << 9,
        kResolveRead = 1u << 10,
        kResolveWrite = 1u << 11,
        kVertexRead = 1u << 12,
        kIndexRead = 1u << 13,
        kUniformRead = 1u << 14,
        kIndirectRead = 1u << 15,
        kAccelerationStructureRead = 1u << 16,
        kAccelerationStructureWrite = 1u << 17,
        kAccelerationStructureBuildRead = 1u << 18,
        kStorageRead = 1u << 19
    };

    enum class EPipelineStage : std::uint32_t
    {
        kNone = 0,
        kVertexInput = 1u << 0,
        kVertexShader = 1u << 1,
        kHullShader = 1u << 2,
        kDomainShader = 1u << 3,
        kGeometryShader = 1u << 4,
        kPixelShader = 1u << 5,
        kComputeShader = 1u << 6,
        kRayTracingShader = 1u << 7,
        kColorAttachment = 1u << 8,
        kDepthStencil = 1u << 9,
        kCopy = 1u << 10,
        kResolve = 1u << 11,
        kDrawIndirect = 1u << 12,
        kAccelerationStructureBuild = 1u << 13,
        kAllGraphics = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 8) | (1u << 9),
        kAllShaders = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 7),
        kAll = (1u << 14) - 1
    };

    template<> inline constexpr bool kEnableEnumFlags<EAccessType> = true;
    template<> inline constexpr bool kEnableEnumFlags<EPipelineStage> = true;

    struct BufferRange
    {
        std::uint64_t _offset = 0;
        std::uint64_t _size = 0;
        bool operator==(const BufferRange &) const noexcept = default;
    };

    // The operation supplies the resource identity and chooses the corresponding range. No resource owner is introduced here.
    // Texture ranges reuse the view contract: explicit mip/layer counts, aspect mask, and no whole-resource sentinel.
    struct ResourceAccessDesc
    {
        EAccessType _access = EAccessType::kCommon;
        EPipelineStage _stages = EPipelineStage::kNone;
        EQueueType _queue = EQueueType::kGraphics;
        TextureSubresourceRange _texture_range{};
        BufferRange _buffer_range{};
    };

    inline constexpr EAccessType kWriteAccessMask = EAccessType::kStorageWrite | EAccessType::kColorAttachmentWrite |
        EAccessType::kDepthStencilWrite | EAccessType::kCopyWrite | EAccessType::kResolveWrite | EAccessType::kAccelerationStructureWrite;

    inline constexpr bool IsWriteAccess(EAccessType access) noexcept { return HasAnyFlags(access, kWriteAccessMask); }

    inline const char *ValidateAccess(const ResourceAccessDesc &desc) noexcept
    {
        const auto access = desc._access;
        const auto stages = desc._stages;
        if (desc._queue != EQueueType::kGraphics && desc._queue != EQueueType::kCompute && desc._queue != EQueueType::kCopy)
            return "Invalid command queue";
        if (access == EAccessType::kNone || (static_cast<std::uint32_t>(access) & ~((1u << 20) - 1)) != 0)
            return "Access requires known nonempty semantics";
        if ((static_cast<std::uint32_t>(stages) & ~static_cast<std::uint32_t>(EPipelineStage::kAll)) != 0)
            return "Access contains unknown pipeline stages";
        if (HasAnyFlags(access, EAccessType::kCommon | EAccessType::kPresent))
        {
            if (access != EAccessType::kCommon && access != EAccessType::kPresent) return "Common/Present cannot combine with accesses";
            if (stages != EPipelineStage::kNone) return "Common/Present have no execution stage";
            if (access == EAccessType::kPresent && desc._queue != EQueueType::kGraphics) return "Present requires a graphics queue";
            return nullptr;
        }
        if (stages == EPipelineStage::kNone) return "Executing access requires pipeline stages";
        if (HasAnyFlags(access, EAccessType::kStorageRead) && !HasAnyFlags(access, EAccessType::kStorageWrite) &&
            access != EAccessType::kStorageRead) return "Storage reads cannot combine with ordinary read states";
        const auto writes = access & kWriteAccessMask;
        const auto write_bits = static_cast<std::uint32_t>(writes);
        if (write_bits != 0)
        {
            if ((write_bits & (write_bits - 1)) != 0) return "Access cannot combine independent writes";
            auto allowed = writes;
            if (writes == EAccessType::kStorageWrite) allowed |= EAccessType::kShaderRead | EAccessType::kStorageRead;
            if (writes == EAccessType::kColorAttachmentWrite) allowed |= EAccessType::kColorAttachmentRead;
            if (writes == EAccessType::kDepthStencilWrite) allowed |= EAccessType::kDepthStencilRead;
            if (writes == EAccessType::kAccelerationStructureWrite) allowed |= EAccessType::kAccelerationStructureRead;
            if (HasAnyFlags(access, ~allowed)) return "Write access cannot combine with unrelated reads";
        }
        constexpr auto kCopyAccess = EAccessType::kCopyRead | EAccessType::kCopyWrite;
        constexpr auto kComputeStages = EPipelineStage::kComputeShader | EPipelineStage::kRayTracingShader | EPipelineStage::kCopy |
            EPipelineStage::kDrawIndirect | EPipelineStage::kAccelerationStructureBuild;
        if (desc._queue == EQueueType::kCopy && (HasAnyFlags(access, ~kCopyAccess) || HasAnyFlags(stages, ~EPipelineStage::kCopy)))
            return "Copy queues support only copy access/stages";
        if (desc._queue == EQueueType::kCompute && HasAnyFlags(stages, ~kComputeStages)) return "Stage is unsupported on compute queues";
        const auto require_stage = [access, stages](EAccessType mask, EPipelineStage required)
        { return !HasAnyFlags(access, mask) || HasAnyFlags(stages, required); };
        if (!require_stage(EAccessType::kShaderRead | EAccessType::kUniformRead, EPipelineStage::kAllShaders) ||
            !require_stage(EAccessType::kStorageWrite | EAccessType::kStorageRead,
                           EPipelineStage::kAllShaders | EPipelineStage::kAccelerationStructureBuild) ||
            !require_stage(EAccessType::kVertexRead | EAccessType::kIndexRead, EPipelineStage::kVertexInput) ||
            !require_stage(EAccessType::kColorAttachmentRead | EAccessType::kColorAttachmentWrite, EPipelineStage::kColorAttachment) ||
            !require_stage(EAccessType::kDepthStencilRead | EAccessType::kDepthStencilWrite, EPipelineStage::kDepthStencil) ||
            !require_stage(kCopyAccess, EPipelineStage::kCopy) ||
            !require_stage(EAccessType::kResolveRead | EAccessType::kResolveWrite, EPipelineStage::kResolve) ||
            !require_stage(EAccessType::kIndirectRead, EPipelineStage::kDrawIndirect) ||
            !require_stage(EAccessType::kAccelerationStructureWrite | EAccessType::kAccelerationStructureBuildRead,
                           EPipelineStage::kAccelerationStructureBuild) ||
            !require_stage(EAccessType::kAccelerationStructureRead, EPipelineStage::kAllShaders | EPipelineStage::kAccelerationStructureBuild))
            return "Access does not include its executing pipeline stage";
        return nullptr;
    }

    inline const char *ValidateTextureSubresourceRange(const TextureSubresourceRange &range, const TextureDesc &resource) noexcept
    {
        if (range._mip_count == 0 || range._base_mip >= resource._mip_levels || range._mip_count > resource._mip_levels - range._base_mip)
            return "Access mip range exceeds texture";
        if (range._layer_count == 0 || range._base_layer >= resource._array_layers || range._layer_count > resource._array_layers - range._base_layer)
            return "Access layer range exceeds texture";
        const auto aspects = GetFormatInfo(resource._format)._aspects;
        if (range._aspect == EFormatAspect::kNone || HasAnyFlags(range._aspect, ~aspects)) return "Access aspects exceed texture format";
        return nullptr;
    }

    inline const char *ValidateAccess(const ResourceAccessDesc &desc, const TextureDesc &resource) noexcept
    {
        if (const char *error = ValidateAccess(desc)) return error;
        if (const char *error = ValidateTextureDesc(resource)) return error;
        if (const char *error = ValidateTextureSubresourceRange(desc._texture_range, resource)) return error;
        const auto access = desc._access;
        constexpr auto kBufferOnly = EAccessType::kVertexRead | EAccessType::kIndexRead | EAccessType::kUniformRead | EAccessType::kIndirectRead |
            EAccessType::kAccelerationStructureRead | EAccessType::kAccelerationStructureWrite | EAccessType::kAccelerationStructureBuildRead;
        if (HasAnyFlags(access, kBufferOnly)) return "Buffer access cannot address a texture";
        const auto require_usage = [&resource, access](EAccessType mask, ETextureUsage usage)
        { return !HasAnyFlags(access, mask) || HasAllFlags(resource._usage, usage); };
        // StorageRead is a pure UAV read; ShaderRead alone is an SRV. The legacy read/write pair addresses a storage view.
        if (!require_usage(HasAnyFlags(access, EAccessType::kStorageWrite) ? EAccessType::kNone : EAccessType::kShaderRead, ETextureUsage::kSampled) ||
            !require_usage(EAccessType::kStorageWrite | EAccessType::kStorageRead, ETextureUsage::kStorage) ||
            !require_usage(EAccessType::kColorAttachmentRead | EAccessType::kColorAttachmentWrite, ETextureUsage::kColorAttachment) ||
            !require_usage(EAccessType::kDepthStencilRead | EAccessType::kDepthStencilWrite, ETextureUsage::kDepthStencilAttachment) ||
            !require_usage(EAccessType::kCopyRead | EAccessType::kResolveRead, ETextureUsage::kCopySource) ||
            !require_usage(EAccessType::kCopyWrite | EAccessType::kResolveWrite, ETextureUsage::kCopyDestination))
            return "Texture creation usage does not authorize access";
        if (HasAnyFlags(access, EAccessType::kColorAttachmentRead | EAccessType::kColorAttachmentWrite |
            EAccessType::kStorageWrite | EAccessType::kStorageRead) &&
            desc._texture_range._aspect != EFormatAspect::kColor) return "Color/storage accesses require color aspect";
        if (HasAnyFlags(access, EAccessType::kDepthStencilRead | EAccessType::kDepthStencilWrite) &&
            HasAnyFlags(desc._texture_range._aspect, EFormatAspect::kColor)) return "Depth/stencil access requires depth/stencil aspects";
        if (HasAnyFlags(access, EAccessType::kResolveRead) && resource._sample_count == 1) return "Resolve source must be multisampled";
        if (HasAnyFlags(access, EAccessType::kResolveWrite) && resource._sample_count != 1) return "Resolve destination must be single sampled";
        if (access == EAccessType::kPresent && (resource._dimension != ETextureDimension::k2D || resource._sample_count != 1 ||
            resource._array_layers != 1 || resource._mip_levels != 1 || desc._texture_range._aspect != EFormatAspect::kColor))
            return "Present requires a single-subresource color 2D backbuffer";
        // Backbuffer ownership/import permission is checked by the swapchain boundary, not inferred from TextureDesc.
        return nullptr;
    }

    inline const char *ValidateAccess(const ResourceAccessDesc &desc, const TextureDesc &resource, const TextureViewDesc &view) noexcept
    {
        if (const char *error = ValidateAccess(desc, resource)) return error;
        if (const char *error = ValidateTextureViewDesc(view, resource)) return error;
        const auto &range = desc._texture_range;
        const auto &view_range = view._range;
        if (!HasAllFlags(view_range._aspect, range._aspect) || range._base_mip < view_range._base_mip ||
            range._base_mip - view_range._base_mip >= view_range._mip_count ||
            range._mip_count > view_range._mip_count - (range._base_mip - view_range._base_mip) ||
            range._base_layer < view_range._base_layer || range._base_layer - view_range._base_layer >= view_range._layer_count ||
            range._layer_count > view_range._layer_count - (range._base_layer - view_range._base_layer)) return "Access exceeds texture view range";
        const auto access = desc._access;
        if (view._read_only_depth_stencil && HasAnyFlags(access, EAccessType::kDepthStencilWrite)) return "Cannot write a read-only DSV";
        const bool matches = view._type == EViewType::kSampled ? access == EAccessType::kShaderRead :
            view._type == EViewType::kStorage ? HasAnyFlags(access, EAccessType::kStorageWrite | EAccessType::kStorageRead) :
            view._type == EViewType::kColorAttachment ?
                !HasAnyFlags(access, ~(EAccessType::kColorAttachmentRead | EAccessType::kColorAttachmentWrite)) :
                !HasAnyFlags(access, ~(EAccessType::kDepthStencilRead | EAccessType::kDepthStencilWrite));
        return matches ? nullptr : "Access semantics do not match texture view";
    }

    inline const char *ValidateAccess(const ResourceAccessDesc &desc, const BufferDesc &resource) noexcept
    {
        if (const char *error = ValidateAccess(desc)) return error;
        if (const char *error = ValidateBufferDesc(resource)) return error;
        if (const char *error = ValidateBufferRange(resource, desc._buffer_range._offset, desc._buffer_range._size)) return error;
        const auto access = desc._access;
        constexpr auto kTextureOnly = EAccessType::kPresent | EAccessType::kColorAttachmentRead | EAccessType::kColorAttachmentWrite |
            EAccessType::kDepthStencilRead | EAccessType::kDepthStencilWrite | EAccessType::kResolveRead | EAccessType::kResolveWrite;
        if (HasAnyFlags(access, kTextureOnly)) return "Texture access cannot address a buffer";
        const auto require_usage = [&resource, access](EAccessType mask, EBufferUsage usage)
        { return !HasAnyFlags(access, mask) || HasAllFlags(resource._usage, usage); };
        if (!require_usage(HasAnyFlags(access, EAccessType::kStorageWrite) ? EAccessType::kNone : EAccessType::kShaderRead, EBufferUsage::kShaderResource) ||
            !require_usage(EAccessType::kStorageWrite | EAccessType::kStorageRead, EBufferUsage::kStorage) ||
            !require_usage(EAccessType::kUniformRead, EBufferUsage::kUniform) ||
            !require_usage(EAccessType::kVertexRead, EBufferUsage::kVertex) || !require_usage(EAccessType::kIndexRead, EBufferUsage::kIndex) ||
            !require_usage(EAccessType::kIndirectRead, EBufferUsage::kIndirect) || !require_usage(EAccessType::kCopyRead, EBufferUsage::kCopySource) ||
            !require_usage(EAccessType::kCopyWrite, EBufferUsage::kCopyDestination) ||
            !require_usage(EAccessType::kAccelerationStructureRead | EAccessType::kAccelerationStructureWrite, EBufferUsage::kAccelerationStructure))
            return "Buffer creation usage does not authorize access";
        if (HasAnyFlags(access, EAccessType::kAccelerationStructureBuildRead) &&
            !HasAnyFlags(resource._usage, EBufferUsage::kShaderResource | EBufferUsage::kAccelerationStructure))
            return "Acceleration structure build input requires shader-readable or acceleration storage";
        if (resource._memory == EMemoryUsage::kCpuUpload && IsWriteAccess(access)) return "GPU cannot write upload memory";
        if (resource._memory == EMemoryUsage::kCpuReadback && access != EAccessType::kCopyWrite && access != EAccessType::kCommon)
            return "Readback memory supports only GPU copy writes";
        return nullptr;
    }

    inline const char *ValidateAccess(const ResourceAccessDesc &desc, const BufferDesc &resource, const BufferViewDesc &view,
                                     const BufferViewLimits &limits = {}, const BufferDesc *counter_resource = nullptr) noexcept
    {
        if (const char *error = ValidateAccess(desc, resource)) return error;
        if (const char *error = ValidateBufferViewDesc(view, resource, limits, counter_resource)) return error;
        if (desc._buffer_range._offset < view._offset || desc._buffer_range._offset - view._offset >= view._size ||
            desc._buffer_range._size > view._size - (desc._buffer_range._offset - view._offset)) return "Access exceeds buffer view range";
        const auto access = desc._access;
        const bool matches = view._type == EBufferViewType::kConstant ? access == EAccessType::kUniformRead :
            view._type == EBufferViewType::kStorage ? HasAnyFlags(access, EAccessType::kStorageWrite | EAccessType::kStorageRead) :
            view._mode == EBufferViewMode::kAccelerationStructure ? access == EAccessType::kAccelerationStructureRead : access == EAccessType::kShaderRead;
        return matches ? nullptr : "Access semantics do not match buffer view";
    }

    enum class EResourceBarrierType : std::uint8_t { kTransition, kUavOrdering, kAliasing };
    struct ResourceBarrierDesc
    {
        EResourceBarrierType _type = EResourceBarrierType::kTransition;
        ResourceAccessDesc _before{};
        ResourceAccessDesc _after{};
    };

    // Queue changes require an external GPU Fence wait before acquire. A barrier alone never synchronizes queues.
    // The command supplies target resource(s); aliasing operands retain the existing backend lifetime protocol.
    inline const char *ValidateBarrier(const ResourceBarrierDesc &desc) noexcept
    {
        if (const char *error = ValidateAccess(desc._before)) return error;
        if (const char *error = ValidateAccess(desc._after)) return error;
        if (desc._type != EResourceBarrierType::kTransition && desc._type != EResourceBarrierType::kUavOrdering &&
            desc._type != EResourceBarrierType::kAliasing) return "Invalid barrier type";
        if (desc._type != EResourceBarrierType::kTransition && desc._before._queue != desc._after._queue)
            return "Ordering/aliasing barriers cannot transfer queues";
        if (desc._type == EResourceBarrierType::kUavOrdering)
        {
            constexpr auto kOrdered = EAccessType::kShaderRead | EAccessType::kStorageWrite | EAccessType::kStorageRead |
                EAccessType::kAccelerationStructureRead | EAccessType::kAccelerationStructureWrite | EAccessType::kAccelerationStructureBuildRead;
            if (!IsWriteAccess(desc._before._access) || HasAnyFlags(desc._before._access | desc._after._access, ~kOrdered))
                return "UAV ordering requires a preceding storage/acceleration write and compatible next access";
        }
        return nullptr;
    }

    enum class ELoadOp : std::uint8_t { kLoad, kClear, kDontCare };
    enum class EStoreOp : std::uint8_t { kStore, kDontCare };
    struct ColorClearValue { float _rgba[4] = {0.0f, 0.0f, 0.0f, 0.0f}; };
    // Depth is an explicit pass value; forward/reversed Z policy belongs to the renderer.
    struct DepthStencilClearValue { float _depth = 1.0f; std::uint32_t _stencil = 0; };
    struct RenderPassAttachmentDesc
    {
        TextureViewDesc _view{};
        ELoadOp _load_op = ELoadOp::kLoad;
        EStoreOp _store_op = EStoreOp::kStore;
        ColorClearValue _color_clear{};
        DepthStencilClearValue _depth_stencil_clear{};
        bool _read_only = false;
    };

    inline const char *ValidateRenderPassAttachment(const RenderPassAttachmentDesc &desc, const TextureDesc &resource) noexcept
    {
        if (const char *error = ValidateTextureViewDesc(desc._view, resource)) return error;
        if (desc._view._type != EViewType::kColorAttachment && desc._view._type != EViewType::kDepthStencil)
            return "Render pass attachment requires a color or depth/stencil view";
        if (desc._load_op != ELoadOp::kLoad && desc._load_op != ELoadOp::kClear && desc._load_op != ELoadOp::kDontCare)
            return "Invalid attachment load operation";
        if (desc._store_op != EStoreOp::kStore && desc._store_op != EStoreOp::kDontCare) return "Invalid attachment store operation";
        if ((desc._read_only || desc._view._read_only_depth_stencil) && (desc._view._type != EViewType::kDepthStencil || desc._load_op != ELoadOp::kLoad ||
            desc._store_op != EStoreOp::kStore)) return "Read-only attachments require a preserved depth/stencil view";
        if (desc._load_op == ELoadOp::kClear)
        {
            if (desc._view._type == EViewType::kColorAttachment)
            {
                for (float channel : desc._color_clear._rgba) if (!std::isfinite(channel)) return "Attachment clear color must be finite";
            }
            else if (!std::isfinite(desc._depth_stencil_clear._depth) || desc._depth_stencil_clear._depth < 0.0f ||
                desc._depth_stencil_clear._depth > 1.0f || desc._depth_stencil_clear._stencil > 255)
                return "Depth/stencil clear exceeds normalized depth or stencil byte range";
        }
        return nullptr;
    }
}// namespace Ailu::RHI
