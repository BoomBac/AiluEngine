#include "Widgets/ResourceLifetimeModel.h"
#include "Render/CoreType.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Editor;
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

    RenderGraphResourceSnapshot Resource(u32 id, const char *name, u64 size, i32 first, i32 last)
    {
        RenderGraphResourceSnapshot resource;
        resource._handle = {id, 1u};
        resource._name = name;
        resource._is_transient = true;
        resource._has_estimated_size = true;
        resource._estimated_size_bytes = size;
        resource._first_use = first;
        resource._last_use = last;
        resource._versions = {{{id, 0u}, -1, -1}, {{id, 1u}, first, last}};
        return resource;
    }

    Ref<RenderGraphDebugSnapshot> Fixture()
    {
        auto graph = MakeRef<RenderGraphDebugSnapshot>();
        // Independent hand calculation: P0=10, P1=10+20=30, P2=20+40=60, P3=40.
        graph->_resources = {Resource(1u, "Depth", 10u, 0, 1), Resource(2u, "Lighting", 20u, 1, 2), Resource(3u, "Export", 40u, 2, 3)};
        graph->_resources[0]._is_texture = true;
        graph->_resources[2]._is_exported = true;
        graph->_resources.push_back(Resource(4u, "Imported", 1000u, 0, 3));
        graph->_resources.back()._is_imported = true;
        // Even a contradictory DTO marking imported+transient may not contribute to transient memory.
        graph->_resources.push_back(Resource(5u, "Unknown", 0u, 1, 2));
        graph->_resources.back()._has_estimated_size = false;
        for (u32 pass = 0u; pass < 4u; ++pass)
        {
            RenderGraphPassSnapshot snapshot;
            snapshot._name = "Pass";
            snapshot._record_index = 20u - pass;
            snapshot._sorted_index = pass;
            graph->_passes.push_back(snapshot);
        }
        RenderGraphPassAccessSnapshot read;
        read._handle = {2u, 0u};
        read._access._usage = EResourceUsage::kReadSRV;
        read._access._mip_level = 2u;
        read._access._all_sub_resources = false;
        read._access_index = 7u;
        graph->_passes[2]._accesses.push_back(read);
        auto write = read;
        write._handle._version = 1u;
        write._access._usage = EResourceUsage::kWriteUAV;
        write._is_output = true;
        graph->_passes[1]._accesses.push_back(write);
        // DTO vector order must not define compiled order.
        std::swap(graph->_passes[0], graph->_passes[3]);
        return graph;
    }

    void HandComputedChecks()
    {
        ResourceLifetimeModel model;
        auto graph = Fixture();
        model.SetSnapshot(graph);
        Require(model.Rows().size() == 5u && model.TransientCount() == 4u, "imported/resource count");
        Require(model.TotalBytes() == 70u && model.UnknownSizeCount() == 1u, "total counts estimated bytes once");
        Require(model.LiveBytes() == Vector<u64>({10u, 30u, 60u, 40u}), "inclusive first/last hand peak");
        Require(model.LiveCounts() == Vector<u32>({1u, 3u, 3u, 1u}), "live counts include unknown-size resources");
        Require(model.LiveUnknownCounts() == Vector<u32>({0u, 1u, 1u, 0u}), "unknown estimates remain explicit");
        Require(model.PeakBytes() == 60u && model.PeakPass() == 2u, "peak pass");
        const auto &accesses = model.Rows()[1]._accesses;
        Require(accesses.size() == 2u && accesses[0]._sorted_index == 1u && accesses[1]._sorted_index == 2u, "access order");
        Require(accesses[1]._pass_record_index == 18u && accesses[1]._access_index == 7u && !accesses[1]._is_output, "access navigation identity");
        Require(accesses[0]._handle._version == 1u && accesses[1]._handle._version == 0u && accesses[1]._access._mip_level == 2u,
            "version/range must survive");
        Require(ResourceLifetimeModel::AccessMode(EResourceUsage::kReadSRV) == 1u, "read marker");
        Require(ResourceLifetimeModel::AccessMode(EResourceUsage::kWriteRTV) == 2u, "write marker");
        Require(ResourceLifetimeModel::AccessMode(EResourceUsage::kReadSRV | EResourceUsage::kWriteUAV) == 3u, "readwrite marker");
        Require(ResourceLifetimeModel::AccessMode(EResourceUsage::kVertexBuffer | EResourceUsage::kAccelStructRead) == 1u, "non-SRV read marker");
        Require(ResourceLifetimeModel::AccessMode(EResourceUsage::kDSV) == 2u, "DSV must match compiler declaration");
        model.SetFilter("dEpTh");
        Require(model.VisibleRows() == Vector<u32>({0u}), "case-insensitive search");
        model.SetFilter({}, 1u);
        Require(model.VisibleRows() == Vector<u32>({0u}), "texture filter");
        model.SetFilter({}, 2u, 1u, 1u);
        Require(model.VisibleRows() == Vector<u32>({1u, 4u}), "buffer group/size sorting");
        model.SetFilter({}, 0u, 2u);
        Require(model.VisibleRows() == Vector<u32>({3u}), "imported group");
        model.SetFilter({}, 0u, 4u);
        Require(model.VisibleRows() == Vector<u32>({2u}), "exported group");
        model.SetFilter({}, 0u, 7u, 0u, 0);
        Require(model.VisibleRows() == Vector<u32>({0u, 3u}), "live at selected pass");
        Require(model.TotalBytes() == 70u && model.PeakBytes() == 60u, "filters must not alter full graph totals");
        const auto *rows = model.Rows().data();
        model.SetSnapshot(graph);
        Require(model.Rows().data() == rows, "same immutable snapshot must not rebuild");
        graph.reset();
        Require(model.Snapshot() && model.Snapshot()->_resources[0]._name == "Depth", "snapshot ownership");
        model.SetSnapshot(nullptr);
        Require(model.Rows().empty() && model.VisibleRows().empty() && model.LiveBytes().empty() && model.TotalBytes() == 0u, "clear graph");
    }

    void VersionAndLifetimeChecks()
    {
        ResourceLifetimeModel model;
        auto graph = Fixture();
        auto duplicate = graph->_resources[0];
        duplicate._handle._version = 2u;
        duplicate._first_use = 1;
        duplicate._last_use = 3;
        graph->_resources.push_back(duplicate);
        model.SetSnapshot(graph);
        Require(model.Rows().size() == 5u && model.TotalBytes() == 70u, "same resource different versions counted once");
        Require(model.Rows()[0]._first_use == 0 && model.Rows()[0]._last_use == 3, "same resource version interval union");
        Require(model.LiveBytes() == Vector<u64>({10u, 30u, 70u, 50u}), "same resource contiguous storage demand");
        auto missing = MakeRef<RenderGraphDebugSnapshot>();
        model.SetSnapshot(missing);
        Require(model.Rows().empty() && model.PeakBytes() == 0u, "uncaptured metadata cannot fabricate resources");
        graph = Fixture();
        graph->_resources[0]._first_use = -1;
        graph->_resources[0]._last_use = -1;
        graph->_resources[1]._last_use = 1000000;
        model.SetSnapshot(graph);
        Require(model.LiveBytes() == Vector<u64>({0u, 0u, 40u, 40u}), "unused/corrupt intervals must not index curve");
    }

    void LargeGraphChecks()
    {
        constexpr u32 kResourceCount = 1000u, kPassCount = 200u;
        auto graph = MakeRef<RenderGraphDebugSnapshot>();
        for (u32 pass = 0u; pass < kPassCount; ++pass)
        {
            RenderGraphPassSnapshot value;
            value._record_index = kPassCount - pass;
            value._sorted_index = pass;
            graph->_passes.push_back(value);
        }
        for (u32 resource = 0u; resource < kResourceCount; ++resource)
        {
            graph->_resources.push_back(Resource(resource + 1u, "Large", 1024u, 0, kPassCount - 1));
            for (u32 pass = 0u; pass < kPassCount; ++pass)
            {
                RenderGraphPassAccessSnapshot access;
                access._handle = {resource + 1u, pass};
                access._access._usage = EResourceUsage::kReadSRV;
                graph->_passes[pass]._accesses.push_back(access);
            }
        }
        ResourceLifetimeModel model;
        const auto start = std::chrono::steady_clock::now();
        model.SetSnapshot(graph);
        const auto end = std::chrono::steady_clock::now();
        Require(model.Rows().size() == kResourceCount && model.LiveBytes().size() == kPassCount, "1000-resource / 200-pass support");
        Require(model.PeakBytes() == kResourceCount * 1024ull && model.LiveCounts()[199] == kResourceCount, "large graph peak");
        Require(model.Rows()[999]._accesses.size() == kPassCount, "all 200000 actual declarations retained");
        for (u32 iteration = 0u; iteration < 100u; ++iteration)
            model.SetFilter({}, iteration % 3u, 7u, iteration % 3u, iteration % kPassCount);
        model.SetFilter({}, 0u, 7u, 2u);
        Require(model.VisibleRows().size() == kResourceCount, "large graph sort/filter");
        std::cout << "resources=" << kResourceCount << " passes=" << kPassCount << " accesses=200000 model_ms="
            << std::chrono::duration<double, std::milli>(end - start).count() << '\n';
    }
}

int main()
{
    try
    {
        HandComputedChecks();
        VersionAndLifetimeChecks();
        LargeGraphChecks();
        std::cout << "ResourceLifetimeModelSmoke PASS checks=" << s_checks << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "ResourceLifetimeModelSmoke FAIL checks=" << s_checks << " " << error.what() << '\n';
        return 1;
    }
}
