//
// Created by 22292 on 2024/10/28.
//
#include <algorithm>
#include "Framework/Common/ThreadName.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "UI/UIRenderer.h"
#include "UI/UILayer.h"
#include "UI/GameUI.h"
#include "UI/Widget.h"
#include "UI/Container.h"
#include "UI/Basic.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/Allocator.hpp"
#include "Render/FontRasterCache.h"
#include "Render/Texture.h"
#include "UI/FontAtlasCache.h"
#include "UI/Tooltip.h"
#include <cmath>

namespace Ailu::UI
{
    namespace
    {
        void ApplyModalSurfaceTheme(UIElement &content, const UITheme *theme)
        {
            if (auto *border = content.As<Border>())
            {
                // Blur belongs to the separate backdrop; the dialog must remain an opaque themed surface.
                UIBrush surface;
                surface._type = EUIBrushType::kColor;
                surface._tint = Color(0.12f, 0.12f, 0.14f, 1.0f);
                if (theme != nullptr)
                {
                    if (const auto *style = theme->FindBorderStyle("Popup"))
                        surface._tint = style->_visual._background._tint;
                }
                surface._tint.a = 1.0f;
                border->GetStyleOverride().SetBackground(surface);
                border->InvalidateStyle(EStyleInvalidation::kPaintOnly);
            }
        }
    }
    static UIManager* g_pUIManager = nullptr;
    //----------------------------------------------------------------------------------------UIManager-----------------------------------------------------------------------------
    void UIManager::Init()
    {
        g_pUIManager = AL_NEW_TAG(EMemoryTag::kUi, UIManager);
    }
    void UIManager::Shutdown()
    {
        g_pUIManager->_is_shutting_down = true;
        g_pUIManager->ClosePopups();
        g_pUIManager->_animations.Shutdown();
        UIRenderer::Shutdown();
        AL_DELETE(g_pUIManager);
        g_pUIManager = nullptr;
    }
    UIManager *UIManager::Get()
    {
        return g_pUIManager;
    }

    UIManager::UIManager()
    {
        _font_raster_cache = MakeScope<Render::FontRasterCache>();
        _font_atlas_cache = MakeScope<FontAtlasCache>();
        UIRenderer::Init();
        _ui_layer = AL_NEW_TAG(EMemoryTag::kUi, UILayer);
        Application::Get().PushLayer(_ui_layer);
        _renderer = UIRenderer::Get();
        _capture_target = nullptr;
        _debug_highlight_target = nullptr;
        _tooltip = MakeScope<Tooltip>(*this);
    }
    UIManager::~UIManager()
    {
        _is_shutting_down = true;
        _tooltip.reset();
        ClosePopups();
        _animations.Shutdown();
        Vector<Ref<Widget>> widgets;
        widgets.swap(_widgets);
        for (auto& it : widgets)
        {
            it->Destory();
        }
        _pending_popup_destroy.clear();
        _pending_destroy.clear();
        _popup_stack.clear();
    }

    void UIManager::Update(f32 dt)
    {
        // Detach, root replacement or explicit cancellation may suppress the animation's completion callback.
        Vector<u64> abandoned_popups;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
        {
            const auto &entry = *it;
            const auto content = entry._content.lock();
            if (!content || !entry._widget || !entry._widget->Root() || content->GetOwningWidget() != entry._widget.get() ||
                (entry._state != PopupEntry::State::kOpen &&
                 !_animations.IsPlaying(entry._offset_animation) && !_animations.IsPlaying(entry._opacity_animation)))
                abandoned_popups.push_back(entry._id);
        }
        for (u64 popup_id : abandoned_popups)
        {
            auto it = std::find_if(_popup_stack.begin(), _popup_stack.end(),
                                   [popup_id](const PopupEntry &entry) { return entry._id == popup_id; });
            if (it == _popup_stack.end()) continue;
            // A cancelled opening also closes: an orphaned/detached visual must not retain a live popup entry.
            FinalizePopupClose(popup_id);
        }
        if (_font_atlas_cache->Tick())
            for (const auto &widget : _widgets)
                if (widget) widget->InvalidatePaint(EUIInvalidationReason::kPaint);
        Vector<Ref<Widget>> pending_popups;
        pending_popups.swap(_pending_popup_destroy);
        for (auto &widget: pending_popups)
        {
            if (widget)
                widget->Destory();
            widget.reset();
        }
        // 处理待销毁的元素
        Vector<Ref<UIElement>> pending_elements;
        pending_elements.swap(_pending_destroy);
        for (auto &e: pending_elements)
        {
            e.reset();
        }
        // Registry changes happen after every traversal above and before UIRenderer::Prepare takes its Widget snapshot.
        if (_tooltip) _tooltip->Update(_hover_target, dt);
    }

