#include "RHI/DX12/D3DPipelineDesc.h"
#include "Render/GraphicsPipelineStateObject.h"
#include <iostream>
#include <exception>

int main()
{
    try
    {
        using namespace Ailu::Render;
        const auto convert = [](const DepthStencilState &state)
        {
            GraphicsPipelineStateInitializer initializer;
            initializer._depth_stencil_state = state;
            auto pipeline = Ailu::RHI::DX12::AdaptLegacyGraphicsPipelineDesc(initializer);
            // Production fills shader identities from its retained snapshot after adapting legacy render state.
            // This CPU conversion test needs a valid identity but never creates native shader bytecode or a GPU PSO.
            pipeline._shaders = {{Ailu::RHI::EShaderStage::kVertex, 1u, 2u}};
            D3D12_GRAPHICS_PIPELINE_STATE_DESC native{};
            std::vector<D3D12_INPUT_ELEMENT_DESC> input_elements;
            Ailu::RHI::DX12::ConvertGraphicsPipelineDesc(pipeline, native, input_elements);
            std::cout << "depth input_compare=" << static_cast<unsigned>(state._depth_test_func)
                      << " input_write=" << state._b_depth_write
                      << " copied_compare=" << static_cast<unsigned>(initializer._depth_stencil_state._depth_test_func)
                      << " pipeline_compare=" << static_cast<unsigned>(pipeline._depth_stencil._depth_compare)
                      << " pipeline_test=" << pipeline._depth_stencil._depth_test_enabled
                      << " native_enable=" << native.DepthStencilState.DepthEnable
                      << " native_write=" << native.DepthStencilState.DepthWriteMask
                      << " native_func=" << native.DepthStencilState.DepthFunc << std::endl;
            return native.DepthStencilState;
        };
        DepthStencilState state{};
        state._depth_test_func = ECompareFunc::kAlways;
        state._b_depth_write = true;
        auto desc = convert(state);
        if (!desc.DepthEnable || desc.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ALL || desc.DepthFunc != D3D12_COMPARISON_FUNC_ALWAYS)
            return 1;
        state._b_depth_write = false;
        desc = convert(state);
        if (desc.DepthEnable || desc.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ZERO)
            return 2;
        state._depth_test_func = ECompareFunc::kLess;
        desc = convert(state);
        if (!desc.DepthEnable || desc.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ZERO || desc.DepthFunc != D3D12_COMPARISON_FUNC_LESS)
            return 3;
        state._depth_test_func = ECompareFunc::kNever;
        state._b_depth_write = true;
        desc = convert(state);
        if (!desc.DepthEnable || desc.DepthFunc != D3D12_COMPARISON_FUNC_NEVER)
            return 4;
        state._b_depth_write = false;
        desc = convert(state);
        if (!desc.DepthEnable || desc.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ZERO || desc.DepthFunc != D3D12_COMPARISON_FUNC_NEVER)
            return 5;
        std::cout << "PASS: unconditional depth writes, read-only tests and depth-free draws retain their DX12 semantics.\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "D3DDepthStencilSmoke exception: " << error.what() << std::endl;
        return 10;
    }
}
