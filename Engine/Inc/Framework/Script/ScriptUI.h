#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Delegate.h"
#include "Framework/Math/Guid.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "UI/GameUI.h"

#include "generated/ScriptUI.gen.h"

namespace Ailu
{
    ASTRUCT(Script)
    struct AILU_API ScriptUIText
    {
        GENERATED_BODY()

        UI::GameUIHandle _hud;
        Guid _element = Guid::EmptyGuid();

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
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
        Delegate<>::EventView _on_click;

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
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
    struct AILU_API ScriptUIHud
    {
        GENERATED_BODY()

        UI::GameUIHandle _handle;
        Delegate<>::EventView _on_cancel;

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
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
