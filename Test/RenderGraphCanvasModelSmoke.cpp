#include "Widgets/RenderGraphCanvasModel.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <tuple>

using namespace Ailu;
using namespace Ailu::Editor;
using namespace Ailu::Render::RDG;

namespace
{
    u32 s_check_count = 0u;
    void Require(bool condition, const char *message)
    {
        ++s_check_count;
        if (!condition)
            throw std::runtime_error(message);
    }

    RenderGraphAccessSnapshot ReadAccess()
    {
        RenderGraphAccessSnapshot access;
        access._usage = static_cast<Render::EResourceUsage>(1u);
        access._mip_level = 2u;
        access._mip_count = 1u;
        access._array_slice = 3u;
        access._all_sub_resources = false;
        return access;
    }

    RenderGraphPassSnapshot Pass(u32 record_index, u32 sorted_index, EPassType type)
    {
        RenderGraphPassSnapshot pass;
        pass._record_index = record_index;
        pass._sorted_index = sorted_index;
        pass._type = type;
        pass._name = "RepeatedPass";
        return pass;
    }

    void Access(RenderGraphPassSnapshot &pass, RGHandle handle, bool output, bool texture = true, bool imported = false)
    {
        RenderGraphPassAccessSnapshot access;
        access._handle = handle;
        access._resource_name = "RepeatedResource";
        access._is_output = output;
        access._is_texture = texture;
        access._is_imported = imported;
        access._has_producer = !imported;
        access._access = ReadAccess();
        for (const auto &previous : pass._accesses)
            access._access_index += previous._is_output == output ? 1u : 0u;
        pass._accesses.push_back(access);
    }

    Ref<RenderGraphDebugSnapshot> Fixture(u64 execution = 101u, u64 view = 11u)
    {
        auto graph = MakeRef<RenderGraphDebugSnapshot>();
        graph->_execution_id = execution;
        graph->_view_id = view;
        auto a = Pass(17u, 0u, EPassType::kGraphics);
        auto b = Pass(8u, 1u, EPassType::kCompute);
        auto c = Pass(25u, 2u, EPassType::kCopy);
        auto d = Pass(3u, 3u, EPassType::kRayTracing);
        auto internal = Pass(99u, 4u, EPassType::kAsyncCompute);
        internal._is_debugger_internal = true;
        Access(a, {1u, 1u}, true);
        Access(a, {2u, 1u}, true);
        Access(a, {5u, 1u}, true, false);
        Access(a, {8u, 1u}, true);
        Access(b, {3u, 1u}, true, false);
        Access(b, {90u, 0u}, false, true, true);
        Access(c, {1u, 1u}, false);
        Access(c, {3u, 1u}, false, false);
        Access(c, {5u, 1u}, false, false);
        Access(c, {4u, 1u}, true);
        Access(d, {1u, 1u}, false);
        Access(d, {2u, 1u}, false);
        Access(d, {4u, 1u}, false);
        Access(d, {6u, 1u}, true);
        Access(d, {8u, 2u}, true);
        Access(internal, {6u, 1u}, false);
        Access(internal, {7u, 1u}, true);
        // Deliberately shuffled DTO vector order; identities and compiled ordering are authoritative.
        graph->_passes = {d, b, internal, a, c};
        const auto edge = [&](u32 producer, u32 consumer, RGHandle handle, bool ordering = false)
        {
            RenderGraphDependencySnapshot dependency;
            dependency._producer_record_index = producer;
            dependency._consumer_record_index = consumer;
            dependency._handle = handle;
            dependency._access = ordering ? RenderGraphAccessSnapshot{} : ReadAccess();
            dependency._is_ordering_only = ordering;
            graph->_dependencies.push_back(dependency);
        };
        edge(17u, 25u, {1u, 1u});
        edge(17u, 3u, {1u, 1u});
        edge(17u, 3u, {2u, 1u});
        edge(8u, 25u, {3u, 1u});
        edge(17u, 25u, {5u, 1u});
        edge(25u, 3u, {4u, 1u});
        edge(17u, 3u, {8u, 1u}, true);
        edge(3u, 99u, {6u, 1u});
        return graph;
    }

    const RenderGraphCanvasNode &Node(const RenderGraphCanvasModel &model, u32 record_index)
    {
        const auto found = std::find_if(model.Nodes().begin(), model.Nodes().end(), [record_index](const auto &node)
        {
            return node._pass_record_index == record_index;
        });
        Require(found != model.Nodes().end(), "Expected pass identity absent");
        return *found;
    }

