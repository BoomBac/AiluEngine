#include "UI/Icon.h"
#include "UI/TreeView.h"
#include "UI/Basic.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Application.h"

#include <algorithm>

namespace Ailu
{
    namespace UI
    {
        // =========================================================================
        // TreeViewRow - internal row widget
        // =========================================================================
        namespace
        {
            class TreeViewRow : public Border
            {
            public:
                TreeViewRow(TreeView* tree, TreeItemId id, const TreeItemPresentation& pres, u32 depth,
                            bool has_children, bool expanded, u32 row_number)
                    : _tree(tree), _item_id(id), _depth(depth), _has_children(has_children)
                {
                    _name = std::format("TreeRow_{}", id);
                    _bg_color = tree->_normal_color;
                    Thickness(0.0f);
                    GetStyleOverride().SetBorderWidth(0.0f);
                    UIBrush background;
                    background._type = EUIBrushType::kColor;
                    background._tint = tree->_normal_color;
                    GetStyleOverride().SetBackground(background);

                    auto* hb = AddChild<HorizontalBox>();
                    hb->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
                    if (tree->ShowRowNumbers())
                    {
                        auto *number = hb->AddChild<Text>(std::format("{:02}", row_number));
                        number->Name("TreeRowNumber");
                        number->FontSize(10.0f, false);
                        number->SetFontRole(EUIFontRole::kMonospace);
                        number->_color = pres._icon_color;
                        number->GetStyleOverride().SetContentColor(pres._icon_color);
                        number->GetSlotAs<LinearSlot>()
                            .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFill).Size({18.0f, 0.0f});
                    }

                    // Border arranges its single child directly and does not apply the child's slot margin.  Keep
                    // the indentation inside the row so every hierarchy level is reflected in the visual layout.
                    auto* indent_spacer = hb->AddChild<Border>();
                    indent_spacer->Thickness(0.0f);
                    indent_spacer->GetStyleOverride().SetBorderWidth(0.0f);
                    UIBrush transparent;
                    transparent._type = EUIBrushType::kColor;
                    transparent._tint = Colors::kTransparent;
                    indent_spacer->GetStyleOverride().SetBackground(transparent);
                    indent_spacer->GetSlotAs<LinearSlot>().Size({depth * tree->_indent_width, tree->_row_height})
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);

                    // Expand button
                    if (_has_children)
                    {
                        _expand_btn = hb->AddChild<Icon>(expanded ? EUIIcon::ChevronDown : EUIIcon::ChevronRight);
                        _expand_btn->GetSlotAs<LinearSlot>()
                            .Size({tree->ShowRowNumbers() ? 12.0f : tree->_expand_button_width, tree->_row_height})
                            .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
                        _expand_btn->GetSlotAs<LinearSlot>().Margin(Padding(0.0f, 0.0f, 2.0f, 0.0f));
                    }
                    else
                    {
                        // Spacer for alignment with items that have expand buttons
                        auto* spacer = hb->AddChild<Text>(" ");
                        spacer->FontSize(tree->GetStyleFontSize(), false);
                        spacer->GetSlotAs<LinearSlot>()
                            .Size({tree->ShowRowNumbers() ? 12.0f : tree->_expand_button_width, tree->_row_height})
                            .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                                .Margin(Padding(0.0f, 0.0f, 2.0f, 0.0f));
                    }

                    // Icon
                    if (pres._icon)
                    {
                        auto* icon = hb->AddChild<Image>();
                        icon->SetTexture(pres._icon);
                        icon->_uv_rect = pres._icon_uv_rect;
                        icon->_tint_color = pres._icon_color;
                        icon->GetSlotAs<LinearSlot>().Size({16.0f, 16.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                                .Margin(Padding(0.0f, 0.0f, 4.0f, 0.0f));
                    }

                    // Label
                    _label = hb->AddChild<Text>(pres._label);
                    _label->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
                    _label->_color = pres._text_color;
                    _label->GetStyleOverride().SetContentColor(pres._text_color);
                    _label->FontSize(tree->GetStyleFontSize(), false);
                }

                TreeItemId GetItemId() const { return _item_id; }
                u32 GetDepth() const { return _depth; }
                bool HasChildren() const { return _has_children; }
                UIElement* GetExpandButton() const { return _expand_btn; }
                Text* GetLabel() const { return _label; }

            private:
                TreeView* _tree;
                TreeItemId _item_id;
                u32 _depth;
                bool _has_children;
                UIElement* _expand_btn = nullptr;
                Text* _label = nullptr;
            };

