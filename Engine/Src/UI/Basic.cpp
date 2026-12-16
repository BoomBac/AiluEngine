#include "Framework/Common/Log.h"
#include <algorithm>
#include "pch.h"
#include "UI/Basic.h"
#include "UI/Style/UITheme.h"
#include "Render/Font.h"
#include "Render/FontRasterCache.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/TextRenderer.h"
#include "UI/Widget.h"
#include "UI/Menu.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Objects/Type.h"
#include "Render/Texture.h"
#include "Framework/Common/Input.h"

#include "Platform/Clipboard.h"
#include <cmath>

namespace Ailu
{
    namespace
    {
        bool IsNumeric(const String &text)
        {
            if (text.empty()) return false;
            char *end = nullptr;
            std::strtod(text.c_str(), &end);
            return end != text.c_str() && *end == '\0';
        }
    }

    namespace UI
    {
        namespace
        {
            LinearSlot *GetLinearSlot(UIElement *element)
            {
                return dynamic_cast<LinearSlot *>(element->GetSlot().get());
            }

            const LinearSlot *GetLinearSlot(const UIElement *element)
            {
                return dynamic_cast<const LinearSlot *>(element->GetSlot().get());
            }

            ESizePolicy GetSizePolicy(const UIElement *element, bool is_horizontal)
            {
                const LinearSlot *slot = GetLinearSlot(element);
                if (slot == nullptr)
                    return ESizePolicy::kAuto;
                return is_horizontal ? slot->_size_policy_h : slot->_size_policy_v;
            }

            UIBrush ColorBrush(const Color &color)
            {
                UIBrush brush;
                brush._type = EUIBrushType::kColor;
                brush._tint = color;
                return brush;
            }

            bool IsUtf8Continuation(unsigned char value)
            {
                return (value & 0xC0u) == 0x80u;
            }

            u32 ClampUtf8Boundary(StringView text, u32 offset)
            {
                offset = std::min<u32>(offset, static_cast<u32>(text.size()));
                while (offset > 0u && offset < text.size() && IsUtf8Continuation(static_cast<unsigned char>(text[offset])))
                    --offset;
                return offset;
            }

            u32 PreviousUtf8Boundary(StringView text, u32 offset)
            {
                offset = ClampUtf8Boundary(text, offset);
                if (offset == 0u)
                    return 0u;
                --offset;
                while (offset > 0u && IsUtf8Continuation(static_cast<unsigned char>(text[offset])))
                    --offset;
                return offset;
            }

            u32 NextUtf8Boundary(StringView text, u32 offset)
            {
                offset = ClampUtf8Boundary(text, offset);
                while (offset < text.size() && IsUtf8Continuation(static_cast<unsigned char>(text[offset])))
                    ++offset;
                if (offset < text.size())
                    ++offset;
                while (offset < text.size() && IsUtf8Continuation(static_cast<unsigned char>(text[offset])))
                    ++offset;
                return offset;
            }

            String StripNonPrintableText(StringView text)
            {
                String result;
                result.reserve(text.size());
                for (const char character: text)
                {
                    const auto value = static_cast<unsigned char>(character);
                    if (value < 0x20u || value == 0x7Fu)
                        continue;
                    result.push_back(character);
                }
                return result;
            }

            u32 Utf8BoundaryAt(StringView text, u32 boundary_index)
            {
                u32 offset = 0u;
                for (u32 index = 0u; index < boundary_index && offset < text.size(); ++index)
                    offset = NextUtf8Boundary(text, offset);
                return offset;
            }

            u32 Utf8BoundaryIndex(StringView text, u32 offset)
            {
                offset = ClampUtf8Boundary(text, offset);
                u32 index = 0u;
                for (u32 cursor = 0u; cursor < offset; ++index)
                    cursor = NextUtf8Boundary(text, cursor);
                return index;
            }

        }

#pragma region Button
        Button::Button() : Button::Button("button")
        {
        }
        Button::Button(const String &text) : UIElement()
        {
            _name = "button";
            _text = nullptr;
            _icon = nullptr;
            SetFocusable(true);
            _on_child_add += [this](UIElement *child)
            {
                if (auto *text_child = dynamic_cast<Text *>(child); text_child != nullptr)
                    _text = text_child;
                else if (auto *image_child = dynamic_cast<Image *>(child); image_child != nullptr)
                    _icon = image_child;
            };
            _on_child_remove += [this](UIElement *child)
            {
                if (child == _text)
                    _text = nullptr;
                if (child == _icon)
                    _icon = nullptr;
            };
            OnSubmit() += [this](UIEvent &e)
            {
                UIEvent click{};
                click._type = UIEvent::EType::kMouseClick;
                click._target = this;
                click._current_target = this;
                click._key_code = EKey::kRETURN;
                OnEvent(click);
                e._is_handled = true;
            };
            if (!text.empty())
                SetText(text);
        }

        Vector2f Button::MeasureDesiredSize()
        {
            EnsureStyleResolved();
            Vector2f desired_size = _resolved_style._min_size;
            Vector2f content_size = Vector2f::kZero;
            if (_text != nullptr && !_text->IsLayoutCollapsed())
                content_size = Max(content_size, _text->MeasureDesiredSize());
            if (_icon != nullptr && !_icon->IsLayoutCollapsed())
                content_size = Max(content_size, _icon->MeasureDesiredSize());
            content_size.x += _padding._l + _padding._r;
            content_size.y += _padding._t + _padding._b;
            desired_size = Max(desired_size, content_size);
            if (auto *slot = GetLinearSlot(this); slot != nullptr)
            {
                if (slot->_size_policy_h == ESizePolicy::kFixed)
                    desired_size.x = slot->_size.x;
                if (slot->_size_policy_v == ESizePolicy::kFixed)
                    desired_size.y = slot->_size.y;
            }
            return desired_size;
        }

        UIElement *Button::HitTest(Vector2f pos)
        {
            if (!IsVisible() || !_is_hit_test_visible)
                return nullptr;
            Vector2f local_pos = TransformCoord(_inv_matrix, Vector3f{pos, 0.0f}).xy;
            return IsPointInside(local_pos) ? this : nullptr;
        }

        void Button::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }

        void Button::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
            {
                const UIButtonStyle *theme_style = context._theme->FindButtonStyle(_style_id);
                if (theme_style)
                    _resolved_style = *theme_style;
                else
                    _resolved_style = context._theme->_button_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_style = s_default_theme._button_style;
            }

            _style_override.ApplyTo(_resolved_style);
            _padding = _resolved_style._padding;
            if (_text != nullptr)
            {
                _text->FontSize(_resolved_style._font_size, false);
                _text->SetFontRole(_resolved_style._font_role);
                if (const UIControlVisual *visual = GetCurrentVisual())
                    _text->_color = visual->_content_color;
            }
        }

        const UIControlVisual *Button::GetVisual(EUIVisualState state) const
        {
            switch (state)
            {
                case EUIVisualState::kHovered:
                    return &_resolved_style._hovered;
                case EUIVisualState::kPressed:
                    return &_resolved_style._pressed;
                case EUIVisualState::kFocused:
                    return &_resolved_style._focused;
                case EUIVisualState::kDisabled:
                    return &_resolved_style._disabled;
                default:
                    return &_resolved_style._normal;
            }
        }

        void Button::SetText(const String &text, bool trigger_event)
        {
            if (_text == nullptr)
            {
                _text = AddChild<Text>(text);
                _text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
                _text->_horizontal_align = EAlignment::kCenter;
                _text->_vertical_align = EAlignment::kCenter;
            }
            _text->SetText(text, trigger_event);
        }
        String Button::GetText() const
        {
            if (_text != nullptr)
                return _text->GetText();
            return "button";
        }
        void Button::SetTexture(Render::Texture *tex)
        {
            if (_icon == nullptr)
            {
                _icon = AddChild<Image>(tex);
                _icon->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            }
            else
                _icon->SetTexture(tex);
        }
        Render::Texture *Button::GetTexture() const
        {
            if (_icon != nullptr)
                return _icon->GetTexture();
            return nullptr;
        }
        void Button::RenderImpl(UIRenderer &r)
        {
            if (const UIControlVisual *visual = GetPresentedVisual())
            {
                // State changes invalidate paint, not style. Resolve the child first, then use this frame's state foreground.
                if (_text != nullptr)
                {
                    _text->EnsureStyleResolved();
                    _text->_color = visual->_content_color;
                }
                r.DrawVisual(_arrange_rect, _matrix, *visual, this);
                if (IsFocused() && !IsPressed() && UIManager::Get() != nullptr && UIManager::Get()->IsFocusVisible())
                {
                    const Color focus_color = _resolved_style._focused._border_color.a > 0.0f
                                                  ? _resolved_style._focused._border_color
                                                  : Color(0.18f, 0.52f, 0.86f, 1.0f);
                    r.DrawBorder(_arrange_rect, _matrix, Vector4f(2.0f), visual->_corner_radius, focus_color);
                }
            }
            for (auto& c: _children)
                c->Render(r);
        }
        void Button::PostArrange()
        {
            InvalidateTransform();
            if (_text != nullptr && !_text->IsLayoutCollapsed())
            {
                _text->Arrange(_padding._l, _padding._t, _content_rect.z, _content_rect.w);
            }
            if (_icon != nullptr && !_icon->IsLayoutCollapsed())
            {
                _icon->Arrange(_padding._l, _padding._t, _content_rect.z, _content_rect.w);
            }
        }
        void Button::PostDeserialize()
        {
            UIElement::PostDeserialize();
            RebindContentChildren();
            if (_text == nullptr && _icon == nullptr)
                SetText(_name.empty() ? "button" : _name, false);
        }
        void Button::RebindContentChildren()
        {
            _text = nullptr;
            _icon = nullptr;
            for (auto &child: _children)
            {
                if (_text == nullptr)
                    _text = child->As<Text>();
                if (_icon == nullptr)
                    _icon = child->As<Image>();
            }
            if (_text != nullptr)
            {
                _text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
                _text->_horizontal_align = EAlignment::kCenter;
                _text->_vertical_align = EAlignment::kCenter;
            }
            if (_icon != nullptr)
                _icon->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        }
        Ref<UISlot> Button::CreateSlotForChild()
        {
            return MakeRef<LinearSlot>();
        }
