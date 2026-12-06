#ifndef __UI_BASIC_H__
#define __UI_BASIC_H__
#include "UIElement.h"
#include "Assets/AssetResidency.h"
#include "UI/Style/UIStyles.h"
#include "UI/Style/UITheme.h"
#include "Render/Font.h"
#include "generated/Basic.gen.h"
namespace Ailu
{
    namespace Render
    {
        class Texture;
        class Texture2D;
        struct Font;
    }

    namespace UI
    {
        class Text;
        class Image;
        ACLASS()
        class AILU_API Button : public UIElement
        {
            GENERATED_BODY()
        public:
            Button();
            explicit Button(const String &text);
            Vector2f MeasureDesiredSize() override;
            UIElement *HitTest(Vector2f pos) override;
            void SetText(const String &text, bool trigger_event = true);
            String GetText() const;
            EUIFontRole FontRole() const { return _resolved_style._font_role; }
            void SetTexture(Render::Texture *tex);
            Render::Texture *GetTexture() const;

            // ── Style ────────────────────────────────────────────
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }
            UIButtonStyleOverride &GetStyleOverride() { return _style_override; }

        protected:
            const UITransitionStyle *GetVisualTransition() const override { return &_resolved_style._transition; }
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;

        private:
            void RenderImpl(UIRenderer &r) override;
            void PostArrange() override;
            void PostDeserialize() override;
            void RebindContentChildren();
            Ref<UISlot> CreateSlotForChild() override;
        private:
            Text *_text;
            Image *_icon;

            UIStyleId _style_id;
            APROPERTY()
            UIButtonStyleOverride _style_override;
            UIButtonStyle _resolved_style;
        };

        ACLASS()
        class AILU_API Text : public UIElement
        {
            DECLARE_DELEGATE(on_text_change, String);
            GENERATED_BODY()
        public:
            Text();
            explicit Text(String text);
            void SetText(const String &text, bool trigger_event = true);
            const String &GetText() const { return _text; }
            void SetSelectable(bool selectable);
            bool IsSelectable() const { return _is_selectable; }
            void SelectAllText();
            bool HasTextSelection() const { return _select_start != _select_end; }
            void CopySelectedTextToClipboard() const;
            Vector2f MeasureDesiredSize() override;
            Vector2f MeasureDesiredSize(f32 available_width) override;
            // Soft wrapping preserves the original text; disabled by default for existing assets.
            void SetAutoWrap(bool enabled);
            bool IsAutoWrapEnabled() const { return _auto_wrap; }
            bool InspectTextMetrics(Vector2f &size) const
            {
                size = _text_layout_cache._size;
                return !_is_text_layout_dirty;
            }
            void SetWrapWidth(f32 width); // Optional content-width cap; zero follows the supplied layout width.
            f32 WrapWidth() const { return _wrap_width; }
            f32 FontSize() const { return _font_size; }
            void SetFontRole(EUIFontRole role);
            EUIFontRole FontRole() const { return _font_role; }
            void FontSize(f32 size, bool record_dirty_reason = true);

            // ── Style ────────────────────────────────────────────
            UIControlVisualOverride &GetStyleOverride() { return _style_override; }

