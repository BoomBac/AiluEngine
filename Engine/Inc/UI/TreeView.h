#pragma once
#ifndef __TREEVIEW_H__
#define __TREEVIEW_H__
#include <unordered_set>
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/DragDrop.h"
#include "generated/TreeView.gen.h"

namespace Ailu
{
    namespace UI
    {
        using TreeItemId = u64;
        inline constexpr TreeItemId kInvalidTreeItemId = 0u;

        struct AILU_API TreeItemPresentation
        {
            String _label;
            Render::Texture* _icon = nullptr;
            Color _text_color = Colors::kWhite;
            bool _selectable = true;
            bool _draggable = false;
            bool _drop_target = false;
            Vector4f _icon_uv_rect = {0.0f, 0.0f, 1.0f, 1.0f};
            Color _icon_color = Colors::kWhite;
        };

        class AILU_API ITreeViewDataSource
        {
        public:
            virtual ~ITreeViewDataSource() = default;

            virtual Vector<TreeItemId> GetRootItems() const = 0;
            virtual Vector<TreeItemId> GetChildren(TreeItemId parent) const = 0;
            virtual TreeItemId GetParent(TreeItemId item) const = 0;
            virtual TreeItemPresentation GetPresentation(TreeItemId item) const = 0;
            virtual bool IsValid(TreeItemId item) const = 0;
        };

        struct VisibleTreeItem
        {
            TreeItemId _id = kInvalidTreeItemId;
            u32 _depth = 0;
            bool _has_children = false;
        };

        struct TreeIncrementalUpdate
        {
            Vector<TreeItemId> _added_items;
            Vector<TreeItemId> _removed_items;
            Vector<TreeItemId> _reparented_items;
            bool _requires_full_refresh = false;
        };

        struct TreeViewMetrics
        {
            u64 _model_rebuild_count = 0u;
            u64 _incremental_update_count = 0u;
            u64 _row_create_count = 0u;
            u64 _row_reuse_count = 0u;
            u64 _row_destroy_count = 0u;
            f64 _last_model_update_ms = 0.0;
            f64 _last_row_sync_ms = 0.0;
            u32 _visible_item_count = 0u;
            u32 _realized_row_count = 0u;
            u32 _pooled_row_count = 0u;
        };

        struct TreeViewDragPayload
        {
            TreeView* _source_tree = nullptr;
            TreeItemId _item = kInvalidTreeItemId;
        };

        enum class ETreeDropLocation
        {
            kOnItem,
            kBeforeItem,
            kAfterItem
        };

        using TreeCanDragCallback = std::function<bool(TreeItemId)>;
        using TreeCanDropCallback = std::function<bool(TreeView*, TreeItemId, TreeItemId)>;
        using TreeDropCallback = std::function<void(TreeView*, TreeItemId, TreeItemId)>;
        using TreeCanDropAtCallback = std::function<bool(TreeView*, TreeItemId, TreeItemId, ETreeDropLocation)>;
        using TreeDropAtCallback = std::function<void(TreeView*, TreeItemId, TreeItemId, ETreeDropLocation)>;
        using TreeExternalCanDropCallback = std::function<bool(const DragPayload &, TreeItemId)>;
        using TreeExternalDropCallback = std::function<void(const DragPayload &, TreeItemId, Vector2f)>;

        ACLASS()
        class AILU_API TreeView : public ScrollView
        {
            GENERATED_BODY()
            DECLARE_DELEGATE(on_selection_changed, TreeItemId);
            DECLARE_DELEGATE(on_item_double_clicked, TreeItemId);
            DECLARE_DELEGATE(on_item_context_menu, TreeItemId, Vector2f);
            DECLARE_DELEGATE(on_expansion_changed, TreeItemId, bool);

        public:
            TreeView();
            ~TreeView() override = default;

            void SetDataSource(ITreeViewDataSource* data_source);
            ITreeViewDataSource* GetDataSource() const { return _data_source; }
            UIElement* GetRowForItem(TreeItemId item) const;
            UIElement* RealizeRowForItem(TreeItemId item);

            void Refresh();
            void ApplyIncrementalUpdate(const TreeIncrementalUpdate &update);
            void RefreshVisibleRowPresentations();
            const TreeViewMetrics &GetMetrics() const { return _metrics; }
            void ResetMetrics() { _metrics = {}; }
            const Vector<VisibleTreeItem> &GetVisibleItems() const { return _visible_items; }
            void SetShowRowNumbers(bool enabled)
            {
                if (_show_row_numbers == enabled) return;
                _show_row_numbers = enabled;
                Refresh();
            }
            bool ShowRowNumbers() const { return _show_row_numbers; }

            void SetSelectedItem(TreeItemId item, bool notify = true);
            TreeItemId GetSelectedItem() const { return _selected_item; }
            void SetSelectedItems(const Vector<TreeItemId> &items, bool notify = true);
            const Vector<TreeItemId> &GetSelectedItems() const { return _selected_items; }
            bool IsItemSelected(TreeItemId item) const;
            void SetMultiSelectEnabled(bool enabled);
            bool IsMultiSelectEnabled() const { return _is_multi_select_enabled; }
            void ClearSelection(bool notify = true);

            void SetExpanded(TreeItemId item, bool expanded);
            void SetExpandedItems(const std::unordered_set<TreeItemId> &items);
            bool IsExpanded(TreeItemId item) const;
            void ToggleExpanded(TreeItemId item);
            void SetExpandOnRowClick(bool enabled) { _expand_on_row_click = enabled; }
            void ExpandAll();
            void CollapseAll();
            void ClearExpansionState();

