#include "Render/PipelineState.h"
#include <iostream>
#include <stdexcept>

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    template<typename T>
    void RequireRejected(T &&action, const char *message)
    {
        bool rejected = false;
        try { action(); }
        catch (const std::invalid_argument &) { rejected = true; }
        Require(rejected, message);
    }
}

int main()
{
    using namespace Ailu;
    using namespace Ailu::Render;
    try
    {
        const VertexBufferLayout layout{{EVertexSemantic::kPosition, EShaderDateType::kFloat3, 0},
                                        {EVertexSemantic::kNormal, EShaderDateType::kFloat3, 0},
                                        {EVertexSemantic::kTexcoord0, EShaderDateType::kFloat2, 1}};
        Require(layout.GetStride(0) == 24 && layout.GetStride(1) == 8 && layout.GetStreamCount() == 2, "Legacy multistream strides");
        Require(layout.GetBufferDesc()[1].Offset == 12, "Legacy packed attribute offset");
        const VertexBufferLayout hydrated_layout(layout.GetBufferDesc(), true);
        Require(hydrated_layout == layout && hydrated_layout.GetStride(0) == 24 && hydrated_layout.GetStride(1) == 8,
                "Artifact absolute offsets remain unchanged when rebuilding a layout");
        Vector<VertexBufferLayoutDesc> absolute_attributes{{EVertexSemantic::kPosition, EShaderDateType::kFloat3, 0},
                                                         {EVertexSemantic::kNormal, EShaderDateType::kFloat3, 0}};
        absolute_attributes[1].Offset = 32;
        const VertexBufferLayout padded_layout(absolute_attributes, true);
        Require(padded_layout.GetBufferDesc()[1].Offset == 32 && padded_layout.GetStride(0) == 44,
                "Absolute layout stride includes explicit padding");
        absolute_attributes[1].Offset = 0;
        const VertexBufferLayout alias_layout(absolute_attributes, true);
        Require(alias_layout.GetBufferDesc()[1].Offset == 0 && alias_layout.GetStride(0) == 12,
                "Absolute offset zero remains valid for overlapping attributes");
        RequireRejected([&]
        {
            absolute_attributes[1].Offset = 250;
            const VertexBufferLayout invalid(absolute_attributes, true);
        }, "Absolute attribute extent exceeding the legacy limit must be rejected");
        RequireRejected([]
        {
            const VertexBufferLayout invalid{{EVertexSemantic::kPosition, EShaderDateType::kMat4, 0},
                                              {EVertexSemantic::kNormal, EShaderDateType::kMat4, 0},
                                              {EVertexSemantic::kTangent, EShaderDateType::kMat4, 0},
                                              {EVertexSemantic::kColor, EShaderDateType::kMat4, 0}};
        }, "256-byte legacy stride must be rejected before truncation");
        RequireRejected([]
        {
            VertexBufferLayoutDesc attribute(EVertexSemantic::kPosition, EShaderDateType::kFloat4, 0);
            attribute.Offset = 250;
            const VertexBufferLayout invalid{attribute};
        }, "Legacy attribute end overflow must be rejected");
        RequireRejected([]
        {
            const VertexBufferLayout invalid{{EVertexSemantic::kPosition, EShaderDateType::kFloat3, 10}};
        }, "Legacy stream overflow must be rejected");
        constexpr EALGFormat kColor = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        constexpr EALGFormat kDepth = EALGFormat::kALGFormatD32_FLOAT;
        Require(RenderTargetState({}, kDepth)._color_rt_num == 0, "Empty color list means depth only");
        Require(RenderTargetState({EALGFormat::kALGFormatUNKOWN}, kDepth)._color_rt_num == 0, "Legacy unknown sentinel means depth only");
        Require(RenderTargetState({kColor, kColor, kColor, kColor, kColor, kColor, kColor, kColor}, kDepth)._color_rt_num == 8,
                "All eight color attachments are accepted");
        RequireRejected([&]
        {
            const RenderTargetState invalid({kColor, kColor, kColor, kColor, kColor, kColor, kColor, kColor, kColor}, kDepth);
        }, "Ninth color attachment must be rejected before writing the array");
        RequireRejected([&]
        {
            const RenderTargetState invalid({kColor, EALGFormat::kALGFormatUNKOWN}, kDepth);
        }, "Trailing unknown color format must be rejected");
        RequireRejected([&]
        {
            const RenderTargetState invalid({EALGFormat::kALGFormatUNKOWN, kColor}, kDepth);
        }, "Unknown color format cannot hide subsequent attachments");
        // Each registry is type-specific and bounded. It must reject capacity exhaustion, never alias entry zero.
        for (unsigned index = 0; index < 256u; ++index)
        {
            BlendState state;
            state._color_mask = static_cast<EColorMask>(index);
            try { state.Hash(BlendState::_s_hash_obj.GenHash(state)); }
            catch (const std::length_error &) { break; }
        }
        bool capacity_rejected = false;
        try
        {
            BlendState state(true);
            state._color_mask = static_cast<EColorMask>(254u);
            state.Hash(BlendState::_s_hash_obj.GenHash(state));
        }
        catch (const std::length_error &) { capacity_rejected = true; }
        Require(capacity_rejected, "Legacy registry capacity exhaustion is explicit");
        std::cout << "PASS: legacy pipeline vertex and attachment bounds; registry exhaustion remains explicit.\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
