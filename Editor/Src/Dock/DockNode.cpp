#include "Framework/Common/Log.h"
#include "DockManagerInternal.h"

namespace Ailu
{
    namespace Editor
    {
        bool DockNode::ContainsNode(const DockNode *node) const
        {
            if (node == nullptr)
                return false;
            if (this == node)
                return true;
            if (_type == EType::kSplit)
                return (_left && _left->ContainsNode(node)) || (_right && _right->ContainsNode(node));
            if (_type == EType::kTab && _tab)
            {
                for (const auto &tab_item : *_tab)
                {
                    auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(tab_item);
                    if (split_item && split_item->Node() && split_item->Node()->ContainsNode(node))
                    {
                        return true;
                    }
                }
            }
            return false;
        }

        void DockNode::SetDockedWindowState(bool is_docked)
        {
            constexpr u32 kDockedFlags = EDockWindowFlag::kNoMove | EDockWindowFlag::kNoResize;
            auto apply_flags = [is_docked](DockWindow *window)
            {
                if (window == nullptr)
                    return;
                if (is_docked)
                    window->_flags |= kDockedFlags;
                else
                    window->_flags &= ~kDockedFlags;
                window->InvalidateDockState();
            };
            if (_type == EType::kLeaf)
            {
                apply_flags(_window.get());
            }
            else if (_type == EType::kTab)
            {
                if (_tab)
                {
                    for (const auto &tab_item : *_tab)
                    {
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(tab_item))
                            split_item->Node()->SetDockedWindowState(is_docked);
                        else
                            apply_flags(tab_item->PrimaryWindow());
                    }
                }
            }
            else
            {
                if (_left)
                    _left->SetDockedWindowState(is_docked);
                if (_right)
                    _right->SetDockedWindowState(is_docked);
            }
        }