            void ExpandParents(TreeItemId item);
            void ScrollItemIntoView(TreeItemId item, bool immediate = false);

            void SetCanDragCallback(TreeCanDragCallback callback) { _can_drag_callback = std::move(callback); }
            void SetCanDropCallback(TreeCanDropCallback callback) { _can_drop_callback = std::move(callback); }
            void SetDropCallback(TreeDropCallback callback) { _drop_callback = std::move(callback); }
            void SetCanDropAtCallback(TreeCanDropAtCallback callback) { _can_drop_at_callback = std::move(callback); }
            void SetDropAtCallback(TreeDropAtCallback callback) { _drop_at_callback = std::move(callback); }
            void SetExternalCanDropCallback(TreeExternalCanDropCallback callback)
            {
                _external_can_drop_callback = std::move(callback);
            }
            void SetExternalDropCallback(TreeExternalDropCallback callback)
            {
                _external_drop_callback = std::move(callback);
            }

            // ── Style ────────────────────────────────────────────
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }
            UITreeViewStyleOverride &GetStyleOverride() { return _style_override; }
            const Padding &GetStylePadding() const { return _padding; }
            f32 GetStyleFontSize() const { return _font_size; }

            f32 _row_height = 22.0f;
            f32 _indent_width = 16.0f;
            f32 _expand_button_width = 16.0f;
            f32 _font_size = 14.0f;
            Color _normal_color = Color(0.15f, 0.15f, 0.2f, 1.0f);
            Color _hover_color = Color(0.2f, 0.2f, 0.4f, 1.0f);
            Color _selected_color = Color(0.3f, 0.3f, 0.6f, 1.0f);
            Color _selected_unfocused_color = Color(0.2f, 0.2f, 0.35f, 1.0f);

        public:
            void PreUpdate(f32 dt) override;
            void MeasureAndArrange(f32 dt) override;

        protected:
            void RenderImpl(UIRenderer& r) override;
            void PostDeserialize() override;

        private:
            void ResolveStyle(const UIStyleContext &context) override;
            void RebuildRows();
            void SyncVisibleRowsToViewport(bool force_rebind);
            void RebuildVisibleItemIndex();
            i32 FindVisibleItemIndex(TreeItemId item) const;
            void RestoreScrollAnchor(TreeItemId anchor_item, i32 old_index, f32 sub_row_offset);
            void CollectVisibleItems(TreeItemId parent_id, u32 depth, u32& count,
                                     std::unordered_set<TreeItemId>& visited,
                                     Vector<VisibleTreeItem>& out_items) const;
            UIElement* FindRowForItem(TreeItemId item) const;
            void OnRowClicked(TreeItemId item);
            void OnRowDoubleClicked(TreeItemId item);
            void OnRowContextMenu(TreeItemId item, Vector2f pos);
            void SetSelectionInternal(const Vector<TreeItemId> &items, TreeItemId active_item, bool notify);
            void HandleKeyDown(UIEvent &event);
            void HandleDrop(const DragPayload& payload, f32 x, f32 y, TreeItemId target);
            ETreeDropLocation ResolveDropLocation(TreeItemId target, f32 y) const;
            bool CanDropAt(TreeView *source_tree, TreeItemId source, TreeItemId target, ETreeDropLocation location) const;
            void UpdateDropPreview(TreeItemId target, ETreeDropLocation location, bool can_drop);

            ITreeViewDataSource* _data_source = nullptr;
            Vector<VisibleTreeItem> _visible_items;
            HashMap<TreeItemId, u32> _visible_item_index;
            std::unordered_set<TreeItemId> _expanded_items;
            HashMap<TreeItemId, UIElement*> _item_rows;
            Vector<TreeItemId> _selected_items;
            TreeItemId _selected_item = kInvalidTreeItemId;
            TreeItemId _selection_anchor = kInvalidTreeItemId;
            VerticalBox* _content_box = nullptr;
            Border* _top_spacer = nullptr;
            Border* _bottom_spacer = nullptr;
            Ref<Border> _top_spacer_ref;
            Ref<Border> _bottom_spacer_ref;
            Vector<Ref<UIElement>> _realized_rows;
            Vector<Ref<UIElement>> _row_pool;
            u32 _realized_begin = 0u;
            u32 _realized_end = 0u;
            bool _rows_dirty = false;
            TreeViewMetrics _metrics;
            UIElement* _hovered_row = nullptr;
            Border* _empty_drop_handler = nullptr;
            Ref<Border> _empty_drop_handler_ref;
            TreeViewDragPayload _drag_payload;

            TreeCanDragCallback _can_drag_callback;
            TreeCanDropCallback _can_drop_callback;
            TreeDropCallback _drop_callback;
            TreeCanDropAtCallback _can_drop_at_callback;
            TreeDropAtCallback _drop_at_callback;
            TreeExternalCanDropCallback _external_can_drop_callback;
            TreeExternalDropCallback _external_drop_callback;
            bool _expand_on_row_click = false;
            bool _show_row_numbers = false;
            bool _is_multi_select_enabled = false;

            // Drag initiation tracking
            TreeItemId _drag_pending_item = kInvalidTreeItemId;
            Vector2f _drag_pending_mouse_pos = Vector2f::kZero;
            bool _is_drag_started = false;
            TreeItemId _drop_preview_item = kInvalidTreeItemId;
            ETreeDropLocation _drop_preview_location = ETreeDropLocation::kOnItem;

            bool _is_suppress_selection_notify = false;

            UIStyleId _style_id;
            UITreeViewStyleOverride _style_override;
            UITreeViewStyle _resolved_style;
        };
    }// namespace UI
}// namespace Ailu
#endif// !__TREEVIEW_H__
