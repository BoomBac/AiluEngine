#pragma once
#ifndef __D3DSHADER_H__
#define __D3DSHADER_H__
#include <../Ext/d3dx12.h>
#include <d3d12shader.h>
#include <map>
#include <unordered_map>

#include "Render/RenderConstants.h"
#include "Render/Shader.h"
#include "Render/PsoCompiler.h"
#include "Render/ShaderArtifact.h"
#include "RHI/DX12/D3DNullBuffer.h"


using Microsoft::WRL::ComPtr;
using Ailu::Render::EShaderDateType;
using Ailu::Render::EShaderType;
using Ailu::Render::Shader;
using Ailu::Render::ComputeShader;
using Ailu::Render::VertexInputLayout;
using Ailu::Render::RasterizerState;
using Ailu::Render::EBlendFactor;
using Ailu::Render::EBlendOp;
using Ailu::Render::BlendState;
using Ailu::Render::EColorMask;
using Ailu::Render::ECompareFunc;
using Ailu::Render::EStencilOp;
using Ailu::Render::DepthStencilState;
using Ailu::Render::ETopology;
using Ailu::Render::ShaderVariantHash;
using Ailu::Render::ECullMode;
using Ailu::Render::EFillMode;
using Ailu::Render::EVertexSemantic;

namespace Ailu::RHI::DX12
{
    namespace D3DConvertUtils
    {
        static EShaderDateType GetShaderDataType(EVertexSemantic semantic, u8 mask)
        {
            if (semantic == EVertexSemantic::kPosition || semantic == EVertexSemantic::kNormal ||
                semantic == EVertexSemantic::kTangent || semantic == EVertexSemantic::kColor ||
                semantic == EVertexSemantic::kBoneWeight || Render::RenderConstants::IsTexcoordSemantic(semantic))
            {
                if (mask == 15)//1111b
                    return EShaderDateType::kFloat4;
                else if (mask == 7)//111b
                    return EShaderDateType::kFloat3;
                else if (mask == 3)
                    return EShaderDateType::kFloat2;
                else if (mask == 1)
                    return EShaderDateType::kFloat;
                else
                    return EShaderDateType::kNone;
            }
            else if (semantic == EVertexSemantic::kBoneIndex)
            {
                if (mask == 15)
                    return EShaderDateType::kuInt4;
                else if (mask == 7)
                    return EShaderDateType::kuInt3;
                else if (mask == 3)
                    return EShaderDateType::kuInt2;
                else if (mask == 1)
                    return EShaderDateType::kuInt;
                else
                    return EShaderDateType::kNone;
            }
            else if (semantic == EVertexSemantic::kVertexIndex || semantic == EVertexSemantic::kInstanceID)
                return EShaderDateType::kNone;
            return EShaderDateType::kNone;
        }
        
        static DXGI_FORMAT GetGXGIFormatByShaderDataType(EShaderDateType data_type)
        {
            switch (data_type)
            {
                case EShaderDateType::kFloat4:
                    return DXGI_FORMAT_R32G32B32A32_FLOAT;
                case EShaderDateType::kFloat3:
                    return DXGI_FORMAT_R32G32B32_FLOAT;
                case EShaderDateType::kFloat2:
                    return DXGI_FORMAT_R32G32_FLOAT;
                case EShaderDateType::kuInt4:
                    return DXGI_FORMAT_R32G32B32A32_UINT;
                case EShaderDateType::kuInt3:
                    return DXGI_FORMAT_R32G32B32_UINT;
                case EShaderDateType::kuInt2:
                    return DXGI_FORMAT_R32G32_UINT;
                case EShaderDateType::kuInt:
                    return DXGI_FORMAT_R32_UINT;
                default:
                    return DXGI_FORMAT_UNKNOWN;
            }
        }
        
