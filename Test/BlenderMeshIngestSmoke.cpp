#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Render/Buffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Mesh.h"
#include "Render/ShaderInterop.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    u32 s_checks = 0u;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    template<typename T>
    void Append(std::vector<u8> &packet, const T &values)
    {
        const auto *data = reinterpret_cast<const u8 *>(values.data());
        packet.insert(packet.end(), data, data + values.size() * sizeof(values[0]));
    }

    template<typename T>
    bool SameStream(std::span<const T> a, std::span<const T> b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t index = 0u; index < a.size(); ++index)
            if (!(a[index] == b[index]))
                return false;
        return true;
    }

    void CompareDerived(const Mesh &a, const Mesh &b, bool derived)
    {
        Check(a.HasDerivedData() == derived && b.HasDerivedData() == derived, "derived readiness matches requested mode");
        Check(a.GetTriangleCount() == b.GetTriangleCount(), "triangle count matches existing factory");
        Check(a.SubmeshCount() == b.SubmeshCount(), "submesh count matches existing factory");
        for (u16 submesh = 0u; submesh < a.SubmeshCount(); ++submesh)
        {
            Check(SameStream(a.GetIndices(submesh), b.GetIndices(submesh)), "final index order matches existing factory");
            Check(a.GetBoundBox(submesh + 1u)._min == b.GetBoundBox(submesh + 1u)._min
                  && a.GetBoundBox(submesh + 1u)._max == b.GetBoundBox(submesh + 1u)._max, "submesh bounds match");
            if (derived)
                Check(a.GetBVHNodeStart(submesh) == b.GetBVHNodeStart(submesh)
                      && a.GetBVHNodeCount(submesh) == b.GetBVHNodeCount(submesh), "submesh BVH ranges match");
        }
        if (!derived)
            return;
        const auto triangles_a = a.GetTriangleData(), triangles_b = b.GetTriangleData();
        Check(triangles_a.size() == triangles_b.size(), "triangle data count matches");
        for (size_t index = 0u; index < triangles_a.size(); ++index)
        {
            const auto &x = triangles_a[index], &y = triangles_b[index];
            Check(x.v0 == y.v0 && x.v1 == y.v1 && x.v2 == y.v2 && x.n0 == y.n0 && x.n1 == y.n1 && x.n2 == y.n2
                  && x.uv0 == y.uv0 && x.uv1 == y.uv1 && x.uv2 == y.uv2, "triangle data matches");
        }
        const auto nodes_a = a.GetBVHNodes(), nodes_b = b.GetBVHNodes();
        Check(nodes_a.size() == nodes_b.size(), "BVH node count matches");
        for (size_t index = 0u; index < nodes_a.size(); ++index)
            Check(nodes_a[index]._aabb._min == nodes_b[index]._aabb._min && nodes_a[index]._aabb._max == nodes_b[index]._aabb._max
                  && nodes_a[index]._child_index_or_first == nodes_b[index]._child_index_or_first
                  && nodes_a[index]._count_or_flag == nodes_b[index]._count_or_flag, "BVH node matches");
    }

    void CompareGpuBacking(const Mesh &mesh)
    {
        const auto &vb = mesh.GetVertexBuffer();
        Check(vb && vb->IsReady() && vb->AllocationOwnerId() == mesh.ID(), "vertex buffer is ready and owned by mesh");
        const auto compare = [&](u8 stream, const auto values)
        {
            Check(vb->GetStream(stream) && std::memcmp(vb->GetStream(stream), values.data(), values.size_bytes()) == 0,
                  "vertex buffer backing matches mesh after source release");
        };
        // UploadGpuResources assigns position, normal, UV, tangent streams in that order.
        compare(0u, mesh.GetVertices());
        compare(1u, mesh.GetNormals());
        compare(2u, mesh.GetUVs());
        compare(3u, mesh.GetTangents());
        for (u16 submesh = 0u; submesh < mesh.SubmeshCount(); ++submesh)
        {
            const auto indices = mesh.GetIndices(submesh);
            if (indices.empty())
                continue;
            const auto &ib = mesh.GetIndexBuffer(submesh);
            Check(ib && ib->IsReady() && ib->AllocationOwnerId() == mesh.ID(), "index buffer is ready and owned by mesh");
            Check(ib->GetCount() == indices.size() && ib->GetData()
                  && std::memcmp(ib->GetData(), indices.data(), indices.size_bytes()) == 0, "index buffer backing matches final mesh");
        }
    }

    void RunFixture(bool derived)
    {
        const std::array<f32, 18> p{0,0,0, 2,0,0, 0,2,0, 3,0,1, 4,2,1, 2,3,2};
        const std::array<f32, 18> n{0,0,1, 0,0,1, 0,0,1, 0,1,0, 0,1,0, 0,1,0};
        const std::array<f32, 24> t{1,0,0,1, 1,0,0,-1, 1,0,0,1, 0,0,1,1, 0,0,1,-1, 0,0,1,1};
        const std::array<f32, 12> uv{0,0, 1,0, 0,1, 0.25f,0, 1,0.5f, 0,1};
        const std::array<u32, 18> indices{3,4,5, 0,1,2, 2,1,3, 1,4,3, 0,2,5, 0,5,3};
        const AABB bounds(Vector3f(0,0,0), Vector3f(4,3,2));
        HeapVector<Vector3f, EMemoryTag::kResource> positions, normals;
        HeapVector<Vector4f, EMemoryTag::kResource> tangents;
        HeapVector<Vector2f, EMemoryTag::kResource> uvs;
        for (size_t index = 0u; index < 6u; ++index)
        {
            positions.emplace_back(p[index * 3u], p[index * 3u + 1u], p[index * 3u + 2u]);
            normals.emplace_back(n[index * 3u], n[index * 3u + 1u], n[index * 3u + 2u]);
            tangents.emplace_back(t[index * 4u], t[index * 4u + 1u], t[index * 4u + 2u], t[index * 4u + 3u]);
            uvs.emplace_back(uv[index * 2u], uv[index * 2u + 1u]);
        }
        HeapVector<HeapVector<u32, EMemoryTag::kResource>, EMemoryTag::kResource> submeshes;
        submeshes.emplace_back(indices.begin(), indices.end());
        submeshes.emplace_back();
        const auto reference = Mesh::CreateFromData("Reference", std::move(positions), std::move(normals), std::move(tangents),
                                                     std::move(uvs), std::move(submeshes), bounds, derived);
        Ref<Mesh> actual;
        {
            // Offset the packet by one byte to exercise unaligned wire data.
            std::vector<u8> packet(1u, 0u);
            Append(packet, p);
            Append(packet, n);
            Append(packet, t);
            Append(packet, uv);
            Append(packet, indices);
            size_t offset = 1u;
            const auto take = [&](size_t bytes)
            {
                const std::span<const u8> result(packet.data() + offset, bytes);
                offset += bytes;
                return result;
            };
            const auto ps = take(sizeof(p)), ns = take(sizeof(n)), ts = take(sizeof(t)), us = take(sizeof(uv)), ix = take(sizeof(indices));
            const std::array<std::span<const u8>, 2> ranges{ix, std::span<const u8>{}};
            Check(!Mesh::CreateFromStreams("BadPositions", ps.first(ps.size() - 1u), ns, ts, us, ranges, bounds, derived),
                  "partial float stream rejected");
            Check(!Mesh::CreateFromStreams("BadNormals", ps, ns.first(ns.size() - 12u), ts, us, ranges, bounds, derived),
                  "mismatched attribute count rejected");
            const std::array<std::span<const u8>, 2> bad_ranges{ix.first(ix.size() - 1u), std::span<const u8>{}};
            Check(!Mesh::CreateFromStreams("BadIndices", ps, ns, ts, us, bad_ranges, bounds, derived), "partial index triangle rejected");
            const u32 invalid_index = 6u;
            std::memcpy(packet.data() + packet.size() - sizeof(u32), &invalid_index, sizeof(invalid_index));
            Check(!Mesh::CreateFromStreams("OutOfRange", ps, ns, ts, us, ranges, bounds, derived), "out of range index rejected");
            const u32 valid_index = indices.back();
            std::memcpy(packet.data() + packet.size() - sizeof(u32), &valid_index, sizeof(valid_index));
            actual = Mesh::CreateFromStreams("Streams", ps, ns, ts, us, ranges, bounds, derived);
            Check(static_cast<bool>(actual), "valid streams accepted");
            std::fill(packet.begin(), packet.end(), 0xCDu);
        }
        Check(SameStream(actual->GetVertices(), reference->GetVertices()) && SameStream(actual->GetNormals(), reference->GetNormals())
              && SameStream(actual->GetTangents(), reference->GetTangents()) && SameStream(actual->GetUVs(), reference->GetUVs()),
              "owned attributes survive packet destruction and match existing factory");
        CompareDerived(*actual, *reference, derived);
        auto &graphics = GraphicsContext::Get();
        graphics.EndFrame();
        graphics.WaitForGpu();
        CompareGpuBacking(*actual);
        CompareGpuBacking(*reference);
        if (!derived)
        {
            const auto vertex_buffer = actual->GetVertexBuffer();
            const auto index_buffer = actual->GetIndexBuffer(0u);
            const auto mesh_revision = actual->GeometryRevision();
            Check(vertex_buffer && index_buffer, "initial buffers exist before lazy derived build");
            const auto index_revision = index_buffer->UploadRevision();
            actual->BuildDerivedData();
            reference->BuildDerivedData();
            Check(actual->GeometryRevision() == mesh_revision + 1u, "lazy derived build advances mesh revision once");
            Check(actual->GetVertexBuffer() == vertex_buffer && actual->GetIndexBuffer(0u) == index_buffer,
                  "lazy derived build retains buffer wrappers");
            graphics.EndFrame();
            graphics.WaitForGpu();
            Check(index_buffer->UploadRevision() > index_revision && index_buffer->IsReady(), "reordered index buffer is uploaded and ready");
            CompareDerived(*actual, *reference, true);
            CompareGpuBacking(*actual);
            CompareGpuBacking(*reference);
        }
    }
}

