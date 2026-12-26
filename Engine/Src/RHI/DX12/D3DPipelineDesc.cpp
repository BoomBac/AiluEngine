#include "pch.h"
#include "RHI/DX12/D3DPipelineDesc.h"
#include "RHI/DX12/D3DFormat.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/LegacyFormat.h"
#include <cctype>
#include <stdexcept>

namespace Ailu::RHI::DX12
{
    namespace
    {
        D3D12_COMPARISON_FUNC ToCompare(ECompareFunc value)
        {
            switch (value)
            {
            case ECompareFunc::kLess: return D3D12_COMPARISON_FUNC_LESS;
            case ECompareFunc::kLessEqual: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
            case ECompareFunc::kGreater: return D3D12_COMPARISON_FUNC_GREATER;
            case ECompareFunc::kGreaterEqual: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            case ECompareFunc::kEqual: return D3D12_COMPARISON_FUNC_EQUAL;
            case ECompareFunc::kNotEqual: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
            case ECompareFunc::kNever: return D3D12_COMPARISON_FUNC_NEVER;
            case ECompareFunc::kAlways: return D3D12_COMPARISON_FUNC_ALWAYS;
            }
            throw std::invalid_argument("Invalid pipeline compare function");
        }
        D3D12_STENCIL_OP ToStencil(EStencilOp value)
        {
            switch (value)
            {
            case EStencilOp::kKeep: return D3D12_STENCIL_OP_KEEP;
            case EStencilOp::kZero: return D3D12_STENCIL_OP_ZERO;
            case EStencilOp::kReplace: return D3D12_STENCIL_OP_REPLACE;
            case EStencilOp::kIncrementClamp: return D3D12_STENCIL_OP_INCR_SAT;
            case EStencilOp::kDecrementClamp: return D3D12_STENCIL_OP_DECR_SAT;
            case EStencilOp::kInvert: return D3D12_STENCIL_OP_INVERT;
            case EStencilOp::kIncrementWrap: return D3D12_STENCIL_OP_INCR;
            case EStencilOp::kDecrementWrap: return D3D12_STENCIL_OP_DECR;
            }
            throw std::invalid_argument("Invalid pipeline stencil operation");
        }
        EStencilOp AdaptStencil(Render::EStencilOp value)
        {
            switch (value)
            {
            case Render::EStencilOp::kKeep: return EStencilOp::kKeep;
            case Render::EStencilOp::kZero: return EStencilOp::kZero;
            case Render::EStencilOp::kReplace: return EStencilOp::kReplace;
            case Render::EStencilOp::kIncrementAndClamp: return EStencilOp::kIncrementClamp;
            case Render::EStencilOp::kDecrementAndClamp: return EStencilOp::kDecrementClamp;
            case Render::EStencilOp::kInvert: return EStencilOp::kInvert;
            case Render::EStencilOp::kIncrement: return EStencilOp::kIncrementWrap;
            case Render::EStencilOp::kDecrement: return EStencilOp::kDecrementWrap;
            default: throw std::invalid_argument("Legacy stencil sentinel is not a stencil operation");
            }
        }
        D3D12_BLEND ToBlend(EBlendFactor value, bool alpha_equation = false)
        {
            if (alpha_equation && (value == EBlendFactor::kSrcColor || value == EBlendFactor::kOneMinusSrcColor ||
                value == EBlendFactor::kDstColor || value == EBlendFactor::kOneMinusDstColor ||
                value == EBlendFactor::kSrc1Color || value == EBlendFactor::kOneMinusSrc1Color || value == EBlendFactor::kSrcAlphaSaturate))
                throw std::invalid_argument("DX12 alpha blend equations cannot use color factors or source-alpha saturation");
            switch (value)
            {
            case EBlendFactor::kZero: return D3D12_BLEND_ZERO;
            case EBlendFactor::kOne: return D3D12_BLEND_ONE;
            case EBlendFactor::kSrcColor: return D3D12_BLEND_SRC_COLOR;
            case EBlendFactor::kOneMinusSrcColor: return D3D12_BLEND_INV_SRC_COLOR;
            case EBlendFactor::kDstColor: return D3D12_BLEND_DEST_COLOR;
            case EBlendFactor::kOneMinusDstColor: return D3D12_BLEND_INV_DEST_COLOR;
            case EBlendFactor::kSrcAlpha: return D3D12_BLEND_SRC_ALPHA;
            case EBlendFactor::kOneMinusSrcAlpha: return D3D12_BLEND_INV_SRC_ALPHA;
            case EBlendFactor::kDstAlpha: return D3D12_BLEND_DEST_ALPHA;
            case EBlendFactor::kOneMinusDstAlpha: return D3D12_BLEND_INV_DEST_ALPHA;
            case EBlendFactor::kConstantColor: return D3D12_BLEND_BLEND_FACTOR;
            case EBlendFactor::kOneMinusConstantColor: return D3D12_BLEND_INV_BLEND_FACTOR;
            case EBlendFactor::kSrcAlphaSaturate: return D3D12_BLEND_SRC_ALPHA_SAT;
            case EBlendFactor::kSrc1Color: return D3D12_BLEND_SRC1_COLOR;
            case EBlendFactor::kOneMinusSrc1Color: return D3D12_BLEND_INV_SRC1_COLOR;
            case EBlendFactor::kSrc1Alpha: return D3D12_BLEND_SRC1_ALPHA;
            case EBlendFactor::kOneMinusSrc1Alpha: return D3D12_BLEND_INV_SRC1_ALPHA;
            // D3D12 has no independently selectable constant-alpha factor for the color equation.
            case EBlendFactor::kConstantAlpha: case EBlendFactor::kOneMinusConstantAlpha:
                if (alpha_equation) return value == EBlendFactor::kConstantAlpha ? D3D12_BLEND_BLEND_FACTOR : D3D12_BLEND_INV_BLEND_FACTOR;
                throw std::invalid_argument("Independent constant-alpha blend factors are unsupported by DX12");
            }
            throw std::invalid_argument("Invalid pipeline blend factor");
        }
        D3D12_BLEND_OP ToBlendOp(EBlendOp value)
        {
            switch (value)
            {
            case EBlendOp::kAdd: return D3D12_BLEND_OP_ADD;
            case EBlendOp::kSubtract: return D3D12_BLEND_OP_SUBTRACT;
            case EBlendOp::kReverseSubtract: return D3D12_BLEND_OP_REV_SUBTRACT;
            case EBlendOp::kMin: return D3D12_BLEND_OP_MIN;
            case EBlendOp::kMax: return D3D12_BLEND_OP_MAX;
            }
            throw std::invalid_argument("Invalid pipeline blend operation");
        }
        EPixelFormat AdaptVertexFormat(Render::EShaderDateType value)
        {
            switch (value)
            {
            case Render::EShaderDateType::kFloat: return EPixelFormat::kR32Float;
            case Render::EShaderDateType::kFloat2: return EPixelFormat::kRG32Float;
            case Render::EShaderDateType::kFloat3: return EPixelFormat::kRGB32Float;
            case Render::EShaderDateType::kFloat4: return EPixelFormat::kRGBA32Float;
            case Render::EShaderDateType::kInt: return EPixelFormat::kR32Sint;
            case Render::EShaderDateType::kInt2: return EPixelFormat::kRG32Sint;
            case Render::EShaderDateType::kInt3: return EPixelFormat::kRGB32Sint;
            case Render::EShaderDateType::kInt4: return EPixelFormat::kRGBA32Sint;
            case Render::EShaderDateType::kuInt: return EPixelFormat::kR32Uint;
            case Render::EShaderDateType::kuInt2: return EPixelFormat::kRG32Uint;
            case Render::EShaderDateType::kuInt3: return EPixelFormat::kRGB32Uint;
            case Render::EShaderDateType::kuInt4: return EPixelFormat::kRGBA32Uint;
            case Render::EShaderDateType::kBool: return EPixelFormat::kR8Uint;
            default: throw std::invalid_argument("Legacy vertex matrices/unknown types require explicit attributes");
            }
        }
        EPixelFormat AdaptFormat(EALGFormat value)
        {
            if (value == EALGFormat::kALGFormatUNKOWN) return EPixelFormat::kUnknown;
            EPixelFormat format;
            if (ToPixelFormat(value, format) != EFormatStatus::kSuccess)
                throw std::invalid_argument("Legacy pipeline attachment has no typed pixel format");
            return format;
        }
        DXGI_FORMAT ToNativeFormat(EPixelFormat value)
        {
            if (value == EPixelFormat::kUnknown) return DXGI_FORMAT_UNKNOWN;
            DXGI_FORMAT format;
            if (ToDxgiFormat(value, format) != EFormatStatus::kSuccess)
                throw std::invalid_argument("Pipeline format has no DX12 mapping");
            return format;
        }
        template<typename T, typename F> T DecodeNativeEnum(u32 value, T last, F convert)
        {
            for (u32 index = 0; index <= static_cast<u32>(last); ++index)
                if (static_cast<u32>(convert(static_cast<T>(index))) == value) return static_cast<T>(index);
            throw std::invalid_argument("PSO recipe contains an unsupported native enum value");
        }
        EBlendFactor DecodeBlend(u32 value)
        {
            // Constant-alpha is not separately encoded in a native descriptor. BLEND_FACTOR is its exact native representative.
            for (u32 index = 0; index <= static_cast<u32>(EBlendFactor::kOneMinusSrc1Alpha); ++index)
            {
                const auto factor = static_cast<EBlendFactor>(index);
                if (factor == EBlendFactor::kConstantAlpha || factor == EBlendFactor::kOneMinusConstantAlpha) continue;
                if (static_cast<u32>(ToBlend(factor)) == value) return factor;
            }
            throw std::invalid_argument("PSO recipe contains an unsupported blend factor");
        }
        EPixelFormat DecodeFormat(u32 value)
        {
            if (value == DXGI_FORMAT_UNKNOWN) return EPixelFormat::kUnknown;
            EPixelFormat format;
            if (FromDxgiFormat(static_cast<DXGI_FORMAT>(value), format) != EFormatStatus::kSuccess)
                throw std::invalid_argument("PSO recipe attachment format has no public typed identity");
            return format;
        }
    }

