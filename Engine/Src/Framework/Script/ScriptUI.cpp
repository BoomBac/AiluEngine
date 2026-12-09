#include "Framework/Script/ScriptUI.h"

#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Script/ScriptSystem.h"
#include "UI/Basic.h"
#include "UI/UIFramework.h"
#include "UI/Animation/UIAnimationSystem.h"
#include <algorithm>
#include <cmath>

namespace Ailu
{
    namespace
    {
        UI::GameUIService *UIService()
        {
            return UI::GameUIService::Get();
        }

        UI::UIElement *ResolveElement(const UI::GameUIHandle &hud, const Guid &element_guid)
        {
            auto *service = UIService();
            return service != nullptr ? service->FindElement(hud, element_guid) : nullptr;
        }

        template<typename T>
        T *ResolveTyped(const UI::GameUIHandle &hud, const Guid &element_guid)
        {
            UI::UIElement *element = ResolveElement(hud, element_guid);
            return element != nullptr ? element->As<T>() : nullptr;
        }

        UI::GameUIElementHandle FindNamedElement(const UI::GameUIHandle &hud, const String &name, const char *api_name)
        {
            auto *service = UIService();
            if (service == nullptr || !hud.IsValid())
                return {};
            String error;
            const UI::GameUIElementHandle handle = service->FindElementHandleByName(hud, name, &error);
            if (!handle.IsValid())
                LOG_WARNING("ui.{}: {}", api_name, error);
            return handle;
        }

        template<typename T>
        UI::GameUIElementHandle FindTypedElement(const UI::GameUIHandle &hud, const String &name, const char *api_name)
        {
            const UI::GameUIElementHandle handle = FindNamedElement(hud, name, api_name);
            if (!handle.IsValid())
                return {};
            auto *service = UIService();
            if (service == nullptr || ResolveTyped<T>(handle._widget, handle._element) == nullptr)
            {
                LOG_WARNING("ui.{}: element '{}' has an incompatible type", api_name, name);
                return {};
            }
            return handle;
        }
        UI::GameUIElementHandle FindGuidElement(UI::GameUIHandle hud, const String &element_guid)
        {
            auto *service = UIService();
            const Guid guid(element_guid);
            return service != nullptr && guid.IsValid() ? service->FindElementHandle(hud, guid) : UI::GameUIElementHandle{};
        }

        template<typename T>
        UI::GameUIElementHandle TypedHandle(UI::GameUIElementHandle handle)
        {
            return ResolveTyped<T>(handle._widget, handle._element) != nullptr ? handle : UI::GameUIElementHandle{};
        }

        ScriptUIButton ButtonValue(UI::GameUIElementHandle handle)
        {
            ScriptUIButton button{handle._widget, handle._element, {}};
            if (auto *service = UIService(); service != nullptr && handle.IsValid())
            {
                button._on_click = service->GetGuardedButtonClickView(handle);
            }
            return button;
        }

        bool ReadEase(const String &name, UI::EUIEase &ease)
        {
            if (name == "linear")
            {
                ease = UI::EUIEase::kLinear;
            }
            else if (name == "in_quad")
            {
                ease = UI::EUIEase::kInQuad;
            }
            else if (name == "out_cubic")
            {
                ease = UI::EUIEase::kOutCubic;
            }
            else if (name == "in_out_cubic")
            {
                ease = UI::EUIEase::kInOutCubic;
            }
            else
            {
                return false;
            }
            return true;
        }

        ScriptUIAnimation Animate(UI::GameUIElementHandle target, UI::EUIAnimProperty property, Vector2f value, f32 duration, const String &ease_name)
        {
            auto *manager = UI::UIManager::Get();
            auto *element = ResolveElement(target._widget, target._element);
            UI::EUIEase ease;
            if (manager == nullptr || element == nullptr || !std::isfinite(duration) || duration < 0.0f || duration > 60.0f ||
                !std::isfinite(value.x) || !std::isfinite(value.y) || !ReadEase(ease_name, ease))
            {
                return {};
            }
            auto &animations = manager->Animations();
            const auto handle = property == UI::EUIAnimProperty::kOpacityMultiplier ? animations.To(element, property, value.x, duration, ease) :
                animations.To(element, property, value, duration, ease);
#if AILU_ENABLE_LUA_SCRIPTING
            if (auto *scripts = ScriptSystem::TryGet(); scripts != nullptr && animations.IsPlaying(handle))
            {
                scripts->OwnUIAnimation(target, handle);
            }
#endif
            return {target, handle};
        }