            TreeViewRow* FindTreeViewRow(UIElement* target, UIElement* content_box)
            {
                UIElement* node = target;
                while (node && node != content_box)
                {
                    if (auto* row = dynamic_cast<TreeViewRow*>(node))
                        return row;
                    node = node->GetParent();
                }
                return nullptr;
            }

            UIBrush MakeColorBrush(const Color& color)
            {
                UIBrush brush;
                brush._type = EUIBrushType::kColor;
                brush._tint = color;
                return brush;
            }

            bool IsControlDown()
            {
                return Input::IsKeyDown(EKey::kCONTROL) || Input::IsKeyDown(EKey::kLCONTROL) ||
                       Input::IsKeyDown(EKey::kRCONTROL);
            }

            bool IsShiftDown()
            {
                return Input::IsKeyDown(EKey::kSHIFT) || Input::IsKeyDown(EKey::kLSHIFT) ||
                       Input::IsKeyDown(EKey::kRSHIFT);
            }

            void UpdateTreeViewRowBackground(TreeView* tree, TreeViewRow* row, bool is_hovered)
            {
                row->GetLabel()->SetFontRole(tree->IsItemSelected(row->GetItemId()) ? EUIFontRole::kEmphasis : EUIFontRole::kBody);
                Color bg_color = tree->_normal_color;
                if (tree->IsItemSelected(row->GetItemId()))
                    bg_color = tree->IsFocused() ? tree->_selected_color : tree->_selected_unfocused_color;
                else if (is_hovered)
                    bg_color = tree->_hover_color;

                if (NearbyEqual(row->_bg_color, bg_color))
                    return;

                row->_bg_color = bg_color;
                row->GetStyleOverride().SetBackground(MakeColorBrush(bg_color));
                row->InvalidateStyle(EStyleInvalidation::kPaintOnly);
            }
        } // anonymous namespace

        // =========================================================================
        // TreeView
        // =========================================================================
        TreeView::TreeView() : ScrollView()
        {
            _name = "TreeView";
            _content_box = AddChild<VerticalBox>();
            _content_box->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);

            // Mouse tracking for hover
            OnMouseMove() += [this](UIEvent& e)
            {
                UIElement* hovered_row = FindTreeViewRow(e._target, _content_box);
                if (_hovered_row != hovered_row)
                {
                    UIElement* previous_hovered_row = _hovered_row;
                    _hovered_row = hovered_row;

                    if (auto* row = dynamic_cast<TreeViewRow*>(previous_hovered_row))
                        UpdateTreeViewRowBackground(this, row, false);
                    if (auto* row = dynamic_cast<TreeViewRow*>(_hovered_row))
                        UpdateTreeViewRowBackground(this, row, true);
                }
            };
            OnMouseExit() += [this](UIEvent& e)
            {
                if (_hovered_row == nullptr)
                    return;
                UIElement* previous_hovered_row = _hovered_row;
                _hovered_row = nullptr;
                if (auto* row = dynamic_cast<TreeViewRow*>(previous_hovered_row))
                    UpdateTreeViewRowBackground(this, row, false);
            };

            OnKeyDown() += [this](UIEvent &e)
            {
                HandleKeyDown(e);
            };

            _on_focus_gained += [this]()
            {
                if (auto* row = dynamic_cast<TreeViewRow*>(FindRowForItem(_selected_item)))
                    UpdateTreeViewRowBackground(this, row, row == _hovered_row);
            };
            _on_focus_lost += [this]()
            {
                if (auto* row = dynamic_cast<TreeViewRow*>(FindRowForItem(_selected_item)))
                    UpdateTreeViewRowBackground(this, row, row == _hovered_row);
            };

            // Click: walk up from target to find the TreeViewRow
            OnMouseClick() += [this](UIEvent& e)
            {
                // If a drag was initiated, don't process click
                if (_is_drag_started)
                    return;

                UIElement* click_target = e._target;
                if (auto* row = FindTreeViewRow(click_target, _content_box))
                {
                    if (click_target == row->GetExpandButton())
                    {
                        RequestFocus();
                        OnRowClicked(row->GetItemId());
                        ToggleExpanded(row->GetItemId());
                        e._is_handled = true;
                        return;
                    }
                    OnRowClicked(row->GetItemId());
                    if (_expand_on_row_click && row->HasChildren())
                        ToggleExpanded(row->GetItemId());
                    e._is_handled = true;
                }
            };

            // Double-click
            OnMouseDoubleClick() += [this](UIEvent& e)
            {
                if (_is_drag_started)
                    return;
                if (auto* row = FindTreeViewRow(e._target, _content_box))
                {
                    OnRowDoubleClicked(row->GetItemId());
                    e._is_handled = true;
                }
            };

