//
// Created by 22292 on 2024/10/28.
//

#ifndef AILU_UIFRAMEWORK_H
#define AILU_UIFRAMEWORK_H

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "InteractionZone.h"
#include "UI/Animation/UIAnimationSystem.h"
#include <span>

namespace Ailu
{
    class Window;
    namespace Render { struct Font; class FontRasterCache; }
    namespace UI
    {
        class Widget;
        class UILayer;
        class UIRenderer;
        class UIElement;
        class UITheme;
        class Tooltip;
        class FontAtlasCache;
        enum class EUIFontRole : u32;
        // Runtime opt-in. Modal popups retain their immediate lifecycle.
        struct UIPopupTransition
        {
            f32 _enter_duration = 0.0f;
            f32 _exit_duration = 0.0f;
            f32 _enter_offset = 6.0f;
            f32 _exit_offset = 4.0f;
            EUIEase _ease = EUIEase::kOutCubic;
        };
        class AILU_API UIManager
        {
        private:
            // Declared before widget owners so destruction hooks can still cancel their instances.
            UIAnimationSystem _animations;
        public:
            static void Init();
            static void Shutdown();
            static UIManager *Get();

        public:
            UIManager();
            ~UIManager();
            void Update(f32 dt);
            UIAnimationSystem &Animations() { return _animations; }
            void RegisterWidget(Ref<Widget> w);
            void UnRegisterWidget(Widget *w);
            void BringToFront(Widget *w);
            void BringToFrontSilently(Widget *w);
            void SendToBack(Widget *w);
            void EnsurePopupWidgetsOnTop();
            // 新增：设置 / 清除 / 获取 当前焦点元素
            void SetFocus(UIElement *element);
            void ClearFocus(UIElement *element = nullptr);
            UIElement *GetFocusedElement() const { return _focus_target; }
            bool IsFocusVisible() const { return _is_focus_visible; }
            void SetFocusVisible(bool visible);
            void SetDebugHighlightTarget(UIElement *element) { _debug_highlight_target = element; }
            UIElement *GetDebugHighlightTarget() const { return _debug_highlight_target; }
            void SetDebugReflectorVisible(bool visible) { _is_debug_reflector_visible = visible; }
            bool IsDebugReflectorVisible() const { return _is_debug_reflector_visible; }
            void SetDebugPaintDirtyVisible(bool visible) { _is_debug_paint_dirty_visible = visible; }
            bool IsDebugPaintDirtyVisible() const
            {
                return _is_debug_reflector_visible && _is_debug_paint_dirty_visible;
            }
            //弹出一个popup widget,位置基于当前窗口左上角，root则会被添加到popup widget的root(canvas)进行显示
            void ShowPopupAt(f32 x, f32 y, Ref<UIElement> root, std::function<void()> on_close = nullptr,
                             Window *win = nullptr, bool is_modal = false, bool render_backdrop = true,
                             u64 popup_group_id = 0u, const UIPopupTransition &transition = {});
            u64 CreatePopupGroup() { return _next_popup_group_id++; }
            void HidePopup();
            void HidePopupGroup(u64 popup_group_id);
            // Synchronous teardown, including on_close; null closes every popup. Reopening is blocked during teardown.
            void ClosePopups(Window *window = nullptr);
            Ref<Widget> OnWidgetDestroying(Widget *widget);
            Widget *GetPopupWidget() const;
            Widget *GetModalPopupWidget() const;
            [[nodiscard]] size_t PopupCount() const { return _popup_stack.size(); }
            [[nodiscard]] size_t RegisteredWidgetCount() const { return _widgets.size(); }
            u64 GetPopupGroupId(const Widget *widget) const;
            bool IsPointInsidePopupGroup(u64 popup_group_id, Vector2f position) const;
            bool IsPopupModal(const Widget *widget) const;
            bool IsPopupAboveModal(const Widget *widget) const;
            bool ShouldRenderPopupBackdrop(const Widget *widget) const;
            UITheme *GetTheme() const { return _theme; }
            void SetTheme(UITheme *theme);
            void SetDefaultFont(Ref<Render::Font> font);
            void SetFonts(Ref<Render::Font> body, Ref<Render::Font> emphasis, Ref<Render::Font> monospace);
            Render::Font *GetFont(EUIFontRole role) const;
            u64 FontRevision() const { return _font_revision; }
            Render::Font *GetDefaultFont() const { return _default_font.get(); }
            Render::FontRasterCache &RasterFonts() const { return *_font_raster_cache; }
            FontAtlasCache &FontAtlases() const { return *_font_atlas_cache; }
            void Destroy(Ref<UIElement> element);
            void OnElementDestroying(UIElement *element);
            [[nodiscard]] std::span<const InteractionZone> GetInteractionZones() const noexcept { return _interaction_zones; };
            ZoneHandle RegisterInteractionZone(Vector4f rect, Widget *owner = nullptr);
            void UnRegisterInteractionZone(ZoneHandle handle);
            void UpdateInteractionZone(ZoneHandle handle, Vector4f rect);
            void ClearMouseCapture() { _capture_target = nullptr; }
            void OnWindowLostFocus(Window *window);
        public:
            UIElement *_capture_target = nullptr;//记录按下时的目标,全局共享，element销毁时检查这个值
            UIElement *_focus_target = nullptr;  //记录按下时的目标,全局共享，element销毁时检查这个值
            UIElement *_hover_target = nullptr;
            UIElement *_debug_highlight_target = nullptr;
            bool _is_debug_reflector_visible = false;
            bool _is_debug_paint_dirty_visible = false;
            Widget *_pre_hover_widget = nullptr; //记录上一帧鼠标停留的控件,全局共享，widget销毁时检查这个值
            //sort order大的在后面
            Vector<Ref<Widget>> _widgets;

