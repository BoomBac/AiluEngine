#pragma once
#ifndef __SCRIPT_SYSTEM_H__
#define __SCRIPT_SYSTEM_H__

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Math/Guid.h"
#include "Animation/AnimationEvent.h"
#include "Framework/Script/ScriptInput.h"
#include "Framework/Script/ScriptAnimator.h"
#include "Framework/Script/ScriptCollider2D.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Core/String.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>

#if AILU_ENABLE_LUA_SCRIPTING
#include <sol/forward.hpp>
namespace sol
{
    struct load_result;
    class error;
}
#endif

namespace Ailu
{
    using ScriptSubscriptionHandle = u64;

    namespace SceneManagement { class Scene; }
    namespace ECS { struct ScriptComponent; }
    struct ScriptEntity;
    struct InputActionEvent;
    namespace UI
    {
        struct GameUIHandle;
        struct GameUIElementHandle;
        struct GameUIListHandle;
        struct UIAnimationHandle;
    }

    struct PhysicsContact2D;
    class AILU_API Physics2DWorld;

    // Main-thread snapshot. A ready prototype can still have instances awaiting their first update.
    struct ScriptReloadStatus
    {
        bool _available = false;
        String _source_hash, _active_hash, _status = "unavailable", _message;
        u32 _generation = 0u, _instance_count = 0u, _adopted_count = 0u, _failed_count = 0u, _line = 0u, _observed_count = 0u;
    };

    class AILU_API ScriptSystem final
    {
#if AILU_ENABLE_LUA_SCRIPTING
        struct Impl;
        struct ScriptInstanceKey;
        struct ScriptInstanceKeyHasher;
        struct ScriptInstance;
        struct ScriptPrototype;
        struct ScriptCallbackEpoch;
        struct OwnedUIAnimation;
        struct ScriptColliderEventSource;
        struct ScriptAnimatorEventSource;
        struct ScriptSubscription;
        struct CallbackInvocationToken
        {
            ScriptInstance *_previous_instance = nullptr;
            Ref<ScriptCallbackEpoch> _active_epoch;
            bool _is_valid = false;
        };
        Scope<Impl> _impl;
#endif
    public:
        // Gameplay telemetry emitted by Lua through the global gameplay.emit_event.
        // The sink is owner-scoped; GameplayRunSession sets it for the duration of
        // a run and clears it on stop so no script can write into a dead session.
        using GameplayEventSink = std::function<void(StringView type, StringView entity_guid, StringView payload)>;

        static ScriptSystem &Get();
        static ScriptSystem *TryGet();
        static void Init();
        static void Shutdown();

        ScriptSystem();
        ~ScriptSystem();

        int Initialize();
        void Finalize();
        void Tick(f32 delta_time);

        bool RunFile(const String &path);
        bool RunString(const String &code, const String &chunk_name = "runtime_chunk");
        // Compiles a Lua chunk without executing it. Authoring tools use this to
        // report syntax errors before a script asset is written to disk.
        bool ValidateScriptSource(const String &source, const String &chunk_name, String &error);
        [[nodiscard]] ScriptReloadStatus GetScriptReloadStatus(const Guid &script_asset) const;
        [[nodiscard]] Vector<std::filesystem::path> GetTrackedSourceFiles() const;
        i32 GetGlobalInt(const String &name, i32 fallback = 0) const;
        f64 GetGlobalNumber(const String &name, f64 fallback = 0.0) const;
        bool GetGlobalBool(const String &name, bool fallback = false) const;
        void OnScriptFileChanged(const std::filesystem::path &path);
        void FixedUpdateComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component, f32 fixed_delta_time);
        void UpdateComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component, f32 delta_time);
        void LateUpdateComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component, f32 delta_time,
                                 f32 render_alpha);
        void DestroyComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component);
        // Inspector synchronization reads explicit declarations and safe literal defaults without executing Lua.
        bool SynchronizeComponentProperties(ECS::ScriptComponent &component);
        bool IsEnabled() const;
        f32 GetDeltaTime() const { return _last_delta_time; }
        f32 GetFixedDeltaTime() const { return _last_fixed_delta_time; }
        f32 GetRenderAlpha() const { return _last_render_alpha; }
        ScriptInput &GetInput();
        void SetGameplayEventSink(GameplayEventSink sink) { _gameplay_event_sink = std::move(sink); }
        void DispatchPhysicsContact(SceneManagement::Scene *scene, const PhysicsContact2D &contact);
        void DispatchAnimationEvents(SceneManagement::Scene *scene, std::span<const AnimationEventMessage> events);
        void OnSceneDestroyed(SceneManagement::Scene *scene);

