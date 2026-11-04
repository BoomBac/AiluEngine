#include "Widgets/UIAnimationDemo.h"

#ifdef _DEBUG
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include "UI/Icon.h"
#include <array>

namespace Ailu::Editor
{
    namespace
    {
        void PlaceAnimationDemoElement(UI::UIElement *element, f32 x, f32 y, f32 width, f32 height)
        {
            element->GetSlotAs<UI::CanvasSlot>().Position({x, y}).Size({width, height});
        }

        class UIAnimationDemoCanvas final : public UI::Canvas
        {
        public:
            void Initialize(Weak<UIAnimationDemoCanvas> weak_demo, u64 popup_group_id)
            {
                _popup_group_id = popup_group_id;
                Name("UIAnimationDemoCanvas");
                auto *title = AddChild<UI::Text>("UI Animation / Transform, Style and Popup");
                title->SetFontRole(UI::EUIFontRole::kEmphasis);
                PlaceAnimationDemoElement(title, 16, 12, 528, 24);
                auto *description = AddChild<UI::Text>("Move, scale and rotate without changing layout or base transforms.");
                PlaceAnimationDemoElement(description, 16, 42, 528, 22);
                constexpr const char *kTargetNames[] = {"Move", "Scale", "Rotate"};
                constexpr f32 kTargetPositions[] = {32.0f, 244.0f, 420.0f};
                for (size_t index = 0u; index < _targets.size(); ++index)
                {
                    auto target = MakeRef<UI::Button>(kTargetNames[index]);
                    target->Name(String("UIAnimationDemo") + kTargetNames[index]);
                    target->SetStyleId("Primary");
                    UI::UITransitionStyle transition;
                    transition._duration = 0.12f;
                    transition._ease = static_cast<u32>(UI::EUIEase::kOutCubic);
                    transition._property_mask = (1u << static_cast<u32>(UI::EUIAnimProperty::kBackgroundTint)) |
                        (1u << static_cast<u32>(UI::EUIAnimProperty::kContentColor)) |
                        (1u << static_cast<u32>(UI::EUIAnimProperty::kBorderColor));
                    target->GetStyleOverride().SetTransition(transition);
                    auto *host = AddChild<UI::Canvas>();
                    PlaceAnimationDemoElement(host, kTargetPositions[index], 108, 84, 32);
                    host->AddChild(target);
                    PlaceAnimationDemoElement(target.get(), 0, 0, 84, 32);
                    _targets[index] = target;
                }
                auto *fade = AddChild<UI::Button>("Fade targets");
                fade->Name("UIAnimationDemoFade");
                PlaceAnimationDemoElement(fade, 16, 150, 100, 26);
                fade->OnMouseClick() += [weak_demo](UI::UIEvent &event)
                {
                    if (auto demo = weak_demo.lock(); demo && demo->IsOpen()) demo->Fade();
                    event._is_handled = true;
                };
                auto *fade_hint = AddChild<UI::Text>("Hover targets for style transitions.");
                PlaceAnimationDemoElement(fade_hint, 124, 152, 280, 22);
                auto *hint = AddChild<UI::Text>("Reverse while moving. Remove targets tests cancellation on detach.");
                PlaceAnimationDemoElement(hint, 16, 180, 528, 22);
                auto *restore_hint = AddChild<UI::Text>("Reopen this demo to restore removed targets. Close cancels all three.");
                PlaceAnimationDemoElement(restore_hint, 16, 202, 528, 22);
                auto *start = AddChild<UI::Button>("Play / reset");
                start->Name("UIAnimationDemoStart");
                PlaceAnimationDemoElement(start, 16, 244, 100, 26);
                start->OnMouseClick() += [weak_demo](UI::UIEvent &event)
                {
                    if (auto demo = weak_demo.lock(); demo && demo->IsOpen()) demo->Start();
                    event._is_handled = true;
                };
                auto *reverse = AddChild<UI::Button>("Reverse");
                reverse->Name("UIAnimationDemoReverse");
                PlaceAnimationDemoElement(reverse, 124, 244, 100, 26);
                reverse->OnMouseClick() += [weak_demo](UI::UIEvent &event)
                {
                    if (auto demo = weak_demo.lock(); demo && demo->IsOpen()) demo->Reverse();
                    event._is_handled = true;
                };
                auto *remove = AddChild<UI::Button>("Remove targets");
                remove->Name("UIAnimationDemoRemove");
                PlaceAnimationDemoElement(remove, 232, 244, 156, 26);
                remove->OnMouseClick() += [weak_demo](UI::UIEvent &event)
                {
                    if (auto demo = weak_demo.lock(); demo && demo->IsOpen()) demo->RemoveTargets();
                    event._is_handled = true;
                };
                auto *close = AddChild<UI::Button>("Close");
                close->Name("UIAnimationDemoClose");
                PlaceAnimationDemoElement(close, 396, 244, 100, 26);
                close->OnMouseClick() += [weak_demo](UI::UIEvent &event)
                {
                    if (auto demo = weak_demo.lock(); demo && demo->IsOpen()) demo->Close();
                    event._is_handled = true;
                };
            }

