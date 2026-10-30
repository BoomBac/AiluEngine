#include "Dock/DockWindow.h"
#include "Common/EditorStyle.h"
#include "Common/EditorIconButton.h"
#include "Dock/DockManager.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Profiler.h"
#include "Render/GraphicsContext.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include <memory>
#include <cstdlib>

#include "Objects/JsonArchive.h"

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            // A flat accent is a solid 2px rule, rather than an antialiased SDF border.
            class DockTabHeader final : public UI::HorizontalBox
            {
            public:
                bool _active = false;
                bool _workspace = false;
            protected:
                void RenderImpl(UI::UIRenderer &renderer) override
                {
                    for (const auto &child : _children) child->Render(renderer);
                    if (!_active) return;
                    UI::UIBrush brush;
                    brush._type = UI::EUIBrushType::kColor;
                    brush._tint = g_editor_style._window_focus_border_color;
                    Vector4f line = _arrange_rect;
                    if (!_workspace) line.y += std::max(0.0f, line.w - 2.0f);
                    line.w = 2.0f;
                    renderer.DrawQuad(line, _matrix, brush);
                }
            };

            class DockPanelHeader final : public UI::HorizontalBox
            {
            private:
                void RenderImpl(UI::UIRenderer &renderer) override
                {
                    for (const auto &child : _children) child->Render(renderer);
                    if (_children.empty() || g_editor_style._window_title_height < 30.0f) return;
                    const Vector4f title_rect = _children[0]->GetArrangeRect();
                    UI::UIBrush accent;
                    accent._type = UI::EUIBrushType::kColor;
                    accent._tint = g_editor_style._window_focus_border_color;
                    renderer.DrawQuad({_arrange_rect.x + 32.0f, _arrange_rect.y + _arrange_rect.w - 2.0f, title_rect.z, 2.0f}, _matrix, accent);
                    DrawEditorIcon(renderer, _atlas.get(), EEditorIcon::Grip,
                                   {_arrange_rect.x + 14.0f, _arrange_rect.y + (_arrange_rect.w - 14.0f) * 0.5f, 14.0f, 14.0f},
                                   _matrix, g_editor_style._tab_text_color);
                }
                Ref<Render::Texture2D> _atlas = LoadEditorIconAtlas();
            };

            Color DockFrameBorder(bool is_focused)
            {
                return is_focused && g_editor_style._highlight_focused_window_border
                    ? g_editor_style._window_focus_border_color : g_editor_style._window_border_color;
            }

            Vector4f TopRadius(f32 radius)
            {
                return Vector4f(radius, radius, 0.0f, 0.0f);
            }

            Vector4f BottomRadius(f32 radius)
            {
                return Vector4f(0.0f, 0.0f, radius, radius);
            }

            void SetBorderCornerRadius(UI::Border *border, Vector4f radius)
            {
                border->GetStyleOverride().SetCornerRadius(radius);
            }

            bool ApplyDockBorderStyle(UI::Border *border, Color background, Color border_color, Vector4f corner_radius)
            {
                auto &style_override = border->GetStyleOverride();
                const bool changed = !style_override.HasOverride(UI::EUIControlVisualOverride::kBackground) ||
                                     !style_override.HasOverride(UI::EUIControlVisualOverride::kBorderColor) ||
                                     !style_override.HasOverride(UI::EUIControlVisualOverride::kCornerRadius) ||
                                     !NearbyEqual(style_override._background._tint, background) ||
                                     !NearbyEqual(style_override._border_color, border_color) ||
                                     !NearbyEqual(style_override._corner_radius, corner_radius);
                if (!changed)
                    return false;

                UI::UIBrush background_brush;
                background_brush._type = UI::EUIBrushType::kColor;
                background_brush._tint = background;
                style_override.SetBackground(background_brush);
                style_override.SetBorderColor(border_color);
                style_override.SetCornerRadius(corner_radius);
                return true;
            }

            void ConfigureDockCloseButton(UI::Button *button, f32 radius)
            {
                auto make_visual = [](Color bg, Color text, Vector4f corner_radius) -> UI::UIControlVisual
                {
                    UI::UIControlVisual visual;
                    visual._background._type = UI::EUIBrushType::kColor;
                    visual._background._tint = bg;
                    visual._content_color = text;
                    visual._border_color = Colors::kTransparent;
                    visual._border_width = Vector4f::kZero;
                    visual._corner_radius = corner_radius;
                    return visual;
                };

                const Vector4f close_radius = Vector4f(0.0f, radius, 0.0f, 0.0f);
                auto &style = button->GetStyleOverride();
                style._normal = make_visual(Colors::kTransparent, g_editor_style._window_title_text_color, close_radius);
                style._hovered = make_visual(g_editor_style._tab_hover_bg_color, g_editor_style._tab_active_text_color, close_radius);
                style._pressed = make_visual(g_editor_style._tab_active_bg_color, g_editor_style._tab_active_text_color, close_radius);
                style._focused = style._hovered;
                style._disabled = make_visual(Colors::kTransparent, Color(0.45f, 0.48f, 0.54f, 1.0f), close_radius);
                style._padding = UI::Padding(0.0f);
                style._override_mask |= (u32) UI::EUIButtonStyleOverride::kNormal |
                                        (u32) UI::EUIButtonStyleOverride::kHovered |
                                        (u32) UI::EUIButtonStyleOverride::kPressed |
                                        (u32) UI::EUIButtonStyleOverride::kFocused |
                                        (u32) UI::EUIButtonStyleOverride::kDisabled |
                                        (u32) UI::EUIButtonStyleOverride::kPadding;
            }

            bool SetColorIfChanged(Color &dst, const Color &src)
            {
                if (NearbyEqual(dst, src))
                    return false;
                dst = src;
                return true;
            }
        }

