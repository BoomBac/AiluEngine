#include "Dock/GraphicsAnalyzerLayoutMigration.h"
#include <iostream>

using namespace Ailu;
using namespace Ailu::Editor;

namespace
{
    u32 s_checks = 0, s_failures = 0;
    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << message << '\n';
        }
    }
    DockNodeData Node(u32 id, u32 parent, u32 type, String name = {})
    {
        DockNodeData node{};
        node._id = id;
        node._parent_id = parent;
        node._type = type;
        node._type_id = std::move(name);
        node._position = {17.0f, 23.0f};
        node._size = {431.0f, 271.0f};
        return node;
    }
    bool HasType(const DockNodeDataArray &layout, StringView type)
    {
        return std::any_of(layout._node_data.begin(), layout._node_data.end(), [&](const auto &node) { return node._type_id == type; });
    }
    void Validate(DockNodeDataArray &layout)
    {
        for (const auto &node : layout._node_data)
        {
            Check(std::count_if(layout._node_data.begin(), layout._node_data.end(), [&](const auto &other) { return other._id == node._id; }) == 1,
                  "duplicate node id");
            Check(node._parent_id == UINT32_MAX || std::any_of(layout._node_data.begin(), layout._node_data.end(),
                  [&](const auto &other) { return other._id == node._parent_id; }), "dangling parent");
            if (node._type == 0)
                Check(std::count_if(layout._node_data.begin(), layout._node_data.end(),
                                    [&](const auto &other) { return other._parent_id == node._id; }) == 2, "incomplete split");
        }
        Check(!HasType(layout, "Ailu::Editor::Texture3DView"), "legacy leaf survived");
        Check(!MigrateGraphicsAnalyzerLayout(layout), "migration must be idempotent");
    }
}

