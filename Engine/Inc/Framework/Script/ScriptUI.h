#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Delegate.h"
#include "Framework/Math/Guid.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "UI/GameUI.h"
#include "UI/Animation/UIAnimation.h"

#include "generated/ScriptUI.gen.h"

namespace Ailu
{
    // Animation state is sampled from UIManager's real-time UI clock, independent of game pause/time scale.
    ASTRUCT(Script)
    struct AILU_API ScriptUIAnimation
    {
        GENERATED_BODY()
        UI::GameUIElementHandle _target;
        UI::UIAnimationHandle _animation;
        AFUNCTION(ScriptProperty)
        bool IsPlaying() const;
        AFUNCTION(Script)
        String State() const;
        AFUNCTION(Script)
        bool Cancel() const;
        AFUNCTION(Script)
        bool Complete() const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIElement
    {
        GENERATED_BODY()
        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();
        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        bool IsEnabled() const;
        AFUNCTION(Script)
        void SetEnabled(bool enabled) const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        void SetVisible(bool visible) const;
        // Presentation only: fading does not change hit testing, visibility or authored opacity.
        AFUNCTION(Script)
        ScriptUIAnimation FadeTo(f32 opacity, f32 duration, const String &ease) const;
        AFUNCTION(Script)
        ScriptUIAnimation TranslateTo(f32 x, f32 y, f32 duration, const String &ease) const;
        AFUNCTION(Script)
        ScriptUIAnimation ScaleTo(f32 x, f32 y, f32 duration, const String &ease) const;
        AFUNCTION(ScriptProperty)
        f32 GetOpacityMultiplier() const;
        AFUNCTION(ScriptProperty)
        Vector2f GetTranslationOffset() const;
        AFUNCTION(ScriptProperty)
        Vector2f GetScaleMultiplier() const;
        AFUNCTION(Script)
        bool ResetPresentation(const String &property) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIText
    {
        GENERATED_BODY()

        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        bool IsEnabled() const;
        AFUNCTION(Script)
        void SetEnabled(bool enabled) const;
        AFUNCTION(Script)
        void SetText(const String &text) const;
        AFUNCTION(ScriptProperty)
        String GetText() const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        void SetVisible(bool visible) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIImage
    {
        GENERATED_BODY()

        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        bool IsEnabled() const;
        AFUNCTION(Script)
        void SetEnabled(bool enabled) const;
        // Accepts project:// or engine:// texture asset paths; the service pins the loaded texture.
        AFUNCTION(Script)
        void SetTexture(const String &asset_path) const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        void SetVisible(bool visible) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIProgressBar
    {
        GENERATED_BODY()

        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        bool IsEnabled() const;
        AFUNCTION(Script)
        void SetEnabled(bool enabled) const;
        AFUNCTION(ScriptProperty)
        f32 GetValue() const;
        AFUNCTION(Script)
        void SetValue(f32 value) const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        void SetVisible(bool visible) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIButton
    {
        GENERATED_BODY()

        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();
        UI::GameUIEventView _on_click;

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        bool IsEnabled() const;
        AFUNCTION(Script)
        void SetEnabled(bool enabled) const;
        AFUNCTION(Script)
        void SetText(const String &text) const;
        AFUNCTION(ScriptProperty)
        String GetText() const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        void SetVisible(bool visible) const;
        // Subscription is owned by the invoking script instance and auto-cancelled on reload/unload.
        AEVENT(Script)
        void OnClick();
        // Releases a subscription token returned by on_click.
        AFUNCTION(Script)
        bool Off(u64 subscription_id) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUISlider
    {
        GENERATED_BODY()
        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();
        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        bool IsEnabled() const;
        AFUNCTION(Script)
        void SetEnabled(bool enabled) const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        void SetVisible(bool visible) const;
        AFUNCTION(ScriptProperty)
        f32 GetValue() const;
        // Data update through the native setter; does not synthesize user input or a value-change callback.
        AFUNCTION(Script)
        bool SetValue(f32 value) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUICheckBox
    {
        GENERATED_BODY()
        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();
        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(ScriptProperty)
        bool IsEnabled() const;
        AFUNCTION(Script)
        void SetEnabled(bool enabled) const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        void SetVisible(bool visible) const;
        AFUNCTION(ScriptProperty)
        bool IsChecked() const;
        // Data update through the native setter; does not synthesize user input or a value-change callback.
        AFUNCTION(Script)
        bool SetChecked(bool value) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIListItem
    {
        GENERATED_BODY()
        UI::GameUIListItemHandle _handle;
        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        AFUNCTION(Script)
        ScriptUIElement FindElement(const String &name) const;
        AFUNCTION(Script)
        ScriptUIElement FindElementByGuid(const String &element_guid) const;
        AFUNCTION(Script)
        ScriptUIText FindText(const String &name) const;
        AFUNCTION(Script)
        ScriptUIImage FindImage(const String &name) const;
        AFUNCTION(Script)
        ScriptUIProgressBar FindProgressBar(const String &name) const;
        AFUNCTION(Script)
        ScriptUIButton FindButton(const String &name) const;
        AFUNCTION(Script)
        ScriptUISlider FindSlider(const String &name) const;
        AFUNCTION(Script)
        ScriptUICheckBox FindCheckBox(const String &name) const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIList
    {
        GENERATED_BODY()
        UI::GameUIListHandle _handle;
        AFUNCTION(ScriptProperty)
        bool IsValid() const;
        // Value parameter lets sol2 convert a Lua sequence; native SetListKeys still receives a const reference.
        AFUNCTION(Script)
        bool SetKeys(Vector<String> keys) const;
        AFUNCTION(Script)
        ScriptUIListItem FindItem(const String &key) const;
        AFUNCTION(Script)
        bool Destroy() const;
    };

    ASTRUCT(Script)
    struct AILU_API ScriptUIHud
    {
        GENERATED_BODY()

        UI::GameUIHandle _handle;
        UI::GameUIEventView _on_cancel;

        AFUNCTION(ScriptProperty)
        bool IsValid() const;

        AFUNCTION(Script)
        ScriptUIElement FindElement(const String &name) const;
        AFUNCTION(Script)
        ScriptUIElement FindElementByGuid(const String &element_guid) const;
        AFUNCTION(Script)
        ScriptUISlider FindSlider(const String &name) const;
        AFUNCTION(Script)
        ScriptUICheckBox FindCheckBox(const String &name) const;
        // Typed asset references participate in existing ScriptDeclarations/BuildAssetGraph closure; no string loader.
        AFUNCTION(Script)
        ScriptUIList CreateList(const String &container_name, const ScriptAssetValue &row_template) const;
        AFUNCTION(Script)
        ScriptUIText FindTextByGuid(const String &element_guid) const;
        AFUNCTION(Script)
        ScriptUIImage FindImageByGuid(const String &element_guid) const;
        AFUNCTION(Script)
        ScriptUIProgressBar FindProgressBarByGuid(const String &element_guid) const;
        AFUNCTION(Script)
        ScriptUIButton FindButtonByGuid(const String &element_guid) const;
        AFUNCTION(Script)
        ScriptUISlider FindSliderByGuid(const String &element_guid) const;
        AFUNCTION(Script)
        ScriptUICheckBox FindCheckBoxByGuid(const String &element_guid) const;

        AFUNCTION(Script)
        ScriptUIText FindText(const String &name) const;
        AFUNCTION(Script)
        ScriptUIImage FindImage(const String &name) const;
        AFUNCTION(Script)
        ScriptUIProgressBar FindProgressBar(const String &name) const;
        AFUNCTION(Script)
        ScriptUIButton FindButton(const String &name) const;
        AFUNCTION(Script)
        bool Show(bool visible) const;
        AFUNCTION(ScriptProperty)
        bool IsVisible() const;
        AFUNCTION(Script)
        bool SetBlocking(bool blocking) const;
        AFUNCTION(ScriptProperty)
        bool IsBlocking() const;
        AFUNCTION(Script)
        bool Focus(const String &element_name) const;
        AEVENT(Script)
        void OnCancel();
        AFUNCTION(Script)
        bool OffCancel(u64 subscription_id) const;
        AFUNCTION(Script)
        bool Destroy() const;
    };

    // Global Lua table `ui`. Handles are validated on every call; stale handles return invalid
    // wrappers/false instead of touching a destroyed widget or scene.
    ASTRUCT(Script; Global="ui")
    struct AILU_API ScriptUI
    {
        GENERATED_BODY()

        // Always creates an independent scene-owned instance. Component callback creations also release on script reload/destruction.
        AFUNCTION(Script)
        static ScriptUIHud CreateWidget(const String &asset_path);
        AFUNCTION(Script)
        static ScriptUIHud CreateWidget(const ScriptAssetValue &asset);
        // Returns the HUD instantiated from SceneAssetDocument._game_ui_asset_guid, if any.
        AFUNCTION(Script)
        static ScriptUIHud GetSceneHud();
        AFUNCTION(Script)
        static void SetScaleMode(const String &mode, f32 match_width_or_height);
        AFUNCTION(Script)
        static void SetReferenceResolution(f32 width, f32 height);
    };
}// namespace Ailu