    void UIManager::RegisterWidget(Ref<Widget> w)
    {
        if (w == nullptr)
            return;
        if (auto it = std::find_if(_widgets.begin(), _widgets.end(), [&](Ref<Widget> e) -> bool
                                   { return e.get() == w.get(); });
            it != _widgets.end())
            return;
        if (w->Root() != nullptr)
            w->Root()->SetOwningWidgetRecursive(w.get());
        _widgets.push_back(w);
    }

    void UIManager::UnRegisterWidget(Widget *w)
    {
        auto popup = std::find_if(_popup_stack.begin(), _popup_stack.end(),
                                  [w](const PopupEntry &entry) { return entry._widget.get() == w; });
        if (popup != _popup_stack.end())
        {
            FinalizePopupClose(popup->_id);
            return;
        }
        // Releasing animation callback captures can recursively unregister the manager's last Widget owner.
        Ref<Widget> retained_widget;
        for (const auto &widget : _widgets)
            if (widget.get() == w)
            {
                retained_widget = widget;
                break;
            }
        _animations.CancelWidget(w);
        if (w != nullptr && w->Root() != nullptr)
            w->Root()->SetOwningWidgetRecursive(nullptr);
        CleanupWidgetState(w);
        std::erase_if(_widgets, [&](Ref<Widget> e) -> bool
                      { return e.get() == w; });
    }

    void UIManager::BringToFront(Widget *w)
    {
        auto it = std::find_if(_widgets.begin(), _widgets.end(), [&](Ref<Widget> e) -> bool
                               { return e.get() == w; });
        if (it == _widgets.end())
            return;
        Ref<Widget> current = *it;
        if (_widgets.size() > 1 && _widgets.back().get() != w)
            _widgets.back()->_on_lost_focus_delegate.Invoke();
        if (it == _widgets.end() - 1)
        {
            w->_on_get_focus_delegate.Invoke();
            return;//already in front
        }
        if (it != _widgets.end())
        {
            _widgets.erase(it);
            _widgets.push_back(current);// 移到最前
        }
        // 重新计算z
        for (u64 i = 0; i < _widgets.size(); i++)
        {
            _widgets[i]->_sort_order = (u32)i;
        }
        w->_on_get_focus_delegate.Invoke();
        //LOG_INFO("{}: BringToFront", GetThreadName());
    }

    void UIManager::BringToFrontSilently(Widget *w)
    {
        auto it = std::find_if(_widgets.begin(), _widgets.end(), [&](const Ref<Widget> &e) -> bool
                               { return e.get() == w; });
        if (it == _widgets.end())
            return;
        if (it != _widgets.end() - 1)
        {
            Ref<Widget> current = *it;
            _widgets.erase(it);
            _widgets.push_back(current);
        }
        // RegisterWidget appends new Widgets before they have a stacking index, including an already-frontmost tooltip.
        for (u64 i = 0; i < _widgets.size(); i++)
            _widgets[i]->_sort_order = (u32) i;
    }

    void UIManager::SendToBack(Widget *w)
    {
        auto it = std::find_if(_widgets.begin(), _widgets.end(), [&](const Ref<Widget> &e) -> bool
                               { return e.get() == w; });
        if (it == _widgets.end() || it == _widgets.begin())
            return;
        Ref<Widget> current = *it;
        _widgets.erase(it);
        _widgets.insert(_widgets.begin(), current);
        for (u64 i = 0; i < _widgets.size(); i++)
            _widgets[i]->_sort_order = (u32) i;
    }

    void UIManager::EnsurePopupWidgetsOnTop()
    {
        if (_popup_stack.empty())
            return;
        for (const auto &popup: _popup_stack)
        {
            if (!popup._widget)
                continue;
            auto it = std::find_if(_widgets.begin(), _widgets.end(), [&](const Ref<Widget> &e) -> bool
                                   { return e.get() == popup._widget.get(); });
            if (it == _widgets.end() || it == _widgets.end() - 1)
                continue;
            Ref<Widget> current = *it;
            _widgets.erase(it);
            _widgets.push_back(current);
        }
        for (u64 i = 0; i < _widgets.size(); i++)
            _widgets[i]->_sort_order = (u32) i;
    }

