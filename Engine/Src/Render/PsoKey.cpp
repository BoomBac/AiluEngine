#include "Render/PsoKey.h"
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Ailu::Render
{
    namespace
    {
        class CanonicalWriter
        {
        public:
            std::vector<std::uint8_t> _bytes;

            void U8(std::uint8_t value) { _bytes.push_back(value); }
            void U32(std::uint32_t value)
            {
                for (unsigned shift = 0; shift < 32; shift += 8)
                    U8(static_cast<std::uint8_t>(value >> shift));
            }
            void U64(std::uint64_t value)
            {
                U32(static_cast<std::uint32_t>(value));
                U32(static_cast<std::uint32_t>(value >> 32));
            }
            void Key(const PsoKey &key) { U64(key._low); U64(key._high); }
            void Float(float value)
            {
                static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
                if (!std::isfinite(value))
                    throw std::invalid_argument("Non-finite PSO rasterizer value");
                U32(std::bit_cast<std::uint32_t>(value == 0.0f ? 0.0f : value));
            }
            void Size(std::size_t value)
            {
                if (value > UINT32_MAX)
                    throw std::length_error("PSO canonical field exceeds u32 length");
                U32(static_cast<std::uint32_t>(value));
            }
            void String(const std::string &value)
            {
                if (value.find('\0') != std::string::npos)
                    throw std::invalid_argument("NUL in PSO semantic name");
                Size(value.size());
                _bytes.insert(_bytes.end(), value.begin(), value.end());
            }
            void Stencil(const PsoStencilFace &face)
            {
                U32(face._fail_op); U32(face._depth_fail_op); U32(face._pass_op); U32(face._function);
            }
        };
    }

    PsoKey HashPsoBytes(std::span<const std::uint8_t> bytes)
    {
        // FNV-1a 128 (RFC 9923): offset basis and prime 2^88 + 0x13b.
        // Four 32-bit limbs implement modulo-2^128 multiplication without compiler-specific integer types.
        PsoKey hash{0x62b821756295c58dull, 0x6c62272e07bb0142ull};
        for (const auto byte : bytes)
        {
            hash._low ^= byte;
            const std::uint64_t low_product = (hash._low & UINT32_MAX) * 0x13bull;
            const std::uint64_t upper_product = (hash._low >> 32) * 0x13bull + (low_product >> 32);
            hash._high = hash._high * 0x13bull + (hash._low << 24) + (upper_product >> 32);
            hash._low = (upper_product << 32) | (low_product & UINT32_MAX);
        }
        return hash;
    }

    std::vector<std::uint8_t> SerializeCanonicalGraphicsPsoKeyDesc(const GraphicsPsoKeyDesc &desc)
    {
        if (desc._render_target_count > desc._render_target_formats.size() || desc._sample_count == 0)
            throw std::invalid_argument("Invalid PSO render target or sample count");
        CanonicalWriter writer;
        // Canonical field order is the schema: version, backend, shader payload, input, fixed native state.
        writer.U32(kPsoKeySchemaVersion);
        writer.U32(1); // Backend wire ID 1 = DX12. Schema changes require a version bump.
        writer.Key(desc._vertex_shader);
        writer.U8(desc._has_pixel_shader);
        if (desc._has_pixel_shader) writer.Key(desc._pixel_shader);
        writer.U8(desc._has_geometry_shader);
        if (desc._has_geometry_shader) writer.Key(desc._geometry_shader);
        writer.U8(0); writer.U8(0); // HS / DS absent.
        writer.Key(desc._root_signature);
        writer.Key(desc._binding_layout);
        writer.U32(0); writer.U32(0); writer.U32(0); // StreamOutput entries, strides, rasterized stream.
        writer.Size(desc._input_layout.size());
        for (const auto &element : desc._input_layout)
        {
            writer.String(element._semantic);
            writer.U32(element._semantic_index); writer.U32(element._format); writer.U32(element._input_slot);
            writer.U32(element._aligned_byte_offset); writer.U32(element._input_class);
            writer.U32(element._instance_step_rate);
        }
        writer.U8(desc._alpha_to_coverage_enable); writer.U8(desc._independent_blend_enable);
        // All eight blend descriptors are native fields, including defaults in inactive slots.
        for (const auto &blend : desc._blend)
        {
            writer.U8(blend._blend_enable); writer.U8(blend._logic_op_enable);
            writer.U32(blend._source_blend); writer.U32(blend._destination_blend); writer.U32(blend._blend_op);
            writer.U32(blend._source_alpha_blend); writer.U32(blend._destination_alpha_blend);
            writer.U32(blend._alpha_blend_op); writer.U32(blend._logic_op); writer.U8(blend._write_mask);
        }
        const auto &rasterizer = desc._rasterizer;
        writer.U32(rasterizer._fill_mode); writer.U32(rasterizer._cull_mode);
        writer.U8(rasterizer._front_counter_clockwise);
        writer.U32(static_cast<std::uint32_t>(rasterizer._depth_bias));
        writer.Float(rasterizer._depth_bias_clamp); writer.Float(rasterizer._slope_scaled_depth_bias);
        writer.U8(rasterizer._depth_clip_enable); writer.U8(rasterizer._multisample_enable);
        writer.U8(rasterizer._antialiased_line_enable); writer.U32(rasterizer._forced_sample_count);
        writer.U32(rasterizer._conservative_raster);
        const auto &depth = desc._depth_stencil;
        writer.U8(depth._depth_enable); writer.U32(depth._depth_write_mask); writer.U32(depth._depth_function);
        writer.U8(depth._stencil_enable); writer.U8(depth._stencil_read_mask); writer.U8(depth._stencil_write_mask);
        writer.Stencil(depth._front); writer.Stencil(depth._back);
        writer.U32(desc._sample_mask); writer.U32(desc._strip_cut_value); writer.U32(desc._topology_type);
        writer.U32(desc._render_target_count);
        for (std::uint32_t index = 0; index < desc._render_target_count; ++index)
            writer.U32(desc._render_target_formats[index]);
        writer.U32(desc._depth_stencil_format); writer.U32(desc._sample_count); writer.U32(desc._sample_quality);
        writer.U32(desc._node_mask); writer.U32(desc._flags);
        return std::move(writer._bytes);
    }

    PsoKey ConstructPsoKey(const GraphicsPsoKeyDesc &desc)
    {
        return HashPsoBytes(SerializeCanonicalGraphicsPsoKeyDesc(desc));
    }
}
