#pragma once

#include "Framework/Script/ScriptSystem.h"

#if AILU_ENABLE_LUA_SCRIPTING
#include <sol/sol.hpp>
#include "Framework/Script/ScriptCamera.h"
#include "Framework/Script/ScriptDeclarations.h"
#include "Framework/Script/ScriptEngine.h"
#include "Framework/Script/ScriptEntity.h"
#include "Framework/Script/ScriptLuaBindingRegistry.h"
#include "Framework/Script/ScriptAnimator.h"
#include "Framework/Script/ScriptCollider2D.h"
#include "Framework/Script/ScriptScene.h"
#include "Framework/Script/ScriptTime.h"
#include "Input/InputSystem.h"
#include "Physics/2D/Physics2D.h"
#include "Scene/Scene.h"
#include "UI/GameUI.h"
#include "UI/Animation/UIAnimation.h"

namespace Ailu
{
    struct ScriptSystem::ScriptInstanceKey
    {
        SceneManagement::Scene *_scene = nullptr;
        ECS::Entity _entity = ECS::kInvalidEntity;

        bool operator==(const ScriptInstanceKey &other) const = default;
    };

    struct ScriptSystem::ScriptInstanceKeyHasher
    {
        size_t operator()(const ScriptInstanceKey &key) const
        {
            return std::hash<SceneManagement::Scene *>{}(key._scene) ^ (std::hash<ECS::Entity>{}(key._entity) << 1u);
        }
    };

    struct ScriptSystem::ScriptCallbackEpoch {};

    struct ScriptSystem::OwnedUIAnimation
    {
        UI::GameUIElementHandle _target;
        UI::UIAnimationHandle _animation;
    };

    struct ScriptSystem::ScriptInstance
    {
        Guid _script_asset = Guid::EmptyGuid();
        String _resolved_script_path;
        u32 _loaded_script_version = 0u;
        u32 _observed_script_version = 0u;
        bool _is_initialized = false;
        bool _is_enabled = false;
        bool _faulted = false;
        String _last_error;
        sol::table _instance;
        sol::protected_function _on_create, _on_enable, _on_disable, _on_fixed_update, _on_update, _on_late_update, _on_destroy, _on_reload;
        Ref<ScriptCallbackEpoch> _callback_epoch = MakeRef<ScriptCallbackEpoch>();
        Vector<ScriptSubscriptionHandle> _subscriptions;
        Vector<UI::GameUIHandle> _owned_widgets;
        Vector<UI::GameUIListHandle> _owned_ui_lists;
        Vector<OwnedUIAnimation> _owned_ui_animations;
    };

    struct ScriptSystem::ScriptColliderEventSource
    {
        ScriptCollider2D::CollisionEventRouter _on_collision_enter;
        ScriptCollider2D::CollisionEventRouter _on_collision_exit;
        ScriptCollider2D::CollisionEventRouter _on_trigger_enter;
        ScriptCollider2D::CollisionEventRouter _on_trigger_exit;
    };

    struct ScriptSystem::ScriptAnimatorEventSource
    {
        ScriptAnimator::AnimationEventRouter _on_event;
    };

    struct ScriptSystem::ScriptPrototype
    {
        String _resolved_path;
        String _source_hash;
        u32 _version = 0u;
        sol::table _prototype;
        Vector<ScriptPropertyDeclaration> _property_declarations;
    };

    struct ScriptSystem::ScriptSubscription
    {
        std::function<void()> _unsubscribe;
    };

    struct ScriptSystem::Impl
    {
        struct CallbackContext
        {
            ScriptInstanceKey _owner;
            Weak<ScriptCallbackEpoch> _epoch;
        };

        sol::state _lua;
        sol::protected_function _traceback;
        HashMap<ScriptInstanceKey, ScriptInstance, ScriptInstanceKeyHasher> _instances;
        HashMap<String, ScriptPrototype> _prototypes;
        HashMap<String, ScriptReloadStatus> _reload_results;
        String _loading_script_key, _loading_script_directory;
        struct RequireFrame
        {
            String _name, _path;
            std::unordered_set<String> _children;
        };
        Vector<RequireFrame> _require_stack;
        std::unordered_set<String> _loading_modules;
        HashMap<String, String> _module_paths;
        HashMap<String, std::unordered_set<String>> _module_children, _script_modules, _invalid_modules;
        HashMap<ScriptSubscriptionHandle, ScriptSubscription> _subscriptions;
        ScriptInstance *_currently_invoking_instance = nullptr;
        ScriptSubscriptionHandle _next_subscription_id = 1u;
        InputSystem::ActionEventListenerId _input_event_listener_id = 0u;
        HashMap<Physics2DWorld *, u32> _physics_contact_bridges;
        HashMap<ScriptInstanceKey, Scope<ScriptColliderEventSource>, ScriptInstanceKeyHasher> _collider_event_sources;
        HashMap<ScriptInstanceKey, Scope<ScriptAnimatorEventSource>, ScriptInstanceKeyHasher> _animator_event_sources;
    };

    template<typename... Args>
    bool ScriptSystem::InvokeLuaCallback(ScriptInstance &instance, sol::protected_function &callback, Args &&...args)
    {
        ScriptInstance *previous_instance = _impl->_currently_invoking_instance;
        _impl->_currently_invoking_instance = &instance;
        if (_impl->_traceback.valid())
        {
            callback.set_error_handler(_impl->_traceback);
        }
        sol::protected_function_result result = callback(std::forward<Args>(args)...);
        _impl->_currently_invoking_instance = previous_instance;
        if (result.valid())
        {
            return true;
        }
        sol::error error = result;
        ReportError(instance._resolved_script_path.empty() ? instance._script_asset.ToString() : instance._resolved_script_path, error);
        instance._faulted = true;
        instance._last_error = error.what();
        return false;
    }

    template<typename... Args>
    bool ScriptSystem::InvokeComponentMethod(ScriptInstance &instance, sol::protected_function &function, Args &&...args)
    {
        if (!function.valid())
        {
            return true;
        }
        ScriptInstance *previous_instance = _impl->_currently_invoking_instance;
        _impl->_currently_invoking_instance = &instance;
        if (_impl->_traceback.valid())
        {
            function.set_error_handler(_impl->_traceback);
        }
        sol::protected_function_result result = function(instance._instance, std::forward<Args>(args)...);
        _impl->_currently_invoking_instance = previous_instance;
        if (result.valid())
        {
            return true;
        }
        sol::error error = result;
        ReportError(instance._resolved_script_path.empty() ? instance._script_asset.ToString() : instance._resolved_script_path, error);
        instance._faulted = true;
        instance._last_error = error.what();
        return false;
    }
}
#endif