#pragma endregion

#pragma region Text
        Text::Text() : UIElement("Text")
        {
            SetText("text");
            OnMouseDown() += [this](UIEvent &event)
            {
                if (!_is_selectable)
                    return;
                if (event._key_code == EKey::kRBUTTON)
                {
                    Vector<MenuEntry> entries;
                    MenuEntry copy;
                    copy._label = "Copy";
                    copy._on_click = [this]() { CopySelectedTextToClipboard(); };
                    copy._is_enabled = HasTextSelection();
                    entries.push_back(std::move(copy));
                    MenuEntry select_all;
                    select_all._label = "Select All";
                    select_all._on_click = [this]() { SelectAllText(); };
                    entries.push_back(std::move(select_all));
                    Menu::ShowAt(event._mouse_position, entries);
                    event._is_handled = true;
                    return;
                }
                if (event._key_code != EKey::kLBUTTON)
                    return;
                RequestFocus();
                _is_selecting = true;
                _select_start = _select_end = IndexFromMouse(event._mouse_position);
                InvalidatePaint();
                event._is_handled = true;
            };
            OnMouseMove() += [this](UIEvent &event)
            {
                if (!_is_selectable || !_is_selecting)
                    return;
                const u32 selection_end = IndexFromMouse(event._mouse_position);
                if (_select_end != selection_end)
                {
                    _select_end = selection_end;
                    InvalidatePaint();
                }
                event._is_handled = true;
            };
            OnMouseUp() += [this](UIEvent &event)
            {
                if (event._key_code != EKey::kLBUTTON || !_is_selectable)
                    return;
                _is_selecting = false;
                event._is_handled = true;
            };
            OnMouseDoubleClick() += [this](UIEvent &event)
            {
                if (_is_selectable && event._key_code == EKey::kLBUTTON)
                {
                    SelectAllText();
                    event._is_handled = true;
                }
            };
            OnKeyDown() += [this](UIEvent &event)
            {
                if (!_is_selectable || !IsFocused())
                    return;
                const bool control_down = Input::IsKeyDown(EKey::kCONTROL) || Input::IsKeyDown(EKey::kLCONTROL) ||
                                           Input::IsKeyDown(EKey::kRCONTROL);
                if (!control_down)
                    return;
                if (event._key_code == EKey::kA)
                {
                    SelectAllText();
                    event._is_handled = true;
                }
                else if (event._key_code == EKey::kC)
                {
                    CopySelectedTextToClipboard();
                    event._is_handled = true;
                }
            };
        }
        Text::Text(String text) : Text()
        {
            SetText(text);
        }
        void Text::SetText(const String &text, bool trigger_event)
        {
            if (_text == text)
                return;
            _text = text;
            _is_selecting = false;
            _select_start = _select_end = 0u;
            MarkTextLayoutDirty();
            UpdateTextLayout();
            InvalidatePaint();
            if (trigger_event)
                _on_text_change_delegate.Invoke(_text);
        }
        void Text::SetAutoWrap(bool enabled)
        {
            if (_auto_wrap == enabled) return;
            _auto_wrap = enabled;
            MarkTextLayoutDirty();
            InvalidateLayout();
        }
        void Text::SetWrapWidth(f32 width)
        {
            width = std::isfinite(width) && width > 0.0f ? width : 0.0f;
            if (NearbyEqual(_wrap_width, width)) return;
            _wrap_width = width;
            MarkTextLayoutDirty();
            InvalidateLayout();
        }
        void Text::SetSelectable(bool selectable)
        {
            if (_is_selectable == selectable)
                return;
            _is_selectable = selectable;
            SetWantsMouseEvents(selectable);
            _is_selecting = false;
            _select_start = _select_end = 0u;
            InvalidatePaint();
        }
        void Text::SelectAllText()
        {
            if (!_is_selectable)
                return;
            RequestFocus();
            _select_start = 0u;
            _select_end = static_cast<u32>(_text.size());
            InvalidatePaint();
        }
        void Text::CopySelectedTextToClipboard() const
        {
            if (!_is_selectable || !HasTextSelection())
                return;
            const u32 begin = std::min(_select_start, _select_end);
            const u32 end = std::max(_select_start, _select_end);
            Clipboard::SetText(_text.substr(begin, end - begin));
        }
        Vector2f Text::GetAlignedTextPosition() const
        {
            Vector2f aligned_pos = _content_rect.xy;
            switch (_horizontal_align)
            {
                case EAlignment::kCenter:
                    aligned_pos.x = _content_rect.x + (_content_rect.z - _text_layout_cache._size.x) * 0.5f;
                    break;
                case EAlignment::kRight:
                    aligned_pos.x = _content_rect.x + _content_rect.z - _text_layout_cache._size.x;
                    break;
                case EAlignment::kLeft:
                case EAlignment::kFill:
                default:
                    break;
            }
            switch (_vertical_align)
            {
                case EAlignment::kTop:
                    aligned_pos.y = _content_rect.y - _text_visual_bounds.y;
                    break;
                case EAlignment::kBottom:
                    aligned_pos.y = _content_rect.y + _content_rect.w - _text_visual_bounds.w - _text_visual_bounds.y;
                    break;
                case EAlignment::kCenter:
                case EAlignment::kFill:
                default:
                    aligned_pos.y = _content_rect.y + (_content_rect.w - _text_visual_bounds.w) * 0.5f - _text_visual_bounds.y;
                    break;
            }
            return aligned_pos;
        }
        u32 Text::LayoutToSourceOffset(u32 offset) const
        {
            return _layout_source_offsets.empty() ? std::min(offset, static_cast<u32>(_text.size())) :
                _layout_source_offsets[std::min<size_t>(offset, _layout_source_offsets.size() - 1u)];
        }
        u32 Text::SourceToLayoutOffset(u32 offset, u32 line_start, u32 line_end) const
        {
            if (_layout_source_offsets.empty()) return std::clamp(offset, line_start, line_end);
            const auto first = _layout_source_offsets.begin() + line_start;
            const auto last = _layout_source_offsets.begin() + line_end + 1u;
            const auto found = std::lower_bound(first, last, offset);
            return found == last ? line_end : static_cast<u32>(std::distance(_layout_source_offsets.begin(), found));
        }
        u32 Text::IndexFromMouse(Vector2f mouse_position) const
        {
            if (_text.empty())
                return 0u;
            mouse_position = TransformCoord(_inv_matrix, Vector3f{mouse_position, 0.0f}).xy;
            const Vector2f aligned_pos = GetAlignedTextPosition();
            const auto &layout_text = GetLayoutText();
            const i32 line_count = static_cast<i32>(std::count(layout_text.begin(), layout_text.end(), '\n')) + 1;
            const f32 line_height = std::max(_text_layout_cache._size.y / static_cast<f32>(line_count), 1.0f);
            const f32 text_top = aligned_pos.y + _text_visual_bounds.y;
            const i32 line = std::clamp(static_cast<i32>(std::floor((mouse_position.y - text_top) / line_height)), 0, line_count - 1);
            u32 line_start = 0u;
            for (i32 index = 0; index < line; ++index)
            {
                const size_t newline = layout_text.find('\n', line_start);
                line_start = newline == String::npos ? static_cast<u32>(layout_text.size()) : static_cast<u32>(newline + 1u);
            }
            const size_t line_end_pos = layout_text.find('\n', line_start);
            const u32 line_end = line_end_pos == String::npos ? static_cast<u32>(layout_text.size()) : static_cast<u32>(line_end_pos);
            const String line_text = layout_text.substr(line_start, line_end - line_start);
            const f32 local_x = mouse_position.x - aligned_pos.x;
            if (local_x <= 0.0f)
                return LayoutToSourceOffset(line_start);
            const auto caret_x = [&](u32 byte_index) {
                return _text_layout_cache._raster_size ?
                    _text_layout_cache._caret_positions[line_start + byte_index].x :
                    TextRenderer::CalculateTextSize(line_text.substr(0u, byte_index), _font_size,
                                                   TextRenderer::GetFont(_font_role), Vector2f::kOne,
                                                   _text_layout_pixel_ratio).x;
            };
            const f32 line_width = caret_x(static_cast<u32>(line_text.size()));
            if (local_x >= line_width)
                return LayoutToSourceOffset(line_end);
            Vector<u32> boundaries{0u};
            for (u32 offset = 1u; offset < line_text.size(); ++offset)
                if ((static_cast<u8>(line_text[offset]) & 0xc0u) != 0x80u) boundaries.push_back(offset);
            if (boundaries.back() != line_text.size()) boundaries.push_back(static_cast<u32>(line_text.size()));
            const auto right = std::lower_bound(boundaries.begin(), boundaries.end(), local_x,
                [&](u32 offset, f32 x) { return caret_x(offset) < x; });
            u32 index = right == boundaries.end() ? boundaries.back() : *right;
            if (right != boundaries.begin() && right != boundaries.end())
            {
                const u32 left = *(right - 1);
                if (local_x - caret_x(left) <= caret_x(index) - local_x) index = left;
            }
            return LayoutToSourceOffset(line_start + index);
        }
        void Text::DrawTextSelection(UIRenderer &r, Vector2f aligned_position)
        {
            if (!_is_selectable || !HasTextSelection())
                return;
            const u32 begin = std::min(_select_start, _select_end);
            const u32 end = std::max(_select_start, _select_end);
            const auto &layout_text = GetLayoutText();
            const i32 line_count = static_cast<i32>(std::count(layout_text.begin(), layout_text.end(), '\n')) + 1;
            const f32 line_height = std::max(_text_layout_cache._size.y / static_cast<f32>(line_count), 1.0f);
            const Vector2f text_top = {aligned_position.x, aligned_position.y + _text_visual_bounds.y};
            UIBrush selection;
            selection._tint = Color(0.18f, 0.52f, 0.86f, 0.45f);
            u32 line_start = 0u;
            while (line_start <= layout_text.size())
            {
                const size_t line_end_pos = layout_text.find('\n', line_start);
                const u32 line_end = line_end_pos == String::npos ? static_cast<u32>(layout_text.size()) : static_cast<u32>(line_end_pos);
                const u32 source_start = std::max(begin, LayoutToSourceOffset(line_start));
                const u32 source_end = std::min(end, LayoutToSourceOffset(line_end));
                if (source_end > source_start)
                {
                    const u32 selected_start = SourceToLayoutOffset(source_start, line_start, line_end);
                    const u32 selected_end = SourceToLayoutOffset(source_end, line_start, line_end);
                    const String line_text = layout_text.substr(line_start, line_end - line_start);
                    const auto caret_x = [&](u32 byte_index) {
                        return _text_layout_cache._raster_size ? _text_layout_cache._caret_positions[byte_index].x :
                            TextRenderer::CalculateTextSize(line_text.substr(0u, byte_index - line_start), _font_size,
                                                           TextRenderer::GetFont(_font_role), Vector2f::kOne,
                                                           _text_layout_pixel_ratio).x;
                    };
                    const f32 start_x = aligned_position.x + caret_x(selected_start);
                    const f32 end_x = aligned_position.x + caret_x(selected_end);
                    const f32 line_index = static_cast<f32>(std::count(layout_text.begin(), layout_text.begin() + line_start, '\n'));
                    r.DrawQuad({start_x, text_top.y + line_index * line_height, end_x - start_x, line_height}, _matrix, selection);
                }
                if (line_end_pos == String::npos)
                    break;
                line_start = line_end + 1u;
            }
        }
        void Text::SetFontRole(EUIFontRole role)
        {
            const bool has_override = _style_override.HasOverride(EUIControlVisualOverride::kFontRole);
            if ((has_override && _style_override._font_role == role) || (!has_override && role == EUIFontRole::kBody)) return;
            _style_override.SetFontRole(role);
            InvalidateStyle(EStyleInvalidation::kLayoutAndPaint);
        }
        void Text::UpdateTextLayout(bool record_dirty_reason)
        {
            Render::Font *font = TextRenderer::GetFont(_font_role);
            if (font == nullptr)
                return;
            const u64 font_revision = TextRenderer::FontRevision();
            const f32 pixel_ratio = GetOwningWidget() != nullptr ? GetOwningWidget()->ContentScale() : 1.0f;
            f32 wrap_width = -1.0f;
            if (_auto_wrap)
            {
                wrap_width = _wrap_width > 0.0f ? _wrap_width : -1.0f;
                if (_available_wrap_width >= 0.0f)
                    wrap_width = wrap_width > 0.0f ? std::min(wrap_width, _available_wrap_width) : _available_wrap_width;
            }
            if (!_is_text_layout_dirty && _text_layout_font == font && _text_layout_font_revision == font_revision &&
                NearbyEqual(_text_layout_font_size, _font_size) && NearbyEqual(_text_layout_pixel_ratio, pixel_ratio) &&
                NearbyEqual(_text_layout_wrap_width, wrap_width))
                return;
            const bool ratio_changed = !NearbyEqual(_text_layout_pixel_ratio, pixel_ratio);
            if (wrap_width > 0.0f)
            {
                auto wrapped = TextRenderer::WrapTextToWidthResult(_text, wrap_width, [&](const String &value)
                {
                    return TextRenderer::CalculateTextSize(value, _font_size, font, Vector2f::kOne, pixel_ratio).x;
                });
                _layout_text = std::move(wrapped._text);
                _layout_source_offsets = std::move(wrapped._source_offsets);
            }
            else
            {
                _layout_text.clear();
                _layout_source_offsets.clear();
            }
            _text_layout_cache = TextRenderer::BuildLayout(GetLayoutText(), Vector2f::kZero, _font_size, font,
                                                           Vector2f::kOne, pixel_ratio);
            _text_layout_wrap_width = wrap_width;
            _text_layout_font = font;
            _text_layout_font_revision = font_revision;
            _text_layout_font_size = _font_size;
            _text_layout_pixel_ratio = pixel_ratio;
            _is_text_layout_dirty = false;
            if (ratio_changed)
                InvalidatePaint();
            Vector2f new_size = _text_layout_cache._size;
            _text_visual_bounds = TextRenderer::CalculateTextVisualBounds(_text_layout_cache);
            new_size.x += _padding._l + _padding._r;
            new_size.y += _padding._t + _padding._b;
            Vector2f dv = Abs(new_size - _text_size);
            const f32 tolerance = font->_raster_face ? 0.01f : std::max(1.0f, _font_size * 0.1f);
            if (dv.x > tolerance || dv.y > tolerance)
            {
                _text_size = new_size;
                if (record_dirty_reason)
                    InvalidateLayout();
            }
        }
        void Text::MarkTextLayoutDirty(bool record_dirty_reason)
        {
            _is_text_layout_dirty = true;
            if (record_dirty_reason)
            {
                _dirty_reasons |= EUIInvalidationReason::kTextLayout | EUIInvalidationReason::kPaint;
                _debug_dirty_reasons |= EUIInvalidationReason::kTextLayout | EUIInvalidationReason::kPaint;
            }
        }
        void Text::PostArrange()
        {
            if (!_auto_wrap || NearbyEqual(_available_wrap_width, _content_rect.z)) return;
            _available_wrap_width = _content_rect.z;
            UpdateTextLayout(false);
        }
        void Text::ResolveStyle(const UIStyleContext &context)
        {
            f32 old_font_size = _font_size;
            const auto old_font_role = _font_role;
            _font_role = _style_override.HasOverride(EUIControlVisualOverride::kFontRole) ?
                         _style_override._font_role : EUIFontRole::kBody;
            Color old_color = _color;
            if (context._theme)
            {
                _font_size = context._theme->_typography._normal_font_size;
                _color = IsInteractiveEnabled() ? context._theme->_colors._text_primary : context._theme->_colors._text_disabled;
            }
            _resolved_visual._content_color = _color;
            _resolved_visual._background = UIBrush{};
            _resolved_visual._background._type = EUIBrushType::kColor;
            _resolved_visual._background._tint = Colors::kTransparent;
            _style_override.ApplyTo(_resolved_visual);
            _color = _resolved_visual._content_color;
            if (_style_override.HasOverride(EUIControlVisualOverride::kFontSize))
                _font_size = _style_override._font_size;
            if (!NearbyEqual(old_font_size, _font_size) || old_font_role != _font_role)
                MarkTextLayoutDirty(false);
            UpdateTextLayout(false);
        }

        const UIControlVisual *Text::GetVisual(EUIVisualState state) const
        {
            return &_resolved_visual;
        }
        void Text::RenderImpl(UIRenderer &r)
        {
            UpdateTextLayout(false);
            const Vector2f aligned_pos = GetAlignedTextPosition();
            DrawTextSelection(r, aligned_pos);
            r.DrawTextLayout(_text_layout_cache, aligned_pos, _matrix, _font_size, _color, Vector2f::kOne,
                             TextRenderer::GetFont(_font_role));
        }

        void Text::PostDeserialize()
        {
            UIElement::PostDeserialize();
            _is_selecting = false;
            _select_start = _select_end = 0u;
            _wrap_width = std::isfinite(_wrap_width) && _wrap_width > 0.0f ? _wrap_width : 0.0f;
            if (!_style_override.HasOverride(EUIControlVisualOverride::kFontSize))
                _style_override.SetFontSize(_font_size);
            // Reflection writes _text directly, so a layout built by the default constructor
            // (whose placeholder text differs) must be rebuilt before the first paint.
            MarkTextLayoutDirty();
            UpdateTextLayout();
        }
        void Text::OnPropertyChanged(const PropertyInfo &prop)
        {
            UIElement::OnPropertyChanged(prop);
            const String &name = prop.Name();
            if (name == "_text" || name == "_font_size" || name == "_auto_wrap" || name == "_wrap_width")
            {
                if (name == "_text")
                {
                    _is_selecting = false;
                    _select_start = _select_end = 0u;
                }
                if (name == "_wrap_width")
                    _wrap_width = std::isfinite(_wrap_width) && _wrap_width > 0.0f ? _wrap_width : 0.0f;
                if (name == "_font_size")
                    _style_override.SetFontSize(_font_size);
                MarkTextLayoutDirty();
                UpdateTextLayout();
                InvalidateLayout();
                InvalidatePaint();
            }
            else if (name == "_horizontal_align" || name == "_vertical_align")
            {
                InvalidatePaint();
            }
        }

        Vector2f Text::MeasureDesiredSize()
        {
            const f32 width = _available_wrap_width >= 0.0f ? _available_wrap_width + _padding._l + _padding._r : -1.0f;
            return MeasureDesiredSize(width);
        }
        Vector2f Text::MeasureDesiredSize(f32 available_width)
        {
            EnsureStyleResolved();
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed) available_width = GetSlot()->_size.x;
            _available_wrap_width = std::isfinite(available_width) && available_width >= 0.0f
                ? std::max(0.0f, available_width - _padding._l - _padding._r) : -1.0f;
            UpdateTextLayout();
            Vector2f desired_size = _text_layout_cache._size;
            desired_size.x += _padding._l + _padding._r;
            desired_size.y += _padding._t + _padding._b;
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                desired_size.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                desired_size.y = GetSlot()->_size.y;
            return desired_size;
        }
        void Text::FontSize(f32 size, bool record_dirty_reason)
        {
            if (NearbyEqual(_font_size, size))
                return;
            _font_size = size;
            _style_override.SetFontSize(size);
            MarkTextLayoutDirty(record_dirty_reason);
            UpdateTextLayout(record_dirty_reason);
            if (record_dirty_reason)
            {
                InvalidatePaint();
                _on_text_change_delegate.Invoke(_text);
            }
        }