            bool Start()
            {
                auto &animations = UI::UIManager::Get()->Animations();
                for (auto &weak_target : _targets)
                {
                    if (auto target = weak_target.lock())
                    {
                        animations.CancelAll(target.get());
                        target->ResetPresentation(UI::EUIAnimProperty::kTranslationOffset);
                        target->ResetPresentation(UI::EUIAnimProperty::kScaleMultiplier);
                        target->ResetPresentation(UI::EUIAnimProperty::kRotationOffset);
                        target->ResetPresentation(UI::EUIAnimProperty::kOpacityMultiplier);
                    }
                }
                _is_faded = false;
                _is_forward = true;
                return PlayToEndpoint();
            }

            bool Reverse()
            {
                _is_forward = !_is_forward;
                return PlayToEndpoint();
            }

            bool Fade()
            {
                _is_faded = !_is_faded;
                bool started = false;
                for (auto &weak_target : _targets)
                {
                    if (auto target = weak_target.lock())
                    {
                        UI::UIManager::Get()->Animations().To(target.get(), UI::EUIAnimProperty::kOpacityMultiplier,
                            _is_faded ? 0.25f : 1.0f, 0.6f, UI::EUIEase::kOutCubic);
                        started = true;
                    }
                }
                return started;
            }

            void RemoveTargets()
            {
                for (auto &weak_target : _targets)
                {
                    // Exercise the real detach cancellation path; do not pre-cancel the animations here.
                    if (auto target = weak_target.lock(); target && target->GetParent())
                        target->GetParent()->RemoveChild(target.get());
                    weak_target.reset();
                }
            }

            void Close()
            {
                _is_open = false;
                UI::UIManager::Get()->HidePopupGroup(_popup_group_id);
            }
            void MarkClosed() { _is_open = false; }
            bool IsOpen() const { return _is_open; }

        private:
            bool PlayToEndpoint()
            {
                auto &animations = UI::UIManager::Get()->Animations();
                constexpr f32 kDuration = 1.2f;
                bool started = false;
                if (auto target = _targets[0].lock())
                {
                    animations.To(target.get(), UI::EUIAnimProperty::kTranslationOffset,
                                  _is_forward ? Vector2f(80.0f, 0.0f) : Vector2f::kZero, kDuration, UI::EUIEase::kOutCubic);
                    started = true;
                }
                if (auto target = _targets[1].lock())
                {
                    animations.To(target.get(), UI::EUIAnimProperty::kScaleMultiplier,
                                  _is_forward ? Vector2f(1.4f, 1.3f) : Vector2f::kOne, kDuration, UI::EUIEase::kOutCubic);
                    started = true;
                }
                if (auto target = _targets[2].lock())
                {
                    animations.To(target.get(), UI::EUIAnimProperty::kRotationOffset,
                                  _is_forward ? 25.0f : 0.0f, kDuration, UI::EUIEase::kOutCubic);
                    started = true;
                }
                return started;
            }

            std::array<Weak<UI::Button>, 3u> _targets;
            u64 _popup_group_id = 0u;
            bool _is_forward = true;
            bool _is_faded = false;
            bool _is_open = true;
        };