    void FixtureChecks()
    {
        auto graph = Fixture();
        RenderGraphCanvasModel model;
        Require(model.SetSnapshot(graph), "Controlled DAG rejected");
        Require(model.Nodes().size() == 5u && model.Edges().size() == 8u, "DTO node/edge count not preserved");
        Require(model.Snapshot() == graph && model.Error().empty(), "Immutable snapshot ownership lost");
        Require(Node(model, 17u)._layer == 0u && Node(model, 8u)._layer == 0u, "Roots not in layer zero");
        Require(Node(model, 25u)._layer == 1u && Node(model, 3u)._layer == 2u && Node(model, 99u)._layer == 3u, "Longest-path layers wrong");
        Require(Node(model, 17u)._row == 0u && Node(model, 8u)._row == 1u, "Layer rows ignore compiled sorted order");
        Require(Node(model, 8u)._imported_input_count == 1u, "Imported boundary input absent");
        Require(Node(model, 3u)._final_output_count == 1u && Node(model, 99u)._final_output_count == 1u, "Final version classification wrong");
        Require(Node(model, 17u)._output_count == 4u && Node(model, 25u)._input_count == 3u, "Access counts wrong");
        Require(!Node(model, 99u)._visible && !model.Edges().back()._visible, "Debugger pass leaked into default DAG");
        const std::tuple<u32, u32, u32, u32, bool> expected[] = {
            {17u, 25u, 1u, 1u, false}, {17u, 3u, 1u, 1u, false}, {17u, 3u, 2u, 1u, false}, {8u, 25u, 3u, 1u, false},
            {17u, 25u, 5u, 1u, false}, {25u, 3u, 4u, 1u, false}, {17u, 3u, 8u, 1u, true}, {3u, 99u, 6u, 1u, false}};
        for (u32 index = 0u; index < model.Edges().size(); ++index)
        {
            const auto &edge = model.Edges()[index];
            const auto &dependency = graph->_dependencies[edge._snapshot_index];
            const auto actual = std::tuple{model.Nodes()[edge._producer_node]._pass_record_index, model.Nodes()[edge._consumer_node]._pass_record_index,
                dependency._handle._id, dependency._handle._version, dependency._is_ordering_only};
            Require(actual == expected[index], "Independent resource-version edge oracle mismatch");
            const auto &producer_access = graph->_passes[model.Nodes()[edge._producer_node]._snapshot_index]._accesses[edge._producer_access_index];
            Require(producer_access._is_output && producer_access._handle == dependency._handle, "Producer selection offset incorrect");
            if (dependency._is_ordering_only)
                Require(edge._consumer_access_index == ~0u, "Ordering-only edge fabricated a consumer read");
            else
            {
                const auto &consumer_access = graph->_passes[model.Nodes()[edge._consumer_node]._snapshot_index]._accesses[edge._consumer_access_index];
                Require(!consumer_access._is_output && consumer_access._handle == dependency._handle, "Consumer selection offset incorrect");
            }
            Require(edge._start_x < edge._end_x && std::isfinite(edge._start_y), "Edge geometry invalid");
        }
        Require(model.Edges()[0]._start_y != model.Edges()[4]._start_y, "Parallel links overlap completely");
        const auto revision = model.Revision();
        const auto width = model.BoundsWidth(), height = model.BoundsHeight();
        Require(model.SetSnapshot(graph) && model.Revision() == revision, "Identical snapshot unnecessarily rebuilt");
        model.SetFilter("REPEATEDPASS", "REPEATEDRESOURCE", 1u << static_cast<u32>(EPassType::kCompute));
        Require(Node(model, 8u)._matches && !Node(model, 17u)._matches && Node(model, 17u)._visible, "Case-insensitive type filter/context wrong");
        model.SetFilter("absent", "");
        Require(std::none_of(model.Nodes().begin(), model.Nodes().end(), [](const auto &node) { return node._matches; }), "Absent query matched");
        Require(model.Nodes().size() == 5u && model.Edges().size() == 8u, "Filter mutated DTO topology");
        model.SetFilter("", "absent");
        Require(std::none_of(model.Edges().begin(), model.Edges().end(), [](const auto &edge) { return edge._matches; }), "Absent resource matched edge");
        model.SetFilter("", "", ~0u, true);
        Require(Node(model, 99u)._visible && model.Edges().back()._visible, "Explicit internal pass visibility failed");
        Require(model.BoundsWidth() == width && model.BoundsHeight() == height, "Filter changed deterministic layout");
        auto reordered = MakeRef<RenderGraphDebugSnapshot>(*graph);
        std::reverse(reordered->_passes.begin(), reordered->_passes.end());
        Require(model.SetSnapshot(reordered), "Shuffled DTO rejected");
        Require(Node(model, 8u)._row == 1u && Node(model, 3u)._x == 744.0f, "Shuffling DTO changed layout");
        auto other_execution = Fixture(102u, 11u);
        Require(model.SetSnapshot(other_execution) && model.Snapshot()->_execution_id == 102u, "Same-view second execution stale");
        auto other_view = Fixture(201u, 22u);
        Require(model.SetSnapshot(other_view) && model.Snapshot()->_view_id == 22u, "Multi-view switch stale");
        graph.reset();
        Require(model.Snapshot()->_passes.size() == 5u, "Snapshot lifetime depends on former caller");
    }

