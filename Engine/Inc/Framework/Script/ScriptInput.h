#pragma once

#include "Framework/Core/Delegate.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Script/ScriptAssetValue.h"

#include "generated/ScriptInput.gen.h"

namespace Ailu
{
    ASTRUCT(Script; Global="input")
    struct AILU_API ScriptInput
    {
        GENERATED_BODY()
        AFUNCTION(Script)
        bool Pressed(const String &action_name) const;
        AFUNCTION(Script)
        bool Released(const String &action_name) const;
        AFUNCTION(Script)
        bool Down(const String &action_name) const;
        AFUNCTION(Script)
        f32 Axis(const String &action_name) const;
        AFUNCTION(Script)
        Vector2f Axis2(const String &action_name) const;
        AFUNCTION(Script)
        bool IsPressed(const String &action_name) const;
        AFUNCTION(Script)
        bool HasAction(const String &action_name) const;
        AFUNCTION(Script)
        bool IsDown(const String &action_name) const;
        AFUNCTION(Script)
        f32 GetFloat(const String &action_name) const;
        AFUNCTION(Script)
        Vector2f GetVector2(const String &action_name) const;
        AFUNCTION(Script)
        bool LoadActionAsset(const String &asset_path) const;
        AFUNCTION(Script)
        bool LoadActionAsset(const ScriptAssetValue &asset) const;
        AFUNCTION(Script)
        bool PushContext(const String &context_name) const;
        AFUNCTION(Script)
        bool PopContext(const String &context_name) const;
        AFUNCTION(Script)
        bool SetRelativeMouseMode(bool enabled) const;
        AFUNCTION(Script)
        bool IsRelativeMouseMode() const;
        AFUNCTION(Script)
        bool IsRelativeMouseModeRequested() const;
        AFUNCTION(Script)
        bool Off(u64 subscription_id) const;
        AFUNCTION(Script)
        Vector2f ScreenPosition() const;
        AFUNCTION(Script)
        bool HasScreenPosition() const;
        DECLARE_EVENT_ROUTER(on_performed, String);
        DECLARE_EVENT_ROUTER(on_value_changed, String, f32);

        AEVENT(Script, KeyName = action_name)
        void OnPerformed(String action_name);
        AEVENT(Script, KeyName = action_name)
        void OnValueChanged(String action_name, f32 value);

        void NotifyPerformed(const String &action_name) { _on_performed_router.Invoke(action_name); }
        void NotifyValueChanged(const String &action_name, f32 value)
        {
            _on_value_changed_router.Invoke(action_name, value);
        }
    };
}