    void UIManager::SetFocusVisible(bool visible)
    {
        if (_is_focus_visible == visible)
            return;
        _is_focus_visible = visible;
        if (_focus_target)
            _focus_target->InvalidatePaint();
    }

    void UIManager::SetFocus(UIElement *element)
    {
        if (_focus_target == element)
            return;
        UIElement *old = _focus_target;
        _focus_target = element;
        ApplyFocusChange(old, element);
        //LOG_INFO("UIManager::SetFocus: foucs on {}", element ? element->Name() : "null");
    }

    void UIManager::ClearFocus(UIElement *element)
    {
        if (element && _focus_target != element)
            return;// 只清除当前焦点
        if (_focus_target == nullptr)
            return;
        UIElement *old = _focus_target;
        _focus_target = nullptr;
        ApplyFocusChange(old, nullptr);
    }
    void UIManager::ShowPopupAt(f32 x, f32 y, Ref<UIElement> root, std::function<void()> on_close, Window *win,
                                bool is_modal, bool render_backdrop, u64 popup_group_id, const UIPopupTransition &transition)
    {
        if (!root || _is_shutting_down || _is_force_closing_popups || _next_popup_id == 0u)
            return;

        Window *target_window = win ? win : &Application::Get().GetWindow();
        auto popup_widget = MakeRef<Widget>();
        popup_widget->Name(std::format("PopupWidget_{}", _popup_stack.size()));
        popup_widget->SetPopup(true);
        const auto &root_slot = root->GetSlot();
        const auto *root_canvas_slot = dynamic_cast<const CanvasSlot *>(root_slot.get());
        const Vector2f popup_size = root_canvas_slot != nullptr && root_canvas_slot->_size_to_content ?
                                        root->MeasureDesiredSize() : root_slot->_size;

        auto popup_root = MakeRef<Canvas>();
        popup_root->Name(std::format("{}Root", popup_widget->Name()));
        const bool root_has_default_frame = root->As<Border>() != nullptr || root->As<ListView>() != nullptr;
        if (!is_modal && !root_has_default_frame)
        {
            auto popup_frame = MakeRef<Border>();
            popup_frame->Name(std::format("{}Frame", popup_widget->Name()));
            auto &frame_slot = popup_root->AddChild(popup_frame)->GetSlotAs<CanvasSlot>();
            frame_slot.Position(Vector2f::kZero).Size(popup_size);

            UIBrush transparent_brush;
            transparent_brush._type = EUIBrushType::kColor;
            transparent_brush._tint = Colors::kTransparent;
            auto &frame_style = popup_frame->GetStyleOverride();
            frame_style.SetBackground(transparent_brush);
            popup_frame->SetStyleId("Popup");
            if (_theme == nullptr || _theme->FindBorderStyle("Popup") == nullptr)
            {
                frame_style.SetBorderColor(Color(0.28f, 0.31f, 0.35f, 1.0f));
                frame_style.SetBorderWidth(1.0f);
                frame_style.SetCornerRadius(10.0f);
            }

            popup_frame->AddChild(root);
            root->GetSlotAs<LinearSlot>().Margin(Padding(0.0f)).SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        }
        else
        {
            popup_root->AddChild(root);
            auto &canvas_slot = root->GetSlotAs<CanvasSlot>();
            canvas_slot.Position(Vector2f::kZero).Size(popup_size);
        }

        const Vector2f window_size = {(f32) target_window->GetWidth(), (f32) target_window->GetHeight()};
        constexpr f32 kScreenPadding = 4.0f;
        Vector2f popup_pos{x, y};
        if (popup_pos.x + popup_size.x + kScreenPadding > window_size.x)
            popup_pos.x = x - popup_size.x;
        if (popup_pos.y + popup_size.y + kScreenPadding > window_size.y)
            popup_pos.y = y - popup_size.y;
        popup_pos.x = std::clamp(popup_pos.x, kScreenPadding, std::max(kScreenPadding, window_size.x - popup_size.x - kScreenPadding));
        popup_pos.y = std::clamp(popup_pos.y, kScreenPadding, std::max(kScreenPadding, window_size.y - popup_size.y - kScreenPadding));

        if (is_modal)
            ApplyModalSurfaceTheme(*root, _theme);

        popup_widget->SetParent(target_window);
            popup_widget->BindOutput(Render::RenderTexture::WindowBackBuffer(target_window));
        popup_widget->SetPosition(popup_pos);
        popup_widget->SetSize(popup_size);
        popup_widget->AddToWidget(popup_root);
        popup_widget->_visibility = EVisibility::kVisible;
        RegisterWidget(popup_widget);
        PopupEntry entry;
        entry._widget = popup_widget;
        entry._content = root;
        entry._previous_focus = _focus_target;
        entry._on_close = std::move(on_close);
        entry._is_modal = is_modal;
        entry._render_backdrop = render_backdrop;
        entry._group_id = popup_group_id;
        entry._id = _next_popup_id++;
        entry._transition = is_modal ? UIPopupTransition{} : transition;
        auto &config = entry._transition;
        if (!std::isfinite(config._enter_duration) || config._enter_duration < 0.0f) config._enter_duration = 0.0f;
        if (!std::isfinite(config._exit_duration) || config._exit_duration < 0.0f) config._exit_duration = 0.0f;
        if (!std::isfinite(config._enter_offset)) config._enter_offset = 0.0f;
        if (!std::isfinite(config._exit_offset)) config._exit_offset = 0.0f;
        if (config._enter_duration > 0.0f)
        {
            entry._state = PopupEntry::State::kOpening;
            // Set the starting pose before the first Prepare; the manager-created Canvas owns these channels.
            _animations.To(popup_root.get(), EUIAnimProperty::kTranslationOffset, Vector2f(0.0f, config._enter_offset), 0.0f);
            _animations.To(popup_root.get(), EUIAnimProperty::kOpacityMultiplier, 0.0f, 0.0f);
            entry._offset_animation = _animations.To(popup_root.get(), EUIAnimProperty::kTranslationOffset,
                                                      Vector2f::kZero, config._enter_duration, config._ease);
            entry._opacity_animation = _animations.To(popup_root.get(), EUIAnimProperty::kOpacityMultiplier,
                                                       1.0f, config._enter_duration, config._ease, [this, popup_id = entry._id]
            {
                for (auto &popup : _popup_stack)
                    if (popup._id == popup_id && popup._state == PopupEntry::State::kOpening)
                        popup._state = PopupEntry::State::kOpen;
            });
        }
        _popup_stack.push_back(std::move(entry));
        BringToFront(popup_widget.get());
    }
    void UIManager::HidePopup()
    {
        if (_popup_stack.empty())
            return;
        RequestPopupClose(_popup_stack.back()._id);
    }

