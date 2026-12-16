#include "UI/Animation/UIAnimationSystem.h"
#include "UI/UIElement.h"
#include "UI/Widget.h"
#include <chrono>
#include <cmath>
#include <limits>

namespace Ailu::UI
{
    using Math::Color;
    using Math::Vector2f;
    using Math::Vector4f;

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

        bool IsFinite(Vector4f value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w);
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
        return Start(target, property, {to.x, to.y, 0.0f, 0.0f}, duration, ease, std::move(completed));
    }

    UIAnimationHandle UIAnimationSystem::To(UIElement *target, EUIAnimProperty property, f32 to, f32 duration,
                                             EUIEase ease, std::function<void()> completed)
    {
        if (property != EUIAnimProperty::kRotationOffset && property != EUIAnimProperty::kOpacityMultiplier && property != EUIAnimProperty::kVisualOpacity)
            return {};
        return Start(target, property, {to, 0.0f, 0.0f, 0.0f}, duration, ease, std::move(completed));
    }

    UIAnimationHandle UIAnimationSystem::Start(UIElement *target, EUIAnimProperty property, Vector4f to, f32 duration,
                                                EUIEase ease, std::function<void()> completed, EUIAnimChannel channel)
    {
        if (_is_shutdown || _is_clearing || target == nullptr || target->GetOwningWidget() == nullptr || !IsFinite(to) || !std::isfinite(duration) ||
            static_cast<u8>(ease) > static_cast<u8>(EUIEase::kInOutCubic))
            return {};
        if (channel == EUIAnimChannel::kExplicit)
            target->EnsureStyleResolved();
        if (property >= EUIAnimProperty::kBackgroundTint && property <= EUIAnimProperty::kBorderColor &&
            target->GetVisualTransition() == nullptr)
            return {}; // M2 color presentation is consumed by Button; other controls retain their existing render paths.
        const Vector4f from = target->ReadAnimationProperty(property);
        UIAnimationHandle replaced;
        for (const u32 active_slot : _active_slots)
        {
            const auto &active = _slots[active_slot];
            if (active._target == target && active._property == property && active._channel == channel)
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
        instance._channel = channel;
        instance._ease = ease;
        instance._from = from;
        instance._to = to;
        instance._elapsed = 0.0;
        instance._created_tick = _tick_serial;
        instance._duration = std::max(0.0, static_cast<f64>(duration));
        instance._completed = std::move(completed);
        instance._active_index = _active_slots.size();
        _active_slots.push_back(slot);
        const UIAnimationHandle handle{slot, instance._generation};
        // Track the replacement before releasing captures: their destructors may detach/destroy the target,
        // clear the system, or replace this new instance again. The lifetime hooks can then retire it safely.
        if (channel == EUIAnimChannel::kExplicit && property >= EUIAnimProperty::kBackgroundTint)
        {
            target->BeginExplicitVisual(property);
            CancelChannel(target, property, EUIAnimChannel::kTheme);
        }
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

    UIAnimationHandle UIAnimationSystem::To(UIElement *target, EUIAnimProperty property, Color to, f32 duration,
                                             EUIEase ease, std::function<void()> completed)
    {
        if (property != EUIAnimProperty::kBackgroundTint && property != EUIAnimProperty::kContentColor && property != EUIAnimProperty::kBorderColor)
            return {};
        return Start(target, property, to, duration, ease, std::move(completed));
    }

    void UIAnimationSystem::Present(const Instance &instance, Vector4f value)
    {
        auto *widget = instance._target->GetOwningWidget();
        const bool was_asleep = widget && !widget->NeedsUpdate();
        instance._target->PresentAnimationProperty(instance._property, value, instance._channel);
        if (_is_ticking && was_asleep && widget->NeedsUpdate()) ++_stats._widget_wake_count;
    }

    void UIAnimationSystem::CancelChannel(UIElement *target, EUIAnimProperty property, EUIAnimChannel channel)
    {
        for (size_t i = 0u; i < _active_slots.size();)
        {
            const u32 slot = _active_slots[i];
            const auto &instance = _slots[slot];
            if (instance._target == target && instance._property == property && instance._channel == channel)
                Release(slot, false);
            else
                ++i;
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
        const auto &instance = _slots[handle._slot];
        if (instance._channel == EUIAnimChannel::kExplicit && instance._property >= EUIAnimProperty::kBackgroundTint)
        {
            bool replaced = false;
            for (const u32 slot : _active_slots)
                if (slot != handle._slot && _slots[slot]._target == instance._target && _slots[slot]._property == instance._property &&
                    _slots[slot]._channel == EUIAnimChannel::kExplicit)
                    replaced = true;
            if (!replaced)
                instance._target->ReleaseExplicitVisual(instance._property);
        }
        Release(handle._slot, false);
        return true;
    }

    bool UIAnimationSystem::Complete(UIAnimationHandle handle)
    {
        if (!IsPlaying(handle))
            return false;
        const auto property = _slots[handle._slot]._property;
        const auto channel = _slots[handle._slot]._channel;
        UIElement *target = _slots[handle._slot]._target;
        Present(_slots[handle._slot], _slots[handle._slot]._to);
        Release(handle._slot, true);
        if (channel == EUIAnimChannel::kExplicit && property >= EUIAnimProperty::kBackgroundTint)
            target->EndExplicitVisual(property, *this);
        return true;
    }

    void UIAnimationSystem::CancelProperty(UIElement *target, EUIAnimProperty property)
    {
        if (target != nullptr)
            target->ReleaseExplicitVisual(property);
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
        if (target != nullptr)
            for (auto property : {EUIAnimProperty::kBackgroundTint, EUIAnimProperty::kContentColor,
                                  EUIAnimProperty::kBorderColor, EUIAnimProperty::kVisualOpacity})
                target->ReleaseExplicitVisual(property);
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
            {
                _slots[slot]._target->ReleaseExplicitVisual(_slots[slot]._property);
                Release(slot, false);
            }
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
        {
            const auto &instance = _slots[_active_slots.back()];
            instance._target->ReleaseExplicitVisual(instance._property);
            Release(_active_slots.back(), false);
        }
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
        _stats._sample_count = 1u;
        if (_active_slots.empty() && _completions.empty())
            return;
        const auto start = std::chrono::steady_clock::now();
        _is_ticking = true;
        ++_tick_serial;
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
                // Completion handoff may append a theme tween; its first sample belongs to the next Tick.
                if (instance._created_tick == _tick_serial)
                {
                    ++i;
                    continue;
                }
                ++_stats._evaluated_count;
                instance._elapsed = std::min(instance._duration, instance._elapsed + static_cast<f64>(dt));
                if (instance._elapsed >= instance._duration)
                {
                    Complete({slot, instance._generation});
                    continue;
                }
                const f64 t = Ease(instance._elapsed / instance._duration, instance._ease);
                // Double precision avoids overflow in (to - from) for otherwise finite float endpoints.
                Vector4f value;
                for (u32 component = 0u; component < 4u; ++component)
                    value[component] = static_cast<f32>((1.0 - t) * instance._from[component] + t * instance._to[component]);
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
