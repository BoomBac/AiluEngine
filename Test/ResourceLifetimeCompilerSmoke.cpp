#include "Render/RenderGraph/RenderGraph.h"
#include "Framework/Common/Log.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::Render::RDG;

namespace
{
    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    BufferDesc Buffer(u32 size)
    {
        BufferDesc desc;
        desc._size = size;
        desc._target = EGPUBufferTarget::kStructured;
        desc._element_size = 4u;
        desc._element_num = size / 4u;
        return desc;
    }

    const RenderGraphResourceSnapshot &Find(const Vector<RenderGraphResourceSnapshot> &resources, RGHandle handle)
    {
        const auto found = std::find_if(resources.begin(), resources.end(), [handle](const auto &resource)
        {
            return resource._handle._id == handle._id;
        });
        Require(found != resources.end(), "Compiled resource ID must be present");
        return *found;
    }

    void TestIntervals()
    {
        GPUBuffer external(RHI::BufferDesc{256u, RHI::EBufferUsage::kShaderResource, RHI::EMemoryUsage::kGpuOnly});
        RenderGraph graph;
        auto first = graph.CreateResource(Buffer(64u), "A versioned");
        auto write_only = graph.CreateResource(Buffer(32u), "B write only");
        auto bridge = graph.CreateResource(Buffer(16u), "C bridge");
        const auto imported = graph.Import(&external);
        Require(graph.Import(&external) == imported, "Repeated physical import must retain the same graph ID");
        Require(graph.Export(imported) == &external, "Imported export remains a borrowed wrapper");
        Require(graph.GetCompiledResourceSnapshots().empty(), "Uncompiled graph must not publish stale lifetimes");
        graph.AddPass("Produce", {}, [&](RenderGraphBuilder &builder)
        {
            first = builder.Write(first, EResourceUsage::kWriteUAV);
            write_only = builder.Write(write_only, EResourceUsage::kWriteUAV);
        }, {});
        graph.AddPass("Consume", {}, [&](RenderGraphBuilder &builder)
        {
            builder.Read(first);
            bridge = builder.Write(bridge, EResourceUsage::kWriteUAV);
        }, {});
        graph.AddPass("Rewrite", {}, [&](RenderGraphBuilder &builder)
        {
            builder.Read(bridge);
            builder.Read(imported);
            first = builder.WriteAfter(first, EResourceUsage::kWriteUAV);
        }, {});
        Require(graph.Compile(), "Small lifetime fixture must compile");
        auto resources = graph.GetCompiledResourceSnapshots();
        Require(resources.size() == 4u, "Versions and repeated imports must not add resource rows");
        const auto &a = Find(resources, first);
        Require(a._first_use == 0 && a._last_use == 2, "Merged resource interval includes every logical version");
        Require(a._versions.size() == 3u && a._versions[0]._first_use == -1, "Unused version zero is retained without a fabricated interval");
        Require(a._versions[1]._first_use == 0 && a._versions[1]._last_use == 1, "Version one endpoints match producer and consumer");
        Require(a._versions[2]._first_use == 2 && a._versions[2]._last_use == 2, "Write-only latest version has both endpoints");
        const auto &b = Find(resources, write_only);
        Require(b._first_use == 0 && b._last_use == 0, "Write-only resource occupies its write pass");
        const auto &c = Find(resources, bridge);
        Require(c._first_use == 1 && c._last_use == 2, "Bridge interval matches the ordered compiled schedule");
        const auto &input = Find(resources, imported);
        Require(input._first_use == 2 && input._last_use == 2, "Imported read-only resource has both endpoints");
        Require(input._is_imported && !input._is_transient && input._is_exported, "Import and export classification keeps external ownership");
        u64 total = 0u, peak = 0u;
        for (const auto &resource : resources)
            if (resource._is_transient && !resource._is_imported)
                total += resource._estimated_size_bytes;
        for (i32 pass = 0; pass < 3; ++pass)
        {
            u64 live = 0u;
            for (const auto &resource : resources)
                if (resource._is_transient && !resource._is_imported && resource._first_use <= pass && pass <= resource._last_use)
                    live += resource._estimated_size_bytes;
            peak = std::max(peak, live);
        }
        Require(total == 112u && peak == 96u, "Hand-computed transient demand excludes imported bytes and duplicate versions");
        graph.AddPass("Read latest", {}, [&](RenderGraphBuilder &builder) { builder.Read(first); }, {});
        Require(graph.GetCompiledResourceSnapshots().empty(), "Declaration invalidates the previous compilation snapshot query");
        Require(graph.Compile() && Find(graph.GetCompiledResourceSnapshots(), first)._last_use == 3, "Recompile updates the final endpoint");
        graph.EndFrame();
        Require(graph.GetCompiledResourceSnapshots().empty(), "EndFrame clears compilation validity");
        Require(Find(resources, first)._versions[2]._last_use == 2, "Owned snapshot survives graph mutation and EndFrame");
    }