    GraphicsPipelineDesc AdaptLegacyGraphicsPipelineDesc(const Render::GraphicsPipelineStateInitializer &initializer)
    {
        GraphicsPipelineDesc desc;
        const auto &raster = initializer._raster_state;
        switch (raster._cull_mode)
        {
        case Render::ECullMode::kNone: desc._rasterizer._cull_mode = ECullMode::kNone; break;
        case Render::ECullMode::kFront: desc._rasterizer._cull_mode = ECullMode::kFront; break;
        case Render::ECullMode::kBack: desc._rasterizer._cull_mode = ECullMode::kBack; break;
        default: throw std::invalid_argument("Invalid legacy cull mode");
        }
        if (raster._fill_mode != Render::EFillMode::kWireframe && raster._fill_mode != Render::EFillMode::kSolid)
            throw std::invalid_argument("Invalid legacy fill mode");
        desc._rasterizer._fill_mode = raster._fill_mode == Render::EFillMode::kWireframe ? EFillMode::kWireframe : EFillMode::kSolid;
        desc._rasterizer._front_face = raster._b_cw ? EFrontFace::kClockwise : EFrontFace::kCounterClockwise;
        desc._rasterizer._conservative = raster._is_conservative;
        const auto &depth = initializer._depth_stencil_state;
        desc._depth_stencil._depth_test_enabled = depth._b_depth_write || depth._depth_test_func != ECompareFunc::kAlways;
        desc._depth_stencil._depth_write_enabled = depth._b_depth_write;
        desc._depth_stencil._depth_compare = depth._depth_test_func;
        desc._depth_stencil._stencil_enabled = depth._b_front_stencil;
        if (depth._b_front_stencil)
        {
            desc._depth_stencil._front = {depth._stencil_test_func, AdaptStencil(depth._stencil_test_fail_op),
                                         AdaptStencil(depth._stencil_depth_test_fail_op), AdaptStencil(depth._stencil_test_pass_op)};
            desc._depth_stencil._back = desc._depth_stencil._front;
            if (depth._stencil_test_fail_op == Render::EStencilOp::kKeep &&
                depth._stencil_depth_test_fail_op == Render::EStencilOp::kKeep &&
                depth._stencil_test_pass_op == Render::EStencilOp::kKeep)
                desc._depth_stencil._stencil_write_mask = 0u;
        }
        const auto &blend = initializer._blend_state;
        // The legacy enum ordinals are an authoring ABI; keep this bridge explicit and checked by the common validator.
        BlendAttachmentDesc attachment{blend._b_enable, static_cast<EBlendFactor>(blend._src_color),
            static_cast<EBlendFactor>(blend._dst_color), static_cast<EBlendOp>(blend._color_op), static_cast<EBlendFactor>(blend._src_alpha),
            static_cast<EBlendFactor>(blend._dst_alpha), static_cast<EBlendOp>(blend._alpha_op), static_cast<EColorWriteMask>(blend._color_mask)};
        desc._blend.fill(attachment);
        switch (initializer._topology)
        {
        case Render::ETopology::kPoint: desc._topology = EPrimitiveTopology::kPointList; break;
        case Render::ETopology::kLine: desc._topology = EPrimitiveTopology::kLineList; break;
        case Render::ETopology::kTriangle: desc._topology = EPrimitiveTopology::kTriangleList; break;
        case Render::ETopology::kTriangleStrip: desc._topology = EPrimitiveTopology::kTriangleStrip; break;
        case Render::ETopology::kPatch: desc._topology = EPrimitiveTopology::kPatchList; desc._patch_control_points = 1; break;
        default: throw std::invalid_argument("Invalid legacy primitive topology");
        }
        desc._render_targets._color_count = initializer._rt_state._color_rt_num;
        if (desc._render_targets._color_count > 8) throw std::invalid_argument("Pipeline exceeds eight color attachments");
        for (u32 index = 0; index < desc._render_targets._color_count; ++index)
            desc._render_targets._colors[index] = AdaptFormat(initializer._rt_state._color_rt[index]);
        if (desc._depth_stencil._depth_test_enabled || depth._b_front_stencil)
            desc._render_targets._depth_stencil = AdaptFormat(initializer._rt_state._depth_rt);
        for (const auto &element : initializer._input_layout)
        {
            const auto binding = std::find_if(desc._vertex_input._bindings.begin(), desc._vertex_input._bindings.end(),
                [&element](const VertexBindingDesc &item) { return item._binding == element.Stream; });
            if (binding == desc._vertex_input._bindings.end())
                desc._vertex_input._bindings.push_back({element.Stream, initializer._input_layout.GetStride(element.Stream)});
            desc._vertex_input._attributes.push_back({static_cast<u32>(desc._vertex_input._attributes.size()), element.Stream, element.Offset,
                AdaptVertexFormat(element.Type), Render::RenderConstants::GetVertexSemanticName(element._semantic),
                Render::RenderConstants::GetVertexSemanticIndex(element._semantic)});
        }
        return desc;
    }