        static std::tuple<D3D12_INPUT_ELEMENT_DESC *, u8> ConvertToD3D12InputLayout(const VertexInputLayout &layout)
        {
            static D3D12_INPUT_ELEMENT_DESC desc_arr[Render::RenderConstants::kMaxVertexAttrNum];
            u8 layout_index = 0;
            for (auto &it: layout)
            {

                desc_arr[layout_index++] = D3D12_INPUT_ELEMENT_DESC{
                    Render::RenderConstants::GetVertexSemanticName(it._semantic),
                    Render::RenderConstants::GetVertexSemanticIndex(it._semantic),
                    GetGXGIFormatByShaderDataType(it.Type), it.Stream, it.Offset,
                    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
            }
            return std::make_tuple(desc_arr, layout_index + 1);
        }

        static D3D12_RASTERIZER_DESC ConvertToD3D12RasterizerDesc(const RasterizerState &state)
        {
            auto raster_state = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
            if (state._cull_mode == Render::ECullMode::kFront) raster_state.CullMode = D3D12_CULL_MODE_FRONT;
            else if (state._cull_mode == Render::ECullMode::kNone)
                raster_state.CullMode = D3D12_CULL_MODE_NONE;
            else
                raster_state.CullMode = D3D12_CULL_MODE_BACK;
            if (state._fill_mode == Render::EFillMode::kWireframe) raster_state.FillMode = D3D12_FILL_MODE_WIREFRAME;
            else
                raster_state.FillMode = D3D12_FILL_MODE_SOLID;
            raster_state.ConservativeRaster = state._is_conservative ? D3D12_CONSERVATIVE_RASTERIZATION_MODE::D3D12_CONSERVATIVE_RASTERIZATION_MODE_ON : D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
            return raster_state;
        }

        static D3D12_BLEND ConvertToD3D12BlendFactor(const Render::EBlendFactor &factor)
        {
            switch (factor)
            {
                case Render::EBlendFactor::kZero:
                    return D3D12_BLEND_ZERO;
                case Render::EBlendFactor::kOne:
                    return D3D12_BLEND_ONE;
                case Render::EBlendFactor::kSrcColor:
                    return D3D12_BLEND_SRC_COLOR;
                case Render::EBlendFactor::kOneMinusSrcColor:
                    return D3D12_BLEND_INV_SRC_COLOR;
                case Render::EBlendFactor::kDstColor:
                    return D3D12_BLEND_DEST_COLOR;
                case Render::EBlendFactor::kOneMinusDstColor:
                    return D3D12_BLEND_INV_DEST_COLOR;
                case Render::EBlendFactor::kSrcAlpha:
                    return D3D12_BLEND_SRC_ALPHA;
                case Render::EBlendFactor::kOneMinusSrcAlpha:
                    return D3D12_BLEND_INV_SRC_ALPHA;
                case Render::EBlendFactor::kDstAlpha:
                    return D3D12_BLEND_DEST_ALPHA;
                case Render::EBlendFactor::kOneMinusDstAlpha:
                    return D3D12_BLEND_INV_DEST_ALPHA;
                    //case Render::EBlendFactor::kConstantColor:          return
                    //case Render::EBlendFactor::kOneMinusConstantColor:  return
                    //case Render::EBlendFactor::kConstantAlpha:          return
                    //case Render::EBlendFactor::kOneMinusConstantAlpha:  return
                    //case Render::EBlendFactor::kSrcAlphaSaturate:       return
                case Render::EBlendFactor::kSrc1Color:
                    return D3D12_BLEND_SRC1_COLOR;
                case Render::EBlendFactor::kOneMinusSrc1Color:
                    return D3D12_BLEND_INV_SRC1_COLOR;
                case Render::EBlendFactor::kSrc1Alpha:
                    return D3D12_BLEND_SRC1_ALPHA;
                case Render::EBlendFactor::kOneMinusSrc1Alpha:
                    return D3D12_BLEND_INV_SRC1_ALPHA;
            }
            return D3D12_BLEND_ZERO;
        }

        static D3D12_BLEND_OP ConvertToD3D12BlendOp(const Render::EBlendOp &op)
        {
            switch (op)
            {
                case Render::EBlendOp::kAdd:
                    return D3D12_BLEND_OP_ADD;
                case Render::EBlendOp::kMax:
                    return D3D12_BLEND_OP_MAX;
                case Render::EBlendOp::kMin:
                    return D3D12_BLEND_OP_MIN;
                case Render::EBlendOp::kReverseSubtract:
                    return D3D12_BLEND_OP_REV_SUBTRACT;
                case Render::EBlendOp::kSubtract:
                    return D3D12_BLEND_OP_SUBTRACT;
            }
            return D3D12_BLEND_OP_ADD;
        }

        static u8 ConvertToD3DBlendColorMask(const EColorMask &mask)
        {
            switch (mask)
            {
                case EColorMask::kRED:
                    return D3D12_COLOR_WRITE_ENABLE_RED;
                case EColorMask::kGREEN:
                    return D3D12_COLOR_WRITE_ENABLE_GREEN;
                case EColorMask::kBLUE:
                    return D3D12_COLOR_WRITE_ENABLE_BLUE;
                case EColorMask::kALPHA:
                    return D3D12_COLOR_WRITE_ENABLE_ALPHA;
                case EColorMask::k_NONE:
                    return 0u;
                case EColorMask::k_RGB:
                    return (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE);
                case EColorMask::k_RGBA:
                    return D3D12_COLOR_WRITE_ENABLE_ALL;
                case EColorMask::k_RG:
                    return (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN);
                case EColorMask::k_BA:
                    return (D3D12_COLOR_WRITE_ENABLE_BLUE | D3D12_COLOR_WRITE_ENABLE_ALPHA);
            }
            return D3D12_COLOR_WRITE_ENABLE_ALL;
        }

        static D3D12_BLEND_DESC ConvertToD3D12BlendDesc(const BlendState &state, const u8 &rt_num)
        {
            auto blend_state = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
            for (size_t i = 0; i < rt_num; i++)
            {
                blend_state.RenderTarget[i].BlendEnable = state._b_enable;
                blend_state.RenderTarget[i].BlendOp = ConvertToD3D12BlendOp(state._color_op);
                blend_state.RenderTarget[i].BlendOpAlpha = ConvertToD3D12BlendOp(state._alpha_op);
                blend_state.RenderTarget[i].SrcBlend = ConvertToD3D12BlendFactor(state._src_color);
                blend_state.RenderTarget[i].SrcBlendAlpha = ConvertToD3D12BlendFactor(state._src_alpha);
                blend_state.RenderTarget[i].DestBlend = ConvertToD3D12BlendFactor(state._dst_color);
                blend_state.RenderTarget[i].DestBlendAlpha = ConvertToD3D12BlendFactor(state._dst_alpha);
                blend_state.RenderTarget[i].RenderTargetWriteMask = ConvertToD3DBlendColorMask(state._color_mask);
            }
            return blend_state;
        }

        static D3D12_BLEND_DESC ConvertToD3D12BlendDesc(const BlendState &state)
        {
            return ConvertToD3D12BlendDesc(state, 1);
        }

        static D3D12_COMPARISON_FUNC ConvertToD3D12CompareFunc(const ECompareFunc &func)
        {
            switch (func)
            {
                case ECompareFunc::kLess:
                    return D3D12_COMPARISON_FUNC_LESS;
                case ECompareFunc::kLessEqual:
                    return D3D12_COMPARISON_FUNC_LESS_EQUAL;
                case ECompareFunc::kGreater:
                    return D3D12_COMPARISON_FUNC_GREATER;
                case ECompareFunc::kGreaterEqual:
                    return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                case ECompareFunc::kAlways:
                    return D3D12_COMPARISON_FUNC_ALWAYS;
                case ECompareFunc::kNever:
                    return D3D12_COMPARISON_FUNC_NEVER;
                case ECompareFunc::kEqual:
                    return D3D12_COMPARISON_FUNC_EQUAL;
                case ECompareFunc::kNotEqual:
                    return D3D12_COMPARISON_FUNC_NOT_EQUAL;
            }
            return D3D12_COMPARISON_FUNC_LESS;
        }

        static D3D12_STENCIL_OP ConvertToD3D12StencilOp(const Render::EStencilOp &op)
        {
            switch (op)
            {
                case Render::EStencilOp::kKeep:
                    return D3D12_STENCIL_OP_KEEP;
                case Render::EStencilOp::kZero:
                    return D3D12_STENCIL_OP_ZERO;
                case Render::EStencilOp::kReplace:
                    return D3D12_STENCIL_OP_REPLACE;
                case Render::EStencilOp::kIncrementAndClamp:
                    return D3D12_STENCIL_OP_INCR_SAT;
                case Render::EStencilOp::kDecrementAndClamp:
                    return D3D12_STENCIL_OP_DECR_SAT;
                case Render::EStencilOp::kInvert:
                    return D3D12_STENCIL_OP_INVERT;
                case Render::EStencilOp::kIncrement:
                    return D3D12_STENCIL_OP_INCR;
                case Render::EStencilOp::kDecrement:
                    return D3D12_STENCIL_OP_DECR;
            }
            return D3D12_STENCIL_OP_KEEP;
        }

        static D3D12_DEPTH_STENCIL_DESC ConvertToD3D12DepthStencilDesc(const DepthStencilState &state)
        {
            auto ds_state = CD3DX12_DEPTH_STENCIL_DESC(CD3DX12_DEFAULT{});
            ds_state.DepthEnable = state._b_depth_write ||
                                   (state._depth_test_func != ECompareFunc::kAlways && state._depth_test_func != ECompareFunc::kNever);
            ds_state.DepthFunc = ConvertToD3D12CompareFunc(state._depth_test_func);
            ds_state.StencilEnable = state._b_front_stencil;
            if (state._b_front_stencil)
            {
                ds_state.FrontFace.StencilFunc = ConvertToD3D12CompareFunc(state._stencil_test_func);
                ds_state.FrontFace.StencilPassOp = ConvertToD3D12StencilOp(state._stencil_test_pass_op);
                ds_state.BackFace.StencilFunc = ds_state.FrontFace.StencilFunc;
                ds_state.BackFace.StencilPassOp = ds_state.FrontFace.StencilPassOp;
            }
            ds_state.DepthWriteMask = state._b_depth_write ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            return ds_state;
        }

        static D3D12_PRIMITIVE_TOPOLOGY_TYPE ConvertToDXTopologyType(const ETopology &Topology)
        {
            switch (Topology)
            {
                case ETopology::kPoint:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
                case ETopology::kLine:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
                case ETopology::kTriangle:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                case ETopology::kTriangleStrip:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                case ETopology::kPatch:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
            }
            return D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        }

        static D3D_PRIMITIVE_TOPOLOGY ConvertToDXTopology(const ETopology &Topology)
        {
            switch (Topology)
            {
                case ETopology::kPoint:
                    return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
                case ETopology::kLine:
                    return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_LINELIST;
                case ETopology::kTriangle:
                    return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                case ETopology::kTriangleStrip:
                    return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
                case ETopology::kPatch:
                    return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST;
            }
            return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
        }
    }// namespace D3DConvertUtils