        protected:
            void ResolveStyle(const UIStyleContext &context) override;
        private:
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            void OnPropertyChanged(const PropertyInfo& prop) override;
            UIControlVisualOverride *GetPropertyVisualOverride() override { return &_style_override; }
            void UpdateTextLayout(bool record_dirty_reason = true);
            void MarkTextLayoutDirty(bool record_dirty_reason = true);
            void PostArrange() override;
            const String &GetLayoutText() const { return _layout_source_offsets.empty() ? _text : _layout_text; }
            u32 LayoutToSourceOffset(u32 offset) const;
            u32 SourceToLayoutOffset(u32 offset, u32 line_start, u32 line_end) const;
            Vector2f GetAlignedTextPosition() const;
            u32 IndexFromMouse(Vector2f mouse_position) const;
            void DrawTextSelection(UIRenderer &r, Vector2f aligned_position);
            void RenderImpl(UIRenderer &r) override;
            void PostDeserialize() override;
        public:
            APROPERTY()
            Color _color = Colors::kWhite;
            APROPERTY()
            EAlignment _horizontal_align = EAlignment::kLeft;
            APROPERTY()
            EAlignment _vertical_align = EAlignment::kCenter;
        private:
            APROPERTY()
            f32 _font_size = 14.0f;
            APROPERTY()
            String _text;
            APROPERTY()
            bool _auto_wrap = false;
            APROPERTY()
            f32 _wrap_width = 0.0f;
            String _layout_text;
            Vector<u32> _layout_source_offsets;
            f32 _available_wrap_width = -1.0f;
            f32 _text_layout_wrap_width = -1.0f;
            Vector2f _text_size;
            Vector4f _text_visual_bounds;
            Render::TextLayoutResult _text_layout_cache;
            EUIFontRole _font_role = EUIFontRole::kBody;
            u64 _text_layout_font_revision = 0u;
            Render::Font *_text_layout_font = nullptr;
            f32 _text_layout_font_size = 0.0f;
            f32 _text_layout_pixel_ratio = 1.0f;
            bool _is_text_layout_dirty = true;
            bool _is_selectable = false;
            bool _is_selecting = false;
            u32 _select_start = 0u;
            u32 _select_end = 0u;
            APROPERTY()
            UIControlVisualOverride _style_override;
            mutable UIControlVisual _resolved_visual;
            UIStyleId _style_id;
        };

        ACLASS()
        class AILU_API Slider : public UIElement
        {
            GENERATED_BODY()
            DECLARE_DELEGATE(on_value_change, f32);
        public:
            Slider();
            explicit Slider(const String &name);
            Slider(f32 min, f32 max, f32 value);
            void Update(f32 dt) override;
            void OnEvent(UIEvent &e) override;
            bool IsThumbHovered() const { return _is_thumb_hovered; }
            UIElement *HitTest(Vector2f pos) final;
            Vector2f MeasureDesiredSize() override;
            f32 GetValue() const { return _value; }
            void SetValue(f32 v, bool trigger_event = true);
            UISliderStyleOverride &GetStyleOverride() { return _style_override; }

            // ── Style ────────────────────────────────────────────
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }

        private:
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            void RenderImpl(UIRenderer &r) override;
        public:
            APROPERTY()
            Vector2f _range = Vector2f(0.0f, 1.0f);

