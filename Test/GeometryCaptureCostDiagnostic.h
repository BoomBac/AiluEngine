#pragma once

#include "Render/Buffer.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Mesh.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace Ailu::Tests
{
    // Opt-in CPU diagnosis only. Commands are never submitted: the null-geometry control cannot reach native drawing.
    inline void RunGeometryCaptureCostDiagnostic(const std::filesystem::path &directory)
    {
        using namespace Render;
        const auto layout_owner = Mesh::s_cube.lock();
        if (!layout_owner || !layout_owner->GetVertexBuffer())
            throw std::runtime_error("Production cube layout is required for geometry capture diagnosis");
        const auto layout = layout_owner->GetVertexBuffer()->GetLayout();
        if (layout.GetStreamCount() != 4u)
            throw std::runtime_error("Geometry capture diagnosis requires the production four-stream layout");
        auto vertices = VertexBuffer::Create(layout, "CPU capture diagnostic four-stream vertices");
        vertices->EnableBindlessSRV(false);
        for (u8 stream = 0u; stream < layout.GetStreamCount(); ++stream)
        {
            vertices->SetStream(nullptr, 3u * layout.GetStride(stream), stream, true);
        }
        u32 indices_data[]{0u, 1u, 2u};
        auto indices = IndexBuffer::Create(indices_data, 3u, "CPU capture diagnostic indices", true);
        indices->EnableBindlessSRV(false);
        GraphicsContext::Get().CreateResourceSync(vertices.get());
        GraphicsContext::Get().CreateResourceSync(indices.get());
        GraphicsContext::Get().WaitForGpu();
        static_cast<void>(vertices->CaptureBindingSnapshot());
        static_cast<void>(indices->CaptureBindingSnapshot());
        constexpr u32 kDrawCount = 4000u;
        constexpr u32 kRepeats = 15u;
        std::array<double, kRepeats> control{}, capture{}, direct{};
        u64 checksum = 0u;
        const auto elapsed_ms = [](const auto &begin)
        {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        };
        CommandBuffer commands("Unsubmitted geometry capture CPU diagnostic");
        const auto record = [&](bool geometry)
        {
            for (u32 draw = 0u; draw < kDrawCount; ++draw)
            {
                commands.DrawSceneMesh(geometry ? vertices.get() : nullptr, geometry ? indices.get() : nullptr, nullptr, 0u, 0u,
                                       CBufferPrimitiveDrawData{}, 1u);
            }
            commands.Clear();
        };
        record(true); // Warm the packet pool and snapshot caches before measurement.
        std::ofstream csv(directory / "geometry-capture-cost.csv");
        csv << "repeat,draw_count,null_geometry_record_clear_ms,captured_geometry_record_clear_ms,direct_capture_release_ms\n";
        for (u32 repeat = 0u; repeat < kRepeats; ++repeat)
        {
            const auto measure = [&](bool geometry)
            {
                const auto begin = std::chrono::steady_clock::now();
                record(geometry);
                return elapsed_ms(begin);
            };
            if ((repeat & 1u) == 0u)
            {
                control[repeat] = measure(false);
                capture[repeat] = measure(true);
            }
            else
            {
                capture[repeat] = measure(true);
                control[repeat] = measure(false);
            }
            const auto begin = std::chrono::steady_clock::now();
            for (u32 draw = 0u; draw < kDrawCount; ++draw)
            {
                const auto vertex_snapshot = vertices->CaptureBindingSnapshot();
                const auto index_snapshot = indices->CaptureBindingSnapshot();
                checksum += vertex_snapshot->_vertex_count + index_snapshot->_index_count;
            }
            direct[repeat] = elapsed_ms(begin);
            csv << repeat << ',' << kDrawCount << ',' << control[repeat] << ',' << capture[repeat] << ',' << direct[repeat] << '\n';
        }
        const auto median = [](auto values) { std::sort(values.begin(), values.end()); return values[values.size() / 2u]; };
        std::ofstream(directory / "geometry-capture-cost.json")
            << "{\"completed\":true,\"draw_count\":" << kDrawCount << ",\"repeats\":" << kRepeats
            << ",\"null_geometry_record_clear_p50_ms\":" << median(control) << ",\"captured_geometry_record_clear_p50_ms\":" << median(capture)
            << ",\"direct_capture_release_p50_ms\":" << median(direct) << ",\"checksum\":" << checksum
            << ",\"scope\":\"unsubmitted CPU-only record/clear control and four-stream VB/IB snapshot capture; material=null; no GPU timing or full-pass claim\"}\n";
    }
}