    struct D3DGraphicsShaderSnapshot
    {
        Render::GraphicsShaderContentIdentity _content;
        u64 _revision = 0;
        u64 _runtime_id = 0;
        ComPtr<ID3DBlob> _vertex_shader;
        ComPtr<ID3DBlob> _pixel_shader;
        ComPtr<ID3DBlob> _geometry_shader;
        ComPtr<ID3D12RootSignature> _root_signature;
        Vector<D3D12_INPUT_ELEMENT_DESC> _input_layout;
        VertexInputLayout _vertex_layout;
        BlendState _blend_state;
        RasterizerState _raster_state;
        DepthStencilState _depth_stencil_state;
        ETopology _topology = ETopology::kTriangle;
        Render::ShaderReflectionResourceMap _bindings;
        std::unordered_map<String, ENullBufferType> _null_buffer_types;
        std::set<String> _keywords;
        String _pass_name;
    };

    class D3DShader : public Shader
    {
        struct D3DShaderElement
        {
            struct D3DVariantElement
            {
                Vector<D3D_SHADER_MACRO> _keyword_defines;
                ComPtr<ID3D12RootSignature> _p_sig;
                Vector<CD3DX12_ROOT_PARAMETER1> _root_parameters;
                ComPtr<ID3DBlob> _p_vblob = nullptr;
                ComPtr<ID3DBlob> _p_pblob = nullptr;
                ComPtr<ID3DBlob> _p_gblob = nullptr;
                ComPtr<ID3D12ShaderReflection> _p_v_reflection;
                ComPtr<ID3D12ShaderReflection> _p_p_reflection;
                ComPtr<ID3D12ShaderReflection> _p_g_reflection;
                D3D12_INPUT_ELEMENT_DESC _vertex_input_layout[Render::RenderConstants::kMaxVertexAttrNum]{};
            };
            Map<ShaderVariantHash, D3DVariantElement> _variants;
            D3D12_PRIMITIVE_TOPOLOGY _topology = D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        };