#if AILU_ENABLE_LUA_SCRIPTING
        // Include ScriptSystemLua.h when instantiating the event binding templates.
        template<typename EventViewType>
        ScriptSubscriptionHandle BindLuaDelegate(EventViewType event_view, sol::protected_function callback);

        template<typename EventViewType, typename KeyType>
        ScriptSubscriptionHandle BindLuaEventRouter(EventViewType event_view, const KeyType &key, sol::protected_function callback);

        sol::state &GetState();
        const sol::state &GetState() const;
        bool Unsubscribe(ScriptSubscriptionHandle subscription_id);
        [[nodiscard]] size_t ActiveSubscriptionCount() const;
        // Widgets created during a component callback are released with that script instance, including hot reload.
        void OwnWidget(UI::GameUIHandle widget);
        // Borrowed HUD content is tracked by exact typed handles, separately from whole owned widgets.
        void OwnUIList(UI::GameUIListHandle list);
        void OwnUIAnimation(UI::GameUIElementHandle target, UI::UIAnimationHandle animation);
        ScriptSubscriptionHandle BindPhysics3DContact(SceneManagement::Scene &scene, ECS::Entity entity, sol::protected_function callback);
        ScriptCollider2D::EventViews GetColliderEventViews(SceneManagement::Scene *scene, ECS::Entity entity);
        ScriptAnimator::AnimationEventRouter::EventView GetAnimatorEventView(SceneManagement::Scene *scene,
                                                                               ECS::Entity entity);
#endif

    private:
#if AILU_ENABLE_LUA_SCRIPTING
        void RegisterCoreBindings();
        void EmitGameplayEvent(const String &type, const String &payload);
        bool ExecuteChunk(sol::load_result &&chunk, const String &chunk_name);
        void ReportError(const String &source, const sol::error &error) const;
        bool LoadComponentInstance(const ScriptInstanceKey &key, ECS::ScriptComponent &component, const ScriptEntity &entity);
        bool LoadPrototype(const Guid &script_asset, const std::filesystem::path &resolved_path, ScriptPrototype &prototype);
        void SynchronizeScriptProperties(ECS::ScriptComponent &component, const ScriptPrototype &prototype);
        void InjectScriptProperties(const ECS::ScriptComponent &component, SceneManagement::Scene *scene, sol::table &instance) const;
        bool EnsureComponentReady(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component);
        bool SynchronizeComponentEnabledState(ScriptInstance &instance, bool is_enabled);
        void CacheLifecycleFunctions(ScriptInstance &instance);
        std::optional<ScriptInstanceKey> FindInstanceKey(const ScriptInstance *instance) const;
        ScriptSubscriptionHandle RegisterSubscription(const ScriptInstanceKey &owner, std::function<void()> unsubscribe);
        std::shared_ptr<void> CaptureCurrentCallbackContext(const sol::protected_function &callback) const;
        ScriptSubscriptionHandle RegisterSubscription(const std::shared_ptr<void> &context, std::function<void()> unsubscribe);
        CallbackInvocationToken BeginExternalLuaCallback(const std::shared_ptr<void> &context, sol::protected_function &callback);
        void FinishExternalLuaCallback(const std::shared_ptr<void> &context, sol::protected_function_result result,
                                       const CallbackInvocationToken &token);
        void ClearSubscriptions(ScriptInstance &instance);
        void DispatchInputEvent(const InputActionEvent &event);
        template<typename... Args>
        bool InvokeLuaCallback(ScriptInstance &instance, sol::protected_function &callback, Args &&...args);

        template<typename... Args>
        bool InvokeComponentMethod(ScriptInstance &instance, sol::protected_function &function, Args &&...args);
        bool ProcessReload(const Guid &script_asset);
        void RebuildInstancesForPrototype(const Guid &script_asset);
        void PruneInvalidInstances();
        void EnsurePhysicsContactBridge(SceneManagement::Scene *scene);
        void ClearPhysicsContactBridges();

#endif
        ScriptInput _input;
        GameplayEventSink _gameplay_event_sink;
        HashMap<String, std::filesystem::path> _loaded_script_files;
        HashMap<String, u32> _script_versions;
        std::unordered_set<String> _pending_reload_assets;
        Queue<Guid> _reload_queue;
        bool _is_initialized = false;
        f32 _last_delta_time = 0.0f, _last_fixed_delta_time = 0.0f, _last_render_alpha = 0.0f;
    };
}

#endif
