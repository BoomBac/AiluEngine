#pragma once

#include "RHI/DX12/D3DResource.h"
#include "RHI/Types/CommandTypes.h"

namespace Ailu::RHI::DX12
{
    // Explicit legacy-barrier adapter. Stages choose Pixel/NonPixel SRV state; ordering is a separate command.
    inline D3D12_RESOURCE_STATES ToD3DResourceState(const ResourceAccessDesc &desc)
    {
        if (const auto *error = ValidateAccess(desc)) throw std::invalid_argument(error);
        using A = EAccessType;
        using S = EPipelineStage;
        const auto access = desc._access;
        if (access == A::kCommon || access == A::kPresent || access == A::kNone) return D3D12_RESOURCE_STATE_COMMON;
        if (HasAnyFlags(access, A::kStorageWrite | A::kStorageRead)) return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        if (HasAnyFlags(access, A::kAccelerationStructureRead | A::kAccelerationStructureWrite))
        {
            if (HasAnyFlags(access, ~(A::kAccelerationStructureRead | A::kAccelerationStructureWrite)))
                throw std::invalid_argument("DX12 acceleration structure state cannot combine with other access states");
            return D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
        }
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        if (HasAnyFlags(access, A::kShaderRead))
        {
            if (HasAnyFlags(desc._stages, S::kPixelShader)) state |= D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            constexpr auto kNonPixel = S::kVertexShader | S::kHullShader | S::kDomainShader | S::kGeometryShader |
                                       S::kComputeShader | S::kRayTracingShader;
            if (HasAnyFlags(desc._stages, kNonPixel)) state |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }
        if (HasAnyFlags(access, A::kVertexRead | A::kUniformRead)) state |= D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        if (HasAnyFlags(access, A::kIndexRead)) state |= D3D12_RESOURCE_STATE_INDEX_BUFFER;
        if (HasAnyFlags(access, A::kIndirectRead)) state |= D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
        if (HasAnyFlags(access, A::kColorAttachmentRead | A::kColorAttachmentWrite)) state |= D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (HasAnyFlags(access, A::kDepthStencilRead)) state |= D3D12_RESOURCE_STATE_DEPTH_READ;
        if (HasAnyFlags(access, A::kDepthStencilWrite)) state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        if (HasAnyFlags(access, A::kCopyRead)) state |= D3D12_RESOURCE_STATE_COPY_SOURCE;
        if (HasAnyFlags(access, A::kCopyWrite)) state |= D3D12_RESOURCE_STATE_COPY_DEST;
        if (HasAnyFlags(access, A::kResolveRead)) state |= D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
        if (HasAnyFlags(access, A::kResolveWrite)) state |= D3D12_RESOURCE_STATE_RESOLVE_DEST;
        if (HasAnyFlags(access, A::kAccelerationStructureBuildRead)) state |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        // Legacy D3D12 cannot combine a UAV/RTV/AS write interpretation with independent read states.
        D3DConvertUtils::ToALResState(state);
        return state;
    }

    inline Render::EResourceState ToTrackedResourceState(const ResourceAccessDesc &desc)
    {
        const auto native_state = ToD3DResourceState(desc);
        return desc._access == EAccessType::kPresent ? Render::EResourceState::kPresent : D3DConvertUtils::ToALResState(native_state);
    }

    inline D3D12_RESOURCE_BARRIER BuildD3DOrderingBarrier(const ResourceBarrierDesc &desc, ID3D12Resource *before, ID3D12Resource *after)
    {
        if (const auto *error = ValidateBarrier(desc)) throw std::invalid_argument(error);
        D3D12_RESOURCE_BARRIER barrier{};
        if (desc._type == EResourceBarrierType::kUavOrdering)
        {
            if (before != after) throw std::invalid_argument("A resource UAV ordering barrier cannot name two different resources");
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = after;
        }
        else if (desc._type == EResourceBarrierType::kAliasing)
        {
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
            barrier.Aliasing = {before, after};
        }
        else throw std::invalid_argument("Transitions must resolve their actual before state through the existing tracker");
        return barrier;
    }
}
