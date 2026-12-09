#pragma once

#include "UI/UIElement.h"
#include "Vfx/VfxTypes.h"

#include <functional>

namespace Ailu::Editor
{
    // Presentation only: dragging edits a local cursor/timing draft and submits one callback on release.
    class VfxEditorTimeline final : public UI::UIElement
    {
    public:
        VfxEditorTimeline();
        void SetDescription(const VfxEffectDesc &description);
        void SetTime(f64 time);
        f64 CurrentTime() const { return _time; }
        Vector2f MeasureDesiredSize() override;
        void Update(f32 dt) override;

        std::function<void(f64)> _on_seek;
        std::function<void(Guid, f32, f32)> _on_timing_changed;
        std::function<void(Guid, Vector<VfxBurstDesc>)> _on_bursts_changed;

    protected:
        void RenderImpl(UI::UIRenderer &renderer) override;
        void PostArrange() override;

    private:
        struct Track
        {
            Guid _id;
            String _name;
            f32 _start_delay = 0.0f;
            f32 _duration = 0.0f;
            f32 _max_lifetime = 0.0f;
            bool _enabled = true;
            bool _loop = false;
            Vector<VfxBurstDesc> _bursts;
        };

        enum class EDragMode : u8
        {
            kSeek,
            kStartDelay,
            kDuration,
            kBurst
        };

        f32 HeaderWidth() const;
        f64 TimeAtPosition(Vector2f position) const;
        f32 TimeToX(f64 time) const;
        void UpdateDrag(Vector2f position);
        void CancelDrag();
        void ClampView();

        Vector<Track> _tracks;
        f64 _time = 0.0;
        f64 _cursor_time = 0.0;
        f64 _max_time = 1.0;
        f64 _view_start = 0.0;
        f32 _pixels_per_second = 100.0f;
        f32 _scroll_y = 0.0f;
        EDragMode _drag_mode = EDragMode::kSeek;
        size_t _timing_track = 0u;
        f32 _drag_origin_x = 0.0f;
        f32 _timing_start_delay = 0.0f;
        f32 _timing_duration = 0.0f;
        size_t _burst_index = 0u;
        Vector<VfxBurstDesc> _burst_draft;
        bool _dragging = false;
        bool _fit_pending = true;
    };
}// namespace Ailu::Editor
