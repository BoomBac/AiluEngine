#pragma once
#ifndef __GAME_UI_H__
#define __GAME_UI_H__

#include "Assets/AssetResidency.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Framework/Core/Delegate.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

namespace Ailu
{
    class Event;
    class Window;
    class WidgetAsset;
    class InputContext;
    class InputActionMap;

    namespace Render
    {
        class CommandBuffer;
        class RenderTexture;
        class Texture2D;
    }

    namespace SceneManagement
    {
        class Scene;
    }

    namespace UI
    {
        class Widget;
        class UIElement;
        class Button;
        class UITheme;
        struct UIEvent;
        enum class EUINavigation : u8;
        struct GameUIObservationEvent;
        struct GameUIObservationRequest;
        struct GameUIObservation;
        struct GameUIPointerProbe;
        struct GameUIInteractionRequest;
        struct GameUIInteractionReceipt;

        enum class EGameUIOwnership : u8
        {
            // Destroyed together with the scene that created the instance.
            kScene,
            // Survives scene changes and is released by GameUIService::Shutdown().
            kPersistent,
        };

        // Ordered groups; later groups draw on top.
        enum class EGameUILayer : u8
        {
            kHud,
            kScreen,
            kPopup,
        };

        enum class EGameUIScaleMode : u8
        {
            // 1:1 target pixels; widget layout size matches viewport output size.
            kConstantPixelSize,
            // Scales according to log-lerped width/height match against reference resolution.
            kScaleWithScreenSize,
            // Uniformly scales by min(view_w/design_w, view_h/design_h) and expands layout on the wider axis.
            kExpand,
            // Uniformly fits the design canvas inside the viewport, centering with letterbox bars.
            kLetterbox,
        };

        enum class EGameUIInputMode : u8
        {
            // Interactive controls consume pointer hits; empty/decorative areas pass through to gameplay.
            kNonBlocking,
            // Blocks gameplay mouse/keyboard/gamepad input while visible and owns a navigation focus scope.
            kBlocking,
        };

        struct GameUIScalerConfig
        {
            EGameUIScaleMode _mode = EGameUIScaleMode::kExpand;
            // Zero means use each WidgetAsset's authored DesignSize() (falling back to 1920x1080).
            Vector2f _reference_resolution = Vector2f::kZero;
            // Used by kScaleWithScreenSize: 0 matches width, 1 matches height, 0.5 blends evenly.
            f32 _match_width_or_height = 0.5f;

            friend bool operator==(const GameUIScalerConfig &, const GameUIScalerConfig &) = default;
        };

        struct GameUIViewportTransform
        {
            Vector2f _design_size = {1920.0f, 1080.0f};
            Vector2f _layout_size = {1920.0f, 1080.0f};
            Vector2f _scale = Vector2f::kOne;
            Vector2f _offset = Vector2f::kZero;
        };

        struct GameUIHandle
        {
            inline static constexpr u32 kInvalidIndex = ~0u;
            u32 _index = kInvalidIndex;
            u32 _generation = 0u;

            [[nodiscard]] bool IsValid() const { return _index != kInvalidIndex; }
            friend bool operator==(const GameUIHandle &, const GameUIHandle &) = default;
        };

        // A runtime element reference. The element GUID is the authored stable identity inside the
        // widget tree; the widget handle carries the instance generation so a destroyed/reused
        // GameUIService slot cannot resolve to a different widget.
        struct GameUIElementHandle
        {
            GameUIHandle _widget;
            Guid _element = Guid::EmptyGuid();

            [[nodiscard]] bool IsValid() const { return _widget.IsValid() && !_element.IsEmpty(); }
            friend bool operator==(const GameUIElementHandle &, const GameUIElementHandle &) = default;
        };

