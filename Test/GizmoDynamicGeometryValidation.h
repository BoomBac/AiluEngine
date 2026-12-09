#pragma once

#include "Render/Buffer.h"
#include "Render/CommandBuffer.h"
#include "Render/GfxCommand.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderingData.h"
#include "Render/Texture.h"
#include <d3d12.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace Ailu::Tests
{
    inline void RunGizmoDynamicGeometryValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        const auto check = [](bool condition, const char *message)
        {
            if (!condition)
                throw std::runtime_error(message);
        };
        RenderPassContext pass{};
        pass._frame._frame_index = GraphicsContext::Get().GetFrameCount();
        pass._view._width = 64u;
        pass._view._height = 64u;
        CommandBuffer first("Gizmo first view snapshot"), second("Gizmo second view snapshot");
        const auto submit = [&](CommandBuffer &commands, bool second_view)
        {
            const Vector3f world = second_view ? Vector3f(4.f, 5.f, 6.f) : Vector3f(1.f, 2.f, 3.f);
            const Vector2f screen = second_view ? Vector2f(24.f, 28.f) : Vector2f(8.f, 12.f);
            Gizmo::DrawLine(world, world + Vector3f::kRight, Math::Colors::kRed);
            Gizmo::DrawLine(screen, screen + Vector2f(4.f, 0.f), Math::Colors::kGreen);
            Gizmo::DrawTexture(Rect(static_cast<u16>(screen.x), static_cast<u16>(screen.y), 8u, 8u), Texture::s_p_default_white);
            Gizmo::Submit(&commands, &pass);
            Gizmo::EndFrame();
        };
        // Both command buffers stay unsubmitted and pin their snapshots while the second view is prepared in the same frame/slot.
        submit(first, false);
        submit(second, true);
        const auto draws = [](const CommandBuffer &commands)
        {
            Vector<const CommandDraw *> result;
            for (const auto *packet : commands.GetCommands())
            {
                if (packet->GetCmdType() == EGpuCommandType::kDraw)
                    result.push_back(static_cast<const CommandDraw *>(packet));
            }
            return result;
        };
        const auto first_draws = draws(first), second_draws = draws(second);
        check(first_draws.size() == 3u && second_draws.size() == 3u, "Gizmo must record world, screen and texture draws for both views");
        const std::array<std::array<float, 3>, 3> first_positions{{{1.f, 2.f, 3.f}, {8.f, 12.f, -48.5f}, {-.75f, .625f, 0.f}}};
        const std::array<std::array<float, 3>, 3> second_positions{{{4.f, 5.f, 6.f}, {24.f, 28.f, -48.5f}, {-.25f, .125f, 0.f}}};
        const auto verify_bytes = [&](const CommandDraw &draw, const auto &expected, size_t byte_count)
        {
            check(draw._vertex_bindings && draw._vertex_bindings->_native_bindings, "Gizmo must capture native vertex bindings");
            auto *native = static_cast<ID3D12Resource *>(draw._vertex_bindings->_native_bindings->NativeResource()._res);
            check(native != nullptr, "Gizmo native vertex stream must exist");
            void *bytes = nullptr;
            const D3D12_RANGE read_range{0u, byte_count}, no_write{0u, 0u};
            check(SUCCEEDED(native->Map(0u, &read_range, &bytes)), "Gizmo dynamic vertex stream must be CPU visible");
            const bool matches = std::memcmp(bytes, expected.data(), byte_count) == 0;
            native->Unmap(0u, &no_write);
            check(matches, "Second Gizmo Submit must preserve both views' original vertex bytes");
            const auto *buffer = static_cast<const VertexBuffer *>(GpuResourceRegistry::Get().Resolve(draw._vb));
            check(buffer && buffer->GetBindlessSRVIndex() < 0, "Gizmo input-assembler geometry must not allocate a bindless vertex SRV");
            return native;
        };
        for (u32 draw_index = 0u; draw_index < 3u; ++draw_index)
        {
            const auto &a = *first_draws[draw_index], &b = *second_draws[draw_index];
            check(a._vb != b._vb, "Each Gizmo Submit within one frame must own distinct vertex wrappers");
            const size_t byte_count = (draw_index == 2u ? 2u : 3u) * sizeof(float);
            auto *first_native = verify_bytes(a, first_positions[draw_index], byte_count);
            auto *second_native = verify_bytes(b, second_positions[draw_index], byte_count);
            check(first_native != second_native, "Each Gizmo view must retain independent native vertex storage");
        }
        std::ofstream(directory / "gizmo-dynamic-geometry-validation.json")
            << "{\"status\":\"PASS\",\"same_frame_two_submits\":true,\"world_screen_texture\":true,"
               "\"distinct_vertex_wrappers\":true,\"distinct_native_storage\":true,\"both_views_native_bytes_preserved\":true,"
               "\"vertex_bindless_srv_disabled\":true,\"scope\":\"native UPLOAD bytes and unsubmitted draw snapshots; no GPU raster claim\"}\n";
    }
}