    public:
        D3DShader(const WString &sys_path, Vector<Render::CookedShaderVariant> *cooked = nullptr);
        ~D3DShader();
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        bool PreProcessShader() final;
        AILU_API Ref<const D3DGraphicsShaderSnapshot> CaptureGraphicsSnapshot(
            u16 pass_index, ShaderVariantHash variant_hash) const;
        void Bind(Render::RHICommandBuffer *cmd, u16 pass_index, ShaderVariantHash variant_hash) final;
        void *GetByteCode(EShaderType type, u16 pass_index, ShaderVariantHash variant_hash) final;
        ID3D12RootSignature *GetSignature(u16 pass_index, ShaderVariantHash variant_hash);
        Vector<CD3DX12_ROOT_PARAMETER1>& GetRootParameters(u16 pass_index, ShaderVariantHash variant_hash);
        std::pair<D3D12_INPUT_ELEMENT_DESC *, u8> GetVertexInputLayout(u16 pass_index, ShaderVariantHash variant_hash);

    private:
        bool RHICompileImpl(u16 pass_index, ShaderVariantHash variant_hash, Render::EShaderCompilePolicy policy) final;
        bool CompileGraphicsVariant(u16 pass_index, ShaderVariantHash variant_hash,
                                    Render::EShaderCompilePolicy policy);
        void PublishGraphicsSnapshot(u16 pass_index, ShaderVariantHash variant_hash,
                                     const Render::GraphicsShaderVariantArtifact &artifact);
        bool HydrateGraphicsVariant(u16 pass_index, ShaderVariantHash variant_hash,
                                    const Render::GraphicsShaderVariantArtifact &artifact);
        void BuildGraphicsArtifact(u16 pass_index, ShaderVariantHash variant_hash,
                                   const Vector<D3D_SHADER_MACRO> &keyword_defines,
                                   const Render::ShaderArtifactKey &key,
                                   Render::GraphicsShaderVariantArtifact &artifact) const;
        void Reset();
        void LoadShaderReflection(u16 pass_index, ShaderVariantHash variant_hash, ID3D12ShaderReflection *ref_vs, ID3D12ShaderReflection *ref_ps,
                                  ID3D12ShaderReflection *ref_gs = nullptr);
        void LoadAdditionalShaderReflection(const WString &sys_path, u16 pass_index, ShaderVariantHash variant_hash);
        void GenerateInternalPSO(u16 pass_index, ShaderVariantHash variant_hash, Vector<u8> *serialized_signature = nullptr);
    private:
        Vector<Render::CookedShaderVariant> *_cooked = nullptr;
        Vector<D3DShaderElement> _pass_elements;
        mutable std::shared_mutex _snapshot_mutex;
        Map<std::pair<u16, ShaderVariantHash>, Ref<const D3DGraphicsShaderSnapshot>> _graphics_snapshots;
        u64 _snapshot_revision = 0;
    };