        // Each copied listener checks source lifetime independently, including when an earlier callback deletes its item/widget.
        struct GameUIEventView
        {
            Delegate<>::EventView _events;
            Weak<bool> _alive;
            Delegate<>::Handle Subscribe(Delegate<>::HandlerType &&handler)
            {
                const auto weak_alive = _alive;
                return _events.Subscribe([weak_alive, handler = std::move(handler)]() mutable
                {
                    const auto alive = weak_alive.lock();
                    if (alive != nullptr && *alive)
                    {
                        handler();
                    }
                });
            }
            void Unsubscribe(Delegate<>::Handle handle) { _events.Unsubscribe(handle); }
        };

        struct GameUIListHandle
        {
            GameUIHandle _widget;
            Guid _container = Guid::EmptyGuid();
            u64 _generation = 0u;
            [[nodiscard]] bool IsValid() const { return _widget.IsValid() && _container.IsValid() && _generation != 0u; }
            friend bool operator==(const GameUIListHandle &, const GameUIListHandle &) = default;
        };

        struct GameUIListItemHandle
        {
            GameUIListHandle _list;
            Guid _root = Guid::EmptyGuid();
            String _key;
            [[nodiscard]] bool IsValid() const { return _list.IsValid() && _root.IsValid() && !_key.empty(); }
            friend bool operator==(const GameUIListItemHandle &, const GameUIListItemHandle &) = default;
        };

        // The game output surface shared by the editor GameView and the packaged Player.
        // One view exists in M1-M3; multi-view is deferred.
        struct GameUIViewContext
        {
            Window *_window = nullptr;
            Render::RenderTexture *_output = nullptr;
            Vector2f _size = Vector2f::kZero;
            Vector2f _design_size = {1920.0f, 1080.0f};
            Vector2f _layout_size = {1920.0f, 1080.0f};
            Vector2f _viewport_scale = Vector2f::kOne;
            Vector2f _viewport_offset = Vector2f::kZero;
            GameUIScalerConfig _scaler;
            Widget *_editor_host_widget = nullptr;
            Math::Vector4f _editor_host_rect = Math::Vector4f::kZero;
            Math::Vector4f _editor_visible_rect = Math::Vector4f::kZero;
            bool _is_viewport_active = false;
            bool _is_viewport_focused = false;
        };

        struct GameUIDiagnostics
        {
            u64 _active_widget_count = 0u;
            u64 _total_slot_count = 0u;
            u64 _free_slot_count = 0u;
            u64 _click_channel_count = 0u;
            u64 _click_subscriber_count = 0u;
            u64 _cancel_channel_count = 0u;
            u64 _cancel_subscriber_count = 0u;
            u64 _pinned_texture_count = 0u;
            u64 _blocking_widget_count = 0u;
            u64 _registered_game_widget_count = 0u;
            u64 _popup_stack_count = 0u;
            bool _blocking_context_pushed = false;
        };

        // Owns game HUD widget instances. It creates WidgetAsset instances, keeps them registered
        // in UIManager, and binds every instance to the game output target. Widget trees, layout,
        // animation and paint caches stay owned by the existing UI framework.
        class AILU_API GameUIService
        {
        public:
            static void Init();
            static void Shutdown();
            static GameUIService *Get();

            static GameUIViewportTransform ComputeViewportTransform(Vector2f viewport_size, Vector2f design_size,
                                                                    const GameUIScalerConfig &scaler);

            GameUIService();
            ~GameUIService();
            GameUIService(const GameUIService &) = delete;
            GameUIService &operator=(const GameUIService &) = delete;

            // Loads the asset through ResourceMgr. Returns an invalid handle on failure.
            GameUIHandle CreateWidget(const String &asset_path, EGameUIOwnership ownership = EGameUIOwnership::kScene,
                                      EGameUILayer layer = EGameUILayer::kHud);
            GameUIHandle CreateWidget(const Ref<WidgetAsset> &asset, EGameUIOwnership ownership = EGameUIOwnership::kScene,
                                      EGameUILayer layer = EGameUILayer::kHud);
            bool ShowWidget(GameUIHandle handle, bool visible);
            bool IsWidgetVisible(GameUIHandle handle) const;
            bool DestroyWidget(GameUIHandle handle);
            Widget *GetWidget(GameUIHandle handle) const;
            void DestroySceneWidgets(SceneManagement::Scene *scene);