        UI::GameUIElementHandle FindItemElement(UI::GameUIListItemHandle item, const String &name)
        {
            auto *service = UIService();
            return service != nullptr ? service->FindItemElementByName(item, name) : UI::GameUIElementHandle{};
        }

    }// namespace

    bool ScriptUIAnimation::IsPlaying() const
    {
        auto *manager = UI::UIManager::Get();
        return manager != nullptr && ResolveElement(_target._widget, _target._element) != nullptr && manager->Animations().IsPlaying(_animation);
    }

    String ScriptUIAnimation::State() const
    {
        if (ResolveElement(_target._widget, _target._element) == nullptr || UI::UIManager::Get() == nullptr)
        {
            return "invalid_target";
        }
        return IsPlaying() ? "playing" : "inactive";
    }

    bool ScriptUIAnimation::Cancel() const
    {
        auto *manager = UI::UIManager::Get();
        return manager != nullptr && ResolveElement(_target._widget, _target._element) != nullptr && manager->Animations().Cancel(_animation);
    }

    bool ScriptUIAnimation::Complete() const
    {
        auto *manager = UI::UIManager::Get();
        return manager != nullptr && ResolveElement(_target._widget, _target._element) != nullptr && manager->Animations().Complete(_animation);
    }

    bool ScriptUIElement::IsValid() const
    {
        return ResolveElement(_hud, _element) != nullptr;
    }

    bool ScriptUIElement::IsEnabled() const
    {
        auto *element = ResolveElement(_hud, _element);
        return element != nullptr && element->IsInteractiveEnabled();
    }

    void ScriptUIElement::SetEnabled(bool enabled) const
    {
        if (auto *element = ResolveElement(_hud, _element); element != nullptr)
        {
            element->SetInteractiveEnabled(enabled);
        }
    }

