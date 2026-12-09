#pragma once

#include "Framework/Common/KeyCode.h"
#include "UI/UIFramework.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxEditorTimeline.h"

#include <cmath>
#include <stdexcept>

namespace Ailu::Tests::VfxEditorTimelineSmoke
{
    // Runs only inside the initialized private Editor harness. Public Arrange/HitTest/OnEvent paths;
    // synthetic UI dispatch, with no Win32 or physical-input acceptance claim and no simulation/render work.
    inline Vector<String> Run()
    {
        auto require = [](bool condition, const char *message)
        {
            if (!condition)
            {
                throw std::runtime_error(String("VfxEditorTimelineSmoke: ") + message);
            }
        };
        auto *manager = UI::UIManager::Get();
        require(manager != nullptr, "UIManager must already be initialized");
        UI::UIElement *previous_focus = manager->GetFocusedElement();
        struct FocusRestore
        {
            UI::UIManager *_manager;
            UI::UIElement *_previous;
            ~FocusRestore() { _manager->SetFocus(_previous); }
        } focus_restore{manager, previous_focus};
        Editor::VfxEditorTimeline timeline;
        VfxEffectDesc description;
        auto &emitter = description._emitters.front();
        emitter._start_delay = 0.2f;
        emitter._duration = 1.0f;
        emitter._initialize._lifetime = {0.5f, 0.5f};
        emitter._emission._bursts = {{0.0f, 5u}, {0.25f, 7u}, {0.6f, 11u}, {0.6f, 13u}};
        require(ValidateVfxEffect(description), "fixture must obey the actual VfxCodec, including equal-time bursts");
        timeline.SetDescription(description);
        timeline.EnsureStyleResolved();
        timeline.Arrange(0.0f, 0.0f, 900.0f, 160.0f);
        timeline.Update(0.0f);
        u32 seek_calls = 0u;
        u32 timing_calls = 0u;
        u32 burst_calls = 0u;
        f64 sought_time = -1.0;
        f32 start_delay = -1.0f;
        f32 duration = -1.0f;
        Vector<VfxBurstDesc> changed_bursts;
        timeline._on_seek = [&](f64 time)
        {
            ++seek_calls;
            sought_time = time;
        };
        timeline._on_timing_changed = [&](Guid id, f32 delay, f32 emission_duration)
        {
            require(id == emitter._id, "timing callback must identify the fixture emitter");
            ++timing_calls;
            start_delay = delay;
            duration = emission_duration;
        };
        timeline._on_bursts_changed = [&](Guid id, Vector<VfxBurstDesc> bursts)
        {
            require(id == emitter._id, "burst callback must identify the fixture emitter");
            ++burst_calls;
            changed_bursts = std::move(bursts);
        };
        auto dispatch = [&](UI::UIEvent::EType type, Vector2f point, u32 key = 0u)
        {
            UI::UIEvent event{};
            event._type = type;
            event._mouse_position = point;
            event._key_code = key;
            event._target = &timeline;
            event._current_target = &timeline;
            if (type == UI::UIEvent::EType::kMouseDown)
            {
                require(timeline.HitTest(point) == &timeline, "drag must begin on the arranged native timeline");
            }
            timeline.OnEvent(event);
        };
        auto down = [&](Vector2f point) { dispatch(UI::UIEvent::EType::kMouseDown, point, EKey::kLBUTTON); };
        auto move = [&](Vector2f point)
        {
            dispatch(UI::UIEvent::EType::kMouseMove, point);
            timeline.Update(0.0f);
        };
        auto up = [&](Vector2f point) { dispatch(UI::UIEvent::EType::kMouseUp, point, EKey::kLBUTTON); };
        auto reset = [&]
        {
            timeline.SetDescription(description);
            seek_calls = timing_calls = burst_calls = 0u;
            sought_time = -1.0;
            start_delay = duration = -1.0f;
            changed_bursts.clear();
        };
        // Calibrate time-to-position through real public seek events, rather than reading private zoom/header state.
        down({300.0f, 12.0f});
        up({300.0f, 12.0f});
        const f64 first_time = sought_time;
        down({500.0f, 12.0f});
        up({500.0f, 12.0f});
        require(seek_calls == 2u && first_time > 0.0 && sought_time > first_time, "public ruler seek must support position calibration");
        const f64 pixels_per_second = 200.0 / (sought_time - first_time);
        const f64 time_origin_x = 300.0 - first_time * pixels_per_second;
        auto point_at = [&](f64 time, f32 y)
        {
            return Vector2f(static_cast<f32>(time_origin_x + time * pixels_per_second), y);
        };
        // Track contracts: 24-unit ruler, burst head in the upper row, timing handles in its lower half.
        constexpr f32 kBurstHeadY = 28.0f;
        constexpr f32 kTimingHandleY = 40.0f;
        auto valid_bursts = [&]
        {
            auto candidate = description;
            candidate._emitters.front()._emission._bursts = changed_bursts;
            return ValidateVfxEffect(candidate);
        };
        Vector<String> checks;

        reset();
        down(point_at(0.2, kBurstHeadY));
        move(point_at(0.45, kBurstHeadY));
        move(point_at(0.75, kBurstHeadY));
        require(burst_calls == 0u && seek_calls == 0u && timing_calls == 0u, "burst moves must remain local, including overlapping start-edge hit");
        up(point_at(0.75, kBurstHeadY));
        require(burst_calls == 1u && seek_calls == 0u && timing_calls == 0u, "burst release must call only the burst callback once");
        require(changed_bursts.size() == 4u && changed_bursts[0]._count == 7u && changed_bursts[1]._count == 5u &&
                        std::abs(changed_bursts[1]._time - 0.55f) < 0.0001f && changed_bursts[2]._count == 11u && changed_bursts[3]._count == 13u &&
                        valid_bursts(),
                "crossing another burst must stably sort and preserve every count in a validator-legal list");
        up(point_at(0.75, kBurstHeadY));
        require(burst_calls == 1u, "duplicate mouse-up must not resubmit a completed drag");
        checks.push_back("Timeline public UI events: burst moves are local, release submits once and crossing preserves sorted counts");

        reset();
        down(point_at(0.8, kBurstHeadY));
        move(point_at(-0.1, kBurstHeadY));
        up(point_at(-0.1, kBurstHeadY));
        require(burst_calls == 1u && changed_bursts.size() == 4u && changed_bursts[0]._time == 0.0f && changed_bursts[1]._time == 0.0f &&
                        changed_bursts[0]._count == 5u && changed_bursts[1]._count == 11u && changed_bursts[2]._count == 7u &&
                        changed_bursts[3]._count == 13u && valid_bursts(),
                "equal-time bursts must remain separate and retain stable relative order, including clamped zero time");
        checks.push_back("Timeline equal-time burst drag: independent entries and stable tie order survive without merging");

        reset();
        down(point_at(0.2, kBurstHeadY));
        move(point_at(2.2, kBurstHeadY));
        require(burst_calls == 0u, "out-of-range burst move must not commit");
        up(point_at(2.2, kBurstHeadY));
        require(burst_calls == 1u && changed_bursts.size() == 4u && changed_bursts.back()._count == 5u &&
                        changed_bursts.back()._time < emitter._duration && changed_bursts.back()._time >= 0.0f &&
                        changed_bursts.back()._time == std::nextafter(emitter._duration, 0.0f) && valid_bursts(),
                "duration-end burst drag must clamp to the last legal float strictly below duration");
        checks.push_back("Timeline burst boundary: captured out-of-bounds release stays in the validator half-open duration interval");

        reset();
        down(point_at(0.45, kBurstHeadY));
        move(point_at(0.65, kBurstHeadY));
        dispatch(UI::UIEvent::EType::kKeyDown, point_at(0.65, kBurstHeadY), EKey::kESCAPE);
        up(point_at(0.65, kBurstHeadY));
        require(burst_calls == 0u && timing_calls == 0u && seek_calls == 0u, "Escape must cancel burst draft without any release callback");
        checks.push_back("Timeline Escape cancels a changed burst draft without seek, timing or burst publication");

        reset();
        down(point_at(0.45, kBurstHeadY));
        move(point_at(0.65, kBurstHeadY));
        timeline.SetPressed(false);
        timeline.Update(0.0f);
        up(point_at(0.65, kBurstHeadY));
        require(burst_calls == 0u && timing_calls == 0u && seek_calls == 0u, "lost press/capture must cancel without publication");
        checks.push_back("Timeline public pressed-state loss cancels a burst draft without publication");

        reset();
        down(point_at(0.5, 12.0f));
        move(point_at(0.7, 12.0f));
        require(seek_calls == 0u && timing_calls == 0u && burst_calls == 0u, "ruler moves must not launch seek jobs");
        up(point_at(0.7, 12.0f));
        require(seek_calls == 1u && std::abs(sought_time - 0.7) < 0.0001 && timing_calls == 0u && burst_calls == 0u,
                "ruler mouse-up must issue exactly one requested seek");
        checks.push_back("Timeline ruler uses a local cursor and submits one seek only on release");

        reset();
        down(point_at(0.2, kTimingHandleY));
        move(point_at(0.3, kTimingHandleY));
        require(timing_calls == 0u, "start-edge moves must remain local");
        up(point_at(0.3, kTimingHandleY));
        require(timing_calls == 1u && std::abs(start_delay - 0.3f) < 0.0001f && duration == emitter._duration &&
                        burst_calls == 0u && seek_calls == 0u,
                "lower start edge must remain draggable beneath an overlapping zero-time burst head");
        reset();
        down(point_at(1.2, kTimingHandleY));
        move(point_at(0.4, kTimingHandleY));
        up(point_at(0.4, kTimingHandleY));
        auto duration_candidate = description;
        duration_candidate._emitters.front()._duration = duration;
        require(timing_calls == 1u && start_delay == emitter._start_delay && duration > 0.6f && duration < emitter._duration &&
                        burst_calls == 0u && seek_calls == 0u && ValidateVfxEffect(duration_candidate),
                "duration edge must preserve the final same-time burst pair inside its half-open window");
        checks.push_back("Timeline start/duration edges remain independently draggable and clamp around existing burst events");

        return checks;
    }
}// namespace Ailu::Tests::VfxEditorTimelineSmoke
