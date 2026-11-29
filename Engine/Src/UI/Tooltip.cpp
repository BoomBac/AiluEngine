#include "UI/Tooltip.h"

#include "Framework/Common/Window.h"
#include "Render/Texture.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/TextRenderer.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include <algorithm>
#include <functional>
#include <vector>

namespace Ailu::UI
{
    namespace
    {
        class TooltipFrame final : public Border
        {
        public:
            std::function<bool()> _validate;
            void Update(f32 dt) override
            {
                if (_validate && !_validate()) { SetVisibility(EVisibility::kHide); return; }
                Border::Update(dt);
            }
        };

        std::vector<size_t> TextBoundaries(const String &text)
        {
            std::vector<size_t> boundaries;
            for (size_t index = 0u; index < text.size(); ++index)
                if ((static_cast<u8>(text[index]) & 0xc0u) != 0x80u) boundaries.push_back(index);
            boundaries.push_back(text.size());
            return boundaries;
        }

        size_t FittingPrefix(const String &text, f32 width, const std::function<f32(const String &)> &measure)
        {
            const auto boundaries = TextBoundaries(text);
            size_t low = 0u, high = boundaries.size() - 1u;
            while (low < high)
            {
                const size_t middle = low + (high - low + 1u) / 2u;
                if (measure(text.substr(0u, boundaries[middle])) <= width) low = middle;
                else high = middle - 1u;
            }
            return boundaries[low];
        }

        String WrapDetails(String text, f32 width, const std::function<f32(const String &)> &measure)
        {
            String result;
            size_t start = 0u;
            do
            {
                const auto end = text.find('\n', start);
                String line = text.substr(start, end == String::npos ? String::npos : end - start);
                while (!line.empty() && measure(line) > width)
                {
                    size_t count = FittingPrefix(line, width, measure);
                    if (count == 0u)
                    {
                        const auto boundaries = TextBoundaries(line);
                        count = boundaries.size() > 1u ? boundaries[1u] : line.size();
                    }
                    const size_t space = line.rfind(' ', count - 1u);
                    if (space != String::npos && space > 0u) count = space + 1u;
                    result += line.substr(0u, count) + "\n";
                    line.erase(0u, count);
                }
                result += line;
                if (end == String::npos) break;
                result += '\n';
                start = end + 1u;
            } while (start <= text.size());
            return result;
        }
    }

    Tooltip::Tooltip(UIManager &manager) : _manager(manager) {}
    Tooltip::~Tooltip() { ResetAnchor(); RetireHiddenWidget(); }

    UIElement *Tooltip::FindAnchor(UIElement *hover_target) const
    {
        if (!hover_target || _manager._capture_target || _manager.GetModalPopupWidget()) return nullptr;
        auto *host = hover_target->GetOwningWidget();
        if (!host || !host->Parent() || host->_visibility != EVisibility::kVisible || !host->HasHoverPath()) return nullptr;
        if (host->Parent()->GetWidth() == 0u || host->Parent()->GetHeight() == 0u) return nullptr;
        if (const auto *popup = _manager.GetPopupWidget(); popup && host != popup) return nullptr;
        UIElement *anchor = nullptr;
        for (auto *element = hover_target; element != nullptr; element = element->GetParent())
        {
            if (element->_visibility != EVisibility::kVisible || !element->IsStateVisible()) return nullptr;
            if (!anchor && !element->GetTooltip().empty()) anchor = element;
        }
        return anchor;
    }

    bool Tooltip::IsAnchorValid() const
    {
        return _anchor && _anchor->GetOwningWidget() == _host && _host && _host->Parent() == _window &&
            FindAnchor(_manager._hover_target) == _anchor;
    }

    void Tooltip::ResetAnchor()
    {
        _anchor = nullptr;
        _host = nullptr;
        _window = nullptr;
        _hover_seconds = 0.0f;
        _shown_text.clear();
        if (_widget)
        {
            if (_widget->Root()) _widget->Root()->SetVisibility(EVisibility::kHide);
            _retire_widget = true;
        }
    }

    void Tooltip::RetireHiddenWidget()
    {
        if (!_retire_widget) return;
        _retire_widget = false;
        auto widget = std::move(_widget);
        if (!widget) return;
        // Only Update's final phase or UIManager shutdown calls this; destruction hooks never mutate an active Widget traversal.
        _manager.UnRegisterWidget(widget.get());
        widget->Destory();
    }

    void Tooltip::Update(UIElement *hover_target, f32 dt)
    {
        auto *anchor = FindAnchor(hover_target);
        auto *host = anchor ? anchor->GetOwningWidget() : nullptr;
        auto *window = host ? const_cast<Window *>(host->Parent()) : nullptr;
        if (anchor != _anchor || host != _host || window != _window) ResetAnchor();
        RetireHiddenWidget();
        if (!anchor) return;
        if (!_anchor) { _anchor = anchor; _host = host; _window = window; }
        _hover_seconds += std::max(0.0f, dt);
        if (_hover_seconds < 0.35f) return;
        if (!_widget) Show();
        if (_widget) Refresh();
    }