#pragma endregion

#pragma region Slider
        Slider::Slider() : Slider("Slider")
        {
            const auto update_value_from_mouse = [this](UIEvent &e)
            {
                if (IsPressed() || e._type == UIEvent::EType::kMouseDown)
                {
                    auto lmpos = TransformCoord(_inv_matrix, {e._mouse_position, 0.0f});
                    f32 rel = (lmpos.x - (_content_rect.x + _dot_rect.z * 0.5f)) / (_content_rect.z - _dot_rect.z);
                    SetValue(Lerp(_range.x, _range.y, rel));
                }
            };
            OnMouseDown() += [update_value_from_mouse](UIEvent &e)
            {
                if (e._key_code == EKey::kLBUTTON)
                    update_value_from_mouse(e);
            };
            OnMouseMove() += update_value_from_mouse;
        }
        Slider::Slider(const String &name) : UIElement(name)
        {
            SetFocusable(true);
            OnNavigate() += [this](UIEvent &e)
            {
                if (e._nav_direction == EUINavigation::kLeft || e._nav_direction == EUINavigation::kRight)
                {
                    const f32 span = _range.y - _range.x;
                    const f32 step = (std::isfinite(span) && span > 0.0f) ? span * 0.05f : 0.05f;
                    const f32 delta = e._nav_direction == EUINavigation::kRight ? step : -step;
                    SetValue(_value + delta, true);
                    e._is_handled = true;
                }
            };
        }

        Slider::Slider(f32 min, f32 max, f32 value) : Slider()
        {
            _range = Vector2f(min, max);
            SetValue(value);
        }

        f32 static PingPong(f32 v)
        {
            f32 t = v - (i32)v;
            return (i32(v) & 1) ? 1.0f - t : t;
        }
        void Slider::Update(f32 dt)
        {
            UIElement::Update(dt);
            //_value = PingPong(_value + 0.001f);
            EnsureStyleResolved();
            Clamp(_value,_range.x,_range.y);
            f32 value01 = (_value - _range.x) / (_range.y - _range.x);
            f32 bar_height = _resolved_style._track_thickness;
            _bar_rect = {_content_rect.x, _content_rect.y + (_content_rect.w * 0.5f - bar_height * 0.5f), _content_rect.z, bar_height};
            _dot_rect = {_content_rect.x, _content_rect.y + (_content_rect.w * 0.5f - _resolved_style._thumb_size.y * 0.5f), _resolved_style._thumb_size.x, _resolved_style._thumb_size.y};
            _dot_rect.x = Lerp(_content_rect.x, _content_rect.x + _content_rect.z - _dot_rect.z, value01);
            UpdateThumbHover();
        }
        void Slider::OnEvent(UIEvent &e)
        {
            if (!IsVisible())
                return;
            UIElement::OnEvent(e);
            if (e._type == UIEvent::EType::kMouseEnter || e._type == UIEvent::EType::kMouseMove ||
                e._type == UIEvent::EType::kMouseDown || e._type == UIEvent::EType::kMouseUp)
            {
                _last_mouse_position = e._mouse_position;
                _has_mouse_position = true;
            }
            else if (e._type == UIEvent::EType::kMouseExit)
                _has_mouse_position = false;
            UpdateThumbHover();
        }
        void Slider::UpdateThumbHover()
        {
            const Vector2f local_pos = TransformCoord(_inv_matrix, Vector3f{_last_mouse_position, 0.0f}).xy;
            const bool is_hovered = _has_mouse_position && IsHovered() && IsInteractiveEnabled() &&
                IsPointInside(local_pos, _dot_rect);
            if (_is_thumb_hovered == is_hovered)
                return;
            _is_thumb_hovered = is_hovered;
            InvalidatePaint();
        }
        UIElement *Slider::HitTest(Vector2f pos) 
        {
            if (!IsVisible() || !_is_hit_test_visible)
                return nullptr;
            Vector2f lpos = TransformCoord(_inv_matrix,Vector3f{pos,0.0f}).xy;
            Vector4f track_hit_rect = _bar_rect;
            track_hit_rect.y -= 6.0f;
            track_hit_rect.w += 12.0f;
            return IsPointInside(lpos, track_hit_rect) || IsPointInside(lpos, _dot_rect) ? this : nullptr;
        }
        void Slider::RenderImpl(UIRenderer &r)
        {
            if (const UIControlVisual *visual = GetCurrentVisual())
                r.DrawVisual(_arrange_rect, _matrix, *visual, this);
            Vector4f track_corner = Vector4f(_resolved_style._track_corner_radius);
            r.DrawQuad(_bar_rect, _matrix, _resolved_style._track_background, track_corner);
            f32 value01 = (_value - _range.x) / (_range.y - _range.x);
            r.DrawQuad({_bar_rect.x, _bar_rect.y, _bar_rect.z * value01, _bar_rect.w}, _matrix, _resolved_style._track_fill, track_corner);
            const UIBrush *thumb = &_resolved_style._thumb;
            if (!IsInteractiveEnabled())
                thumb = &_resolved_style._thumb_disabled;
            else if (IsPressed())
                thumb = &_resolved_style._thumb_pressed;
            else if (_is_thumb_hovered)
                thumb = &_resolved_style._thumb_hovered;
            Vector4f thumb_corner = Vector4f(_resolved_style._thumb_corner_radius);
            r.DrawQuad(_dot_rect, _matrix, *thumb, thumb_corner);
            if (IsFocused() && UIManager::Get() != nullptr && UIManager::Get()->IsFocusVisible())
            {
                const Color focus_color = _resolved_style._focused._border_color.a > 0.0f
                                              ? _resolved_style._focused._border_color
                                              : Color(0.18f, 0.52f, 0.86f, 1.0f);
                r.DrawBorder(_arrange_rect, _matrix, Vector4f(2.0f), Vector4f(3.0f), focus_color);
            }
        }
        Vector2f Slider::MeasureDesiredSize()
        {
            EnsureStyleResolved();
            Vector2f size = _resolved_style._min_size;
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                size.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                size.y = GetSlot()->_size.y;
            return size;
        }
        void Slider::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }

        void Slider::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
            {
                const UISliderStyle *theme_style = context._theme->FindSliderStyle(_style_id);
                if (theme_style)
                    _resolved_style = *theme_style;
                else
                    _resolved_style = context._theme->_slider_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_style = s_default_theme._slider_style;
            }
            _style_override.ApplyTo(_resolved_style);
            _padding = _resolved_style._padding;
        }
        const UIControlVisual *Slider::GetVisual(EUIVisualState state) const
        {
            switch (state)
            {
                case EUIVisualState::kHovered:
                    return &_resolved_style._hovered;
                case EUIVisualState::kPressed:
                    return &_resolved_style._pressed;
                case EUIVisualState::kFocused:
                    return &_resolved_style._focused;
                case EUIVisualState::kDisabled:
                    return &_resolved_style._disabled;
                default:
                    return &_resolved_style._normal;
            }
        }
        void Slider::SetValue(f32 v, bool trigger_event)
        {
            if (NearbyEqual(v,_value))
                return;
            _value = v;
            Clamp(_value,_range.x,_range.y);
            InvalidatePaint();
            if (trigger_event)
                _on_value_change_delegate.Invoke(_value);
        }
        #pragma endregion