    void UIManager::RequestPopupClose(u64 popup_id)
    {
        auto it = std::find_if(_popup_stack.begin(), _popup_stack.end(),
                               [popup_id](const PopupEntry &entry) { return entry._id == popup_id; });
        if (it == _popup_stack.end() || it->_state == PopupEntry::State::kClosing) return;
        if (!it->_widget || !it->_widget->Root() || it->_transition._exit_duration <= 0.0f)
        {
            FinalizePopupClose(popup_id);
            return;
        }
        it->_state = PopupEntry::State::kClosing;
        // Retain the entry and its z-order while painting the exit, but retire input immediately.
        const auto widget = it->_widget;
        const auto config = it->_transition;
        DeactivatePopup(widget);
        if (!widget->Root() || std::none_of(_popup_stack.begin(), _popup_stack.end(),
            [popup_id](const PopupEntry &entry) { return entry._id == popup_id; })) return;
        const auto offset = _animations.To(widget->Root(), EUIAnimProperty::kTranslationOffset,
                                           Vector2f(0.0f, config._exit_offset), config._exit_duration, config._ease);
        const auto opacity = _animations.To(widget->Root(), EUIAnimProperty::kOpacityMultiplier,
                                            0.0f, config._exit_duration, config._ease, [this, popup_id]
        {
            if (std::any_of(_popup_stack.begin(), _popup_stack.end(),
                [popup_id](const PopupEntry &entry) { return entry._id == popup_id && entry._state == PopupEntry::State::kClosing; }))
                FinalizeCompletedPopupExits();
        });
        // Never retain a vector iterator across cancellation: callback captures can release other popups.
        for (auto &entry : _popup_stack)
            if (entry._id == popup_id)
            {
                entry._offset_animation = offset;
                entry._opacity_animation = opacity;
                break;
            }
    }