        private:
            bool _is_focus_visible = false;
            void ApplyFocusChange(UIElement *old_f, UIElement *new_f);
            bool IsElementInWidget(UIElement *element, Widget *widget) const;
            void CleanupWidgetState(Widget *widget);
            void RequestPopupClose(u64 popup_id);
            void FinalizePopupClose(u64 popup_id);
            void FinalizeCompletedPopupExits();
            void DeactivatePopup(const Ref<Widget> &widget, bool notify_focus_lost = true);

        private:
            UILayer *_ui_layer;
            UIRenderer *_renderer;
            UITheme *_theme = nullptr;
            Scope<Render::FontRasterCache> _font_raster_cache;
            Scope<FontAtlasCache> _font_atlas_cache;
            Scope<Tooltip> _tooltip;
            Ref<Render::Font> _default_font;
            Ref<Render::Font> _emphasis_font;
            Ref<Render::Font> _monospace_font;
            u64 _font_revision = 0u;
            struct PopupEntry
            {
                Ref<Widget> _widget;
                Weak<UIElement> _content;
                UIElement *_previous_focus = nullptr;
                std::function<void()> _on_close;
                bool _is_modal = false;
                bool _render_backdrop = true;
                u64 _group_id = 0u;
                enum class State : u8 { kOpening, kOpen, kClosing };
                State _state = State::kOpen;
                u64 _id = 0u;
                UIPopupTransition _transition;
                UIAnimationHandle _offset_animation;
                UIAnimationHandle _opacity_animation;
            };
            Vector<PopupEntry> _popup_stack;
            Vector<Ref<Widget>> _pending_popup_destroy;
            Vector<Ref<UIElement>> _pending_destroy;
            u64 _next_popup_group_id = 1u;
            u64 _next_popup_id = 1u;
            bool _is_shutting_down = false;
            bool _is_force_closing_popups = false;

            Vector<InteractionZone> _interaction_zones;
            Vector<u32> _free_indices;

        };
    }// namespace UI

}// namespace Ailu

#endif//AILU_UIFRAMEWORK_H