#pragma region CheckBox
        CheckBox::CheckBox() : UIElement("CheckBox")
        {
            SetFocusable(true);
            OnMouseClick() += [this](UIEvent &e)
            {
                SetChecked(_is_mixed || !_is_checked);
            };
            OnSubmit() += [this](UIEvent &e)
            {
                SetChecked(_is_mixed || !_is_checked);
                e._is_handled = true;
            };
        }

        void CheckBox::RenderImpl(UIRenderer &r)
        {
            if (_switch_appearance)
            {
                const f32 width = std::min(26.0f, _content_rect.z);
                const f32 height = std::min(14.0f, _content_rect.w);
                const Vector4f track = {_content_rect.x + (_content_rect.z - width) * 0.5f,
                                       _content_rect.y + (_content_rect.w - height) * 0.5f, width, height};
                UIControlVisual visual = *GetCurrentVisual();
                visual._background = _is_checked ? _resolved_style._checked : _resolved_style._disabled_mark;
                if (!IsInteractiveEnabled())
                    visual._background = _resolved_style._disabled_mark;
                else if (IsPressed())
                    visual._background = _is_checked ? _resolved_style._checked_pressed : _resolved_style._disabled_mark;
                else if (IsHovered())
                    visual._background = _is_checked ? _resolved_style._checked_hovered : _resolved_style._disabled_mark;
                visual._corner_radius = Vector4f(height * 0.5f);
                visual._border_width = Vector4f::kZero;
                r.DrawVisual(track, _matrix, visual, this);
                const f32 diameter = std::max(0.0f, height - 4.0f);
                const f32 thumb_x = _is_mixed ? (width - diameter) * 0.5f : (_is_checked ? width - diameter - 2.0f : 2.0f);
                UIBrush thumb;
                thumb._type = EUIBrushType::kColor;
                thumb._tint = _resolved_style._mark_color;
                r.DrawQuad({track.x + thumb_x, track.y + 2.0f, diameter, diameter}, _matrix, thumb, Vector4f(diameter * 0.5f));
                if (IsFocused())
                    r.DrawBorder(track, _matrix, Vector4f(1.0f), visual._corner_radius, _resolved_style._focused._border_color);
                return;
            }
            if (const UIControlVisual *visual = GetCurrentVisual())
                r.DrawVisual(_arrange_rect, _matrix, *visual, this);
            const UIBrush *box_brush = &_resolved_style._unchecked;
            if (_is_checked)
                box_brush = &_resolved_style._checked;
            if (!IsInteractiveEnabled())
                box_brush = _is_checked ? &_resolved_style._disabled_mark : &_resolved_style._unchecked;
            else if (IsPressed())
                box_brush = _is_checked ? &_resolved_style._checked_pressed : &_resolved_style._unchecked_pressed;
            else if (IsHovered())
                box_brush = _is_checked ? &_resolved_style._checked_hovered : &_resolved_style._unchecked_hovered;
            Vector4f box_rect = {_content_rect.x, _content_rect.y, _resolved_style._box_size.x, _resolved_style._box_size.y};
            r.DrawQuad(box_rect,_matrix, *box_brush);
            if (_is_checked || _is_mixed)
            {
                const f32 width = box_rect.z * 0.28f;
                Vector4f fill_rect = {box_rect.x + width, box_rect.y + width, box_rect.z - width * 2.0f, box_rect.w - width * 2.0f};
                if (_is_mixed)
                {
                    fill_rect.y = box_rect.y + box_rect.w * 0.45f;
                    fill_rect.w = box_rect.w * 0.1f;
                }
                UIBrush mark;
                mark._type = EUIBrushType::kColor;
                mark._tint = _resolved_style._mark_color;
                r.DrawQuad(fill_rect, _matrix, mark);
            }
            if (IsFocused() && UIManager::Get() != nullptr && UIManager::Get()->IsFocusVisible())
            {
                const Color focus_color = _resolved_style._focused._border_color.a > 0.0f
                                              ? _resolved_style._focused._border_color
                                              : Color(0.18f, 0.52f, 0.86f, 1.0f);
                r.DrawBorder(_arrange_rect, _matrix, Vector4f(2.0f), Vector4f(3.0f), focus_color);
            }
        }
        Vector2f CheckBox::MeasureDesiredSize()
        {
            EnsureStyleResolved();
            Vector2f size = (_switch_appearance ? Vector2f(26.0f, 14.0f) : _resolved_style._box_size) +
                            Vector2f(_padding._l + _padding._r, _padding._t + _padding._b);
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                size.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                size.y = GetSlot()->_size.y;
            return size;
        }
        void CheckBox::SetSwitchAppearance(bool enabled)
        {
            if (_switch_appearance == enabled)
                return;
            _switch_appearance = enabled;
            InvalidateLayout();
            InvalidatePaint();
        }
        void CheckBox::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }

        void CheckBox::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
            {
                const UICheckBoxStyle *theme_style = context._theme->FindCheckBoxStyle(_style_id);
                if (theme_style)
                    _resolved_style = *theme_style;
                else
                    _resolved_style = context._theme->_check_box_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_style = s_default_theme._check_box_style;
            }
            _style_override.ApplyTo(_resolved_style);
            _padding = _resolved_style._padding;
        }
        const UIControlVisual *CheckBox::GetVisual(EUIVisualState state) const
        {
            switch (state)
            {
                case EUIVisualState::kHovered:
                    return &_resolved_style._hovered;
                case EUIVisualState::kPressed:
                    return &_resolved_style._pressed;
                case EUIVisualState::kFocused:
                    return &_resolved_style._focused;
                case EUIVisualState::kDisabled:
                    return &_resolved_style._disabled;
                default:
                    return &_resolved_style._normal;
            }
        }
        void CheckBox::SetMixed(bool mixed)
        {
            if (_is_mixed == mixed)
                return;
            _is_mixed = mixed;
            InvalidatePaint();
        }
        void CheckBox::SetChecked(bool is_checked, bool notify)
        {
            if (_is_checked == is_checked && !_is_mixed)
                return;
            _is_mixed = false;
            _is_checked = is_checked;
            InvalidatePaint();
            if (notify)
                _on_click_delegate.Invoke(_is_checked);
        }