            // --- M3 scaler, input routing & navigation --------------------------------------
            void SetScalerConfig(const GameUIScalerConfig &config);
            [[nodiscard]] const GameUIScalerConfig &GetScalerConfig() const { return _view._scaler; }
            bool SetWidgetScalerConfig(GameUIHandle handle, const GameUIScalerConfig &config);
            bool ClearWidgetScalerConfig(GameUIHandle handle);
            bool SetInputMode(GameUIHandle handle, EGameUIInputMode mode);
            EGameUIInputMode GetInputMode(GameUIHandle handle) const;

            void SetEditorGameViewHost(Window *window, Widget *host_widget, Math::Vector4f content_rect,
                                       bool is_active, bool is_focused, std::optional<Math::Vector4f> visible_rect = std::nullopt);
            void ClearEditorGameViewHost(Widget *host_widget = nullptr);
            [[nodiscard]] Widget *EditorHostWidget() const { return _view._editor_host_widget; }
            [[nodiscard]] Math::Vector4f EditorHostRect() const { return _view._editor_host_rect; }
            [[nodiscard]] bool IsEditorHostActive() const { return _view._is_viewport_active; }
            [[nodiscard]] Window *GameInputWindow() const { return _view._window; }
            bool TryMapGameScreenPosition(Vector2f window_position, Vector2f &output_position) const;

            [[nodiscard]] bool IsGameplayInputBlocked() const;
            [[nodiscard]] bool HasActiveNavigationScope() const;
            [[nodiscard]] bool OwnsElement(const UIElement *element) const;
            [[nodiscard]] bool OwnsWidget(const Widget *widget) const;

            bool FocusElement(GameUIHandle widget, const Guid &element_guid);
            bool FocusElementByName(GameUIHandle widget, const String &name, String *error = nullptr);
            [[nodiscard]] UIElement *GetFocusedGameElement() const;
            bool Navigate(EUINavigation direction);
            bool SubmitFocused();
            bool CancelActive();
            Delegate<>::EventView GetWidgetCancelView(GameUIHandle handle);
            GameUIEventView GetGuardedWidgetCancelView(GameUIHandle handle);

            // Called by UILayer / Application during input & frame loop.
            bool HandleMouseEvent(UIEvent &ue, Window *window, bool from_editor_host, UIElement *capture_target);
            bool HandleKeyPressed(u32 key_code, Window *window);
            void SyncInputRouting();
            void TickNavigation(f32 dt);
            void OnWindowLostFocus(Window *window);
            void OnElementDestroying(UIElement *element);
            void OnWidgetUnregistering(Widget *widget);
            void ClearEditorHover();
            void ClearEditorInputState();

            // --- M2 runtime element control -------------------------------------------------
            // Transient pointers are valid until the widget instance is released or the element
            // tree is rebuilt. Long-lived callers must keep GameUIElementHandle values instead.
            UIElement *FindElement(GameUIHandle widget, const Guid &element_guid) const;
            UIElement *FindElementByName(GameUIHandle widget, const String &name, String *error = nullptr) const;
            GameUIElementHandle FindElementHandle(GameUIHandle widget, const Guid &element_guid) const;
            GameUIElementHandle FindElementHandleByName(GameUIHandle widget, const String &name,
                                                        String *error = nullptr) const;

