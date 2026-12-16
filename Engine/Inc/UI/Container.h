#ifndef __UI_CONTAINER_H__
#define __UI_CONTAINER_H__
#include "UIElement.h"
#include "UI/Style/UIStyles.h"
#include "UI/Style/UITheme.h"
#include "generated/Container.gen.h"

namespace Ailu
{
    namespace Render
    {
        class Texture;
    }
    namespace UI
    {
        ACLASS()
        class AILU_API Canvas : public UIElement
        {
            GENERATED_BODY()
        public:
            void SetClipChildren(bool enabled)
            {
                if (_clip_children == enabled)
                    return;
                _clip_children = enabled;
                InvalidatePaint();
            }
            Canvas();
            ~Canvas();
            Vector2f MeasureDesiredSize() override;
            Vector2f MeasureDesiredSize(f32 available_width) override;
            UIElement *HitTest(Vector2f pos) override;

            // ── Style ────────────────────────────────────────────
            UIControlVisualOverride &GetStyleOverride() { return _style_override; }

        private:
            Ref<UISlot> CreateSlotForChild() override;
            void MeasureAndArrange(f32 dt) override;
            void RenderImpl(UIRenderer &r) final;
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            UIControlVisualOverride *GetPropertyVisualOverride() override { return &_style_override; }

            bool _clip_children = false;
            APROPERTY()
            UIControlVisualOverride _style_override;
            mutable UIControlVisual _resolved_visual;
        };

        ACLASS()
        class AILU_API LinearBox : public UIElement
        {
            GENERATED_BODY()
        public:
            enum class EOrientation
            {
                kHorizontal,
                kVertical
            };
            LinearBox(EOrientation orientation = EOrientation::kHorizontal);
            Vector2f MeasureDesiredSize() override;
            Vector2f MeasureDesiredSize(f32 available_width) override;

            // ── Style ────────────────────────────────────────────
            UIControlVisualOverride &GetStyleOverride() { return _style_override; }

        private:
            Ref<UISlot> CreateSlotForChild() override;
            bool UsesVerticalChildLayout() const override { return _orientation == EOrientation::kVertical; }
            void MeasureAndArrange(f32 dt) override;
            void RenderImpl(UIRenderer &r) override;
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            UIControlVisualOverride *GetPropertyVisualOverride() override { return &_style_override; }
        private:
            EOrientation _orientation;
            APROPERTY()
            UIControlVisualOverride _style_override;
            mutable UIControlVisual _resolved_visual;
        };


        ACLASS()
        class AILU_API VerticalBox : public LinearBox
        {
            GENERATED_BODY()
        public:
            VerticalBox() :LinearBox(EOrientation::kVertical) {};
            ~VerticalBox() = default;
        };

        ACLASS()
        class AILU_API HorizontalBox : public LinearBox
        {
            GENERATED_BODY()
        public:
            HorizontalBox() : LinearBox(EOrientation::kHorizontal) {};
            ~HorizontalBox() = default;
        };

        ACLASS()
        class AILU_API ScrollView : public UIElement
        {
            GENERATED_BODY()
        public:
            ScrollView();
            virtual ~ScrollView() = default;
            void PreUpdate(f32 dt) override;
            void SetViewportHeight(f32 height) { GetSlot()->Size({GetSlot()->_size.x, height}); }
            void SetViewportWidth(f32 w) { GetSlot()->Size({w, GetSlot()->_size.y}); }
            void ResetScrollOffset();
            /// 内容真正可用的视口尺寸（扣掉滚动条占位）。外部做内容布局时用它，而不是 GetContentRect().zw。
            Vector2f GetViewportSize() const { return GetScrollViewportSize(); }
            [[nodiscard]] Vector4f InspectScrollClipRect() const { return GetScrollViewportRect(); }
            Vector2f MeasureDesiredSize() override;
            UIElement *HitTest(Vector2f pos) override;

            // ── Style ────────────────────────────────────────────
            UIScrollViewStyleOverride &GetStyleOverride() { return _style_override; }

