#include "Render/ShaderBindingLayout.h"
#include "Render/PsoKey.h"
#include <functional>
#include <iostream>
#include <iomanip>
#include <limits>
#include <stdexcept>
#include <unordered_set>

using namespace Ailu::Render;

static void Require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

int main(int argc, char **argv)
{
    try
    {
        const bool reverse_order = argc == 2 && std::string(argv[1]) == "--reverse";
        Require(argc == 1 || reverse_order, "Usage: PsoKeySmoke [--reverse]");
        const std::array<std::uint8_t, 5> hello{'h', 'e', 'l', 'l', 'o'};
        Require(HashPsoBytes({}) == PsoKey{0x62b821756295c58dull, 0x6c62272e07bb0142ull}, "FNV empty vector");
        // Independent BigInt reference: (hash xor byte) * 0x1000000000000000000013b modulo 2^128.
        Require(HashPsoBytes(hello) == PsoKey{0x7081314b599d31b3ull, 0xe3e1efd54283d94full}, "FNV hello vector");
        GraphicsPsoKeyDesc base;
        base._input_layout.push_back({"POSITION", 0, 6, 0, 0, 0, 0});
        base._render_target_count = 1;
        base._render_target_formats[0] = 28;
        const auto bytes = SerializeCanonicalGraphicsPsoKeyDesc(base);
        const auto key = ConstructPsoKey(base);
        Require(bytes == SerializeCanonicalGraphicsPsoKeyDesc(GraphicsPsoKeyDesc(base)), "Owned copy stability");
        GraphicsPsoKeyDesc decoded;
        Require(DeserializeCanonicalGraphicsPsoKeyDesc(bytes, decoded), "Canonical descriptor decode");
        Require(SerializeCanonicalGraphicsPsoKeyDesc(decoded) == bytes, "Canonical descriptor decode roundtrip");
        auto old_schema_bytes = bytes;
        old_schema_bytes[0] = 1u;
        Require(!DeserializeCanonicalGraphicsPsoKeyDesc(old_schema_bytes, decoded), "Schema 1 canonical keys must be rejected");
        Require(bytes[0] == 2 && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 0 && bytes[4] == 1,
                "Fixed little-endian schema/backend prefix");
        // Independently calculated by ReferenceRhiPsoSchema.py, including its schema 1 compatibility oracle.
        const std::string golden_bytes =
            "020000000100000000000000000000000000000000000000010000000000000000000000000000000000000000000000"
            "000000000000000000000000000000000000000000000000000000000000000000000000000000000100000008000000"
            "504f534954494f4e00000000060000000000000000000000000000000000000000000000020000000100000001000000"
            "020000000100000001000000050000000f0000020000000100000001000000020000000100000001000000050000000f"
            "0000020000000100000001000000020000000100000001000000050000000f0000020000000100000001000000020000"
            "000100000001000000050000000f0000020000000100000001000000020000000100000001000000050000000f000002"
            "0000000100000001000000020000000100000001000000050000000f0000020000000100000001000000020000000100"
            "000001000000050000000f0000020000000100000001000000020000000100000001000000050000000f030000000300"
            "000000000000000000000000000000010000000000000000000001010000000200000000ffff01000000010000000100"
            "00000800000001000000010000000100000008000000ffffffff0000000003000000010000001c000000000000000100"
            "0000000000000000000000000000";
        std::string actual_bytes;
        constexpr char kHex[] = "0123456789abcdef";
        for (const auto byte : bytes)
        {
            actual_bytes += kHex[byte >> 4];
            actual_bytes += kHex[byte & 15];
        }
        Require(actual_bytes == golden_bytes, "Schema 2 canonical byte golden");
        Require(key == PsoKey{0x4edffa7dd5576ea9ull, 0xd4619d8efa07f1a3ull}, "Schema 2 key golden");
        const auto mutate = [&](const std::function<void(GraphicsPsoKeyDesc &)> &change)
        {
            auto changed = base;
            change(changed);
            Require(ConstructPsoKey(changed) != key, "Static field mutation must change key");
        };
        mutate([](auto &desc) { desc._vertex_shader._high = 1; });
        mutate([](auto &desc) { desc._pixel_shader._low = 1; });
        mutate([](auto &desc) { desc._has_geometry_shader = true; });
        mutate([](auto &desc) { desc._root_signature._low = 1; });
        mutate([](auto &desc) { desc._binding_layout._low = 1; });
        mutate([](auto &desc) { desc._input_layout[0]._semantic_index = 1; });
        mutate([](auto &desc) { desc._input_layout[0]._input_slot = 1; });
        mutate([](auto &desc) { desc._blend[0]._write_mask = 1; });
        mutate([](auto &desc) { desc._rasterizer._cull_mode = 1; });
        mutate([](auto &desc) { desc._depth_stencil._front._pass_op = 3; });
        mutate([](auto &desc) { desc._topology_type = 2; });
        mutate([](auto &desc) { desc._sample_mask = 1; });
        mutate([](auto &desc) { desc._sample_count = 2; });
        mutate([](auto &desc) { desc._sample_quality = 1; });
        mutate([](auto &desc) { desc._depth_stencil_format = 40; });
        mutate([](auto &desc) { desc._node_mask = 1; });
        mutate([](auto &desc) { desc._flags = 1; });
        // One-field coverage of every remaining schema field, including each array slot/face.
        mutate([](auto &desc) { desc._has_pixel_shader = false; });
        mutate([](auto &desc) { desc._input_layout.push_back({"NORMAL", 0, 6, 1, 0, 0, 0}); });
        mutate([](auto &desc) { desc._input_layout[0]._semantic = "NORMAL"; });
        mutate([](auto &desc) { desc._input_layout[0]._format = 2; });
        mutate([](auto &desc) { desc._input_layout[0]._aligned_byte_offset = 4; });
        mutate([](auto &desc) { desc._input_layout[0]._input_class = 1; });
        mutate([](auto &desc) { desc._input_layout[0]._instance_step_rate = 1; });
        mutate([](auto &desc) { desc._alpha_to_coverage_enable = true; });
        mutate([](auto &desc) { desc._independent_blend_enable = true; });
        for (std::size_t slot = 0; slot < base._blend.size(); ++slot)
        {
            mutate([=](auto &desc) { desc._blend[slot]._blend_enable = true; });
            mutate([=](auto &desc) { desc._blend[slot]._logic_op_enable = true; });
            mutate([=](auto &desc) { desc._blend[slot]._source_blend = 3; });
            mutate([=](auto &desc) { desc._blend[slot]._destination_blend = 2; });
            mutate([=](auto &desc) { desc._blend[slot]._blend_op = 2; });
            mutate([=](auto &desc) { desc._blend[slot]._source_alpha_blend = 3; });
            mutate([=](auto &desc) { desc._blend[slot]._destination_alpha_blend = 2; });
            mutate([=](auto &desc) { desc._blend[slot]._alpha_blend_op = 2; });
            mutate([=](auto &desc) { desc._blend[slot]._logic_op = 1; });
            mutate([=](auto &desc) { desc._blend[slot]._write_mask = 3; });
        }
        mutate([](auto &desc) { desc._rasterizer._fill_mode = 2; });
        mutate([](auto &desc) { desc._rasterizer._front_counter_clockwise = true; });
        mutate([](auto &desc) { desc._rasterizer._depth_bias = -1; });
        mutate([](auto &desc) { desc._rasterizer._depth_bias_clamp = 1; });
        mutate([](auto &desc) { desc._rasterizer._slope_scaled_depth_bias = 1; });
        mutate([](auto &desc) { desc._rasterizer._depth_clip_enable = false; });
        mutate([](auto &desc) { desc._rasterizer._multisample_enable = true; });
        mutate([](auto &desc) { desc._rasterizer._antialiased_line_enable = true; });
        mutate([](auto &desc) { desc._rasterizer._forced_sample_count = 1; });
        mutate([](auto &desc) { desc._rasterizer._conservative_raster = 1; });
        mutate([](auto &desc) { desc._depth_stencil._depth_enable = false; });
        mutate([](auto &desc) { desc._depth_stencil._depth_write_mask = 0; });
        mutate([](auto &desc) { desc._depth_stencil._depth_function = 3; });
        mutate([](auto &desc) { desc._depth_stencil._stencil_enable = true; });
        mutate([](auto &desc) { desc._depth_stencil._stencil_read_mask = 1; });
        mutate([](auto &desc) { desc._depth_stencil._stencil_write_mask = 1; });
        for (const auto face : {&PsoDepthStencil::_front, &PsoDepthStencil::_back})
        {
            mutate([=](auto &desc) { (desc._depth_stencil.*face)._fail_op = 2; });
            mutate([=](auto &desc) { (desc._depth_stencil.*face)._depth_fail_op = 2; });
            mutate([=](auto &desc) { (desc._depth_stencil.*face)._pass_op = 2; });
            mutate([=](auto &desc) { (desc._depth_stencil.*face)._function = 2; });
        }
        mutate([](auto &desc) { desc._strip_cut_value = 1; });
        mutate([](auto &desc) { desc._render_target_count = 2; });
        auto full = base;
        full._render_target_count = 8;
        full._has_geometry_shader = true;
        const auto full_key = ConstructPsoKey(full);
        for (std::size_t slot = 0; slot < full._render_target_formats.size(); ++slot)
        {
            auto changed = full;
            changed._render_target_formats[slot] = 10;
            Require(ConstructPsoKey(changed) != full_key, "Each active RTV slot participates");
        }
        full._geometry_shader._low = 1;
        Require(ConstructPsoKey(full) != full_key, "Present GS payload participates");
        std::unordered_set<PsoKey, PsoKeyHash> render_target_keys;
        for (std::uint32_t format = 1; format <= 24; ++format)
        {
            auto changed = base;
            changed._render_target_formats[0] = format;
            render_target_keys.insert(ConstructPsoKey(changed));
        }
        Require(render_target_keys.size() == 24, "No 4-bit RT capacity limit");
        // CPU-only registration-order oracle: resolve owned semantic state, never serialize its local index.
        std::vector<GraphicsPsoKeyDesc> registered_states;
        for (std::uint32_t index = 0; index < 24; ++index)
        {
            auto state = base;
            state._render_target_formats[0] = reverse_order ? 24 - index : index + 1;
            registered_states.push_back(std::move(state));
        }
        for (std::uint32_t format = 1; format <= 24; ++format)
        {
            auto expected = base;
            expected._render_target_formats[0] = format;
            const auto index = reverse_order ? 24 - format : format - 1;
            Require(SerializeCanonicalGraphicsPsoKeyDesc(registered_states[index]) ==
                        SerializeCanonicalGraphicsPsoKeyDesc(expected), "Registration order does not affect bytes");
            Require(ConstructPsoKey(registered_states[index]) == ConstructPsoKey(expected),
                    "Registration order does not affect key");
        }
        auto equivalent = base;
        equivalent._render_target_formats[7] = 99;
        equivalent._geometry_shader = {123, 456};
        equivalent._rasterizer._depth_bias_clamp = -0.0f;
        Require(ConstructPsoKey(equivalent) == key, "Inactive formats/stages and signed zero normalize");
        const auto rejected = [&](const std::function<void(GraphicsPsoKeyDesc &)> &change)
        {
            auto invalid = base;
            change(invalid);
            bool threw = false;
            try { (void)ConstructPsoKey(invalid); }
            catch (const std::invalid_argument &) { threw = true; }
            Require(threw, "Invalid descriptor accepted");
        };
        rejected([](auto &desc) { desc._render_target_count = 9; });
        rejected([](auto &desc) { desc._sample_count = 0; });
        rejected([](auto &desc) { desc._rasterizer._depth_bias_clamp = std::numeric_limits<float>::infinity(); });
        rejected([](auto &desc) { desc._input_layout[0]._semantic = std::string("A\0B", 3); });
        std::cout << "Canonical bytes=" << std::hex << std::setfill('0');
        for (const auto byte : bytes) std::cout << std::setw(2) << static_cast<unsigned>(byte);
        std::cout << "\nCanonical key=" << std::setw(16) << key._high << std::setw(16) << key._low << '\n';
        std::cout << "PsoKeySmoke PASS: FNV vectors, canonical fields, 24 RT states, normalization and rejection\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "PsoKeySmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