            bool SetText(GameUIHandle widget, const Guid &element_guid, const String &text);
            bool GetText(GameUIHandle widget, const Guid &element_guid, String &out_text) const;
            // Resolves the texture through ResourceMgr and pins it for the service lifetime.
            bool SetImageTexture(GameUIHandle widget, const Guid &element_guid, const String &texture_asset_path);
            bool SetProgress(GameUIHandle widget, const Guid &element_guid, f32 normalized_value);
            bool GetProgress(GameUIHandle widget, const Guid &element_guid, f32 &out_value) const;
            bool SetElementVisible(GameUIHandle widget, const Guid &element_guid, bool visible);
            bool IsElementVisible(GameUIHandle widget, const Guid &element_guid) const;
            // Click channel for a Button element. Its EventView becomes a safe no-op when the owning
            // widget is released; stale views cannot bind to a later widget that reuses its slot.
            Delegate<>::EventView GetButtonClickView(const GameUIElementHandle &element) const;
            GameUIEventView GetGuardedButtonClickView(const GameUIElementHandle &element) const;

            // Bounded copy-template lists own an initially empty VerticalBox/HorizontalBox. Unchanged keys keep their identity and channels.
            GameUIListHandle CreateList(GameUIHandle widget, const Guid &container_guid, const Ref<WidgetAsset> &row_template, String *error = nullptr);
            bool SetListKeys(GameUIListHandle list, const Vector<String> &keys, String *error = nullptr);
            GameUIListItemHandle FindListItem(GameUIListHandle list, const String &key) const;
            GameUIElementHandle FindItemElement(GameUIListItemHandle item, const Guid &template_element) const;
            GameUIElementHandle FindItemElementByName(GameUIListItemHandle item, const String &name, String *error = nullptr) const;
            bool DestroyList(GameUIListHandle list);
            [[nodiscard]] bool IsListValid(GameUIListHandle list) const;
            [[nodiscard]] bool IsListItemValid(GameUIListItemHandle item) const;

            // Runs on the UI owner thread before rendering: refreshes the view context and
            // recreates the scene-declared HUD when play mode or the active scene changes.
            void Tick();
            // Releases every instance while UIManager is still alive. Safe to call twice.
            void ReleaseAll();

            // Synchronizes the active scene first, so scripts can resolve the HUD during on_create.
            GameUIHandle GetSceneHudHandle();
            GameUIHandle GetSceneHudHandle() const { return _auto_hud; }
            [[nodiscard]] bool HasWidgets() const { return _instance_count > 0u; }
            [[nodiscard]] u64 WidgetCount() const { return _instance_count; }
            [[nodiscard]] GameUIDiagnostics GetDiagnostics() const;
            [[nodiscard]] const GameUIViewContext &ViewContext() const { return _view; }

            [[nodiscard]] GameUIObservation Inspect(const GameUIObservationRequest &request) const;
            [[nodiscard]] GameUIPointerProbe ProbePointer(Vector2f window_point) const;
            GameUIInteractionReceipt Interact(const GameUIInteractionRequest &request);
            Delegate<const GameUIObservationEvent &>::EventView GetObservationEventView();

            // Submits the instances in layer order into their bound game output target.
            // UIRenderer::Prepare() must have run for the current frame.
            void RecordGameUI(Render::CommandBuffer *cmd);