    void AdaptCanonicalGraphicsPsoState(const Render::GraphicsPsoKeyDesc &state, GraphicsPipelineDesc &desc)
    {
        if (state._render_target_count > 8 || state._node_mask != 0 || state._flags != 0 || state._strip_cut_value != 0 ||
            state._rasterizer._forced_sample_count != 0)
            throw std::invalid_argument("PSO recipe uses unsupported DX12 pipeline extensions");
        const auto &raster = state._rasterizer;
        if ((raster._fill_mode != D3D12_FILL_MODE_SOLID && raster._fill_mode != D3D12_FILL_MODE_WIREFRAME) ||
            raster._cull_mode < D3D12_CULL_MODE_NONE || raster._cull_mode > D3D12_CULL_MODE_BACK || raster._conservative_raster > 1)
            throw std::invalid_argument("PSO recipe has an invalid rasterizer");
        desc._rasterizer = {static_cast<ECullMode>(raster._cull_mode - D3D12_CULL_MODE_NONE),
            raster._front_counter_clockwise ? EFrontFace::kCounterClockwise : EFrontFace::kClockwise,
            raster._fill_mode == D3D12_FILL_MODE_SOLID ? EFillMode::kSolid : EFillMode::kWireframe,
            raster._depth_bias, raster._depth_bias_clamp, raster._slope_scaled_depth_bias,
            raster._depth_clip_enable, raster._conservative_raster != 0, raster._multisample_enable, raster._antialiased_line_enable};
        const auto &depth = state._depth_stencil;
        if (depth._depth_write_mask > 1) throw std::invalid_argument("PSO recipe has an invalid depth write mask");
        const auto face = [](const Render::PsoStencilFace &value)
        {
            return StencilFaceDesc{DecodeNativeEnum(value._function, ECompareFunc::kAlways, ToCompare),
                DecodeNativeEnum(value._fail_op, EStencilOp::kDecrementWrap, ToStencil),
                DecodeNativeEnum(value._depth_fail_op, EStencilOp::kDecrementWrap, ToStencil),
                DecodeNativeEnum(value._pass_op, EStencilOp::kDecrementWrap, ToStencil)};
        };
        desc._depth_stencil = {depth._depth_enable, depth._depth_write_mask != 0,
            DecodeNativeEnum(depth._depth_function, ECompareFunc::kAlways, ToCompare), depth._stencil_enable,
            depth._stencil_read_mask, depth._stencil_write_mask, face(depth._front), face(depth._back)};
        for (u32 index = 0; index < 8; ++index)
        {
            const auto &blend = state._blend[state._independent_blend_enable ? index : 0];
            if (blend._logic_op_enable) throw std::invalid_argument("PSO recipe logic operations are unsupported");
            desc._blend[index] = {blend._blend_enable, DecodeBlend(blend._source_blend), DecodeBlend(blend._destination_blend),
                DecodeNativeEnum(blend._blend_op, EBlendOp::kMax, ToBlendOp), DecodeBlend(blend._source_alpha_blend),
                DecodeBlend(blend._destination_alpha_blend), DecodeNativeEnum(blend._alpha_blend_op, EBlendOp::kMax, ToBlendOp),
                static_cast<EColorWriteMask>(blend._write_mask)};
        }
        switch (state._topology_type)
        {
        case D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT: desc._topology = EPrimitiveTopology::kPointList; break;
        case D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE: desc._topology = EPrimitiveTopology::kLineList; break;
        case D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE: desc._topology = EPrimitiveTopology::kTriangleList; break;
        default: throw std::invalid_argument("PSO recipe topology requires an unsupported shader adapter");
        }
        desc._patch_control_points = 0;
        desc._multisample = {state._sample_count, state._sample_quality, state._sample_mask, state._alpha_to_coverage_enable};
        desc._render_targets._color_count = state._render_target_count;
        for (u32 index = 0; index < 8; ++index)
            desc._render_targets._colors[index] = index < state._render_target_count ?
                DecodeFormat(state._render_target_formats[index]) : EPixelFormat::kUnknown;
        desc._render_targets._depth_stencil = DecodeFormat(state._depth_stencil_format);
        VertexInputDesc restored_input;
        for (const auto &element : state._input_layout)
        {
            if (element._input_slot >= 32 || element._aligned_byte_offset == D3D12_APPEND_ALIGNED_ELEMENT ||
                element._input_class > D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA ||
                (element._input_class == D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA && element._instance_step_rate != 0) ||
                (element._input_class == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA && element._instance_step_rate == 0))
                throw std::invalid_argument("PSO recipe has an unsupported vertex slot, append offset or instance rate");
            const auto format = DecodeFormat(element._format);
            const auto &info = GetFormatInfo(format);
            const u64 byte_extent = u64(element._aligned_byte_offset) + info._bytes_per_block;
            if (byte_extent == 0 || byte_extent > 2048)
                throw std::invalid_argument("PSO recipe vertex attribute exceeds the DX12 vertex stride limit");
            const auto rate = element._input_class == D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA ?
                EVertexInputRate::kVertex : EVertexInputRate::kInstance;
            auto binding = std::find_if(restored_input._bindings.begin(), restored_input._bindings.end(),
                [&element](const VertexBindingDesc &value) { return value._binding == element._input_slot; });
            if (binding == restored_input._bindings.end())
            {
                const auto current = std::find_if(desc._vertex_input._bindings.begin(), desc._vertex_input._bindings.end(),
                    [&element](const VertexBindingDesc &value) { return value._binding == element._input_slot; });
                const u32 stride = current == desc._vertex_input._bindings.end() ? 0 : current->_stride;
                restored_input._bindings.push_back({element._input_slot, std::max(stride, static_cast<u32>(byte_extent)),
                                                   rate, element._instance_step_rate});
            }
            else
            {
                if (binding->_rate != rate || binding->_instance_step_rate != element._instance_step_rate)
                    throw std::invalid_argument("PSO recipe has conflicting classifications within one vertex slot");
                binding->_stride = std::max(binding->_stride, static_cast<u32>(byte_extent));
            }
            restored_input._attributes.push_back({static_cast<u32>(restored_input._attributes.size()), element._input_slot,
                element._aligned_byte_offset, format, element._semantic, element._semantic_index});
        }
        desc._vertex_input = std::move(restored_input);
        if (const char *error = ValidatePipelineDesc(desc)) throw std::invalid_argument(error);
        desc = NormalizePipelineDesc(std::move(desc));
    }

