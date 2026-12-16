#include "Framework/Common/Log.h"
#include <algorithm>
#include "DockManagerInternal.h"

namespace Ailu
{
    namespace Editor
    {
        Vector4f DockManager::MainDockArea() const
        {
            auto &main_window = Application::Get().GetWindow();
            if (_main_dock_size.x <= 0.0f || _main_dock_size.y <= 0.0f)
                return {Vector2f::kZero, Vector2f{(f32) main_window.GetWidth(), (f32) main_window.GetHeight()}};
            return {_main_dock_position, _main_dock_size};
        }

        void DockManager::SetMainDockArea(Vector2f position, Vector2f size)
        {
            size = {std::max(0.0f, size.x), std::max(0.0f, size.y)};
            if (NearbyEqual(_main_dock_position, position) && NearbyEqual(_main_dock_size, size))
                return;
            _main_dock_position = position;
            _main_dock_size = size;
            bool built_default_now = false;
            if (_pending_default_layout && size.x > 0.0f && size.y > 0.0f)
            {
                _pending_default_layout = false;
                built_default_now = BuildDefaultLayout();
            }
            if (!built_default_now && _default_layout_active && !_default_layout_user_modified)
                ApplyDefaultLayoutRatios();
            EnsureMainWorkspaceTabs();
            for (auto &n: _roots)
            {
                if (n && n->_own_window == &Application::Get().GetWindow())
                {
                    n->_position = _main_dock_position;
                    n->_size = _main_dock_size;
                }
            }
        }

        void DockManager::EnsureMainWorkspaceTabs()
        {
            Window *main_window = Application::Get().GetWindowPtr();
            auto roots_it = _float_nodes.find(main_window);
            if (roots_it == _float_nodes.end())
                return;

            DockNode *main_root = nullptr;
            for (DockNode *root : _roots)
            {
                if (root && root->_is_valid && root->_own_window == main_window &&
                    (root->_flags & EDockWindowFlag::kFullSize) != 0u)
                {
                    main_root = root;
                    break;
                }
            }
            if (main_root == nullptr)
                return;
            if (main_root->_type == DockNode::EType::kTab)
            {
                main_root->_flags |= EDockWindowFlag::kKeepTabBar;
                return;
            }

            auto root_it = std::find_if(roots_it->second.begin(), roots_it->second.end(),
                                        [main_root](const Ref<DockNode> &node) { return node.get() == main_root; });
            if (root_it == roots_it->second.end())
                return;

            Ref<DockNode> workspace_item = *root_it;
            auto workspace_root = MakeRef<DockNode>(main_window);
            workspace_root->_type = DockNode::EType::kTab;
            workspace_root->_tab = MakeRef<DockTab>();
            workspace_root->_position = _main_dock_position;
            workspace_root->_size = _main_dock_size;
            workspace_root->_flags = EDockWindowFlag::kFullSize | EDockWindowFlag::kKeepTabBar;

            workspace_item->_flags &= ~EDockWindowFlag::kFullSize;
            workspace_item->_parent = workspace_root.get();
            workspace_item->SetOwnWindow(main_window);
            workspace_item->SetDockedWindowState(true);
            workspace_root->_tab->AddTabItem(MakeRef<DockNodeTabItem>(workspace_item));

            TryRemoveFloatNode(main_root);
            std::erase(_roots, main_root);
            TryAddFloatNode(workspace_root);
            _roots.push_back(workspace_root.get());
            workspace_root->UpdateLayout(0.0f);
        }

        DockNode *DockManager::FindMainWorkspaceNode() const
        {
            Window *main_window = Application::Get().GetWindowPtr();
            for (DockNode *root : _roots)
            {
                if (root != nullptr && root->_is_valid && root->_own_window == main_window &&
                    root->_type == DockNode::EType::kTab &&
                    (root->_flags & EDockWindowFlag::kKeepTabBar) != 0u)
                    return root;
            }
            return nullptr;
        }

