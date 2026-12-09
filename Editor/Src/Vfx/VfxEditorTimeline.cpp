#include "Vfx/VfxEditorTimeline.h"

#include "Framework/Common/Input.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace Ailu::Editor
{
    namespace
    {
        constexpr f32 kRulerHeight = 24.0f;
        constexpr f32 kTrackHeight = 24.0f;
        constexpr f32 kLegendHeight = 20.0f;
        constexpr f64 kMaxSeekTime = 30.0;

        UI::UIBrush Brush(Color color)
        {
            UI::UIBrush brush;
            brush._tint = color;
            return brush;
        }

        Vector4f ClipRect(Vector4f rect, const Matrix4x4f &matrix)
        {
            const Vector3f corners[] = {{rect.x, rect.y, 0.0f},
                                        {rect.x + rect.z, rect.y, 0.0f},
                                        {rect.x, rect.y + rect.w, 0.0f},
                                        {rect.x + rect.z, rect.y + rect.w, 0.0f}};
            Vector2f minimum = TransformCoord(matrix, corners[0]).xy;
            Vector2f maximum = minimum;
            for (const auto &corner: corners)
            {
                const Vector2f point = TransformCoord(matrix, corner).xy;
                minimum.x = std::min(minimum.x, point.x);
                minimum.y = std::min(minimum.y, point.y);
                maximum.x = std::max(maximum.x, point.x);
                maximum.y = std::max(maximum.y, point.y);
            }
            return {minimum.x, minimum.y, maximum.x - minimum.x, maximum.y - minimum.y};
        }
    }// namespace

    VfxEditorTimeline::VfxEditorTimeline() : UI::UIElement("VfxTimeline")
    {
        SetWantsMouseEvents(true);
        SetFocusable(true);
        SetTooltip("Drag ruler/body to seek on release (30s limit). Drag burst heads to move their time; lower emission edges adjust start/duration. "
                   "Wheel: zoom. Shift+wheel: pan time. Ctrl+wheel: scroll emitters. Escape: cancel.");
        OnMouseDown() += [this](UI::UIEvent &event)
        {
            if (event._key_code != EKey::kLBUTTON || !IsInteractiveEnabled())
            {
                return;
            }
            const Vector2f local = TransformCoord(_inv_matrix, {event._mouse_position, 0.0f}).xy;
            if (local.x < _content_rect.x + HeaderWidth() || local.y >= _content_rect.y + _content_rect.w - kLegendHeight)
            {
                return;
            }
            RequestFocus();
            _dragging = true;
            _drag_mode = EDragMode::kSeek;
            _drag_origin_x = local.x;
            const f32 track_y = local.y - _content_rect.y - kRulerHeight + _scroll_y;
            if ((_on_timing_changed || _on_bursts_changed) && local.y >= _content_rect.y + kRulerHeight && track_y >= 0.0f)
            {
                const size_t index = static_cast<size_t>(track_y / kTrackHeight);
                const f32 row_y = track_y - static_cast<f32>(index) * kTrackHeight;
                if (index < _tracks.size() && row_y >= 0.0f && row_y <= 21.0f)
                {
                    const auto &track = _tracks[index];
                    // Burst heads win overlapping hits. Lower edge handles remain available for zero-time bursts.
                    if (_on_bursts_changed && row_y <= 10.0f)
                    {
                        f32 nearest = 6.0f;
                        for (size_t burst_index = 0u; burst_index < track._bursts.size(); ++burst_index)
                        {
                            const f32 distance = std::abs(local.x - TimeToX(static_cast<f64>(track._start_delay) + track._bursts[burst_index]._time));
                            if (distance < nearest)
                            {
                                nearest = distance;
                                _burst_index = burst_index;
                                _drag_mode = EDragMode::kBurst;
                            }
                        }
                        if (_drag_mode == EDragMode::kBurst)
                        {
                            _timing_track = index;
                            _timing_start_delay = track._start_delay;
                            _timing_duration = track._duration;
                            _burst_draft = track._bursts;
                        }
                    }
                    const f32 start_distance = std::abs(local.x - TimeToX(track._start_delay));
                    const f32 end_distance = std::abs(local.x - TimeToX(static_cast<f64>(track._start_delay) + track._duration));
                    if (_drag_mode != EDragMode::kBurst && _on_timing_changed && row_y >= 3.0f && std::min(start_distance, end_distance) <= 6.0f)
                    {
                        _timing_track = index;
                        _timing_start_delay = track._start_delay;
                        _timing_duration = track._duration;
                        _drag_mode = start_distance <= end_distance ? EDragMode::kStartDelay : EDragMode::kDuration;
                    }
                }
            }
            UpdateDrag(event._mouse_position);
            event._is_handled = true;
        };
        OnMouseMove() += [this](UI::UIEvent &event)
        {
            if (_dragging)
            {
                UpdateDrag(event._mouse_position);
                event._is_handled = true;
            }
        };
        OnMouseUp() += [this](UI::UIEvent &event)
        {
            if (event._key_code != EKey::kLBUTTON || !_dragging)
            {
                return;
            }
            UpdateDrag(event._mouse_position);
            const bool burst_drag = _drag_mode == EDragMode::kBurst;
            const bool timing_drag = _drag_mode == EDragMode::kStartDelay || _drag_mode == EDragMode::kDuration;
            const f64 requested_time = _cursor_time;
            const Guid emitter_id = timing_drag || burst_drag ? _tracks[_timing_track]._id : Guid::EmptyGuid();
            const bool timing_changed =
                    timing_drag && (_timing_start_delay != _tracks[_timing_track]._start_delay || _timing_duration != _tracks[_timing_track]._duration);
            const bool burst_changed = burst_drag && _burst_draft[_burst_index]._time != _tracks[_timing_track]._bursts[_burst_index]._time;
            const f32 start_delay = _timing_start_delay;
            const f32 duration = _timing_duration;
            Vector<VfxBurstDesc> bursts;
            if (burst_changed)
            {
                bursts = std::move(_burst_draft);
                // Equal-time bursts are legal independent events; preserve their counts and stable relative order.
                std::stable_sort(bursts.begin(), bursts.end(), [](const auto &left, const auto &right) { return left._time < right._time; });
            }
            _burst_draft.clear();
            _dragging = false;
            _drag_mode = EDragMode::kSeek;
            InvalidatePaint();
            event._is_handled = true;
            if (burst_changed && _on_bursts_changed)
            {
                _on_bursts_changed(emitter_id, std::move(bursts));
            }
            else if (timing_changed && _on_timing_changed)
            {
                _on_timing_changed(emitter_id, start_delay, duration);
            }
            else if (!timing_drag && !burst_drag && _on_seek)
            {
                _on_seek(requested_time);
            }
        };
        OnKeyDown() += [this](UI::UIEvent &event)
        {
            if (event._key_code == EKey::kESCAPE && _dragging)
            {
                CancelDrag();
                event._is_handled = true;
            }
        };
        OnCancel() += [this](UI::UIEvent &event)
        {
            if (_dragging)
            {
                CancelDrag();
                event._is_handled = true;
            }
        };
        OnMouseScroll() += [this](UI::UIEvent &event)
        {
            if (event._scroll_delta == 0.0f || !IsInteractiveEnabled())
            {
                return;
            }
            if (_dragging)
            {
                event._is_handled = true;
                return;
            }
            const f32 steps = event._scroll_delta / 120.0f;
            const bool shift = Input::IsKeyDown(EKey::kLSHIFT) || Input::IsKeyDown(EKey::kRSHIFT);
            const bool ctrl = Input::IsKeyDown(EKey::kLCONTROL) || Input::IsKeyDown(EKey::kRCONTROL) || Input::IsKeyDown(EKey::kCONTROL);
            if (ctrl)
            {
                _scroll_y -= steps * kTrackHeight;
            }
            else if (shift)
            {
                _view_start -= steps * 48.0 / _pixels_per_second;
            }
            else
            {
                const Vector2f local = TransformCoord(_inv_matrix, {event._mouse_position, 0.0f}).xy;
                const f64 anchor_x = std::clamp(local.x - _content_rect.x - HeaderWidth(), 0.0f, std::max(_content_rect.z - HeaderWidth(), 1.0f));
                const f64 anchor_time = _view_start + anchor_x / _pixels_per_second;
                _pixels_per_second = std::clamp(_pixels_per_second * std::pow(1.15f, steps), 0.00001f, 1600.0f);
                _view_start = anchor_time - anchor_x / _pixels_per_second;
                _fit_pending = false;
            }
            ClampView();
            InvalidatePaint();
            event._is_handled = true;
        };
    }

    void VfxEditorTimeline::SetDescription(const VfxEffectDesc &description)
    {
        CancelDrag();
        _tracks.clear();
        _max_time = 1.0;
        for (const auto &emitter: description._emitters)
        {
            Track track;
            track._id = emitter._id;
            track._name = emitter._name;
            track._start_delay = emitter._start_delay;
            track._duration = emitter._duration;
            track._max_lifetime = emitter._initialize._lifetime._max;
            track._enabled = emitter._enabled;
            track._loop = emitter._loop;
            track._bursts = emitter._emission._bursts;
            _max_time = std::max(_max_time, static_cast<f64>(track._start_delay) + track._duration + track._max_lifetime);
            _tracks.push_back(std::move(track));
        }
        ClampView();
        InvalidateLayout();
    }

    void VfxEditorTimeline::SetTime(f64 time)
    {
        if (!std::isfinite(time) || time == _time)
        {
            return;
        }
        _time = std::max(time, 0.0);
        if (!_dragging)
        {
            _cursor_time = _time;
        }
        InvalidatePaint();
    }

    Vector2f VfxEditorTimeline::MeasureDesiredSize()
    { return {480.0f, kRulerHeight + kLegendHeight + kTrackHeight * static_cast<f32>(std::max<size_t>(_tracks.size(), 1u))}; }

    void VfxEditorTimeline::Update(f32 dt)
    {
        UI::UIElement::Update(dt);
        if (_dragging && !IsPressed())
        {
            CancelDrag();
        }
    }

    void VfxEditorTimeline::PostArrange()
    {
        if (_fit_pending && _content_rect.z > HeaderWidth())
        {
            _pixels_per_second = static_cast<f32>((_content_rect.z - HeaderWidth()) / std::max(std::min(_max_time, kMaxSeekTime), 1.0));
            _fit_pending = false;
        }
        ClampView();
    }

    f32 VfxEditorTimeline::HeaderWidth() const { return std::min(156.0f, std::max(_content_rect.z * 0.3f, 0.0f)); }

    f64 VfxEditorTimeline::TimeAtPosition(Vector2f position) const
    {
        const Vector2f local = TransformCoord(_inv_matrix, {position, 0.0f}).xy;
        return std::clamp(_view_start + (local.x - _content_rect.x - HeaderWidth()) / _pixels_per_second, 0.0, kMaxSeekTime);
    }

    f32 VfxEditorTimeline::TimeToX(f64 time) const { return _content_rect.x + HeaderWidth() + static_cast<f32>((time - _view_start) * _pixels_per_second); }

    void VfxEditorTimeline::UpdateDrag(Vector2f position)
    {
        if (_drag_mode == EDragMode::kSeek)
        {
            _cursor_time = TimeAtPosition(position);
        }
        else
        {
            const Vector2f local = TransformCoord(_inv_matrix, {position, 0.0f}).xy;
            const f64 delta_time = static_cast<f64>(local.x - _drag_origin_x) / _pixels_per_second;
            const auto &track = _tracks[_timing_track];
            if (_drag_mode == EDragMode::kBurst)
            {
                const f64 maximum_time = std::max(0.0f, std::nextafter(track._duration, 0.0f));
                _burst_draft[_burst_index]._time =
                        static_cast<f32>(std::clamp(track._bursts[_burst_index]._time + delta_time, 0.0, maximum_time));
            }
            else if (_drag_mode == EDragMode::kStartDelay)
            {
                _timing_start_delay = static_cast<f32>(std::clamp(track._start_delay + delta_time, 0.0, 1000000.0));
            }
            else
            {
                // Shrinking cannot move the last authored burst outside its half-open emission window.
                f32 minimum_duration = std::numeric_limits<f32>::min();
                for (const auto &burst: track._bursts)
                {
                    minimum_duration = std::max(minimum_duration, std::nextafter(burst._time, std::numeric_limits<f32>::infinity()));
                }
                _timing_duration = static_cast<f32>(std::clamp(track._duration + delta_time, static_cast<f64>(minimum_duration), 1000000.0));
            }
        }
        InvalidatePaint();
    }

    void VfxEditorTimeline::CancelDrag()
    {
        if (_dragging)
        {
            _dragging = false;
            _drag_mode = EDragMode::kSeek;
            _burst_draft.clear();
            _cursor_time = _time;
            InvalidatePaint();
        }
    }

    void VfxEditorTimeline::ClampView()
    {
        const f64 visible_time = std::max(_content_rect.z - HeaderWidth(), 1.0f) / _pixels_per_second;
        _view_start = std::clamp(_view_start, 0.0, std::max(_max_time - visible_time, 0.0));
        const f32 body_height = std::max(_content_rect.w - kRulerHeight - kLegendHeight, 0.0f);
        _scroll_y = std::clamp(_scroll_y, 0.0f, std::max(static_cast<f32>(_tracks.size()) * kTrackHeight - body_height, 0.0f));
    }

    void VfxEditorTimeline::RenderImpl(UI::UIRenderer &renderer)
    {
        const auto *theme = GetTheme();
        const UI::UIColorTokens colors = theme != nullptr ? theme->_colors : UI::UIColorTokens{};
        auto *manager = UI::UIManager::Get();
        auto *body_font = manager != nullptr ? manager->GetFont(UI::EUIFontRole::kBody) : nullptr;
        auto *mono_font = manager != nullptr ? manager->GetFont(UI::EUIFontRole::kMonospace) : nullptr;
        const auto rect = _content_rect;
        const f32 header_width = HeaderWidth();
        const f32 body_height = std::max(rect.w - kRulerHeight - kLegendHeight, 0.0f);
        const f32 chart_width = std::max(rect.z - header_width, 0.0f);
        if (rect.z <= 0.0f || rect.w <= 0.0f)
        {
            return;
        }
        renderer.PushScissor(GetContentRect());
        renderer.DrawQuad(rect, _matrix, Brush(colors._surface));
        renderer.DrawQuad({rect.x, rect.y, rect.z, kRulerHeight}, _matrix, Brush(colors._surface_hovered));
        renderer.DrawText("Emitter", {rect.x + 6.0f, rect.y + 5.0f}, _matrix, 11.0f, colors._text_primary, Vector2f::kOne, body_font);
        const Vector4f chart_rect{rect.x + header_width, rect.y, chart_width, kRulerHeight + body_height};
        renderer.PushScissor(ClipRect(chart_rect, _matrix));
        const f64 minimum_step = 64.0 / _pixels_per_second;
        const f64 power = std::pow(10.0, std::floor(std::log10(std::max(minimum_step, 0.0001))));
        const f64 ruler_step = power * (minimum_step / power > 5.0 ? 10.0 : (minimum_step / power > 2.0 ? 5.0 : 2.0));
        const f64 visible_end = _view_start + chart_width / _pixels_per_second;
        const f64 first_tick = std::ceil(_view_start / ruler_step) * ruler_step;
        for (f64 tick = first_tick; tick <= visible_end + ruler_step * 0.01; tick += ruler_step)
        {
            const f32 x = TimeToX(tick);
            renderer.DrawLine({x, rect.y + kRulerHeight - 5.0f}, {x, rect.y + kRulerHeight + body_height}, _matrix, 1.0f, colors._border);
            const String label = ruler_step < 1.0 ? std::format("{:.2f}s", tick) : std::format("{:.0f}s", tick);
            renderer.DrawText(label, {x + 3.0f, rect.y + 4.0f}, _matrix, 10.0f, colors._text_primary, Vector2f::kOne, mono_font);
        }
        renderer.PopScissor();
        const Vector4f body_rect{rect.x, rect.y + kRulerHeight, rect.z, body_height};
        renderer.PushScissor(ClipRect(body_rect, _matrix));
        for (size_t index = 0u; index < _tracks.size(); ++index)
        {
            const f32 y = rect.y + kRulerHeight + static_cast<f32>(index) * kTrackHeight - _scroll_y;
            if (y + kTrackHeight < body_rect.y || y >= body_rect.y + body_height)
            {
                continue;
            }
            const auto &track = _tracks[index];
            const Color foreground = track._enabled ? colors._text_primary : colors._text_disabled;
            renderer.PushScissor(ClipRect({rect.x + 4.0f, y, std::max(header_width - 8.0f, 0.0f), kTrackHeight}, _matrix));
            const String label = track._name + (track._loop ? " (loop)" : "") + (track._enabled ? "" : " [off]");
            renderer.DrawText(label, {rect.x + 6.0f, y + 5.0f}, _matrix, 11.0f, foreground, Vector2f::kOne, body_font);
            renderer.PopScissor();
            renderer.PushScissor(ClipRect({rect.x + header_width, y, chart_width, kTrackHeight}, _matrix));
            const bool timing_draft = _dragging && (_drag_mode == EDragMode::kStartDelay || _drag_mode == EDragMode::kDuration) &&
                                      index == _timing_track;
            const f32 start_delay = timing_draft ? _timing_start_delay : track._start_delay;
            const f32 duration = timing_draft ? _timing_duration : track._duration;
            const f64 emission_end = static_cast<f64>(start_delay) + duration;
            const f32 start_x = std::clamp(TimeToX(start_delay), chart_rect.x, chart_rect.x + chart_width);
            const f32 end_x = std::clamp(TimeToX(emission_end), chart_rect.x, chart_rect.x + chart_width);
            const f32 drain_x = std::clamp(TimeToX(emission_end + track._max_lifetime), chart_rect.x, chart_rect.x + chart_width);
            const Color emission_color = track._enabled ? colors._accent : colors._text_disabled;
            renderer.DrawQuad({start_x, y + 6.0f, std::max(end_x - start_x, 0.0f), 12.0f}, _matrix, Brush(emission_color));
            renderer.DrawQuad({end_x, y + 10.0f, std::max(drain_x - end_x, 0.0f), 4.0f}, _matrix, Brush(foreground));
            if (_on_timing_changed)
            {
                for (const f32 edge_x: {TimeToX(start_delay), TimeToX(emission_end)})
                {
                    renderer.DrawLine({edge_x, y + 4.0f}, {edge_x, y + 20.0f}, _matrix, 2.0f, foreground);
                }
            }
            const auto &bursts = _dragging && _drag_mode == EDragMode::kBurst && index == _timing_track ? _burst_draft : track._bursts;
            for (const auto &burst: bursts)
            {
                const f32 x = TimeToX(static_cast<f64>(start_delay) + burst._time);
                renderer.DrawLine({x, y + 3.0f}, {x, y + 21.0f}, _matrix, 2.0f, foreground);
                renderer.DrawQuad({x - 3.0f, y + 1.0f, 6.0f, 6.0f}, _matrix, Brush(foreground));
            }
            renderer.PopScissor();
            renderer.DrawLine({rect.x, y + kTrackHeight}, {rect.x + rect.z, y + kTrackHeight}, _matrix, 1.0f, colors._border);
        }
        renderer.PopScissor();
        const f32 cursor_x = TimeToX(_dragging && _drag_mode == EDragMode::kSeek ? _cursor_time : _time);
        if (cursor_x >= chart_rect.x && cursor_x <= chart_rect.x + chart_width)
        {
            renderer.DrawLine({cursor_x, rect.y}, {cursor_x, rect.y + kRulerHeight + body_height}, _matrix, 2.0f, colors._accent);
        }
        renderer.DrawText("Solid: emission | Thin: max drain | Loop: first cycle", {rect.x + 6.0f, rect.y + rect.w - kLegendHeight + 3.0f}, _matrix, 10.0f,
                          colors._text_primary, Vector2f::kOne, body_font);
        if (IsFocused() && manager != nullptr && manager->IsFocusVisible())
        {
            renderer.DrawBox(rect.xy, rect.zw, _matrix, 1.0f, colors._accent);
        }
        renderer.PopScissor();
    }
}// namespace Ailu::Editor