    void UIManager::DeactivatePopup(const Ref<Widget> &widget, bool notify_focus_lost)
    {
        widget->_is_receive_event = false;
        Vector<Ref<UIElement>> elements;
        auto collect = [&](auto &&self, const Ref<UIElement> &element) -> void
        {
            if (!element) return;
            elements.push_back(element);
            for (const auto &child : element->GetChildren()) self(self, child);
        };
        collect(collect, widget->_root);
        CleanupWidgetState(widget.get());
        for (const auto &element : elements)
        {
            element->SetHovered(false);
            element->SetPressed(false);
            if (notify_focus_lost) element->SetFocusedInternal(false);
            else element->SetFocused(false); // Legacy immediate close never dispatched a FocusLost delegate.
        }
        _animations.CancelWidget(widget.get());
    }

    void UIManager::FinalizePopupClose(u64 popup_id)
    {
        const auto it = std::find_if(_popup_stack.begin(), _popup_stack.end(),
                                     [popup_id](const PopupEntry &entry) { return entry._id == popup_id; });
        if (it == _popup_stack.end()) return;
        PopupEntry entry = std::move(*it);
        _popup_stack.erase(it); // Retire identity before any cancellation, ownership release or user callback.
        if (entry._widget)
        {
            DeactivatePopup(entry._widget, entry._transition._enter_duration > 0.0f || entry._transition._exit_duration > 0.0f);
            entry._widget->_visibility = EVisibility::kHide;
            UnRegisterWidget(entry._widget.get());
            _pending_popup_destroy.push_back(entry._widget);
        }
        if (entry._previous_focus != nullptr && _focus_target == nullptr && !_is_shutting_down &&
            !_is_force_closing_popups && entry._previous_focus->GetOwningWidget() != nullptr &&
            entry._previous_focus->IsVisible() && entry._previous_focus->IsInteractiveEnabled() &&
            entry._previous_focus->IsStateVisible())
        {
            SetFocus(entry._previous_focus);
        }
        if (entry._on_close)
            entry._on_close();
    }

    void UIManager::FinalizeCompletedPopupExits()
    {
        // All animation evaluation precedes callbacks. Snapshot ready exits in z-order rather than slot/reuse order.
        Vector<u64> popup_ids;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
            if (it->_state == PopupEntry::State::kClosing && !_animations.IsPlaying(it->_offset_animation) &&
                !_animations.IsPlaying(it->_opacity_animation)) popup_ids.push_back(it->_id);
        for (u64 popup_id : popup_ids) FinalizePopupClose(popup_id);
    }
    void UIManager::HidePopupGroup(u64 popup_group_id)
    {
        if (popup_group_id == 0u)
            return;

        Vector<u64> popup_ids;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
            if (it->_group_id == popup_group_id) popup_ids.push_back(it->_id);
        for (u64 popup_id : popup_ids) RequestPopupClose(popup_id);
    }

    void UIManager::ClosePopups(Window *window)
    {
        const bool was_closing = _is_force_closing_popups;
        _is_force_closing_popups = true;
        struct CloseGuard
        {
            bool &_flag;
            bool _previous;
            ~CloseGuard() { _flag = _previous; }
        } guard{_is_force_closing_popups, was_closing};
        Vector<u64> popup_ids;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
            if (!window || (it->_widget && it->_widget->Parent() == window)) popup_ids.push_back(it->_id);
        for (u64 popup_id : popup_ids) FinalizePopupClose(popup_id);
        // Forced teardown cannot leave widget roots/resources awaiting a future UI frame.
        Vector<Ref<Widget>> pending;
        pending.swap(_pending_popup_destroy);
        for (auto &widget : pending)
            if (widget) widget->Destory();
    }