    void TestTextureFootprints()
    {
        RenderGraph graph;
        TextureDesc compressed;
        compressed._width = 8u;
        compressed._height = 4u;
        compressed._format = EALGFormat::kALGFormatBC1_UNORM;
        compressed._dimension = ETextureDimension::kTex2DArray;
        compressed._array_size = 3u;
        compressed._mip_num = 4u;
        const auto bc = graph.CreateResource(compressed, "BC array");
        auto volume_desc = compressed;
        volume_desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        volume_desc._dimension = ETextureDimension::kTex3D;
        volume_desc._depth = 4u;
        volume_desc._array_size = 0u;
        const auto volume = graph.CreateResource(volume_desc, "Volume");
        Require(graph.Compile(), "Descriptor-only graph must compile");
        const auto resources = graph.GetCompiledResourceSnapshots();
        Require(Find(resources, bc)._has_estimated_size && Find(resources, bc)._estimated_size_bytes == 120u,
            "BC estimation uses whole blocks at every mip and counts array layers");
        Require(Find(resources, volume)._estimated_size_bytes == 588u, "3D estimation shrinks W at every mip");
        Require(Find(resources, volume)._first_use == -1 && Find(resources, volume)._last_use == -1, "Unused resource has no live interval");
        graph.EndFrame();
    }

    void TestScale()
    {
        RenderGraph graph;
        Vector<RGHandle> handles;
        handles.reserve(1000u);
        for (u32 resource = 0u; resource < 1000u; ++resource)
            handles.push_back(graph.CreateResource(Buffer(64u), std::format("Resource {}", resource)));
        for (u32 pass = 0u; pass < 200u; ++pass)
            graph.AddPass(std::format("Pass {}", pass), {}, [&, pass](RenderGraphBuilder &builder)
            {
                if (pass != 0u)
                    for (u32 resource = (pass - 1u) * 5u; resource < pass * 5u; ++resource)
                        builder.Read(handles[resource]);
                for (u32 resource = pass * 5u; resource < (pass + 1u) * 5u; ++resource)
                    handles[resource] = builder.Write(handles[resource], EResourceUsage::kWriteUAV);
            }, {});
        Require(graph.Compile(), "1000-resource 200-pass fixture must compile");
        const auto resources = graph.GetCompiledResourceSnapshots();
        Require(resources.size() == 1000u && graph.GetCompileStats()._compiled_pass_count == 200u, "Large fixture retains every resource and pass");
        for (u32 resource = 0u; resource < handles.size(); ++resource)
        {
            const auto &snapshot = Find(resources, handles[resource]);
            const auto first = static_cast<i32>(resource / 5u);
            Require(snapshot._first_use == first && snapshot._last_use == std::min(first + 1, 199), "Large fixture endpoints match its dependency chain");
        }
        graph.EndFrame();
    }
}

int main()
{
    LogMgr::Init();
    try
    {
        TestIntervals();
        TestTextureFootprints();
        TestScale();
        std::cout << "PASS ResourceLifetimeCompilerSmoke: " << s_checks << " checks\n";
        LogMgr::Shutdown();
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL ResourceLifetimeCompilerSmoke: " << error.what() << '\n';
        LogMgr::Shutdown();
        return 1;
    }
}
