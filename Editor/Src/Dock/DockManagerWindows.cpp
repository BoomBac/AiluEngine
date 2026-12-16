#include "Framework/Common/Log.h"
#include <algorithm>
#include <ranges>
#include "DockManagerInternal.h"
#include "Framework/Events/LayerStack.h"
#include "Framework/Events/WindowEvent.h"

namespace Ailu
{
    namespace Editor
    {
        void DockManager::TryAddFloatNode(Ref<DockNode> &n)
        {
            if (!_float_nodes.contains(n->_own_window))
                _float_nodes[n->_own_window] = {};
            auto& nodes = _float_nodes[n->_own_window];
            auto it = std::ranges::find_if(nodes, [&](Ref<DockNode> e) -> bool
                                           { return n.get() == e.get(); });
            if (it == nodes.end())
                nodes.push_back(n);
            NormalizeWindowWidgetOrder(n->_own_window);
        }
        void DockManager::TryRemoveFloatNode(DockNode *n)
        {
            if (_float_nodes.contains(n->_own_window))
            {
                std::erase_if(_float_nodes[n->_own_window], [&](Ref<DockNode> e) -> bool
                                               { return n == e.get(); });
            }
        }
        void DockManager::RequestCleanupWindowIfEmpty(Window *window)
        {
            // NewFrame may already have queued clears for this host. The dispatcher runs after
            // submission; CleanupWindowIfEmpty can then drain rendering before releasing the swapchain.
            Application::Get()._dispatcher.Enqueue([this, window]()
            {
                if (IsInitialized() && &Get() == this)
                    CleanupWindowIfEmpty(window);
            });
        }