int main()
{
    constexpr auto kLegacy = "Ailu::Editor::Texture3DView";
    constexpr auto kAnalyzer = "Ailu::Editor::GraphicsAnalyzerWindow";
    DockNodeDataArray standalone{};
    standalone._node_data = {Node(5, UINT32_MAX, 2, kLegacy)};
    standalone._node_data[0]._window_id = 9;
    standalone._node_data[0]._window_state = "legacy state";
    Check(MigrateGraphicsAnalyzerLayout(standalone), "standalone not migrated");
    Check(standalone._node_data[0]._id == 5 && standalone._node_data[0]._window_id == 9 && standalone._node_data[0]._type_id == kAnalyzer,
          "standalone slot lost");
    Check(standalone._node_data[0]._window_state.empty(), "legacy state leaked");
    Validate(standalone);

    DockNodeDataArray tabbed{};
    tabbed._node_data = {Node(0, UINT32_MAX, 1), Node(1, 0, 2, kLegacy), Node(2, 0, 2, "Other"), Node(3, 0, 2, kAnalyzer)};
    tabbed._node_data[0]._tab_id = "2";
    tabbed._node_data[3]._window_state = "existing analyzer state";
    tabbed._window_placements = {{}, {}};
    tabbed._window_placements[0]._dock_id = kLegacy;
    tabbed._window_placements[1]._dock_id = "Ailu.GraphicsAnalyzerWindow";
    tabbed._window_placements[1]._size = {777.0f, 333.0f};
    Check(MigrateGraphicsAnalyzerLayout(tabbed), "duplicate legacy not removed");
    Check(tabbed._node_data.size() == 3 && tabbed._node_data[0]._tab_id == "1", "selected tab ordinal changed");
    Check(tabbed._node_data[2]._window_state == "existing analyzer state", "analyzer state replaced");
    Check(tabbed._window_placements.size() == 1 && tabbed._window_placements[0]._size.x == 777.0f, "analyzer placement overwritten");
    Validate(tabbed);

    DockNodeDataArray split{};
    split._node_data = {Node(0, UINT32_MAX, 0), Node(1, 0, 2, kLegacy), Node(2, 0, 0), Node(3, 2, 1),
                        Node(4, 3, 2, kAnalyzer), Node(5, 2, 2, "Other"), Node(6, UINT32_MAX, 2, "Untouched")};
    split._node_data[0]._window_id = 42;
    split._node_data[0]._flags = 17;
    split._node_data[0]._position = {100.0f, 200.0f};
    split._node_data[2]._position = {300.0f, 200.0f};
    split._template_root_id = 0;
    split._template_center_id = 2;
    Check(MigrateGraphicsAnalyzerLayout(split), "split not migrated");
    Check(split._node_data.size() == 5, "split not normalized");
    Check(split._node_data[0]._id == 0 && split._node_data[0]._type == 0 && split._node_data[0]._window_id == 42 &&
          split._node_data[0]._flags == 17 && split._node_data[0]._position.x == 100.0f, "root placement/identity lost");
    Check(split._template_root_id == 0 && split._template_center_id == 0, "template marker dangling");
    Check(split._node_data.back()._id == 6 && split._node_data.back()._type_id == "Untouched", "unrelated root changed");
    Validate(split);

    DockNodeDataArray empty_branch{};
    empty_branch._node_data = {Node(0, UINT32_MAX, 0), Node(1, 0, 1), Node(2, 1, 2, kLegacy), Node(3, 0, 2, kAnalyzer),
                               Node(4, UINT32_MAX, 2, kLegacy)};
    Check(MigrateGraphicsAnalyzerLayout(empty_branch), "empty branch not migrated");
    Check(empty_branch._node_data.size() == 1 && empty_branch._node_data[0]._id == 0 && empty_branch._node_data[0]._type_id == kAnalyzer,
          "empty branch/floating root survived");
    Validate(empty_branch);

    DockNodeDataArray placement{};
    placement._node_data = {Node(0, UINT32_MAX, 2, kLegacy), Node(1, UINT32_MAX, 2, kLegacy)};
    placement._window_placements = {{}};
    placement._window_placements[0]._dock_id = kLegacy;
    placement._window_placements[0]._native_window_position = {321.0f, 123.0f};
    MigrateGraphicsAnalyzerLayout(placement);
    Check(placement._window_placements[0]._dock_id == "Ailu.GraphicsAnalyzerWindow" &&
          placement._window_placements[0]._native_window_position.x == 321.0f, "legacy placement lost");
    Validate(placement);

    DockNodeDataArray placement_only{};
    placement_only._window_placements = {{}};
    placement_only._window_placements[0]._dock_id = kLegacy;
    Check(MigrateGraphicsAnalyzerLayout(placement_only), "closed legacy placement not migrated");
    Check(placement_only._window_placements[0]._dock_id == "Ailu.GraphicsAnalyzerWindow", "closed legacy placement lost");
    Validate(placement_only);

    DockNodeDataArray outer_tab{};
    outer_tab._node_data = {Node(0, UINT32_MAX, 1), Node(1, 0, 1), Node(2, 1, 2, kLegacy), Node(3, 0, 2, "B"),
                            Node(4, 0, 2, "C"), Node(5, UINT32_MAX, 2, kAnalyzer)};
    outer_tab._node_data[0]._tab_id = "1";
    Check(MigrateGraphicsAnalyzerLayout(outer_tab), "nested empty tab not pruned");
    Check(outer_tab._node_data[0]._tab_id == "0" && outer_tab._node_data[1]._type_id == "B", "outer selected tab changed after pruning");
    Validate(outer_tab);

    DockNodeDataArray expanded{};
    expanded._node_data = {Node(0, UINT32_MAX, 0), Node(1, 0, 2, kLegacy), Node(2, 0, 0),
                           Node(3, 2, 2, "Top"), Node(4, 2, 2, kAnalyzer)};
    expanded._node_data[0]._position = {0.0f, 0.0f};
    expanded._node_data[0]._size = {1000.0f, 1000.0f};
    expanded._node_data[2]._position = {0.0f, 700.0f};
    expanded._node_data[2]._size = {1000.0f, 300.0f};
    expanded._node_data[2]._split_ratio = 0.5f;
    expanded._node_data[3]._position = {0.0f, 700.0f};
    expanded._node_data[3]._size = {1000.0f, 149.0f};
    expanded._node_data[4]._position = {0.0f, 851.0f};
    expanded._node_data[4]._size = {1000.0f, 149.0f};
    MigrateGraphicsAnalyzerLayout(expanded);
    const auto &expanded_root = expanded._node_data[0];
    const float cut = expanded_root._position.y + expanded_root._size.y * expanded_root._split_ratio;
    Check(expanded._node_data[1]._position.y < cut && expanded._node_data[2]._position.y > cut, "expanded split sides reversed on load");
    Check(expanded._node_data[1]._size.y > 490.0f && expanded._node_data[2]._size.y > 490.0f, "expanded child geometry not scaled");
    Validate(expanded);
    std::cout << s_checks << " checks, " << s_failures << " failures\n";
    return s_failures ? 1 : 0;
}
