#pragma once

#include "UI/Basic.h"

namespace Ailu::Editor
{
    // Compact Editor presentation; native UIElement/Tooltip owns hover details and lifecycle.
    class GraphicsAnalyzerSummaryText final : public UI::Text
    {
    public:
        GraphicsAnalyzerSummaryText();
        ~GraphicsAnalyzerSummaryText() override;
        void SetText(const String &full_details, bool trigger_event = true);
        void SetSummary(const String &caption, const String &details);
        const String &GetDetails() const { return _details; }
        void SetSummaryActive(bool active);
        Vector2f MeasureDesiredSize() override;
        Vector2f MeasureDesiredSize(f32 available_width) override;

    private:
        void PostArrange() override;
        void RefreshSummary();
        f32 MeasureWidth(const String &text) const;

        String _caption;
        String _details;
        f32 _summary_width = -1.0f;
        u64 _font_revision = ~u64(0u);
        bool _summary_active = true;
    };
}