    class D3DComputeShader : public ComputeShader
    {
        struct D3DVariantElement
        {
            Vector<D3D_SHADER_MACRO> _keyword_defines;
            ComPtr<ID3DBlob> _p_blob = nullptr;
            ComPtr<ID3D12ShaderReflection> _p_c_reflection = nullptr;
            ComPtr<ID3D12RootSignature> _p_sig = nullptr;
            Render::PsoCompileFuture<ComPtr<ID3D12PipelineState>> _pso_future;
            std::function<void()> _capture_recipe;
            std::shared_ptr<std::once_flag> _recipe_once = std::make_shared<std::once_flag>();
            Vector<u8> _root_signature_blob;
            Render::PsoKey _artifact_fingerprint{};
            bool _has_bindless_texture2d = false;
            bool _has_bindless_buffer = false;
            bool _has_bindless_rw_texture2d = false;
            bool _has_bindless_rw_buffer = false;
            u16 _bindless_texture_slot = static_cast<u16>(-1);
            u16 _bindless_buffer_slot = static_cast<u16>(-1);
            u16 _bindless_rw_texture_slot = static_cast<u16>(-1);
            u16 _bindless_rw_buffer_slot = static_cast<u16>(-1);
            u16 _material_sampler_slot = static_cast<u16>(-1);
        };
        struct D3DKernelElement
        {
            HashMap<ShaderVariantHash,D3DVariantElement> _variants;
        };
    public:
        D3DComputeShader(const WString &sys_path, Vector<Render::CookedShaderVariant> *cooked = nullptr,
                         bool defer_compile = false);
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        /// @brief 设置根签名，管线状态，绑定资源纹理/缓冲区等
        /// @param cmd 
        /// @param kernel 0~xx
        /// @param thread_group_x 
        /// @param thread_group_y 
        /// @param thread_group_z 
        void Bind(RHICommandBuffer *cmd, Render::ComputeShaderKernelId kernel) final;
        void Bind(RHICommandBuffer *cmd, Render::ComputeShaderKernelId kernel,
                  const Render::ComputeDispatchSnapshot &snapshot) final;
        Render::EShaderVariantState GetKernelVariantCompilationState(Render::ComputeShaderKernelId kernel,
                                                                     ShaderVariantHash variant_hash) const final;
        bool GetKernelVariantArtifactFingerprint(Render::ComputeShaderKernelId kernel,
                                                 ShaderVariantHash variant_hash,
                                                 Render::PsoKey &fingerprint) const final;
    private:
        bool RHICompileImpl(u16 kernel_index, ShaderVariantHash variant_hash, Render::EShaderCompilePolicy policy) final;
        bool HydrateComputeVariant(u16 kernel_index, ShaderVariantHash variant_hash,
                                   const Render::ComputeShaderVariantArtifact &artifact);
        void BuildComputeArtifact(u16 kernel_index, ShaderVariantHash variant_hash,
                                  const Render::ShaderArtifactKey &key,
                                  Render::ComputeShaderVariantArtifact &artifact) const;
        void GenerateInternalPSO(u16 kernel_index,ShaderVariantHash variant_hash, Vector<u8> *serialized_signature = nullptr);
        void LoadReflectionInfo(ID3D12ShaderReflection *p_reflect, u16 kernel_index,ShaderVariantHash variant_hash);
        void LoadAdditionalShaderReflection(const WString &sys_path, u16 kernel_index, ShaderVariantHash variant_hash);

    private:
        Vector<Render::CookedShaderVariant> *_cooked = nullptr;
        Vector<D3DKernelElement> _elements;
        mutable std::mutex _ele_lock;
    };
}// namespace Ailu


#endif// !__D3DSHADER_H__