#pragma endregion

#pragma region Border
        Border::Border() : UIElement("Border")
        {
            _on_child_add += [this](UIElement* child) {
                if (_children.size() > 1)
                {
                    LOG_ERROR("Border({}) can only have one child",_name);
                    _children.erase(_children.end() - 1);
                }
            };
        }

        void Border::Thickness(f32 thickness)
        {
            Thickness(Vector4f{thickness});
        }

        void Border::Thickness(Vector4f ltrb)
        {
            if (_thickness == ltrb)
                return;
            _thickness = ltrb;
            SetPadding(Padding(_thickness));
            InvalidateStyle();
            InvalidateLayout();
        }

        void Border::CornerRadius(f32 radius)
        {
            CornerRadius(Vector4f{radius});
        }

        void Border::CornerRadius(Vector4f radius)
        {
            if (_corner_radius == radius)
                return;
            _corner_radius = radius;
            InvalidateStyle();
        }

        void Border::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
            {
                const UIBorderStyle *style = _style_id.empty() ? &context._theme->_border_style :
                    context._theme->FindBorderStyle(_style_id);
                if (style != nullptr)
                    _resolved_visual = style->_visual;
                else
                    _resolved_visual = context._theme->_border_style._visual;
            }
            else
            {
                _resolved_visual._background = ColorBrush(_bg_color);
                _resolved_visual._border_color = _border_color;
                _resolved_visual._border_width = _thickness;
                _resolved_visual._corner_radius = _corner_radius;
            }
            _style_override.ApplyTo(_resolved_visual);
            const Padding &current_padding = SlotPadding();
            const bool has_explicit_content_padding = current_padding._l != _thickness.x ||
                                                       current_padding._t != _thickness.y ||
                                                       current_padding._r != _thickness.z ||
                                                       current_padding._b != _thickness.w;
            if (!has_explicit_content_padding)
                SetPadding(Padding(_resolved_visual._border_width));
        }

        void Border::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }

        const UIControlVisual *Border::GetVisual(EUIVisualState state) const
        {
            return &_resolved_visual;
        }

        void Border::RenderImpl(UIRenderer &r)
        {
            const UIBrush &bg = _resolved_visual._background;
            Color border = _resolved_visual._border_color;
            Vector4f corner_radius = _resolved_visual._corner_radius;
            const Vector4f thickness = _resolved_visual._border_width;
            const bool has_thickness = thickness.x > 0.0f || thickness.y > 0.0f || thickness.z > 0.0f || thickness.w > 0.0f;
            if (has_thickness)
            {
                r.DrawBorder(_arrange_rect, _matrix, thickness, corner_radius, border);
                Vector4f inner_radius = Max(corner_radius - Vector4f{
                    std::max(thickness.x, thickness.y), std::max(thickness.y, thickness.z),
                    std::max(thickness.z, thickness.w), std::max(thickness.w, thickness.x)}, Vector4f::kZero);
                if (bg._type != EUIBrushType::kNone && bg._tint.a > 0.0f)
                    r.DrawQuad(_content_rect, _matrix, r.ResolveBackdropBrush(this, bg), inner_radius);
            }
            else if (bg._type != EUIBrushType::kNone && bg._tint.a > 0.0f)
                r.DrawQuad(_content_rect, _matrix, r.ResolveBackdropBrush(this, bg), corner_radius);

            if (!_children.empty())
                _children[0]->Render(r);
        }


        Vector2f Border::MeasureDesiredSize()
        {
            return MeasureDesiredSize(-1.0f);
        }
        Vector2f Border::MeasureDesiredSize(f32 available_width)
        {
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed) available_width = GetSlot()->_size.x;
            Vector2f desired_size = GetSlot()->_size;
            if (!_children.empty() && !_children[0]->IsLayoutCollapsed())
            {
                const auto &slot = _children[0]->GetSlotAs<LinearSlot>();
                f32 child_width = -1.0f;
                if (slot._size_policy_h == ESizePolicy::kFixed) child_width = std::max(0.0f, slot._size.x);
                else if (slot._size_policy_h == ESizePolicy::kFill && available_width >= 0.0f)
                    child_width = std::max(0.0f, available_width - _padding._l - _padding._r - slot._margin._l - slot._margin._r);
                Vector2f child_desired_size = _children[0]->MeasureDesiredSize(child_width);
                if (slot._size_policy_h == ESizePolicy::kFixed)
                    child_desired_size.x = std::max(0.0f, slot._size.x);
                if (slot._size_policy_v == ESizePolicy::kFixed)
                    child_desired_size.y = std::max(0.0f, slot._size.y);
                if (GetSizePolicy(this, true) != ESizePolicy::kFixed)
                    desired_size.x = child_desired_size.x + slot._margin._l + slot._margin._r +
                                     _padding._l + _padding._r;
                if (GetSizePolicy(this, false) != ESizePolicy::kFixed)
                    desired_size.y = child_desired_size.y + slot._margin._t + slot._margin._b +
                                     _padding._t + _padding._b;
                return desired_size;
            }
            if (GetSizePolicy(this, true) != ESizePolicy::kFixed)
                desired_size.x = 40.0f;
            if (GetSizePolicy(this, false) != ESizePolicy::kFixed)
                desired_size.y = 20.0f;
            return desired_size;
        }

        void Border::MeasureAndArrange(f32 dt)
        {
            if (!_children.empty() && !_children[0]->IsLayoutCollapsed())
            {
                const auto &slot = _children[0]->GetSlotAs<LinearSlot>();
                const f32 available_width = std::max(0.0f, _content_rect.z - slot._margin._l - slot._margin._r);
                const f32 available_height = std::max(0.0f, _content_rect.w - slot._margin._t - slot._margin._b);
                const f32 child_width = slot._size_policy_h == ESizePolicy::kFixed ? std::max(0.0f, slot._size.x) :
                    (slot._size_policy_h == ESizePolicy::kFill ? available_width : -1.0f);
                Vector2f desired_size = _children[0]->MeasureDesiredSize(child_width);
                if (slot._size_policy_h == ESizePolicy::kFill)
                    desired_size.x = available_width;
                else if (slot._size_policy_h == ESizePolicy::kFixed)
                    desired_size.x = std::max(0.0f, slot._size.x);
                if (slot._size_policy_v == ESizePolicy::kFill)
                    desired_size.y = available_height;
                else if (slot._size_policy_v == ESizePolicy::kFixed)
                    desired_size.y = std::max(0.0f, slot._size.y);
                f32 x = _padding._l + slot._margin._l;
                if (slot._use_border_alignment && slot._cross_align == EAlignment::kCenter)
                    x += (available_width - desired_size.x) * 0.5f;
                else if (slot._use_border_alignment && slot._cross_align == EAlignment::kRight)
                    x += available_width - desired_size.x;
                _children[0]->Arrange(x, _padding._t + slot._margin._t, desired_size.x, desired_size.y);
            }
        }
        void Border::PostDeserialize()
        {
            SetPadding(Padding(_thickness));
            InvalidateLayout();
        }
        void Border::OnPropertyChanged(const PropertyInfo &prop)
        {
            UIElement::OnPropertyChanged(prop);
            const String &name = prop.Name();
            if (name == "_thickness")
            {
                SetPadding(Padding(_thickness));
                InvalidateLayout();
            }
        }
        Ref<UISlot> Border::CreateSlotForChild()
        {
            return MakeRef<LinearSlot>();
        }