        void DockNode::NormalizeTabNode()
        {
            if (_type != EType::kTab || _tab == nullptr || _tab->TabCount() != 1 ||
                (_flags & EDockWindowFlag::kKeepTabBar) != 0u)
                return;
            auto remaining_item = _tab->ActiveItem();
            if (!remaining_item)
                return;

            if (auto remaining_window = std::dynamic_pointer_cast<DockWindow>(remaining_item))
            {
                _type = EType::kLeaf;
                _window = remaining_window;
                _tab = nullptr;
                if (_window)
                    _window->RestoreStandaloneFromTab();
            }
            else if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(remaining_item))
            {
                Ref<DockNode> remaining_node = split_item->Node();
                _tab = nullptr;
                if (remaining_node)
                    MoveContentFrom(remaining_node.get());
                SetNodeSubtreeVisibility(this, true);
            }
            const bool is_docked = _parent != nullptr || (_flags & EDockWindowFlag::kFullSize) != 0u;
            SetDockedWindowState(is_docked);
            // Converting a tab host into a leaf/subtree changes which layout path owns the
            // remaining item. Re-run the layout here instead of waiting for an outer rect change:
            // the enclosing Workspace tab can keep the same rect, so its SetRect early-out would
            // otherwise leave the surviving window on the old tab geometry/paint cache.
            UpdateLayout(0.0f);
        }

        void DockNode::DockTo(DockNode *other, EDockArea area)
        {
            if (area == EDockArea::kFloat)
                return;
            auto &dock_mgr = DockManager::Get();
            auto self = shared_from_this();
            auto append_to_tab = [&](DockNode *target_node, DockTab *target_tab, Window *owner) -> bool
            {
                if (target_node == nullptr || target_tab == nullptr)
                    return false;
                dock_mgr.UntrackFloatNode(this);
                _flags &= ~EDockWindowFlag::kFullSize;
                SetOwnWindow(owner);
                SetDockedWindowState(true);
                // The main Workspace bar owns a tab model of its own: wrap the promoted node so the
                // original dock slot can be restored instead of turning it into a normal closing tab.
                if ((target_node->_flags & EDockWindowFlag::kKeepTabBar) != 0u)
                {
                    DockWindow *workspace_window = _type == EType::kLeaf ? _window.get()
                                                                         : (_type == EType::kTab && _tab ? _tab->ActivePrimaryWindow() : nullptr);
                    return dock_mgr.AttachNodeToWorkspace(target_node, self, workspace_window, true);
                }

                bool is_added = false;
                if (_type == EType::kLeaf && _window)
                {
                    _window->_flags |= EDockWindowFlag::kNoMove | EDockWindowFlag::kNoResize;
                    is_added = target_tab->AddTab(_window);
                }
                else if (_type == EType::kTab && _tab)
                {
                    for (auto &tab_item : *_tab)
                    {
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(tab_item))
                            split_item->Node()->_parent = target_node;
                        is_added = target_tab->AddTabItem(tab_item) || is_added;
                    }
                }
                else if (_type == EType::kSplit)
                {
                    _parent = target_node;
                    is_added = target_tab->AddTabItem(MakeRef<DockNodeTabItem>(self));
                }
                else
                {
                    LOG_WARNING("DockNode::DockTo: center dock source is invalid");
                }
                return is_added;
            };
            auto dock_as_split_child = [&](DockNode *target, bool is_vertical, bool is_second_prime)
            {
                AL_ASSERT(target != nullptr);
                Ref<DockNode> existing = target->ExtractContent(target);
                dock_mgr.UntrackFloatNode(this);
                _flags &= ~EDockWindowFlag::kFullSize;
                SetOwnWindow(target->_own_window);
                ConfigureSplitNode(target, existing, self, is_vertical, is_second_prime);
                target->SetDockedWindowState(true);
                target->UpdateLayout(0.0f);
            };
            if (other == nullptr)//停靠至主窗口
            {
                auto &main_window = Application::Get().GetWindow();
                const Vector4f main_area = dock_mgr.MainDockArea();
                dock_mgr.UntrackFloatNode(this);
                if (area == EDockArea::kCenter)
                {
                    SetOwnWindow(&main_window);
                    _size = main_area.zw;
                    _position = main_area.xy;
                    SetDockedWindowState(true);
                }
                else
                {
                    Ref<DockNode> current_root = ExtractContent(this);
                    auto placeholder = MakeRef<DockNode>(&main_window);
                    placeholder->_parent = this;
                    placeholder->_own_window = &main_window;
                    _size = main_area.zw;
                    _position = main_area.xy;
                    ConfigureSplitNode(this,
                                       placeholder,
                                       current_root,
                                       area == EDockArea::kLeft || area == EDockArea::kRight,
                                       area == EDockArea::kLeft || area == EDockArea::kTop);
                    SetOwnWindow(&main_window);
                    SetDockedWindowState(true);
                }
                _flags |= EDockWindowFlag::kFullSize;
                dock_mgr.TryAddFloatNode(self);
                dock_mgr._roots.push_back(this);
                UpdateLayout(0.0f);
            }
            else
            {
                if (area == EDockArea::kCenter)
                {
                    if (other->_type == EType::kLeaf && other->_window == nullptr)
                    {
                        dock_mgr.UntrackFloatNode(this);
                        SetOwnWindow(other->_own_window);
                        other->MoveContentFrom(this);
                        other->SetDockedWindowState(other->_parent != nullptr || (other->_flags & EDockWindowFlag::kFullSize) != 0u);
                        other->UpdateLayout(0.0f);
                        return;
                    }
                    if (other->_type == EType::kLeaf)
                    {
                        Window *owner = other->_own_window;
                        Ref<DockWindow> other_window = std::move(other->_window);
                        other->_type = EType::kTab;
                        other->_tab = MakeRef<DockTab>();
                        other->_window = nullptr;
                        other->_tab->AddTab(other_window);
                        // A newly constructed tab bar defaults to the main window; bind the native target host.
                        other->SetOwnWindow(owner);
                        append_to_tab(other, other->_tab.get(), owner);
                        other->SetDockedWindowState(true);
                        other->UpdateLayout(0.0f);
                        return;
                    }
                    if (other->_type == EType::kTab)
                    {
                        append_to_tab(other, other->_tab.get(), other->_own_window);
                        other->SetDockedWindowState(true);
                        other->UpdateLayout(0.0f);
                        return;
                    }
                    LOG_ERROR("DockNode::DockTo: center dock target is invalid");
                    return;
                }

                dock_as_split_child(other,
                                    area == EDockArea::kLeft || area == EDockArea::kRight,
                                    area == EDockArea::kLeft || area == EDockArea::kTop);
            }
        }

        u32 DockNode::HoverEdge(Vector2f pos, DockNode **out)
        {
            u32 edge = 0;
            if (_type == EType::kLeaf)
            {
                edge = _window->HoverEdge(pos);
                if (edge)
                    *out = static_cast<DockNode *>(this);
                return _window->HoverEdge(pos);
            }
            else if (_type == EType::kSplit)
            {
                edge = DockWindow::HoverEdge(_position, _size, pos);
                if (edge)
                    *out = static_cast<DockNode *>(this);
                return edge;
            }
            edge = _tab->HoverEdge(pos);
            if (edge)
                *out = static_cast<DockNode *>(this);
            return _tab->HoverEdge(pos);
        }

        bool DockNode::IsHover(Vector2f pos) const
        {
            if (_type == EType::kSplit)
            {
                bool ret = false;
                if (_left) ret |= _left->IsHover(pos);
                if (_right) ret |= _right->IsHover(pos);
                return ret;
            }
            return UI::UIElement::IsPointInside(pos, {_position, _size});
        }

        bool DockNode::HoverDragArea(Vector2f pos) const
        {
            if (_type == EType::kLeaf)
            {
                if (_window == nullptr)
                    return false;
                else
                    return UI::UIElement::IsPointInside(pos, _window->DragArea());
            }
            else if (_type == EType::kSplit)
            {
                return false;
            }
            return _tab->HoverDragArea(pos);
        }

        bool DockNode::IsHoverSplitLine(Vector2f pos) const
        {
            if (_type != EType::kSplit)
                return false;
            Vector4f rect{_position, _size};
            if (!UI::UIElement::IsPointInside(pos, rect))
                return false;
            if (_is_vertical_split)
            {
                f32 line_x = rect.x + rect.z * _split_ratio;
                if (pos.x >= line_x - kSplitLineWidth && pos.x <= line_x + kSplitLineWidth)
                    return true;
            }
            else
            {
                f32 line_y = rect.y + rect.w * _split_ratio;
                if (pos.y >= line_y - kSplitLineWidth && pos.y <= line_y + kSplitLineWidth)
                    return true;
            }
            return false;
        }

        void DockNode::AdjustSplitRatio(f32 ratio)
        {
            if (_type != EType::kSplit)
                return;

            // 限制 ratio 避免越界
            _split_ratio = std::clamp(ratio, 0.05f, 0.95f);
            // A split can be the active item of a Workspace tab. That tab only re-runs the subtree
            // layout when its own rect changes, so apply the new ratio here; otherwise the drag is
            // invisible until the next window resize/restart even though the serialized tree changed.
            UpdateLayout(0.0f);
        }
    } // namespace Editor
} // namespace Ailu