    template<typename TMutation>
    void Invalid(TMutation mutate, const char *message)
    {
        auto graph = Fixture();
        mutate(*graph);
        RenderGraphCanvasModel model;
        Require(!model.SetSnapshot(graph), message);
        Require(!model.Error().empty() && model.Nodes().empty() && model.Edges().empty(), "Invalid graph exposed partial DAG");
        Require(model.BoundsWidth() == 0.0f && model.BoundsHeight() == 0.0f, "Invalid graph retained bounds");
        Require(model.SetSnapshot(Fixture()) && model.Error().empty(), "Valid capture could not recover after invalid graph");
    }

    void InvalidChecks()
    {
        Invalid([](auto &graph) { graph._passes[1]._record_index = graph._passes[0]._record_index; }, "Duplicate record accepted");
        Invalid([](auto &graph) { graph._passes[1]._sorted_index = graph._passes[0]._sorted_index; }, "Duplicate compiled order accepted");
        Invalid([](auto &graph) { graph._dependencies[0]._producer_record_index = 777u; }, "Missing producer accepted");
        Invalid([](auto &graph) { graph._dependencies[0]._consumer_record_index = 777u; }, "Missing consumer accepted");
        Invalid([](auto &graph) { graph._dependencies[0]._handle._version = 90u; }, "Wrong resource version accepted");
        Invalid([](auto &graph) { graph._dependencies[0]._access._usage = static_cast<Render::EResourceUsage>(999u); }, "Wrong usage accepted");
        Invalid([](auto &graph) { ++graph._dependencies[0]._access._array_slice; }, "Wrong subresource accepted");
        Invalid([](auto &graph) { graph._passes[0]._accesses.back()._handle._version = 1u; }, "Invalid WriteAfter accepted");
        Invalid([](auto &graph) { Access(graph._passes[0], {8u, 1u}, false); }, "Ordering edge with a GPU read accepted");
        Invalid([](auto &graph) { Access(graph._passes[1], {1u, 1u}, true); }, "Multiple producers for one version accepted");
        Invalid([](auto &graph) { graph._passes[3]._accesses.push_back(graph._passes[3]._accesses.front()); }, "Duplicate access slot accepted");
        Invalid([](auto &graph) { graph._passes[3]._accesses.front()._handle._id = 0u; }, "Invalid access handle accepted");
        Invalid([](auto &graph) { std::swap(graph._passes[3]._sorted_index, graph._passes[4]._sorted_index); }, "Non-topological compiled order accepted");
        Invalid([](auto &graph)
        {
            Access(graph._passes[3], {6u, 1u}, false);
            graph._dependencies.push_back({3u, 17u, {6u, 1u}, ReadAccess(), false});
        }, "Cycle accepted");
        RenderGraphCanvasModel model;
        auto empty = MakeRef<RenderGraphDebugSnapshot>();
        Require(model.SetSnapshot(empty) && model.Nodes().empty() && model.Error().empty(), "Empty DAG rejected");
        empty = MakeRef<RenderGraphDebugSnapshot>();
        empty->_execution_status = "CompileFailed";
        Require(model.SetSnapshot(empty) && model.Snapshot()->_execution_status == "CompileFailed", "Failure status lost");
        Require(model.SetSnapshot(nullptr) && !model.Snapshot() && model.Nodes().empty(), "Null capture reset failed");
    }

    void ParallelGraphChecks()
    {
        constexpr u32 kEdgeCount = 64u;
        auto graph = MakeRef<RenderGraphDebugSnapshot>();
        auto producer = Pass(19u, 0u, EPassType::kCompute);
        auto consumer = Pass(31u, 1u, EPassType::kGraphics);
        for (u32 index = 0u; index < kEdgeCount; ++index)
        {
            const RGHandle handle{index + 1u, 1u};
            Access(producer, handle, true);
            Access(consumer, handle, false);
            graph->_dependencies.push_back({19u, 31u, handle, ReadAccess(), false});
        }
        graph->_passes = {producer, consumer};
        RenderGraphCanvasModel model;
        Require(model.SetSnapshot(graph), "Many-parallel-edge fixture rejected");
        Require(model.Edges().size() == kEdgeCount, "Parallel edges lost");
        const auto &from = model.Nodes().front(), &to = model.Nodes().back();
        f32 previous_start = -1.0f;
        for (const auto &edge : model.Edges())
        {
            Require(edge._start_y > from._y && edge._start_y < from._y + from._height, "Parallel producer endpoint detached from node");
            Require(edge._end_y > to._y && edge._end_y < to._y + to._height, "Parallel consumer endpoint detached from node");
            Require(edge._start_y > previous_start, "Parallel endpoints overlap");
            Require(edge._start_y >= 0.0f && edge._end_y <= model.BoundsHeight(), "Parallel geometry escaped graph bounds");
            previous_start = edge._start_y;
        }
    }

