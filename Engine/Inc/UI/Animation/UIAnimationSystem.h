#pragma once

#include "UI/Animation/UIAnimation.h"
#include <functional>
#include <vector>

namespace Ailu::UI
{
    class UIElement;
    class Widget;

    // Owned by UIManager. All calls use the same UI thread as Widget::Update.
    class AILU_API UIAnimationSystem
    {
    public:
        UIAnimationSystem() = default;
        ~UIAnimationSystem();
        UIAnimationSystem(const UIAnimationSystem &) = delete;
        UIAnimationSystem &operator=(const UIAnimationSystem &) = delete;

        UIAnimationHandle To(UIElement *target, EUIAnimProperty property, Math::Vector2f to, f32 duration,
                             EUIEase ease = EUIEase::kLinear, std::function<void()> completed = {});
        UIAnimationHandle To(UIElement *target, EUIAnimProperty property, f32 to, f32 duration,
                             EUIEase ease = EUIEase::kLinear, std::function<void()> completed = {});
        UIAnimationHandle To(UIElement *target, EUIAnimProperty property, Math::Color to, f32 duration,
                             EUIEase ease = EUIEase::kLinear, std::function<void()> completed = {});
        bool Cancel(UIAnimationHandle handle);
        bool Complete(UIAnimationHandle handle);
        bool IsPlaying(UIAnimationHandle handle) const;
        void CancelAll(UIElement *target);
        void CancelProperty(UIElement *target, EUIAnimProperty property);
        void CancelWidget(Widget *widget);
        void Clear();
        void Shutdown();
        void Tick(f32 dt);
        void TickFrame(u64 frame_id, f32 dt);
        size_t ActiveCount() const { return _active_slots.size(); }
        const UIAnimationStats &Stats() const { return _stats; }

    private:
        friend class UIElement;
        struct Instance
        {
            UIElement *_target = nullptr;
            EUIAnimProperty _property = EUIAnimProperty::kTranslationOffset;
            EUIAnimChannel _channel = EUIAnimChannel::kExplicit;
            EUIEase _ease = EUIEase::kLinear;
            Math::Vector4f _from = Math::Vector4f::kZero;
            Math::Vector4f _to = Math::Vector4f::kZero;
            f64 _elapsed = 0.0;
            f64 _duration = 0.0;
            std::function<void()> _completed;
            u64 _generation = 1u;
            u64 _created_tick = 0u;
            size_t _active_index = 0u;
        };
        struct Completion
        {
            UIElement *_target;
            EUIAnimProperty _property;
            std::function<void()> _callback;
        };

        UIAnimationHandle Start(UIElement *target, EUIAnimProperty property, Math::Vector4f to, f32 duration,
                                EUIEase ease, std::function<void()> completed, EUIAnimChannel channel = EUIAnimChannel::kExplicit);
        void Release(u32 slot, bool completed);
        void Present(const Instance &instance, Math::Vector4f value);
        void CancelChannel(UIElement *target, EUIAnimProperty property, EUIAnimChannel channel);
        void DispatchCompletions();
        std::vector<Instance> _slots;
        std::vector<u32> _active_slots;
        std::vector<u32> _free_slots;
        std::vector<Completion> _completions;
        UIAnimationStats _stats;
        u64 _last_frame = 0u;
        u64 _tick_serial = 0u;
        bool _has_frame = false;
        bool _is_ticking = false;
        bool _is_clearing = false;
        bool _is_shutdown = false;
    };
}