    f32 Tooltip::MeasureWidth(const String &text) const
    {
        return TextRenderer::CalculateTextSize(text, 11.0f, TextRenderer::GetFont(EUIFontRole::kMonospace), Vector2f::kOne,
            _host ? _host->ContentScale() : 1.0f).x;
    }

    void Tooltip::Show()
    {
        if (!IsAnchorValid() || !Render::RenderTexture::WindowBackBuffer(_window)) return;
        auto frame = MakeRef<TooltipFrame>();
        frame->SetStyleId("Popup");
        frame->SetHitTestVisible(false);
        auto *text = frame->AddChild<Text>();
        text->Name(_anchor->Name() + ".Details");
        text->SetFontRole(EUIFontRole::kMonospace);
        text->FontSize(11.0f);
        text->_vertical_align = EAlignment::kTop;
        text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill).Margin(Padding(8.0f));
        frame->_validate = [this]()
        {
            if (IsAnchorValid()) { Refresh(); return true; }
            ResetAnchor();
            return false;
        };
        _widget = MakeRef<Widget>();
        _widget->Name(_anchor->Name() + ".Tooltip");
        _widget->_is_receive_event = false;
        _widget->SetPopup(true); // Render passive hover help after window/Dock overlays, without joining the popup input stack.
        _widget->SetParent(_window);
        _widget->BindOutput(Render::RenderTexture::WindowBackBuffer(_window));
        _widget->AddToWidget(frame);
        _shown_text.clear();
        _shown_font_revision = ~u64(0u);
        Refresh();
        _manager.RegisterWidget(_widget);
        _manager.BringToFrontSilently(_widget.get());
    }

    void Tooltip::Refresh()
    {
        if (!IsAnchorValid()) { ResetAnchor(); return; }
        _widget->BindOutput(Render::RenderTexture::WindowBackBuffer(_window));
        // Hover help must remain readable over arbitrary preview colors, without sampling the window backdrop.
        UIBrush surface;
        surface._type = EUIBrushType::kColor;
        const auto *theme = _manager.GetTheme();
        surface._tint = theme ? theme->_colors._surface : UIColorTokens{}._surface;
        surface._tint.a = 1.0f;
        auto *frame = _widget->Root()->As<Border>();
        const auto &background = frame->GetStyleOverride()._background;
        if (background._type != surface._type || background._tint != surface._tint)
        {
            frame->GetStyleOverride().SetBackground(surface);
            frame->InvalidateStyle(EStyleInvalidation::kPaintOnly);
        }
        const auto anchor = _anchor->GetArrangeRect();
        const Vector2f window_size{static_cast<f32>(_window->GetWidth()), static_cast<f32>(_window->GetHeight())};
        const auto &details = _anchor->GetTooltip();
        const auto font_revision = TextRenderer::FontRevision();
        const f32 scale = _host->ContentScale();
        if (_shown_text == details && _shown_anchor == anchor && _shown_window == window_size &&
            _shown_scale == scale && _shown_font_revision == font_revision) return;
        _shown_text = details; _shown_anchor = anchor; _shown_window = window_size;
        _shown_scale = scale; _shown_font_revision = font_revision;
        const f32 text_width = std::max(16.0f, std::min(640.0f, window_size.x - 32.0f));
        const auto wrapped = WrapDetails(details, text_width, [this](const String &value) { return MeasureWidth(value); });
        const auto measured = TextRenderer::CalculateTextSize(wrapped, 11.0f, TextRenderer::GetFont(EUIFontRole::kMonospace), Vector2f::kOne, scale);
        // Border paints its content rectangle. Keep only its resolved border inset there; text spacing belongs to the child slot.
        _widget->Root()->EnsureStyleResolved();
        const auto &border_padding = _widget->Root()->SlotPadding();
        const Vector2f size{measured.x + 16.0f + border_padding._l + border_padding._r,
            measured.y + 16.0f + border_padding._t + border_padding._b};
        const auto anchor_position = _host->LocalToWindowPosition({anchor.x, anchor.y});
        auto position = _host->LocalToWindowPosition({anchor.x, anchor.y + anchor.w + 4.0f});
        if (position.y + size.y > window_size.y - 4.0f) position.y = anchor_position.y - size.y - 4.0f;
        position.x = std::clamp(position.x, 4.0f, std::max(4.0f, window_size.x - size.x - 4.0f));
        position.y = std::clamp(position.y, 4.0f, std::max(4.0f, window_size.y - size.y - 4.0f));
        _widget->Root()->ChildAt(0u)->As<Text>()->SetText(wrapped);
        _widget->SetPosition(position);
        _widget->SetSize(size);
    }

    void Tooltip::OnElementDestroying(UIElement *element)
    {
        for (auto *ancestor = _anchor; ancestor != nullptr; ancestor = ancestor->GetParent())
            if (ancestor == element) { ResetAnchor(); return; }
    }

    void Tooltip::OnWidgetUnregistering(Widget *widget)
    {
        if (_host == widget) ResetAnchor();
    }

    void Tooltip::OnWindowLostFocus(Window *window)
    {
        if (!window || _window == window || (_host && _host->InputWindow() == window)) ResetAnchor();
    }
}
