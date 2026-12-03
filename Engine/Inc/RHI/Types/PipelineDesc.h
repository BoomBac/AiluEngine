#pragma once

#include "Hash.h"

#include "Binding.h"
#include "Format.h"
#include <array>
#include <cmath>
#include <cstring>
#include <string>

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

    inline const char *ValidateVertexInputDesc(const VertexInputDesc &desc)
    {
        if (desc._bindings.size() > 32 || desc._attributes.size() > 32) return "Vertex input exceeds 32 bindings or attributes";
        for (std::size_t index = 0; index < desc._bindings.size(); ++index)
        {
            const auto &binding = desc._bindings[index];
            if (binding._binding >= 32 || binding._stride == 0 || binding._stride > 2048 || binding._rate > EVertexInputRate::kInstance)
                return "Invalid vertex binding slot, stride or input rate";
            if ((binding._rate == EVertexInputRate::kVertex && binding._instance_step_rate != 0) ||
                (binding._rate == EVertexInputRate::kInstance && binding._instance_step_rate == 0)) return "Invalid instance step rate";
            for (std::size_t previous = 0; previous < index; ++previous)
                if (desc._bindings[previous]._binding == binding._binding) return "Duplicate vertex binding slot";
        }
        for (std::size_t index = 0; index < desc._attributes.size(); ++index)
        {
            const auto &attribute = desc._attributes[index];
            if (attribute._location >= 32 || attribute._format <= EPixelFormat::kUnknown || attribute._format >= EPixelFormat::kCount)
                return "Invalid vertex attribute location or format";
            if (attribute._semantic.empty() || attribute._semantic.find('\0') != std::string::npos) return "Invalid vertex semantic";
            const auto &info = GetFormatInfo(attribute._format);
            if (info._aspects != EFormatAspect::kColor || info._is_compressed || info._is_srgb || info._bytes_per_block == 0)
                return "Vertex attributes require an uncompressed linear color format";
            const VertexBindingDesc *binding = nullptr;
            for (const auto &candidate : desc._bindings) if (candidate._binding == attribute._binding) { binding = &candidate; break; }
            if (!binding || std::uint64_t(attribute._offset) + info._bytes_per_block > binding->_stride)
                return "Vertex attribute exceeds its binding stride or references an absent binding";
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                const auto &other = desc._attributes[previous];
                if (attribute._location == other._location ||
                    (attribute._semantic == other._semantic && attribute._semantic_index == other._semantic_index))
                    return "Duplicate vertex location or semantic";
            }
        }
        return nullptr;
    }
    inline const char *ValidatePipelineShader(const PipelineShaderDesc &shader)
    {
        const auto stage = static_cast<std::uint32_t>(shader._stage);
        if (!ValidBindingStages(shader._stage) || (stage & (stage - 1)) != 0) return "Pipeline shader must name exactly one stage";
        if ((shader._fingerprint_low | shader._fingerprint_high) == 0) return "Pipeline shader content fingerprint is absent";
        return nullptr;
    }
    // Validates portable structure. Device format support, feature capabilities and reflected layout coverage are checked by the backend.
    // Validate raw input before Normalize: dormant invalid enum/NaN values must not disappear into an existing cache entry.
    inline const char *ValidatePipelineDesc(const GraphicsPipelineDesc &desc)
    {
        if (const auto *error = ValidateBindingLayout(desc._layout)) return error;
        if (const auto *error = ValidateVertexInputDesc(desc._vertex_input)) return error;
        EShaderStage stages = EShaderStage::kNone;
        constexpr auto kGraphicsStages = EShaderStage::kVertex | EShaderStage::kPixel | EShaderStage::kGeometry | EShaderStage::kHull |
                                         EShaderStage::kDomain | EShaderStage::kMesh | EShaderStage::kAmplification;
        for (const auto &shader : desc._shaders)
        {
            if (const auto *error = ValidatePipelineShader(shader)) return error;
            if ((shader._stage & kGraphicsStages) == EShaderStage::kNone || (stages & shader._stage) != EShaderStage::kNone)
                return "Invalid or duplicate graphics shader stage";
            stages = stages | shader._stage;
        }
        const bool mesh = HasBindingStages(stages, EShaderStage::kMesh), vertex = HasBindingStages(stages, EShaderStage::kVertex);
        if (mesh == vertex) return "Graphics pipeline requires exactly one vertex or mesh shader";
        if (mesh && ((stages & (EShaderStage::kHull | EShaderStage::kDomain | EShaderStage::kGeometry)) != EShaderStage::kNone ||
                     !desc._vertex_input._attributes.empty() || !desc._vertex_input._bindings.empty())) return "Mesh pipeline cannot use legacy vertex input stages";
        if (!mesh && HasBindingStages(stages, EShaderStage::kAmplification)) return "Amplification shader requires mesh shader";
        const bool hull = HasBindingStages(stages, EShaderStage::kHull), domain = HasBindingStages(stages, EShaderStage::kDomain);
        if (hull != domain) return "Hull and domain stages must be paired";
        if (desc._topology > EPrimitiveTopology::kPatchList) return "Invalid primitive topology";
        if (desc._topology == EPrimitiveTopology::kPatchList)
        {
            if (!hull || desc._patch_control_points < 1 || desc._patch_control_points > 32) return "Patch topology requires tessellation and 1..32 control points";
        }
        else if (hull || desc._patch_control_points != 0) return "Tessellation and patch size require patch topology";
        const auto &raster = desc._rasterizer;
        if (raster._cull_mode > ECullMode::kBack || raster._front_face > EFrontFace::kCounterClockwise || raster._fill_mode > EFillMode::kSolid ||
            !std::isfinite(raster._depth_bias_clamp) || !std::isfinite(raster._slope_scaled_depth_bias)) return "Invalid rasterizer state";
        const auto &depth = desc._depth_stencil;
        if (depth._depth_compare > ECompareFunc::kAlways) return "Invalid depth comparison";
        for (const auto *face : {&depth._front, &depth._back})
            if (face->_compare > ECompareFunc::kAlways || face->_fail_op > EStencilOp::kDecrementWrap ||
                face->_depth_fail_op > EStencilOp::kDecrementWrap || face->_pass_op > EStencilOp::kDecrementWrap) return "Invalid stencil face state";
        for (const auto &blend : desc._blend)
            if (blend._src_color > EBlendFactor::kOneMinusSrc1Alpha || blend._dst_color > EBlendFactor::kOneMinusSrc1Alpha ||
                blend._src_alpha > EBlendFactor::kOneMinusSrc1Alpha || blend._dst_alpha > EBlendFactor::kOneMinusSrc1Alpha ||
                blend._color_op > EBlendOp::kMax || blend._alpha_op > EBlendOp::kMax || static_cast<unsigned>(blend._write_mask) > 15)
                return "Invalid blend factor, operation or color write mask";
        const auto &samples = desc._multisample;
        if (samples._sample_count == 0 || samples._sample_count > 32 || (samples._sample_count & (samples._sample_count - 1)) != 0)
            return "Sample count must be a power of two in 1..32";
        if (samples._sample_count == 1 && samples._sample_quality != 0) return "Single sample has no quality levels";
        const auto &targets = desc._render_targets;
        if (targets._color_count > 8) return "Pipeline exceeds eight color attachments";
        for (std::size_t index = 0; index < targets._colors.size(); ++index)
        {
            const auto format = targets._colors[index];
            if (format >= EPixelFormat::kCount) return "Invalid color attachment format";
            if (index >= targets._color_count) continue;
            const auto &info = GetFormatInfo(format);
            if (format == EPixelFormat::kUnknown || info._aspects != EFormatAspect::kColor || info._is_compressed)
                return "Color attachment requires an uncompressed color format";
        }
        if (targets._depth_stencil >= EPixelFormat::kCount) return "Invalid depth attachment format";
        const auto &depth_info = GetFormatInfo(targets._depth_stencil);
        if (targets._depth_stencil != EPixelFormat::kUnknown && !HasAnyFlags(depth_info._aspects, EFormatAspect::kDepth))
            return "Depth attachment requires a depth format";
        if ((depth._depth_test_enabled || depth._stencil_enabled) && targets._depth_stencil == EPixelFormat::kUnknown)
            return "Enabled depth or stencil requires a depth attachment";
        if (depth._stencil_enabled && !HasAnyFlags(depth_info._aspects, EFormatAspect::kStencil)) return "Stencil requires a stencil aspect";
        return nullptr;
    }
    inline const char *ValidatePipelineDesc(const ComputePipelineDesc &desc)
    {
        if (const auto *error = ValidatePipelineShader(desc._shader)) return error;
        if (desc._shader._stage != EShaderStage::kCompute) return "Compute pipeline requires compute shader";
        return ValidateBindingLayout(desc._layout);
    }
    inline GraphicsPipelineDesc NormalizePipelineDesc(GraphicsPipelineDesc desc)
    {
        desc._layout = NormalizeBindingLayout(std::move(desc._layout));
        std::sort(desc._shaders.begin(), desc._shaders.end(), [](const auto &a, const auto &b) { return a._stage < b._stage; });
        std::sort(desc._vertex_input._bindings.begin(), desc._vertex_input._bindings.end(),
                  [](const auto &a, const auto &b) { return a._binding < b._binding; });
        std::sort(desc._vertex_input._attributes.begin(), desc._vertex_input._attributes.end(),
                  [](const auto &a, const auto &b) { return a._location < b._location; });
        if (desc._rasterizer._depth_bias_clamp == 0) desc._rasterizer._depth_bias_clamp = 0;
        if (desc._rasterizer._slope_scaled_depth_bias == 0) desc._rasterizer._slope_scaled_depth_bias = 0;
        auto &depth = desc._depth_stencil;
        if (!depth._depth_test_enabled) { depth._depth_write_enabled = false; depth._depth_compare = ECompareFunc::kAlways; }
        if (!depth._stencil_enabled) { depth._front = {}; depth._back = {}; depth._stencil_read_mask = 255; depth._stencil_write_mask = 255; }
        for (std::size_t index = 0; index < desc._blend.size(); ++index)
        {
            auto &blend = desc._blend[index];
            if (index >= desc._render_targets._color_count) { blend = {}; desc._render_targets._colors[index] = EPixelFormat::kUnknown; }
            else if (!blend._enabled) { const auto mask = blend._write_mask; blend = {}; blend._write_mask = mask; }
        }
        return desc;
    }
    inline ComputePipelineDesc NormalizePipelineDesc(ComputePipelineDesc desc)
    { desc._layout = NormalizeBindingLayout(std::move(desc._layout)); return desc; }

    namespace PipelineDetail
    {
        struct ByteWriter
        {
            std::vector<std::uint8_t> _bytes;
            template<typename T> void Add(T value)
            {
                const auto number = static_cast<std::uint64_t>(value);
                for (unsigned byte = 0; byte < 8; ++byte) _bytes.push_back(static_cast<std::uint8_t>(number >> (byte * 8)));
            }
            void AddFloat(float value) { std::uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); Add(bits); }
            void AddString(const std::string &value) { Add(value.size()); _bytes.insert(_bytes.end(), value.begin(), value.end()); }
            void AddShader(const PipelineShaderDesc &shader) { Add(shader._stage); Add(shader._fingerprint_low); Add(shader._fingerprint_high); }
            void AddLayout(const BindingLayoutDesc &layout)
            {
                Add(layout._bindings.size());
                for (const auto &binding : layout._bindings)
                { Add(binding._set); Add(binding._binding); Add(binding._type); Add(binding._stages); Add(binding._count); Add(binding._flags); }
                Add(layout._push_constants.size());
                for (const auto &range : layout._push_constants)
                { Add(range._set); Add(range._binding); Add(range._offset); Add(range._size); Add(range._stages); }
            }
            void AddStencil(const StencilFaceDesc &face) { Add(face._compare); Add(face._fail_op); Add(face._depth_fail_op); Add(face._pass_op); }
        };
        inline std::size_t HashBytes(const std::vector<std::uint8_t> &bytes)
        {
            std::uint64_t hash = Hash::kFnv1a64OffsetBasis;
            for (const auto byte : bytes) hash = Hash::Fnv1a64Byte(hash, byte);
            return static_cast<std::size_t>(hash);
        }
    }
    inline constexpr std::uint32_t kPipelineDescSchemaVersion = 1;
    // Creation/cache-miss operations only: these own their bytes and do not introduce allocation on draw cache hits.
    // Viewport, scissor, blend constants, stencil reference and publication revisions are deliberately absent.
    inline std::vector<std::uint8_t> SerializeCanonicalPipelineDesc(const GraphicsPipelineDesc &input)
    {
        const auto desc = NormalizePipelineDesc(input);
        PipelineDetail::ByteWriter writer;
        writer.Add(kPipelineDescSchemaVersion); writer.Add(0); writer.Add(desc._shaders.size());
        for (const auto &shader : desc._shaders) writer.AddShader(shader);
        writer.AddLayout(desc._layout);
        const auto &raster = desc._rasterizer;
        writer.Add(raster._cull_mode); writer.Add(raster._front_face); writer.Add(raster._fill_mode); writer.Add(raster._depth_bias);
        writer.AddFloat(raster._depth_bias_clamp); writer.AddFloat(raster._slope_scaled_depth_bias); writer.Add(raster._depth_clip_enabled);
        writer.Add(raster._conservative); writer.Add(raster._multisample_enabled); writer.Add(raster._antialiased_line_enabled);
        const auto &depth = desc._depth_stencil;
        writer.Add(depth._depth_test_enabled); writer.Add(depth._depth_write_enabled); writer.Add(depth._depth_compare); writer.Add(depth._stencil_enabled);
        writer.Add(depth._stencil_read_mask); writer.Add(depth._stencil_write_mask); writer.AddStencil(depth._front); writer.AddStencil(depth._back);
        for (const auto &blend : desc._blend)
        {
            writer.Add(blend._enabled); writer.Add(blend._src_color); writer.Add(blend._dst_color); writer.Add(blend._color_op);
            writer.Add(blend._src_alpha); writer.Add(blend._dst_alpha); writer.Add(blend._alpha_op); writer.Add(blend._write_mask);
        }
        writer.Add(desc._vertex_input._bindings.size());
        for (const auto &binding : desc._vertex_input._bindings)
        { writer.Add(binding._binding); writer.Add(binding._stride); writer.Add(binding._rate); writer.Add(binding._instance_step_rate); }
        writer.Add(desc._vertex_input._attributes.size());
        for (const auto &attribute : desc._vertex_input._attributes)
        {
            writer.Add(attribute._location); writer.Add(attribute._binding); writer.Add(attribute._offset); writer.Add(attribute._format);
            writer.AddString(attribute._semantic); writer.Add(attribute._semantic_index);
        }
        writer.Add(desc._topology); writer.Add(desc._patch_control_points);
        writer.Add(desc._multisample._sample_count); writer.Add(desc._multisample._sample_quality); writer.Add(desc._multisample._sample_mask);
        writer.Add(desc._multisample._alpha_to_coverage); writer.Add(desc._render_targets._color_count);
        for (const auto format : desc._render_targets._colors) writer.Add(format);
        writer.Add(desc._render_targets._depth_stencil);
        return std::move(writer._bytes);
    }
    inline std::vector<std::uint8_t> SerializeCanonicalPipelineDesc(const ComputePipelineDesc &input)
    {
        const auto desc = NormalizePipelineDesc(input);
        PipelineDetail::ByteWriter writer;
        writer.Add(kPipelineDescSchemaVersion); writer.Add(1); writer.AddShader(desc._shader); writer.AddLayout(desc._layout);
        return std::move(writer._bytes);
    }
    template<typename T> inline bool CanonicalPipelineEqual(const T &left, const T &right)
    { return SerializeCanonicalPipelineDesc(left) == SerializeCanonicalPipelineDesc(right); }
    template<typename T> inline std::size_t CanonicalPipelineHash(const T &desc)
    { return PipelineDetail::HashBytes(SerializeCanonicalPipelineDesc(desc)); }
}
