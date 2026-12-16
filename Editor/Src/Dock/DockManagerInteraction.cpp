#include "Framework/Common/Log.h"
#include "DockManagerInternal.h"
#include "Framework/Events/MouseEvent.h"

namespace Ailu
{
    namespace Editor
    {
        static void DrawTreeNode(DockNode *node, int depth, int &row)
        {
            return;
            //if (!node) return;

            static const char *s_type_str[] = {"Split", "Tab", "Leaf"};

            // 先画当前节点
            String label = "null";
            if (node)
            {
                if (node->_window)
                    label = node->_window->GetTitle();
                else
                    label = s_type_str[(int) node->_type];
                if (node->_tab)
                {
                    label.append(": ");
                    for (auto t: *node->_tab)
                    {
                        label.append(t->GetTitle());
                        label.append(",");
                    }
                }
            }
            Vector2f pos(50.0f + depth * 50.0f, 200.0f + row * 30.0f);
            UI::UIRenderer::Get()->DrawText(label, pos);

            row++;// 下一行
            if (!node)
                return;
            // 再递归左右子
            DrawTreeNode(node->_left.get(), depth + 1, row);
            DrawTreeNode(node->_right.get(), depth + 1, row);
        }

        void DockManager::Update(f32 dt)
        {
            PROFILE_BLOCK_CPU("DockManager::Update")
            ApplyLayoutReset();
            Vector<Window *> pending_close_windows = std::move(_pending_close_windows);
            _pending_close_windows.clear();
            for (Window *window : pending_close_windows)
                Application::Get()._dispatcher.Enqueue([this, window]()
                {
                    if (IsInitialized() && &Get() == this)
                        CloseFloatWindow(window);
                });
            if (!_pending_remove_docks.empty())
            {
                Vector<DockWindow *> pending_remove_docks = std::move(_pending_remove_docks);
                _pending_remove_docks.clear();
                for (DockWindow *dock: pending_remove_docks)
                {
                    if (FindNodeByWindow(dock) != nullptr)
                        RemoveDock(dock);
                }
            }
            if (_is_any_float_node_invalid)
            {
                for (auto& it: _float_nodes)
                {
                    std::erase_if(it.second, [](Ref<DockNode> e) -> bool
                                  { return !e->_is_valid; });
                }
                _is_any_float_node_invalid = false;
            }
            if (!_is_any_floating)
            {
                HandleNodeResize();
            }

            if (_is_any_floating)
            {
                Vector2f global_pos = Input::GetGlobalMousePos();
                if (!_can_draw_float_preview && !Input::IsKeyDown(EKey::kLBUTTON))
                {
                    CancelFloatWindow();
                }
                else if (_can_draw_float_preview)
                {
                    OnWindowFloat(false);
                    Window *preview_window = _dock_preview_window ? _dock_preview_window : FindDockPreviewWindow(_float_nodes, global_pos);
                    if (!preview_window && _floating_preview_node)
                        preview_window = _floating_preview_node->_own_window;
                    if (!Input::IsKeyDown(EKey::kLBUTTON) && _floating_preview_node)
                    {
                        Window *drop_window = _dock_quad_hover_node ? _dock_quad_hover_node->_own_window : _dock_preview_window;
                        if (!drop_window)
                            drop_window = preview_window;
                        EndFloatWindow(GlobalToWindowPos(drop_window, global_pos));
                        _can_draw_float_preview = false;
                    }
                }
                else
                {
                    f32 dx = abs(global_pos.x - _float_node_start_pos.x), dy = abs(global_pos.y - _float_node_start_pos.y);
                    if (dx >= 10.0f || dy >= 10.0f)
                    {
                        _can_draw_float_preview = true;
                    }
                    else
                        _can_draw_float_preview = false;
                    LOG_INFO("_can_draw_float_preview: {}", _can_draw_float_preview ? "true" : "false");
                }
            }
            f32 offset_y = 10.0f;
            i32 row = 0;
            for (auto &it: _float_nodes)
            {
                auto &[window, nodes] = it;
                // Native hosts own outer movement/resizing; reserve only title whitespace so tabs,
                // dock grips and title actions retain client input for docking and button interaction.
                std::vector<std::tuple<f32, f32, f32, f32>> drag_areas;
                std::function<void(DockNode *)> collect_drag_areas = [&](DockNode *node)
                {
                    if (!node || !node->_is_valid)
                        return;
                    if (node->_type == DockNode::EType::kSplit)
                    {
                        collect_drag_areas(node->_left.get());
                        collect_drag_areas(node->_right.get());
                        return;
                    }
                    Vector4f rect = Vector4f::kZero;
                    if (node->_type == DockNode::EType::kTab && node->_tab)
                        rect = node->_tab->DragArea();
                    else if (node->_window && (node->_window->_flags & EDockWindowFlag::kNoTitleBar) == 0u)
                        rect = node->_window->DragArea();
                    if (rect.z > 0.0f && rect.w > 0.0f)
                        drag_areas.emplace_back(rect.x, rect.y, rect.z, rect.w);
                };
                for (auto &node: nodes)
                {
                    node->UpdateLayout(dt);
                    node->Update(dt);
                    node->TickBackground(dt);
                    if (window != Application::Get().GetWindowPtr())
                        collect_drag_areas(node.get());
                    DrawTreeNode(node.get(), 0u, row);
                    //UI::UIRenderer::Get()->DrawText(node->_window->GetTitle(), Vector2f(500.0f, offset_y), 16u, Vector2f::kOne, Colors::kWhite);
                    offset_y += 20.0f;
                }
                if (window != Application::Get().GetWindowPtr())
                    window->ReserveAreas(drag_areas);
            }
        }

        static void FindFloatWindow(DockNode *node, DockWindow *w, DockNode **out)
        {
            if (!node || !node->_is_valid || out == nullptr || *out != nullptr)
                return;
            if (node->_type == DockNode::EType::kLeaf)
            {
                if (node->_window.get() == w)
                    *out = node;
            }
            else if (node->_type == DockNode::EType::kSplit)
            {
                if (node->_left)
                    FindFloatWindow(node->_left.get(), w, out);
                if (*out == nullptr && node->_right)
                    FindFloatWindow(node->_right.get(), w, out);
            }
            else
            {
                if (node->_tab)
                {
                    if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(node->_tab->ActiveItem()))
                        FindFloatWindow(split_item->Node().get(), w, out);
                    if (*out != nullptr)
                        return;
                    if (node->_tab->Contains(w))
                        *out = node;
                }
            }
        }

