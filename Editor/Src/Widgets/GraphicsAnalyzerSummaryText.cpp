#include "Widgets/GraphicsAnalyzerSummaryText.h"

#include "UI/TextRenderer.h"
#include "UI/Widget.h"
#include <algorithm>
#include <vector>

namespace Ailu::Editor
{
    GraphicsAnalyzerSummaryText::GraphicsAnalyzerSummaryText()
    {
        SetFontRole(UI::EUIFontRole::kMonospace);
        FontSize(11.0f);
        SetWantsMouseEvents(true);
    }

    GraphicsAnalyzerSummaryText::~GraphicsAnalyzerSummaryText() = default;

    void GraphicsAnalyzerSummaryText::SetText(const String &full_details, bool trigger_event)
    {
        (void)trigger_event;
        SetSummary(full_details.substr(0u, full_details.find(" | ")), full_details);
    }

    void GraphicsAnalyzerSummaryText::SetSummary(const String &caption, const String &details)
    {
        if (_caption != caption)
        {
            _caption = caption;
            std::replace(_caption.begin(), _caption.end(), '\n', ' ');
            _summary_width = -1.0f;
            RefreshSummary();
        }
        _details = details;
        SetTooltip(_summary_active ? _details : String{});
    }

    void GraphicsAnalyzerSummaryText::SetSummaryActive(bool active)
    {
        _summary_active = active;
        SetTooltip(active ? _details : String{});
    }

    f32 GraphicsAnalyzerSummaryText::MeasureWidth(const String &text) const
    {
        const f32 scale = GetOwningWidget() ? GetOwningWidget()->ContentScale() : 1.0f;
        return UI::TextRenderer::CalculateTextSize(text, FontSize(), UI::TextRenderer::GetFont(FontRole()), Vector2f::kOne, scale).x;
    }

    void GraphicsAnalyzerSummaryText::RefreshSummary()
    {
        const f32 width = std::max(0.0f, _content_rect.z);
        const auto font_revision = UI::TextRenderer::FontRevision();
        if (_summary_width == width && _font_revision == font_revision) return;
        _summary_width = width;
        _font_revision = font_revision;
        String caption = _caption;
        if (width > 0.0f && MeasureWidth(caption) > width)
        {
            const String suffix = "...";
            const f32 suffix_width = MeasureWidth(suffix);
            std::vector<size_t> boundaries{0u};
            for (size_t index = 1u; index < caption.size(); ++index)
                if ((static_cast<u8>(caption[index]) & 0xc0u) != 0x80u) boundaries.push_back(index);
            boundaries.push_back(caption.size());
            size_t low = 0u, high = boundaries.size() - 1u;
            while (low < high)
            {
                const size_t middle = low + (high - low + 1u) / 2u;
                if (MeasureWidth(caption.substr(0u, boundaries[middle])) + suffix_width <= width) low = middle;
                else high = middle - 1u;
            }
            caption = suffix_width <= width ? caption.substr(0u, boundaries[low]) + suffix : String{};
        }
        else if (width <= 0.0f) caption.clear();
        UI::Text::SetText(caption, false);
    }

    Vector2f GraphicsAnalyzerSummaryText::MeasureDesiredSize()
    {
        return {std::min(MeasureWidth(_caption), std::max(0.0f, _content_rect.z)), 24.0f};
    }
    Vector2f GraphicsAnalyzerSummaryText::MeasureDesiredSize(f32 available_width)
    {
        auto desired = MeasureDesiredSize();
        if (available_width >= 0.0f) desired.x = std::min(desired.x, available_width);
        return desired;
    }

    void GraphicsAnalyzerSummaryText::PostArrange() { RefreshSummary(); }
}