int main(int argc, char **argv)
{
    if (argc != 3 || std::string_view(argv[1]) != "--out")
        return 2;
    const auto out_dir = std::filesystem::absolute(argv[2]).lexically_normal();
    if (!out_dir.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || std::filesystem::exists(out_dir))
        return 2;
    std::filesystem::create_directories(out_dir / "runtime");
    std::filesystem::current_path(out_dir / "runtime");
    Application::SetAppCachePath((out_dir / "runtime/Cache").wstring());
    LogMgr::Init();
    ApplicationInitContext init;
    init._require_project = false;
    init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
    init._enable_audio = false;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320u;
    desc._window_height = desc._gameview_height = 200u;
    int result = 0;
    {
        Application app;
        if (app.Initialize(desc, init) != 0)
            result = 1;
        else
        {
            app.SetMultiThreadRendering(false);
            try
            {
                RunFixture(false);
                RunFixture(true);
            }
            catch (const std::exception &error)
            {
                std::cerr << error.what() << '\n';
                result = 1;
            }
            GraphicsContext::Get().WaitForGpu();
            app.Finalize();
        }
    }
    LogMgr::Shutdown();
    std::ofstream report(out_dir / "result.txt");
    report << "checks=" << s_checks << " result=" << (result == 0 ? "PASS" : "FAIL") << '\n';
    std::cout << "BlenderMeshIngestSmoke checks=" << s_checks << " result=" << result << '\n';
    return result;
}