        protected:
            Ref<UISlot> CreateSlotForChild() override;
            void RenderImpl(UIRenderer &r) override;
            void PostDeserialize() override;
            void MeasureAndArrange(f32 dt) override;
            void PostArrange() override;
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            bool HasVerticalBar() const;
            bool HasHorizontalBar() const;
            Vector2f GetScrollViewportSize() const;
            Vector4f GetScrollViewportRect() const;
            void UpdateScrollBarVisibility();
            Vector2f GetChildLayoutOffset() const override { return _current_offset; }
            Vector4f CalculateVerticalBarRect() const;
            Vector4f CalculateHorizontalBarRect() const;
        protected:
            inline static const f32 kScrollBarWidth = 6.0f;
            Vector2f _current_offset = Vector2f::kZero;
            Vector2f _target_offset = Vector2f::kZero, _max_offset = Vector2f::kZero;
            Vector2f _content_size;
            Vector4f _vbar_rect,_hbar_rect;
            bool _has_vertical_bar = false;
            bool _has_horizontal_bar = false;
            bool _is_hover_vbar = false, _is_hover_hbar;
            bool _is_dragging_bar = false;
            Vector2f _drag_start_mouse;     // 鼠标按下时位置(全局)
            f32 _drag_start_offset = 0.0f;// 按下时的_scroll_offset
            f32 _scroll_speed = 10.0f;
            bool _is_vertical = true;
            UIScrollViewStyleOverride _style_override;
            UIScrollViewStyle _resolved_style;
        };

        ACLASS()
        class AILU_API ListView : public ScrollView
        {
            GENERATED_BODY()
            DECLARE_DELEGATE(on_item_clicked, UIElement *, i32);
        public:
            ListView();
            ~ListView() = default;

            void AddItem(Ref<UIElement> item);
            void ClearItems();
            void SetSelectedIndex(i32 index);
            void ScrollItemIntoView(i32 index);
            void SetSelectedIndices(const Vector<i32> &indices);
            const Vector<i32> &GetSelectedIndices() const { return _selected_indices; }
            void SizeToContent(bool enable);
            bool IsSizeToContent() const { return _is_size_to_content; }
            void SetBackgroundBrush(const UIBrush &brush);
            bool HasCustomBackgroundBrush() const { return _is_background_brush_set; }
            void SetBackdropSourceRect(const Vector4f &source_rect) { _backdrop_source_rect = source_rect; }
            void SetCornerRadius(const Vector4f &corner_radius) { _corner_radius = corner_radius; }
            void SetBorder(Color color, f32 width);
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }
            Vector2f MeasureDesiredSize() override;
            Vector2f MeasureDesiredSize(f32 available_width) override;
        protected:
            APROPERTY()
            bool _is_size_to_content = false;// If true, the list will resize to fit its content
            void PostDeserialize() override;
            void RenderImpl(UIRenderer &r) final override;
            void ResolveStyle(const UIStyleContext &context) override;
        private:
            VerticalBox *_content_box = nullptr;// 用于布局子项
            UIElement *_hovered_item = nullptr;
            UIElement *_selected_item = nullptr;
            Vector<i32> _selected_indices;
            i32 _selection_anchor = -1;
            UIBrush _background_brush;
            bool _is_background_brush_set = false;
            Vector4f _backdrop_source_rect = Vector4f::kZero;
            Vector4f _corner_radius = Vector4f(4.0f);
            Color _border_color = Colors::kTransparent;
            f32 _border_width = 0.0f;
            UIStyleId _style_id;
            UIListViewStyle _resolved_list_style;
        };

        class Text;
        class Border;
        ACLASS()
        class AILU_API Dropdown : public UIElement
        {
            GENERATED_BODY()
            DECLARE_DELEGATE(on_selected_changed, i32);

        public:
            Dropdown();
            Dropdown(const Vector<String> &items);
            ~Dropdown() = default;
            void SetSelectedIndex(i32 index, bool notify = true);
            void SetDisplayText(const String &text);
            void SetMixed(bool mixed);
            bool IsMixed() const { return _is_mixed; }
            int GetSelectedIndex() const { return _selected_index; }
            String GetSelectedText() const;
            void SetItems(const Vector<String> &items) { _items = items; }
            void SetPopupBackdrop(Render::Texture *texture, const Vector4f &source_rect);
            void SetPopupBackdropEnabled(bool enabled) { _render_popup_backdrop = enabled; }
            using PopupItemBuilder = std::function<Ref<UIElement>(i32)>;
            using PopupBuilder = std::function<Ref<UIElement>(Vector2f)>;
            void SetPopupItemBuilder(PopupItemBuilder builder) { _popup_item_builder = std::move(builder); }
            void SetPopupBuilder(PopupBuilder builder) { _popup_builder = std::move(builder); }
            void SetOnPopupOpening(std::function<void()> callback) { _on_popup_opening = std::move(callback); }

