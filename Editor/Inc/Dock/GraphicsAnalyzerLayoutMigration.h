#pragma once
#include "Dock/DockManager.h"
#include <algorithm>
#include <cstdlib>
#include <unordered_set>

namespace Ailu::Editor
{
    // Before reflection instantiates windows, preserve an existing Analyzer's state and slot if present.
    inline bool MigrateGraphicsAnalyzerLayout(DockNodeDataArray &layout)
    {
        constexpr auto kLegacyType = "Ailu::Editor::Texture3DView";
        constexpr auto kAnalyzerType = "Ailu::Editor::GraphicsAnalyzerWindow";
        auto &nodes = layout._node_data;
        auto analyzer = std::find_if(nodes.begin(), nodes.end(), [](const auto &node) { return node._type == 2 && node._type_id == kAnalyzerType; });
        u32 retained_id = analyzer != nodes.end() ? analyzer->_id : UINT32_MAX;
        std::unordered_set<u32> removed_ids, affected_parents;
        bool changed = false;
        auto RedirectTemplate = [&](u32 old_id, u32 replacement)
        {
            for (auto *id : {&layout._template_root_id, &layout._template_center_right_id, &layout._template_center_id})
                if (*id == old_id)
                    *id = replacement;
        };
        for (auto &node : nodes)
        {
            if (node._type != 2 || node._type_id != kLegacyType)
                continue;
            changed = true;
            if (retained_id == UINT32_MAX)
            {
                retained_id = node._id;
                node._type_id = kAnalyzerType;
                node._title = "Graphics Analyzer";
                node._window_state.clear();
            }
            else
            {
                removed_ids.insert(node._id);
                affected_parents.insert(node._parent_id);
                RedirectTemplate(node._id, retained_id);
            }
        }
        // Retain the selected surviving tab when a deleted earlier tab changes its ordinal.
        for (auto &node : nodes)
        {
            if (node._type != 1 || !affected_parents.contains(node._id))
                continue;
            const int active = std::max(0, std::atoi(node._tab_id.c_str()));
            int ordinal = 0, surviving_before = 0, surviving_count = 0;
            for (const auto &child : nodes)
                if (child._parent_id == node._id)
                {
                    if (!removed_ids.contains(child._id))
                    {
                        ++surviving_count;
                        if (ordinal < active)
                            ++surviving_before;
                    }
                    ++ordinal;
                }
            node._tab_id = std::to_string(std::min(surviving_before, std::max(0, surviving_count - 1)));
        }
        std::erase_if(nodes, [&](const auto &node) { return removed_ids.contains(node._id); });
        // Only normalize ancestors touched by deletion, preserving the parent's identity, geometry and native placement.
        while (!affected_parents.empty())
        {
            const u32 parent_id = *affected_parents.begin();
            affected_parents.erase(parent_id);
            auto parent = std::find_if(nodes.begin(), nodes.end(), [&](const auto &node) { return node._id == parent_id; });
            if (parent == nodes.end() || parent->_type == 2)
                continue;
            Vector<u32> children;
            for (const auto &node : nodes)
                if (node._parent_id == parent_id)
                    children.push_back(node._id);
            if (children.empty())
            {
                // Recursive pruning can remove a container from an outer tab after the initial leaf pass.
                auto outer = std::find_if(nodes.begin(), nodes.end(), [&](const auto &node) { return node._id == parent->_parent_id; });
                if (outer != nodes.end() && outer->_type == 1)
                {
                    int active = std::max(0, std::atoi(outer->_tab_id.c_str()));
                    int ordinal = 0, removed_ordinal = 0;
                    for (const auto &node : nodes)
                        if (node._parent_id == outer->_id)
                        {
                            if (node._id == parent_id) removed_ordinal = ordinal;
                            ++ordinal;
                        }
                    if (removed_ordinal < active) --active;
                    outer->_tab_id = std::to_string(std::clamp(active, 0, std::max(0, ordinal - 2)));
                }
                affected_parents.insert(parent->_parent_id);
                RedirectTemplate(parent_id, UINT32_MAX);
                nodes.erase(parent);
            }
            else if (parent->_type == 0 && children.size() == 1)
            {
                const u32 child_id = children.front();
                auto child = std::find_if(nodes.begin(), nodes.end(), [&](const auto &node) { return node._id == child_id; });
                auto promoted = *child;
                const auto old_position = child->_position;
                const Vector2f scale{child->_size.x > 0.0f ? parent->_size.x / child->_size.x : 1.0f,
                                     child->_size.y > 0.0f ? parent->_size.y / child->_size.y : 1.0f};
                // Serialized child positions also determine split-side attachment on load. Map the entire surviving subtree into its expanded rect.
                Vector<u32> subtree{child_id};
                for (size_t index = 0; index < subtree.size(); ++index)
                    for (auto &node : nodes)
                        if (node._parent_id == subtree[index])
                        {
                            subtree.push_back(node._id);
                            node._position = {parent->_position.x + (node._position.x - old_position.x) * scale.x,
                                              parent->_position.y + (node._position.y - old_position.y) * scale.y};
                            node._size = {node._size.x * scale.x, node._size.y * scale.y};
                        }
                promoted._id = parent_id;
                promoted._parent_id = parent->_parent_id;
                promoted._position = parent->_position;
                promoted._size = parent->_size;
                promoted._window_id = parent->_window_id;
                promoted._window_position = parent->_window_position;
                promoted._window_size = parent->_window_size;
                promoted._flags = parent->_flags;
                *parent = std::move(promoted);
                for (auto &node : nodes)
                    if (node._parent_id == child_id)
                        node._parent_id = parent_id;
                RedirectTemplate(child_id, parent_id);
                if (retained_id == child_id)
                    retained_id = parent_id;
                std::erase_if(nodes, [&](const auto &node) { return node._id == child_id; });
                affected_parents.insert(parent_id);
            }
        }
        const bool has_placement = std::any_of(layout._window_placements.begin(), layout._window_placements.end(),
                                              [](const auto &item) { return item._dock_id == "Ailu.GraphicsAnalyzerWindow"; });
        bool migrated_placement = has_placement;
        for (auto item = layout._window_placements.begin(); item != layout._window_placements.end();)
        {
            if (item->_dock_id != kLegacyType)
            { ++item; continue; }
            changed = true;
            if (migrated_placement)
                item = layout._window_placements.erase(item);
            else
            {
                item->_dock_id = "Ailu.GraphicsAnalyzerWindow";
                migrated_placement = true;
                ++item;
            }
        }
        return changed;
    }
}