#pragma endregion

#pragma region InputBlock
        InputBlock::InputBlock(const String &content) : UIElement("InputBlock")
        {
            SetFocusable(true);
            _is_selecting = false;
            _on_focus_gained += [this]()
            {
                FillCursorOffsetTable();
                KeepCursorVisible();
            };
            SetContent(content);
            OnTextInput() += [this](UIEvent &e)
            {
                if (!IsFocused() || e._text.empty())
                    return;
                String text = StripNonPrintableText(e._text);
                if (text.empty())
                    return;
                InsertText(text);
                e._is_handled = true;
            };
            OnKeyDown() += [this](UIEvent &e)
            {
                if (!IsFocused())
                    return;
                const bool is_ctrl_down = Input::IsKeyDown(EKey::kCONTROL) || Input::IsKeyDown(EKey::kLCONTROL) ||
                                          Input::IsKeyDown(EKey::kRCONTROL);
                const bool is_shift_down = Input::IsKeyDown(EKey::kSHIFT) || Input::IsKeyDown(EKey::kLSHIFT) ||
                                           Input::IsKeyDown(EKey::kRSHIFT);
                const bool is_alt_down = Input::IsKeyDown(EKey::kALT);
                auto has_selection = (_select_start != _select_end);
                auto sb = std::min(_select_start, _select_end);
                auto se = std::max<u32>(_select_start, _select_end);

                if (is_ctrl_down && e._key_code == EKey::kA)
                {
                    _select_start = 0u;
                    _select_end = (u32) _content.size();
                    _cursor_pos = _select_end;
                    KeepCursorVisible();
                    e._is_handled = true;
                    return;
                }

                if (is_ctrl_down && e._key_code == EKey::kC)
                {
                    CopySelectedTextToClipboard();
                    e._is_handled = true;
                    return;
                }

                if (is_ctrl_down && e._key_code == EKey::kV)
                {
                    PasteFromClipboard();
                    e._is_handled = true;
                    return;
                }

                if (e._key_code == EKey::kBACK)
                {
                    String new_content = _content;
                    bool content_changed = false;
                    if (has_selection)
                    {
                        // 删除选区
                        new_content.erase(sb, se - sb);
                        _cursor_pos = sb;
                        ClearSelection();
                        content_changed = true;
                    }
                    else if (_cursor_pos > 0 && !new_content.empty())
                    {
                        const u32 previous_pos = PreviousUtf8Boundary(new_content, _cursor_pos);
                        new_content.erase(previous_pos, _cursor_pos - previous_pos);
                        _cursor_pos = previous_pos;
                        content_changed = true;
                    }
                    if (content_changed)
                        SetContent(new_content);
                    CommitEdit(false);
                }
                else if (e._key_code == EKey::kDELETE)
                {
                    String new_content = _content;
                    bool content_changed = false;
                    if (has_selection)
                    {
                        new_content.erase(sb, se - sb);
                        _cursor_pos = sb;
                        ClearSelection();
                        content_changed = true;
                    }
                    else if (_cursor_pos < new_content.size() && !new_content.empty())
                    {
                        const u32 next_pos = NextUtf8Boundary(new_content, _cursor_pos);
                        new_content.erase(_cursor_pos, next_pos - _cursor_pos);
                        content_changed = true;
                    }
                    if (content_changed)
                        SetContent(new_content);
                    CommitEdit(false);
                }
                else if (e._key_code == EKey::kLEFT)
                {
                    if (!_is_editing)
                        return;
                    if (is_alt_down && is_shift_down)
                    {
                        if (!has_selection)
                            _select_start = _cursor_pos;
                        if (_cursor_pos > 0)
                            _cursor_pos = PreviousUtf8Boundary(_content, _cursor_pos);
                        _select_end = _cursor_pos;
                    }
                    else if (has_selection)
                    {
                        // 光标跳到选区起点，并清除选区
                        _cursor_pos = sb;
                        ClearSelection();
                    }
                    else if (_cursor_pos > 0)
                        _cursor_pos = PreviousUtf8Boundary(_content, _cursor_pos);
                }
                else if (e._key_code == EKey::kRIGHT)
                {
                    if (!_is_editing)
                        return;
                    if (is_alt_down && is_shift_down)
                    {
                        if (!has_selection)
                            _select_start = _cursor_pos;
                        if (_cursor_pos < _content.size())
                            _cursor_pos = NextUtf8Boundary(_content, _cursor_pos);
                        _select_end = _cursor_pos;
                    }
                    else if (has_selection)
                    {
                        _cursor_pos = se;
                        ClearSelection();
                    }
                    else if (_cursor_pos < _content.size())
                        _cursor_pos = NextUtf8Boundary(_content, _cursor_pos);
                }
                else if (e._key_code == EKey::kRETURN)
                {
                    _on_submit_delegate.Invoke(_content);
                    CommitEdit();
                    _is_selecting = false;
                    _is_drag_adjusting = false;
                    _cursor_visible = false;
                    _cursor_timer = 0.0f;
                    UIManager::Get()->ClearFocus(this);
                    Application::Get().SetCursor(ECursorType::kArrow);
                    InvalidatePaint();
                }
                else if (e._key_code == EKey::kUP || e._key_code == EKey::kDOWN || e._key_code == EKey::kTAB || e._key_code == EKey::kESCAPE)
                {
                    return;
                }
                else
                {
                    if (_is_editing && e._key_code == EKey::kSPACE)
                        e._is_handled = true;
                    return;
                }

                e._is_handled = true;
                _cursor_pos = ClampUtf8Boundary(_content, _cursor_pos);
                KeepCursorVisible();
            };

            OnMouseDown() += [this](UIEvent &e)
            {
                if (e._key_code == EKey::kRBUTTON)
                {
                    Vector<MenuEntry> entries;
                    MenuEntry copy;
                    copy._label = "Copy";
                    copy._on_click = [this]() { CopySelectedTextToClipboard(); };
                    copy._is_enabled = HasTextSelection();
                    entries.push_back(std::move(copy));
                    MenuEntry paste;
                    paste._label = "Paste";
                    paste._on_click = [this]() { PasteFromClipboard(); };
                    entries.push_back(std::move(paste));
                    MenuEntry select_all;
                    select_all._label = "Select All";
                    select_all._on_click = [this]() { SelectAllText(); };
                    entries.push_back(std::move(select_all));
                    Menu::ShowAt(e._mouse_position, entries);
                    e._is_handled = true;
                    return;
                }
                if (e._key_code == EKey::kLBUTTON)
                {
                    if (IsNumeric(_content))
                    {
                        _is_drag_candidate = true;
                        _drag_start_value = std::stod(_content);
                        _drag_start_x = e._mouse_position.x;
                    }
                    _is_selecting = true;
                    _select_start = IndexFromMouseX(e._mouse_position.x);
                    _select_end = _select_start;
                    _cursor_pos = _select_end;
                    KeepCursorVisible();
                }
                _is_editing = true;
            };
            OnMouseClick() += [this](UIEvent &e)
            {
                if (e._key_code == EKey::kLBUTTON)
                {
                    _cursor_pos = _select_end;
                    KeepCursorVisible();
                }
            };
            OnMouseUp() += [this](UIEvent &e)
            {
                if (e._key_code == EKey::kLBUTTON)
                {
                    _is_selecting = false;
                    _is_drag_adjusting = false;
                    _is_drag_candidate = false;
                    Application::Get().SetCursor(ECursorType::kArrow);
                    KeepCursorVisible();
                }
            };
            OnMouseMove() += [this](UIEvent &e)
            {
                constexpr f32 kDragStartThreshold = 3.0f;
                if (_is_drag_candidate && std::abs(e._mouse_position.x - _drag_start_x) >= kDragStartThreshold)
                {
                    _is_drag_candidate = false;
                    _is_drag_adjusting = true;
                    _is_selecting = false;
                    _is_editing = false;
                }
                if (_is_drag_adjusting)
                {
                    const f32 delta = std::trunc(e._mouse_position.x - _drag_start_x);
                    const f64 new_value = _drag_start_value + delta * _drag_step;
                    const String new_content = _is_integer_mode
                                                   ? std::format("{}", static_cast<i64>(std::llround(new_value)))
                                                   : std::format("{}", static_cast<f32>(new_value));
                    if (_content != new_content)
                    {
                        SetContent(new_content);
                        _cursor_pos = (u32) new_content.size();
                    }
                    Application::Get().SetCursor(ECursorType::kSizeEW);
                    return;
                }
                if (_is_selecting)// 鼠标左键按下中
                {
                    const u32 select_end = IndexFromMouseX(e._mouse_position.x);
                    if (_select_end != select_end)
                    {
                        _select_end = select_end;
                        _cursor_pos = _select_end;
                        KeepCursorVisible();
                    }
                }
                if (IsNumeric(_content))
                {
                    Application::Get().SetCursor(ECursorType::kSizeEW);
                }
            };
            OnMouseExit() += [this](UIEvent &e)
            {
                if (!_is_drag_adjusting)
                    Application::Get().SetCursor(ECursorType::kArrow);
            };
            OnMouseDoubleClick() += [this](UIEvent &e)
            {
                if (e._key_code == EKey::kLBUTTON)
                {
                    _select_start = 0u;
                    _select_end = (u32) _content.size();
                    _cursor_pos = _select_end;
                    _is_selecting = false;
                    KeepCursorVisible();
                }
            };
            _on_focus_lost += [this]()
            {
                CommitEdit();
                _is_selecting = false;
                _is_drag_adjusting = false;
                _is_drag_candidate = false;
                _cursor_visible = false;
                _cursor_timer = 0.0f;
                _cursor_hold_timer = 0.0f;
                InvalidatePaint();
            };
            _is_selecting = false;
        }

        InputBlock::InputBlock() : InputBlock("placeholder")
        {
            
        }
        void InputBlock::Update(f32 dt)
        {
            UIElement::Update(dt);
            const f32 pixel_ratio = GetOwningWidget() != nullptr ? GetOwningWidget()->ContentScale() : 1.0f;
            if (!NearbyEqual(pixel_ratio, _cursor_pixel_ratio))
                _is_need_recalc_offset_table = true;
            if (_is_need_recalc_offset_table)
            {
                FillCursorOffsetTable();
            }
            if (IsFocused())// 只有获得焦点才需要闪烁
            {
                if (_cursor_hold_timer > 0.0f)
                {
                    _cursor_hold_timer = std::max(0.0f, _cursor_hold_timer - dt);
                    _cursor_timer = 0.0f;
                    if (!_cursor_visible)
                    {
                        _cursor_visible = true;
                        InvalidatePaint();
                    }
                }
                else
                {
                    _cursor_timer += dt;
                    if (_cursor_timer >= _blink_interval)// 比如 0.5 秒
                    {
                        _cursor_visible = !_cursor_visible;// 翻转显示状态
                        _cursor_timer = 0.0f;
                        InvalidatePaint();
                    }
                }
            }
            else
            {
                if (_cursor_visible)
                {
                    _cursor_visible = false;// 失去焦点时隐藏光标
                    InvalidatePaint();
                }
                _cursor_timer = 0.0f;
                _cursor_hold_timer = 0.0f;
            }
        }

        void InputBlock::SetContent(const String& content, bool trigger_event)
        {
            if (_content == content)
                return;
            _content = content;
            _cursor_pos = ClampUtf8Boundary(_content, _cursor_pos);
            ClearSelection();
            _is_need_recalc_offset_table = true;
            InvalidateLayout();
            InvalidatePaint();
            if (trigger_event)
                _on_content_changed_delegate.Invoke(content);
        }

        void InputBlock::InsertText(const String &text)
        {
            if (text.empty())
                return;
            String new_content = _content;
            const u32 begin = std::min(_select_start, _select_end);
            const u32 end = std::max(_select_start, _select_end);
            if (begin != end)
            {
                new_content.erase(begin, end - begin);
                _cursor_pos = begin;
            }
            new_content.insert(_cursor_pos, text);
            _cursor_pos += static_cast<u32>(text.size());
            _cursor_pos = ClampUtf8Boundary(new_content, _cursor_pos);
            ClearSelection();
            SetContent(new_content);
            CommitEdit(false);
        }

        void InputBlock::SelectAllText()
        {
            _select_start = 0u;
            _select_end = static_cast<u32>(_content.size());
            _cursor_pos = _select_end;
            _is_editing = true;
            KeepCursorVisible();
        }

        void InputBlock::CopySelectedTextToClipboard() const
        {
            if (!HasTextSelection())
                return;
            const u32 begin = std::min(_select_start, _select_end);
            const u32 end = std::max(_select_start, _select_end);
            Clipboard::SetText(_content.substr(begin, end - begin));
        }

        void InputBlock::PasteFromClipboard()
        {
            const String clipboard_text = Clipboard::GetText();
            if (clipboard_text.empty())
                return;
            String normalized;
            normalized.reserve(clipboard_text.size());
            for (const char character: clipboard_text)
                normalized += (character == '\r' || character == '\n') ? ' ' : character;
            const String pasted = StripNonPrintableText(normalized);
            if (pasted.empty())
                return;
            const u32 begin = std::min(_select_start, _select_end);
            const u32 end = std::max(_select_start, _select_end);
            String new_content = _content;
            if (HasTextSelection())
            {
                new_content.erase(begin, end - begin);
                _cursor_pos = begin;
            }
            new_content.insert(_cursor_pos, pasted);
            _cursor_pos += static_cast<u32>(pasted.size());
            ClearSelection();
            SetContent(new_content);
            CommitEdit(false);
        }

        void InputBlock::SetCursorToEnd()
        {
            _cursor_pos = static_cast<u32>(_content.size());
            _select_start = _cursor_pos;
            _select_end = _cursor_pos;
            _is_selecting = false;
            _is_editing = true;
            KeepCursorVisible();
        }

        void InputBlock::RenderImpl(UIRenderer &r)
        {
            if (_is_need_recalc_offset_table)
                FillCursorOffsetTable();
            const UIControlVisual *visual = GetCurrentVisual();
            const f32 font_height = _resolved_style._font_size;
            if (visual)
                r.DrawVisual(_arrange_rect, _matrix, *visual, this);
            const bool show_placeholder = _content.empty() && !IsFocused();
            const auto text_layout = TextRenderer::BuildLayout(show_placeholder ? _placeholder : _content,
                                                              Vector2f::kZero, font_height,
                                                              TextRenderer::GetFont(_resolved_style._font_role),
                                                              Vector2f::kOne,
                                                              GetOwningWidget() != nullptr ?
                                                                  GetOwningWidget()->ContentScale() : 1.0f);
            const Vector4f text_visual_bounds = TextRenderer::CalculateTextVisualBounds(text_layout);
            const f32 visual_height = text_visual_bounds.w > 0.0f ? text_visual_bounds.w : font_height;
            const f32 line_y = _content_rect.y + (_content_rect.w - visual_height) * 0.5f;
            const f32 caret_height = std::min(_content_rect.w, std::max(font_height, visual_height));
            const f32 caret_y = _content_rect.y + (_content_rect.w - caret_height) * 0.5f;
            const f32 text_x = _content_rect.x + TextOffsetX(text_layout._size.x);
            const Vector2f text_pos = {text_x, line_y - text_visual_bounds.y};
            if (IsFocused() && _select_start != _select_end && !_cursor_offsets.empty())
            {
                const u32 max_offset_index = static_cast<u32>(_cursor_offsets.size() - 1u);
                const u32 select_start = std::min(Utf8BoundaryIndex(_content, _select_start), max_offset_index);
                const u32 select_end = std::min(Utf8BoundaryIndex(_content, _select_end), max_offset_index);
                f32 start_offset = select_start == 0u ? 0.0f : _cursor_offsets[select_start];
                f32 end_offset = select_end == 0u ? 0.0f : _cursor_offsets[select_end];
                UIBrush selection;
                selection._tint = _resolved_style._selection_color;
                r.DrawQuad({text_x + start_offset, caret_y, end_offset - start_offset, caret_height}, _matrix, selection);
            }
            const Color text_color = show_placeholder ? _resolved_style._disabled._content_color :
                                     (visual ? visual->_content_color : Colors::kWhite);
            r.DrawTextLayout(text_layout, text_pos, _matrix, font_height, text_color, Vector2f::kOne,
                             TextRenderer::GetFont(_resolved_style._font_role));
            UIBrush caret;
            caret._tint = Color(_resolved_style._caret_color.x, _resolved_style._caret_color.y, _resolved_style._caret_color.z,
                                (f32) _cursor_visible);
            if (IsFocused() && !_is_selecting && !_cursor_offsets.empty())
            {
                const u32 cursor_pos = std::min(Utf8BoundaryIndex(_content, _cursor_pos),
                                                static_cast<u32>(_cursor_offsets.size() - 1u));
                r.DrawQuad({text_x + (cursor_pos == 0u ? 1.0f : _cursor_offsets[cursor_pos]), caret_y,
                            _resolved_style._caret_width, caret_height}, _matrix, caret);
            }
        }
        void InputBlock::FillCursorOffsetTable()
        {
            if (_content.empty())
            {
                _cursor_offsets = {1.0f};
                _cursor_pos = _select_start = _select_end = 0u;
                _text_rect_size = {0.0f,0.0f};
                _is_numeric = true;
                _is_need_recalc_offset_table = false;
                return;
            }
            if (_content_rect.w <= 4.0)
            {
                // Focus or SelectAll may run before the first arrange; keep the request pending.
                LOG_DEBUG("InputBlock({}) waits for a laid-out content rect before cursor offsets", _name);
                return;
            }
            _cursor_offsets.clear();
            _cursor_offsets.reserve(_content.size() + 1);
            _cursor_offsets.push_back(1.0f);
            EnsureStyleResolved();
            const f32 font_height = _resolved_style._font_size;
            auto font = TextRenderer::GetFont(_resolved_style._font_role);
            _cursor_pixel_ratio = GetOwningWidget() != nullptr ? GetOwningWidget()->ContentScale() : 1.0f;
            const auto layout = TextRenderer::BuildLayout(_content, Vector2f::kZero, font_height, font,
                                                          Vector2f::kOne, _cursor_pixel_ratio);
            for (u32 i = 0u; i < _content.size();)
            {
                i = NextUtf8Boundary(_content, i);
                const f32 offset = layout._raster_size ? layout._caret_positions[i].x :
                    TextRenderer::CalculateTextSize(_content.substr(0u, i), font_height, font,
                                                    Vector2f::kOne, _cursor_pixel_ratio).x;
                _cursor_offsets.push_back(offset + 1.0f);
            }
            _cursor_pos = ClampUtf8Boundary(_content, _cursor_pos);
            _text_rect_size = layout._size;
            _is_numeric = IsNumeric(_content);
            // A style/font metrics refresh must not discard the user's selection.
            _select_start = ClampUtf8Boundary(_content, _select_start);
            _select_end = ClampUtf8Boundary(_content, _select_end);
            _is_need_recalc_offset_table = false;
        }
        f32 InputBlock::TextOffsetX(f32 text_width) const
        {
            return _text_right_aligned ? std::max(0.0f, _content_rect.z - text_width - _resolved_style._caret_width) : 0.0f;
        }

        u32 InputBlock::IndexFromMouseX(f32 x)
        {
            const f32 scale_x = std::max(std::abs(_scale.x), 0.0001f);
            f32 local_x = (x - GetContentRect().x) / scale_x - TextOffsetX(_text_rect_size.x);

            if (_cursor_offsets.empty())
                return 0u;
            // 先处理边界，避免越界访问
            if (local_x <= _cursor_offsets.front())
                return 0u;
            if (local_x >= _cursor_offsets.back())
                return static_cast<u32>(_content.size());
            // 找到第一个 >= localX 的位置（右候选）
            auto it = std::lower_bound(_cursor_offsets.begin(), _cursor_offsets.end(), local_x);
            u64 hi = static_cast<u64>(std::distance(_cursor_offsets.begin(), it));

            // safety: 如果 it == begin 已处理，it == end 已处理
            u64 lo = hi - 1;

            f32 left = _cursor_offsets[lo];
            f32 right = _cursor_offsets[hi];

            // 选离鼠标最近的索引；相等时选择左边（<=），
            // 如果想偏向右边，把 <= 改成 <。
            const u32 boundary_index = ((local_x - left) <= (right - local_x)) ? static_cast<u32>(lo) : static_cast<u32>(hi);
            return Utf8BoundaryAt(_content, boundary_index);
        }

        void InputBlock::CommitEdit(bool is_finish_edit)
        {
            _is_editing = !is_finish_edit;
            if (_log_committed_edits)
                LOG_INFO("Committed edit({}): {}",_name, _content);
        }

        void InputBlock::KeepCursorVisible()
        {
            _cursor_visible = true;
            _cursor_timer = 0.0f;
            _cursor_hold_timer = kCaretHoldDuration;
            InvalidatePaint();
        }

        Vector2f InputBlock::MeasureDesiredSize()
        {
            EnsureStyleResolved();
            Vector2f size = _resolved_style._min_size;
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                size.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                size.y = GetSlot()->_size.y;
            return size;
        }
        void InputBlock::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }

        void InputBlock::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
            {
                const UIInputStyle *theme_style = context._theme->FindInputStyle(_style_id);
                if (theme_style)
                    _resolved_style = *theme_style;
                else
                    _resolved_style = context._theme->_input_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_style = s_default_theme._input_style;
            }
            _style_override.ApplyTo(_resolved_style);
            _padding = _resolved_style._padding;
            _is_need_recalc_offset_table = true;
        }
        const UIControlVisual *InputBlock::GetVisual(EUIVisualState state) const
        {
            switch (state)
            {
                case EUIVisualState::kHovered:
                    return &_resolved_style._hovered;
                case EUIVisualState::kFocused:
                    return &_resolved_style._focused;
                case EUIVisualState::kDisabled:
                    return &_resolved_style._disabled;
                default:
                    return &_resolved_style._normal;
            }
        }
        void InputBlock::OnPropertyChanged(const PropertyInfo &prop)
        {
            UIElement::OnPropertyChanged(prop);
            if (prop.Name() == "_content")
            {
                _is_need_recalc_offset_table = true;
                InvalidateLayout();
            }
        }