        private:
            Vector4f _bar_rect,_dot_rect;
            Vector2f _last_mouse_position = Vector2f::kZero;
            bool _has_mouse_position = false;
            bool _is_thumb_hovered = false;
            void UpdateThumbHover();
            UIStyleId _style_id;
            UISliderStyleOverride _style_override;
            UISliderStyle _resolved_style;
            APROPERTY()
            f32 _value = 0.0f;
        };

        ACLASS()
        class AILU_API CheckBox : public UIElement
        {
            GENERATED_BODY()
            DECLARE_DELEGATE(on_click, bool);
        public:
            CheckBox();
            Vector2f MeasureDesiredSize() override;
            void SetChecked(bool is_checked, bool notify = true);
            void SetMixed(bool mixed);
            bool IsMixed() const { return _is_mixed; }
            bool IsChecked() const { return _is_checked; }
            void SetSwitchAppearance(bool enabled);
            UICheckBoxStyleOverride &GetStyleOverride() { return _style_override; }

            // ── Style ────────────────────────────────────────────
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }

        private:
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            void RenderImpl(UIRenderer &r) override;
        private:
            UIStyleId _style_id;
            UICheckBoxStyleOverride _style_override;
            UICheckBoxStyle _resolved_style;
            bool _is_mixed = false;
            bool _switch_appearance = false;
            APROPERTY()
            bool _is_checked = false;
        };
        /*
        具有背景的UI元素包装控件，一般具有一个元素
        */
        ACLASS()
        class AILU_API Border : public UIElement
        {
            GENERATED_BODY()
        public:
            Border();
            Vector2f MeasureDesiredSize() override;
            Vector2f MeasureDesiredSize(f32 available_width) override;
            void Thickness(f32 thickness);
            void Thickness(Vector4f ltrb);
            Vector4f Thickness() const { return _thickness; }
            void CornerRadius(f32 radius);
            void CornerRadius(Vector4f radius);
            Vector4f CornerRadius() const { return _corner_radius; }

            // ── Style ────────────────────────────────────────────
            UIControlVisualOverride &GetStyleOverride() { return _style_override; }
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }

        private:
            Ref<UISlot> CreateSlotForChild() override;
            void RenderImpl(UIRenderer &r) final;
            void MeasureAndArrange(f32 dt) override;
            void PostDeserialize() override;
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            void OnPropertyChanged(const PropertyInfo& prop) override;
            UIControlVisualOverride *GetPropertyVisualOverride() override { return &_style_override; }
        public:
            APROPERTY()
            Color _bg_color = Colors::kGray;
            APROPERTY()
            Color _border_color = Colors::kWhite;
        protected:
            APROPERTY()
            Vector4f _thickness = Vector4f::kZero;
            APROPERTY()
            Vector4f _corner_radius = Vector4f::kZero;
        private:
            APROPERTY()
            UIControlVisualOverride _style_override;
            mutable UIControlVisual _resolved_visual;
            UIStyleId _style_id;
        };

        ACLASS()
        class AILU_API InputBlock : public UIElement
        {
            GENERATED_BODY()
            DECLARE_DELEGATE(on_content_changed, String);
            DECLARE_DELEGATE(on_submit, String);
        public:
            InputBlock();
            InputBlock(const String &content);
            void Update(f32 dt) final;
            void SetContent(const String& content, bool trigger_event = true);
            const String &GetContent() const { return _content; }
            // Runtime presentation; text, selection, caret and mouse hit testing share the same origin.
            void SetTextRightAligned(bool enabled)
            {
                if (_text_right_aligned == enabled) return;
                _text_right_aligned = enabled;
                InvalidatePaint();
            }
            bool IsTextRightAligned() const { return _text_right_aligned; }
            void SetPlaceholder(const String &text)
            {
                if (_placeholder == text) return;
                _placeholder = text;
                InvalidatePaint();
            }
            void SelectAllText();
            bool HasTextSelection() const { return _select_start != _select_end; }
            void CopySelectedTextToClipboard() const;
            void PasteFromClipboard();
            void SetCursorToEnd();
            void SetCommitLogEnabled(bool enabled) { _log_committed_edits = enabled; }
            u32 CursorPosition() const { return _cursor_pos; }
            u32 SelectionStart() const { return _select_start; }
            u32 SelectionEnd() const { return _select_end; }
            Vector2f TextRectSize() const { return _text_rect_size; }
            // Local content-space hit test used by native input and acceptance probes.
            u32 IndexFromMouseX(f32 x);
            void SetIntegerMode(bool enabled = true)
            {
                _is_integer_mode = enabled;
                if (enabled)
                    _drag_step = 1.0f;
            }
            void SetDragStep(f32 step) { _drag_step = std::max(step, 0.000001f); }
            Vector2f MeasureDesiredSize() override;
            bool IsEditing() const { return _is_editing; }
            bool IsDragAdjusting() const { return _is_drag_adjusting; }
            UIInputStyleOverride &GetStyleOverride() { return _style_override; }

            // ── Style ────────────────────────────────────────────
            void SetStyleId(const UIStyleId &id);
            const UIStyleId &GetStyleId() const { return _style_id; }

        private:
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            void OnPropertyChanged(const PropertyInfo& prop) override;
            void RenderImpl(UIRenderer &r) final;
            void FillCursorOffsetTable();
            void InsertText(const String &text);
            void ClearSelection(){_select_start = _select_end = _cursor_pos;}
            void KeepCursorVisible();
            f32 TextOffsetX(f32 text_width) const;
            void CommitEdit(bool is_finish_edit = true);
        private:
            inline static f32 kCursorXOffset = 4.0f;
            inline static f32 kCursorWidth = 2.0f;
            inline static constexpr f32 kCaretHoldDuration = 0.65f;
            APROPERTY()
            String _content;
            String _placeholder;
            u32 _cursor_pos = 0u;  // 光标位置
            bool _is_selecting;    // 是否正在选中
            u32 _select_start = 0u;// 选区开始
            u32 _select_end = 0u;  // 选区结束
            bool _cursor_visible = true;// 当前是否绘制光标
            bool _is_drag_adjusting = false;// 是否正在拖动调整纯数值文本
            bool _is_drag_candidate = false;// 数值框按下后，等待判断是否开始拖动调整
            f64 _drag_start_value = 0.0;   // 纯数值文本开始拖动时的数值
            f32 _drag_start_x = 0.0f;
            f32 _drag_step = 0.01f;
            bool _is_integer_mode = false;
            bool _is_numeric = false;        // 当前文本是否为纯数值
            bool _text_right_aligned = false;
            bool _log_committed_edits = true;
            f32 _cursor_timer = 0.0f;   // 闪烁计时
            f32 _cursor_hold_timer = 0.0f;
            f32 _blink_interval = 0.5f; // 闪烁周期
            Vector<f32> _cursor_offsets;
            Vector2f _text_rect_size;
            f32 _cursor_pixel_ratio = 1.0f;
            bool _is_editing = false;
            bool _is_need_recalc_offset_table = true;
            UIStyleId _style_id;
            UIInputStyleOverride _style_override;
            UIInputStyle _resolved_style;
        };

        ACLASS()
        class AILU_API Image : public UIElement
        {
            GENERATED_BODY()
        public:
            Image();
            explicit Image(Render::Texture *texture);
            Vector2f MeasureDesiredSize() override;
            void SetTexture(Render::Texture* tex);
            Render::Texture *GetTexture() const { return _texture; }
            bool HasTexturePin() const { return static_cast<bool>(_texture_pin); }
            void PostDeserialize() override;

            // ── Style ────────────────────────────────────────────
            UIControlVisualOverride &GetStyleOverride() { return _style_override; }

        private:
            void RenderImpl(UIRenderer &r) override;
            void ResolveStyle(const UIStyleContext &context) override;
            const UIControlVisual *GetVisual(EUIVisualState state) const override;
            void OnPropertyChanged(const PropertyInfo &prop) override;
            UIControlVisualOverride *GetPropertyVisualOverride() override { return &_style_override; }
        public:
            APROPERTY()
            Color _tint_color = Colors::kWhite;
            Render::Texture *_texture = nullptr;
            Vector2f _tex_size = Vector2f::kZero;
            Vector4f _uv_rect = {0.0f, 0.0f, 1.0f, 1.0f};
            APROPERTY()
            String _texture_guid;
        private:
            // Explicitly assigned version, retained through UI paint; replaced by SetTexture/PostDeserialize.
            Ref<Render::Texture> _texture_snapshot;
            AssetResidencyPin _texture_pin;
            UIControlVisualOverride _style_override;
            mutable UIControlVisual _resolved_visual;
        };

        AENUM()
        enum class EProgressDirection : u8
        {
            kLeftToRight,
            kRightToLeft,
            kBottomToTop,
            kTopToBottom,
        };

        // Minimal retained-mode value bar. It paints a background and a normalized fill quad,
        // so a value change invalidates paint only and never rebuilds the element tree.
        ACLASS()
        class AILU_API ProgressBar : public UIElement
        {
            GENERATED_BODY()
        public:
            ProgressBar();
            void SetValue(f32 value);
            f32 GetValue() const { return _value; }
            void SetDirection(EProgressDirection direction);
            EProgressDirection Direction() const { return _direction; }
            void SetFillBrush(const UIBrush &brush);
            void SetBackgroundBrush(const UIBrush &brush);
            const UIBrush &FillBrush() const { return _fill; }
            const UIBrush &BackgroundBrush() const { return _background; }
            Vector2f MeasureDesiredSize() override;

        private:
            void RenderImpl(UIRenderer &r) override;
            void PostDeserialize() override;
            void OnPropertyChanged(const PropertyInfo &prop) override;
            void ResolveBrushTexture(UIBrush &brush, Ref<Render::Texture2D> &texture_ref) const;
            Vector4f ResolveFillRect() const;

        public:
            APROPERTY()
            f32 _value = 1.0f;
            APROPERTY()
            EProgressDirection _direction = EProgressDirection::kLeftToRight;
            APROPERTY()
            UIBrush _background;
            APROPERTY()
            UIBrush _fill;
            APROPERTY()
            Vector4f _corner_radius = Vector4f::kZero;
        private:
            // Serialized brush GUIDs resolve through ResourceMgr; keep the runtime textures pinned
            // for the element's lifetime so the raw pointer inside UIBrush cannot dangle.
            Ref<Render::Texture2D> _background_texture;
            Ref<Render::Texture2D> _fill_texture;
        };
    }// namespace UI
}// namespace Ailu

#endif//__UI_BASIC_H__