            // MouseDown: initiate drag (left button) + right-click context menu
            OnMouseDown() += [this](UIEvent& e)
            {
                if (e._key_code == EKey::kLBUTTON)
                {
                    if (auto* row = FindTreeViewRow(e._target, _content_box))
                    {
                        TreeItemId id = row->GetItemId();
                        _drag_pending_item = id;
                        _drag_pending_mouse_pos = e._mouse_position;
                        _is_drag_started = false;

                        // Immediately begin drag (DragDropManager has its own 5px threshold)
                        if (_can_drag_callback && !_can_drag_callback(id))
                            return;
                        auto* data_source = _data_source;
                        if (data_source && data_source->IsValid(id))
                        {
                            auto pres = data_source->GetPresentation(id);
                            if (pres._draggable)
                            {
                                _drag_payload._source_tree = this;
                                _drag_payload._item = id;

                                DragPayload payload;
                                payload._type = EDragType::kTreeItem;
                                payload._data = &_drag_payload;

                                DragDropManager::Get().BeginDrag(payload, pres._label);
                                _is_drag_started = true;
                            }
                        }
                    }
                }
                else if (e._key_code == EKey::kRBUTTON)
                {
                    if (auto* row = FindTreeViewRow(e._target, _content_box))
                    {
                        TreeItemId id = row->GetItemId();
                        // Update selection first if needed
                        if (!IsItemSelected(id))
                            SetSelectedItem(id, true);
                        OnRowContextMenu(id, e._mouse_position);
                        e._is_handled = true;
                    }
                }
            };

            // MouseUp: reset drag tracking
            OnMouseUp() += [this](UIEvent& e)
            {
                if (e._key_code == EKey::kLBUTTON)
                {
                    _drag_pending_item = kInvalidTreeItemId;
                    _is_drag_started = false;
                }
            };

            // Empty area drop handler (keep Ref for re-adding after RebuildRows)
            {
                auto border = MakeRef<Border>();
                _empty_drop_handler = border.get();
                _empty_drop_handler_ref = border;
                _content_box->AddChild(std::move(border));
                _empty_drop_handler->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            }
            _empty_drop_handler->Thickness(0.0f);
            _empty_drop_handler->GetStyleOverride().SetBorderWidth(0.0f);
            _empty_drop_handler->GetStyleOverride().SetBackground(MakeColorBrush(Colors::kTransparent));
            {
                DropHandler dh;
                dh._can_drop = [this](const DragPayload& p) -> bool
                {
                    if (p._type != EDragType::kTreeItem) return false;
                    if (!_drop_callback) return false;
                    auto* tdp = static_cast<const TreeViewDragPayload*>(p._data);
                    if (!tdp) return false;
                    if (_can_drop_callback)
                        return _can_drop_callback(tdp->_source_tree, tdp->_item, kInvalidTreeItemId);
                    return true;
                };
                dh._on_drop = [this](const DragPayload& p, f32 x, f32 y)
                {
                    HandleDrop(p, x, y, kInvalidTreeItemId);
                };
                _empty_drop_handler->SetDropHandler(dh);
            }
        }