#pragma endregion

#pragma region Image
        Image::Image() : UIElement("Image")
        {
        }
        Image::Image(Render::Texture *texture) : UIElement("Image")
        {
            SetTexture(texture);
        }
        void Image::ResolveStyle(const UIStyleContext &context)
        {
            _resolved_visual._background = UIBrush{};
            _resolved_visual._background._type = EUIBrushType::kColor;
            _resolved_visual._background._tint = Colors::kTransparent;
            _resolved_visual._content_color = _tint_color;
            _style_override.ApplyTo(_resolved_visual);
        }

        const UIControlVisual *Image::GetVisual(EUIVisualState state) const
        {
            return &_resolved_visual;
        }

        void Image::RenderImpl(UIRenderer &r)
        {
            // Draw background / border from resolved style
            r.DrawVisual(_arrange_rect, _matrix, _resolved_visual, this);
            // Draw the texture on top
            ImageDrawOptions opts;
            opts._transform = _matrix;
            opts._uv_rect = _uv_rect;
            opts._tint = _resolved_visual._content_color;
            opts._size_override = _tex_size;
            opts._corner_radius = _resolved_visual._corner_radius;
            r.DrawImage(_texture, _content_rect, opts);
        }
        Vector2f Image::MeasureDesiredSize()
        {
            Vector2f size = Max(_tex_size, {32.0f, 32.0f});
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                size.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                size.y = GetSlot()->_size.y;
            return size;
        }
        void Image::SetTexture(Render::Texture *tex)
        {
            if (_texture == tex)
                return;
            const auto snapshot = tex ? std::dynamic_pointer_cast<Render::Texture>(tex->SharedFromThis()) : nullptr;
            AssetResidencyPin pin;
            if (auto *resources = AssetSystem::TryGet(); resources && snapshot)
                pin = resources->PinAsset(resources->GetAssetGuid(snapshot.get()));
            _texture_snapshot = snapshot;
            _texture_pin = std::move(pin);
            _texture = tex;
            Vector2f old_tex_size = _tex_size;
            if (_texture)
            {
                _tex_size = {(f32) _texture->Width(), (f32) _texture->Height()};
            }
            else
            {
                _tex_size = Vector2f::kZero;
            }
            if (!NearbyEqual(old_tex_size, _tex_size))
                InvalidateLayout();
            InvalidatePaint();
        }
        void Image::PostDeserialize()
        {
            if (!_texture_guid.empty())
            {
                const Guid guid(_texture_guid);
                auto &resources = AssetSystem::Get();
                Ref<Texture2D> texture = guid.IsEmpty() ? nullptr : resources.GetHandle<Texture2D>(guid).ResolveMutableSnapshot();
                // Asset integration plans this as Required; direct authoring deserialization may still load on the owner.
                if (!texture && !guid.IsEmpty())
                    texture = resources.LoadSnapshot<Texture2D>(guid);
                if (texture == nullptr)
                    LOG_ERROR("Image '{}' texture asset '{}' failed to load", Name(), _texture_guid);
                SetTexture(texture.get());
            }
        }
        void Image::OnPropertyChanged(const PropertyInfo &prop)
        {
            UIElement::OnPropertyChanged(prop);
            if (prop.Name() == "_texture_guid")
                PostDeserialize();
        }
