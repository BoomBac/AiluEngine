#include "Render/ShaderBindingLayout.h"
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

        class CanonicalReader
        {
        public:
            explicit CanonicalReader(std::span<const std::uint8_t> bytes) : _bytes(bytes) {}

            bool U8(std::uint8_t &value)
            {
                if (_offset >= _bytes.size())
                    return false;
                value = _bytes[_offset++];
                return true;
            }
            bool U32(std::uint32_t &value)
            {
                std::uint8_t bytes[4]{};
                if (!U8(bytes[0]) || !U8(bytes[1]) || !U8(bytes[2]) || !U8(bytes[3]))
                    return false;
                value = static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
                    (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
                return true;
            }
            bool U64(std::uint64_t &value)
            {
                std::uint32_t low = 0;
                std::uint32_t high = 0;
                if (!U32(low) || !U32(high))
                    return false;
                value = static_cast<std::uint64_t>(low) | (static_cast<std::uint64_t>(high) << 32);
                return true;
            }
            bool Key(PsoKey &key) { return U64(key._low) && U64(key._high); }
            bool Float(float &value)
            {
                std::uint32_t bits = 0;
                if (!U32(bits))
                    return false;
                value = std::bit_cast<float>(bits);
                return std::isfinite(value);
            }
            bool String(std::string &value)
            {
                std::uint32_t size = 0;
                if (!U32(size) || size > Remaining())
                    return false;
                value.assign(reinterpret_cast<const char *>(_bytes.data() + _offset), size);
                _offset += size;
                return value.find('\0') == std::string::npos;
            }
            bool Stencil(PsoStencilFace &face)
            {
                return U32(face._fail_op) && U32(face._depth_fail_op) && U32(face._pass_op) && U32(face._function);
            }
            bool AtEnd() const { return _offset == _bytes.size(); }

        private:
            std::size_t Remaining() const { return _bytes.size() - _offset; }

            std::span<const std::uint8_t> _bytes;
            std::size_t _offset = 0;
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

    bool DeserializeCanonicalGraphicsPsoKeyDesc(std::span<const std::uint8_t> bytes, GraphicsPsoKeyDesc &desc)
    {
        CanonicalReader reader(bytes);
        std::uint32_t version = 0;
        std::uint32_t backend = 0;
        std::uint8_t has_pixel_shader = 0;
        std::uint8_t has_geometry_shader = 0;
        std::uint8_t has_hull_shader = 0;
        std::uint8_t has_domain_shader = 0;
        std::uint32_t stream_output_entries = 0;
        std::uint32_t stream_output_strides = 0;
        std::uint32_t stream_output_stream = 0;
        std::uint32_t input_count = 0;
        if (!reader.U32(version) || !reader.U32(backend) || version != kPsoKeySchemaVersion || backend != 1u ||
            !reader.Key(desc._vertex_shader) || !reader.U8(has_pixel_shader))
            return false;
        desc._has_pixel_shader = has_pixel_shader != 0;
        if (desc._has_pixel_shader && !reader.Key(desc._pixel_shader))
            return false;
        if (!reader.U8(has_geometry_shader))
            return false;
        desc._has_geometry_shader = has_geometry_shader != 0;
        if (desc._has_geometry_shader && !reader.Key(desc._geometry_shader))
            return false;
        if (!reader.U8(has_hull_shader) || !reader.U8(has_domain_shader) || has_hull_shader != 0 || has_domain_shader != 0 ||
            !reader.Key(desc._root_signature) || !reader.Key(desc._binding_layout) || !reader.U32(stream_output_entries) ||
            !reader.U32(stream_output_strides) || !reader.U32(stream_output_stream) || stream_output_entries != 0u ||
            stream_output_strides != 0u || stream_output_stream != 0u || !reader.U32(input_count) || input_count > 64u)
            return false;
        desc._input_layout.clear();
        desc._input_layout.reserve(input_count);
        for (std::uint32_t index = 0; index < input_count; ++index)
        {
            PsoInputElement element;
            if (!reader.String(element._semantic) || !reader.U32(element._semantic_index) ||
                !reader.U32(element._format) || !reader.U32(element._input_slot) ||
                !reader.U32(element._aligned_byte_offset) || !reader.U32(element._input_class) ||
                !reader.U32(element._instance_step_rate))
                return false;
            desc._input_layout.emplace_back(std::move(element));
        }
        std::uint8_t alpha_to_coverage = 0;
        std::uint8_t independent_blend = 0;
        if (!reader.U8(alpha_to_coverage) || !reader.U8(independent_blend))
            return false;
        desc._alpha_to_coverage_enable = alpha_to_coverage != 0;
        desc._independent_blend_enable = independent_blend != 0;
        for (auto &blend : desc._blend)
        {
            std::uint8_t blend_enable = 0;
            std::uint8_t logic_op_enable = 0;
            if (!reader.U8(blend_enable) || !reader.U8(logic_op_enable) ||
                !reader.U32(blend._source_blend) || !reader.U32(blend._destination_blend) ||
                !reader.U32(blend._blend_op) || !reader.U32(blend._source_alpha_blend) ||
                !reader.U32(blend._destination_alpha_blend) || !reader.U32(blend._alpha_blend_op) ||
                !reader.U32(blend._logic_op) || !reader.U8(blend._write_mask))
                return false;
            blend._blend_enable = blend_enable != 0;
            blend._logic_op_enable = logic_op_enable != 0;
        }
        auto &rasterizer = desc._rasterizer;
        std::uint8_t front_counter_clockwise = 0;
        std::uint8_t depth_clip_enable = 0;
        std::uint8_t multisample_enable = 0;
        std::uint8_t antialiased_line_enable = 0;
        std::uint32_t depth_bias = 0;
        if (!reader.U32(rasterizer._fill_mode) || !reader.U32(rasterizer._cull_mode) ||
            !reader.U8(front_counter_clockwise) || !reader.U32(depth_bias) ||
            !reader.Float(rasterizer._depth_bias_clamp) || !reader.Float(rasterizer._slope_scaled_depth_bias) ||
            !reader.U8(depth_clip_enable) || !reader.U8(multisample_enable) ||
            !reader.U8(antialiased_line_enable) || !reader.U32(rasterizer._forced_sample_count) ||
            !reader.U32(rasterizer._conservative_raster))
            return false;
        rasterizer._front_counter_clockwise = front_counter_clockwise != 0;
        rasterizer._depth_bias = static_cast<std::int32_t>(depth_bias);
        rasterizer._depth_clip_enable = depth_clip_enable != 0;
        rasterizer._multisample_enable = multisample_enable != 0;
        rasterizer._antialiased_line_enable = antialiased_line_enable != 0;
        auto &depth = desc._depth_stencil;
        std::uint8_t depth_enable = 0;
        std::uint8_t stencil_enable = 0;
        if (!reader.U8(depth_enable) || !reader.U32(depth._depth_write_mask) || !reader.U32(depth._depth_function) ||
            !reader.U8(stencil_enable) || !reader.U8(depth._stencil_read_mask) || !reader.U8(depth._stencil_write_mask) ||
            !reader.Stencil(depth._front) || !reader.Stencil(depth._back))
            return false;
        depth._depth_enable = depth_enable != 0;
        depth._stencil_enable = stencil_enable != 0;
        if (!reader.U32(desc._sample_mask) || !reader.U32(desc._strip_cut_value) || !reader.U32(desc._topology_type) ||
            !reader.U32(desc._render_target_count) || desc._render_target_count > desc._render_target_formats.size())
            return false;
        desc._render_target_formats.fill(0u);
        for (std::uint32_t index = 0; index < desc._render_target_count; ++index)
        {
            if (!reader.U32(desc._render_target_formats[index]))
                return false;
        }
        return reader.U32(desc._depth_stencil_format) && reader.U32(desc._sample_count) &&
            reader.U32(desc._sample_quality) && reader.U32(desc._node_mask) && reader.U32(desc._flags) &&
            desc._sample_count != 0u && reader.AtEnd();
    }

    PsoKey ConstructPsoKey(const GraphicsPsoKeyDesc &desc)
    {
        return HashPsoBytes(SerializeCanonicalGraphicsPsoKeyDesc(desc));
    }
}
