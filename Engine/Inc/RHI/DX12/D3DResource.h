#pragma once
#ifndef __D3D_RESOURCE_H__
#define __D3D_RESOURCE_H__

#include "Framework/Core/CoreMinimal.h"
#include "Render/CoreType.h"
#include <algorithm>
#include <atomic>
#include <d3d12.h>
#include <wrl/client.h>

namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;

    struct ResourceStateId
    {
        u32 _index = 0u;
        u32 _generation = 0u;

        bool operator==(const ResourceStateId &) const noexcept = default;
    };

    struct ResourceStateIdHash
    {
        size_t operator()(const ResourceStateId &id) const noexcept
        {
            return std::hash<u64>{}((static_cast<u64>(id._index) << 32u) | id._generation);
        }
    };

    struct ResourceState
    {
        Render::EResourceState _state = Render::EResourceState::kCommon;
        Vector<Render::EResourceState> _subresource_states;
    };

    struct D3DResource
    {
        ComPtr<ID3D12Resource> _resource;
        ResourceStateId _state_id;
        u32 _subresource_count = 1u;

        D3DResource() = default;

        D3DResource(ID3D12Resource *resource, u32 subresource_count = 1u)
        {
            Set(resource, subresource_count);
        }

        D3DResource(ComPtr<ID3D12Resource> resource, u32 subresource_count = 1u)
            : _resource(std::move(resource)), _subresource_count(std::max(1u, subresource_count))
        {
            ResetStateId();
        }

        void Set(ID3D12Resource *resource, u32 subresource_count = 1u)
        {
            _resource = resource;
            _subresource_count = std::max(1u, subresource_count);
            if (_resource != nullptr)
                ResetStateId();
            else
                _state_id = {};
        }

        void Reset()
        {
            _resource.Reset();
            _state_id = {};
            _subresource_count = 1u;
        }

        void ResetStateId()
        {
            static std::atomic<u32> s_next_index = 1u;
            _state_id = {s_next_index.fetch_add(1u, std::memory_order_relaxed), 1u};
        }

        ID3D12Resource **GetAddressOf()
        {
            _state_id = {};
            return _resource.ReleaseAndGetAddressOf();
        }
        ID3D12Resource *Get() const { return _resource.Get(); }
        ID3D12Resource *operator->() const { return _resource.Get(); }
        explicit operator bool() const { return _resource != nullptr; }
    };

    inline Render::EResourceState GetSubresourceState(const ResourceState &state, u32 subresource)
    {
        if (state._subresource_states.empty())
            return state._state;
        return state._subresource_states[subresource];
    }

    inline void SetAllSubresourceStates(ResourceState &state, Render::EResourceState value)
    {
        state._state = value;
        state._subresource_states.clear();
    }

    inline void ExpandSubresourceStates(ResourceState &state, u32 subresource_count)
    {
        if (state._subresource_states.empty())
            state._subresource_states.assign(subresource_count, state._state);
    }

    inline void CollapseSubresourceStates(ResourceState &state)
    {
        if (state._subresource_states.empty())
            return;
        const auto value = state._subresource_states.front();
        for (const auto subresource_state: state._subresource_states)
        {
            if (subresource_state != value)
                return;
        }
        SetAllSubresourceStates(state, value);
    }

    namespace D3DConvertUtils
    {
        struct ResourceStateMapping
        {
            Render::EResourceState _state;
            D3D12_RESOURCE_STATES _native_state;
        };

        inline constexpr ResourceStateMapping kResourceStateMappings[] = {
            {Render::EResourceState::kVertexAndConstantBuffer, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER},
            {Render::EResourceState::kIndexBuffer, D3D12_RESOURCE_STATE_INDEX_BUFFER},
            {Render::EResourceState::kRenderTarget, D3D12_RESOURCE_STATE_RENDER_TARGET},
            {Render::EResourceState::kUnorderedAccess, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
            {Render::EResourceState::kDepthWrite, D3D12_RESOURCE_STATE_DEPTH_WRITE},
            {Render::EResourceState::kDepthRead, D3D12_RESOURCE_STATE_DEPTH_READ},
            {Render::EResourceState::kNonPixelShaderResource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE},
            {Render::EResourceState::kPixelShaderResource, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE},
            {Render::EResourceState::kStreamOut, D3D12_RESOURCE_STATE_STREAM_OUT},
            {Render::EResourceState::kIndirectArgument, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT},
            {Render::EResourceState::kCopyDest, D3D12_RESOURCE_STATE_COPY_DEST},
            {Render::EResourceState::kCopySource, D3D12_RESOURCE_STATE_COPY_SOURCE},
            {Render::EResourceState::kResolveDest, D3D12_RESOURCE_STATE_RESOLVE_DEST},
            {Render::EResourceState::kResolveSource, D3D12_RESOURCE_STATE_RESOLVE_SOURCE},
            {Render::EResourceState::kRaytracingAccelerationStructure, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE},
            {Render::EResourceState::kShadingRateSource, D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE},
            {Render::EResourceState::kVideoDecodeRead, D3D12_RESOURCE_STATE_VIDEO_DECODE_READ},
            {Render::EResourceState::kVideoDecodeWrite, D3D12_RESOURCE_STATE_VIDEO_DECODE_WRITE},
            {Render::EResourceState::kVideoProcessRead, D3D12_RESOURCE_STATE_VIDEO_PROCESS_READ},
            {Render::EResourceState::kVideoProcessWrite, D3D12_RESOURCE_STATE_VIDEO_PROCESS_WRITE},
            {Render::EResourceState::kVideoEncodeRead, D3D12_RESOURCE_STATE_VIDEO_ENCODE_READ},
            {Render::EResourceState::kVideoEncodeWrite, D3D12_RESOURCE_STATE_VIDEO_ENCODE_WRITE}};

        inline bool TryFromALResState(Render::EResourceState state, D3D12_RESOURCE_STATES &out_state)
        {
            if (!Render::IsValidResourceState(state))
                return false;
            u32 native_bits = 0u;
            for (const auto &mapping : kResourceStateMappings)
                if (state & mapping._state)
                    native_bits |= static_cast<u32>(mapping._native_state);
            out_state = static_cast<D3D12_RESOURCE_STATES>(native_bits);
            return true;
        }

        inline bool TryToALResState(D3D12_RESOURCE_STATES state, Render::EResourceState &out_state)
        {
            const u32 native_bits = static_cast<u32>(state);
            u32 remaining_bits = native_bits, public_bits = 0u;
            for (const auto &mapping : kResourceStateMappings)
                if ((native_bits & static_cast<u32>(mapping._native_state)) != 0u)
                {
                    remaining_bits &= ~static_cast<u32>(mapping._native_state);
                    public_bits |= static_cast<u32>(mapping._state);
                }
            const auto public_state = static_cast<Render::EResourceState>(public_bits);
            if (remaining_bits != 0u || !Render::IsValidResourceState(public_state))
                return false;
            // Native COMMON/PRESENT share zero; only an explicit public request identifies presentation.
            out_state = public_state;
            return true;
        }

        inline Render::EResourceState ToALResState(D3D12_RESOURCE_STATES state)
        {
            Render::EResourceState public_state;
            if (!TryToALResState(state, public_state))
                throw std::invalid_argument("Unsupported or invalid DX12 resource state mask");
            return public_state;
        }

        inline D3D12_RESOURCE_STATES FromALResState(Render::EResourceState state)
        {
            D3D12_RESOURCE_STATES native_state;
            if (!TryFromALResState(state, native_state))
                throw std::invalid_argument("Invalid public resource state mask");
            return native_state;
        }

        inline bool IsStateCompatible(D3D12_RESOURCE_STATES current_state, D3D12_RESOURCE_STATES required_state)
        {
            return Render::IsResourceStateCompatible(ToALResState(current_state), ToALResState(required_state));
        }
    }
}

#endif // !__D3D_RESOURCE_H__
