#pragma once

#include "Framework/Platform/Api.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Ailu::Render
{
    inline constexpr std::uint32_t kPsoKeySchemaVersion = 2;

    struct PsoKey
    {
        std::uint64_t _low = 0;
        std::uint64_t _high = 0;
        bool operator==(const PsoKey &) const = default;
    };

    struct PsoKeyHash
    {
        std::size_t operator()(const PsoKey &key) const noexcept
        {
            return static_cast<std::size_t>(key._low ^ key._high);
        }
    };

    struct PsoInputElement
    {
        std::string _semantic;
        std::uint32_t _semantic_index = 0;
        std::uint32_t _format = 0;
        std::uint32_t _input_slot = 0;
        std::uint32_t _aligned_byte_offset = 0;
        std::uint32_t _input_class = 0;
        std::uint32_t _instance_step_rate = 0;
    };

    // Enum/format fields use the published D3D12/DXGI numeric values, never engine registration indices.
    // Defaults below are D3D12_DEFAULT (or the explicitly fixed UploadImpl values).
    struct PsoRenderTargetBlend
    {
        bool _blend_enable = false;
        bool _logic_op_enable = false;
        std::uint32_t _source_blend = 2;
        std::uint32_t _destination_blend = 1;
        std::uint32_t _blend_op = 1;
        std::uint32_t _source_alpha_blend = 2;
        std::uint32_t _destination_alpha_blend = 1;
        std::uint32_t _alpha_blend_op = 1;
        std::uint32_t _logic_op = 5;
        std::uint8_t _write_mask = 15;
    };

    struct PsoRasterizer
    {
        std::uint32_t _fill_mode = 3;
        std::uint32_t _cull_mode = 3;
        bool _front_counter_clockwise = false;
        std::int32_t _depth_bias = 0;
        float _depth_bias_clamp = 0;
        float _slope_scaled_depth_bias = 0;
        bool _depth_clip_enable = true;
        bool _multisample_enable = false;
        bool _antialiased_line_enable = false;
        std::uint32_t _forced_sample_count = 0;
        std::uint32_t _conservative_raster = 0;
    };

    struct PsoStencilFace
    {
        std::uint32_t _fail_op = 1;
        std::uint32_t _depth_fail_op = 1;
        std::uint32_t _pass_op = 1;
        std::uint32_t _function = 8;
    };

    struct PsoDepthStencil
    {
        bool _depth_enable = true;
        std::uint32_t _depth_write_mask = 1;
        std::uint32_t _depth_function = 2;
        bool _stencil_enable = false;
        std::uint8_t _stencil_read_mask = 255;
        std::uint8_t _stencil_write_mask = 255;
        PsoStencilFace _front;
        PsoStencilFace _back;
    };

    // Owned, CPU-only description of effective native fields and wrapper binding ABI.
    // No IA topology, stencil reference, pointers, padding, cached driver blob or runtime IDs.
    // Schema 2 is generated from the validated public PipelineDesc by the DX12 converter.
    // HS/DS and StreamOutput remain fixed absent/zero in the current snapshot adapter.
    struct GraphicsPsoKeyDesc
    {
        PsoKey _vertex_shader;
        PsoKey _pixel_shader;
        PsoKey _geometry_shader;
        PsoKey _root_signature;
        PsoKey _binding_layout;
        bool _has_pixel_shader = true;
        bool _has_geometry_shader = false;
        std::vector<PsoInputElement> _input_layout;
        bool _alpha_to_coverage_enable = false;
        bool _independent_blend_enable = false;
        std::array<PsoRenderTargetBlend, 8> _blend;
        PsoRasterizer _rasterizer;
        PsoDepthStencil _depth_stencil;
        std::uint32_t _sample_mask = UINT32_MAX;
        std::uint32_t _strip_cut_value = 0;
        std::uint32_t _topology_type = 3;
        std::uint32_t _render_target_count = 0;
        std::array<std::uint32_t, 8> _render_target_formats{};
        std::uint32_t _depth_stencil_format = 0;
        std::uint32_t _sample_count = 1;
        std::uint32_t _sample_quality = 0;
        std::uint32_t _node_mask = 0;
        std::uint32_t _flags = 0;
    };

    AILU_API PsoKey HashPsoBytes(std::span<const std::uint8_t> bytes);
    AILU_API std::vector<std::uint8_t> SerializeCanonicalGraphicsPsoKeyDesc(const GraphicsPsoKeyDesc &desc);
    AILU_API bool DeserializeCanonicalGraphicsPsoKeyDesc(std::span<const std::uint8_t> bytes,
                                                         GraphicsPsoKeyDesc &desc);
    AILU_API PsoKey ConstructPsoKey(const GraphicsPsoKeyDesc &desc);
}