    void RepeatedReadChecks()
    {
        constexpr u32 kReadCount = 4096u;
        auto graph = MakeRef<RenderGraphDebugSnapshot>();
        auto producer = Pass(19u, 0u, EPassType::kCompute);
        auto consumer = Pass(31u, 1u, EPassType::kGraphics);
        Access(producer, {7u, 2u}, true);
        for (u32 index = 0u; index < kReadCount; ++index)
        {
            Access(consumer, {7u, 2u}, false);
            graph->_dependencies.push_back({19u, 31u, {7u, 2u}, ReadAccess(), false});
        }
        graph->_passes = {producer, consumer};
        RenderGraphCanvasModel model;
        const auto start = std::chrono::steady_clock::now();
        Require(model.SetSnapshot(graph), "Identical repeated reads rejected");
        const auto finish = std::chrono::steady_clock::now();
        Require(model.Edges().size() == kReadCount, "Repeated-read edges merged");
        for (u32 index = 0u; index < kReadCount; ++index)
            Require(model.Edges()[index]._consumer_access_index == index, "Identical reads did not map by declared occurrence");
        std::cout << "repeated_reads=" << kReadCount << " layout_ms="
            << std::chrono::duration<double, std::milli>(finish - start).count() << '\n';
        graph = MakeRef<RenderGraphDebugSnapshot>(*graph);
        graph->_dependencies.push_back(graph->_dependencies.front());
        Require(!model.SetSnapshot(graph), "Excess identical dependency reused a consumer input");
    }

    void LargeGraphChecks()
    {
        constexpr u32 kPassCount = 4096u;
        auto graph = MakeRef<RenderGraphDebugSnapshot>();
        graph->_passes.reserve(kPassCount);
        graph->_dependencies.reserve(kPassCount - 1u);
        for (u32 index = 0u; index < kPassCount; ++index)
        {
            auto pass = Pass(index * 3u + 1u, index, EPassType::kCompute);
            Access(pass, {index + 1u, 1u}, true, index % 2u == 0u);
            if (index != 0u)
            {
                Access(pass, {index, 1u}, false, index % 2u != 0u);
                graph->_dependencies.push_back({(index - 1u) * 3u + 1u, index * 3u + 1u, {index, 1u}, ReadAccess(), false});
            }
            graph->_passes.push_back(std::move(pass));
        }
        RenderGraphCanvasModel model;
        const auto start = std::chrono::steady_clock::now();
        Require(model.SetSnapshot(graph), "Large graph rejected");
        const auto built = std::chrono::steady_clock::now();
        Require(model.Nodes().size() == kPassCount && model.Edges().size() == kPassCount - 1u, "Large graph truncated");
        Require(model.Nodes().back()._layer == kPassCount - 1u && std::isfinite(model.BoundsWidth()), "Large graph layers wrong");
        for (u32 index = 0u; index < 40u; ++index)
            model.SetFilter("RepeatedPass", index % 2u == 0u ? "RepeatedResource" : "absent");
        const auto filtered = std::chrono::steady_clock::now();
        std::cout << "large_graph_passes=" << kPassCount << " edges=" << model.Edges().size()
            << " layout_ms=" << std::chrono::duration<double, std::milli>(built - start).count()
            << " forty_filters_ms=" << std::chrono::duration<double, std::milli>(filtered - built).count() << '\n';
        // Wide independent graph exercises row packing separately from a deep chain.
        auto wide = MakeRef<RenderGraphDebugSnapshot>(*graph);
        wide->_dependencies.clear();
        Require(model.SetSnapshot(wide), "Wide graph rejected");
        Require(model.Nodes().back()._row == kPassCount - 1u && model.BoundsHeight() > 100000.0f, "Wide graph rows overlap");
    }
}

int main()
{
    try
    {
        FixtureChecks();
        InvalidChecks();
        ParallelGraphChecks();
        RepeatedReadChecks();
        LargeGraphChecks();
        std::cout << "RenderGraphCanvasModelSmoke PASS checks=" << s_check_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "RenderGraphCanvasModelSmoke FAIL check=" << s_check_count << " " << error.what() << '\n';
        return 1;
    }
}