    Ref<Widget> UIManager::OnWidgetDestroying(Widget *widget)
    {
        const auto it = std::find_if(_popup_stack.begin(), _popup_stack.end(),
                                     [widget](const PopupEntry &entry) { return entry._widget.get() == widget; });
        if (it == _popup_stack.end()) return {};
        const auto retained_widget = it->_widget;
        FinalizePopupClose(it->_id);
        return retained_widget;
    }
    Widget *UIManager::GetPopupWidget() const
    {
        if (_popup_stack.empty())
            return nullptr;
        return _popup_stack.back()._widget.get();
    }
    Widget *UIManager::GetModalPopupWidget() const
    {
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
        {
            if (it->_is_modal)
                return it->_widget.get();
        }
        return nullptr;
    }
    u64 UIManager::GetPopupGroupId(const Widget *widget) const
    {
        if (widget == nullptr)
            return 0u;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
        {
            if (it->_widget.get() == widget)
                return it->_group_id;
        }
        return 0u;
    }
    bool UIManager::IsPointInsidePopupGroup(u64 popup_group_id, Vector2f position) const
    {
        if (popup_group_id == 0u)
            return false;
        for (const auto &entry: _popup_stack)
        {
            if (entry._state != PopupEntry::State::kClosing && entry._group_id == popup_group_id &&
                entry._widget != nullptr && entry._widget->IsHover(position))
                return true;
        }
        return false;
    }
    bool UIManager::IsPopupModal(const Widget *widget) const
    {
        if (widget == nullptr)
            return false;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
        {
            if (it->_widget.get() == widget)
                return it->_is_modal;
        }
        return false;
    }
    bool UIManager::IsPopupAboveModal(const Widget *widget) const
    {
        if (widget == nullptr)
            return false;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
        {
            if (it->_widget.get() == widget)
                return true;
            if (it->_is_modal)
                return false;
        }
        return false;
    }
    bool UIManager::ShouldRenderPopupBackdrop(const Widget *widget) const
    {
        if (widget == nullptr)
            return false;
        for (auto it = _popup_stack.rbegin(); it != _popup_stack.rend(); ++it)
        {
            if (it->_widget.get() == widget)
                return it->_render_backdrop;
        }
        // Render-only passive overlays are absent from the input popup stack and have no backdrop.
        return false;
    }
    void UIManager::SetTheme(UITheme *theme)
    {
        _theme = theme;
        for (const auto &entry : _popup_stack)
        {
            if (entry._is_modal)
            {
                if (const auto content = entry._content.lock())
                    ApplyModalSurfaceTheme(*content, _theme);
            }
        }
    }
    void UIManager::SetDefaultFont(Ref<Render::Font> font)
    {
        SetFonts(std::move(font), _emphasis_font, _monospace_font);
    }
    Render::Font *UIManager::GetFont(EUIFontRole role) const
    {
        if (role == EUIFontRole::kEmphasis && _emphasis_font) return _emphasis_font.get();
        if (role == EUIFontRole::kMonospace && _monospace_font) return _monospace_font.get();
        return _default_font.get();
    }
    void UIManager::SetFonts(Ref<Render::Font> body, Ref<Render::Font> emphasis, Ref<Render::Font> monospace)
    {
        if (_default_font == body && _emphasis_font == emphasis && _monospace_font == monospace) return;
        _default_font = std::move(body);
        _emphasis_font = std::move(emphasis);
        _monospace_font = std::move(monospace);
        ++_font_revision;
        auto invalidate = [](auto &&self, UIElement *element) -> void
        {
            element->InvalidateStyle(EStyleInvalidation::kLayoutAndPaint);
            for (const auto &child : element->GetChildren()) self(self, child.get());
        };
        for (const auto &widget : _widgets)
            if (widget && widget->Root()) invalidate(invalidate, widget->Root());
    }
    void UIManager::Destroy(Ref<UIElement> element)
    {
        if (element && !_is_shutting_down)
        {
            _pending_destroy.push_back(element);
        }
    }
    void UIManager::OnElementDestroying(UIElement *element)
    {
        if (_tooltip) _tooltip->OnElementDestroying(element);
        _animations.CancelAll(element);
        if (_capture_target == element)
            _capture_target = nullptr;
        if (_focus_target == element)
            _focus_target = nullptr;
        if (_hover_target == element)
            _hover_target = nullptr;
        if (_debug_highlight_target == element)
            _debug_highlight_target = nullptr;
        if (auto *game_ui = GameUIService::Get())
            game_ui->OnElementDestroying(element);
        for (auto &popup : _popup_stack)
        {
            if (popup._previous_focus == element)
                popup._previous_focus = nullptr;
        }
        for (auto &w: _widgets)
        {
            std::erase(w->_prev_hover_path, element);
            if (w->_last_click_target == element)
                w->ResetClickState();
        }
    }
    ZoneHandle UIManager::RegisterInteractionZone(Vector4f rect, Widget *owner)
    {
        u32 index;
        if (!_free_indices.empty())
        {
            index = _free_indices.back();
            _free_indices.pop_back();
            _interaction_zones[index]._rect = rect;
            _interaction_zones[index]._owner = owner;
        }
        else
        {
            index = (u32)_interaction_zones.size();
            _interaction_zones.push_back({rect, 0, owner});
        }

        return {index, _interaction_zones[index]._generation};
    }
    void UIManager::UnRegisterInteractionZone(ZoneHandle h)
    {
        if (h._index >= _interaction_zones.size())
            return;

        if (_interaction_zones[h._index]._generation != h._generation)
            return;// stale handle

        _interaction_zones[h._index]._generation++;
        _free_indices.push_back(h._index);
    }
    void UIManager::UpdateInteractionZone(ZoneHandle h, Vector4f rect)
    {
        if (h._index < _interaction_zones.size() &&
            _interaction_zones[h._index]._generation == h._generation)
        {
            _interaction_zones[h._index]._rect = rect;
        }
    }
    void UIManager::OnWindowLostFocus(Window *window)
    {
        if (_tooltip) _tooltip->OnWindowLostFocus(window);
        if (_capture_target != nullptr)
        {
            Widget *owner = _capture_target->GetOwningWidget();
            if (window == nullptr || owner == nullptr || owner->InputWindow() == window || owner->Parent() == window ||
                owner->IsGameUI())
            {
                _capture_target->SetPressed(false);
                _capture_target = nullptr;
            }
        }
        if (_hover_target != nullptr)
        {
            Widget *owner = _hover_target->GetOwningWidget();
            if (window == nullptr || owner == nullptr || owner->InputWindow() == window || owner->Parent() == window)
            {
                _hover_target->SetHovered(false);
                _hover_target = nullptr;
            }
        }
        for (auto &w : _widgets)
        {
            if (!w)
                continue;
            if (window != nullptr && w->InputWindow() != window && w->Parent() != window)
                continue;
            UIEvent exit_event{};
            exit_event._type = UIEvent::EType::kMouseExitWindow;
            exit_event._mouse_position = {-1.0f, -1.0f};
            w->OnEvent(exit_event);
        }
        if (_pre_hover_widget != nullptr &&
            (window == nullptr || _pre_hover_widget->InputWindow() == window || _pre_hover_widget->Parent() == window))
            _pre_hover_widget = nullptr;
    }