        void DockManager::CleanupWindowIfEmpty(Window *window)
        {
            if (window == nullptr || window == Application::Get().GetWindowPtr())
                return;

            auto nodes_it = _float_nodes.find(window);
            if (nodes_it != _float_nodes.end())
            {
                std::erase_if(nodes_it->second, [](const Ref<DockNode> &node) -> bool
                              { return !node || !node->_is_valid || node->IsEmpty(); });
                if (!nodes_it->second.empty())
                    return;
                _float_nodes.erase(nodes_it);
            }

            auto window_it = std::find_if(_float_windows.begin(), _float_windows.end(), [window](const Scope<Window> &item) -> bool
                                          { return item.get() == window; });
            if (window_it != _float_windows.end())
            {
                auto &app = Application::Get();
                const bool restore_render_thread = app._is_multi_thread_rendering.load();
                app.SetMultiThreadRendering(false);
                Render::GraphicsContext::Get().WaitForGpu();
                if (auto *manager = UI::UIManager::Get()) manager->ClosePopups(window);
                Render::GraphicsContext::Get().UnRegisterWindow(window);
                (*window_it)->SetEventHandler([](Event &) {});
                _float_windows.erase(window_it);
                if (restore_render_thread)
                    app.SetMultiThreadRendering(true);
            }
        }
        void DockManager::UntrackFloatNode(DockNode *n)
        {
            if (n == nullptr)
                return;
            TryRemoveFloatNode(n);
            std::erase_if(_roots, [&](DockNode *root) -> bool
                          { return root == n; });
            n->_flags &= ~EDockWindowFlag::kFullSize;
        }
        void DockManager::DetachFromTree(DockNode *n)
        {
            if (n == nullptr)
                return;
            // Tree edits can release the last owner of either node while this function still uses it.
            Ref<DockNode> node_ref = n->shared_from_this();
            Ref<DockNode> parent_ref = n->_parent ? n->_parent->shared_from_this() : nullptr;
            auto parent = parent_ref.get();
            if (parent != nullptr && parent->_type == DockNode::EType::kTab)
            {
                if (parent->_tab == nullptr)
                    return;
                i32 item_index = 0;
                for (const auto &item : *parent->_tab)
                {
                    if (auto node_item = std::dynamic_pointer_cast<DockNodeTabItem>(item); node_item && node_item->Node().get() == n)
                        break;
                    ++item_index;
                }
                if (item_index == parent->_tab->TabCount())
                {
                    LOG_ERROR("DockManager::DetachFromTree: source node is not owned by its tab parent");
                    return;
                }
                // Keep the node alive across RemoveItemAt/normalization, including a sole Workspace item.
                Ref<IDockTabItem> removed_item = parent->_tab->RemoveItemAt(item_index);
                parent->NormalizeTabNode();
                n->_parent = nullptr;
                n->_flags &= ~EDockWindowFlag::kFullSize;
                n->SetDockedWindowState(false);
                TryAddFloatNode(node_ref);
                n->_position = GlobalToWindowPos(n->_own_window, Input::GetGlobalMousePos());
                n->UpdateLayout(0.0f);
                parent->UpdateLayout(0.0f);
                return;
            }
            if (parent == nullptr)//悬浮节点，标记移除即可
            {
                if (auto it = std::find_if(_roots.begin(), _roots.end(), [=](DockNode* item){return item == n;}); it != _roots.end())
                {
                    n->_flags &= ~EDockWindowFlag::kFullSize;
                    _roots.erase(it);
                }
                //MarkDeleteNode(n);
            }
            else
            {
                Vector2f mouse_pos = Input::GetMousePos();
                //移除leaf节点，由于根为空之前处理了，所以他的父节点一定是split，分两种情况处理
                //1. 兄弟节点非空：将当前节点添加至悬浮，兄弟节点提升至父节点
                //2. 兄弟为空节点：将当前节点添加至悬浮，移除父节点的引用
                if (n->_type == DockNode::EType::kLeaf || n->_type == DockNode::EType::kTab)
                {
                    AL_ASSERT(parent->_type == DockNode::EType::kSplit);
                    if (!parent->_left->IsEmpty() && !parent->_right->IsEmpty())
                    {
                        bool is_cur_left = (parent->_left.get() == n);
                        Ref<DockNode> sibling = is_cur_left ? parent->_right : parent->_left;
                        Ref<DockNode> cur_ref = is_cur_left ? parent->_left : parent->_right;
                        Vector2f total_size = parent->_size;
                        Vector2f left_pos = is_cur_left ? cur_ref->_position : sibling->_position;
                        Vector2f right_pos = is_cur_left ? sibling->_position : cur_ref->_position;
                        parent->_left.reset();
                        parent->_right.reset();
                        cur_ref->_parent = nullptr;
                        cur_ref->_flags &= ~EDockWindowFlag::kFullSize;
                        cur_ref->SetDockedWindowState(false);
                        TryAddFloatNode(cur_ref);
                        if (auto grand_parent = parent->_parent;
                            grand_parent != nullptr && grand_parent->_type == DockNode::EType::kTab)
                        {
                            // parent is a Workspace (or other tab) item. Keep the item node in the
                            // tab and move the sibling content into it, otherwise the sibling would
                            // be orphaned because a tab has no left/right slots.
                            Ref<DockNode> promoted = sibling;
                            const Vector2f item_position = parent->_position;
                            const Vector2f item_size = parent->_size;
                            parent->MoveContentFrom(promoted.get());
                            parent->_position = item_position;
                            parent->_size = item_size;
                            parent->SetDockedWindowState(true);
                            parent->UpdateLayout(0.0f);
                            promoted->ResetContent();
                            cur_ref->_position = mouse_pos;
                            cur_ref->UpdateLayout(0.0f);
                            return;
                        }
                        if (auto grand_parent = parent->_parent)
                        {
                            if (grand_parent->_left.get() == parent)
                                grand_parent->_left = sibling;
                            else if (grand_parent->_right.get() == parent)
                                grand_parent->_right = sibling;
                            else {}
                            sibling->_parent = grand_parent;
                        }
                        else// parent is root
                        {
                            sibling->_parent = nullptr;
                            sibling->_flags |= parent->_flags & EDockWindowFlag::kFullSize;
                            sibling->SetDockedWindowState((sibling->_flags & EDockWindowFlag::kFullSize) != 0u);
                            if (!sibling->IsEmpty())
                            {
                                TryAddFloatNode(sibling);
                                if ((sibling->_flags & EDockWindowFlag::kFullSize) != 0u)
                                    _roots.push_back(sibling.get());
                            }
                            TryRemoveFloatNode(parent);
                            parent->_flags &= ~EDockWindowFlag::kFullSize;
                            std::erase_if(_roots, [&](DockNode *n) -> bool
                                          { return n == parent; });
                        }
                        sibling->_size = total_size;
                        if (is_cur_left)
                            sibling->_position = left_pos;
                        sibling->UpdateLayout(0.0f);
                        cur_ref->_position = mouse_pos;
                        cur_ref->UpdateLayout(0.0f);
                    }
                    else// only one child
                    {
                        Ref<DockNode> cur_ref = parent->_left ? parent->_left : parent->_right;
                        if (parent->_left)
                            parent->_left.reset();
                        else
                            parent->_right.reset();
                        if (auto grand_parent = parent->_parent; grand_parent != nullptr)
                        {
                            if (grand_parent->_left.get() == parent)
                                grand_parent->_left.reset();
                            else if (grand_parent->_right.get() == parent)
                                grand_parent->_right.reset();
                        }
                        else// parent is root
                        {
                            TryRemoveFloatNode(parent);
                        }
                        cur_ref->_parent = nullptr;
                        cur_ref->_flags &= ~EDockWindowFlag::kFullSize;
                        cur_ref->SetDockedWindowState(false);
                        TryAddFloatNode(cur_ref);
                        cur_ref->_position = mouse_pos;
                    }
                    parent->_parent = nullptr;// 避免悬空
                }
                else
                {
                    AL_ASSERT(false);
                }
            }
        }

