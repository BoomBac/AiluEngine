#include "RHI/Types/PipelineDesc.h"
#include <algorithm>
#include <iostream>
#include <limits>
#include <unordered_map>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI pipeline headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    unsigned s_checks = 0, s_failures = 0;
    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition) { ++s_failures; std::cerr << "FAIL " << name << '\n'; }
    }
    GraphicsPipelineDesc Graphics()
    {
        GraphicsPipelineDesc desc;
        desc._shaders = {{EShaderStage::kVertex, 11, 12, 1}, {EShaderStage::kPixel, 21, 22, 1}};
        desc._render_targets._color_count = 2;
        desc._render_targets._colors[0] = EPixelFormat::kRGBA8Unorm;
        desc._render_targets._colors[1] = EPixelFormat::kRGBA16Float;
        desc._render_targets._depth_stencil = EPixelFormat::kD32FloatS8Uint;
        desc._depth_stencil._stencil_enabled = true;
        desc._blend[0]._enabled = true;
        desc._blend[1]._enabled = true;
        desc._vertex_input._bindings = {{0, 16, EVertexInputRate::kVertex, 0}, {3, 16, EVertexInputRate::kInstance, 2}};
        desc._vertex_input._attributes = {{0, 0, 0, EPixelFormat::kRGB32Float, "POSITION", 0},
                                          {1, 3, 0, EPixelFormat::kRGBA32Float, "INSTANCE", 0}};
        return desc;
    }
    template<typename Mutation> void Changed(Mutation mutation, const char *name)
    {
        const auto original = Graphics();
        auto changed = original;
        mutation(changed);
        Check(!CanonicalPipelineEqual(original, changed), name);
        Check(SerializeCanonicalPipelineDesc(original) != SerializeCanonicalPipelineDesc(changed), name);
    }
    template<typename Mutation> void Invalid(Mutation mutation, const char *name)
    {
        auto desc = Graphics(); mutation(desc); Check(ValidatePipelineDesc(desc) != nullptr, name);
    }
    void States()
    {
        const auto desc = Graphics();
        Check(!ValidatePipelineDesc(desc), "PSO-01 complete portable graphics description");
        Check(desc._rasterizer._front_face == EFrontFace::kClockwise && desc._rasterizer._cull_mode == ECullMode::kBack &&
              desc._rasterizer._fill_mode == EFillMode::kSolid, "PSO-01 existing raster defaults");
        Check(desc._depth_stencil._depth_compare == ECompareFunc::kGreaterEqual && desc._depth_stencil._depth_write_enabled,
              "PSO-02 reverse-Z existing defaults");
        for (const auto cull : {ECullMode::kNone, ECullMode::kFront, ECullMode::kBack})
            for (const auto fill : {EFillMode::kWireframe, EFillMode::kSolid})
                for (const auto front : {EFrontFace::kClockwise, EFrontFace::kCounterClockwise})
                {
                    auto copy = desc; copy._rasterizer._cull_mode = cull; copy._rasterizer._fill_mode = fill; copy._rasterizer._front_face = front;
                    Check(!ValidatePipelineDesc(copy), "PSO-01 raster combinations");
                }
        Changed([](auto &d) { d._rasterizer._cull_mode = ECullMode::kFront; }, "PSO-01 cull identity");
        Changed([](auto &d) { d._rasterizer._front_face = EFrontFace::kCounterClockwise; }, "PSO-01 front identity");
        Changed([](auto &d) { d._rasterizer._fill_mode = EFillMode::kWireframe; }, "PSO-01 fill identity");
        Changed([](auto &d) { d._rasterizer._depth_bias = -123; }, "PSO-01 signed bias identity");
        Changed([](auto &d) { d._rasterizer._depth_bias_clamp = 0.25f; }, "PSO-01 clamp identity");
        Changed([](auto &d) { d._rasterizer._slope_scaled_depth_bias = -0.5f; }, "PSO-01 slope identity");
        Changed([](auto &d) { d._rasterizer._depth_clip_enabled = false; }, "PSO-01 clip identity");
        Changed([](auto &d) { d._rasterizer._conservative = true; }, "PSO-01 conservative identity");
        Changed([](auto &d) { d._rasterizer._multisample_enabled = true; }, "PSO-01 raster MSAA identity");
        Changed([](auto &d) { d._rasterizer._antialiased_line_enabled = true; }, "PSO-01 line identity");
        Changed([](auto &d) { d._depth_stencil._depth_test_enabled = false; }, "PSO-02 depth test identity");
        Changed([](auto &d) { d._depth_stencil._depth_write_enabled = false; }, "PSO-02 depth write identity");
        Changed([](auto &d) { d._depth_stencil._depth_compare = ECompareFunc::kLess; }, "PSO-02 depth compare identity");
        for (const bool front : {false, true})
        {
            Changed([front](auto &d) { (front ? d._depth_stencil._front : d._depth_stencil._back)._compare = ECompareFunc::kNotEqual; },
                    "PSO-03 independent front/back compare");
            for (unsigned op = 0; op <= static_cast<unsigned>(EStencilOp::kDecrementWrap); ++op)
            {
                auto copy = desc; auto &face = front ? copy._depth_stencil._front : copy._depth_stencil._back;
                face._fail_op = face._depth_fail_op = face._pass_op = static_cast<EStencilOp>(op);
                Check(!ValidatePipelineDesc(copy), "PSO-03 all stencil operations");
            }
            Changed([front](auto &d) { (front ? d._depth_stencil._front : d._depth_stencil._back)._fail_op = EStencilOp::kReplace; },
                    "PSO-03 independent stencil fail");
            Changed([front](auto &d) { (front ? d._depth_stencil._front : d._depth_stencil._back)._depth_fail_op = EStencilOp::kReplace; },
                    "PSO-03 independent depth fail");
            Changed([front](auto &d) { (front ? d._depth_stencil._front : d._depth_stencil._back)._pass_op = EStencilOp::kReplace; },
                    "PSO-03 independent stencil pass");
        }
        Changed([](auto &d) { d._depth_stencil._stencil_read_mask = 31; }, "PSO-03 read mask identity");
        Changed([](auto &d) { d._depth_stencil._stencil_write_mask = 63; }, "PSO-03 write mask identity");
        auto mrt = desc; mrt._render_targets._color_count = 8; mrt._render_targets._colors.fill(EPixelFormat::kRGBA8Unorm);
        for (unsigned slot = 0; slot < 8; ++slot)
        {
            mrt._blend[slot]._enabled = true; mrt._blend[slot]._write_mask = static_cast<EColorWriteMask>(slot);
            auto changed = mrt; changed._blend[slot]._src_alpha = EBlendFactor::kDstAlpha;
            Check(!ValidatePipelineDesc(changed) && !CanonicalPipelineEqual(mrt, changed), "PSO-04 all eight MRT alpha identities");
        }
        Changed([](auto &d) { d._blend[1]._src_color = EBlendFactor::kOne; }, "PSO-04 source color identity");
        Changed([](auto &d) { d._blend[1]._dst_color = EBlendFactor::kZero; }, "PSO-04 destination color identity");
        Changed([](auto &d) { d._blend[1]._color_op = EBlendOp::kMax; }, "PSO-04 color operation identity");
        Changed([](auto &d) { d._blend[1]._src_alpha = EBlendFactor::kDstAlpha; }, "PSO-04 source alpha identity");
        Changed([](auto &d) { d._blend[1]._dst_alpha = EBlendFactor::kOne; }, "PSO-04 destination alpha identity");
        Changed([](auto &d) { d._blend[1]._alpha_op = EBlendOp::kMin; }, "PSO-04 alpha operation identity");
        Changed([](auto &d) { d._blend[1]._write_mask = EColorWriteMask::kRed; }, "PSO-04 write mask identity");
        Changed([](auto &d) { d._multisample._sample_count = 4; }, "PSO-07 sample count identity");
        Changed([](auto &d) { d._multisample._sample_quality = 1; }, "PSO-07 sample quality identity");
        Changed([](auto &d) { d._multisample._sample_mask = 0x55555555; }, "PSO-07 sample mask identity");
        Changed([](auto &d) { d._multisample._alpha_to_coverage = true; }, "PSO-07 alpha to coverage identity");
        Changed([](auto &d) { d._render_targets._colors[1] = EPixelFormat::kRG16Float; }, "PSO-07 RT format identity");
        Changed([](auto &d) { d._render_targets._depth_stencil = EPixelFormat::kD24UnormS8Uint; }, "PSO-07 depth format identity");
    }
    void VertexAndTopology()
    {
        Changed([](auto &d) { d._vertex_input._bindings[1]._instance_step_rate = 3; }, "PSO-05 instance step identity");
        Changed([](auto &d) { d._vertex_input._bindings[0]._stride = 20; }, "PSO-05 stride identity");
        Changed([](auto &d) { d._vertex_input._attributes[0]._offset = 4; }, "PSO-05 offset identity");
        Changed([](auto &d) { d._vertex_input._attributes[0]._semantic = "NORMAL"; }, "PSO-05 semantic identity");
        Changed([](auto &d) { d._vertex_input._attributes[0]._semantic_index = 2; }, "PSO-05 semantic index identity");
        Changed([](auto &d) { d._vertex_input._attributes[0]._location = 2; }, "PSO-05 location identity");
        Changed([](auto &d) { d._vertex_input._attributes[0]._format = EPixelFormat::kRG32Float; }, "PSO-05 format identity");
        Invalid([](auto &d) { d._vertex_input._bindings.push_back(d._vertex_input._bindings[0]); }, "PSO-05 duplicate slot rejects");
        Invalid([](auto &d) { d._vertex_input._attributes[1]._location = 0; }, "PSO-05 duplicate location rejects");
        Invalid([](auto &d) { d._vertex_input._attributes[1]._semantic = "POSITION"; }, "PSO-05 duplicate semantic rejects");
        Invalid([](auto &d) { d._vertex_input._attributes[0]._binding = 2; }, "PSO-05 absent binding rejects");
        Invalid([](auto &d) { d._vertex_input._attributes[0]._offset = UINT32_MAX; }, "PSO-05 offset overflow rejects");
        Invalid([](auto &d) { d._vertex_input._bindings[0]._stride = UINT32_MAX; }, "PSO-05 stride overflow rejects");
        Invalid([](auto &d) { d._vertex_input._bindings[0]._binding = 32; }, "PSO-05 slot overflow rejects");
        Invalid([](auto &d) { d._vertex_input._bindings[0]._instance_step_rate = 1; }, "PSO-05 vertex step rejects");
        Invalid([](auto &d) { d._vertex_input._bindings[1]._instance_step_rate = 0; }, "PSO-05 zero instance step rejects");
        Invalid([](auto &d) { d._vertex_input._attributes[0]._format = EPixelFormat::kBC1Unorm; }, "PSO-05 BC vertex format rejects");
        Invalid([](auto &d) { d._vertex_input._attributes[0]._format = EPixelFormat::kD32Float; }, "PSO-05 depth vertex format rejects");
        Invalid([](auto &d) { d._vertex_input._attributes[0]._format = EPixelFormat::kRGBA8UnormSrgb; }, "PSO-05 sRGB vertex format rejects");
        for (const auto topology : {EPrimitiveTopology::kPointList, EPrimitiveTopology::kLineList, EPrimitiveTopology::kLineStrip,
                                   EPrimitiveTopology::kTriangleList, EPrimitiveTopology::kTriangleStrip})
        {
            auto desc = Graphics(); desc._topology = topology; Check(!ValidatePipelineDesc(desc), "PSO-06 non-patch topologies expressible");
        }
        auto patch = Graphics(); patch._topology = EPrimitiveTopology::kPatchList; patch._patch_control_points = 3;
        Check(ValidatePipelineDesc(patch), "PSO-06 patch requires hull/domain");
        patch._shaders.push_back({EShaderStage::kHull, 31, 32}); patch._shaders.push_back({EShaderStage::kDomain, 41, 42});
        Check(!ValidatePipelineDesc(patch), "PSO-06 paired tessellation expressible");
        patch._patch_control_points = 33; Check(ValidatePipelineDesc(patch), "PSO-06 patch size bounded");
        Invalid([](auto &d) { d._shaders.push_back({EShaderStage::kHull, 31, 32}); }, "PSO-06 unpaired hull rejects");
    }
    void RejectionAndCanonical()
    {
        Invalid([](auto &d) { d._rasterizer._depth_bias_clamp = std::numeric_limits<float>::quiet_NaN(); }, "PSO-01 NaN rejects");
        Invalid([](auto &d) { d._rasterizer._slope_scaled_depth_bias = std::numeric_limits<float>::infinity(); }, "PSO-01 infinity rejects");
        Invalid([](auto &d) { d._blend[7]._src_alpha = static_cast<EBlendFactor>(255); }, "PSO-04 dormant invalid enum rejects");
        Invalid([](auto &d) { d._depth_stencil._front._pass_op = static_cast<EStencilOp>(255); }, "PSO-03 invalid stencil rejects");
        Invalid([](auto &d) { d._render_targets._color_count = 9; }, "PSO-07 MRT count overflow rejects");
        Invalid([](auto &d) { d._render_targets._colors[0] = EPixelFormat::kD32Float; }, "PSO-07 depth as color rejects");
        Invalid([](auto &d) { d._render_targets._colors[0] = EPixelFormat::kBC7Unorm; }, "PSO-07 compressed attachment rejects");
        Invalid([](auto &d) { d._render_targets._depth_stencil = EPixelFormat::kRGBA8Unorm; }, "PSO-07 color as depth rejects");
        Invalid([](auto &d) { d._render_targets._depth_stencil = EPixelFormat::kD32Float; }, "PSO-07 stencil needs stencil aspect");
        Invalid([](auto &d) { d._render_targets._depth_stencil = EPixelFormat::kUnknown; }, "PSO-07 enabled depth needs attachment");
        for (const unsigned count : {0u, 3u, 64u, UINT32_MAX})
            Invalid([count](auto &d) { d._multisample._sample_count = count; }, "PSO-07 invalid sample count rejects");
        for (const unsigned count : {1u, 2u, 4u, 8u, 16u, 32u})
        { auto d = Graphics(); d._multisample._sample_count = count; Check(!ValidatePipelineDesc(d), "PSO-07 power-of-two samples expressible"); }
        Invalid([](auto &d) { d._multisample._sample_quality = 1; }, "PSO-07 single sample quality rejects");
        Invalid([](auto &d) { d._shaders.push_back(d._shaders[0]); }, "PSO-09 duplicate shader rejects");
        Invalid([](auto &d) { d._shaders[0]._stage = EShaderStage::kCompute; }, "PSO-09 compute in graphics rejects");
        Invalid([](auto &d) { d._shaders[0]._stage = EShaderStage::kVertex | EShaderStage::kPixel; }, "PSO-09 stage union rejects");
        Invalid([](auto &d) { d._shaders[0]._fingerprint_low = d._shaders[0]._fingerprint_high = 0; }, "PSO-09 absent shader identity rejects");
        const auto original = Graphics(); auto normalized = original;
        std::reverse(normalized._shaders.begin(), normalized._shaders.end());
        std::reverse(normalized._vertex_input._bindings.begin(), normalized._vertex_input._bindings.end());
        std::reverse(normalized._vertex_input._attributes.begin(), normalized._vertex_input._attributes.end());
        normalized._rasterizer._depth_bias_clamp = -0.0f;
        normalized._shaders[0]._revision = 999;
        normalized._blend[7]._write_mask = EColorWriteMask::kNone;
        normalized._render_targets._colors[7] = EPixelFormat::kRGBA32Float;
        Check(CanonicalPipelineEqual(original, normalized), "PSO-08 order, negative zero, dormant state and local revision canonicalize");
        Check(CanonicalPipelineHash(original) == CanonicalPipelineHash(normalized), "PSO-08 canonical equality implies equal hash");
        Check(CanonicalPipelineEqual(normalized, NormalizePipelineDesc(NormalizePipelineDesc(normalized))), "PSO-08 normalization idempotent");
        Changed([](auto &d) { d._shaders[0]._fingerprint_high += 1; }, "PSO-09 shader content invalidates");
        Changed([](auto &d) { d._layout._bindings.push_back({0, 0, EBindingType::kSampledTexture, EShaderStage::kPixel, 1}); },
                "PSO-09 full layout invalidates");
        struct ConstantHash { std::size_t operator()(const GraphicsPipelineDesc &) const { return 0; } };
        struct Equal { bool operator()(const GraphicsPipelineDesc &a, const GraphicsPipelineDesc &b) const { return CanonicalPipelineEqual(a, b); } };
        std::unordered_map<GraphicsPipelineDesc, unsigned, ConstantHash, Equal> cache;
        cache.emplace(original, 1); cache.emplace(normalized, 2);
        auto different = original; different._blend[1]._write_mask = EColorWriteMask::kGreen; cache.emplace(different, 3);
        Check(cache.size() == 2 && cache.at(normalized) == 1 && cache.at(different) == 3, "PSO-08 forced collisions preserve exact identity");
        ComputePipelineDesc compute; compute._shader._fingerprint_low = 51;
        Check(!ValidatePipelineDesc(compute), "PSO-09 valid compute description");
        auto copy = compute; copy._shader._revision = 99;
        Check(CanonicalPipelineEqual(compute, copy), "PSO-09 compute local revision excluded persistent key");
        copy._shader._fingerprint_low += 1; Check(!CanonicalPipelineEqual(compute, copy), "PSO-09 compute fingerprint invalidates");
        copy = compute; copy._shader._stage = EShaderStage::kVertex; Check(ValidatePipelineDesc(copy), "PSO-09 compute wrong stage rejects");
        Check(SerializeCanonicalPipelineDesc(original) != SerializeCanonicalPipelineDesc(compute), "PSO-09 graphics and compute schema domains differ");
    }
}
int main()
{
    States(); VertexAndTopology(); RejectionAndCanonical();
    std::cout << "RhiPipelineTypesSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
