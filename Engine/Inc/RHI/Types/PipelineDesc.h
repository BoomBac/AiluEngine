#pragma once

#include "Binding.h"
#include "Framework/Platform/Api.h"
#include "Format.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Ailu::RHI
{
    enum class ECullMode : std::uint8_t { kNone, kFront, kBack };
    enum class EFillMode : std::uint8_t { kWireframe, kSolid };
    enum class EFrontFace : std::uint8_t { kClockwise, kCounterClockwise };
    enum class EStencilOp : std::uint8_t { kKeep, kZero, kReplace, kIncrementClamp, kDecrementClamp, kInvert, kIncrementWrap, kDecrementWrap };
    enum class EBlendOp : std::uint8_t { kAdd, kSubtract, kReverseSubtract, kMin, kMax };
    enum class EBlendFactor : std::uint8_t
    {
        kZero, kOne, kSrcColor, kOneMinusSrcColor, kDstColor, kOneMinusDstColor, kSrcAlpha, kOneMinusSrcAlpha,
        kDstAlpha, kOneMinusDstAlpha, kConstantColor, kOneMinusConstantColor, kConstantAlpha, kOneMinusConstantAlpha,
        kSrcAlphaSaturate, kSrc1Color, kOneMinusSrc1Color, kSrc1Alpha, kOneMinusSrc1Alpha
    };
    enum class EColorWriteMask : std::uint8_t { kNone = 0, kRed = 1, kGreen = 2, kBlue = 4, kAlpha = 8, kRGB = 7, kRGBA = 15 };
    constexpr EColorWriteMask operator|(EColorWriteMask left, EColorWriteMask right)
    { return static_cast<EColorWriteMask>(static_cast<unsigned>(left) | static_cast<unsigned>(right)); }
    enum class EPrimitiveTopology : std::uint8_t { kPointList, kLineList, kLineStrip, kTriangleList, kTriangleStrip, kPatchList };
    enum class EVertexInputRate : std::uint8_t { kVertex, kInstance };

    struct RasterizerDesc
    {
        ECullMode _cull_mode = ECullMode::kBack;
        EFrontFace _front_face = EFrontFace::kClockwise;
        EFillMode _fill_mode = EFillMode::kSolid;
        std::int32_t _depth_bias = 0;
        float _depth_bias_clamp = 0, _slope_scaled_depth_bias = 0;
        bool _depth_clip_enabled = true, _conservative = false, _multisample_enabled = false, _antialiased_line_enabled = false;
        bool operator==(const RasterizerDesc &) const = default;
    };
    struct StencilFaceDesc
    {
        ECompareFunc _compare = ECompareFunc::kAlways;
        EStencilOp _fail_op = EStencilOp::kKeep, _depth_fail_op = EStencilOp::kKeep, _pass_op = EStencilOp::kKeep;
        bool operator==(const StencilFaceDesc &) const = default;
    };
    struct DepthStencilDesc
    {
        bool _depth_test_enabled = true, _depth_write_enabled = true;
        ECompareFunc _depth_compare = ECompareFunc::kGreaterEqual;
        bool _stencil_enabled = false;
        std::uint8_t _stencil_read_mask = 255, _stencil_write_mask = 255;
        StencilFaceDesc _front, _back;
        bool operator==(const DepthStencilDesc &) const = default;
    };
    struct BlendAttachmentDesc
    {
        bool _enabled = false;
        EBlendFactor _src_color = EBlendFactor::kSrcAlpha, _dst_color = EBlendFactor::kOneMinusSrcAlpha;
        EBlendOp _color_op = EBlendOp::kAdd;
        EBlendFactor _src_alpha = EBlendFactor::kOne, _dst_alpha = EBlendFactor::kZero;
        EBlendOp _alpha_op = EBlendOp::kAdd;
        EColorWriteMask _write_mask = EColorWriteMask::kRGBA;
        bool operator==(const BlendAttachmentDesc &) const = default;
    };
    struct VertexBindingDesc
    {
        std::uint32_t _binding = 0, _stride = 0;
        EVertexInputRate _rate = EVertexInputRate::kVertex;
        std::uint32_t _instance_step_rate = 0;
        bool operator==(const VertexBindingDesc &) const = default;
    };
    struct VertexAttributeDesc
    {
        std::uint32_t _location = 0, _binding = 0, _offset = 0;
        EPixelFormat _format = EPixelFormat::kUnknown;
        std::string _semantic;
        std::uint32_t _semantic_index = 0;
        bool operator==(const VertexAttributeDesc &) const = default;
    };
    struct VertexInputDesc
    {
        std::vector<VertexBindingDesc> _bindings;
        std::vector<VertexAttributeDesc> _attributes;
        bool operator==(const VertexInputDesc &) const = default;
    };
    struct MultisampleDesc
    {
        std::uint32_t _sample_count = 1, _sample_quality = 0, _sample_mask = UINT32_MAX;
        bool _alpha_to_coverage = false;
        bool operator==(const MultisampleDesc &) const = default;
    };
    struct RenderTargetFormatsDesc
    {
        std::uint32_t _color_count = 0;
        std::array<EPixelFormat, 8> _colors{};
        EPixelFormat _depth_stencil = EPixelFormat::kUnknown;
        bool operator==(const RenderTargetFormatsDesc &) const = default;
    };
    // Content identity is persistent. Revision is publication-local and deliberately excluded from canonical bytes.
    // The shader/snapshot owner must remain retained by the existing request and command ownership protocol.
    struct PipelineShaderDesc
    {
        EShaderStage _stage = EShaderStage::kNone;
        std::uint64_t _fingerprint_low = 0, _fingerprint_high = 0, _revision = 0;
        bool operator==(const PipelineShaderDesc &) const = default;
    };
    struct GraphicsPipelineDesc
    {
        std::vector<PipelineShaderDesc> _shaders;
        BindingLayoutDesc _layout;
        RasterizerDesc _rasterizer;
        DepthStencilDesc _depth_stencil;
        std::array<BlendAttachmentDesc, 8> _blend;
        VertexInputDesc _vertex_input;
        EPrimitiveTopology _topology = EPrimitiveTopology::kTriangleList;
        std::uint32_t _patch_control_points = 0;
        MultisampleDesc _multisample;
        RenderTargetFormatsDesc _render_targets;
    };
    struct ComputePipelineDesc
    {
        PipelineShaderDesc _shader{EShaderStage::kCompute};
        BindingLayoutDesc _layout;
    };

    AILU_API const char *ValidateVertexInputDesc(const VertexInputDesc &desc);
    AILU_API const char *ValidatePipelineShader(const PipelineShaderDesc &shader);
    // Validates portable structure. Device format support, feature capabilities and reflected layout coverage are checked by the backend.
    // Validate raw input before Normalize: dormant invalid enum/NaN values must not disappear into an existing cache entry.
    AILU_API const char *ValidatePipelineDesc(const GraphicsPipelineDesc &desc);
    AILU_API const char *ValidatePipelineDesc(const ComputePipelineDesc &desc);
    AILU_API GraphicsPipelineDesc NormalizePipelineDesc(GraphicsPipelineDesc desc);
    AILU_API ComputePipelineDesc NormalizePipelineDesc(ComputePipelineDesc desc);

    namespace PipelineDetail
    {
        AILU_API std::size_t HashBytes(const std::vector<std::uint8_t> &bytes);
    }
    inline constexpr std::uint32_t kPipelineDescSchemaVersion = 1;
    // Creation/cache-miss operations only: these own their bytes and do not introduce allocation on draw cache hits.
    // Viewport, scissor, blend constants, stencil reference and publication revisions are deliberately absent.
    AILU_API std::vector<std::uint8_t> SerializeCanonicalPipelineDesc(const GraphicsPipelineDesc &input);
    AILU_API std::vector<std::uint8_t> SerializeCanonicalPipelineDesc(const ComputePipelineDesc &input);
    template<typename T> inline bool CanonicalPipelineEqual(const T &left, const T &right)
    { return SerializeCanonicalPipelineDesc(left) == SerializeCanonicalPipelineDesc(right); }
    template<typename T> inline std::size_t CanonicalPipelineHash(const T &desc)
    { return PipelineDetail::HashBytes(SerializeCanonicalPipelineDesc(desc)); }
}