        void DockManager::CloseFloatWindow(Window *window)
        {
            const auto window_it = std::find_if(_float_windows.begin(), _float_windows.end(),
                                               [window](const Scope<Window> &item) { return item.get() == window; });
            if (window_it == _float_windows.end())
                return;

            if (auto *manager = UI::UIManager::Get()) manager->ClosePopups(window);
            CancelFloatWindow();
            ReleaseMouseCapture();
            std::function<void(DockNode *)> release_node = [&](DockNode *node)
            {
                if (node == nullptr)
                    return;
                auto release_window = [&](DockWindow *dock)
                {
                    if (dock == nullptr)
                        return;
                    SaveWindowPlacement(dock, node);
                    std::erase(_pending_remove_docks, dock);
                    if (_focused_window == dock)
                    {
                        _focused_window = nullptr;
                        _focused_node = nullptr;
                    }
                    UI::UIManager::Get()->UnRegisterWidget(dock->TitleWidget());
                    UI::UIManager::Get()->UnRegisterWidget(dock->ContentWidget());
                };
                if (node->_type == DockNode::EType::kLeaf)
                    release_window(node->_window.get());
                else if (node->_type == DockNode::EType::kSplit)
                {
                    release_node(node->_left.get());
                    release_node(node->_right.get());
                }
                else if (node->_tab)
                {
                    for (const auto &item : *node->_tab)
                    {
                        if (auto node_item = std::dynamic_pointer_cast<DockNodeTabItem>(item))
                            release_node(node_item->Node().get());
                        else
                            release_window(item->PrimaryWindow());
                    }
                }
            };
            auto nodes_it = _float_nodes.find(window);
            if (nodes_it != _float_nodes.end())
            {
                for (const auto &node : nodes_it->second)
                    release_node(node.get());
            }
            std::erase_if(_roots, [window](DockNode *node) { return node->_own_window == window; });
            _float_nodes.erase(window);
            CleanupWindowIfEmpty(window);
        }

#ifdef _DEBUG
        Vector<DockDebugNodeInfo> DockManager::GetDebugNodes() const
        {
            Vector<DockDebugNodeInfo> result;
            auto visit = [&](auto &&self, DockNode *node) -> void
            {
                if (!node || !node->_is_valid)
                    return;
                DockDebugNodeInfo info;
                info._id = node->_id;
                info._parent_id = node->_parent ? node->_parent->_id : UINT32_MAX;
                info._type = static_cast<u32>(node->_type);
                info._native_handle = reinterpret_cast<u64>(node->_own_window->GetNativeWindowPtr());
                info._rect = {node->_position, node->_size};
                info._drag_rect = Vector4f::kZero;
                info._split_ratio = node->_split_ratio;
                info._is_vertical_split = node->_is_vertical_split;
                if (node->_window)
                {
                    info._title = node->_window->GetTitle();
                    info._drag_rect = node->_window->DragArea();
                }
                else if (node->_tab)
                {
                    info._drag_rect = node->_tab->DragArea();
                    for (const auto &item : *node->_tab)
                        info._tabs.push_back(item->GetTitle());
                }
                result.push_back(std::move(info));
                self(self, node->_left.get());
                self(self, node->_right.get());
                if (node->_tab)
                    for (const auto &item : *node->_tab)
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item))
                            self(self, split_item->Node().get());
            };
            for (const auto &[window, nodes] : _float_nodes)
                for (const auto &node : nodes)
                    visit(visit, node.get());
            return result;
        }
