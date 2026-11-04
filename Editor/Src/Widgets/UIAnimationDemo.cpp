#include "Widgets/UIAnimationDemo.h"

#ifdef _DEBUG
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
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
                auto *title = AddChild<UI::Text>("UI Animation / Transform Presentation");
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
                    auto *host = AddChild<UI::Canvas>();
                    PlaceAnimationDemoElement(host, kTargetPositions[index], 108, 84, 32);
                    host->AddChild(target);
                    PlaceAnimationDemoElement(target.get(), 0, 0, 84, 32);
                    _targets[index] = target;
                }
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
                    }
                }
                _is_forward = true;
                return PlayToEndpoint();
            }

            bool Reverse()
            {
                _is_forward = !_is_forward;
                return PlayToEndpoint();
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
            bool _is_open = true;
        };

        Weak<UIAnimationDemoCanvas> s_ui_animation_demo;
    }

    void ShowUIAnimationDemo()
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
        manager->ShowPopupAt(96.0f, 100.0f, frame, [weak_demo]()
        {
            if (auto current = weak_demo.lock()) current->MarkClosed();
        }, nullptr, false, false, popup_group_id);
        if (auto *widget = manager->GetPopupWidget())
        {
            widget->Name("UIAnimationDemo");
            widget->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
        }
        s_ui_animation_demo = demo;
        demo->Start();
    }

    bool RunUIAnimationDemoAction(const String &action)
    {
        if (action == "show") ShowUIAnimationDemo();
        auto demo = s_ui_animation_demo.lock();
        if (action == "close" && (!demo || !demo->IsOpen())) return true;
        if (!demo || !demo->IsOpen()) return false;
        if (action == "show") return true;
        if (action == "start") return demo->Start();
        if (action == "reverse") return demo->Reverse();
        if (action == "remove") { demo->RemoveTargets(); return true; }
        if (action == "close") { demo->Close(); return true; }
        return false;
    }
}
#endif