        void DockManager::BeginFloatWindow(DockWindow *w)
        {
            if (w == nullptr || _floating_preview_node != nullptr || _resizing_node != nullptr)
                return;
            DockNode *source_node = nullptr;
            for (auto &it: _float_nodes)
            {
                auto &[window, nodes] = it;
                for (auto &n: nodes)
                {
                    FindFloatWindow(n.get(), w, &source_node);
                    if (source_node)
                        break;
                }
                if (source_node)
                    break;
            }
            if (source_node == nullptr)
            {
                LOG_ERROR("DockManager::BeginFloatWindow: window not belong to any node!");
                return;
            }
            _floating_preview_window = w;
            _is_any_floating = true;
            _is_floating_whole_node = false;
            _is_float_on_cancel_area = false;
            if (!IsWorkspaceWindow(w))
            {
                i32 source_tab_index = -1;
                DockNode *container = FindNodeContainingWindow(w, &source_tab_index);
                WorkspaceRestoreTarget target = ComputeRestoreTarget(container, source_tab_index);
                if (target._anchor_node_id != UINT32_MAX)
                    _float_restore_targets[w] = target;
            }
            // A title drag belongs to the node that owns the hit title bar. Do not promote a leaf to an
            // ancestor split here: that makes dragging the empty part of one dock title move every sibling.
            _floating_preview_node = source_node;
            _float_node_start_pos = Input::GetGlobalMousePos();
            _is_float_node_external_window = _floating_preview_node->_own_window != &Application::Get().GetWindow();
            LOG_INFO("DockManager::BeginFloatWindow: {}{}", w->GetTitle(), _is_floating_whole_node ? " (whole split)" : "");
        }

        void DockManager::BeginFloatNode(DockNode *w)
        {
            if (_floating_preview_node || _resizing_edge_dir)
                return;
            if (w == nullptr || w->IsEmpty())
                return;
            if (w->_type == DockNode::EType::kLeaf)
                _floating_preview_window = w->_window.get();
            else if (w->_type == DockNode::EType::kTab && w->_tab && w->_tab->TabCount() > 0)
                _floating_preview_window = w->_tab->ActivePrimaryWindow();
            else
                _floating_preview_window = nullptr;
            _is_any_floating = true;
            _is_floating_whole_node = true;
            _floating_preview_node = w;
            _is_float_on_cancel_area = false;
            _float_node_start_pos = Input::GetGlobalMousePos();
            _is_float_node_external_window = w->_own_window != &Application::Get().GetWindow();
            LOG_INFO("DockManager::BeginFloatNode: {}", _floating_preview_window ? _floating_preview_window->GetTitle() : "composite");
        }