        void TreeView::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }

        void TreeView::ResolveStyle(const UIStyleContext &context)
        {
            ScrollView::ResolveStyle(context);
            UITreeViewStyle resolved_style;
            if (context._theme)
            {
                const UITreeViewStyle *theme_style = context._theme->FindTreeViewStyle(_style_id);
                resolved_style = theme_style != nullptr ? *theme_style : context._theme->_tree_view_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                resolved_style = s_default_theme._tree_view_style;
            }
            _style_override.ApplyTo(resolved_style);

            const bool style_changed = _row_height != resolved_style._row_height ||
                                       _indent_width != resolved_style._indent_width ||
                                       _expand_button_width != resolved_style._expand_button_width ||
                                       _normal_color != resolved_style._normal_color ||
                                       _hover_color != resolved_style._hover_color ||
                                       _selected_color != resolved_style._selected_color ||
                                       _selected_unfocused_color != resolved_style._selected_unfocused_color ||
                                       _padding._l != resolved_style._padding._l ||
                                       _padding._t != resolved_style._padding._t ||
                                       _padding._r != resolved_style._padding._r ||
                                       _padding._b != resolved_style._padding._b ||
                                       _font_size != resolved_style._font_size;
            _resolved_style = resolved_style;
            _row_height = resolved_style._row_height;
            _indent_width = resolved_style._indent_width;
            _expand_button_width = resolved_style._expand_button_width;
            _normal_color = resolved_style._normal_color;
            _hover_color = resolved_style._hover_color;
            _selected_color = resolved_style._selected_color;
            _selected_unfocused_color = resolved_style._selected_unfocused_color;
            _padding = resolved_style._padding;
            _font_size = resolved_style._font_size;
            _content_box->GetSlotAs<LinearSlot>().Margin(_padding);

            if (style_changed && _data_source != nullptr)
                Refresh();
        }

        // =========================================================================
        // Data Source
        // =========================================================================
        void TreeView::PostDeserialize()
        {
            _content_box = nullptr;
            for (auto &child: _children)
                if ((_content_box = dynamic_cast<VerticalBox *>(child.get())) != nullptr)
                    break;
            if (_content_box == nullptr)
            {
                _content_box = AddChild<VerticalBox>();
                _content_box->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            }
            _hovered_row = nullptr;
            _item_rows.clear();
            _visible_items.clear();
            _empty_drop_handler = nullptr;
            _empty_drop_handler_ref.reset();
            ScrollView::PostDeserialize();
            if (_data_source != nullptr)
                Refresh();
        }

        void TreeView::SetDataSource(ITreeViewDataSource* data_source)
        {
            _data_source = data_source;
            ClearSelection(false);
            _selection_anchor = kInvalidTreeItemId;
            ClearExpansionState();
            _hovered_row = nullptr;
            _visible_items.clear();
            _item_rows.clear();
            _content_box->ClearChildren();
            if (_data_source)
                Refresh();
            else
                InvalidateHierarchy();
        }

        // =========================================================================
        // Refresh
        // =========================================================================
        void TreeView::Refresh()
        {
            if (!_data_source)
                return;

            // Preserve still-valid expanded items
            std::unordered_set<TreeItemId> valid_expanded;
            for (TreeItemId id : _expanded_items)
            {
                if (_data_source->IsValid(id))
                    valid_expanded.insert(id);
            }
            _expanded_items = std::move(valid_expanded);

            // Clear current state
            TreeItemId hovered_item = kInvalidTreeItemId;
            if (auto* row = dynamic_cast<TreeViewRow*>(_hovered_row))
                hovered_item = row->GetItemId();
            _hovered_row = nullptr;
            _visible_items.clear();
            _item_rows.clear();
            _content_box->ClearChildren();

            // Collect visible items
            u32 count = 0;
            std::unordered_set<TreeItemId> visited;
            auto roots = _data_source->GetRootItems();
            for (TreeItemId root : roots)
                CollectVisibleItems(root, 0, count, visited);

            // Create rows
            RebuildRows();

            if (hovered_item != kInvalidTreeItemId)
            {
                if (auto* row = dynamic_cast<TreeViewRow*>(FindRowForItem(hovered_item)))
                {
                    _hovered_row = row;
                    UpdateTreeViewRowBackground(this, row, true);
                }
            }

            // Preserve valid selected items and remove items that disappeared from the data source.
            Vector<TreeItemId> valid_selected_items;
            for (TreeItemId id : _selected_items)
            {
                if (_data_source->IsValid(id) && _data_source->GetPresentation(id)._selectable)
                    valid_selected_items.push_back(id);
            }
            SetSelectionInternal(valid_selected_items, _selected_item, true);
            if (_selection_anchor != kInvalidTreeItemId && !_data_source->IsValid(_selection_anchor))
                _selection_anchor = _selected_item;
            InvalidateHierarchy();
        }

        void TreeView::CollectVisibleItems(TreeItemId item_id, u32 depth, u32& count,
                                           std::unordered_set<TreeItemId>& visited)
        {
            constexpr u32 kMaxDepth = 256;
            constexpr u32 kMaxNodes = 10000;

            if (depth > kMaxDepth || count >= kMaxNodes)
                return;
            if (!_data_source->IsValid(item_id))
                return;
            if (!visited.insert(item_id).second)
            {
                LOG_WARNING("TreeView: duplicate/cycle item id {}", item_id);
                return;
            }

            auto children = _data_source->GetChildren(item_id);
            bool has_children = !children.empty();

            VisibleTreeItem vi;
            vi._id = item_id;
            vi._depth = depth;
            vi._has_children = has_children;
            _visible_items.push_back(vi);
            ++count;

            if (_expanded_items.contains(item_id))
            {
                for (TreeItemId child : children)
                    CollectVisibleItems(child, depth + 1, count, visited);
            }
        }

        void TreeView::RebuildRows()
        {
            for (auto& vi : _visible_items)
            {
                if (!_data_source) break;
                auto pres = _data_source->GetPresentation(vi._id);
                bool expanded = _expanded_items.contains(vi._id);

                auto row = MakeRef<TreeViewRow>(this, vi._id, pres, vi._depth, vi._has_children, expanded,
                    static_cast<u32>(_item_rows.size()) + 1u);

                // Set up drop handler if this item accepts drops
                if (pres._drop_target)
                {
                     DropHandler dh;
                     dh._can_drop = [this, id = vi._id](const DragPayload& p) -> bool
                     {
                         if (p._type == EDragType::kTreeItem)
                         {
                             if (!_drop_callback && !_drop_at_callback) return false;
                             auto* tdp = static_cast<const TreeViewDragPayload*>(p._data);
                             if (!tdp) return false;
                             const Vector2f mouse_pos = Input::GetMousePos(Application::FocusedWindow());
                             const ETreeDropLocation location = ResolveDropLocation(id, mouse_pos.y);
                             const bool can_drop = CanDropAt(tdp->_source_tree, tdp->_item, id, location);
                             UpdateDropPreview(id, location, can_drop);
                             return can_drop;
                         }
                         return _external_can_drop_callback && _external_can_drop_callback(p, id);
                     };
                     dh._on_drop = [this, id = vi._id](const DragPayload& p, f32 x, f32 y)
                     {
                         if (p._type == EDragType::kTreeItem)
                             HandleDrop(p, x, y, id);
                         else if (_external_drop_callback)
                             _external_drop_callback(p, id, {x, y});
                     };
                    dh._use_custom_tree_feedback = true;
                    row->SetDropHandler(dh);
                }

                _content_box->AddChild(row);
                row->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, _row_height});
                _item_rows[vi._id] = row.get();
                UpdateTreeViewRowBackground(this, row.get(), row.get() == _hovered_row);
            }

            // Re-add empty drop handler area at the bottom
            if (_empty_drop_handler)
            {
                _content_box->RemoveChild(_empty_drop_handler);
                // Clone the drop handler to a new Border (the existing _empty_drop_handler
                // was removed and its owning Ref was consumed by the previous AddChild)
                auto border = MakeRef<Border>();
                _empty_drop_handler = border.get();
                _empty_drop_handler_ref = std::move(border);
                _empty_drop_handler->Thickness(0.0f);
                _empty_drop_handler->GetStyleOverride().SetBorderWidth(0.0f);
                _empty_drop_handler->GetStyleOverride().SetBackground(MakeColorBrush(Colors::kTransparent));
                {
                     DropHandler dh;
                     dh._can_drop = [this](const DragPayload& p) -> bool
                     {
                         if (p._type == EDragType::kTreeItem)
                         {
                             if (!_drop_callback) return false;
                             auto* tdp = static_cast<const TreeViewDragPayload*>(p._data);
                             if (!tdp) return false;
                             if (_can_drop_callback)
                                 return _can_drop_callback(tdp->_source_tree, tdp->_item, kInvalidTreeItemId);
                             return true;
                         }
                         return _external_can_drop_callback && _external_can_drop_callback(p, kInvalidTreeItemId);
                     };
                     dh._on_drop = [this](const DragPayload& p, f32 x, f32 y)
                     {
                         if (p._type == EDragType::kTreeItem)
                             HandleDrop(p, x, y, kInvalidTreeItemId);
                         else if (_external_drop_callback)
                             _external_drop_callback(p, kInvalidTreeItemId, {x, y});
                     };
                    _empty_drop_handler->SetDropHandler(dh);
                }
                _content_box->AddChild(_empty_drop_handler_ref);
                _empty_drop_handler->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            }
        }

        UIElement* TreeView::FindRowForItem(TreeItemId item) const
        {
            auto it = _item_rows.find(item);
            return it != _item_rows.end() ? it->second : nullptr;
        }

        UIElement* TreeView::GetRowForItem(TreeItemId item) const
        {
            return FindRowForItem(item);
        }

        // =========================================================================
        // Selection
        // =========================================================================
        void TreeView::SetSelectedItem(TreeItemId item, bool notify)
        {
            if (item != kInvalidTreeItemId && (!_data_source || !_data_source->IsValid(item) ||
                                               !_data_source->GetPresentation(item)._selectable))
                return;

            Vector<TreeItemId> items;
            if (item != kInvalidTreeItemId)
                items.push_back(item);
            _selection_anchor = item;
            SetSelectionInternal(items, item, notify);
        }

        void TreeView::SetSelectedItems(const Vector<TreeItemId> &items, bool notify)
        {
            Vector<TreeItemId> valid_items;
            valid_items.reserve(items.size());
            for (TreeItemId item : items)
            {
                if (item == kInvalidTreeItemId || !_data_source || !_data_source->IsValid(item) ||
                    !_data_source->GetPresentation(item)._selectable)
                    continue;
                if (std::find(valid_items.begin(), valid_items.end(), item) == valid_items.end())
                    valid_items.push_back(item);
            }
            if (!_is_multi_select_enabled && valid_items.size() > 1u)
                valid_items.resize(1u);

            const TreeItemId active_item = valid_items.empty() ? kInvalidTreeItemId : valid_items.front();
            _selection_anchor = active_item;
            SetSelectionInternal(valid_items, active_item, notify);
        }

        bool TreeView::IsItemSelected(TreeItemId item) const
        {
            return std::find(_selected_items.begin(), _selected_items.end(), item) != _selected_items.end();
        }

        void TreeView::SetMultiSelectEnabled(bool enabled)
        {
            if (_is_multi_select_enabled == enabled)
                return;
            _is_multi_select_enabled = enabled;
            if (!_is_multi_select_enabled && _selected_items.size() > 1u)
            {
                const TreeItemId active_item = _selected_item != kInvalidTreeItemId ?
                                                   _selected_item : _selected_items.front();
                SetSelectedItem(active_item, true);
            }
        }

        void TreeView::SetSelectionInternal(const Vector<TreeItemId> &items, TreeItemId active_item, bool notify)
        {
            Vector<TreeItemId> next_items;
            next_items.reserve(items.size());
            for (TreeItemId item : items)
            {
                if (item == kInvalidTreeItemId)
                    continue;
                if (!_data_source || !_data_source->IsValid(item) || !_data_source->GetPresentation(item)._selectable)
                    continue;
                if (std::find(next_items.begin(), next_items.end(), item) == next_items.end())
                    next_items.push_back(item);
            }
            if (!_is_multi_select_enabled && next_items.size() > 1u)
                next_items.resize(1u);

            if (next_items.empty())
                active_item = kInvalidTreeItemId;
            else if (std::find(next_items.begin(), next_items.end(), active_item) == next_items.end())
                active_item = next_items.front();

            if (next_items == _selected_items && active_item == _selected_item)
                return;

            const Vector<TreeItemId> previous_selected_items = _selected_items;
            _selected_items = std::move(next_items);
            _selected_item = active_item;

            for (TreeItemId item : previous_selected_items)
            {
                if (!IsItemSelected(item))
                {
                    if (auto* row = dynamic_cast<TreeViewRow*>(FindRowForItem(item)))
                        UpdateTreeViewRowBackground(this, row, row == _hovered_row);
                }
            }
            for (TreeItemId item : _selected_items)
            {
                if (auto* row = dynamic_cast<TreeViewRow*>(FindRowForItem(item)))
                    UpdateTreeViewRowBackground(this, row, row == _hovered_row);
            }

            if (notify && !_is_suppress_selection_notify)
                _on_selection_changed_delegate.Invoke(_selected_item);
        }

        void TreeView::ClearSelection(bool notify)
        {
            _selection_anchor = kInvalidTreeItemId;
            SetSelectionInternal({}, kInvalidTreeItemId, notify);
        }

        // =========================================================================
        // Expansion
        // =========================================================================
        void TreeView::SetExpanded(TreeItemId item, bool expanded)
        {
            if (!_data_source || !_data_source->IsValid(item)) return;

            if (expanded)
            {
                if (_expanded_items.insert(item).second)
                {
                    _on_expansion_changed_delegate.Invoke(item, true);
                    Refresh();
                }
            }
            else
            {
                if (_expanded_items.erase(item) > 0)
                {
                    _on_expansion_changed_delegate.Invoke(item, false);
                    Refresh();
                }
            }
        }

        void TreeView::SetExpandedItems(const std::unordered_set<TreeItemId> &items)
        {
            if (!_data_source)
                return;

            _expanded_items = items;
            Refresh();
        }

        bool TreeView::IsExpanded(TreeItemId item) const
        {
            return _expanded_items.contains(item);
        }

        void TreeView::ToggleExpanded(TreeItemId item)
        {
            SetExpanded(item, !IsExpanded(item));
        }

        void TreeView::ExpandAll()
        {
            if (!_data_source) return;
            for (auto& vi : _visible_items)
            {
                if (vi._has_children)
                    _expanded_items.insert(vi._id);
            }
            Refresh();
        }

        void TreeView::CollapseAll()
        {
            ClearExpansionState();
            Refresh();
        }

        void TreeView::ClearExpansionState()
        {
            _expanded_items.clear();
        }

        void TreeView::ExpandParents(TreeItemId item)
        {
            if (!_data_source || item == kInvalidTreeItemId) return;

            std::unordered_set<TreeItemId> visited;
            TreeItemId current = item;
            constexpr u32 kMaxIter = 256;
            u32 iter = 0;

            while (current != kInvalidTreeItemId && iter < kMaxIter)
            {
                if (!visited.insert(current).second)
                {
                    LOG_WARNING("TreeView::ExpandParents: cycle at item {}", current);
                    break;
                }
                current = _data_source->GetParent(current);
                if (current != kInvalidTreeItemId)
                    _expanded_items.insert(current);
                ++iter;
            }

            Refresh();
        }

        void TreeView::ScrollItemIntoView(TreeItemId item)
        {
            if (!_data_source || item == kInvalidTreeItemId) return;

            // Find the item in visible items
            i32 index = -1;
            for (i32 i = 0; i < (i32)_visible_items.size(); ++i)
            {
                if (_visible_items[i]._id == item)
                {
                    index = i;
                    break;
                }
            }
            if (index < 0) return;

            // Compute the vertical position of the row
            f32 row_top = (f32)index * _row_height;
            f32 row_bottom = row_top + _row_height;
            f32 content_height = (f32)_visible_items.size() * _row_height;

            // Check viewport
            f32 view_h = _content_rect.w;
            f32 current_offset = _current_offset.y;
            f32 target_y = _target_offset.y;

            if (row_top < -target_y)
            {
                // Row is above viewport - scroll up
                _target_offset.y = -row_top;
            }
            else if (row_bottom > -target_y + view_h)
            {
                // Row is below viewport - scroll down
                _target_offset.y = -(row_bottom - view_h);
            }

            _target_offset.y = std::clamp(_target_offset.y, _max_offset.y, 0.0f);
        }

        // =========================================================================
        // Row Events
        // =========================================================================
        void TreeView::HandleKeyDown(UIEvent &event)
        {
            if (_data_source == nullptr || _visible_items.empty())
                return;

            const TreeItemId selected = _selected_item;
            i32 selected_index = -1;
            for (i32 index = 0; index < static_cast<i32>(_visible_items.size()); ++index)
            {
                if (_visible_items[index]._id == selected)
                {
                    selected_index = index;
                    break;
                }
            }

            TreeItemId next_item = kInvalidTreeItemId;
            switch (event._key_code)
            {
                case EKey::kUP:
                    next_item = _visible_items[selected_index < 0 ? static_cast<i32>(_visible_items.size()) - 1 :
                                               std::max(selected_index - 1, 0)]._id;
                    break;
                case EKey::kDOWN:
                    next_item = _visible_items[selected_index < 0 ? 0 :
                                               std::min(selected_index + 1,
                                                        static_cast<i32>(_visible_items.size()) - 1)]._id;
                    break;
                case EKey::kLEFT:
                    if (selected_index < 0)
                        return;
                    if (_visible_items[selected_index]._has_children && IsExpanded(selected))
                    {
                        RequestFocus();
                        SetExpanded(selected, false);
                        event._is_handled = true;
                        return;
                    }
                    next_item = _data_source->GetParent(selected);
                    break;
                case EKey::kRIGHT:
                {
                    if (selected_index < 0)
                        return;
                    auto children = _data_source->GetChildren(selected);
                    if (children.empty())
                        return;
                    if (!IsExpanded(selected))
                    {
                        RequestFocus();
                        SetExpanded(selected, true);
                        event._is_handled = true;
                        return;
                    }
                    next_item = children.front();
                    break;
                }
                default:
                    return;
            }

            if (next_item == kInvalidTreeItemId)
                return;
            SetSelectedItem(next_item, true);
            ScrollItemIntoView(next_item);
            event._is_handled = true;
        }

        void TreeView::OnRowClicked(TreeItemId item)
        {
            RequestFocus();
            if (!_data_source || !_data_source->IsValid(item) || !_data_source->GetPresentation(item)._selectable)
                return;
            if (!_is_multi_select_enabled)
            {
                SetSelectedItem(item, true);
                return;
            }

            const bool control_down = IsControlDown();
            const bool shift_down = IsShiftDown();
            if (shift_down && _selection_anchor != kInvalidTreeItemId)
            {
                i32 item_index = -1;
                i32 anchor_index = -1;
                for (i32 index = 0; index < static_cast<i32>(_visible_items.size()); ++index)
                {
                    if (_visible_items[index]._id == item)
                        item_index = index;
                    if (_visible_items[index]._id == _selection_anchor)
                        anchor_index = index;
                }
                if (item_index >= 0 && anchor_index >= 0)
                {
                    Vector<TreeItemId> next_items;
                    if (control_down)
                        next_items = _selected_items;
                    const i32 begin = std::min(anchor_index, item_index);
                    const i32 end = std::max(anchor_index, item_index);
                    for (i32 index = begin; index <= end; ++index)
                    {
                        const TreeItemId range_item = _visible_items[index]._id;
                        if (!IsItemSelected(range_item))
                            next_items.push_back(range_item);
                    }
                    SetSelectionInternal(next_items, item, true);
                    return;
                }
            }

            if (control_down)
            {
                Vector<TreeItemId> next_items = _selected_items;
                const auto selected_it = std::find(next_items.begin(), next_items.end(), item);
                const bool is_removing = selected_it != next_items.end();
                if (is_removing)
                    next_items.erase(selected_it);
                else
                    next_items.push_back(item);

                TreeItemId active_item = _selected_item;
                if (!is_removing)
                    active_item = item;
                else if (active_item == item)
                    active_item = next_items.empty() ? kInvalidTreeItemId : next_items.back();
                _selection_anchor = item;
                SetSelectionInternal(next_items, active_item, true);
                return;
            }

            SetSelectedItem(item, true);
        }

        void TreeView::OnRowDoubleClicked(TreeItemId item)
        {
            _on_item_double_clicked_delegate.Invoke(item);
        }

        void TreeView::OnRowContextMenu(TreeItemId item, Vector2f pos)
        {
            _on_item_context_menu_delegate.Invoke(item, pos);
        }

        // =========================================================================
        // Drag & Drop
        // =========================================================================
        void TreeView::HandleDrop(const DragPayload& payload, f32 x, f32 y, TreeItemId target)
        {
            if (payload._type != EDragType::kTreeItem) return;
            auto* tdp = static_cast<const TreeViewDragPayload*>(payload._data);
            if (!tdp || (!_drop_callback && !_drop_at_callback)) return;

            const ETreeDropLocation location = ResolveDropLocation(target, y);
            if (_drop_at_callback && target != kInvalidTreeItemId)
                _drop_at_callback(tdp->_source_tree, tdp->_item, target, location);
            else if (_drop_callback)
                _drop_callback(tdp->_source_tree, tdp->_item, target);
        }

        ETreeDropLocation TreeView::ResolveDropLocation(TreeItemId target, f32 y) const
        {
            if (_can_drop_at_callback == nullptr || target == kInvalidTreeItemId)
                return ETreeDropLocation::kOnItem;
            UIElement *row = FindRowForItem(target);
            if (row == nullptr)
                return ETreeDropLocation::kOnItem;
            const Vector4f rect = row->GetArrangeRect();
            const f32 edge_height = std::min(6.0f, rect.w * 0.25f);
            if (y <= rect.y + edge_height)
                return ETreeDropLocation::kBeforeItem;
            if (y >= rect.y + rect.w - edge_height)
                return ETreeDropLocation::kAfterItem;
            return ETreeDropLocation::kOnItem;
        }

        bool TreeView::CanDropAt(TreeView *source_tree, TreeItemId source, TreeItemId target,
                                 ETreeDropLocation location) const
        {
            if (_can_drop_at_callback)
                return _can_drop_at_callback(source_tree, source, target, location);
            return _can_drop_callback == nullptr || _can_drop_callback(source_tree, source, target);
        }

        void TreeView::UpdateDropPreview(TreeItemId target, ETreeDropLocation location, bool can_drop)
        {
            const TreeItemId previous_item = _drop_preview_item;
            const ETreeDropLocation previous_location = _drop_preview_location;
            _drop_preview_item = can_drop ? target : kInvalidTreeItemId;
            _drop_preview_location = location;
            if (previous_item != _drop_preview_item || previous_location != _drop_preview_location)
                InvalidatePaint();
        }

        // =========================================================================
        // Render
        // =========================================================================
        void TreeView::RenderImpl(UIRenderer& r)
        {
            ScrollView::RenderImpl(r);
            if (!DragDropManager::Get().IsDragging(EDragType::kTreeItem) || _drop_preview_item == kInvalidTreeItemId)
                return;
            UIElement *row = FindRowForItem(_drop_preview_item);
            if (row == nullptr || !UIElement::IsPointInside(Input::GetMousePos(Application::FocusedWindow()), GetArrangeRect()))
                return;
            const Vector4f rect = row->GetArrangeRect();
            const Color color(0.18f, 0.72f, 1.0f, 0.95f);
            r.PushScissor(GetScrollViewportRect());
            if (_drop_preview_location == ETreeDropLocation::kOnItem)
            {
                r.DrawBox(rect.xy, rect.zw, 2.0f, color, -0.5f);
                r.PopScissor();
                return;
            }
            const f32 y = _drop_preview_location == ETreeDropLocation::kBeforeItem ? rect.y : rect.y + rect.w;
            UIBrush brush;
            brush._type = EUIBrushType::kColor;
            brush._tint = color;
            r.DrawQuad({rect.x + 4.0f, y - 1.5f, std::max(0.0f, rect.z - 8.0f), 3.0f}, brush, -0.5f);
            r.PopScissor();
        }

    }// namespace UI
}// namespace Ailu