        // Uses the same native Button/Theme/Render paths as production controls; configuration is demo-local.
        class UIVisualAnimationDemoCanvas final : public UI::Canvas
        {
        public:
            void Initialize(u64 popup_group_id)
            {
                _popup_group_id = popup_group_id;
                Name("UIVisualAnimationDemoCanvas");
                auto *title = AddChild<UI::Text>("UI Animation / Style and Opacity");
                title->SetFontRole(UI::EUIFontRole::kEmphasis);
                PlaceAnimationDemoElement(title, 16, 12, 608, 24);
                auto *hint = AddChild<UI::Text>("Hover / press the native buttons. Colors and opacity preserve layout.");
                PlaceAnimationDemoElement(hint, 16, 40, 608, 24);
                auto *host = AddChild<UI::Canvas>();
                PlaceAnimationDemoElement(host, 16, 92, 608, 52);
                constexpr const char *kLabels[] = {"Plain", "Nested", "Icon", "Disabled"};
                for (size_t index = 0u; index < _targets.size(); ++index)
                {
                    Ref<UI::Button> target = index == 2u ? MakeRef<UI::IconButton>(UI::EUIIcon::Plus, "Icon") : MakeRef<UI::Button>(kLabels[index]);
                    target->Name(String("UIVisualAnimation") + kLabels[index]);
                    target->SetStyleId("Primary");
                    if (index == 1u)
                    {
                        auto *nested = host->AddChild<UI::Canvas>();
                        PlaceAnimationDemoElement(nested, 148, 0, 132, 36);
                        nested->AddChild(target);
                        PlaceAnimationDemoElement(target.get(), 0, 0, 132, 36);
                    }
                    else
                    {
                        host->AddChild(target);
                        PlaceAnimationDemoElement(target.get(), static_cast<f32>(index) * 148.0f, 0, 132, 36);
                    }
                    _targets[index] = target;
                }
                if (auto target = _targets[3].lock()) target->SetInteractiveEnabled(false);
                auto *alpha_hint = AddChild<UI::Text>("Nested opacity: parent 0.5 x child 0.5 = draw alpha 0.25 (not group opacity)");
                PlaceAnimationDemoElement(alpha_hint, 16, 158, 608, 24);
                auto *alpha_parent = AddChild<UI::Canvas>();
                alpha_parent->SetOpacity(0.5f);
                PlaceAnimationDemoElement(alpha_parent, 16, 196, 280, 42);
                auto *alpha_child = alpha_parent->AddChild<UI::Button>("Text / border / background");
                alpha_child->Name("UIVisualAnimationAlpha");
                alpha_child->SetStyleId("Primary");
                alpha_child->SetOpacity(0.5f);
                PlaceAnimationDemoElement(alpha_child, 0, 0, 264, 36);
                auto *reference = AddChild<UI::Button>("Opaque reference");
                reference->Name("UIVisualAnimationReference");
                reference->SetStyleId("Primary");
                PlaceAnimationDemoElement(reference, 328, 196, 264, 36);
                auto *footer = AddChild<UI::Text>("Default themes stay instant. This demo explicitly enables transitions only here.");
                PlaceAnimationDemoElement(footer, 16, 258, 608, 24);
            }

            void Configure(f32 duration)
            {
                for (auto &weak_target : _targets)
                {
                    if (auto target = weak_target.lock())
                    {
                        target->EnsureStyleResolved();
                        UI::UITransitionStyle transition;
                        transition._duration = duration;
                        transition._ease = static_cast<u32>(UI::EUIEase::kLinear);
                        transition._property_mask = (1u << static_cast<u32>(UI::EUIAnimProperty::kBackgroundTint)) |
                            (1u << static_cast<u32>(UI::EUIAnimProperty::kContentColor)) |
                            (1u << static_cast<u32>(UI::EUIAnimProperty::kBorderColor));
                        target->GetStyleOverride().SetTransition(transition);
                        target->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                    }
                }
            }

            bool Action(const String &action)
            {
                if (!_is_open) return false;
                if (action == "visual_close") { Close(); return true; }
                if (action == "visual_slow") { Configure(4.0f); return true; }
                if (action == "visual_fast") { Configure(0.12f); return true; }
                for (size_t index = 0u; index < _targets.size(); ++index)
                {
                    if (auto target = _targets[index].lock())
                    {
                        if (index == 3u) continue;
                        target->SetPressed(action == "visual_pressed");
                        target->SetHovered(action == "visual_hover" || action == "visual_pressed");
                        target->SetFocused(action == "visual_focused");
                        if (action == "visual_fade")
                            UI::UIManager::Get()->Animations().To(target.get(), UI::EUIAnimProperty::kOpacityMultiplier,
                                0.25f, 1.2f, UI::EUIEase::kLinear);
                        if (action == "visual_normal") target->ResetPresentation(UI::EUIAnimProperty::kOpacityMultiplier);
                    }
                }
                return action == "visual_hover" || action == "visual_pressed" || action == "visual_focused" ||
                    action == "visual_normal" || action == "visual_fade";
            }
            void Close() { _is_open = false; UI::UIManager::Get()->HidePopupGroup(_popup_group_id); }
            void MarkClosed() { _is_open = false; }
            bool IsOpen() const { return _is_open; }