    void UIManager::ApplyFocusChange(UIElement *old_f, UIElement *new_f)
    {
        if (old_f)
            old_f->SetFocusedInternal(false);
        if (new_f)
            new_f->SetFocusedInternal(true);
    }

    bool UIManager::IsElementInWidget(UIElement *element, Widget *widget) const
    {
        if (element == nullptr || widget == nullptr || widget->Root() == nullptr)
            return false;
        UIElement *node = element;
        while (node != nullptr)
        {
            if (node == widget->Root())
                return true;
            node = node->GetParent();
        }
        return false;
    }

    void UIManager::CleanupWidgetState(Widget *widget)
    {
        if (widget == nullptr)
            return;
        if (_tooltip) _tooltip->OnWidgetUnregistering(widget);

        if (_pre_hover_widget == widget)
            _pre_hover_widget = nullptr;
        if (IsElementInWidget(_capture_target, widget))
            _capture_target = nullptr;
        if (IsElementInWidget(_focus_target, widget))
            _focus_target = nullptr;
        if (IsElementInWidget(_hover_target, widget))
            _hover_target = nullptr;
        if (IsElementInWidget(_debug_highlight_target, widget))
            _debug_highlight_target = nullptr;
        for (auto &popup : _popup_stack)
        {
            if (IsElementInWidget(popup._previous_focus, widget))
                popup._previous_focus = nullptr;
        }
        if (auto *game_ui = GameUIService::Get())
            game_ui->OnWidgetUnregistering(widget);

        for (auto &w: _widgets)
        {
            if (!w)
                continue;
            if (w.get() == widget)
            {
                w->_prev_hover_path.clear();
                w->ResetClickState();
                continue;
            }
            std::erase_if(w->_prev_hover_path, [&](UIElement *element) -> bool
                          { return IsElementInWidget(element, widget); });
            if (IsElementInWidget(w->_last_click_target, widget))
                w->ResetClickState();
        }
    }
}// namespace Ailu::UI