#pragma region DockWindow
        u32 DockWindow::HoverEdge(Vector2f position, Vector2f size, Vector2f pos, f32 thickness)
        {
            // Resize 命中区只保留窗口外侧，避免抢占内容区（例如 ScrollView 的滚动条）。
            if (pos.x < position.x - thickness || pos.x > position.x + size.x + thickness ||
                pos.y < position.y - thickness || pos.y > position.y + size.y + thickness)
                return 0;

            u32 resize_dir = 0;
            if (pos.x >= position.x - thickness && pos.x < position.x)
                resize_dir |= 1;// 左
            if (pos.x > position.x + size.x && pos.x <= position.x + size.x + thickness)
                resize_dir |= 4;// 右
            if (pos.y >= position.y - thickness && pos.y < position.y)
                resize_dir |= 2;// 上
            if (pos.y > position.y + size.y && pos.y <= position.y + size.y + thickness)
                resize_dir |= 8;// 下
            return resize_dir;
        }
        f32 DockWindow::ContentOffset(f32 title_height)
        {
            return std::max(0.0f, title_height - g_editor_style._title_content_overlap);
        }

        f32 DockWindow::TitleContentOffset() const
        {
            return (_is_title_bar_visible || !_is_expand_content_when_title_hidden)
                ? ContentOffset(_is_title_bar_visible ? g_editor_style._window_title_height : _host_title_height) : 0.0f;
        }

        DockWindow::DockWindow() : DockWindow("noname")
        {
        }
        DockWindow::DockWindow(const String &title, Vector2f size) : _is_focused(false), _is_dragging(false), _size(size), _position(Vector2f::kZero)
        {
            _drag_start_mouse_pos = {-1.0f, 0.0f};
            _title_widget = MakeRef<UI::Widget>();
            _title_widget->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
            const char *cache_override = std::getenv("AILU_EDITOR_UI_TEXTURE_CACHE");
            const bool enable_widget_texture_cache = cache_override != nullptr
                ? (cache_override[0] == '2' && cache_override[1] == '\0') : g_engine_config._enable_editor_widget_texture_cache;
            if (enable_widget_texture_cache)
                _title_widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);
            auto c = MakeRef<UI::Canvas>();
            c->GetSlot()->Size(Vector2f(size.x, g_editor_style._window_title_height));
            _title_bar_root = c->AddChild<UI::Border>();
            _title_bar_root->GetSlotAs<UI::CanvasSlot>().Size(Vector2f(size.x, g_editor_style._window_title_height));
            _title_bar_root->Thickness({1.0f, 1.0f, 1.0f, 0.0f});
            // The theme's generic Border style has a uniform border. Override the shared edge explicitly so
            // the title bar and content meet without an extra one-pixel border/padding gap.
            _title_bar_root->GetStyleOverride().SetBorderWidth({1.0f, 1.0f, 1.0f, 0.0f});
            ApplyDockBorderStyle(_title_bar_root, g_editor_style._window_title_bar_color, g_editor_style._window_border_color,
                                 TopRadius(g_editor_style._window_corner_radius));
            auto hb = _title_bar_root->AddChild<DockPanelHeader>();
            hb->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            hb->OnMouseDown() += [this](UI::UIEvent &e)
            {
                if (e._mouse_position.x < e._current_target->GetArrangeRect().x + 32.0f) SetFocus(true);
            };
            hb->OnMouseMove() += [this](UI::UIEvent &e)
            {
                if (e._current_target->IsPressed() && e._mouse_position.x < e._current_target->GetArrangeRect().x + 32.0f)
                    DockManager::Get().BeginFloatWindow(this);
            };
            _title = hb->AddChild<UI::Text>();
            _title->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFill);
            _title->GetSlotAs<UI::LinearSlot>().Margin(UI::Padding(32.0f, 0.0f, 0.0f, 0.0f));
            _title->FontSize(12.0f);
            _title->SetFontRole(UI::EUIFontRole::kEmphasis);
            _title->_color = g_editor_style._window_title_text_color;
            _title->OnMouseDown() += [&](UI::UIEvent &e)
            {
                SetFocus(true);
            };
            _title->OnMouseMove() += [&](UI::UIEvent &e)
            {
                if (e._current_target->IsPressed())
                    DockManager::Get().BeginFloatWindow(this);
            };
            _title_drag_area = hb->AddChild<UI::Border>();
            _title_drag_area->Thickness(0.0f);
            _title_drag_area->_bg_color = g_editor_style._window_title_bar_color;
            _title_drag_area->GetStyleOverride().SetBorderWidth(0.0f);
            ApplyDockBorderStyle(_title_drag_area, g_editor_style._window_title_bar_color, Colors::kTransparent, Vector4f::kZero);
            _title_drag_area->GetSlotAs<UI::LinearSlot>().Size({300.0f, g_editor_style._window_title_height}).SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            _title_drag_area->OnMouseDown() += [&](UI::UIEvent &e)
            {
                _is_dragging = true;
                _drag_start_mouse_pos = e._mouse_position;
                _drag_start_offset = _position - _drag_start_mouse_pos;
                //e._is_handled = true;
                SetFocus(true);
            };
            _title_drag_area->OnMouseUp() += [&](UI::UIEvent &e)
            {
                _is_dragging = false;
                _drag_start_mouse_pos = {-1.0f, 0.0f};
            };
            _title_drag_area->OnMouseMove() += [&](UI::UIEvent &e)
            {
                if (_flags & EDockWindowFlag::kNoMove)
                    return;
                if (_is_dragging)
                {
                    SetPosition(e._mouse_position + _drag_start_offset);
                }
            };
            //_title_drag_area->SetVisible(false);

            _title_actions = hb->AddChild<UI::HorizontalBox>();
            _title_actions->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFill);
            _title_actions->SetVisibility(UI::EVisibility::kCollapsed);
            // Header controls own their mouse gesture; it must not arm the surrounding dock drag handlers.
            _title_actions->OnMouseDown() += [](UI::UIEvent &event) { event._is_handled = true; };
            _title_actions->OnMouseMove() += [](UI::UIEvent &event) { event._is_handled = true; };

            _btn_workspace = hb->AddChild<EditorIconButton>(EEditorIcon::Expand);
            _btn_workspace->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                    .Size({22.0f, 22.0f})
                    .CrossAlignment(UI::EAlignment::kCenter);
            ConfigureDockCloseButton(_btn_workspace, g_editor_style._window_corner_radius);
            _btn_workspace->OnMouseClick() += [this](UI::UIEvent &e)
            {
                e._is_handled = true;
                auto &dock_mgr = DockManager::Get();
                if (dock_mgr.IsWorkspaceWindow(this))
                    dock_mgr.RestoreFromWorkspace(this);
                else
                    dock_mgr.OpenInWorkspace(this);
            };
            _btn_close = hb->AddChild<EditorIconButton>(EEditorIcon::Close);
            _btn_close->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({22.0f, 22.0f});
            ConfigureDockCloseButton(_btn_close, g_editor_style._window_corner_radius);
            _btn_close->OnMouseClick() += [this](UI::UIEvent &e)
            {
                LOG_INFO("DockWindow({}) close...", _title->GetText());
                e._is_handled = true;
                RequestClose();
            };
            _title_widget->AddToWidget(c);
            _content_widget = MakeRef<UI::Widget>();
            if (enable_widget_texture_cache && (title == "WorldOutline" || title == "Object Detail" || title == "Asset Browser"))
                _content_widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);
            const f32 initial_content_offset_y = ContentOffset(g_editor_style._window_title_height);
            _content_widget->SetPosition(_position + Vector2f(0.0f, initial_content_offset_y));
            c = MakeRef<UI::Canvas>();
            c->GetSlot()->Size(Vector2f(size.x, size.y - initial_content_offset_y));
            _content_root = c->AddChild<UI::Border>();
            _content_root->Thickness({1.0f,0.0f,1.0f,1.0f});
            _content_root->GetStyleOverride().SetBorderWidth({1.0f, 0.0f, 1.0f, 1.0f});
            _content_root->_border_color = g_editor_style._window_border_color;
            _content_root->_bg_color = g_editor_style._window_bg_color;
            ApplyDockBorderStyle(_content_root, g_editor_style._window_bg_color, g_editor_style._window_border_color,
                                 BottomRadius(g_editor_style._window_corner_radius));
            _content_root->GetSlotAs<UI::CanvasSlot>().Size(Vector2f(size.x, size.y - initial_content_offset_y));
            _content_widget->AddToWidget(c);
            _content_widget->_on_get_focus += [this]()
            {
                UI::UIManager::Get()->BringToFront(_title_widget.get());
                _is_focused = true;
                _on_get_focus_delegate.Invoke(this);
            };
            _title_widget->_on_lost_focus += [this]()
            {
                SetFocus(false);
            };
            _content_widget->_on_lost_focus += [this]()
            {
                SetFocus(false);
            };
            SetTitle(title);
            _resize_zone_handles.push_back(UI::UIManager::Get()->RegisterInteractionZone(Vector4f::kZero,
                                                                                         _title_widget.get()));
            _resize_zone_handles.push_back(UI::UIManager::Get()->RegisterInteractionZone(Vector4f::kZero,
                                                                                         _content_widget.get()));
            _resize_zone_handles.push_back(UI::UIManager::Get()->RegisterInteractionZone(Vector4f::kZero,
                                                                                         _content_widget.get()));
            _resize_zone_handles.push_back(UI::UIManager::Get()->RegisterInteractionZone(Vector4f::kZero,
                                                                                         _content_widget.get()));
        }
        DockWindow::~DockWindow()
        {
            if (auto *ui_mgr = UI::UIManager::Get())
            {
                for (auto handle : _resize_zone_handles)
                    ui_mgr->UnRegisterInteractionZone(handle);
            }
        }

        void DockWindow::SetHeaderActionsVisible(bool visible)
        {
            _title_actions->SetVisibility(visible ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
            _title_drag_area->SetVisibility(UI::EVisibility::kVisible);
        }

        void DockWindow::RequestClose()
        {
            DockManager::Get().RequestRemoveDock(this);
        }
        void DockWindow::SetRect(Vector4f rect)
        {
            if (NearbyEqual(Vector4f{_position,_size}, rect))
                return;
            _position = rect.xy;
            SetSize(rect.zw);
            _is_dirty = true;
        }
        void DockWindow::Update(f32 dt)
        {
            const f32 title_height = g_editor_style._window_title_height;
            const f32 content_offset = TitleContentOffset();
            if (_layout_title_height != title_height || _layout_content_offset != content_offset)
            {
                _on_size_change_delegate.Invoke(_size);
                _layout_title_height = title_height;
                _layout_content_offset = content_offset;
                _is_dirty = true;
            }
            if (_is_dirty)
            {
                const f32 content_offset_y = content_offset;
                const f32 content_height = std::max(0.0f, _size.y - content_offset_y);
                _title_widget->SetPosition(_position);
                _title_widget->SetSize({_size.x, g_editor_style._window_title_height});
                _title_widget->Root()->GetSlot()->Size(Vector2f(_size.x, g_editor_style._window_title_height));
                _title_bar_root->GetSlotAs<UI::CanvasSlot>().Size(Vector2f(_size.x, g_editor_style._window_title_height));
                _title_bar_root->GetChildren()[0]->GetSlot()->Size(_title_bar_root->GetSlot()->_size);
                {
                    auto s = _title->GetSlot()->_size;
                    s.y = g_editor_style._window_title_height;
                    _title->GetSlot()->Size(s);
                }
                _btn_close->GetSlot()->Size(Vector2f(22.0f, 22.0f));
                if (_btn_workspace)
                {
                    _btn_workspace->GetSlot()->Size(Vector2f(22.0f, 22.0f));
                    const bool can_promote = _content_widget->Parent() == Application::Get().GetWindowPtr();
                    _btn_workspace->SetVisible(can_promote);
                }
                _content_widget->SetPosition(_position + Vector2f(0.0f, content_offset_y));
                _content_widget->SetSize({_size.x, content_height});
                _content_widget->Root()->GetSlot()->Size(Vector2f(_size.x, content_height));
                _content_root->GetSlotAs<UI::CanvasSlot>().Size(Vector2f(_size.x, content_height));
                _content_widget->Root()->InvalidateLayout(true);
                auto ui_mgr = UI::UIManager::Get();
                const f32 t = kBorderThickness;
                const Vector2f &p = _position;
                const Vector2f &s = _size;
                if ((_flags & EDockWindowFlag::kNoResize) != 0u)
                {
                    for (auto handle : _resize_zone_handles)
                        ui_mgr->UpdateInteractionZone(handle, Vector4f::kZero);
                }
                else
                {
                    // HoverEdge() accepts the diagonal corner squares too. Extend each outer edge
                    // through its adjacent corners so the UI input barrier covers the same area.
                    auto update_zone = [this, ui_mgr](u32 index, const Vector4f &rect)
                    {
                        ui_mgr->UpdateInteractionZone(_resize_zone_handles[index], rect);
                    };
                    update_zone(0u, {p.x - t, p.y - t, s.x + 2.0f * t, t});// Top
                    update_zone(1u, {p.x - t, p.y + s.y, s.x + 2.0f * t, t});// Bottom
                    update_zone(2u, {p.x - t, p.y - t, t, s.y + 2.0f * t});// Left
                    update_zone(3u, {p.x + s.x, p.y - t, t, s.y + 2.0f * t});// Right
                }

                _is_dirty = false;
            }
            bool title_style_changed = false;
            bool content_style_changed = false;
            const bool is_focused = DockManager::Get().IsFocused(this);
            title_style_changed |= SetColorIfChanged(_title_bar_root->_bg_color, g_editor_style._window_title_bar_color);
            title_style_changed |= SetColorIfChanged(_title_drag_area->_bg_color, g_editor_style._window_title_bar_color);
            title_style_changed |= SetColorIfChanged(_title_bar_root->_border_color, DockFrameBorder(is_focused));
            content_style_changed |= SetColorIfChanged(_content_root->_border_color, DockFrameBorder(is_focused));
            content_style_changed |= SetColorIfChanged(_content_root->_bg_color, g_editor_style._window_bg_color);
            title_style_changed |= ApplyDockBorderStyle(_title_bar_root, g_editor_style._window_title_bar_color,
                                                        DockFrameBorder(is_focused),
                                                        TopRadius(g_editor_style._window_corner_radius));
            title_style_changed |= ApplyDockBorderStyle(_title_drag_area, g_editor_style._window_title_bar_color,
                                                        Colors::kTransparent, Vector4f::kZero);
            content_style_changed |= ApplyDockBorderStyle(_content_root, g_editor_style._window_bg_color,
                                                          DockFrameBorder(is_focused),
                                                          BottomRadius(g_editor_style._window_corner_radius));
            if (SetColorIfChanged(_title->_color, g_editor_style._window_title_text_color))
                _title->InvalidatePaint();
            if (title_style_changed)
            {
                ConfigureDockCloseButton(_btn_close, g_editor_style._window_corner_radius);
                _title_bar_root->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                _title_drag_area->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
            }
            if (content_style_changed)
                _content_root->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
        }

        bool DockWindow::IsHover(Vector2f pos) const
        {
            return UI::UIElement::IsPointInside(pos, {_position, _size});
        }

        void DockWindow::SetTitleBarVisibility(bool is_visibility, bool is_expand_content)
        {
            const bool expand_content = !is_visibility && is_expand_content;
            if (_is_title_bar_visible == is_visibility && _is_expand_content_when_title_hidden == expand_content)
                return;
            _is_title_bar_visible = is_visibility;
            _is_expand_content_when_title_hidden = expand_content;
            _title_widget->_visibility = is_visibility ? UI::EVisibility::kVisible : UI::EVisibility::kHide;
            _title_widget->InvalidatePaint(UI::EUIInvalidationReason::kVisibility | UI::EUIInvalidationReason::kPaint);
            _is_dirty = true;
        }
        void DockWindow::SetContentVisibility(bool is_visibility)
        {
            const UI::EVisibility visibility = is_visibility ? UI::EVisibility::kVisible : UI::EVisibility::kHide;
            if (_content_widget->_visibility == visibility)
                return;
            _content_widget->_visibility = visibility;
            _content_widget->InvalidatePaint(UI::EUIInvalidationReason::kVisibility | UI::EUIInvalidationReason::kPaint);
        }
        String DockWindow::GetTitle() const
        {
            return _title->GetText();
        }
        void DockWindow::SetTitle(String title)
        {
            _content_widget->Name(std::format("{}_content", title));
            _title_widget->Name(std::format("{}_title", title));
            _title->SetText(title);
            _name = title;
            _title_widget->InvalidatePaint(UI::EUIInvalidationReason::kPaint);
        }
        void DockWindow::SetFocus(bool is_focus)
        {
            if (!is_focus && !_is_focused)
                return;
            _is_focused = is_focus;
            if (is_focus)
            {
                DockManager::Get().RequestFocus(this);
                UI::UIManager::Get()->BringToFront(_content_widget.get());//事件会自动将title_widget带到前面
            }
            else
                _on_lost_focus_delegate.Invoke(this);
        };

        void DockWindow::InvalidateDockState()
        {
            _is_dirty = true;
        }

        void DockWindow::CaptureStandaloneRect()
        {
            _standalone_position = _position;
            _standalone_size = _size;
            _has_standalone_rect = true;
        }

        void DockWindow::SetTabActive(bool is_active)
        {
            SetTitleBarVisibility(false);
            SetContentVisibility(is_active);
        }

        void DockWindow::RestoreStandaloneFromTab()
        {
            if (_has_standalone_rect)
            {
                SetPosition(_standalone_position);
                SetSize(_standalone_size);
            }
            SetTitleBarVisibility(true);
            SetContentVisibility(true);
        }

        void DockWindow::AttachToWindow(Window *w)
        {
            auto new_target = RenderTexture::WindowBackBuffer(w);
            _content_widget->BindOutput(new_target);
            _title_widget->BindOutput(new_target);
            _content_widget->SetParent(w);
            _title_widget->SetParent(w);
        }

        u32 DockWindow::HoverEdge(Vector2f pos) const
        {
            return HoverEdge(_position, _size, pos, kBorderThickness);
        }

        Vector4f DockWindow::DragArea() const
        {
            return _title_drag_area->GetArrangeRect();
        };

        void DockWindow::SetSize(Vector2f size)
        {
            if (NearbyEqual(_size, size))
                return;
            size = Max(size, kMinSize);
            _size = size;
            _on_size_change_delegate.Invoke(size);
            _is_dirty = true;
        }

        void DockWindow::SetPosition(Vector2f position)
        {
            if (NearbyEqual(_position, position))
                return;
            _position = position;
            _is_dirty = true;
        }

        void DockWindow::UpdateResizeState(Vector2f mouse_pos, bool is_mouse_down)
        {
            _resize_dir = 0;

            if (mouse_pos.x >= _position.x - kBorderThickness && mouse_pos.x < _position.x)
                _resize_dir |= 1;// 左
            if (mouse_pos.x > _position.x + _size.x && mouse_pos.x <= _position.x + _size.x + kBorderThickness)
                _resize_dir |= 4;// 右
            if (mouse_pos.y >= _position.y - kBorderThickness && mouse_pos.y < _position.y)
                _resize_dir |= 2;// 上
            if (mouse_pos.y > _position.y + _size.y && mouse_pos.y <= _position.y + _size.y + kBorderThickness)
                _resize_dir |= 8;// 下

            _is_resizing = is_mouse_down && _resize_dir != 0;
            if (_is_resizing)
            {
                s_cur_resizing_window = this;
                _pre_mouse_pos = mouse_pos;
            }
        }
#pragma endregion

#pragma region DockTab
        f32 DockTab::TitleHeight() const
        {
            return (_flags & EDockWindowFlag::kKeepTabBar) != 0u ? g_editor_style._workspace_tab_height : g_editor_style._panel_tab_height;
        }

        DockTab::DockTab()
        {
            _size = {400.0f, TitleHeight()};
            _tab_bar = MakeRef<UI::Widget>();
            _tab_bar->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
            if (const char *cache_override = std::getenv("AILU_EDITOR_UI_TEXTURE_CACHE");
                cache_override != nullptr ? (cache_override[0] == '2' && cache_override[1] == '\0')
                                          : g_engine_config._enable_editor_widget_texture_cache)
                _tab_bar->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);
            _tab_bar->Name("DockTab");
            _tab_bar->SetSize(_size);
            auto c = MakeRef<UI::Canvas>();
            _tab_bar->AddToWidget(c);
            _tab_root = c->AddChild<UI::Border>();
            _tab_root->Thickness({1.0f, 1.0f, 1.0f, 0.0f});
            _tab_root->_bg_color = g_editor_style._window_title_bar_color;
            _tab_root->_border_color = g_editor_style._window_border_color;
            _tab_root->GetStyleOverride().SetBorderWidth({1.0f, 1.0f, 1.0f, 0.0f});
            ApplyDockBorderStyle(_tab_root, g_editor_style._window_title_bar_color, g_editor_style._window_border_color,
                                 TopRadius(g_editor_style._window_corner_radius));
            _tab_root->GetSlotAs<UI::CanvasSlot>().Size(_size);
            _tab_hb = _tab_root->AddChild<UI::HorizontalBox>();
            _tab_hb->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            {
                auto s = _tab_hb->GetSlot()->_size;
                s.y = TitleHeight();
                _tab_hb->GetSlot()->Size(s);
            }
            //标签区
            _tab_titles = _tab_hb->AddChild<UI::HorizontalBox>();
            {
                auto s = _tab_titles->GetSlot()->_size;
                s.y = TitleHeight();
                _tab_titles->GetSlot()->Size(s);
            }
            _tab_titles->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFill);
            //拖拽区
            _drag_area = _tab_hb->AddChild<UI::Border>();
            _drag_area->Thickness(0.0f);
            _drag_area->_bg_color = g_editor_style._window_title_bar_color;
            _drag_area->GetStyleOverride().SetBorderWidth(0.0f);
            ApplyDockBorderStyle(_drag_area, g_editor_style._window_title_bar_color, Colors::kTransparent, Vector4f::kZero);
            _drag_area->GetSlotAs<UI::LinearSlot>().Size({300.0f, TitleHeight()})
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed);
            _drag_area->SetVisible(false);
            _workspace_hint = _drag_area->AddChild<UI::Text>("Drag a window here to open it full-size");
            _workspace_hint->SetFontRole(UI::EUIFontRole::kMonospace);
            _workspace_hint->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).CrossAlignment(UI::EAlignment::kCenter);
            _workspace_hint->FontSize(11.0f);
            _workspace_hint->_horizontal_align = UI::EAlignment::kRight;
            _workspace_hint->SetPadding(UI::Padding(12.0f, 0.0f, 10.0f, 0.0f));
            _btn_reset_layout = _tab_hb->AddChild<UI::Button>("Reset Layout");
            _btn_reset_layout->Name("WorkspaceResetLayout");
            if (auto *theme = UI::UIManager::Get()->GetTheme();
                theme != nullptr && theme->FindButtonStyle("Editor.ToolbarButtonOutlined") != nullptr)
                _btn_reset_layout->SetStyleId("Editor.ToolbarButtonOutlined");
            else
                _btn_reset_layout->SetStyleId("Editor.ToolbarButton");
            _btn_reset_layout->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({100.0f, 26.0f})
                .CrossAlignment(UI::EAlignment::kCenter).Margin(UI::Padding(0.0f, 0.0f, 10.0f, 0.0f));
            _btn_reset_layout->SetVisibility(UI::EVisibility::kCollapsed);
            _btn_reset_layout->OnMouseClick() += [](UI::UIEvent &event)
            {
                event._is_handled = true;
                DockManager::Get().RequestResetDefaultLayout();
            };
            _drag_area->OnMouseDown() += [this](UI::UIEvent &e)
            {
                if (auto *primary_window = ActivePrimaryWindow())
                    primary_window->SetFocus(true);
            };
            //右侧按钮
            _btn_workspace = _tab_hb->AddChild<EditorIconButton>(EEditorIcon::Expand);
            _btn_workspace->GetSlotAs<UI::LinearSlot>().Size({22.0f, 22.0f})
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed);
            ConfigureDockCloseButton(_btn_workspace, g_editor_style._window_corner_radius);
            _btn_workspace->GetSlotAs<UI::LinearSlot>().CrossAlignment(UI::EAlignment::kCenter);
            _btn_workspace->OnMouseClick() += [this](UI::UIEvent &e)
            {
                e._is_handled = true;
                if (auto *window = ActivePrimaryWindow())
                {
                    auto &dock_mgr = DockManager::Get();
                    if (dock_mgr.IsWorkspaceWindow(window))
                        dock_mgr.RestoreFromWorkspace(window);
                    else
                        dock_mgr.OpenInWorkspace(window);
                }
            };
            _btn_close = _tab_hb->AddChild<EditorIconButton>(EEditorIcon::Close);
            _btn_close->GetSlotAs<UI::LinearSlot>().Size({22.0f, 22.0f})
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed);
            ConfigureDockCloseButton(_btn_close, g_editor_style._window_corner_radius);
            _btn_close->GetSlotAs<UI::LinearSlot>().CrossAlignment(UI::EAlignment::kCenter);
            _btn_close->OnMouseClick() += [this](UI::UIEvent &e)
            {
                LOG_INFO("DockTab close...");
                e._is_handled = true;
                if (auto active_item = ActiveItem(); active_item && active_item->CanClose())
                    active_item->RequestClose();
            };
            UI::UIManager::Get()->RegisterWidget(_tab_bar);
        }

        DockTab::~DockTab()
        {
            UI::UIManager::Get()->UnRegisterWidget(_tab_bar.get());
        }

        bool DockTab::AddTab(const Ref<DockWindow> &w)
        {
            return AddTabItem(std::static_pointer_cast<IDockTabItem>(w));
        }

        bool DockTab::AddTabItem(const Ref<IDockTabItem> &item)
        {
            if (!item)
                return false;
            if (auto it = std::find_if(_tabs.begin(), _tabs.end(), [&](const Ref<IDockTabItem> &e) -> bool
                                       { return e.get() == item.get(); });
                it != _tabs.end())
                return false;
            item->CaptureStandaloneRect();
            if (_tabs.empty())
            {
                _size = item->Size();
                _position = item->Position();
            }
            _tabs.push_back(item);
            f32 max_width = 0.0f;
            for (const auto &tab: _tabs)
                max_width = std::max(max_width, tab->Size().x);
            _tab_root->GetSlotAs<UI::CanvasSlot>().Size({max_width, TitleHeight()});
            item->SetHostTitleHeight(TitleHeight());
            item->SetRect({_position.x, _position.y, _size.x, _size.y});
            item->SetTabActive(false);
            AddTabTitleWidget(item);
            OnActiveTabChanged(static_cast<i32>(_tabs.size() - 1u));
            return true;
        }

        void DockTab::AddTabTitleWidget(const Ref<IDockTabItem> &item)
        {
            auto bg = _tab_titles->AddChild<UI::Border>();
            bg->_bg_color = g_editor_style._tab_bg_color;
            bg->_border_color = Colors::kTransparent;
            bg->GetStyleOverride().SetBorderWidth(0.0f);
            ApplyDockBorderStyle(bg, g_editor_style._tab_bg_color, Colors::kTransparent, Vector4f(4.0f, 4.0f, 0.0f, 0.0f));
            const f32 tab_width = std::max(80.0f, UI::UIRenderer::Get()->CalculateTextSize(item->GetTitle()).x + TitleHeight() * 1.5f);
            bg->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFill).Size({tab_width, TitleHeight()});
            auto *header = bg->AddChild<DockTabHeader>();
            header->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            auto *title = header->AddChild<UI::Text>();
            title->SetFontRole(UI::EUIFontRole::kEmphasis);
            title->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFill);
            title->SetPadding(UI::Padding(5.0f, 0.0f, 5.0f, 0.0f));
            title->_color = g_editor_style._tab_text_color;
            title->InvalidateLayout();
            title->SetText(item->GetTitle());
            bg->OnMouseClick() += [this, item](UI::UIEvent &e)
            {
                i32 new_index = static_cast<int>(std::distance(_tabs.begin(), std::find_if(_tabs.begin(), _tabs.end(), [&](const Ref<IDockTabItem> &e) -> bool
                                                                                           { return e.get() == item.get(); })));
                OnActiveTabChanged(new_index);
            };
            bg->OnMouseDown() += [this, item](UI::UIEvent &e)
            {
                i32 new_index = static_cast<int>(std::distance(_tabs.begin(), std::find_if(_tabs.begin(), _tabs.end(), [&](const Ref<IDockTabItem> &e) -> bool
                                                                                           { return e.get() == item.get(); })));
                OnActiveTabChanged(new_index);
                if (auto *primary_window = ActivePrimaryWindow())
                    primary_window->SetFocus(true);
            };
            bg->OnMouseMove() += [&](UI::UIEvent &e)
            {
                if (e._current_target->IsPressed())
                {
                    if (auto *primary_window = ActivePrimaryWindow())
                        DockManager::Get().BeginFloatWindow(primary_window);
                }
            };
            bg->OnMouseEnter() += [this](UI::UIEvent &e)
            {
                if (!IsActiveTab(e._current_target))
                {
                    auto *hovered_bg = e._current_target->As<UI::Border>();
                    hovered_bg->_bg_color = g_editor_style._tab_hover_bg_color;
                    ApplyDockBorderStyle(hovered_bg, g_editor_style._tab_hover_bg_color, Colors::kTransparent,
                                         Vector4f(4.0f, 4.0f, 0.0f, 0.0f));
                    hovered_bg->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                    if (!e._current_target->GetChildren().empty())
                    {
                        e._current_target->GetChildren()[0]->GetChildren()[0]->As<UI::Text>()->_color = g_editor_style._tab_hover_text_color;
                        e._current_target->GetChildren()[0]->InvalidatePaint();
                    }
                }
            };
            bg->OnMouseExit() += [this](UI::UIEvent &e)
            {
                if (!IsActiveTab(e._current_target))
                {
                    auto *normal_bg = e._current_target->As<UI::Border>();
                    normal_bg->_bg_color = g_editor_style._tab_bg_color;
                    ApplyDockBorderStyle(normal_bg, g_editor_style._tab_bg_color, Colors::kTransparent,
                                         Vector4f(4.0f, 4.0f, 0.0f, 0.0f));
                    normal_bg->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                    if (!e._current_target->GetChildren().empty())
                    {
                        e._current_target->GetChildren()[0]->GetChildren()[0]->As<UI::Text>()->_color = g_editor_style._tab_text_color;
                        e._current_target->GetChildren()[0]->InvalidatePaint();
                    }
                }
            };
        }

        void DockTab::RebuildTabTitles()
        {
            const Vector<Ref<UI::UIElement>> titles = _tab_titles->GetChildren();
            for (const auto &child : titles)
                _tab_titles->RemoveChild(child);
            for (const auto &item : _tabs)
                AddTabTitleWidget(item);
            const i32 active_index = _active_index;
            _active_index = -1;
            if (active_index >= 0 && active_index < static_cast<i32>(_tabs.size()))
                OnActiveTabChanged(active_index);
        }

        bool DockTab::InsertTab(i32 index, const Ref<DockWindow> &w)
        {
            if (!w)
                return false;
            const i32 target_index = std::clamp(index, 0, static_cast<i32>(_tabs.size()));
            if (!AddTab(w))
                return false;
            const i32 appended_index = static_cast<i32>(_tabs.size()) - 1;
            if (target_index == appended_index)
                return true;
            Ref<IDockTabItem> item = _tabs[appended_index];
            _tabs.erase(_tabs.begin() + appended_index);
            _tabs.insert(_tabs.begin() + target_index, item);
            _active_index = -1;
            RebuildTabTitles();
            OnActiveTabChanged(target_index);
            return true;
        }

        i32 DockTab::IndexOf(const DockWindow *w) const
        {
            for (i32 i = 0; i < static_cast<i32>(_tabs.size()); ++i)
                if (_tabs[i]->ContainsWindow(const_cast<DockWindow *>(w)))
                    return i;
            return -1;
        }

        i32 DockTab::IndexOf(const IDockTabItem *item) const
        {
            for (i32 i = 0; i < static_cast<i32>(_tabs.size()); ++i)
                if (_tabs[i].get() == item)
                    return i;
            return -1;
        }

        Ref<IDockTabItem> DockTab::RemoveItemAt(i32 index)
        {
            if (index < 0 || index >= static_cast<i32>(_tabs.size()))
                return nullptr;
            if (index != _active_index)
                SetActiveIndex(index);
            return RemoveActiveItem();
        }

        bool DockTab::RemoveTab(DockWindow *w)
        {
            // 找到对应的 index
            auto it = std::find_if(_tabs.begin(), _tabs.end(), [&](const Ref<IDockTabItem> &e)
                                   { return e->ContainsWindow(w); });

            if (it == _tabs.end())
                return false;// 没找到

            i32 remove_index = static_cast<i32>(std::distance(_tabs.begin(), it));

            // ===== 切换焦点逻辑放在前面 =====
            if (_tabs.size() > 1)
            {
                bool new_is_right = false;
                // 如果删掉的是最后一个，就激活前一个，否则激活同位置的下一个
                i32 new_index = remove_index;
                if (new_index >= static_cast<i32>(_tabs.size()) - 1)
                    new_index = static_cast<i32>(_tabs.size()) - 2;// 删掉最后一个 → 激活前一个
                else
                {
                    // 激活右边的,OnActiveTabChanged使用new_index,实际设置时使用new_index-1，new_inex是相对于未移除元素
                    //考虑012，移除1，new_index=2，首先使用2来修改下一个窗口属性，移除后会变为02，此时index其实还是1
                    new_index = remove_index + 1;
                    new_is_right = true;
                }
                OnActiveTabChanged(new_index);
                if (new_is_right)
                    _active_index = new_index - 1;
            }

            // 恢复窗口状态
            (*it)->RestoreStandaloneFromTab();

            // 移除 DockWindow
            _tabs.erase(it);

            // 移除 UI tab title
            if (remove_index < static_cast<i32>(_tab_titles->GetChildren().size()))
            {
                auto child = _tab_titles->GetChildren()[remove_index];
                _tab_titles->RemoveChild(child);
            }

            // 如果删完了，返回 true 让外部知道这个 DockTab 已经空了
            if (_tabs.empty())
                _active_index = -1;
            return _tabs.empty();
        }

        Ref<IDockTabItem> DockTab::RemoveActiveItem()
        {
            if (_active_index < 0 || _active_index >= static_cast<i32>(_tabs.size()))
                return nullptr;
            Ref<IDockTabItem> removed_item = _tabs[_active_index];
            const i32 remove_index = _active_index;
            if (_tabs.size() > 1)
            {
                i32 new_index = remove_index;
                if (new_index >= static_cast<i32>(_tabs.size()) - 1)
                    new_index = static_cast<i32>(_tabs.size()) - 2;
                else
                    new_index = remove_index + 1;
                OnActiveTabChanged(new_index);
                if (new_index > remove_index)
                    _active_index = new_index - 1;
            }
            removed_item->RestoreStandaloneFromTab();
            _tabs.erase(_tabs.begin() + remove_index);
            if (remove_index < static_cast<i32>(_tab_titles->GetChildren().size()))
            {
                auto child = _tab_titles->GetChildren()[remove_index];
                _tab_titles->RemoveChild(child);
            }
            if (_tabs.empty())
                _active_index = -1;
            return removed_item;
        }


        bool DockTab::IsActiveTab(UI::UIElement *e) const
        {
            if (_active_index == -1)
                return false;
            const auto &tabs = _tab_titles->GetChildren();
            return tabs[_active_index].get() == e;
        }

        void DockTab::OnActiveTabChanged(i32 new_index)
        {
            if (new_index < 0 || new_index >= static_cast<i32>(_tabs.size()))
                return;
            if (_active_index != -1)
            {
                auto *prev_title_bg = dynamic_cast<UI::Border *>(_tab_titles->GetChildren()[_active_index].get());
                prev_title_bg->_bg_color = g_editor_style._tab_bg_color;
                ApplyDockBorderStyle(prev_title_bg, g_editor_style._tab_bg_color, Colors::kTransparent,
                                     Vector4f(4.0f, 4.0f, 0.0f, 0.0f));
                if (!prev_title_bg->GetChildren().empty())
                {
                    prev_title_bg->GetChildren()[0]->GetChildren()[0]->As<UI::Text>()->_color = g_editor_style._tab_text_color;
                    prev_title_bg->GetChildren()[0]->InvalidatePaint();
                }
                prev_title_bg->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                _tabs[_active_index]->SetTabActive(false);
                _tabs[_active_index]->SetFocus(false);
                if (auto *previous_window = _tabs[_active_index]->PrimaryWindow())
                    previous_window->ContentWidget()->_on_get_focus -= _content_focus_handle;
            }
            _active_index = new_index;
            auto *active_title_bg = _tab_titles->GetChildren()[_active_index]->As<UI::Border>();
            active_title_bg->_bg_color = g_editor_style._tab_active_bg_color;
            ApplyDockBorderStyle(active_title_bg, g_editor_style._tab_active_bg_color, Colors::kTransparent,
                                 Vector4f(4.0f, 4.0f, 0.0f, 0.0f));
            if (!active_title_bg->GetChildren().empty())
            {
                active_title_bg->GetChildren()[0]->GetChildren()[0]->As<UI::Text>()->_color = g_editor_style._tab_active_text_color;
                active_title_bg->GetChildren()[0]->InvalidatePaint();
            }
            active_title_bg->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
            _tabs[_active_index]->SetTabActive(_is_visible);
            _content_focus_handle = -1;
            if (auto *active_window = _tabs[_active_index]->PrimaryWindow())
            {
                _content_focus_handle = active_window->ContentWidget()->_on_get_focus += [this]()
                {
                    UI::UIManager::Get()->BringToFront(_tab_bar.get());
                };
            }
            LOG_INFO("DockTab::AddTab: active index {}", _active_index);
        }

        Ref<IDockTabItem> DockTab::ActiveItem() const
        {
            if (_active_index < 0 || _active_index >= static_cast<i32>(_tabs.size()))
                return nullptr;
            return _tabs[_active_index];
        }

        DockWindow *DockTab::ActivePrimaryWindow() const
        {
            if (auto active_item = ActiveItem())
                return active_item->PrimaryWindow();
            return nullptr;
        }

        void DockTab::SetActiveIndex(i32 new_index)
        {
            if (new_index == _active_index)
                return;
            OnActiveTabChanged(new_index);
        }

        void DockTab::SetVisible(bool is_visible)
        {
            if (_is_visible == is_visible)
                return;
            _is_visible = is_visible;
            _tab_bar->_visibility = is_visible ? UI::EVisibility::kVisible : UI::EVisibility::kHide;
            _tab_bar->InvalidatePaint(UI::EUIInvalidationReason::kVisibility | UI::EUIInvalidationReason::kPaint);
            for (i32 i = 0; i < static_cast<i32>(_tabs.size()); ++i)
            {
                _tabs[i]->SetTabActive(is_visible && i == _active_index);
            }
        }

        u32 DockTab::HoverEdge(Vector2f pos) const
        {
            return DockWindow::HoverEdge(_position, _size, pos);
        }

        bool DockTab::HoverDragArea(Vector2f pos) const
        {
            if (!_is_visible || _tabs.empty() || _drag_area == nullptr)
                return false;
            return UI::UIElement::IsPointInside(pos, _drag_area->GetArrangeRect());
        }

        Vector4f DockTab::DropPreviewRect(f32 desired_width) const
        {
            const Vector4f bar_rect = _tab_root->GetArrangeRect();
            const Vector4f titles_rect = _tab_titles->GetArrangeRect();
            const f32 start_x = titles_rect.x + titles_rect.z + 4.0f;
            const f32 end_x = _btn_reset_layout->IsVisible() ? _btn_reset_layout->GetArrangeRect().x - 4.0f :
                                 _btn_workspace->GetArrangeRect().x - 4.0f;
            return {start_x, bar_rect.y + 3.0f, std::max(0.0f, std::min(desired_width, end_x - start_x)),
                    std::max(0.0f, bar_rect.w - 6.0f)};
        }

        bool DockTab::HoverTabBar(Vector2f pos) const
        {
            return _is_visible && _tab_root != nullptr &&
                   UI::UIElement::IsPointInside(pos, _tab_root->GetArrangeRect());
        }

        bool DockTab::IsHover(Vector2f pos) const
        {
            if (_tabs.empty() || _active_index < 0 || _active_index >= static_cast<i32>(_tabs.size()))
                return false;
            return _tabs[_active_index]->IsHover(pos);
        }

        bool DockTab::Contains(DockWindow *w) const
        {
            auto it = std::find_if(_tabs.begin(), _tabs.end(), [&](const Ref<IDockTabItem> &e)
                                   { return e->ContainsWindow(w); });
            return it != _tabs.end();
        }

        void DockTab::SetFocus(bool is_focus)
        {
            if (_tabs.empty() || _active_index < 0 || _active_index >= static_cast<i32>(_tabs.size()))
                return;
            if (!is_focus && !_is_focused)
                return;
            _is_focused = is_focus;
            if (is_focus)
                UI::UIManager::Get()->BringToFront(_tab_bar.get());
            _tabs[_active_index]->SetFocus(is_focus);
        }

        void DockTab::Update(f32 dt)
        {
            PROFILE_BLOCK_CPU("DockTab::Update")
            const bool is_workspace = (_flags & EDockWindowFlag::kKeepTabBar) != 0u;
            _btn_reset_layout->SetVisibility(is_workspace ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
            _drag_area->SetVisible(is_workspace);
            _workspace_hint->SetVisibility(is_workspace && _size.x > 900.0f
                ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
            if (_workspace_hint->_color != g_editor_style._tab_text_color)
            {
                _workspace_hint->_color = g_editor_style._tab_text_color;
                _workspace_hint->InvalidatePaint();
            }
            _tab_bar->SetPosition(_position);
            _tab_bar->SetSize({_size.x, TitleHeight()});
            _tab_root->GetSlotAs<UI::CanvasSlot>().Size({_size.x, TitleHeight()});
            _tab_hb->GetSlot()->Size(_tab_root->GetSlot()->_size);
            _tab_titles->GetSlot()->Size({_tab_titles->GetSlot()->_size.x, TitleHeight()});
            _btn_close->GetSlot()->Size({22.0f, 22.0f});
            if (_btn_workspace)
            {
                _btn_workspace->GetSlot()->Size({34.0f, 22.0f});
                const bool can_promote = (_flags & EDockWindowFlag::kKeepTabBar) == 0u && !_tabs.empty() &&
                                         std::dynamic_pointer_cast<DockWindow>(ActiveItem()) != nullptr;
                if (_btn_workspace->IsVisible() != can_promote)
                    _btn_workspace->SetVisible(can_promote);
                if (can_promote)
                {
                    auto *active_window = ActivePrimaryWindow();
                    const String label = active_window != nullptr && DockManager::Get().IsWorkspaceWindow(active_window)
                                             ? "Rest" : "WS";
                    if (_btn_workspace->GetText() != label)
                        _btn_workspace->SetText(label, false);
                }
            }
            const Color bar_background = (_flags & EDockWindowFlag::kKeepTabBar) != 0u
                ? g_editor_style._tab_bg_color : g_editor_style._window_title_bar_color;
            bool tab_style_changed = false;
            const auto active_item = ActiveItem();
            const bool is_focused = active_item && DockManager::Get().IsTabItemFocused(active_item.get());
            const bool can_close = active_item && active_item->CanClose();
            if (_btn_close->IsVisible() != can_close)
                _btn_close->SetVisible(can_close);
            tab_style_changed |= SetColorIfChanged(_tab_root->_bg_color, bar_background);
            tab_style_changed |= SetColorIfChanged(_tab_root->_border_color, DockFrameBorder(is_focused));
            tab_style_changed |= ApplyDockBorderStyle(_tab_root, bar_background,
                                                      DockFrameBorder(is_focused),
                                                      TopRadius(g_editor_style._window_corner_radius));
            tab_style_changed |= ApplyDockBorderStyle(_drag_area, bar_background,
                                                      Colors::kTransparent, Vector4f::kZero);
            if (tab_style_changed)
            {
                ConfigureDockCloseButton(_btn_close, g_editor_style._window_corner_radius);
                _tab_root->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                _drag_area->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
            }
            if (_tabs.empty())
                return;
            for (i32 i = 0; i < static_cast<i32>(_tab_titles->GetChildren().size()); ++i)
            {
                auto *tab_bg = _tab_titles->GetChildren()[i]->As<UI::Border>();
                const bool is_active = i == _active_index;
                const Color bg_color = is_active ? g_editor_style._tab_active_bg_color :
                    (tab_bg->IsHovered() ? g_editor_style._tab_hover_bg_color : g_editor_style._tab_bg_color);
                const bool workspace = (_flags & EDockWindowFlag::kKeepTabBar) != 0u;
                auto *header = static_cast<DockTabHeader *>(tab_bg->GetChildren()[0].get());
                if (header->_active != is_active || header->_workspace != workspace)
                {
                    header->_active = is_active;
                    header->_workspace = workspace;
                    header->InvalidatePaint();
                }
                if (ApplyDockBorderStyle(tab_bg, bg_color, is_active ? g_editor_style._window_focus_border_color : Colors::kTransparent,
                                         TopRadius(g_editor_style._window_corner_radius)))
                    tab_bg->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                if (!tab_bg->GetChildren().empty())
                {
                    auto *tab_text = tab_bg->GetChildren()[0]->GetChildren()[0]->As<UI::Text>();
                    if (SetColorIfChanged(tab_text->_color, is_active ? g_editor_style._tab_active_text_color : g_editor_style._tab_text_color))
                        tab_text->InvalidatePaint();
                }
            }
            if (active_item)
            {
                // Nested tabs can become active without changing their outer node's cached rect.
                active_item->SetHostTitleHeight(TitleHeight());
                active_item->SetRect({_position.x, _position.y, _size.x, _size.y});
                active_item->Update(dt);
            }
        }

        void DockTab::UpdateLayout()
        {
            if (auto active_item = ActiveItem())
            {
                active_item->SetHostTitleHeight(TitleHeight());
                active_item->SetRect({_position.x, _position.y, _size.x, _size.y});
            }
        }

        void DockTab::TickBackground(f32 dt)
        {
            for (auto &item: _tabs)
                item->TickBackground(dt);
        }
#pragma endregion
    }// namespace Editor
}// namespace Ailu