    D3D_PRIMITIVE_TOPOLOGY ToD3DPrimitiveTopology(EPrimitiveTopology topology, std::uint32_t patch_control_points)
    {
        switch (topology)
        {
        case EPrimitiveTopology::kPointList: return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
        case EPrimitiveTopology::kLineList: return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
        case EPrimitiveTopology::kLineStrip: return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
        case EPrimitiveTopology::kTriangleList: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        case EPrimitiveTopology::kTriangleStrip: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
        case EPrimitiveTopology::kPatchList:
            if (patch_control_points >= 1 && patch_control_points <= 32)
                return static_cast<D3D_PRIMITIVE_TOPOLOGY>(D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + patch_control_points - 1);
            break;
        }
        throw std::invalid_argument("Invalid DX12 primitive topology");
    }

    void ConvertGraphicsPipelineDesc(const GraphicsPipelineDesc &desc, D3D12_GRAPHICS_PIPELINE_STATE_DESC &native,
                                    std::vector<D3D12_INPUT_ELEMENT_DESC> &input_elements)
    {
        if (const char *error = ValidatePipelineDesc(desc)) throw std::invalid_argument(error);
        for (const auto &shader : desc._shaders)
            if (shader._stage != EShaderStage::kVertex && shader._stage != EShaderStage::kPixel && shader._stage != EShaderStage::kGeometry)
                throw std::invalid_argument("This DX12 pipeline adapter does not support hull/domain/mesh stages");
        if (desc._topology == EPrimitiveTopology::kPatchList)
            throw std::invalid_argument("Patch pipelines require hull/domain bytecode, unavailable in the current shader snapshot adapter");
        const auto &raster = desc._rasterizer;
        native.RasterizerState = {raster._fill_mode == EFillMode::kSolid ? D3D12_FILL_MODE_SOLID : D3D12_FILL_MODE_WIREFRAME,
            raster._cull_mode == ECullMode::kNone ? D3D12_CULL_MODE_NONE :
                (raster._cull_mode == ECullMode::kFront ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_BACK),
            raster._front_face == EFrontFace::kCounterClockwise, raster._depth_bias, raster._depth_bias_clamp,
            raster._slope_scaled_depth_bias, raster._depth_clip_enabled, raster._multisample_enabled, raster._antialiased_line_enabled,
            0, raster._conservative ? D3D12_CONSERVATIVE_RASTERIZATION_MODE_ON : D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF};
        const auto &depth = desc._depth_stencil;
        const auto face = [](const StencilFaceDesc &value)
        { return D3D12_DEPTH_STENCILOP_DESC{ToStencil(value._fail_op), ToStencil(value._depth_fail_op),
                                          ToStencil(value._pass_op), ToCompare(value._compare)}; };
        native.DepthStencilState = {depth._depth_test_enabled, depth._depth_write_enabled ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO,
            ToCompare(depth._depth_compare), depth._stencil_enabled, depth._stencil_read_mask, depth._stencil_write_mask,
            face(depth._front), face(depth._back)};
        native.BlendState = {};
        native.BlendState.AlphaToCoverageEnable = desc._multisample._alpha_to_coverage;
        native.BlendState.IndependentBlendEnable = TRUE;
        for (u32 index = 0; index < 8; ++index)
        {
            const auto &blend = desc._blend[index];
            native.BlendState.RenderTarget[index] = {blend._enabled, FALSE, ToBlend(blend._src_color), ToBlend(blend._dst_color),
                ToBlendOp(blend._color_op), ToBlend(blend._src_alpha, true), ToBlend(blend._dst_alpha, true), ToBlendOp(blend._alpha_op),
                D3D12_LOGIC_OP_NOOP, static_cast<UINT8>(blend._write_mask)};
        }
        input_elements.clear();
        input_elements.reserve(desc._vertex_input._attributes.size());
        for (const auto &attribute : desc._vertex_input._attributes)
        {
            for (const auto &previous : input_elements)
            {
                const std::string_view left(previous.SemanticName), right(attribute._semantic);
                const bool same_name = left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(),
                    [](unsigned char a, unsigned char b) { return std::toupper(a) == std::toupper(b); });
                if (same_name && previous.SemanticIndex == attribute._semantic_index)
                    throw std::invalid_argument("DX12 vertex semantics are case-insensitive and must be unique");
            }
            const auto binding = std::find_if(desc._vertex_input._bindings.begin(), desc._vertex_input._bindings.end(),
                [&attribute](const VertexBindingDesc &item) { return item._binding == attribute._binding; });
            input_elements.push_back({attribute._semantic.c_str(), attribute._semantic_index, ToNativeFormat(attribute._format),
                attribute._binding, attribute._offset, binding->_rate == EVertexInputRate::kVertex ?
                    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA : D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,
                binding->_instance_step_rate});
        }
        native.InputLayout = {input_elements.data(), static_cast<UINT>(input_elements.size())};
        switch (desc._topology)
        {
        case EPrimitiveTopology::kPointList: native.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT; break;
        case EPrimitiveTopology::kLineList: case EPrimitiveTopology::kLineStrip:
            native.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE; break;
        default: native.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; break;
        }
        native.SampleMask = desc._multisample._sample_mask;
        native.SampleDesc = {desc._multisample._sample_count, desc._multisample._sample_quality};
        native.NumRenderTargets = desc._render_targets._color_count;
        for (u32 index = 0; index < 8; ++index) native.RTVFormats[index] = ToNativeFormat(desc._render_targets._colors[index]);
        native.DSVFormat = ToNativeFormat(desc._render_targets._depth_stencil);
    }
}