#endif

        void DockManager::WindowEventHandler(Event &e)
        {
            Application::Get().UpdatePlatformEventState(e);
            if (e.GetEventType() == EEventType::kWindowModalTick)
                return;
            if (e.GetEventType() == EEventType::kWindowClose)
            {
                auto close_event = dynamic_cast<WindowCloseEvent *>(&e);
                auto it = std::find_if(_float_windows.begin(), _float_windows.end(), [&](Scope<Window> &w) -> bool
                                       { return w->GetNativeWindowPtr() == close_event->_handle; });
                if (it != _float_windows.end())
                {
                    Window *window = it->get();
                    if (std::find(_pending_close_windows.begin(), _pending_close_windows.end(), window) ==
                        _pending_close_windows.end())
                        _pending_close_windows.push_back(window);
                    e.SetHandled();
                    return;
                }
            }
            else if (e.GetEventType() == EEventType::kWindowResize)
            {
                auto resize_event = dynamic_cast<WindowResizeEvent *>(&e);
                auto it = std::find_if(_float_windows.begin(), _float_windows.end(), [&](Scope<Window> &w) -> bool
                                       { return w->GetNativeWindowPtr() == resize_event->_handle; });
                if (it != _float_windows.end())
                {
                    Render::GraphicsContext::Get().ResizeSwapChain(it->get()->GetNativeWindowPtr(), resize_event->_width, resize_event->_height);
                }
                for (auto &n: _roots)
                {
                    if (n->_own_window->GetNativeWindowPtr() != resize_event->_handle)
                        continue;
                    const Vector4f area = n->_own_window == &Application::Get().GetWindow() ? MainDockArea() : Vector4f{Vector2f::kZero, Vector2f{(f32) n->_own_window->GetWidth(), (f32) n->_own_window->GetHeight()}};
                    n->_position = area.xy;
                    n->_size = area.zw;
                }
            }
            // Docking starts only from explicit Dock title/grip/Tab handlers. A client drag can
            // belong to a table column, content split, selection or scrollbar; OS title drags move the host.
            OnEvent(e);
            static UI::UILayer *layer = nullptr;
            if (layer == nullptr)
            {
                for (Layer *l: Application::Get().GetLayerStack())
                {
                    if (dynamic_cast<UI::UILayer *>(l))
                    {
                        layer = dynamic_cast<UI::UILayer *>(l);
                        break;
                    }
                }
            }
            if (!e.Handled())
                layer->OnEvent(e);
        }
        
        void DockManager::WriteNodeData(DockNode *n)
        {
            if (!n || !n->_is_valid)
                return;
            DockNodeData data;
            data._type_id = n->_type == DockNode::EType::kLeaf && n->_window ? n->_window->GetType()->FullName() : "null";
            data._id = n->_id;
            data._parent_id = n->_parent ? n->_parent->_id : UINT32_MAX;
            data._type = static_cast<u32>(n->_type);
            data._is_vertical_split = n->_is_vertical_split;
            data._split_ratio = n->_split_ratio;
            data._position = n->_position;
            data._size = n->_size;
            data._flags = n->_flags;
            auto [wx, wy] = n->_own_window->GetWindowPosition();
            data._window_position = {(f32) wx, (f32)wy};
            auto [ww, wh] = n->_own_window->GetWindowSize();
            data._window_size = {(f32) ww, (f32) wh};
            data._title = n->_type == DockNode::EType::kLeaf && n->_window ? n->_window->GetTitle() : "null";
            data._window_id = n->_own_window == Application::Get().GetWindowPtr() ? 0u : 999u;
            data._tab_id = n->_tab ? std::to_string(n->_tab->ActiveIndex()) : "";
            if (n->_type == DockNode::EType::kLeaf && n->_window)
            {
                SaveWindowPlacement(n->_window.get(), n);
                SaveDockLayoutState(n->_window.get(), data._window_state);
            }
            _node_data_array._node_data.push_back(data);
            if (n->_type == DockNode::EType::kSplit)
            {
                WriteNodeData(n->_left.get());
                WriteNodeData(n->_right.get());
            }
            else if (n->_type == DockNode::EType::kTab && n->_tab)
            {
                for (const auto &tab_item : *n->_tab)
                {
                    if (auto tab_window = std::dynamic_pointer_cast<DockWindow>(tab_item))
                    {
                        DockNodeData child;
                        child._type_id = tab_window->GetType()->FullName();
                        child._id = _next_serialize_node_id++;
                        child._parent_id = n->_id;
                        child._type = static_cast<u32>(DockNode::EType::kLeaf);
                        child._is_vertical_split = true;
                        child._split_ratio = 0.5f;
                        child._title = tab_window->GetTitle();
                        child._window_id = data._window_id;
                        child._tab_id = "";
                        child._window_position = data._window_position;
                        child._window_size = data._window_size;
                        child._position = n->_position;
                        child._size = n->_size;
                        child._flags = tab_window->_flags;
                        SaveWindowPlacement(tab_window.get(), n);
                        SaveDockLayoutState(tab_window.get(), child._window_state);
                        _node_data_array._node_data.push_back(child);
                    }
                    else if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(tab_item))
                    {
                        auto split_node = split_item->Node();
                        DockNode *old_parent = split_node->_parent;
                        split_node->_parent = n;
                        WriteNodeData(split_node.get());
                        split_node->_parent = old_parent;
                    }
                }
            }
        }

        void DockManager::SaveWindowPlacement(DockWindow *dock, DockNode *node)
        {
            if (dock == nullptr || node == nullptr || node->_own_window == nullptr)
                return;

            DockWindowPlacement placement;
            placement._dock_id = dock->GetDockPersistenceId();
            if (placement._dock_id.empty())
                return;
            placement._position = node->_position;
            placement._size = node->_size;
            auto [window_x, window_y] = node->_own_window->GetWindowPosition();
            placement._native_window_position = {(f32) window_x, (f32) window_y};
            auto [window_width, window_height] = node->_own_window->GetWindowSize();
            placement._native_window_size = {(f32) window_width, (f32) window_height};
            placement._is_external_window = node->_own_window != Application::Get().GetWindowPtr();
            _window_placement_map[placement._dock_id] = std::move(placement);
        }

        void DockManager::SyncWindowPlacementArray()
        {
            _node_data_array._window_placements.clear();
            for (const auto &[dock_id, placement] : _window_placement_map)
                _node_data_array._window_placements.push_back(placement);
        }

        Window *DockManager::CreateNewWindow(String title, u16 ww, u16 wh, bool is_sync)
        {
            u32 window_flags = kWindow_NoTitleBar;
            if (Application::Get().GetGraphicsMode() == EApplicationGraphicsMode::kHiddenCompat)
                window_flags |= kWindow_Hidden;

            if (!is_sync && !Application::IsMainThread())
            {
                std::future<Scope<Window>> w = Application::Get()._dispatcher.Enqueue(
                    [title, ww, wh, window_flags]() { return WindowFactory::Create(title, ww, wh, window_flags); });
                _float_windows.emplace_back(std::move(w.get()));
            }
            else
            {
                _float_windows.emplace_back(WindowFactory::Create(title, ww, wh, window_flags));
            }
            auto new_window = _float_windows.back().get();
            new_window->SetEventHandler(std::bind(&DockManager::WindowEventHandler, this, std::placeholders::_1));
            Render::GraphicsContext::Get().RegisterWindow(new_window);
            return new_window;
        }

        void DockManager::BringNodeWidgetsToFront(DockNode *node)
        {
            if (node == nullptr)
                return;
            auto *ui_manager = UI::UIManager::Get();
            switch (node->_type)
            {
            case DockNode::EType::kLeaf:
                if (node->_window)
                {
                    ui_manager->BringToFrontSilently(node->_window->ContentWidget());
                    ui_manager->BringToFrontSilently(node->_window->TitleWidget());
                }
                break;
            case DockNode::EType::kSplit:
                BringNodeWidgetsToFront(node->_left.get());
                BringNodeWidgetsToFront(node->_right.get());
                break;
            case DockNode::EType::kTab:
                if (node->_tab)
                {
                    if (auto active_item = node->_tab->ActiveItem())
                    {
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(active_item))
                            BringNodeWidgetsToFront(split_item->Node().get());
                        else if (auto *primary_window = active_item->PrimaryWindow())
                        {
                            ui_manager->BringToFrontSilently(primary_window->ContentWidget());
                            ui_manager->BringToFrontSilently(primary_window->TitleWidget());
                        }
                    }
                    ui_manager->BringToFrontSilently(node->_tab->TitleWidget());
                }
                break;
            default:
                break;
            }
        }

        void DockManager::SendNodeWidgetsToBack(DockNode *node)
        {
            if (node == nullptr)
                return;
            auto *ui_manager = UI::UIManager::Get();
            switch (node->_type)
            {
            case DockNode::EType::kLeaf:
                if (node->_window)
                {
                    ui_manager->SendToBack(node->_window->TitleWidget());
                    ui_manager->SendToBack(node->_window->ContentWidget());
                }
                break;
            case DockNode::EType::kSplit:
                SendNodeWidgetsToBack(node->_right.get());
                SendNodeWidgetsToBack(node->_left.get());
                break;
            case DockNode::EType::kTab:
                if (node->_tab)
                {
                    ui_manager->SendToBack(node->_tab->TitleWidget());
                    if (auto active_item = node->_tab->ActiveItem())
                    {
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(active_item))
                            SendNodeWidgetsToBack(split_item->Node().get());
                        else if (auto *primary_window = active_item->PrimaryWindow())
                        {
                            ui_manager->SendToBack(primary_window->TitleWidget());
                            ui_manager->SendToBack(primary_window->ContentWidget());
                        }
                    }
                }
                break;
            default:
                break;
            }
        }

        void DockManager::NormalizeWindowWidgetOrder(Window *window)
        {
            if (window == nullptr)
                return;
            auto it = _float_nodes.find(window);
            if (it == _float_nodes.end())
                return;
            for (auto &node : it->second)
            {
                if (node && (node->_flags & EDockWindowFlag::kFullSize) != 0u)
                    SendNodeWidgetsToBack(node.get());
            }
        }
        
        void DockManager::RequestFocus(DockWindow *w)
        {
            if (w == nullptr)
                return;

            if (_focused_window != nullptr && _focused_window != w)
                _focused_window->SetFocus(false);

            _focused_node = FindNodeByWindow(w);
            _focused_window = _focused_node ? w : nullptr;
            if (_focused_node == nullptr)
                return;
            if ((_focused_node->_flags & EDockWindowFlag::kFullSize) == 0u)
                BringNodeWidgetsToFront(_focused_node);
            NormalizeWindowWidgetOrder(_focused_node->_own_window);
        }

        bool DockManager::IsFocused(DockWindow *w) const
        {
            return w != nullptr && _focused_window == w;
        }

        bool DockManager::IsTabItemFocused(const IDockTabItem *item) const
        {
            return item != nullptr && _focused_window != nullptr && item->ContainsWindow(_focused_window);
        }

        bool DockManager::HasDock(StringView persistence_id) const
        {
            std::function<bool(const DockNode *)> has_dock = [&](const DockNode *node) -> bool
            {
                if (node == nullptr || !node->_is_valid)
                    return false;
                if (node->_type == DockNode::EType::kLeaf)
                    return node->_window != nullptr && node->_window->GetDockPersistenceId() == persistence_id;
                if (node->_type == DockNode::EType::kSplit)
                    return has_dock(node->_left.get()) || has_dock(node->_right.get());
                if (node->_tab == nullptr)
                    return false;
                for (const auto &item : *node->_tab)
                {
                    if (auto *window = item->PrimaryWindow(); window != nullptr &&
                        window->GetDockPersistenceId() == persistence_id)
                        return true;
                    if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                        split_item != nullptr && has_dock(split_item->Node().get()))
                        return true;
                }
                return false;
            };

            for (const auto &[window, nodes] : _float_nodes)
                for (const auto &node : nodes)
                    if (has_dock(node.get()))
                        return true;
            return false;
        }

        DockNode *DockManager::FindNodeByWindow(DockWindow *w)
        {
            std::function<DockNode *(DockNode *)> find_node = [&](DockNode *node) -> DockNode *
            {
                if (node == nullptr || !node->_is_valid)
                    return nullptr;
                if (node->_type == DockNode::EType::kLeaf)
                    return node->_window.get() == w ? node : nullptr;
                if (node->_type == DockNode::EType::kSplit)
                {
                    if (DockNode *found = find_node(node->_left.get()))
                        return found;
                    return find_node(node->_right.get());
                }
                if (node->_tab)
                {
                    for (const auto &item : *node->_tab)
                    {
                        if (auto window_item = std::dynamic_pointer_cast<DockWindow>(item); window_item.get() == w)
                            return node;
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item))
                        {
                            if (DockNode *found = find_node(split_item->Node().get()))
                                return found;
                        }
                    }
                }
                return nullptr;
            };
            for (auto &it: _float_nodes)
            {
                auto &[window, nodes] = it;
                for (auto &n: nodes)
                {
                    if (DockNode *found = find_node(n.get()))
                        return found;
                }
            }
            return nullptr;
        }
    } // namespace Editor
} // namespace Ailu