        void DockManager::EndFloatWindow(Vector2f drop_pos)
        {
            if (!_floating_preview_node)
            {
                CancelFloatWindow();
                return;
            }
            // Layout/host changes can retire UI cache textures referenced by the previous render frame.
            // Drain before mutating widgets, not only later when the empty native host is destroyed.
            auto &app = Application::Get();
            const bool restore_render_thread = app._is_multi_thread_rendering.load();
            app.SetMultiThreadRendering(false);
            Render::GraphicsContext::Get().WaitForGpu();
            // DockTo can consume the source node when merging its window into another tab.
            Ref<DockNode> preview_ref = _floating_preview_node->shared_from_this();
            Window *source_window = preview_ref->_own_window;
            auto make_node_from_tab_item = [&](const Ref<IDockTabItem> &tab_item) -> Ref<DockNode>
            {
                if (!tab_item)
                    return nullptr;
                if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(tab_item))
                {
                    auto new_node = split_item->Node();
                    new_node->_parent = nullptr;
                    new_node->_position = drop_pos;
                    new_node->_size = split_item->Size();
                    new_node->SetDockedWindowState(false);
                    return new_node;
                }
                if (auto window_item = std::dynamic_pointer_cast<DockWindow>(tab_item))
                {
                    auto new_node = MakeRef<DockNode>();
                    new_node->_position = drop_pos;
                    new_node->_size = window_item->Size();
                    new_node->_window = window_item;
                    new_node->SetDockedWindowState(false);
                    return new_node;
                }
                return nullptr;
            };
            auto detach_active_tab = [&](DockNode *tab_node, bool &out_is_tab_empty) -> Ref<DockNode>
            {
                AL_ASSERT(tab_node != nullptr && tab_node->_type == DockNode::EType::kTab && tab_node->_tab != nullptr);
                Ref<IDockTabItem> active_item = tab_node->_tab->RemoveActiveItem();
                out_is_tab_empty = tab_node->_tab->TabCount() == 0;
                tab_node->NormalizeTabNode();
                return make_node_from_tab_item(active_item);
            };
            auto finish_float = [&]()
            {
                CancelFloatWindow();
                // Source normalization/center merging can replace or release the focused node.
                _focused_node = _focused_window ? FindNodeByWindow(_focused_window) : nullptr;
                RequestCleanupWindowIfEmpty(source_window);
                if (restore_render_thread)
                    app.SetMultiThreadRendering(true);
                LOG_INFO("DockManager::EndFloatWindow: at pos: {}", drop_pos.ToString());
            };
            // Cancellation must win before any detach, tab extraction or whole-node transfer.
            if (_is_float_on_cancel_area)
            {
                finish_float();
                return;
            }
            const bool is_hover_self = _dock_quad_hover_node != nullptr &&
                                       _floating_preview_node->ContainsNode(_dock_quad_hover_node);
            // Only releases outside every Editor host create a native window. Empty client areas still cancel.
            const Vector2f global_pos = Input::GetGlobalMousePos();
            if (_dock_quad_hover_area == EDockArea::kFloat && FindDockPreviewWindow(_float_nodes, global_pos) == nullptr)
            {
                // Tab normalization and tree edits may release the source's last owner.
                Ref<DockNode> source_ref = _floating_preview_node->shared_from_this();
                Ref<DockNode> detached_node = source_ref;
                if (!_is_floating_whole_node && source_ref->_type == DockNode::EType::kTab)
                {
                    bool is_tab_empty = false;
                    detached_node = detach_active_tab(source_ref.get(), is_tab_empty);
                    if (is_tab_empty)
                    {
                        DetachFromTree(source_ref.get());
                        UntrackFloatNode(source_ref.get());
                        MarkDeleteNode(source_ref.get());
                    }
                }
                else
                {
                    DetachFromTree(source_ref.get());
                }
                if (detached_node)
                {
                    const u16 width = static_cast<u16>(std::clamp(detached_node->_size.x, 1.0f, 65535.0f));
                    const u16 height = static_cast<u16>(std::clamp(detached_node->_size.y, 1.0f, 65535.0f));
                    Window *new_window = CreateNewWindow("DockWindow", width, height);
                    new_window->SetPosition(static_cast<i32>(global_pos.x), static_cast<i32>(global_pos.y));
                    UntrackFloatNode(detached_node.get());
                    detached_node->SetOwnWindow(new_window);
                    detached_node->_position = Vector2f::kZero;
                    detached_node->_size = {static_cast<f32>(width), static_cast<f32>(height)};
                    detached_node->_flags |= EDockWindowFlag::kFullSize;
                    detached_node->SetDockedWindowState(true);
                    TryAddFloatNode(detached_node);
                    _roots.push_back(detached_node.get());
                    detached_node->UpdateLayout(0.0f);
                }
                finish_float();
                return;
            }
            // A release inside a host but outside the docking hints leaves the source tree intact.
            if (_dock_quad_hover_area == EDockArea::kFloat && !is_hover_self)
            {
                finish_float();
                return;
            }
            if (is_hover_self && !_is_float_on_cancel_area && IsDockedNode(_floating_preview_node))
            {
                if (_is_floating_whole_node || _floating_preview_node->_type == DockNode::EType::kLeaf)
                {
                    DetachFromTree(_floating_preview_node);
                }
                else if (_floating_preview_node->_type == DockNode::EType::kTab)
                {
                    bool is_tab_empty = false;
                    Ref<DockNode> new_node = detach_active_tab(_floating_preview_node, is_tab_empty);
                    if (new_node)
                        TryAddFloatNode(new_node);
                    if (is_tab_empty)
                        DetachFromTree(_floating_preview_node);
                }
                finish_float();
                return;
            }
            if (_is_floating_whole_node)
            {
                if (_dock_quad_hover_node && !is_hover_self)
                {
                    if (_dock_quad_hover_area != EDockArea::kFloat)
                    {
                        if (_floating_preview_node->_parent)
                            DetachFromTree(_floating_preview_node);
                        _floating_preview_node->DockTo(_dock_quad_hover_node, _dock_quad_hover_area);
                    }
                }
                else if (_dock_quad_hover_area != EDockArea::kFloat)
                {
                    _floating_preview_node->DockTo(nullptr, _dock_quad_hover_area);
                }
                finish_float();
                return;
            }
            if (_dock_quad_hover_node)
            {
                if (_floating_preview_node->_type == DockNode::EType::kLeaf)
                {
                    //在当前拖动节点上释放
                    if (_dock_quad_hover_node == _floating_preview_node)
                    {
                        //没有释放在标题栏
                        if (!_is_float_on_cancel_area)
                        {
                            LOG_INFO("DockManager::EndFloatWindow: detach self...");
                            DetachFromTree(_floating_preview_node);
                        }
                    }
                    else//释放在其他节点上
                    {
                        String src_title = _floating_preview_window->GetTitle();
                        String dst_title = _dock_quad_hover_node->_window ? _dock_quad_hover_node->_window->GetTitle() : "null";
                        auto t = StaticEnum<EDockArea>();
                        LOG_INFO("Window: {} dock to the {} of {}", src_title, t->GetNameByEnum(_dock_quad_hover_area), dst_title);
                        DetachFromTree(_floating_preview_node);
                        _floating_preview_node->DockTo(_dock_quad_hover_node, _dock_quad_hover_area);
                    }
                }
                else if (_floating_preview_node->_type == DockNode::EType::kTab)
                {
                    //在当前拖动节点上释放
                    if (_dock_quad_hover_node == _floating_preview_node)
                    {
                        //没有释放在标题栏
                        if (!_is_float_on_cancel_area)
                        {
                            LOG_INFO("DockManager::EndFloatWindow: detach self...");
                            bool is_tab_empty = false;
                            auto new_node = detach_active_tab(_floating_preview_node, is_tab_empty);
                            TryAddFloatNode(new_node);
                            if (is_tab_empty)
                                DetachFromTree(_floating_preview_node);
                        }
                    }
                    else
                    {
                        bool is_tab_empty = false;
                        auto new_node = detach_active_tab(_floating_preview_node, is_tab_empty);
                        new_node->DockTo(_dock_quad_hover_node, _dock_quad_hover_area);
                        if (is_tab_empty)
                            DetachFromTree(_floating_preview_node);
                    }
                    LOG_INFO("DockManager::EndFloatWindow dock to tab");
                }
                else
                {
                    LOG_ERROR("DockManager::EndFloatWindow dock to split node not allow");
                }
            }
            else
            {
                //没有停靠至任意一个节点，通用的逻辑的detach当前节点，将其附加到主窗口（可选），如果父节点存在的话，则需要将子节点置空
                if (auto parent = _floating_preview_node->_parent; parent != nullptr)
                {
                    if (_floating_preview_node->_type == DockNode::EType::kLeaf)
                    {
                        DetachFromTree(_floating_preview_node);
                        if (_dock_quad_hover_area != EDockArea::kFloat)
                            _floating_preview_node->DockTo(nullptr, _dock_quad_hover_area);
                    }
                    else if (_floating_preview_node->_type == DockNode::EType::kTab)
                    {
                        bool is_tab_empty = false;
                        auto new_node = detach_active_tab(_floating_preview_node, is_tab_empty);
                        if (is_tab_empty)
                            DetachFromTree(_floating_preview_node);
                        if (_dock_quad_hover_area != EDockArea::kFloat)
                            new_node->DockTo(nullptr, _dock_quad_hover_area);
                    }
                    else
                    {
                        AL_ASSERT(false);
                    }
                }
                else
                {
                    if (_floating_preview_node->_type == DockNode::EType::kTab)
                    {
                        bool is_tab_empty = false;
                        auto new_node = detach_active_tab(_floating_preview_node, is_tab_empty);
                        if (is_tab_empty)
                            MarkDeleteNode(_floating_preview_node);
                        if (_dock_quad_hover_area != EDockArea::kFloat)
                            new_node->DockTo(nullptr, _dock_quad_hover_area);
                        TryAddFloatNode(new_node);
                    }
                    else if (_floating_preview_node->_type == DockNode::EType::kLeaf)
                    {
                        if (_dock_quad_hover_area != EDockArea::kFloat)
                            _floating_preview_node->DockTo(nullptr, _dock_quad_hover_area);
                    }
                    else if (_floating_preview_node->_type == DockNode::EType::kSplit)
                    {
                        if (_dock_quad_hover_area != EDockArea::kFloat)
                            _floating_preview_node->DockTo(nullptr, _dock_quad_hover_area);
                    }
                    else { AL_ASSERT(false); }
                }
            }
            finish_float();
        }

        void DockManager::MarkDeleteNode(DockNode *node)
        {
            node->_is_valid = false;
            _is_any_float_node_invalid = true;
        }

        static DockNode *FindDockNodeByWidget(DockNode *node, const UI::Widget *widget)
        {
            if (node == nullptr || widget == nullptr || !node->_is_valid)
                return nullptr;
            if (node->_type == DockNode::EType::kLeaf)
            {
                const bool contains_widget = node->_window &&
                                             (node->_window->TitleWidget() == widget ||
                                              node->_window->ContentWidget() == widget);
                return contains_widget ? node : nullptr;
            }
            if (node->_type == DockNode::EType::kSplit)
            {
                if (DockNode *left_node = FindDockNodeByWidget(node->_left.get(), widget))
                    return left_node;
                return FindDockNodeByWidget(node->_right.get(), widget);
            }

            if (node->_tab == nullptr)
                return nullptr;
            if (node->_tab->TitleWidget() == widget)
                return node;
            if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(node->_tab->ActiveItem()))
                return FindDockNodeByWidget(split_item->Node().get(), widget);
            if (DockWindow *active_window = node->_tab->ActivePrimaryWindow())
            {
                if (active_window->TitleWidget() == widget || active_window->ContentWidget() == widget)
                    return node;
            }
            return nullptr;
        }

        void DockManager::DrawFloatingShadow()
        {
            auto *renderer = UI::UIRenderer::Get();
            if (renderer == nullptr)
                return;

            Window *main_window = &Application::Get().GetWindow();
            constexpr f32 kShadowSpread = UI::UIRenderer::kWindowShadowSpread;
            constexpr f32 kShadowOffset = 0.0f;

            for (auto &[window, nodes] : _float_nodes)
            {
                if (window == nullptr)
                    continue;

                for (auto &node : nodes)
                {
                    if (!node || !node->_is_valid)
                        continue;
                    if (window == main_window && ((node->_flags & EDockWindowFlag::kFullSize) != 0u || node->_parent != nullptr))
                        continue;

                    const Vector2f shadow_pos = node->_position + Vector2f{kShadowOffset, kShadowOffset};
                    const Vector2f shadow_size = node->_size + Vector2f{kShadowSpread * 2.0f, kShadowSpread * 2.0f};
                    renderer->DrawWindowShadow(window,
                                               {shadow_pos - Vector2f{kShadowSpread, kShadowSpread}, shadow_size},
                                               Color(0.0f, 0.0f, 0.0f, UI::UIRenderer::kWindowShadowOpacity),
                                               Vector4f(g_editor_style._window_corner_radius));
                }
            }
        }

        void DockManager::DrawFloatingPreview()
        {
            if (!_is_any_floating || !_can_draw_float_preview || _floating_preview_node == nullptr)
                return;
            const Vector2f global_pos = Input::GetGlobalMousePos();
            auto *renderer = UI::UIRenderer::Get();
            const Vector4f source_rect = {_floating_preview_node->_position, _floating_preview_node->_size};
            Color veil = g_editor_style._window_bg_color;
            veil.a = 0.72f;
            renderer->DrawWindowQuad(_floating_preview_node->_own_window, source_rect, ColorBrush(veil));
            DrawDockDropTarget(_floating_preview_node->_own_window, source_rect, "", true, false);
            OnWindowFloat(true);
            const f32 cancel_height = _floating_preview_node->_tab ? _floating_preview_node->_tab->TitleHeight() :
                                      std::max(32.0f, g_editor_style._window_title_height);
            const Vector4f cancel_rect = DockCancelDropRect(source_rect.xy, source_rect.zw, cancel_height);
            const String cancel_label = cancel_rect.z < 150.0f ? "Cancel" :
                                        _is_float_on_cancel_area ? "Release to cancel" : "Drop here to cancel";
            DrawDockDropTarget(_floating_preview_node->_own_window, cancel_rect, cancel_label);
            Window *preview_window = _dock_preview_window ? _dock_preview_window : FindDockPreviewWindow(_float_nodes, global_pos);
            if (!preview_window && _floating_preview_node)
                preview_window = _floating_preview_node->_own_window;
            const Vector2f pos = GlobalToWindowPos(preview_window, global_pos);
            String title = _floating_preview_window ? _floating_preview_window->GetTitle() : "Dock group";
            const Vector2f card_size = {std::clamp(static_cast<f32>(preview_window->GetWidth()) - 32.0f, 80.0f, 340.0f),
                                       std::clamp(static_cast<f32>(preview_window->GetHeight()) - 48.0f, 80.0f, 140.0f)};
            const f32 max_title_width = card_size.x - 24.0f;
            if (renderer->CalculateTextSize(title, 12).x > max_title_width)
            {
                // Window titles can be UTF-8; remove complete code points before appending the ellipsis.
                do
                {
                    auto end = title.size() - 1;
                    while (end > 0 && (static_cast<unsigned char>(title[end]) & 0xc0) == 0x80)
                        --end;
                    title.resize(end);
                } while (!title.empty() && renderer->CalculateTextSize(title + "...", 12).x > max_title_width);
                title += "...";
            }
            constexpr f32 kPreviewTilt = -0.0436332313f; // -2.5 degrees, matching the B-2 reference.
            const Vector2f card_pos = PlaceDockPreview(pos, card_size,
                {static_cast<f32>(preview_window->GetWidth()), static_cast<f32>(preview_window->GetHeight())}, kPreviewTilt);
            const Vector2f pivot = card_pos + card_size * 0.5f;
            const Matrix4x4f card_transform = MatrixTranslation(-pivot.x, -pivot.y, 0.0f) * MatrixRotationZ(kPreviewTilt) *
                                             MatrixTranslation(pivot.x, pivot.y, 0.0f);
            renderer->SetWindowDrawTransform(card_transform);
            renderer->DrawWindowShadow(preview_window, {card_pos - Vector2f{8.0f, 4.0f}, card_size + Vector2f{16.0f, 16.0f}},
                                       Color(0.0f, 0.0f, 0.0f, 0.20f), Vector4f(10.0f));
            renderer->DrawWindowQuad(preview_window, {card_pos, card_size}, ColorBrush(g_editor_style._window_bg_color), Vector4f(10.0f));
            DrawDockDropTarget(preview_window, {card_pos, card_size}, "", false, false);
            renderer->DrawWindowQuad(preview_window, {card_pos.x + 1.0f, card_pos.y + 31.0f, card_size.x - 2.0f, 1.0f},
                                     ColorBrush(g_editor_style._window_border_color));
            renderer->DrawWindowQuad(preview_window, {card_pos.x + 12.0f, card_pos.y + 30.0f,
                renderer->CalculateTextSize(title, 12).x, 2.0f}, ColorBrush(g_editor_style._dock_hint_border_color));
            const Vector4f content_rect = {card_pos + Vector2f{10.0f, 40.0f}, card_size - Vector2f{20.0f, 50.0f}};
            if (!_is_floating_whole_node && _floating_preview_window != nullptr)
                renderer->DrawWindowWidgetPreview(preview_window, _floating_preview_window->ContentWidget(), content_rect);
            else if (source_rect.z > 0.0f && source_rect.w > 0.0f)
            {
                const f32 scale = std::min(content_rect.z / source_rect.z, content_rect.w / source_rect.w);
                const Vector2f offset = content_rect.xy + (content_rect.zw - source_rect.zw * scale) * 0.5f;
                auto paint_widget = [&](UI::Widget *widget)
                {
                    if (widget == nullptr || widget->_visibility != UI::EVisibility::kVisible || widget->Root() == nullptr)
                        return;
                    const Vector4f rect = widget->Root()->GetArrangeRect();
                    renderer->DrawWindowWidgetPreview(preview_window, widget,
                        {offset + (rect.xy - source_rect.xy) * scale, widget->GetSize() * scale});
                };
                std::function<void(DockNode *)> paint_node = [&](DockNode *node)
                {
                    if (node == nullptr)
                        return;
                    if (node->_type == DockNode::EType::kSplit)
                    {
                        paint_node(node->_left.get());
                        paint_node(node->_right.get());
                    }
                    else if (node->_type == DockNode::EType::kTab && node->_tab)
                    {
                        paint_widget(node->_tab->TitleWidget());
                        if (auto item = std::dynamic_pointer_cast<DockNodeTabItem>(node->_tab->ActiveItem()))
                            paint_node(item->Node().get());
                        else if (auto *window = node->_tab->ActivePrimaryWindow())
                            paint_widget(window->ContentWidget());
                    }
                    else if (node->_window)
                    {
                        paint_widget(node->_window->TitleWidget());
                        paint_widget(node->_window->ContentWidget());
                    }
                };
                paint_node(_floating_preview_node);
            }
            renderer->DrawWindowText(preview_window, title, card_pos + Vector2f{12.0f, 10.0f}, 12.0f,
                                     g_editor_style._window_title_text_color);
            renderer->SetWindowDrawTransform(Matrix4x4f::Identity());
            const String hint = _is_float_on_cancel_area ? "Release to cancel" :
                                _dock_quad_hover_area == EDockArea::kFloat ? "Release to detach" : "Release to dock";
            if (_dock_quad_hover_area == EDockArea::kFloat)
            {
                const Vector2f hint_size = renderer->CalculateTextSize(hint, 11);
                const Vector2f hint_pos = card_pos + Vector2f{0.0f, card_size.y + 6.0f};
                renderer->DrawWindowQuad(preview_window, {hint_pos, hint_size + Vector2f{16.0f, 8.0f}},
                                         ColorBrush(g_editor_style._window_bg_color), Vector4f(5.0f));
                renderer->DrawWindowText(preview_window, hint, hint_pos + Vector2f{8.0f, 4.0f}, 11.0f,
                                         g_editor_style._dock_hint_border_color);
            }
        }

        void DockManager::OnWindowFloat(bool draw_preview)
        {
            Vector2f pos = Input::GetGlobalMousePos();
            //Vector2f pos = Input::GetMousePos();
            Vector2f size = Vector2f::kZero, start_pos = Vector2f::kZero;
            AL_ASSERT(_floating_preview_node != nullptr);
            _dock_quad_hover_node = nullptr;
            _dock_preview_window = nullptr;
            _dock_quad_hover_area = EDockArea::kFloat;
            _is_float_on_cancel_area = false;
            Window *hover_window = FindDockPreviewWindow(_float_nodes, pos);
            UI::Widget *top_hover_widget = nullptr;
            if (hover_window != nullptr)
            {
                const Vector2f local_pos = GlobalToWindowPos(hover_window, pos);
                top_hover_widget = FindTopHoverWidget(hover_window, local_pos);
                if (top_hover_widget != nullptr)
                {
                    auto nodes_it = _float_nodes.find(hover_window);
                    if (nodes_it != _float_nodes.end())
                    {
                        for (auto &node : nodes_it->second)
                        {
                            _dock_quad_hover_node = FindDockNodeByWidget(node.get(), top_hover_widget);
                            if (_dock_quad_hover_node != nullptr)
                                break;
                        }
                    }
                }
            }
            if (_dock_quad_hover_node != nullptr && _floating_preview_node->ContainsNode(_dock_quad_hover_node))
                _dock_quad_hover_node = _floating_preview_node;
            if (_dock_quad_hover_node != nullptr)
            {
                start_pos = _dock_quad_hover_node->_position;
                size = _dock_quad_hover_node->_size;
                _dock_preview_window = _dock_quad_hover_node->_own_window;
            }

            if (_dock_quad_hover_node == nullptr)
            {
                Window *main_window = &Application::Get().GetWindow();
                if (hover_window == main_window && top_hover_widget == nullptr)
                {
                    const Vector4f main_area = MainDockArea();
                    start_pos = main_area.xy;
                    size = main_area.zw;
                    _dock_preview_window = main_window;
                    if (draw_preview)
                        DrawDockTargetBackdrop(main_window, {start_pos, size});
                    DrawPreviewDockArea(main_window, GlobalToWindowPos(main_window, pos), size, start_pos, draw_preview);
                }
            }
            else
            {
                Window *target_window = _dock_quad_hover_node->_own_window;
                const Vector2f local_pos = GlobalToWindowPos(target_window, pos);
                if (_dock_quad_hover_node == _floating_preview_node)
                {
                    const bool is_docked = IsDockedNode(_floating_preview_node);
                    const f32 cancel_height = _floating_preview_node->_tab ? _floating_preview_node->_tab->TitleHeight() :
                                              std::max(32.0f, g_editor_style._window_title_height);
                    const Vector4f cancel_rect = DockCancelDropRect(start_pos, size, cancel_height);
                    _is_float_on_cancel_area = !is_docked || UI::UIElement::IsPointInside(local_pos, cancel_rect);
                    if (draw_preview && is_docked)
                    {
                        const Vector4f detach_rect = {start_pos + Vector2f{0.0f, cancel_rect.w},
                                                      Vector2f{size.x, std::max(0.0f, size.y - cancel_rect.w)}};
                        DrawDockDropTarget(target_window, detach_rect, "Release to detach");
                    }
                    return;
                }
                if (draw_preview)
                    DrawDockTargetBackdrop(target_window, {start_pos, size});
                if (_dock_quad_hover_node->_type == DockNode::EType::kTab &&
                    _dock_quad_hover_node->_tab->HoverTabBar(local_pos))
                {
                    _dock_quad_hover_area = EDockArea::kCenter;
                    _is_float_on_cancel_area = _dock_quad_hover_node == _floating_preview_node;
                    if (draw_preview)
                    {
                        const Vector4f bar_rect = {start_pos, Vector2f{size.x, _dock_quad_hover_node->_tab->TitleHeight()}};
                        auto *renderer = UI::UIRenderer::Get();
                        Color bar_tint = g_editor_style._dock_hint_color;
                        bar_tint.a *= 0.25f;
                        renderer->DrawWindowQuad(target_window, bar_rect, ColorBrush(bar_tint));
                        renderer->DrawWindowQuad(target_window, {bar_rect.x, bar_rect.y + bar_rect.w - 2.0f, bar_rect.z, 2.0f},
                                                 ColorBrush(g_editor_style._dock_hint_border_color));
                        const String title = _floating_preview_window ? _floating_preview_window->GetTitle() : "Dock group";
                        const Vector4f ghost_rect = _dock_quad_hover_node->_tab->DropPreviewRect(
                            UI::UIRenderer::Get()->CalculateTextSize(title, 12).x + 24.0f);
                        // Clear the old idle hint only in the arranged free space; tab titles and actions retain their paint.
                        const Vector4f free_rect = _dock_quad_hover_node->_tab->DropPreviewRect(size.x);
                        renderer->DrawWindowQuad(target_window, free_rect, ColorBrush(g_editor_style._window_bg_color));
                        renderer->DrawWindowQuad(target_window, free_rect, ColorBrush(bar_tint));
                        DrawDockDropTarget(target_window, ghost_rect, title);
                        String hint = "Release to open the window in a new tab";
                        Vector2f hint_size = renderer->CalculateTextSize(hint, 11);
                        const f32 hint_space = free_rect.z - ghost_rect.z - 16.0f;
                        if (hint_size.x > hint_space)
                        {
                            hint = "Release to add tab";
                            hint_size = renderer->CalculateTextSize(hint, 11);
                        }
                        if (hint_size.x <= hint_space)
                            renderer->DrawWindowText(target_window, hint,
                                {free_rect.x + free_rect.z - hint_size.x - 8.0f, free_rect.y + (free_rect.w - hint_size.y) * 0.5f},
                                11.0f, g_editor_style._dock_hint_border_color);
                    }
                    return;
                }
                DrawPreviewDockArea(target_window, GlobalToWindowPos(target_window, pos), size, start_pos, draw_preview);
            }
        }

        void DockManager::DrawPreviewDockArea(Window *window, Vector2f pos, Vector2f w_size, Vector2f start_pos, bool draw_preview)
        {
            auto r = UI::UIRenderer::Get();
            //auto &cur_window = Application::Get().GetWindow();
            //Vector2f w_size = {(f32) cur_window.GetWidth(), (f32) cur_window.GetHeight()};

            static const f32 s_main_axis_scale = 0.67f; // 主轴缩放（矩形细长）
            static const f32 s_cross_axis_scale = 0.12f;// 副轴缩放
            static const f32 s_gap = 0.0f;              // 与中心区域间隙
            bool is_area_changed = false;
            auto drawDockRect = [&](Vector2f center, Vector2f size, bool &is_area_changed) -> bool
            {
                center += start_pos;
                Vector4f rect = {center - size * 0.5f, size};
                bool is_hover = UI::UIElement::IsPointInside(pos, rect);
                if (draw_preview && !is_hover)
                {
                    Color idle_color = g_editor_style._dock_hint_color;
                    idle_color.a *= 0.35f;
                    r->DrawWindowQuad(window, rect, ColorBrush(idle_color), Vector4f(6.0f));
                }
                is_area_changed |= is_hover;
                return is_hover;
            };

            // --- Center ---
            {
                Vector2f size = w_size * 0.5f;
                Vector2f center = w_size * 0.5f;
                _dock_quad_hover_area = drawDockRect(center, size, is_area_changed) ? EDockArea::kCenter : _dock_quad_hover_area;
            }
            auto draw_selected_target = [&]()
            {
                if (!draw_preview || _dock_quad_hover_area == EDockArea::kFloat)
                    return;
                Vector4f rect = {start_pos, w_size};
                String label = "Release to open the window in a new tab";
                switch (_dock_quad_hover_area)
                {
                case EDockArea::kLeft: rect.z *= 0.5f; label = "Release to dock left"; break;
                case EDockArea::kRight: rect.x += rect.z * 0.5f; rect.z *= 0.5f; label = "Release to dock right"; break;
                case EDockArea::kTop: rect.w *= 0.5f; label = "Release to dock above"; break;
                case EDockArea::kBottom: rect.y += rect.w * 0.5f; rect.w *= 0.5f; label = "Release to dock below"; break;
                default: break;
                }
                rect.x += 3.0f;
                rect.y += 3.0f;
                rect.z = std::max(0.0f, rect.z - 6.0f);
                rect.w = std::max(0.0f, rect.w - 6.0f);
                DrawDockDropTarget(window, rect, label);
            };
            if (_dock_quad_hover_node && _dock_quad_hover_node->_type == DockNode::EType::kTab)
            {
                draw_selected_target();
                return;
            }
            // --- Top ---
            {
                Vector2f size = {w_size.x * s_main_axis_scale, w_size.y * s_cross_axis_scale};
                Vector2f center = {w_size.x * 0.5f, size.y * 0.5f + s_gap};
                _dock_quad_hover_area = drawDockRect(center, size, is_area_changed) ? EDockArea::kTop : _dock_quad_hover_area;
            }

            // --- Bottom ---
            {
                Vector2f size = {w_size.x * s_main_axis_scale, w_size.y * s_cross_axis_scale};
                Vector2f center = {w_size.x * 0.5f, w_size.y - size.y * 0.5f - s_gap};
                _dock_quad_hover_area = drawDockRect(center, size, is_area_changed) ? EDockArea::kBottom : _dock_quad_hover_area;
            }

            // --- Left ---
            {
                Vector2f size = {w_size.x * s_cross_axis_scale, w_size.y * s_main_axis_scale};
                Vector2f center = {size.x * 0.5f + s_gap, w_size.y * 0.5f};
                _dock_quad_hover_area = drawDockRect(center, size, is_area_changed) ? EDockArea::kLeft : _dock_quad_hover_area;
            }

            // --- Right ---
            {
                Vector2f size = {w_size.x * s_cross_axis_scale, w_size.y * s_main_axis_scale};
                Vector2f center = {w_size.x - size.x * 0.5f - s_gap, w_size.y * 0.5f};
                _dock_quad_hover_area = drawDockRect(center, size, is_area_changed) ? EDockArea::kRight : _dock_quad_hover_area;
            }
            if (!is_area_changed)
                _dock_quad_hover_area = EDockArea::kFloat;
            draw_selected_target();
        }

        void DockManager::UpdateDockNode(DockNode *node)
        {
        }

        void DockManager::ReleaseMouseCapture()
        {
            const bool had_capture = HasMouseCapture();
            _mouse_interaction = EDockMouseInteraction::kNone;
            _resizing_node = nullptr;
            _resizing_edge_dir = 0u;
            _adj_split_node = nullptr;
            _adj_split_node_cross = nullptr;
            _drag_move_node = nullptr;
            InputRouteState::Get().ReleaseMouseCapture(EInputOwner::kEngine);
            if (had_capture)
                InputRouteState::Get().ClearOwner(InputChannel::kMouse, EInputOwner::kEngine);
        }

        void DockManager::CancelFloatWindow()
        {
            _floating_preview_window = nullptr;
            _floating_preview_node = nullptr;
            _dock_quad_hover_node = nullptr;
            _dock_preview_window = nullptr;
            _dock_quad_hover_area = EDockArea::kFloat;
            _is_any_floating = false;
            _is_float_on_cancel_area = false;
            _can_draw_float_preview = false;
            _is_floating_whole_node = false;
            _is_float_node_external_window = false;
            _float_restore_targets.clear();
        }

        static void FindHoverSplitNodes(Ref<DockNode> node, Vector2f pos, DockNode **vertical_out, DockNode **horizontal_out);

        void DockManager::OnEvent(Event &e)
        {
            if (e.GetEventType() == EEventType::kWindowLostFocus)
            {
                ReleaseMouseCapture();
                CancelFloatWindow();
                return;
            }

            if (e.GetEventType() == EEventType::kMouseButtonReleased)
            {
                auto &mouse_event = static_cast<MouseButtonReleasedEvent &>(e);
                if (mouse_event.GetButton() == EKey::kLBUTTON && HasMouseCapture())
                {
                    ReleaseMouseCapture();
                    e.SetHandled();
                    InputRouteState::Get().Consume(InputChannel::kMouse);
                }
                return;
            }

            if (e.GetEventType() == EEventType::kMouseMoved && HasMouseCapture())
            {
                e.SetHandled();
                InputRouteState::Get().Consume(InputChannel::kMouse);
                return;
            }

            if (e.GetEventType() != EEventType::kMouseButtonPressed || e.Handled() || HasMouseCapture())
                return;

            auto &mouse_event = static_cast<MouseButtonPressedEvent &>(e);
            if (mouse_event.GetButton() != EKey::kLBUTTON ||
                InputRouteState::Get().IsOwnedBy(InputChannel::kMouse, EInputOwner::kImGui) || _is_any_floating)
                return;

            Window *window = e._window != nullptr ? e._window : Application::FocusedWindow();
            if (window == nullptr)
                return;
            auto nodes_it = _float_nodes.find(window);
            if (nodes_it == _float_nodes.end())
                return;

            const Vector2f mouse_pos = Input::GetMousePosAccurate(window);
            UI::Widget *top_hover_widget = FindTopHoverWidget(window, mouse_pos);
            DockNode *hover_vertical_split = nullptr;
            DockNode *hover_horizontal_split = nullptr;
            for (auto &node : nodes_it->second)
            {
                if (!node || !node->_is_valid ||
                    (top_hover_widget != nullptr && !node->ContainsWidget(top_hover_widget)) ||
                    IsFocusedNodeBlockingInteraction(node.get(), _focused_node, mouse_pos))
                    continue;
                FindHoverSplitNodes(node, mouse_pos, &hover_vertical_split, &hover_horizontal_split);
            }

            if (hover_vertical_split != nullptr || hover_horizontal_split != nullptr)
            {
                _adj_split_node = hover_vertical_split != nullptr ? hover_vertical_split : hover_horizontal_split;
                _adj_split_node_cross = hover_vertical_split != nullptr && hover_horizontal_split != nullptr
                                            ? hover_horizontal_split
                                            : nullptr;
                _mouse_interaction = EDockMouseInteraction::kSplit;
            }
            else
            {
                DockNode *hover_edge_node = nullptr;
                u32 hover_resize_dir = 0u;
                for (auto &node : nodes_it->second)
                {
                    if (!node || !node->_is_valid || (node->_flags & EDockWindowFlag::kFullSize) != 0u ||
                        (node->_flags & EDockWindowFlag::kNoResize) != 0u ||
                        IsFocusedNodeBlockingInteraction(node.get(), _focused_node, mouse_pos))
                        continue;
                    hover_resize_dir = node->HoverEdge(mouse_pos, &hover_edge_node);
                    if (hover_resize_dir != 0u)
                        break;
                }
                if (hover_edge_node != nullptr)
                {
                    _resizing_node = hover_edge_node;
                    _resizing_edge_dir = hover_resize_dir;
                    _mouse_interaction = EDockMouseInteraction::kResizeEdge;
                }
                else
                {
                    for (auto &node : nodes_it->second)
                    {
                        if (!node || !node->_is_valid || (node->_flags & EDockWindowFlag::kNoMove) != 0u ||
                            IsFocusedNodeBlockingInteraction(node.get(), _focused_node, mouse_pos))
                            continue;
                        DockNode *drag_hover_node = nullptr;
                        FindHoverDragNode(node, mouse_pos, &drag_hover_node);
                        if (drag_hover_node == nullptr || IsDockedNode(drag_hover_node))
                            continue;
                        _drag_move_node = node->_type == DockNode::EType::kSplit ? node.get() : drag_hover_node;
                        _drag_start_offset = _drag_move_node->_position - mouse_pos;
                        _float_node_start_pos = Input::GetGlobalMousePosAccurate();
                        if (drag_hover_node->_window)
                        {
                            drag_hover_node->_window->SetFocus(true);
                            _focused_node = drag_hover_node;
                        }
                        _mouse_interaction = EDockMouseInteraction::kMove;
                        break;
                    }
                }
            }

            if (HasMouseCapture())
            {
                InputRouteState::Get().SetOwner(InputChannel::kMouse, EInputOwner::kEngine);
                InputRouteState::Get().CaptureMouse(EInputOwner::kEngine);
                UI::UIManager::Get()->ClearMouseCapture();
                InputRouteState::Get().Consume(InputChannel::kMouse);
                e.SetHandled();
            }
        }

        static void FindHoverSplitNodes(Ref<DockNode> node, Vector2f pos, DockNode **vertical_out, DockNode **horizontal_out)
        {
            if (node == nullptr || !node->_is_valid || vertical_out == nullptr || horizontal_out == nullptr)
                return;
            if (node->_type == DockNode::EType::kSplit)
            {
                FindHoverSplitNodes(node->_left, pos, vertical_out, horizontal_out);
                FindHoverSplitNodes(node->_right, pos, vertical_out, horizontal_out);
                if (node->IsHoverSplitLine(pos))
                {
                    DockNode **out = node->_is_vertical_split ? vertical_out : horizontal_out;
                    if (*out == nullptr)
                        *out = node.get();
                }
                return;
            }
            if (node->_type == DockNode::EType::kTab && node->_tab)
            {
                if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(node->_tab->ActiveItem()))
                    FindHoverSplitNodes(split_item->Node(), pos, vertical_out, horizontal_out);
            }
        }

        void DockManager::HandleNodeResize()
        {
            const Vector2f mouse_global_pos = Input::GetGlobalMousePos();
            DockNode *hover_vertical_split = nullptr;
            DockNode *hover_horizontal_split = nullptr;
            for (auto &it : _float_nodes)
            {
                auto &[window, nodes] = it;
                if (Application::FocusedWindow() != window)
                    continue;
                const Vector2f pos = GlobalToWindowPos(window, mouse_global_pos);
                UI::Widget *top_hover_widget = FindTopHoverWidget(window, pos);
                for (auto &n : nodes)
                {
                    if (!n || !n->_is_valid)
                        continue;
                    if (top_hover_widget != nullptr && !n->ContainsWidget(top_hover_widget))
                        continue;
                    if (IsFocusedNodeBlockingInteraction(n.get(), _focused_node, pos))
                        continue;
                    FindHoverSplitNodes(n, pos, &hover_vertical_split, &hover_horizontal_split);
                }
            }
            const bool has_hover_split = hover_vertical_split != nullptr || hover_horizontal_split != nullptr;
            const bool prioritize_split_resize = has_hover_split && _resizing_node == nullptr &&
                                                 _adj_split_node == nullptr && _drag_move_node == nullptr;
            auto find_resize_edge = [&](DockNode **out) -> u32
            {
                u32 resize_dir = 0u;
                for (auto &it: _float_nodes)
                {
                    auto &[window, nodes] = it;
                    if (Application::FocusedWindow() != window)
                        continue;
                    for (auto &n: nodes)
                    {
                        if (!n || !n->_is_valid)
                            continue;
                        if (n->_flags & EDockWindowFlag::kFullSize)
                            continue;
                        if (n->_flags & EDockWindowFlag::kNoResize)
                            continue;
                        Vector2f pos = GlobalToWindowPos(window, mouse_global_pos);
                        // Resize handles are deliberately outside the node rectangle. The widget under
                        // that strip belongs to the window behind it, so it must not veto this hit test.
                        resize_dir = n->HoverEdge(pos, out);
                        if (resize_dir == 0u)
                            continue;
                        if (IsFocusedNodeBlockingInteraction(n.get(), _focused_node, pos))
                            continue;
                        return resize_dir;
                    }
                }
                return 0u;
            };

            DockNode *hover_edge_node = nullptr;
            const u32 hover_resize_dir = prioritize_split_resize ? 0u : find_resize_edge(&hover_edge_node);
            const bool mouse_available_for_resize = UI::UIManager::Get()->_capture_target == nullptr;
            if (InputRouteState::Get().IsOwnedBy(InputChannel::kMouse, EInputOwner::kImGui) && _resizing_node == nullptr &&
                !prioritize_split_resize && _adj_split_node == nullptr)
            {
                if (hover_resize_dir == 0u)
                {
                    _resizing_edge_dir = 0u;
                    UpdateResizeMouseCursor(0u);
                    return;
                }
            }
            if (UI::DragDropManager::Get().GetPayload().has_value())
            {
                ReleaseMouseCapture();
                return;
            }
            bool can_resize = _adj_split_node == nullptr && _drag_move_node == nullptr &&
                              (_resizing_node != nullptr || mouse_available_for_resize);
            bool can_adjust_split = _resizing_node == nullptr && _drag_move_node == nullptr;
            bool can_drag_move = _resizing_node == nullptr && _adj_split_node == nullptr;
            if (can_resize)
            {
                if (_resizing_node)
                {
                    UpdateResizeMouseCursor(_resizing_edge_dir);
                    auto delta = Input::GetMousePosDelta();
                    if (_resizing_edge_dir & EHoverEdgeDir::kRight)
                        _resizing_node->_size = _resizing_node->_size + delta * Vector2f{1.0f, 0.0f};
                    if (_resizing_edge_dir & EHoverEdgeDir::kBottom)
                        _resizing_node->_size = _resizing_node->_size + delta * Vector2f{0.0f, 1.0f};
                    if (_resizing_edge_dir & EHoverEdgeDir::kLeft)
                    {
                        _resizing_node->_position = _resizing_node->_position + delta * Vector2f{1.0f, 0.0f};
                        _resizing_node->_size = _resizing_node->_size - delta * Vector2f{1.0f, 0.0f};
                    }
                    if (_resizing_edge_dir & EHoverEdgeDir::kTop)
                    {
                        _resizing_node->_position = _resizing_node->_position + delta * Vector2f{0.0f, 1.0f};
                        _resizing_node->_size = _resizing_node->_size - delta * Vector2f{0.0f, 1.0f};
                    }
                    if (!Input::IsKeyDown(EKey::kLBUTTON))
                        ReleaseMouseCapture();
                }
                else
                {
                    static DockNode *s_last_edge_hover_node = nullptr;
                    DockNode *edge_hover_node = hover_edge_node;
                    _resizing_edge_dir = hover_resize_dir;
                    UpdateResizeMouseCursor(_resizing_edge_dir);
                    // if (edge_hover_node != s_last_edge_hover_node)
                    // {
                    //     LOG_INFO("UpdateResizeMouseCursor: {}", _resizing_edge_dir);
                    // }
                    s_last_edge_hover_node = edge_hover_node;
                }
            }
            can_adjust_split = _resizing_node == nullptr && _drag_move_node == nullptr;
            if (can_adjust_split)
            {
                //adjust split ratio
                if (_adj_split_node)
                {
                    if (Input::IsKeyDown(EKey::kLBUTTON))
                    {
                        const Vector2f pos = Input::GetMousePos(_adj_split_node->_own_window);
                        auto adjust_split = [this, pos](DockNode *split_node)
                        {
                            if (split_node == nullptr)
                                return;
                            const Vector2f node_pos = split_node->_position;
                            const Vector2f node_size = split_node->_size;
                            const f32 axis_size = split_node->_is_vertical_split ? node_size.x : node_size.y;
                            if (axis_size <= 0.0f)
                                return;
                            const f32 axis_pos = split_node->_is_vertical_split ? pos.x - node_pos.x : pos.y - node_pos.y;
                            split_node->AdjustSplitRatio(axis_pos / axis_size);
                            if (_default_layout_active &&
                                (split_node->_id == _default_split_root_id ||
                                 split_node->_id == _default_split_center_right_id ||
                                 split_node->_id == _default_split_center_id))
                                _default_layout_user_modified = true;
                        };
                        adjust_split(_adj_split_node);
                        adjust_split(_adj_split_node_cross);
                        UpdateSplitResizeMouseCursor(_adj_split_node, _adj_split_node_cross);
                    }
                    else
                    {
                        _adj_split_node = nullptr;
                        _adj_split_node_cross = nullptr;
                    }
                }
                else
                {
                    if (has_hover_split)
                    {
                        DockNode *split_node = hover_vertical_split != nullptr ? hover_vertical_split : hover_horizontal_split;
                        DockNode *cross_node = hover_vertical_split != nullptr && hover_horizontal_split != nullptr
                                                    ? hover_horizontal_split : nullptr;
                        UpdateSplitResizeMouseCursor(split_node, cross_node);
                    }
                }
            }
            //handle node move
            can_drag_move = _resizing_node == nullptr && _adj_split_node == nullptr;
            if (can_drag_move && _drag_move_node != nullptr)
            {
                Vector2f pos = Input::GetMousePosAccurate(_drag_move_node->_own_window);
                if (Input::IsKeyDown(EKey::kLBUTTON))
                {
                    _drag_move_node->_position = pos + _drag_start_offset;
                    //处理节点拖出窗口
                    Vector2f wsize = {(f32) _drag_move_node->_own_window->GetWidth(), (f32) _drag_move_node->_own_window->GetHeight()};
                    if (pos.x < 0.0f || pos.y < 0.0f || pos.x > wsize.x || pos.y > wsize.y)
                    {
                        auto drag_node = _drag_move_node->shared_from_this();
                        f32 dx = pos.x - _drag_move_node->_position.x;
                        u16 ww = (u16) _drag_move_node->_size.x, wh = (u16) _drag_move_node->_size.y;
                        auto new_window = CreateNewWindow("DockWindow", ww, wh);
                        auto gm_pos = Input::GetGlobalMousePos();
                        new_window->SetPosition((i32) (gm_pos.x - dx), (i32) gm_pos.y);
                        UntrackFloatNode(_drag_move_node);
                        _drag_move_node->SetOwnWindow(new_window);
                        _drag_move_node->_position = Vector2f::kZero;
                        _drag_move_node->_flags |= EDockWindowFlag::kNoMove | EDockWindowFlag::kNoResize | EDockWindowFlag::kFullSize;
                        TryAddFloatNode(drag_node);
                        _roots.push_back(_drag_move_node);
                        if (_drag_move_node->_window)
                        {
                            _drag_move_node->_window->SetFocus(false);
                            _focused_node = nullptr;
                        }
                        ReleaseMouseCapture();
                    }
                }
                else
                    ReleaseMouseCapture();
            }
        }
    } // namespace Editor
} // namespace Ailu