    bool ScriptUIElement::IsVisible() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsElementVisible(_hud, _element);
    }

    void ScriptUIElement::SetVisible(bool visible) const
    {
        if (auto *service = UIService(); service != nullptr)
        {
            service->SetElementVisible(_hud, _element, visible);
        }
    }

    ScriptUIAnimation ScriptUIElement::FadeTo(f32 opacity, f32 duration, const String &ease) const
    {
        return std::isfinite(opacity) && opacity >= 0.0f && opacity <= 1.0f ?
            Animate({_hud, _element}, UI::EUIAnimProperty::kOpacityMultiplier, {opacity, 0.0f}, duration, ease) : ScriptUIAnimation{};
    }

    ScriptUIAnimation ScriptUIElement::TranslateTo(f32 x, f32 y, f32 duration, const String &ease) const
    {
        return std::abs(x) <= 16384.0f && std::abs(y) <= 16384.0f ?
            Animate({_hud, _element}, UI::EUIAnimProperty::kTranslationOffset, {x, y}, duration, ease) : ScriptUIAnimation{};
    }

    ScriptUIAnimation ScriptUIElement::ScaleTo(f32 x, f32 y, f32 duration, const String &ease) const
    {
        return x > 0.0f && x <= 100.0f && y > 0.0f && y <= 100.0f ?
            Animate({_hud, _element}, UI::EUIAnimProperty::kScaleMultiplier, {x, y}, duration, ease) : ScriptUIAnimation{};
    }

    f32 ScriptUIElement::GetOpacityMultiplier() const
    {
        auto *element = ResolveElement(_hud, _element);
        return element != nullptr ? element->GetAnimatedOpacityMultiplier() : 0.0f;
    }

    Vector2f ScriptUIElement::GetTranslationOffset() const
    {
        auto *element = ResolveElement(_hud, _element);
        return element != nullptr ? element->GetAnimatedTranslationOffset() : Vector2f::kZero;
    }

    Vector2f ScriptUIElement::GetScaleMultiplier() const
    {
        auto *element = ResolveElement(_hud, _element);
        return element != nullptr ? element->GetAnimatedScaleMultiplier() : Vector2f::kZero;
    }

    bool ScriptUIElement::ResetPresentation(const String &property) const
    {
        auto *element = ResolveElement(_hud, _element);
        if (element == nullptr || (property != "fade" && property != "translate" && property != "scale"))
        {
            return false;
        }
        element->ResetPresentation(property == "fade" ? UI::EUIAnimProperty::kOpacityMultiplier : property == "translate" ?
            UI::EUIAnimProperty::kTranslationOffset : UI::EUIAnimProperty::kScaleMultiplier);
        return true;
    }

    bool ScriptUIText::IsEnabled() const
    {
        auto *element = ResolveTyped<UI::Text>(_hud, _element);
        return element != nullptr && element->IsInteractiveEnabled();
    }

    void ScriptUIText::SetEnabled(bool enabled) const
    {
        if (auto *element = ResolveTyped<UI::Text>(_hud, _element); element != nullptr)
        {
            element->SetInteractiveEnabled(enabled);
        }
    }

    bool ScriptUIImage::IsEnabled() const
    {
        auto *element = ResolveTyped<UI::Image>(_hud, _element);
        return element != nullptr && element->IsInteractiveEnabled();
    }

    void ScriptUIImage::SetEnabled(bool enabled) const
    {
        if (auto *element = ResolveTyped<UI::Image>(_hud, _element); element != nullptr)
        {
            element->SetInteractiveEnabled(enabled);
        }
    }

    bool ScriptUIProgressBar::IsEnabled() const
    {
        auto *element = ResolveTyped<UI::ProgressBar>(_hud, _element);
        return element != nullptr && element->IsInteractiveEnabled();
    }

    void ScriptUIProgressBar::SetEnabled(bool enabled) const
    {
        if (auto *element = ResolveTyped<UI::ProgressBar>(_hud, _element); element != nullptr)
        {
            element->SetInteractiveEnabled(enabled);
        }
    }

    bool ScriptUIButton::IsEnabled() const
    {
        auto *element = ResolveTyped<UI::Button>(_hud, _element);
        return element != nullptr && element->IsInteractiveEnabled();
    }

    void ScriptUIButton::SetEnabled(bool enabled) const
    {
        if (auto *element = ResolveTyped<UI::Button>(_hud, _element); element != nullptr)
        {
            element->SetInteractiveEnabled(enabled);
        }
    }

    bool ScriptUISlider::IsEnabled() const
    {
        auto *element = ResolveTyped<UI::Slider>(_hud, _element);
        return element != nullptr && element->IsInteractiveEnabled();
    }

    void ScriptUISlider::SetEnabled(bool enabled) const
    {
        if (auto *element = ResolveTyped<UI::Slider>(_hud, _element); element != nullptr)
        {
            element->SetInteractiveEnabled(enabled);
        }
    }

    bool ScriptUICheckBox::IsEnabled() const
    {
        auto *element = ResolveTyped<UI::CheckBox>(_hud, _element);
        return element != nullptr && element->IsInteractiveEnabled();
    }

    void ScriptUICheckBox::SetEnabled(bool enabled) const
    {
        if (auto *element = ResolveTyped<UI::CheckBox>(_hud, _element); element != nullptr)
        {
            element->SetInteractiveEnabled(enabled);
        }
    }

    bool ScriptUISlider::IsValid() const
    {
        return ResolveTyped<UI::Slider>(_hud, _element) != nullptr;
    }

    bool ScriptUISlider::IsVisible() const
    {
        auto *service = UIService();
        return IsValid() && service->IsElementVisible(_hud, _element);
    }

    void ScriptUISlider::SetVisible(bool visible) const
    {
        if (IsValid())
        {
            UIService()->SetElementVisible(_hud, _element, visible);
        }
    }

    bool ScriptUICheckBox::IsValid() const
    {
        return ResolveTyped<UI::CheckBox>(_hud, _element) != nullptr;
    }

    bool ScriptUICheckBox::IsVisible() const
    {
        auto *service = UIService();
        return IsValid() && service->IsElementVisible(_hud, _element);
    }

    void ScriptUICheckBox::SetVisible(bool visible) const
    {
        if (IsValid())
        {
            UIService()->SetElementVisible(_hud, _element, visible);
        }
    }

    f32 ScriptUISlider::GetValue() const
    {
        auto *element = ResolveTyped<UI::Slider>(_hud, _element);
        return element != nullptr ? element->GetValue() : 0.0f;
    }

    bool ScriptUISlider::SetValue(f32 value) const
    {
        auto *element = ResolveTyped<UI::Slider>(_hud, _element);
        if (element == nullptr || !std::isfinite(value) || !std::isfinite(element->_range.x) || !std::isfinite(element->_range.y) ||
            !(element->_range.x < element->_range.y) || !std::isfinite(element->_range.y - element->_range.x))
        {
            return false;
        }
        element->SetValue(std::clamp(value, element->_range.x, element->_range.y), false);
        return true;
    }

    bool ScriptUICheckBox::IsChecked() const
    {
        auto *element = ResolveTyped<UI::CheckBox>(_hud, _element);
        return element != nullptr && element->IsChecked();
    }

    bool ScriptUICheckBox::SetChecked(bool value) const
    {
        auto *element = ResolveTyped<UI::CheckBox>(_hud, _element);
        if (element == nullptr)
        {
            return false;
        }
        element->SetChecked(value, false);
        return true;
    }

    bool ScriptUIText::IsValid() const
    {
        return ResolveTyped<UI::Text>(_hud, _element) != nullptr;
    }

    void ScriptUIText::SetText(const String &text) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetText(_hud, _element, text))
            LOG_WARNING("ui text:set_text failed (stale or incompatible handle)");
    }

    String ScriptUIText::GetText() const
    {
        String text;
        auto *service = UIService();
        return service != nullptr && service->GetText(_hud, _element, text) ? text : String{};
    }

    bool ScriptUIText::IsVisible() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsElementVisible(_hud, _element);
    }

    void ScriptUIText::SetVisible(bool visible) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetElementVisible(_hud, _element, visible))
            LOG_WARNING("ui text:set_visible failed (stale handle)");
    }

    bool ScriptUIImage::IsValid() const
    {
        return ResolveTyped<UI::Image>(_hud, _element) != nullptr;
    }

    void ScriptUIImage::SetTexture(const String &asset_path) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetImageTexture(_hud, _element, asset_path))
            LOG_WARNING("ui image:set_texture failed for '{}'", asset_path);
    }

    bool ScriptUIImage::IsVisible() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsElementVisible(_hud, _element);
    }

    void ScriptUIImage::SetVisible(bool visible) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetElementVisible(_hud, _element, visible))
            LOG_WARNING("ui image:set_visible failed (stale handle)");
    }

    bool ScriptUIProgressBar::IsValid() const
    {
        return ResolveTyped<UI::ProgressBar>(_hud, _element) != nullptr;
    }

    f32 ScriptUIProgressBar::GetValue() const
    {
        f32 value = 0.0f;
        auto *service = UIService();
        return service != nullptr && service->GetProgress(_hud, _element, value) ? value : 0.0f;
    }

    void ScriptUIProgressBar::SetValue(f32 value) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetProgress(_hud, _element, value))
            LOG_WARNING("ui progress_bar:set_value failed (stale or incompatible handle)");
    }

    bool ScriptUIProgressBar::IsVisible() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsElementVisible(_hud, _element);
    }

    void ScriptUIProgressBar::SetVisible(bool visible) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetElementVisible(_hud, _element, visible))
            LOG_WARNING("ui progress_bar:set_visible failed (stale handle)");
    }

    bool ScriptUIButton::IsValid() const
    {
        return ResolveTyped<UI::Button>(_hud, _element) != nullptr;
    }

    void ScriptUIButton::SetText(const String &text) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetText(_hud, _element, text))
            LOG_WARNING("ui button:set_text failed (stale or incompatible handle)");
    }

    String ScriptUIButton::GetText() const
    {
        String text;
        auto *service = UIService();
        return service != nullptr && service->GetText(_hud, _element, text) ? text : String{};
    }

    bool ScriptUIButton::IsVisible() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsElementVisible(_hud, _element);
    }

    void ScriptUIButton::SetVisible(bool visible) const
    {
        auto *service = UIService();
        if (service == nullptr || !service->SetElementVisible(_hud, _element, visible))
            LOG_WARNING("ui button:set_visible failed (stale handle)");
    }

    bool ScriptUIButton::Off(u64 subscription_id) const
    {
#if AILU_ENABLE_LUA_SCRIPTING
        auto *system = ScriptSystem::TryGet();
        return system != nullptr && system->Unsubscribe(static_cast<ScriptSubscriptionHandle>(subscription_id));
#else
        (void) subscription_id;
        return false;
#endif
    }

    bool ScriptUIListItem::IsValid() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsListItemValid(_handle);
    }

    ScriptUIElement ScriptUIListItem::FindElement(const String &name) const
    {
        const auto handle = FindItemElement(_handle, name);
        return {handle._widget, handle._element};
    }

    ScriptUIElement ScriptUIListItem::FindElementByGuid(const String &element_guid) const
    {
        auto *service = UIService();
        const Guid guid(element_guid);
        const auto handle = service != nullptr && guid.IsValid() ? service->FindItemElement(_handle, guid) : UI::GameUIElementHandle{};
        return {handle._widget, handle._element};
    }

    ScriptUIText ScriptUIListItem::FindText(const String &name) const
    {
        const auto handle = TypedHandle<UI::Text>(FindItemElement(_handle, name));
        return {handle._widget, handle._element};
    }

    ScriptUIImage ScriptUIListItem::FindImage(const String &name) const
    {
        const auto handle = TypedHandle<UI::Image>(FindItemElement(_handle, name));
        return {handle._widget, handle._element};
    }

    ScriptUIProgressBar ScriptUIListItem::FindProgressBar(const String &name) const
    {
        const auto handle = TypedHandle<UI::ProgressBar>(FindItemElement(_handle, name));
        return {handle._widget, handle._element};
    }

    ScriptUIButton ScriptUIListItem::FindButton(const String &name) const
    {
        const auto handle = TypedHandle<UI::Button>(FindItemElement(_handle, name));
        return ButtonValue(handle);
    }

    ScriptUISlider ScriptUIListItem::FindSlider(const String &name) const
    {
        const auto handle = TypedHandle<UI::Slider>(FindItemElement(_handle, name));
        return {handle._widget, handle._element};
    }

    ScriptUICheckBox ScriptUIListItem::FindCheckBox(const String &name) const
    {
        const auto handle = TypedHandle<UI::CheckBox>(FindItemElement(_handle, name));
        return {handle._widget, handle._element};
    }

    bool ScriptUIList::IsValid() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsListValid(_handle);
    }

    bool ScriptUIList::SetKeys(Vector<String> keys) const
    {
        auto *service = UIService();
        String error;
        const bool success = service != nullptr && service->SetListKeys(_handle, keys, &error);
        if (!success)
        {
            LOG_WARNING("ui list:set_keys failed: {}", error);
        }
        return success;
    }

    ScriptUIListItem ScriptUIList::FindItem(const String &key) const
    {
        auto *service = UIService();
        return {service != nullptr ? service->FindListItem(_handle, key) : UI::GameUIListItemHandle{}};
    }

    bool ScriptUIList::Destroy() const
    {
        auto *service = UIService();
        return service != nullptr && service->DestroyList(_handle);
    }

    ScriptUIElement ScriptUIHud::FindElement(const String &name) const
    {
        const auto handle = FindNamedElement(_handle, name, "find_element");
        return {handle._widget, handle._element};
    }

    ScriptUIElement ScriptUIHud::FindElementByGuid(const String &element_guid) const
    {
        const auto handle = FindGuidElement(_handle, element_guid);
        return {handle._widget, handle._element};
    }

    ScriptUISlider ScriptUIHud::FindSlider(const String &name) const
    {
        const auto handle = FindTypedElement<UI::Slider>(_handle, name, "find_control");
        return {handle._widget, handle._element};
    }

    ScriptUICheckBox ScriptUIHud::FindCheckBox(const String &name) const
    {
        const auto handle = FindTypedElement<UI::CheckBox>(_handle, name, "find_control");
        return {handle._widget, handle._element};
    }

    ScriptUIText ScriptUIHud::FindTextByGuid(const String &element_guid) const
    {
        const auto handle = TypedHandle<UI::Text>(FindGuidElement(_handle, element_guid));
        return {handle._widget, handle._element};
    }

    ScriptUIImage ScriptUIHud::FindImageByGuid(const String &element_guid) const
    {
        const auto handle = TypedHandle<UI::Image>(FindGuidElement(_handle, element_guid));
        return {handle._widget, handle._element};
    }

    ScriptUIProgressBar ScriptUIHud::FindProgressBarByGuid(const String &element_guid) const
    {
        const auto handle = TypedHandle<UI::ProgressBar>(FindGuidElement(_handle, element_guid));
        return {handle._widget, handle._element};
    }

    ScriptUIButton ScriptUIHud::FindButtonByGuid(const String &element_guid) const
    {
        const auto handle = TypedHandle<UI::Button>(FindGuidElement(_handle, element_guid));
        return ButtonValue(handle);
    }

    ScriptUISlider ScriptUIHud::FindSliderByGuid(const String &element_guid) const
    {
        const auto handle = TypedHandle<UI::Slider>(FindGuidElement(_handle, element_guid));
        return {handle._widget, handle._element};
    }

    ScriptUICheckBox ScriptUIHud::FindCheckBoxByGuid(const String &element_guid) const
    {
        const auto handle = TypedHandle<UI::CheckBox>(FindGuidElement(_handle, element_guid));
        return {handle._widget, handle._element};
    }

    ScriptUIList ScriptUIHud::CreateList(const String &container_name, const ScriptAssetValue &row_template) const
    {
        auto *service = UIService();
        if (service == nullptr || !row_template.IsValid() || ScriptAssetValue::ResolveType(row_template._asset_type) != WidgetAsset::StaticType())
        {
            return {};
        }
        const auto container = FindNamedElement(_handle, container_name, "create_list");
        if (!container.IsValid())
        {
            return {};
        }
        const auto source = AssetSystem::Get().Load<WidgetAsset>(row_template._guid);
        String error;
        const auto handle = service->CreateList(_handle, container._element, source, &error);
        if (!service->IsListValid(handle))
        {
            LOG_WARNING("ui:create_list failed: {}", error);
            return {};
        }
#if AILU_ENABLE_LUA_SCRIPTING
        if (auto *scripts = ScriptSystem::TryGet(); scripts != nullptr)
        {
            scripts->OwnUIList(handle);
        }
#endif
        return {handle};
    }

    bool ScriptUIHud::IsValid() const
    {
        auto *service = UIService();
        return service != nullptr && service->GetWidget(_handle) != nullptr;
    }

    ScriptUIText ScriptUIHud::FindText(const String &name) const
    {
        const UI::GameUIElementHandle handle = FindTypedElement<UI::Text>(_handle, name, "find_text");
        return ScriptUIText{handle._widget, handle._element};
    }

    ScriptUIImage ScriptUIHud::FindImage(const String &name) const
    {
        const UI::GameUIElementHandle handle = FindTypedElement<UI::Image>(_handle, name, "find_image");
        return ScriptUIImage{handle._widget, handle._element};
    }

    ScriptUIProgressBar ScriptUIHud::FindProgressBar(const String &name) const
    {
        const UI::GameUIElementHandle handle = FindTypedElement<UI::ProgressBar>(_handle, name, "find_progress_bar");
        return ScriptUIProgressBar{handle._widget, handle._element};
    }

    ScriptUIButton ScriptUIHud::FindButton(const String &name) const
    {
        const UI::GameUIElementHandle handle = FindTypedElement<UI::Button>(_handle, name, "find_button");
        ScriptUIButton button{handle._widget, handle._element, {}};
        if (auto *service = UIService(); service != nullptr && handle.IsValid())
            button._on_click = service->GetGuardedButtonClickView(handle);
        return button;
    }

    bool ScriptUIHud::Show(bool visible) const
    {
        auto *service = UIService();
        return service != nullptr && service->ShowWidget(_handle, visible);
    }

    bool ScriptUIHud::IsVisible() const
    {
        auto *service = UIService();
        return service != nullptr && service->IsWidgetVisible(_handle);
    }

    bool ScriptUIHud::SetBlocking(bool blocking) const
    {
        auto *service = UIService();
        return service != nullptr &&
               service->SetInputMode(_handle, blocking ? UI::EGameUIInputMode::kBlocking : UI::EGameUIInputMode::kNonBlocking);
    }

    bool ScriptUIHud::IsBlocking() const
    {
        auto *service = UIService();
        return service != nullptr && service->GetInputMode(_handle) == UI::EGameUIInputMode::kBlocking;
    }

    bool ScriptUIHud::Focus(const String &element_name) const
    {
        auto *service = UIService();
        return service != nullptr && service->FocusElementByName(_handle, element_name);
    }

    bool ScriptUIHud::OffCancel(u64 subscription_id) const
    {
#if AILU_ENABLE_LUA_SCRIPTING
        auto *system = ScriptSystem::TryGet();
        return system != nullptr && system->Unsubscribe(static_cast<ScriptSubscriptionHandle>(subscription_id));
#else
        (void) subscription_id;
        return false;
#endif
    }

    bool ScriptUIHud::Destroy() const
    {
        auto *service = UIService();
        return service != nullptr && service->DestroyWidget(_handle);
    }

    ScriptUIHud ScriptUI::CreateWidget(const String &asset_path)
    {
        auto *service = UIService();
        if (service == nullptr)
        {
            LOG_ERROR("ui.create_widget: GameUIService is unavailable");
            return {};
        }
        // Resolve any scene declaration first, including calls made during the first on_create.
        service->GetSceneHudHandle();
        const UI::GameUIHandle handle = service->CreateWidget(asset_path, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kScreen);
        if (!handle.IsValid())
        {
            LOG_ERROR("ui.create_widget: failed to instantiate '{}'", asset_path);
            return {};
        }
#if AILU_ENABLE_LUA_SCRIPTING
        if (auto *scripts = ScriptSystem::TryGet())
            scripts->OwnWidget(handle);
#endif
        return ScriptUIHud{handle, service->GetGuardedWidgetCancelView(handle)};
    }

    ScriptUIHud ScriptUI::CreateWidget(const ScriptAssetValue &asset)
    {
        if (ScriptAssetValue::ResolveType(asset._asset_type) != WidgetAsset::StaticType() || !asset.IsValid())
        {
            LOG_ERROR("ui.create_widget: expected a registered Widget reference");
            return {};
        }
        return CreateWidget(AssetSystem::Get().GuidToAssetPath(asset._guid));
    }

    ScriptUIHud ScriptUI::GetSceneHud()
    {
        auto *service = UIService();
        const UI::GameUIHandle handle = service != nullptr ? service->GetSceneHudHandle() : UI::GameUIHandle{};
        return ScriptUIHud{handle, service != nullptr && handle.IsValid() ? service->GetGuardedWidgetCancelView(handle) : UI::GameUIEventView{}};
    }

    void ScriptUI::SetScaleMode(const String &mode, f32 match_width_or_height)
    {
        auto *service = UIService();
        if (service == nullptr)
            return;
        UI::GameUIScalerConfig config = service->GetScalerConfig();
        if (mode == "constant_pixel_size" || mode == "ConstantPixelSize")
            config._mode = UI::EGameUIScaleMode::kConstantPixelSize;
        else if (mode == "scale_with_screen_size" || mode == "ScaleWithScreenSize")
            config._mode = UI::EGameUIScaleMode::kScaleWithScreenSize;
        else if (mode == "letterbox" || mode == "Letterbox")
            config._mode = UI::EGameUIScaleMode::kLetterbox;
        else
            config._mode = UI::EGameUIScaleMode::kExpand;
        config._match_width_or_height = match_width_or_height;
        service->SetScalerConfig(config);
    }

    void ScriptUI::SetReferenceResolution(f32 width, f32 height)
    {
        auto *service = UIService();
        if (service == nullptr)
            return;
        UI::GameUIScalerConfig config = service->GetScalerConfig();
        config._reference_resolution = {width, height};
        service->SetScalerConfig(config);
    }
}// namespace Ailu

