#include "Framework/Script/ScriptUI.h"

#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Script/ScriptSystem.h"
#include "UI/Basic.h"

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

        UI::GameUIElementHandle FindElement(const UI::GameUIHandle &hud, const String &name, const char *api_name)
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
            const UI::GameUIElementHandle handle = FindElement(hud, name, api_name);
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
    }// namespace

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
            button._on_click = service->GetButtonClickView(handle);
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
        return ScriptUIHud{handle, service->GetWidgetCancelView(handle)};
    }

    ScriptUIHud ScriptUI::CreateWidget(const ScriptAssetValue &asset)
    {
        if (ScriptAssetValue::ResolveType(asset._asset_type) != WidgetAsset::StaticType() || !asset.IsValid())
        {
            LOG_ERROR("ui.create_widget: expected a registered Widget reference");
            return {};
        }
        return CreateWidget(ResourceMgr::Get().GuidToAssetPath(asset._guid));
    }

    ScriptUIHud ScriptUI::GetSceneHud()
    {
        auto *service = UIService();
        const UI::GameUIHandle handle = service != nullptr ? service->GetSceneHudHandle() : UI::GameUIHandle{};
        return ScriptUIHud{handle, service != nullptr && handle.IsValid() ? service->GetWidgetCancelView(handle) : Delegate<>::EventView{}};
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

