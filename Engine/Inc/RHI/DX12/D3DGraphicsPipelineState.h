#pragma once
#ifndef __D3DGFX_PIPELINE_STATE_H__
#define __D3DGFX_PIPELINE_STATE_H__
#include <d3dx12.h>
#include "RHI/DX12/D3DNullBuffer.h"
#include "Render/PsoCompiler.h"

#include "Framework/Common/Hash.hpp"
#include "Render/GraphicsPipelineStateObject.h"




namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;
    static DXGI_FORMAT ShaderDataTypeToDGXIFormat(Render::EShaderDateType type)
    {
        switch (type)
        {
            case Render::EShaderDateType::kFloat:
                return DXGI_FORMAT_R32_FLOAT;
            case Render::EShaderDateType::kFloat2:
                return DXGI_FORMAT_R32G32_FLOAT;
            case Render::EShaderDateType::kFloat3:
                return DXGI_FORMAT_R32G32B32_FLOAT;
            case Render::EShaderDateType::kFloat4:
                return DXGI_FORMAT_R32G32B32A32_FLOAT;
            case Render::EShaderDateType::kMat3:
                return DXGI_FORMAT_UNKNOWN;
            case Render::EShaderDateType::kMat4:
                return DXGI_FORMAT_UNKNOWN;
            case Render::EShaderDateType::kInt:
                return DXGI_FORMAT_R32_SINT;
            case Render::EShaderDateType::kInt2:
                return DXGI_FORMAT_R32G32_SINT;
            case Render::EShaderDateType::kInt3:
                return DXGI_FORMAT_R32G32B32_SINT;
            case Render::EShaderDateType::kInt4:
                return DXGI_FORMAT_R32G32B32A32_SINT;
            case Render::EShaderDateType::kuInt:
                return DXGI_FORMAT_R32_UINT;
            case Render::EShaderDateType::kuInt2:
                return DXGI_FORMAT_R32G32_UINT;
            case Render::EShaderDateType::kuInt3:
                return DXGI_FORMAT_R32G32B32_UINT;
            case Render::EShaderDateType::kuInt4:
                return DXGI_FORMAT_R32G32B32A32_UINT;
            case Render::EShaderDateType::kBool:
                return DXGI_FORMAT_R8_UINT;
        }
        AL_ASSERT_MSG(false, "Unknown ShaderDateType or DGXI format");
        return DXGI_FORMAT_UNKNOWN;
    }

    static std::tuple<D3D12_INPUT_ELEMENT_DESC *, u32> ConvertToD3DInputLayout(const Render::VertexBufferLayout &layout)
    {
        static D3D12_INPUT_ELEMENT_DESC cache_desc[10]{};
        if (layout.GetDescCount() > 10)
        {
            AL_ASSERT_MSG(false, "LayoutDesc count must less than 10");
            return std::make_tuple<D3D12_INPUT_ELEMENT_DESC *, u32>(nullptr, 0);
        }
        u32 desc_count = 0u;
        for (const auto &desc: layout)
        {
            cache_desc[desc_count++] = {Render::RenderConstants::GetVertexSemanticName(desc._semantic),
                                        Render::RenderConstants::GetVertexSemanticIndex(desc._semantic),
                                        ShaderDataTypeToDGXIFormat(desc.Type), desc.Stream, desc.Offset,
                                        D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
        }
        return std::make_tuple<D3D12_INPUT_ELEMENT_DESC *, u32>(&cache_desc[0], std::move(desc_count));
    }

    struct D3DGraphicsShaderSnapshot;

    struct D3DGraphicsPsoRequest final : Render::GraphicsPsoRequest
    {
        Ref<const D3DGraphicsShaderSnapshot> _vertex;
        Ref<const D3DGraphicsShaderSnapshot> _pixel;
        std::vector<D3D12_INPUT_ELEMENT_DESC> _input_elements;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC _native{};
    };

    class D3DGraphicsPipelineState : public Render::GraphicsPipelineStateObject
    {
    public:
        static Ref<const Render::GraphicsPsoRequest> BuildRequest(
            const Render::GraphicsPipelineStateInitializer &initializer, u16 pass_index,
            Render::ShaderVariantHash variant_hash,
            Ref<const D3DGraphicsShaderSnapshot> snapshot = nullptr,
            const RHI::GraphicsPipelineDesc *pipeline_desc = nullptr);
        D3DGraphicsPipelineState(const Ref<const Render::GraphicsPsoRequest> &request);
        ~D3DGraphicsPipelineState();
        bool IsCompilationComplete() const final
        { return _pso_future.IsReady(); }
        void WaitForCompilation() const final { _pso_future.Get(); }
        Render::NativeHandle NativeResource() final
        {
            return {Render::RendererAPI::ERenderAPI::kDirectX12, _pso_future.IsReady() ? _pso_future.Get().Get() : nullptr};
        }

    private:
        void BindImpl(Render::RHICommandBuffer *rhi_cmd, const Render::BindParams& params) final;
        void UploadImpl(Render::GraphicsContext *ctx, Render::RHICommandBuffer *rhi_cmd, Render::UploadParams *params) final;
        void BindResource(Render::RHICommandBuffer *cmd, const Render::ResolvedPipelineBinding &res);

    private:
        D3D12_GRAPHICS_PIPELINE_STATE_DESC _d3d_pso_desc;
        Render::PsoCompileFuture<ComPtr<ID3D12PipelineState>> _pso_future;
        ComPtr<ID3D12RootSignature> _p_sig;
        Array<i16, 5> _global_descriptor_slots{-1, -1, -1, -1, -1};
        Array<ENullBufferType, 32> _null_buffer_types;
    };
}// namespace Ailu::RHI::DX12


#endif// !D3DGFX_PIPELINE_STATE_H__
