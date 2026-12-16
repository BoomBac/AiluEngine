#include "Framework/Common/Log.h"
#include "UI/Icon.h"
#include "UI/Style/UITheme.h"
#include "UI/TreeView.h"
#include "UI/Basic.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Application.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace Ailu
{
    namespace UI
    {
        // =========================================================================
        // TreeViewRow - internal reusable row widget
        // =========================================================================
        namespace
        {
            UIBrush MakeColorBrush(const Color& color)
            {
                UIBrush brush;
                brush._type = EUIBrushType::kColor;
                brush._tint = color;
                return brush;
            }

            class TreeViewRow : public Border
            {
            public:
                using CanDropFn = std::function<bool(TreeItemId, const DragPayload &)>;
                using DropFn = std::function<void(TreeItemId, const DragPayload &, f32, f32)>;

                TreeViewRow(TreeView* tree, CanDropFn can_drop, DropFn on_drop)
                    : _tree(tree), _can_drop(std::move(can_drop)), _on_drop(std::move(on_drop))
                {
                    _bg_color = tree->_normal_color;
                    Thickness(0.0f);
                    GetStyleOverride().SetBorderWidth(0.0f);
                    GetStyleOverride().SetBackground(MakeColorBrush(tree->_normal_color));

                    _row_box = AddChild<HorizontalBox>();
                    _row_box->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);

                    _row_number = _row_box->AddChild<Text>("01");
                    _row_number->Name("TreeRowNumber");
                    _row_number->FontSize(10.0f, false);
                    _row_number->SetFontRole(EUIFontRole::kMonospace);
                    _row_number->GetSlotAs<LinearSlot>()
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFill).Size({18.0f, 0.0f});
                    _row_number->SetVisibility(EVisibility::kCollapsed);

                    // Border arranges its single child directly and does not apply the child's slot margin.  Keep
                    // the indentation inside the row so every hierarchy level is reflected in the visual layout.
                    _indent_spacer = _row_box->AddChild<Border>();
                    _indent_spacer->Thickness(0.0f);
                    _indent_spacer->GetStyleOverride().SetBorderWidth(0.0f);
                    _indent_spacer->GetStyleOverride().SetBackground(MakeColorBrush(Colors::kTransparent));
                    _indent_spacer->GetSlotAs<LinearSlot>().Size({0.0f, tree->_row_height})
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);

                    _expand_btn = _row_box->AddChild<Icon>(EUIIcon::ChevronRight);
                    _expand_btn->GetSlotAs<LinearSlot>()
                        .Size({tree->_expand_button_width, tree->_row_height})
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                        .Margin(Padding(0.0f, 0.0f, 2.0f, 0.0f));

                    _leaf_spacer = _row_box->AddChild<Text>(" ");
                    _leaf_spacer->FontSize(tree->GetStyleFontSize(), false);
                    _leaf_spacer->GetSlotAs<LinearSlot>()
                        .Size({tree->_expand_button_width, tree->_row_height})
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                        .Margin(Padding(0.0f, 0.0f, 2.0f, 0.0f));

                    _icon = _row_box->AddChild<Image>();
                    _icon->GetSlotAs<LinearSlot>().Size({16.0f, 16.0f})
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                        .Margin(Padding(0.0f, 0.0f, 4.0f, 0.0f));
                    _icon->SetVisibility(EVisibility::kCollapsed);

                    _label = _row_box->AddChild<Text>("");
                    _label->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
                    _label->FontSize(tree->GetStyleFontSize(), false);

                    DropHandler dh;
                    dh._can_drop = [this](const DragPayload &p) -> bool
                    {
                        return _drop_target && _item_id != kInvalidTreeItemId && _can_drop && _can_drop(_item_id, p);
                    };
                    dh._on_drop = [this](const DragPayload &p, f32 x, f32 y)
                    {
                        if (_drop_target && _item_id != kInvalidTreeItemId && _on_drop)
                            _on_drop(_item_id, p, x, y);
                    };
                    dh._use_custom_tree_feedback = true;
                    SetDropHandler(std::move(dh));
                }

                bool IsInlineEditing() const
                {
                    return _row_box != nullptr && _row_box->GetChildren().size() > 6u;
                }

                void Bind(TreeItemId id, const TreeItemPresentation& pres, u32 depth,
                          bool has_children, bool expanded, u32 row_number, bool preserve_label)
                {
                    const bool show_numbers = _tree->ShowRowNumbers();
                    const f32 row_h = _tree->_row_height;
                    const f32 expand_w = show_numbers ? 12.0f : _tree->_expand_button_width;
                    const f32 font_size = _tree->GetStyleFontSize();

                    _item_id = id;
                    _depth = depth;
                    _has_children = has_children;
                    _drop_target = pres._drop_target;
                    _name = std::format("TreeRow_{}", id);

                    GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, row_h});

                    if (show_numbers)
                    {
                        _row_number->SetVisibility(EVisibility::kVisible);
                        const String num_text = std::format("{:02}", row_number);
                        if (_row_number->GetText() != num_text)
                            _row_number->SetText(num_text, false);
                        _row_number->_color = pres._icon_color;
                        _row_number->GetStyleOverride().SetContentColor(pres._icon_color);
                    }
                    else
                    {
                        _row_number->SetVisibility(EVisibility::kCollapsed);
                    }

                    _indent_spacer->GetSlotAs<LinearSlot>().Size({depth * _tree->_indent_width, row_h});

                    if (has_children)
                    {
                        _expand_btn->SetVisibility(EVisibility::kVisible);
                        _expand_btn->SetIcon(expanded ? EUIIcon::ChevronDown : EUIIcon::ChevronRight);
                        _expand_btn->GetSlotAs<LinearSlot>().Size({expand_w, row_h});
                        _leaf_spacer->SetVisibility(EVisibility::kCollapsed);
                    }
                    else
                    {
                        _expand_btn->SetVisibility(EVisibility::kCollapsed);
                        _leaf_spacer->SetVisibility(EVisibility::kVisible);
                        _leaf_spacer->FontSize(font_size, false);
                        _leaf_spacer->GetSlotAs<LinearSlot>().Size({expand_w, row_h});
                    }

                    if (pres._icon != nullptr)
                    {
                        _icon->SetVisibility(EVisibility::kVisible);
                        _icon->SetTexture(pres._icon);
                        _icon->_uv_rect = pres._icon_uv_rect;
                        _icon->_tint_color = pres._icon_color;
                    }
                    else
                    {
                        _icon->SetVisibility(EVisibility::kCollapsed);
                    }

                    if (!preserve_label)
                    {
                        if (_label->GetText() != pres._label)
                            _label->SetText(pres._label, false);
                        _label->_color = pres._text_color;
                        _label->GetStyleOverride().SetContentColor(pres._text_color);
                        _label->FontSize(font_size, false);
                    }
                }

                TreeItemId GetItemId() const { return _item_id; }
                u32 GetDepth() const { return _depth; }
                bool HasChildren() const { return _has_children; }
                UIElement* GetExpandButton() const { return _expand_btn; }
                Text* GetLabel() const { return _label; }

            private:
                TreeView* _tree = nullptr;
                CanDropFn _can_drop;
                DropFn _on_drop;
                TreeItemId _item_id = kInvalidTreeItemId;
                u32 _depth = 0u;
                bool _has_children = false;
                bool _drop_target = false;
                HorizontalBox* _row_box = nullptr;
                Text* _row_number = nullptr;
                Border* _indent_spacer = nullptr;
                Icon* _expand_btn = nullptr;
                Text* _leaf_spacer = nullptr;
                Image* _icon = nullptr;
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

            auto make_spacer = []() -> Ref<Border>
            {
                auto spacer = MakeRef<Border>();
                spacer->Thickness(0.0f);
                spacer->GetStyleOverride().SetBorderWidth(0.0f);
                spacer->GetStyleOverride().SetBackground(MakeColorBrush(Colors::kTransparent));
                spacer->SetHitTestVisible(false);
                spacer->SetVisibility(EVisibility::kCollapsed);
                return spacer;
            };
            _top_spacer_ref = make_spacer();
            _top_spacer = _top_spacer_ref.get();
            _content_box->AddChild(_top_spacer_ref);
            _top_spacer->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 0.0f});

            _bottom_spacer_ref = make_spacer();
            _bottom_spacer = _bottom_spacer_ref.get();
            _content_box->AddChild(_bottom_spacer_ref);
            _bottom_spacer->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 0.0f});

            // Empty area drop handler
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
        void TreeView::PreUpdate(f32 dt)
        {
            ScrollView::PreUpdate(dt);
            SyncVisibleRowsToViewport(false);
        }

        void TreeView::MeasureAndArrange(f32 dt)
        {
            const f32 expected_rows_height = static_cast<f32>(_visible_items.size()) * _row_height;
            const u32 active_count = _realized_end >= _realized_begin ? (_realized_end - _realized_begin) : 0u;
            const f32 top_h = static_cast<f32>(_realized_begin) * _row_height;
            const f32 bottom_h = std::max(0.0f, expected_rows_height - top_h - static_cast<f32>(active_count) * _row_height);
            if (_top_spacer != nullptr)
            {
                _top_spacer->SetVisibility(top_h > 0.0f ? EVisibility::kVisible : EVisibility::kCollapsed);
                _top_spacer->GetSlotAs<LinearSlot>().Size({0.0f, top_h});
            }
            if (_bottom_spacer != nullptr)
            {
                _bottom_spacer->SetVisibility(bottom_h > 0.0f ? EVisibility::kVisible : EVisibility::kCollapsed);
                _bottom_spacer->GetSlotAs<LinearSlot>().Size({0.0f, bottom_h});
            }

            ScrollView::MeasureAndArrange(dt);
            const u32 prev_begin = _realized_begin;
            const u32 prev_end = _realized_end;
            const bool was_dirty = _rows_dirty;
            SyncVisibleRowsToViewport(false);
            if (was_dirty || _realized_begin != prev_begin || _realized_end != prev_end)
                ScrollView::MeasureAndArrange(dt);
        }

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
            _content_box->ClearChildren();
            _hovered_row = nullptr;
            _item_rows.clear();
            _visible_items.clear();
            _visible_item_index.clear();
            _realized_rows.clear();
            _row_pool.clear();
            _realized_begin = 0u;
            _realized_end = 0u;
            _rows_dirty = false;

            auto make_spacer = []() -> Ref<Border>
            {
                auto spacer = MakeRef<Border>();
                spacer->Thickness(0.0f);
                spacer->GetStyleOverride().SetBorderWidth(0.0f);
                spacer->GetStyleOverride().SetBackground(MakeColorBrush(Colors::kTransparent));
                spacer->SetHitTestVisible(false);
                spacer->SetVisibility(EVisibility::kCollapsed);
                return spacer;
            };
            _top_spacer_ref = make_spacer();
            _top_spacer = _top_spacer_ref.get();
            _content_box->AddChild(_top_spacer_ref);
            _top_spacer->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 0.0f});

            _bottom_spacer_ref = make_spacer();
            _bottom_spacer = _bottom_spacer_ref.get();
            _content_box->AddChild(_bottom_spacer_ref);
            _bottom_spacer->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 0.0f});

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
            _visible_item_index.clear();
            _item_rows.clear();
            for (auto &row : _realized_rows)
            {
                row->SetVisibility(EVisibility::kCollapsed);
                _row_pool.push_back(std::move(row));
            }
            _realized_rows.clear();
            _realized_begin = 0u;
            _realized_end = 0u;
            _rows_dirty = false;
            if (_top_spacer != nullptr)
            {
                _top_spacer->SetVisibility(EVisibility::kCollapsed);
                _top_spacer->GetSlotAs<LinearSlot>().Size({0.0f, 0.0f});
            }
            if (_bottom_spacer != nullptr)
            {
                _bottom_spacer->SetVisibility(EVisibility::kCollapsed);
                _bottom_spacer->GetSlotAs<LinearSlot>().Size({0.0f, 0.0f});
            }
            _metrics._visible_item_count = 0u;
            _metrics._realized_row_count = 0u;
            _metrics._pooled_row_count = static_cast<u32>(_row_pool.size());
            if (_data_source)
                Refresh();
            else
                InvalidateHierarchy();
        }

        void TreeView::RebuildVisibleItemIndex()
        {
            _visible_item_index.clear();
            _visible_item_index.reserve(_visible_items.size());
            for (u32 index = 0u; index < static_cast<u32>(_visible_items.size()); ++index)
                _visible_item_index.emplace(_visible_items[index]._id, index);
        }

        i32 TreeView::FindVisibleItemIndex(TreeItemId item) const
        {
            const auto it = _visible_item_index.find(item);
            return it != _visible_item_index.end() ? static_cast<i32>(it->second) : -1;
        }

        void TreeView::RestoreScrollAnchor(TreeItemId anchor_item, i32 old_index, f32 sub_row_offset)
        {
            if (anchor_item == kInvalidTreeItemId || old_index < 0 || _row_height <= 0.0f)
                return;
            const i32 new_index = FindVisibleItemIndex(anchor_item);
            if (new_index < 0)
                return;
            const f32 next_scroll_top = static_cast<f32>(new_index) * _row_height + sub_row_offset;
            f32 view_h = GetScrollViewportSize().y;
            if (view_h <= 0.0f)
                view_h = _content_rect.w > 0.0f ? _content_rect.w : 400.0f;
            const f32 content_h = static_cast<f32>(_visible_items.size()) * _row_height + _padding._t + _padding._b;
            const f32 min_offset_y = std::min(0.0f, view_h - content_h);
            _max_offset.y = min_offset_y;
            _target_offset.y = std::clamp(-(next_scroll_top + _padding._t), min_offset_y, 0.0f);
            _current_offset.y = std::clamp(-(next_scroll_top + _padding._t), min_offset_y, 0.0f);
        }

        // =========================================================================
        // Refresh
        // =========================================================================
        void TreeView::Refresh()
        {
            if (!_data_source)
                return;

            const auto model_begin = std::chrono::steady_clock::now();

            TreeItemId anchor_item = kInvalidTreeItemId;
            i32 anchor_old_index = -1;
            f32 anchor_sub_row_offset = 0.0f;
            if (!_visible_items.empty() && _target_offset.y < -0.5f && _row_height > 0.0f)
            {
                const f32 scroll_top = std::max(0.0f, -_target_offset.y - _padding._t);
                anchor_old_index = std::min(static_cast<i32>(std::floor(scroll_top / _row_height)),
                                            static_cast<i32>(_visible_items.size()) - 1);
                if (anchor_old_index >= 0)
                {
                    anchor_item = _visible_items[static_cast<size_t>(anchor_old_index)]._id;
                    anchor_sub_row_offset = scroll_top - static_cast<f32>(anchor_old_index) * _row_height;
                }
            }

            // Preserve still-valid expanded items
            std::unordered_set<TreeItemId> valid_expanded;
            for (TreeItemId id : _expanded_items)
            {
                if (_data_source->IsValid(id))
                    valid_expanded.insert(id);
            }
            _expanded_items = std::move(valid_expanded);

            // Collect visible items
            _visible_items.clear();
            u32 count = 0;
            std::unordered_set<TreeItemId> visited;
            auto roots = _data_source->GetRootItems();
            for (TreeItemId root : roots)
                CollectVisibleItems(root, 0, count, visited, _visible_items);
            RebuildVisibleItemIndex();
            RestoreScrollAnchor(anchor_item, anchor_old_index, anchor_sub_row_offset);

            ++_metrics._model_rebuild_count;
            _metrics._last_model_update_ms =
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - model_begin).count();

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

            _rows_dirty = true;
            RebuildRows();
            InvalidateHierarchy();
        }

        void TreeView::ApplyIncrementalUpdate(const TreeIncrementalUpdate &update)
        {
            if (!_data_source)
                return;
            if (update._requires_full_refresh || (_visible_items.empty() && !update._added_items.empty()))
            {
                Refresh();
                return;
            }
            if (update._added_items.empty() && update._removed_items.empty() && update._reparented_items.empty())
            {
                RefreshVisibleRowPresentations();
                return;
            }

            const auto model_begin = std::chrono::steady_clock::now();

            TreeItemId anchor_item = kInvalidTreeItemId;
            i32 anchor_old_index = -1;
            f32 anchor_sub_row_offset = 0.0f;
            if (!_visible_items.empty() && _target_offset.y < -0.5f && _row_height > 0.0f)
            {
                const f32 scroll_top = std::max(0.0f, -_target_offset.y - _padding._t);
                anchor_old_index = std::min(static_cast<i32>(std::floor(scroll_top / _row_height)),
                                            static_cast<i32>(_visible_items.size()) - 1);
                if (anchor_old_index >= 0)
                {
                    anchor_item = _visible_items[static_cast<size_t>(anchor_old_index)]._id;
                    anchor_sub_row_offset = scroll_top - static_cast<f32>(anchor_old_index) * _row_height;
                }
            }

            std::unordered_set<TreeItemId> remove_set;
            remove_set.reserve(update._removed_items.size() + update._reparented_items.size());
            for (TreeItemId id : update._removed_items)
            {
                remove_set.insert(id);
                _expanded_items.erase(id);
            }
            for (TreeItemId id : update._reparented_items)
                remove_set.insert(id);

            std::unordered_set<TreeItemId> affected_parents;
            // Remove deleted / reparented items and their visible subtrees in one pass.
            Vector<VisibleTreeItem> after_remove;
            after_remove.reserve(_visible_items.size());
            Vector<TreeItemId> depth_stack;
            for (size_t i = 0u; i < _visible_items.size();)
            {
                const auto &vi = _visible_items[i];
                if (depth_stack.size() > vi._depth)
                    depth_stack.resize(vi._depth);
                const TreeItemId parent_id = vi._depth > 0u && !depth_stack.empty() ? depth_stack.back() : kInvalidTreeItemId;

                if (remove_set.contains(vi._id))
                {
                    affected_parents.insert(parent_id);
                    const u32 removed_depth = vi._depth;
                    if (update._removed_items.end() != std::find(update._removed_items.begin(), update._removed_items.end(), vi._id))
                    {
                        // Also drop any descendant expansion flags for deleted subtrees.
                        for (size_t j = i + 1u; j < _visible_items.size() && _visible_items[j]._depth > removed_depth; ++j)
                            _expanded_items.erase(_visible_items[j]._id);
                    }
                    ++i;
                    while (i < _visible_items.size() && _visible_items[i]._depth > removed_depth)
                        ++i;
                    continue;
                }
                after_remove.push_back(vi);
                if (depth_stack.size() == vi._depth)
                    depth_stack.push_back(vi._id);
                else
                    depth_stack[vi._depth] = vi._id;
                ++i;
            }

            std::unordered_set<TreeItemId> touched_items;
            touched_items.reserve(update._added_items.size() + update._reparented_items.size());
            for (TreeItemId id : update._added_items)
            {
                if (!_data_source->IsValid(id))
                    continue;
                touched_items.insert(id);
                affected_parents.insert(_data_source->GetParent(id));
            }
            for (TreeItemId id : update._reparented_items)
            {
                if (!_data_source->IsValid(id))
                    continue;
                touched_items.insert(id);
                affected_parents.insert(_data_source->GetParent(id));
            }

            Vector<VisibleTreeItem> next_visible;
            if (affected_parents.contains(kInvalidTreeItemId))
            {
                // Root list changed: reuse untouched root subtrees directly from after_remove.
                struct RootSlice
                {
                    size_t _begin = 0u;
                    size_t _end = 0u;
                    bool _clean = true;
                };
                HashMap<TreeItemId, RootSlice> root_slices;
                for (size_t i = 0u; i < after_remove.size();)
                {
                    const TreeItemId root_id = after_remove[i]._id;
                    size_t j = i + 1u;
                    bool clean = !affected_parents.contains(root_id) && !touched_items.contains(root_id);
                    while (j < after_remove.size() && after_remove[j]._depth > 0u)
                    {
                        if (affected_parents.contains(after_remove[j]._id) || touched_items.contains(after_remove[j]._id))
                            clean = false;
                        ++j;
                    }
                    root_slices.emplace(root_id, RootSlice{i, j, clean});
                    i = j;
                }

                std::unordered_set<TreeItemId> visited;
                u32 count = 0u;
                auto roots = _data_source->GetRootItems();
                next_visible.reserve(std::max(after_remove.size(), roots.size()));
                for (TreeItemId root : roots)
                {
                    const auto slice_it = root_slices.find(root);
                    if (slice_it != root_slices.end() && slice_it->second._clean && _data_source->IsValid(root) &&
                        visited.insert(root).second)
                    {
                        for (size_t k = slice_it->second._begin + 1u; k < slice_it->second._end; ++k)
                            visited.insert(after_remove[k]._id);
                        next_visible.insert(next_visible.end(),
                                            after_remove.begin() + slice_it->second._begin,
                                            after_remove.begin() + slice_it->second._end);
                        count += static_cast<u32>(slice_it->second._end - slice_it->second._begin);
                    }
                    else
                    {
                        CollectVisibleItems(root, 0u, count, visited, next_visible);
                    }
                }
            }
            else if (!affected_parents.empty())
            {
                // Only non-root branches changed: splice updated children for visible affected parents.
                std::unordered_set<TreeItemId> visited;
                visited.reserve(after_remove.size());
                for (const auto &vi : after_remove)
                    visited.insert(vi._id);
                next_visible.reserve(after_remove.size() + update._added_items.size());
                u32 count = static_cast<u32>(after_remove.size());
                for (size_t i = 0u; i < after_remove.size();)
                {
                    VisibleTreeItem vi = after_remove[i];
                    if (affected_parents.contains(vi._id) && _data_source->IsValid(vi._id))
                    {
                        auto children = _data_source->GetChildren(vi._id);
                        vi._has_children = !children.empty();
                        next_visible.push_back(vi);
                        const u32 parent_depth = vi._depth;
                        size_t j = i + 1u;
                        while (j < after_remove.size() && after_remove[j]._depth > parent_depth)
                        {
                            visited.erase(after_remove[j]._id);
                            ++j;
                        }
                        if (_expanded_items.contains(vi._id))
                        {
                            for (TreeItemId child : children)
                                CollectVisibleItems(child, parent_depth + 1u, count, visited, next_visible);
                        }
                        i = j;
                    }
                    else
                    {
                        next_visible.push_back(vi);
                        ++i;
                    }
                }
            }
            else
            {
                next_visible = std::move(after_remove);
            }

            _visible_items = std::move(next_visible);
            RebuildVisibleItemIndex();
            RestoreScrollAnchor(anchor_item, anchor_old_index, anchor_sub_row_offset);

            ++_metrics._incremental_update_count;
            _metrics._last_model_update_ms =
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - model_begin).count();

            Vector<TreeItemId> valid_selected_items;
            for (TreeItemId id : _selected_items)
            {
                if (_data_source->IsValid(id) && _data_source->GetPresentation(id)._selectable)
                    valid_selected_items.push_back(id);
            }
            SetSelectionInternal(valid_selected_items, _selected_item, true);
            if (_selection_anchor != kInvalidTreeItemId && !_data_source->IsValid(_selection_anchor))
                _selection_anchor = _selected_item;

            _rows_dirty = true;
            RebuildRows();
            InvalidateHierarchy();
        }

        void TreeView::RefreshVisibleRowPresentations()
        {
            if (!_data_source)
                return;
            _rows_dirty = true;
            SyncVisibleRowsToViewport(true);
            InvalidatePaint();
        }

        void TreeView::CollectVisibleItems(TreeItemId item_id, u32 depth, u32& count,
                                           std::unordered_set<TreeItemId>& visited,
                                           Vector<VisibleTreeItem>& out_items) const
        {
            constexpr u32 kMaxDepth = 512u;
            constexpr u32 kMaxNodes = 1'000'000u;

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
            out_items.push_back(vi);
            ++count;

            if (_expanded_items.contains(item_id))
            {
                for (TreeItemId child : children)
                    CollectVisibleItems(child, depth + 1, count, visited, out_items);
            }
        }

        void TreeView::RebuildRows()
        {
            SyncVisibleRowsToViewport(true);
        }

        void TreeView::SyncVisibleRowsToViewport(bool force_rebind)
        {
            if (!_data_source || _content_box == nullptr)
                return;

            const u32 total = static_cast<u32>(_visible_items.size());
            f32 view_h = GetScrollViewportSize().y;
            if (view_h <= 0.0f)
                view_h = _content_rect.w > 0.0f
                    ? _content_rect.w
                    : (GetSlot() != nullptr && GetSlot()->_size.y > 0.0f ? GetSlot()->_size.y : 400.0f);
            const f32 scroll_top = std::max(0.0f, -_current_offset.y - _padding._t);
            constexpr u32 kOverscanRows = 4u;
            const u32 first_visible = _row_height > 0.0f ? static_cast<u32>(std::floor(scroll_top / _row_height)) : 0u;
            const u32 visible_count = _row_height > 0.0f ? static_cast<u32>(std::ceil(view_h / _row_height)) + 1u : 20u;
            u32 first = first_visible > kOverscanRows ? first_visible - kOverscanRows : 0u;
            if (first > total)
                first = total;
            const u32 last = std::min(total, first_visible + visible_count + kOverscanRows);

            if (!force_rebind && !_rows_dirty && first == _realized_begin && last == _realized_end)
                return;

            const auto sync_begin = std::chrono::steady_clock::now();

            TreeItemId hovered_item = kInvalidTreeItemId;
            if (auto *hovered = dynamic_cast<TreeViewRow *>(_hovered_row))
                hovered_item = hovered->GetItemId();

            // Keep track of previously realized rows so visible items keep their row widgets and inline edits.
            HashMap<TreeItemId, Ref<UIElement>> reusable_by_id;
            reusable_by_id.reserve(_realized_rows.size());
            Vector<Ref<UIElement>> active_editing_offscreen;
            for (auto &row_ref : _realized_rows)
            {
                auto *row = static_cast<TreeViewRow *>(row_ref.get());
                const TreeItemId row_id = row->GetItemId();
                const i32 new_index = FindVisibleItemIndex(row_id);
                if (new_index >= static_cast<i32>(first) && new_index < static_cast<i32>(last))
                {
                    reusable_by_id.emplace(row_id, std::move(row_ref));
                }
                else if (row->IsInlineEditing())
                {
                    row->SetVisibility(EVisibility::kCollapsed);
                    active_editing_offscreen.push_back(std::move(row_ref));
                }
                else
                {
                    row->SetVisibility(EVisibility::kCollapsed);
                    _row_pool.push_back(std::move(row_ref));
                }
            }
            _realized_rows.clear();
            _item_rows.clear();
            _hovered_row = nullptr;

            const f32 top_h = static_cast<f32>(first) * _row_height;
            const f32 bottom_h = static_cast<f32>(total - last) * _row_height;
            if (_top_spacer != nullptr)
            {
                _top_spacer->SetVisibility(top_h > 0.0f ? EVisibility::kVisible : EVisibility::kCollapsed);
                _top_spacer->GetSlotAs<LinearSlot>().Size({0.0f, top_h});
            }
            if (_bottom_spacer != nullptr)
            {
                _bottom_spacer->SetVisibility(bottom_h > 0.0f ? EVisibility::kVisible : EVisibility::kCollapsed);
                _bottom_spacer->GetSlotAs<LinearSlot>().Size({0.0f, bottom_h});
            }

            _realized_rows.reserve(last - first + active_editing_offscreen.size());
            for (u32 index = first; index < last; ++index)
            {
                const VisibleTreeItem &vi = _visible_items[index];
                Ref<UIElement> row_ref;
                bool kept_existing = false;
                if (auto it = reusable_by_id.find(vi._id); it != reusable_by_id.end())
                {
                    row_ref = std::move(it->second);
                    reusable_by_id.erase(it);
                    kept_existing = true;
                }
                else if (!_row_pool.empty())
                {
                    row_ref = std::move(_row_pool.back());
                    _row_pool.pop_back();
                    ++_metrics._row_reuse_count;
                }
                else
                {
                    auto created = MakeRef<TreeViewRow>(
                        this,
                        [this](TreeItemId id, const DragPayload &p) -> bool
                        {
                            if (p._type == EDragType::kTreeItem)
                            {
                                if (!_drop_callback && !_drop_at_callback) return false;
                                auto *tdp = static_cast<const TreeViewDragPayload *>(p._data);
                                if (!tdp) return false;
                                const Vector2f mouse_pos = Input::GetMousePos(Application::FocusedWindow());
                                const ETreeDropLocation location = ResolveDropLocation(id, mouse_pos.y);
                                const bool can_drop = CanDropAt(tdp->_source_tree, tdp->_item, id, location);
                                UpdateDropPreview(id, location, can_drop);
                                return can_drop;
                            }
                            return _external_can_drop_callback && _external_can_drop_callback(p, id);
                        },
                        [this](TreeItemId id, const DragPayload &p, f32 x, f32 y)
                        {
                            if (p._type == EDragType::kTreeItem)
                                HandleDrop(p, x, y, id);
                            else if (_external_drop_callback)
                                _external_drop_callback(p, id, {x, y});
                        });
                    row_ref = created;
                    _content_box->AddChild(row_ref);
                    ++_metrics._row_create_count;
                }

                auto *row = static_cast<TreeViewRow *>(row_ref.get());
                row->SetVisibility(EVisibility::kVisible);
                if (!kept_existing || force_rebind || _show_row_numbers || row->GetDepth() != vi._depth ||
                    row->HasChildren() != vi._has_children)
                {
                    const auto pres = _data_source->GetPresentation(vi._id);
                    const bool expanded = _expanded_items.contains(vi._id);
                    row->Bind(vi._id, pres, vi._depth, vi._has_children, expanded, index + 1u, row->IsInlineEditing());
                }
                _item_rows[vi._id] = row;
                if (vi._id == hovered_item)
                    _hovered_row = row;
                UpdateTreeViewRowBackground(this, row, row == _hovered_row);
                _realized_rows.push_back(std::move(row_ref));
            }

            // Return any remaining unused entries from reusable_by_id (should already be empty) and trim pool if huge.
            for (auto &[id, leftover] : reusable_by_id)
            {
                (void)id;
                leftover->SetVisibility(EVisibility::kCollapsed);
                _row_pool.push_back(std::move(leftover));
            }
            constexpr size_t kMaxPooledRows = 32u;
            if (_row_pool.size() > kMaxPooledRows && UIManager::Get() != nullptr)
            {
                while (_row_pool.size() > kMaxPooledRows)
                {
                    _content_box->RemoveChild(_row_pool.back());
                    _row_pool.pop_back();
                    ++_metrics._row_destroy_count;
                }
            }

            // Ensure _content_box child order: _top_spacer, active rows..., _bottom_spacer, _empty_drop_handler.
            u32 child_cursor = 0u;
            auto place_child = [this, &child_cursor](UIElement *element)
            {
                if (element == nullptr)
                    return;
                if (_content_box->ChildAt(child_cursor) != element)
                    _content_box->MoveChild(element, child_cursor);
                ++child_cursor;
            };
            place_child(_top_spacer);
            for (const auto &row_ref : _realized_rows)
                place_child(row_ref.get());
            for (auto &editing_row : active_editing_offscreen)
                _realized_rows.push_back(std::move(editing_row));
            place_child(_bottom_spacer);
            place_child(_empty_drop_handler);

            _realized_begin = first;
            _realized_end = last;
            _rows_dirty = false;

            _metrics._visible_item_count = total;
            _metrics._realized_row_count = last - first;
            _metrics._pooled_row_count = static_cast<u32>(_row_pool.size());
            _metrics._last_row_sync_ms =
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - sync_begin).count();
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

        UIElement* TreeView::RealizeRowForItem(TreeItemId item)
        {
            if (!_data_source || item == kInvalidTreeItemId)
                return nullptr;
            ExpandParents(item);
            ScrollItemIntoView(item, true);
            SyncVisibleRowsToViewport(false);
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
            constexpr u32 kMaxIter = 512;
            u32 iter = 0;
            bool any_expanded = false;

            while (current != kInvalidTreeItemId && iter < kMaxIter)
            {
                if (!visited.insert(current).second)
                {
                    LOG_WARNING("TreeView::ExpandParents: cycle at item {}", current);
                    break;
                }
                current = _data_source->GetParent(current);
                if (current != kInvalidTreeItemId && _expanded_items.insert(current).second)
                    any_expanded = true;
                ++iter;
            }

            if (any_expanded || FindVisibleItemIndex(item) < 0)
                Refresh();
        }

        void TreeView::ScrollItemIntoView(TreeItemId item, bool immediate)
        {
            if (!_data_source || item == kInvalidTreeItemId) return;

            const i32 index = FindVisibleItemIndex(item);
            if (index < 0) return;

            // Compute the vertical position of the row
            const f32 row_top = static_cast<f32>(index) * _row_height;
            const f32 row_bottom = row_top + _row_height;
            const f32 content_height = static_cast<f32>(_visible_items.size()) * _row_height + _padding._t + _padding._b;

            // Check viewport
            f32 view_h = GetScrollViewportSize().y;
            if (view_h <= 0.0f)
                view_h = _content_rect.w > 0.0f
                    ? _content_rect.w
                    : (GetSlot() != nullptr && GetSlot()->_size.y > 0.0f ? GetSlot()->_size.y : 400.0f);
            const f32 min_offset_y = std::min(0.0f, view_h - content_height);
            _max_offset.y = min_offset_y;

            const f32 target_y = _target_offset.y;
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

            _target_offset.y = std::clamp(_target_offset.y, min_offset_y, 0.0f);
            if (immediate)
            {
                _current_offset.y = _target_offset.y;
                if (_content_box != nullptr)
                    _content_box->InvalidateTransform();
                SyncVisibleRowsToViewport(false);
            }
        }

        // =========================================================================
        // Row Events
        // =========================================================================
        void TreeView::HandleKeyDown(UIEvent &event)
        {
            if (_data_source == nullptr || _visible_items.empty())
                return;

            const TreeItemId selected = _selected_item;
            const i32 selected_index = FindVisibleItemIndex(selected);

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
                const i32 item_index = FindVisibleItemIndex(item);
                const i32 anchor_index = FindVisibleItemIndex(_selection_anchor);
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
