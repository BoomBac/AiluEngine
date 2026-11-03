#pragma once

#include "Framework/Platform/Api.h"
#include "RHI/Types/PipelineDesc.h"
#include <d3d12.h>
#include <vector>

namespace Ailu::Render { struct GraphicsPipelineStateInitializer; struct GraphicsPsoKeyDesc; }

namespace Ailu::RHI::DX12
{
    // Returned descriptions own semantic strings. Native input elements borrow them and must not outlive the description.
    AILU_API GraphicsPipelineDesc AdaptLegacyGraphicsPipelineDesc(const Render::GraphicsPipelineStateInitializer &initializer);
    // Recipe state is a versioned backend DTO. Preserve shader/layout identities; restore all effective native input fields.
    // IA buffer stride is dynamic: retain a sufficient current stride, otherwise expose the minimum byte extent for replay.
    AILU_API void AdaptCanonicalGraphicsPsoState(const Render::GraphicsPsoKeyDesc &state, GraphicsPipelineDesc &desc);
    // Shader bytecode/root signature are supplied by the existing immutable shader snapshot owner.
    AILU_API void ConvertGraphicsPipelineDesc(const GraphicsPipelineDesc &desc, D3D12_GRAPHICS_PIPELINE_STATE_DESC &native,
                                             std::vector<D3D12_INPUT_ELEMENT_DESC> &input_elements);
    AILU_API D3D_PRIMITIVE_TOPOLOGY ToD3DPrimitiveTopology(EPrimitiveTopology topology, std::uint32_t patch_control_points = 0);
}