        private:
            std::array<Weak<UI::Button>, 4u> _targets;
            u64 _popup_group_id = 0u;
            bool _is_open = true;
        };

        Weak<UIAnimationDemoCanvas> s_ui_animation_demo;
        Weak<UIVisualAnimationDemoCanvas> s_ui_visual_animation_demo;

        void ShowUIVisualAnimationDemo()
        {
            auto *manager = UI::UIManager::Get();
            if (!manager) return;
            if (auto previous = s_ui_visual_animation_demo.lock(); previous && previous->IsOpen()) previous->Close();
            auto frame = MakeRef<UI::Border>();
            frame->Name("UIVisualAnimationDemoFrame");
            frame->GetSlot()->Size({640.0f, 304.0f});
            auto demo = MakeRef<UIVisualAnimationDemoCanvas>();
            const u64 popup_group_id = manager->CreatePopupGroup();
            demo->Initialize(popup_group_id);
            frame->AddChild(demo);
            demo->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            const Weak<UIVisualAnimationDemoCanvas> weak_demo = demo;
            manager->ShowPopupAt(96.0f, 100.0f, frame, [weak_demo]()
            {
                if (auto current = weak_demo.lock()) current->MarkClosed();
            }, nullptr, false, false, popup_group_id);
            if (auto *widget = manager->GetPopupWidget())
            {
                widget->Name("UIVisualAnimationDemo");
                widget->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
            }
            s_ui_visual_animation_demo = demo;
            demo->Configure(0.12f);
        }
        void ShowUIAnimationDemoPopup(bool animate_popup)
        {
            auto *manager = UI::UIManager::Get();
            if (!manager) return;
            if (auto previous = s_ui_animation_demo.lock(); previous && previous->IsOpen()) previous->Close();
            auto frame = MakeRef<UI::Border>();
            frame->Name("UIAnimationDemoFrame");
            frame->GetSlot()->Size({560.0f, 288.0f});
            auto demo = MakeRef<UIAnimationDemoCanvas>();
            const u64 popup_group_id = manager->CreatePopupGroup();
            demo->Initialize(demo, popup_group_id);
            frame->AddChild(demo);
            demo->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            const Weak<UIAnimationDemoCanvas> weak_demo = demo;
            UI::UIPopupTransition popup_transition;
            if (animate_popup)
            {
                popup_transition._enter_duration = 0.18f;
                popup_transition._exit_duration = 0.12f;
            }
            manager->ShowPopupAt(96.0f, 100.0f, frame, [weak_demo]()
            {
                if (auto current = weak_demo.lock()) current->MarkClosed();
            }, nullptr, false, false, popup_group_id, popup_transition);
            if (auto *widget = manager->GetPopupWidget())
            {
                widget->Name("UIAnimationDemo");
                widget->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
            }
            s_ui_animation_demo = demo;
            demo->Start();
        }
    }

    void ShowUIAnimationDemo()
    {
        ShowUIAnimationDemoPopup(true);
    }

    bool RunUIAnimationDemoAction(const String &action)
    {
        if (action == "visual_show") { ShowUIVisualAnimationDemo(); return true; }
        if (action.starts_with("visual_"))
        {
            auto visual_demo = s_ui_visual_animation_demo.lock();
            if (action == "visual_close" && (!visual_demo || !visual_demo->IsOpen())) return true;
            return visual_demo && visual_demo->Action(action);
        }
        // Keep the original automation clock/geometry baselines free of Popup enter/exit animation.
        if (action == "show" || action == "popup_show") ShowUIAnimationDemoPopup(action == "popup_show");
        auto demo = s_ui_animation_demo.lock();
        if ((action == "close" || action == "popup_close") && (!demo || !demo->IsOpen())) return true;
        if (!demo || !demo->IsOpen()) return false;
        if (action == "show" || action == "popup_show") return true;
        if (action == "start") return demo->Start();
        if (action == "reverse") return demo->Reverse();
        if (action == "fade") return demo->Fade();
        if (action == "remove") { demo->RemoveTargets(); return true; }
        if (action == "close" || action == "popup_close") { demo->Close(); return true; }
        return false;
    }
}
#endif