#pragma endregion

#pragma region ProgressBar
        ProgressBar::ProgressBar() : UIElement("ProgressBar")
        {
            // Read-only display control: it must not steal clicks from sibling HUD controls.
            _is_hit_test_visible = false;
            _background._type = EUIBrushType::kColor;
            _background._tint = Color(0.10f, 0.11f, 0.13f, 1.0f);
            _fill._type = EUIBrushType::kColor;
            _fill._tint = Color(0.18f, 0.52f, 0.86f, 1.0f);
        }

        void ProgressBar::SetValue(f32 value)
        {
            const f32 normalized = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
            if (NearbyEqual(_value, normalized))
                return;
            _value = normalized;
            // Value changes only affect the fill quad; do not force a layout or tree rebuild.
            InvalidatePaint();
        }

        void ProgressBar::SetDirection(EProgressDirection direction)
        {
            if (_direction == direction)
                return;
            _direction = direction;
            InvalidatePaint();
        }

        void ProgressBar::SetFillBrush(const UIBrush &brush)
        {
            _fill = brush;
            ResolveBrushTexture(_fill, _fill_texture);
            InvalidatePaint();
        }

        void ProgressBar::SetBackgroundBrush(const UIBrush &brush)
        {
            _background = brush;
            ResolveBrushTexture(_background, _background_texture);
            InvalidatePaint();
        }

        void ProgressBar::ResolveBrushTexture(UIBrush &brush, Ref<Render::Texture2D> &texture_ref) const
        {
            texture_ref.reset();
            brush._texture = nullptr;
            if (brush._type == EUIBrushType::kColor || brush._type == EUIBrushType::kNone || brush._texture_guid.empty())
                return;
            auto &resources = AssetSystem::Get();
            const Guid guid(brush._texture_guid);
            texture_ref = resources.GetHandle<Render::Texture2D>(guid).ResolveMutableSnapshot();
            // Widget integration receives prepared dependencies; dynamic brush setters retain their normal owner load.
            if (!texture_ref)
                texture_ref = resources.LoadSnapshot<Render::Texture2D>(guid);
            if (texture_ref == nullptr)
            {
                LOG_ERROR("ProgressBar '{}' brush texture asset '{}' failed to load", Name(), brush._texture_guid);
                return;
            }
            brush._texture = texture_ref.get();
        }

        void ProgressBar::PostDeserialize()
        {
            UIElement::PostDeserialize();
            if (!std::isfinite(_value))
                _value = 0.0f;
            _value = std::clamp(_value, 0.0f, 1.0f);
            ResolveBrushTexture(_background, _background_texture);
            ResolveBrushTexture(_fill, _fill_texture);
        }

        void ProgressBar::OnPropertyChanged(const PropertyInfo &prop)
        {
            UIElement::OnPropertyChanged(prop);
            const String &name = prop.Name();
            if (name == "_value")
            {
                if (!std::isfinite(_value))
                    _value = 0.0f;
                _value = std::clamp(_value, 0.0f, 1.0f);
                InvalidatePaint();
            }
            else if (name == "_direction" || name == "_corner_radius")
            {
                InvalidatePaint();
            }
            else if (name == "_background" || name == "_fill")
            {
                PostDeserialize();
                InvalidatePaint();
            }
        }

        Vector4f ProgressBar::ResolveFillRect() const
        {
            const f32 clamped_value = std::isfinite(_value) ? std::clamp(_value, 0.0f, 1.0f) : 0.0f;
            Vector4f rect = _content_rect;
            switch (_direction)
            {
                case EProgressDirection::kRightToLeft:
                    rect.x += rect.z * (1.0f - clamped_value);
                    rect.z *= clamped_value;
                    break;
                case EProgressDirection::kBottomToTop:
                    rect.y += rect.w * (1.0f - clamped_value);
                    rect.w *= clamped_value;
                    break;
                case EProgressDirection::kTopToBottom:
                    rect.w *= clamped_value;
                    break;
                case EProgressDirection::kLeftToRight:
                default:
                    rect.z *= clamped_value;
                    break;
            }
            return rect;
        }

        void ProgressBar::RenderImpl(UIRenderer &r)
        {
            if (_background._type != EUIBrushType::kNone && _background._tint.a > 0.0f)
                r.DrawQuad(_content_rect, _matrix, _background, _corner_radius);
            if (_value <= 0.0f || _fill._type == EUIBrushType::kNone || _fill._tint.a <= 0.0f)
                return;
            r.DrawQuad(ResolveFillRect(), _matrix, _fill, _corner_radius);
        }

        Vector2f ProgressBar::MeasureDesiredSize()
        {
            Vector2f size{120.0f, 14.0f};
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                size.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                size.y = GetSlot()->_size.y;
            return size;
        }
#pragma endregion
    }// namespace UI
}