        DockNode *DockManager::FindNodeById(u32 id) const
        {
            std::function<DockNode *(DockNode *)> find_node = [&](DockNode *node) -> DockNode *
            {
                if (node == nullptr || !node->_is_valid)
                    return nullptr;
                if (node->_id == id)
                    return node;
                if (node->_type == DockNode::EType::kSplit)
                {
                    if (DockNode *found = find_node(node->_left.get()))
                        return found;
                    return find_node(node->_right.get());
                }
                if (node->_type == DockNode::EType::kTab && node->_tab)
                {
                    for (const auto &item : *node->_tab)
                    {
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                            split_item != nullptr)
                        {
                            if (DockNode *found = find_node(split_item->Node().get()))
                                return found;
                        }
                    }
                }
                return nullptr;
            };
            for (const auto &[window, nodes] : _float_nodes)
                for (const auto &node : nodes)
                    if (DockNode *found = find_node(node.get()))
                        return found;
            return nullptr;
        }

        DockNode *DockManager::FindNodeContainingWindow(DockWindow *dock, i32 *out_tab_index) const
        {
            if (out_tab_index != nullptr)
                *out_tab_index = -1;
            std::function<DockNode *(DockNode *)> find_node = [&](DockNode *node) -> DockNode *
            {
                if (node == nullptr || !node->_is_valid)
                    return nullptr;
                if (node->_type == DockNode::EType::kLeaf)
                    return node->_window.get() == dock ? node : nullptr;
                if (node->_type == DockNode::EType::kSplit)
                {
                    if (DockNode *found = find_node(node->_left.get()))
                        return found;
                    return find_node(node->_right.get());
                }
                if (node->_type == DockNode::EType::kTab && node->_tab)
                {
                    i32 index = 0;
                    for (const auto &item : *node->_tab)
                    {
                        if (auto window_item = std::dynamic_pointer_cast<DockWindow>(item);
                            window_item.get() == dock)
                        {
                            if (out_tab_index != nullptr)
                                *out_tab_index = index;
                            return node;
                        }
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                            split_item != nullptr)
                        {
                            if (DockNode *found = find_node(split_item->Node().get()))
                                return found;
                        }
                        ++index;
                    }
                }
                return nullptr;
            };
            for (const auto &[window, nodes] : _float_nodes)
                for (const auto &node : nodes)
                    if (DockNode *found = find_node(node.get()))
                        return found;
            return nullptr;
        }

        DockManager::WorkspaceRestoreTarget DockManager::ComputeRestoreTarget(DockNode *container, i32 tab_index) const
        {
            WorkspaceRestoreTarget target{};
            if (container == nullptr)
                return target;
            if (container->_type == DockNode::EType::kTab && container->_tab != nullptr &&
                container->_tab->TabCount() > 1)
            {
                target._anchor_node_id = container->_id;
                target._area = EDockArea::kCenter;
                target._tab_index = tab_index;
                return target;
            }

            DockNode *parent = container->_parent;
            if (parent == nullptr || parent->_type != DockNode::EType::kSplit)
                return target;
            const bool is_first = parent->_left.get() == container;
            Ref<DockNode> sibling = is_first ? parent->_right : parent->_left;
            if (!sibling)
                return target;
            // A top split can be the item wrapped by the main Workspace tab. Detaching it promotes
            // the sibling content into that same item, so the surviving anchor is the parent id.
            const bool parent_is_workspace_item = parent->_parent != nullptr &&
                                                  parent->_parent->_type == DockNode::EType::kTab;
            target._anchor_node_id = parent_is_workspace_item ? parent->_id : sibling->_id;
            target._split_ratio = parent->_split_ratio;
            if (parent->_is_vertical_split)
                target._area = is_first ? EDockArea::kLeft : EDockArea::kRight;
            else
                target._area = is_first ? EDockArea::kTop : EDockArea::kBottom;
            return target;
        }

        bool DockManager::AttachNodeToWorkspace(DockNode *workspace, Ref<DockNode> node, DockWindow *primary_window,
                                                bool mark_transient)
        {
            if (workspace == nullptr || workspace->_type != DockNode::EType::kTab || workspace->_tab == nullptr ||
                node == nullptr || !node->_is_valid)
                return false;
            for (const auto &item : *workspace->_tab)
            {
                if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                    split_item != nullptr && split_item->Node().get() == node.get())
                    return true;
            }

            node->_parent = workspace;
            node->_flags &= ~EDockWindowFlag::kFullSize;
            node->_position = workspace->_position;
            node->_size = workspace->_size;
            node->SetDockedWindowState(true);
            auto item = MakeRef<DockNodeTabItem>(node);
            item->_is_transient_workspace = mark_transient;
            if (!workspace->_tab->AddTabItem(item))
            {
                node->_parent = nullptr;
                return false;
            }

            if (primary_window != nullptr)
            {
                auto source = _float_restore_targets.find(primary_window);
                if (source != _float_restore_targets.end())
                {
                    if (source->second._anchor_node_id != UINT32_MAX)
                        _workspace_restore_targets[node.get()] = source->second;
                    _float_restore_targets.erase(source);
                }
            }
            else
            {
                _workspace_restore_targets.erase(node.get());
            }
            // The tab owns the item rect/update now; keeping it in the float-node list would
            // drive the same node twice per frame with the stale drag position.
            TryRemoveFloatNode(node.get());
            std::erase(_roots, node.get());
            _layout_revision++;
            return true;
        }

        bool DockManager::IsWorkspaceWindow(const DockWindow *dock) const
        {
            if (dock == nullptr)
                return false;
            DockNode *workspace = FindMainWorkspaceNode();
            if (workspace == nullptr || workspace->_tab == nullptr)
                return false;
            for (const auto &item : *workspace->_tab)
            {
                if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                    split_item != nullptr)
                {
                    // The main Workspace item wraps the whole dock tree, so a plain ContainsWindow
                    // would report every docked panel as promoted. Only transient items count.
                    if (split_item->_is_transient_workspace && split_item->Node() != nullptr &&
                        split_item->Node()->ContainsWindow(const_cast<DockWindow *>(dock)))
                        return true;
                }
                else if (auto *window = item->PrimaryWindow(); window == dock)
                    return true;
            }
            return false;
        }

        bool DockManager::IsMainWorkspaceActive() const
        {
            DockNode *workspace = FindMainWorkspaceNode();
            if (workspace == nullptr || workspace->_tab == nullptr)
                return false;
            auto active_item = workspace->_tab->ActiveItem();
            if (!active_item)
                return false;
            auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(active_item);
            return split_item != nullptr && !split_item->_is_transient_workspace;
        }

        Vector<DockWorkspaceTabInfo> DockManager::GetWorkspaceTabs() const
        {
            Vector<DockWorkspaceTabInfo> tabs;
            DockNode *workspace = FindMainWorkspaceNode();
            if (workspace == nullptr || workspace->_tab == nullptr)
                return tabs;
            const auto active_item = workspace->_tab->ActiveItem();
            for (const auto &item : *workspace->_tab)
            {
                DockWorkspaceTabInfo info;
                info._title = item->GetTitle();
                info._is_active = item == active_item;
                if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item))
                {
                    info._is_transient = split_item->_is_transient_workspace;
                    if (split_item->Node() != nullptr)
                    {
                        if (auto target = _workspace_restore_targets.find(split_item->Node().get());
                            target != _workspace_restore_targets.end())
                        {
                            info._restore_anchor_node_id = target->second._anchor_node_id;
                            info._restore_area = static_cast<i32>(target->second._area);
                            info._restore_ratio = target->second._split_ratio;
                        }
                    }
                    if (auto *primary = split_item->PrimaryWindow())
                        info._type_name = primary->GetType()->FullName();
                }
                else if (auto *primary = item->PrimaryWindow())
                {
                    info._type_name = primary->GetType()->FullName();
                }
                tabs.push_back(std::move(info));
            }
            return tabs;
        }

        DockWindow *DockManager::FindDockWindow(StringView type_name) const
        {
            return FindDockWindow([type_name](DockWindow *window)
            {
                return window != nullptr && window->GetType()->FullName() == type_name;
            });
        }

        DockWindow *DockManager::FindDockWindow(const std::function<bool(DockWindow *)> &predicate) const
        {
            if (!predicate)
                return nullptr;
            DockWindow *target = nullptr;
            std::function<void(DockNode *)> find_window = [&](DockNode *node)
            {
                if (node == nullptr || !node->_is_valid || target != nullptr)
                    return;
                if (node->_type == DockNode::EType::kLeaf)
                {
                    if (node->_window && predicate(node->_window.get()))
                        target = node->_window.get();
                    return;
                }
                if (node->_type == DockNode::EType::kSplit)
                {
                    find_window(node->_left.get());
                    find_window(node->_right.get());
                    return;
                }
                if (node->_tab)
                {
                    for (const auto &item : *node->_tab)
                    {
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item))
                            find_window(split_item->Node().get());
                        if (target != nullptr)
                            return;
                        if (auto *window = item->PrimaryWindow(); window != nullptr && predicate(window))
                        {
                            target = window;
                            return;
                        }
                    }
                }
            };
            for (const auto &[window, nodes] : _float_nodes)
                for (const auto &node : nodes)
                    find_window(node.get());
            return target;
        }

        bool DockManager::IsDockActive(StringView type_name) const
        {
            DockWindow *target = FindDockWindow(type_name);
            return target != nullptr && target->ContentWidget() != nullptr &&
                   target->ContentWidget()->_visibility == UI::EVisibility::kVisible;
        }

        bool DockManager::IsDockFocused(StringView type_name) const
        {
            return _focused_window != nullptr && _focused_window->GetType()->FullName() == type_name;
        }

        bool DockManager::EnsureDockVisible(StringView type_name)
        {
            if (ActivateDock(type_name))
                return true;
            if (HasDock(type_name))
                return false;
            auto *type = Type::Find(String(type_name));
            if (type == nullptr)
                return false;
            auto dock = Ref<DockWindow>(type->CreateInstance<DockWindow>());
            if (!dock)
                return false;
            AddDock(dock);
            return ActivateDock(type_name);
        }

        Ref<DockWindow> DockManager::CreateDockWindow(StringView type_name)
        {
            auto *type = Type::Find(String(type_name));
            if (type == nullptr)
            {
                LOG_ERROR("DockManager: default layout type '{}' is not reflected", type_name);
                return nullptr;
            }
            Ref<DockWindow> window(type->CreateInstance<DockWindow>());
            if (!window)
                return nullptr;
            window->_on_get_focus += [this](DockWindow *dock) { RequestFocus(dock); };
            UI::UIManager::Get()->RegisterWidget(window->TitleWidgetRef());
            UI::UIManager::Get()->RegisterWidget(window->ContentWidgetRef());
            return window;
        }

        bool DockManager::OpenInWorkspace(DockWindow *dock)
        {
            if (dock == nullptr)
                return false;
            DockNode *workspace = FindMainWorkspaceNode();
            if (workspace == nullptr || workspace->_tab == nullptr)
                return false;
            if (IsWorkspaceWindow(dock))
                return true;

            Window *main_window = Application::Get().GetWindowPtr();
            i32 tab_index = -1;
            DockNode *container = FindNodeContainingWindow(dock, &tab_index);
            if (container == nullptr || container->_own_window != main_window)
                return false;

            Ref<DockWindow> window_ref;
            if (container->_type == DockNode::EType::kLeaf)
                window_ref = container->_window;
            else if (container->_tab != nullptr)
            {
                for (const auto &item : *container->_tab)
                {
                    if (auto window_item = std::dynamic_pointer_cast<DockWindow>(item);
                        window_item.get() == dock)
                    {
                        window_ref = window_item;
                        break;
                    }
                }
            }
            if (!window_ref)
                return false;

            WorkspaceRestoreTarget target = ComputeRestoreTarget(container, tab_index);
            _float_restore_targets[dock] = target;

            Ref<DockNode> item_node;
            const bool single_cell = container->_type == DockNode::EType::kLeaf ||
                                     (container->_type == DockNode::EType::kTab && container->_tab != nullptr &&
                                      container->_tab->TabCount() == 1);
            if (single_cell)
            {
                if (container->_type == DockNode::EType::kTab && container->_tab != nullptr)
                {
                    container->_tab->RemoveItemAt(container->_tab->IndexOf(dock));
                    container->_tab.reset();
                    container->_type = DockNode::EType::kLeaf;
                    container->_window = window_ref;
                }
                item_node = container->shared_from_this();
                DetachFromTree(item_node.get());
            }
            else
            {
                if (container->_tab == nullptr)
                    return false;
                const i32 index = container->_tab->IndexOf(dock);
                if (index < 0)
                    return false;
                container->_tab->RemoveItemAt(index);
                item_node = MakeRef<DockNode>(main_window);
                item_node->_window = window_ref;
                item_node->_position = container->_position;
                item_node->_size = container->_size;
                item_node->_is_valid = true;
            }
            return AttachNodeToWorkspace(workspace, item_node, dock, true);
        }

        bool DockManager::RestoreFromWorkspace(DockWindow *dock)
        {
            if (dock == nullptr)
                return false;
            DockNode *workspace = FindMainWorkspaceNode();
            if (workspace == nullptr || workspace->_tab == nullptr)
                return false;

            i32 index = -1;
            Ref<DockNodeTabItem> workspace_item;
            DockNode *main_content = nullptr;
            i32 cursor = 0;
            for (const auto &item : *workspace->_tab)
            {
                if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item))
                {
                    if (!split_item->_is_transient_workspace && main_content == nullptr)
                        main_content = split_item->Node().get();
                    if (workspace_item == nullptr && split_item->_is_transient_workspace &&
                        split_item->Node() != nullptr && split_item->Node()->ContainsWindow(dock))
                    {
                        workspace_item = split_item;
                        index = cursor;
                    }
                }
                ++cursor;
            }
            if (workspace_item == nullptr || index < 0)
                return false;

            Ref<DockNode> node = workspace_item->Node();
            WorkspaceRestoreTarget target{};
            bool has_target = false;
            if (auto found = _workspace_restore_targets.find(node.get()); found != _workspace_restore_targets.end())
            {
                target = found->second;
                has_target = true;
            }
            workspace->_tab->RemoveItemAt(index);
            node->_parent = nullptr;
            _workspace_restore_targets.erase(node.get());

            Ref<DockWindow> window_ref;
            if (node->_type == DockNode::EType::kLeaf)
                window_ref = node->_window;
            if (!window_ref)
                return false;

            bool restored = false;
            DockNode *anchor = has_target ? FindNodeById(target._anchor_node_id) : nullptr;
            if (anchor != nullptr && !anchor->ContainsNode(node.get()))
            {
                if (target._area == EDockArea::kCenter && anchor->_type == DockNode::EType::kTab &&
                    anchor->_tab != nullptr)
                {
                    const i32 insert_index = target._tab_index < 0 ? anchor->_tab->TabCount() : target._tab_index;
                    if (anchor->_tab->InsertTab(insert_index, window_ref))
                    {
                        anchor->SetDockedWindowState(true);
                        anchor->UpdateLayout(0.0f);
                        restored = true;
                    }
                }
                else if (target._area != EDockArea::kCenter && target._area != EDockArea::kFloat)
                {
                    node->DockTo(anchor, target._area);
                    if (node->_parent != nullptr)
                    {
                        node->_parent->_split_ratio = std::clamp(target._split_ratio, 0.05f, 0.95f);
                        // DockTo laid the new split out with its default 0.5 ratio; re-run so the
                        // restored split ratio is visible without waiting for a rect change.
                        node->_parent->UpdateLayout(0.0f);
                    }
                    restored = true;
                }
            }
            if (!restored && main_content != nullptr && main_content != node.get())
            {
                // Original slot is gone: fall back to a right-hand dock column instead of losing the window.
                node->DockTo(main_content, EDockArea::kRight);
                if (node->_parent != nullptr)
                {
                    node->_parent->_split_ratio = 0.78f;
                    node->_parent->UpdateLayout(0.0f);
                }
                restored = node->_parent != nullptr;
                if (restored)
                    LOG_WARNING("DockManager: restored '{}' to the fallback right dock", window_ref->GetTitle());
            }
            if (restored)
            {
                // Switch the Workspace bar back to the item that owns the restored dock. This also
                // refreshes the (possibly inactive) subtree layout and visibility through the tab.
                DockNode *restored_owner = node->_parent != nullptr ? node->_parent : main_content;
                i32 owner_index = -1;
                i32 cursor = 0;
                for (const auto &item : *workspace->_tab)
                {
                    if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                        split_item != nullptr && split_item->Node() != nullptr && restored_owner != nullptr &&
                        (split_item->Node().get() == restored_owner || split_item->Node()->ContainsNode(restored_owner)))
                    {
                        owner_index = cursor;
                        break;
                    }
                    ++cursor;
                }
                if (owner_index >= 0)
                    workspace->_tab->SetActiveIndex(owner_index);
                RequestFocus(window_ref.get());
                _layout_revision++;
            }
            else
            {
                LOG_ERROR("DockManager: failed to restore '{}' from the workspace", window_ref->GetTitle());
            }
            return restored;
        }

    } // namespace Editor
} // namespace Ailu
