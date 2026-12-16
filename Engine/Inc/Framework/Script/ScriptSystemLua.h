#pragma once

#include "Framework/Script/ScriptSystem.h"

#if AILU_ENABLE_LUA_SCRIPTING
#include <sol/sol.hpp>

namespace Ailu
{
    template<typename EventViewType>
    ScriptSubscriptionHandle ScriptSystem::BindLuaDelegate(EventViewType event_view, sol::protected_function callback)
    {
        const std::shared_ptr<void> callback_context = CaptureCurrentCallbackContext(callback);
        if (!callback_context)
        {
            return 0u;
        }
        const auto delegate_handle = event_view.Subscribe([this, callback_context, callback = std::move(callback)](auto &&...args) mutable
        {
            const CallbackInvocationToken token = BeginExternalLuaCallback(callback_context, callback);
            if (!token._is_valid)
            {
                return;
            }
            sol::protected_function_result result = callback(std::forward<decltype(args)>(args)...);
            FinishExternalLuaCallback(callback_context, std::move(result), token);
        });
        const ScriptSubscriptionHandle subscription_id = RegisterSubscription(
            callback_context, [event_view, delegate_handle]() mutable { event_view.Unsubscribe(delegate_handle); });
        if (subscription_id == 0u)
        {
            event_view.Unsubscribe(delegate_handle);
        }
        return subscription_id;
    }

    template<typename EventViewType, typename KeyType>
    ScriptSubscriptionHandle ScriptSystem::BindLuaEventRouter(EventViewType event_view, const KeyType &key,
                                                               sol::protected_function callback)
    {
        const std::shared_ptr<void> callback_context = CaptureCurrentCallbackContext(callback);
        if (!callback_context)
        {
            return 0u;
        }
        const auto event_handle = event_view.Subscribe(key, [this, callback_context, callback = std::move(callback)](auto &&...args) mutable
        {
            const CallbackInvocationToken token = BeginExternalLuaCallback(callback_context, callback);
            if (!token._is_valid)
            {
                return;
            }
            sol::protected_function_result result = callback(std::forward<decltype(args)>(args)...);
            FinishExternalLuaCallback(callback_context, std::move(result), token);
        });
        const ScriptSubscriptionHandle subscription_id = RegisterSubscription(
            callback_context, [event_view, event_handle]() mutable { event_view.Unsubscribe(event_handle); });
        if (subscription_id == 0u)
        {
            event_view.Unsubscribe(event_handle);
        }
        return subscription_id;
    }
}
#endif