            // ── Style ────────────────────────────────────────────
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }
            UIButtonStyleOverride &GetStyleOverride() { return _style_override; }

            Vector2f MeasureDesiredSize() final;
        private:
            void CreateContent();
            void RenderImpl(UIRenderer &r) final;
            void PostDeserialize() final;
            UIElement *HitTest(Vector2f pos) final;
            void PostArrange() final;
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
        private:
            APROPERTY()
            Vector<String> _items;
            i32 _selected_index = -1;
            bool _is_mixed = false;
            Vector4f _button_rect;
            Border *_border;
            HorizontalBox *_root;
            Text *_text;
            Text *_button;
            bool _is_dropdown_open = false;
            bool _render_popup_backdrop = true;
            Render::Texture *_popup_backdrop_texture = nullptr;
            Vector4f _popup_backdrop_source_rect = Vector4f::kZero;
            PopupItemBuilder _popup_item_builder;
            PopupBuilder _popup_builder;
            std::function<void()> _on_popup_opening;
            UIStyleId _style_id;
            UIButtonStyleOverride _style_override;
            UIButtonStyle _resolved_style;
        };

        ACLASS()
        class AILU_API CollapsibleView : public UIElement
        {
            GENERATED_BODY()
        public:
            inline static f32 s_header_height = 24.0f;
        public:
            //仅供反序列化调用，实际使用请调用带title的构造函数
            CollapsibleView();
            explicit CollapsibleView(String title);
            void Update(f32 dt) override;
            void SetCollapsed(bool collapsed, bool animated = false);
            bool IsCollapsed() const { return _is_collapsed; }
            Vector2f MeasureDesiredSize() override;
            // 子容器(Canvas)，用于放置用户内容
            UIElement* GetContent() { return _content; }
            UIElement* GetHeader() { return _header; }
            void SetTitle(const String &title);
            String GetTitle() const;
            Vector2f MeasureDesiredSize(f32 available_width) override;

            // ── Style ────────────────────────────────────────────
            UICollapsibleViewStyleOverride &GetStyleOverride() { return _style_override; }
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }
        private:
            void RenderImpl(UIRenderer &r) override;
            void PostDeserialize() override;
            void MeasureAndArrange(f32 dt) override;
            void ResolveStyle(const UIStyleContext &context) override;
        private:
            UIElement* _header; // 标题栏（内部有 Text + Icon/Button）
            UIElement* _content;// 折叠区的内容
            Text *_title;
            APROPERTY()
            String _title_text;
            APROPERTY()
            bool _is_collapsed = false;
            bool _is_animated = true;
            f32 _anim_progress = 1.0f;// 0.0=折叠 1.0=展开
            UIStyleId _style_id;
            UICollapsibleViewStyleOverride _style_override;
            UICollapsibleViewStyle _resolved_style;
        };

        ACLASS()
        class AILU_API SplitView : public UIElement
        {
            GENERATED_BODY()
        public:
            inline static const f32 kSplitBarThickness = 6.0f;
            SplitView();
            using UIElement::MeasureDesiredSize;
            void Update(f32 dt) override;
            f32 GetRatio() const { return _ratio; }
            void SetRatio(f32 ratio);
            UIElement *HitTest(Vector2f pos) override;

            // ── Style ────────────────────────────────────────────
            UIControlVisualOverride &GetStyleOverride() { return _style_override; }

            Vector2f MeasureDesiredSize(f32 available_width) override;

        public:
            APROPERTY()
            bool _is_horizontal = true;
        private:
            void RenderImpl(UIRenderer &r) override;
            void PostDeserialize() override;
            void MeasureAndArrange(f32 dt) override;
            Vector4f CalculateSplitBarRect(bool is_absolute) const;
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            UIControlVisualOverride *GetPropertyVisualOverride() override { return &_style_override; }
        private:
            APROPERTY()
            f32 _ratio = 0.5f;
            bool _is_dragging_bar = false;
            bool _is_hover_bar = false;
            UIControlVisualOverride _style_override;
            mutable UIControlVisual _resolved_visual;
            UISplitViewStyle _resolved_split_view_style;
        };
    }
}// namespace Ailu
#endif// !__UI_CONTAINER_H__
