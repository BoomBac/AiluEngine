#include "UI/Animation/UIAnimationSystem.h"
#include "UI/UIElement.h"
#include <chrono>
#include <cmath>
#include <limits>

namespace Ailu::UI
{
    namespace
    {
        f64 Ease(f64 t, EUIEase ease)
        {
            switch (ease)
            {
                case EUIEase::kInQuad: return t * t;
                case EUIEase::kOutCubic: return 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
                case EUIEase::kInOutCubic:
                    return t < 0.5 ? 4.0 * t * t * t : 1.0 - std::pow(-2.0 * t + 2.0, 3.0) * 0.5;
                default: return t;
            }
        }

        bool IsFinite(Vector2f value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y);
        }
    }

    UIAnimationSystem::~UIAnimationSystem()
    {
        Shutdown();
    }

    UIAnimationHandle UIAnimationSystem::To(UIElement *target, EUIAnimProperty property, Vector2f to, f32 duration,
                                             EUIEase ease, std::function<void()> completed)
    {
        if (property != EUIAnimProperty::kTranslationOffset && property != EUIAnimProperty::kScaleMultiplier)
            return {};
        return Start(target, property, to, duration, ease, std::move(completed));
    }

    UIAnimationHandle UIAnimationSystem::To(UIElement *target, EUIAnimProperty property, f32 to, f32 duration,
                                             EUIEase ease, std::function<void()> completed)
    {
        if (property != EUIAnimProperty::kRotationOffset)
            return {};
        return Start(target, property, {to, 0.0f}, duration, ease, std::move(completed));
    }

    UIAnimationHandle UIAnimationSystem::Start(UIElement *target, EUIAnimProperty property, Vector2f to, f32 duration,
                                                EUIEase ease, std::function<void()> completed)
    {
        if (_is_shutdown || _is_clearing || target == nullptr || target->GetOwningWidget() == nullptr || !IsFinite(to) || !std::isfinite(duration) ||
            static_cast<u8>(ease) > static_cast<u8>(EUIEase::kInOutCubic))
            return {};
        Vector2f from;
        switch (property)
        {
            case EUIAnimProperty::kTranslationOffset: from = target->GetAnimatedTranslationOffset(); break;
            case EUIAnimProperty::kScaleMultiplier: from = target->GetAnimatedScaleMultiplier(); break;
            default: from = {target->GetAnimatedRotationOffset(), 0.0f}; break;
        }
        UIAnimationHandle replaced;
        for (const u32 active_slot : _active_slots)
        {
            const auto &active = _slots[active_slot];
            if (active._target == target && active._property == property)
            {
                replaced = {active_slot, active._generation};
                break;
            }
        }
        u32 slot;
        if (_free_slots.empty())
        {
            if (_slots.size() >= std::numeric_limits<u32>::max())
                return {};
            slot = static_cast<u32>(_slots.size());
            _slots.emplace_back();
        }
        else
        {
            slot = _free_slots.back();
            _free_slots.pop_back();
        }
        auto &instance = _slots[slot];
        instance._target = target;
        instance._property = property;
        instance._ease = ease;
        instance._from = from;
        instance._to = to;
        instance._elapsed = 0.0;
        instance._duration = std::max(0.0, static_cast<f64>(duration));
        instance._completed = std::move(completed);
        instance._active_index = _active_slots.size();
        _active_slots.push_back(slot);
        const UIAnimationHandle handle{slot, instance._generation};
        // Track the replacement before releasing captures: their destructors may detach/destroy the target,
        // clear the system, or replace this new instance again. The lifetime hooks can then retire it safely.
        Cancel(replaced);
        if (!IsPlaying(handle))
            return handle;
        if (duration <= 0.0f)
            Complete(handle);
        return handle;
    }

    bool UIAnimationSystem::IsPlaying(UIAnimationHandle handle) const
    {
        return handle._slot < _slots.size() && _slots[handle._slot]._target != nullptr &&
               _slots[handle._slot]._generation == handle._generation;
    }

    void UIAnimationSystem::Present(const Instance &instance, Vector2f value)
    {
        switch (instance._property)
        {
            case EUIAnimProperty::kTranslationOffset: instance._target->SetAnimatedTranslationOffset(value); break;
            case EUIAnimProperty::kScaleMultiplier: instance._target->SetAnimatedScaleMultiplier(value); break;
            case EUIAnimProperty::kRotationOffset: instance._target->SetAnimatedRotationOffset(value.x); break;
        }
    }

    void UIAnimationSystem::Release(u32 slot, bool completed)
    {
        auto &instance = _slots[slot];
        auto callback = std::move(instance._completed);
        if (completed && callback)
            _completions.push_back({instance._target, instance._property, std::move(callback)});
        const size_t index = instance._active_index;
        _active_slots[index] = _active_slots.back();
        _slots[_active_slots[index]]._active_index = index;
        _active_slots.pop_back();
        instance._target = nullptr;
        // Exhausted generations retire the slot instead of making an ancient handle valid again.
        if (instance._generation != std::numeric_limits<u64>::max())
        {
            ++instance._generation;
            _free_slots.push_back(slot);
        }
    }

    bool UIAnimationSystem::Cancel(UIAnimationHandle handle)
    {
        if (!IsPlaying(handle))
            return false;
        Release(handle._slot, false);
        return true;
    }

    bool UIAnimationSystem::Complete(UIAnimationHandle handle)
    {
        if (!IsPlaying(handle))
            return false;
        Present(_slots[handle._slot], _slots[handle._slot]._to);
        Release(handle._slot, true);
        return true;
    }

    void UIAnimationSystem::CancelProperty(UIElement *target, EUIAnimProperty property)
    {
        for (size_t i = 0u; i < _active_slots.size();)
        {
            const u32 slot = _active_slots[i];
            if (_slots[slot]._target == target && _slots[slot]._property == property)
                Release(slot, false);
            else
                ++i;
        }
    }

    void UIAnimationSystem::CancelAll(UIElement *target)
    {
        for (size_t i = 0u; i < _active_slots.size();)
        {
            const u32 slot = _active_slots[i];
            if (_slots[slot]._target == target)
                Release(slot, false);
            else
                ++i;
        }
        for (auto &completion : _completions)
            if (completion._target == target)
                completion._target = nullptr;
    }

    void UIAnimationSystem::CancelWidget(Widget *widget)
    {
        if (widget == nullptr)
            return;
        for (size_t i = 0u; i < _active_slots.size();)
        {
            const u32 slot = _active_slots[i];
            if (_slots[slot]._target->GetOwningWidget() == widget)
                Release(slot, false);
            else
                ++i;
        }
        for (auto &completion : _completions)
            if (completion._target != nullptr && completion._target->GetOwningWidget() == widget)
                completion._target = nullptr;
    }

    void UIAnimationSystem::Clear()
    {
        if (_is_clearing)
            return;
        _is_clearing = true;
        struct ClearGuard
        {
            bool &_flag;
            ~ClearGuard() { _flag = false; }
        } guard{_is_clearing};
        while (!_active_slots.empty())
            Release(_active_slots.back(), false);
        // Keep dispatch indices stable if Clear is called by a completion callback.
        for (auto &completion : _completions)
            completion._target = nullptr;
        // Destroy callback captures only after the live queue is in a stable, empty state.
        std::vector<Completion> retired;
        if (!_is_ticking)
            retired.swap(_completions);
        _stats = {};
    }

    void UIAnimationSystem::Shutdown()
    {
        _is_shutdown = true;
        Clear();
    }

    void UIAnimationSystem::DispatchCompletions()
    {
        const size_t count = _completions.size();
        for (size_t i = 0u; i < count; ++i)
        {
            // Do not retain a reference into the vector across user code, which may append or cancel.
            auto callback = std::move(_completions[i]._callback);
            const bool deliver = _completions[i]._target != nullptr;
            _completions[i]._target = nullptr;
            if (deliver)
                callback();
        }
        _completions.erase(_completions.begin(), _completions.begin() + count);
    }

    void UIAnimationSystem::Tick(f32 dt)
    {
        if (_is_ticking)
            return;
        _stats = {_active_slots.size(), 0u, 0.0};
        if (_active_slots.empty() && _completions.empty())
            return;
        const auto start = std::chrono::steady_clock::now();
        _is_ticking = true;
        struct TickGuard
        {
            bool &_flag;
            ~TickGuard() { _flag = false; }
        } guard{_is_ticking};
        if (std::isfinite(dt) && dt > 0.0f)
        {
            for (size_t i = 0u; i < _active_slots.size();)
            {
                const u32 slot = _active_slots[i];
                auto &instance = _slots[slot];
                ++_stats._evaluated_count;
                instance._elapsed = std::min(instance._duration, instance._elapsed + static_cast<f64>(dt));
                if (instance._elapsed >= instance._duration)
                {
                    Complete({slot, instance._generation});
                    continue;
                }
                const f64 t = Ease(instance._elapsed / instance._duration, instance._ease);
                // Double precision avoids overflow in (to - from) for otherwise finite float endpoints.
                Vector2f value{static_cast<f32>((1.0 - t) * instance._from.x + t * instance._to.x),
                               static_cast<f32>((1.0 - t) * instance._from.y + t * instance._to.y)};
                Present(instance, value);
                ++i;
            }
        }
        DispatchCompletions();
        _stats._active_count = _active_slots.size();
        _stats._tick_time_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    void UIAnimationSystem::TickFrame(u64 frame_id, f32 dt)
    {
        if (_is_ticking || (_has_frame && _last_frame == frame_id))
            return;
        _has_frame = true;
        _last_frame = frame_id;
        Tick(dt);
    }
}
