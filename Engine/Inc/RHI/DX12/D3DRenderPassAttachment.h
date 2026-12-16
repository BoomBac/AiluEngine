#pragma once

#include "RHI/Types/CommandTypes.h"
#include "RHI/DX12/D3DFormat.h"
#include <d3d12.h>

namespace Ailu::RHI::DX12
{
    // Descriptor conversion only. The caller owns attachment handles, pass recording, resource access and device capability checks.
    // A read-only DSV still requires matching native DSV flags; preservation here does not grant writes or transition its state.
    inline const char *BuildRenderPassAttachmentAccess(const RenderPassAttachmentDesc &desc, const TextureDesc &resource,
                                                      D3D12_RENDER_PASS_BEGINNING_ACCESS &beginning,
                                                      D3D12_RENDER_PASS_ENDING_ACCESS &ending) noexcept
    {
        beginning = {};
        ending = {};
        if (const char *error = ValidateRenderPassAttachment(desc, resource)) return error;
        D3D12_RENDER_PASS_BEGINNING_ACCESS native_beginning{};
        D3D12_RENDER_PASS_ENDING_ACCESS native_ending{};
        switch (desc._load_op)
        {
        case ELoadOp::kLoad: native_beginning.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE; break;
        case ELoadOp::kDontCare: native_beginning.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_DISCARD; break;
        case ELoadOp::kClear:
        {
            native_beginning.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR;
            auto &clear = native_beginning.Clear.ClearValue;
            const bool color = desc._view._type == EViewType::kColorAttachment;
            const auto kind = color ? EFormatViewKind::kRenderTarget : EFormatViewKind::kDepthStencil;
            if (ToDxgiViewFormat(resource._format, desc._view._format, kind, desc._view._range._aspect,
                                 resource._allow_view_reinterpretation, clear.Format) != EFormatStatus::kSuccess)
                return "Attachment clear format cannot be mapped to DX12";
            if (color)
            {
                for (std::uint32_t channel = 0; channel < 4; ++channel) clear.Color[channel] = desc._color_clear._rgba[channel];
            }
            else
            {
                clear.DepthStencil.Depth = desc._depth_stencil_clear._depth;
                clear.DepthStencil.Stencil = static_cast<UINT8>(desc._depth_stencil_clear._stencil);
            }
            break;
        }
        default: return "Invalid attachment load operation";
        }
        switch (desc._store_op)
        {
        case EStoreOp::kStore: native_ending.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE; break;
        case EStoreOp::kDontCare: native_ending.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD; break;
        default: return "Invalid attachment store operation";
        }
        beginning = native_beginning;
        ending = native_ending;
        return nullptr;
    }
}// namespace Ailu::RHI::DX12