        private:
            struct ObservationChannel;
            std::shared_ptr<ObservationChannel> _observation_channel;
            struct ClickBinding
            {
                Button *_button = nullptr;
                Guid _guid = Guid::EmptyGuid();
                std::shared_ptr<Delegate<>> _delegate;
                Delegate<>::Handle _handle = Delegate<>::kInvalidHandle;
                Ref<bool> _alive;
            };
            struct ListItem
            {
                String _key;
                Ref<UIElement> _root;
                Vector<std::pair<Guid, Guid>> _element_guids;
            };
            struct ListState
            {
                GameUIListHandle _handle;
                Ref<WidgetAsset> _source;
                AssetResidencyPin _source_pin;
                Ref<UIElement> _prototype;
                Guid _source_guid = Guid::EmptyGuid();
                u64 _source_revision = 0u, _snapshot_revision = 0u;
                Vector2f _row_size = Vector2f::kZero;
                u32 _node_count = 0u, _depth = 0u;
                bool _active = true, _mutating = false, _destroy_requested = false;
                Vector<ListItem> _items;
            };
            struct Instance
            {
                Ref<Widget> _widget;
                // Instantiation source is a fixed document version; the live instance also demands its registered identity.
                Ref<WidgetAsset> _asset;
                AssetResidencyPin _asset_pin;
                Guid _asset_guid = Guid::EmptyGuid();
                u64 _origin_asset_revision = 0u, _origin_snapshot_revision = 0u;
                bool _has_origin_revision = false;
                SceneManagement::Scene *_scene = nullptr;
                u64 _scene_instance_id = 0u;
                EGameUIOwnership _ownership = EGameUIOwnership::kScene;
                EGameUILayer _layer = EGameUILayer::kHud;
                EGameUIInputMode _input_mode = EGameUIInputMode::kNonBlocking;
                GameUIScalerConfig _custom_scaler;
                bool _has_custom_scaler = false;
                Vector2f _design_size = {1920.0f, 1080.0f};
                Guid _focused_element_guid = Guid::EmptyGuid();
                std::shared_ptr<Delegate<>> _cancel_delegate;
                Ref<bool> _cancel_alive;
                u32 _sort_key = 0u;
                u32 _generation = 1u;
                bool _alive = false;
                Vector<ClickBinding> _click_bindings;
                Vector<Ref<ListState>> _lists;
            };

            Instance *Find(GameUIHandle handle);
            const Instance *Find(GameUIHandle handle) const;
            GameUIHandle MakeHandle(u32 index) const;
            GameUIHandle AddInstance(Ref<Widget> widget, Ref<WidgetAsset> asset, const Guid &asset_guid,
                                     SceneManagement::Scene *scene, EGameUIOwnership ownership, EGameUILayer layer);
            void EnsureAssetReloadListener();
            void OnAssetReloaded(const Guid &guid);
            void ReleaseInstance(u32 index);
            void BindButtonChannels(Instance &instance, UIElement *subtree = nullptr);
            void ReleaseButtonChannels(Instance &instance, UIElement *subtree = nullptr);
            Ref<ListState> FindList(GameUIListHandle list) const;
            const ClickBinding *FindClickBinding(const Instance &instance, const Guid &element_guid) const;
            void EnsureDefaultTheme();
            void UpdateSceneOwnership();
            void ApplyViewContext();
            void ApplyInstanceTransform(Instance &instance);
            void RebuildSortedIndices();
            u32 FindActiveNavigationInstanceIndex() const;
            void ActivateScopeFocus(u32 instance_index);
            void DeactivateScopeFocus(u32 instance_index);
            void EnsureUIInputContext();
            bool AcceptsWindowInput(Window *window) const;
            bool AcceptsKeyboardInput(Window *window) const;
            static bool IsElementInteractiveForGameUI(const UIElement *element);

        private:
            Vector<Instance> _instances;
            Vector<u32> _free_slots;
            Vector<u32> _sorted_indices;
            Vector<Widget *> _draw_order;
            // Channels are owned by their instance; EventViews hold weak state and expire on release.
            Scope<UITheme> _default_theme;
            Ref<InputContext> _ui_blocking_context;
            Ref<InputActionMap> _ui_action_map;
            bool _is_ui_blocking_context_pushed = false;
            UIElement *_pre_blocking_focus = nullptr;
            u8 _last_nav_dir = 0u;
            f32 _nav_repeat_timer = 0.0f;
            GameUIViewContext _view;
            SceneManagement::Scene *_auto_scene = nullptr;
            SceneManagement::Scene *_active_scene = nullptr;
            GameUIHandle _auto_hud;
            u32 _next_order = 0u;
            u64 _instance_count = 0u;
            u64 _next_list_generation = 1u;
            u64 _asset_reload_listener_id = 0u;
            bool _was_playing = false;
            bool _is_updating_scene_ownership = false;
            bool _is_shutting_down = false;
        };
    }// namespace UI
}// namespace Ailu

#endif//__GAME_UI_H__
