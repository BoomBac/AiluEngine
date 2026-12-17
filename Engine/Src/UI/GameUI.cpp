#include <optional>
#include "UI/GameUI.h"
#include "UI/WidgetObservation.h"
#include "Objects/Type.h"
#include "Assets/WidgetAssetValidation.h"

#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Input/InputAction.h"
#include "Input/InputActionMap.h"
#include "Input/InputBinding.h"
#include "Input/InputComposite.h"
#include "Input/InputContext.h"
#include "Input/InputSystem.h"
#include "Render/Camera.h"
#include "Render/RenderPipeline.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/ColorPicker.h"
#include "UI/Container.h"
#include "UI/Style/UITheme.h"
#include "UI/TreeView.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <set>

namespace Ailu::UI
{
    namespace
    {
        GameUIService *s_game_ui_service = nullptr;
        constexpr u32 kLayerStride = 1'000'000u;
        constexpr u32 kInvalidInstanceIndex = ~0u;
        constexpr const char *kGameUIBlockingContextName = "__GameUI_Blocking";
        constexpr const char *kGameUIActionMapName = "__GameUI_Actions";
        constexpr f32 kGamepadNavDeadzone = 0.5f;
        constexpr f32 kGamepadNavInitialDelay = 0.40f;
        constexpr f32 kGamepadNavRepeatInterval = 0.15f;

        bool ListTreeNodes(UIElement *root, u32 max_nodes, u32 max_depth, Vector<UIElement *> &nodes, u32 &depth)
        {
            nodes.clear();
            depth = 0u;
            Vector<std::pair<UIElement *, u32>> pending{{root, 1u}};
            std::set<const UIElement *> visited;
            std::set<Guid> identities;
            while (!pending.empty())
            {
                const auto [element, current_depth] = pending.back();
                pending.pop_back();
                if (element == nullptr || current_depth > max_depth || nodes.size() >= max_nodes || !visited.insert(element).second ||
                    !element->GuidValue().IsValid() || !identities.insert(element->GuidValue()).second)
                {
                    return false;
                }
                nodes.push_back(element);
                depth = std::max(depth, current_depth);
                const auto &children = element->GetChildren();
                if (children.size() > max_nodes - nodes.size() || pending.size() + children.size() > max_nodes - nodes.size())
                {
                    return false;
                }
                for (auto it = children.rbegin(); it != children.rend(); ++it)
                {
                    pending.emplace_back(it->get(), current_depth + 1u);
                }
            }
            return true;
        }

        bool ListDescendant(const UIElement *element, const UIElement *root)
        {
            for (u32 depth = 0u; element != nullptr && depth <= 128u; ++depth, element = element->GetParent())
            {
                if (element == root)
                {
                    return true;
                }
            }
            return false;
        }

        u32 LayerBase(EGameUILayer layer)
        {
            return static_cast<u32>(layer) * kLayerStride;
        }

        EGameUIInputMode DefaultInputModeForLayer(EGameUILayer layer)
        {
            return layer == EGameUILayer::kHud ? EGameUIInputMode::kNonBlocking : EGameUIInputMode::kBlocking;
        }

        bool IsPointInRect(Vector2f point, Math::Vector4f rect)
        {
            return rect.z > 0.0f && rect.w > 0.0f && point.x >= rect.x && point.x < rect.x + rect.z &&
                   point.y >= rect.y && point.y < rect.y + rect.w;
        }

        bool RectNearbyEqual(Math::Vector4f a, Math::Vector4f b)
        {
            return NearbyEqual(a.x, b.x) && NearbyEqual(a.y, b.y) &&
                   NearbyEqual(a.z, b.z) && NearbyEqual(a.w, b.w);
        }

        bool IsElementInWidgetTree(const UIElement *element, Widget *widget)
        {
            if (element == nullptr || widget == nullptr || widget->Root() == nullptr)
                return false;
            const UIElement *node = element;
            while (node != nullptr)
            {
                if (node == widget->Root())
                    return true;
                node = node->GetParent();
            }
            return false;
        }

        void CollectNavigableElements(UIElement *element, Vector<UIElement *> &out)
        {
            if (element == nullptr || !element->IsVisible() || element->_visibility != EVisibility::kVisible)
                return;
            if (element->CanReceiveFocus())
                out.push_back(element);
            for (const auto &child : element->GetChildren())
                CollectNavigableElements(child.get(), out);
        }

        Vector2f RectCenter(const Vector4f &rect)
        {
            return {rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
        }

        UIElement *SelectDirectionalCandidate(UIElement *current, const Vector<UIElement *> &candidates,
                                              EUINavigation direction)
        {
            if (candidates.empty())
                return nullptr;
            if (current == nullptr)
                return candidates.front();

            const Vector2f origin = RectCenter(current->GetArrangeRect());
            constexpr f32 kDirectionEpsilon = 1.0f;
            UIElement *best = nullptr;
            f32 best_score = std::numeric_limits<f32>::max();

            for (UIElement *candidate : candidates)
            {
                if (candidate == current)
                    continue;
                const Vector2f target = RectCenter(candidate->GetArrangeRect());
                const f32 dx = target.x - origin.x;
                const f32 dy = target.y - origin.y;
                f32 primary = 0.0f;
                f32 cross = 0.0f;
                switch (direction)
                {
                case EUINavigation::kLeft:
                    if (dx >= -kDirectionEpsilon) continue;
                    primary = -dx;
                    cross = std::abs(dy);
                    break;
                case EUINavigation::kRight:
                    if (dx <= kDirectionEpsilon) continue;
                    primary = dx;
                    cross = std::abs(dy);
                    break;
                case EUINavigation::kUp:
                    if (dy >= -kDirectionEpsilon) continue;
                    primary = -dy;
                    cross = std::abs(dx);
                    break;
                case EUINavigation::kDown:
                    if (dy <= kDirectionEpsilon) continue;
                    primary = dy;
                    cross = std::abs(dx);
                    break;
                default:
                    return nullptr;
                }
                const f32 score = primary + 2.5f * cross;
                if (score < best_score)
                {
                    best_score = score;
                    best = candidate;
                }
            }
            return best;
        }

        EUINavigation Axis2DToDirection(Vector2f axis)
        {
            const f32 ax = std::abs(axis.x);
            const f32 ay = std::abs(axis.y);
            if (ax < kGamepadNavDeadzone && ay < kGamepadNavDeadzone)
                return EUINavigation::kNone;
            if (ax >= ay)
                return axis.x > 0.0f ? EUINavigation::kRight : EUINavigation::kLeft;
            return axis.y > 0.0f ? EUINavigation::kUp : EUINavigation::kDown;
        }
    }// namespace

    GameUIViewportTransform GameUIService::ComputeViewportTransform(Vector2f viewport_size, Vector2f design_size,
                                                                    const GameUIScalerConfig &scaler)
    {
        GameUIViewportTransform result;
        const Vector2f clamped_view{std::max(1.0f, viewport_size.x), std::max(1.0f, viewport_size.y)};
        Vector2f ref = (scaler._reference_resolution.x > 0.0f && scaler._reference_resolution.y > 0.0f)
                           ? scaler._reference_resolution
                           : design_size;
        if (ref.x <= 0.0f || ref.y <= 0.0f)
            ref = {1920.0f, 1080.0f};
        result._design_size = ref;

        switch (scaler._mode)
        {
        case EGameUIScaleMode::kConstantPixelSize:
            result._scale = Vector2f::kOne;
            result._offset = Vector2f::kZero;
            result._layout_size = clamped_view;
            break;
        case EGameUIScaleMode::kScaleWithScreenSize:
        {
            const f32 log_w = std::log2(clamped_view.x / ref.x);
            const f32 log_h = std::log2(clamped_view.y / ref.y);
            const f32 match = std::clamp(scaler._match_width_or_height, 0.0f, 1.0f);
            const f32 s = std::max(0.0001f, std::pow(2.0f, log_w + (log_h - log_w) * match));
            result._scale = {s, s};
            result._offset = Vector2f::kZero;
            result._layout_size = {clamped_view.x / s, clamped_view.y / s};
            break;
        }
        case EGameUIScaleMode::kLetterbox:
        {
            const f32 s = std::max(0.0001f, std::min(clamped_view.x / ref.x, clamped_view.y / ref.y));
            result._scale = {s, s};
            result._layout_size = ref;
            result._offset = {
                (clamped_view.x - ref.x * s) * 0.5f,
                (clamped_view.y - ref.y * s) * 0.5f};
            break;
        }
        case EGameUIScaleMode::kExpand:
        default:
        {
            const f32 s = std::max(0.0001f, std::min(clamped_view.x / ref.x, clamped_view.y / ref.y));
            result._scale = {s, s};
            result._offset = Vector2f::kZero;
            result._layout_size = {clamped_view.x / s, clamped_view.y / s};
            break;
        }
        }
        return result;
    }

    void GameUIService::Init()
    {
        if (s_game_ui_service != nullptr)
            return;
        s_game_ui_service = AL_NEW_TAG(EMemoryTag::kUi, GameUIService);
    }

    void GameUIService::Shutdown()
    {
        if (s_game_ui_service == nullptr)
            return;
        s_game_ui_service->ReleaseAll();
        if (auto *manager = UIManager::Get();
            manager != nullptr && manager->GetTheme() == s_game_ui_service->_default_theme.get())
            manager->SetTheme(nullptr);
        AL_DELETE(s_game_ui_service);
        s_game_ui_service = nullptr;
    }

    GameUIService *GameUIService::Get()
    {
        return s_game_ui_service;
    }

    struct GameUIService::ObservationChannel
    {
        Delegate<const GameUIObservationEvent &> _events;
        u64 _next_receipt_id = 1u;
        u64 _active_receipt_id = 0u;
    };

    Delegate<const GameUIObservationEvent &>::EventView GameUIService::GetObservationEventView()
    {
        return _observation_channel->_events.GetEventView();
    }

    GameUIService::GameUIService()
    {
        _observation_channel = MakeRef<ObservationChannel>();
        _instances.reserve(8u);
        _draw_order.reserve(8u);
    }

    GameUIService::~GameUIService()
    {
        ReleaseAll();
    }

    GameUIHandle GameUIService::CreateWidget(const String &asset_path, EGameUIOwnership ownership, EGameUILayer layer)
    {
        if (_is_shutting_down)
            return {};
        EnsureAssetReloadListener();
        auto asset = AssetSystem::Get().LoadSnapshot<WidgetAsset>(asset_path);
        if (asset == nullptr)
        {
            LOG_ERROR("GameUIService: failed to load widget asset '{}'", asset_path);
            return {};
        }
        return CreateWidget(asset, ownership, layer);
    }

    void GameUIService::EnsureDefaultTheme()
    {
        auto *manager = UIManager::Get();
        if (manager == nullptr || manager->GetTheme() != nullptr)
            return;
        // Games have no editor theme setup. Without a resolved theme, Border/Button/Text keep the
        // default-constructed white visual, which hides text on bright game scenes.
        if (_default_theme == nullptr)
            _default_theme = MakeScope<UITheme>(UITheme::DefaultDark());
        manager->SetTheme(_default_theme.get());
    }

    GameUIHandle GameUIService::CreateWidget(const Ref<WidgetAsset> &asset, EGameUIOwnership ownership, EGameUILayer layer)
    {
        if (_is_shutting_down || asset == nullptr)
            return {};
        auto *manager = UIManager::Get();
        if (manager == nullptr)
            return {};
        EnsureAssetReloadListener();
        EnsureDefaultTheme();
        if (_view._output == nullptr)
            ApplyViewContext();

        auto widget = asset->CreateInstance();
        if (widget == nullptr)
        {
            LOG_ERROR("GameUIService: failed to instantiate widget asset '{}'", asset->Name());
            return {};
        }
        widget->SetGameUI(true);
        // Game UI layout uses design units scaled through the viewport projection rather than host DPI.
        widget->SetParent(nullptr);
        widget->SetPosition(Vector2f::kZero);
        widget->BindOutput(_view._output, nullptr);

        Guid asset_guid = Guid::EmptyGuid();
        if (auto *resources = AssetSystem::TryGet(); resources != nullptr)
            asset_guid = resources->GetAssetGuid(asset.get());

        SceneManagement::Scene *scene =
            ownership == EGameUIOwnership::kScene ? SceneManagement::SceneMgr::Get().ActiveScene() : nullptr;
        if (const Instance *hud = Find(_auto_hud); scene != nullptr && hud != nullptr && hud->_scene == scene && hud->_asset == asset)
            LOG_WARNING("GameUIService: scene '{}' creates another instance of declared HUD '{}' (asset {}, existing handle {}:{}). "
                        "Use ui.get_scene_hud()/GetSceneHudHandle() to update the scene HUD; CreateWidget intentionally permits multiple instances.",
                        scene->Name(), asset->Name(), asset_guid.ToString(), _auto_hud._index, _auto_hud._generation);
        manager->RegisterWidget(widget);
        const GameUIHandle handle = AddInstance(std::move(widget), asset, asset_guid, scene, ownership, layer);
        if (Instance *instance = Find(handle))
        {
            if (_view._size.x > 0.0f && _view._size.y > 0.0f)
                ApplyInstanceTransform(*instance);
            if (instance->_input_mode == EGameUIInputMode::kBlocking)
            {
                ActivateScopeFocus(handle._index);
                SyncInputRouting();
            }
        }
        return handle;
    }

    bool GameUIService::ShowWidget(GameUIHandle handle, bool visible)
    {
        Instance *instance = Find(handle);
        if (instance == nullptr || instance->_widget == nullptr)
            return false;
        const bool was_visible = instance->_widget->_visibility == EVisibility::kVisible;
        if (was_visible == visible)
            return true;
        instance->_widget->_visibility = visible ? EVisibility::kVisible : EVisibility::kHide;
        if (visible)
        {
            if (instance->_input_mode == EGameUIInputMode::kBlocking)
                ActivateScopeFocus(handle._index);
        }
        else
        {
            DeactivateScopeFocus(handle._index);
        }
        SyncInputRouting();
        return true;
    }

    bool GameUIService::IsWidgetVisible(GameUIHandle handle) const
    {
        const Instance *instance = Find(handle);
        return instance != nullptr && instance->_widget != nullptr &&
               instance->_widget->_visibility == EVisibility::kVisible;
    }

    Widget *GameUIService::GetWidget(GameUIHandle handle) const
    {
        const Instance *instance = Find(handle);
        return instance != nullptr ? instance->_widget.get() : nullptr;
    }

    void GameUIService::SetScalerConfig(const GameUIScalerConfig &config)
    {
        if (_view._scaler == config)
            return;
        _view._scaler = config;
        for (Instance &instance : _instances)
        {
            if (!instance._alive || instance._widget == nullptr || instance._has_custom_scaler)
                continue;
            if (_view._size.x > 0.0f && _view._size.y > 0.0f)
                ApplyInstanceTransform(instance);
        }
    }

    bool GameUIService::SetWidgetScalerConfig(GameUIHandle handle, const GameUIScalerConfig &config)
    {
        Instance *instance = Find(handle);
        if (instance == nullptr || instance->_widget == nullptr)
            return false;
        instance->_custom_scaler = config;
        instance->_has_custom_scaler = true;
        if (_view._size.x > 0.0f && _view._size.y > 0.0f)
            ApplyInstanceTransform(*instance);
        return true;
    }

    bool GameUIService::ClearWidgetScalerConfig(GameUIHandle handle)
    {
        Instance *instance = Find(handle);
        if (instance == nullptr || instance->_widget == nullptr)
            return false;
        if (!instance->_has_custom_scaler)
            return true;
        instance->_has_custom_scaler = false;
        if (_view._size.x > 0.0f && _view._size.y > 0.0f)
            ApplyInstanceTransform(*instance);
        return true;
    }

    bool GameUIService::SetInputMode(GameUIHandle handle, EGameUIInputMode mode)
    {
        Instance *instance = Find(handle);
        if (instance == nullptr || instance->_widget == nullptr)
            return false;
        if (instance->_input_mode == mode)
            return true;
        const bool was_blocking = instance->_input_mode == EGameUIInputMode::kBlocking;
        instance->_input_mode = mode;
        const bool is_visible = instance->_widget->_visibility == EVisibility::kVisible;
        if (is_visible)
        {
            if (mode == EGameUIInputMode::kBlocking && !was_blocking)
                ActivateScopeFocus(handle._index);
            else if (mode == EGameUIInputMode::kNonBlocking && was_blocking)
                DeactivateScopeFocus(handle._index);
        }
        SyncInputRouting();
        return true;
    }

    EGameUIInputMode GameUIService::GetInputMode(GameUIHandle handle) const
    {
        const Instance *instance = Find(handle);
        return instance != nullptr ? instance->_input_mode : EGameUIInputMode::kNonBlocking;
    }

    void GameUIService::SetEditorGameViewHost(Window *window, Widget *host_widget, Math::Vector4f content_rect,
                                              bool is_active, bool is_focused, std::optional<Vector4f> visible_rect)
    {
        const Vector4f visible = visible_rect.value_or(content_rect);
        const bool changed = _view._editor_host_widget != host_widget ||
                             !RectNearbyEqual(_view._editor_host_rect, content_rect) ||
                             !RectNearbyEqual(_view._editor_visible_rect, visible) ||
                             _view._is_viewport_active != is_active ||
                             _view._is_viewport_focused != is_focused ||
                             (window != nullptr && _view._window != window);
        if (changed)
            ClearEditorInputState();
        _view._window = window;
        _view._editor_visible_rect = visible;
        _view._editor_host_widget = host_widget;
        _view._editor_host_rect = content_rect;
        _view._is_viewport_active = is_active;
        _view._is_viewport_focused = is_focused;
        if (!changed)
            return;
        for (Instance &instance : _instances)
        {
            if (!instance._alive || instance._widget == nullptr)
                continue;
            instance._widget->SetInputWindow(nullptr);
            instance._widget->SetInputViewport(_view._editor_host_rect, _view._size);
        }
        SyncInputRouting();
    }

    void GameUIService::ClearEditorGameViewHost(Widget *host_widget)
    {
        if (host_widget != nullptr && _view._editor_host_widget != host_widget)
            return;
        ClearEditorInputState();
        _view._editor_host_widget = nullptr;
        _view._editor_visible_rect = Vector4f::kZero;
        _view._editor_host_rect = Vector4f::kZero;
        _view._is_viewport_active = false;
        _view._is_viewport_focused = false;
        for (Instance &instance : _instances)
        {
            if (instance._alive && instance._widget != nullptr)
                instance._widget->SetInputViewport(Vector4f::kZero, Vector2f::kZero);
        }
        SyncInputRouting();
    }

    bool GameUIService::IsGameplayInputBlocked() const
    {
        for (const Instance &instance : _instances)
        {
            if (instance._alive && instance._widget != nullptr &&
                instance._widget->_visibility == EVisibility::kVisible &&
                instance._input_mode == EGameUIInputMode::kBlocking)
            {
                return true;
            }
        }
        return false;
    }

    bool GameUIService::HasActiveNavigationScope() const
    {
        return FindActiveNavigationInstanceIndex() != kInvalidInstanceIndex;
    }

    bool GameUIService::OwnsElement(const UIElement *element) const
    {
        if (element == nullptr)
            return false;
        for (const Instance &instance : _instances)
        {
            if (instance._alive && IsElementInWidgetTree(element, instance._widget.get()))
                return true;
        }
        return false;
    }

    bool GameUIService::OwnsWidget(const Widget *widget) const
    {
        if (widget == nullptr)
            return false;
        for (const Instance &instance : _instances)
        {
            if (instance._alive && instance._widget.get() == widget)
                return true;
        }
        return false;
    }

    bool GameUIService::FocusElement(GameUIHandle widget, const Guid &element_guid)
    {
        Instance *instance = Find(widget);
        UIElement *element = FindElement(widget, element_guid);
        if (instance == nullptr || instance->_widget == nullptr ||
            instance->_widget->_visibility != EVisibility::kVisible ||
            element == nullptr || !element->CanReceiveFocus())
        {
            return false;
        }
        auto *manager = UIManager::Get();
        if (manager == nullptr)
            return false;
        instance->_focused_element_guid = element_guid;
        manager->SetFocus(element);
        return true;
    }

    bool GameUIService::FocusElementByName(GameUIHandle widget, const String &name, String *error)
    {
        UIElement *element = FindElementByName(widget, name, error);
        if (element == nullptr)
            return false;
        return FocusElement(widget, element->GuidValue());
    }

    UIElement *GameUIService::GetFocusedGameElement() const
    {
        auto *manager = UIManager::Get();
        if (manager == nullptr)
            return nullptr;
        UIElement *focused = manager->GetFocusedElement();
        return OwnsElement(focused) ? focused : nullptr;
    }

    bool GameUIService::Navigate(EUINavigation direction)
    {
        if (direction == EUINavigation::kNone)
            return false;
        const u32 active_index = FindActiveNavigationInstanceIndex();
        if (active_index == kInvalidInstanceIndex)
            return false;

        const GameUIHandle active_handle = MakeHandle(active_index);
        Instance &instance = _instances[active_index];
        Ref<Widget> widget_guard = instance._widget;
        Widget *widget = widget_guard.get();
        if (widget == nullptr || widget->Root() == nullptr)
            return false;

        auto *manager = UIManager::Get();
        if (manager == nullptr)
            return false;

        Vector<UIElement *> candidates;
        CollectNavigableElements(widget->Root(), candidates);
        if (candidates.empty())
            return false;

        UIElement *current = manager->GetFocusedElement();
        if (!IsElementInWidgetTree(current, widget) || !current->CanReceiveFocus())
        {
            current = nullptr;
            if (!instance._focused_element_guid.IsEmpty())
            {
                UIElement *saved = FindElement(active_handle, instance._focused_element_guid);
                if (saved != nullptr && saved->CanReceiveFocus())
                    current = saved;
            }
        }

        if (current != nullptr &&
            (direction == EUINavigation::kLeft || direction == EUINavigation::kRight ||
             direction == EUINavigation::kUp || direction == EUINavigation::kDown))
        {
            UIEvent nav_event{};
            nav_event._type = UIEvent::EType::kNavigate;
            nav_event._nav_direction = direction;
            nav_event._target = current;
            UIElement *node = current;
            while (node != nullptr)
            {
                nav_event._current_target = node;
                node->OnEvent(nav_event);
                if (nav_event._is_handled)
                {
                    manager->SetFocusVisible(true);
                    return true;
                }
                node = node->GetParent();
            }
        }

        UIElement *next = nullptr;
        if (direction == EUINavigation::kNext || direction == EUINavigation::kPrevious)
        {
            i32 current_idx = -1;
            if (current != nullptr)
            {
                for (i32 i = 0; i < static_cast<i32>(candidates.size()); ++i)
                {
                    if (candidates[static_cast<size_t>(i)] == current)
                    {
                        current_idx = i;
                        break;
                    }
                }
            }
            const size_t count = candidates.size();
            if (direction == EUINavigation::kNext)
                next = current_idx < 0 ? candidates.front() : candidates[(static_cast<size_t>(current_idx) + 1u) % count];
            else
                next = current_idx < 0 ? candidates.back() : candidates[(static_cast<size_t>(current_idx) + count - 1u) % count];
        }
        else
        {
            next = SelectDirectionalCandidate(current, candidates, direction);
            if (next == nullptr)
                next = current;
        }

        if (next == nullptr)
            return false;

        Instance *still_alive = Find(active_handle);
        if (still_alive == nullptr || still_alive->_widget.get() != widget)
            return false;

        manager->SetFocusVisible(true);
        still_alive->_focused_element_guid = next->GuidValue();
        manager->SetFocus(next);
        return true;
    }

    bool GameUIService::SubmitFocused()
    {
        const u32 active_index = FindActiveNavigationInstanceIndex();
        if (active_index == kInvalidInstanceIndex)
            return false;
        auto *manager = UIManager::Get();
        if (manager == nullptr)
            return false;

        Ref<Widget> widget_guard = _instances[active_index]._widget;
        UIElement *focused = manager->GetFocusedElement();
        if (!IsElementInWidgetTree(focused, widget_guard.get()) || !focused->CanReceiveFocus())
        {
            ActivateScopeFocus(active_index);
            focused = manager->GetFocusedElement();
        }
        if (focused == nullptr || !IsElementInWidgetTree(focused, widget_guard.get()) || !focused->CanReceiveFocus())
            return false;

        manager->SetFocusVisible(true);
        UIEvent submit_event{};
        submit_event._type = UIEvent::EType::kSubmit;
        submit_event._target = focused;
        for (UIElement *node = focused; node != nullptr; node = node->GetParent())
        {
            submit_event._current_target = node;
            node->OnEvent(submit_event);
            if (submit_event._is_handled)
                return true;
        }
        return false;
    }

    bool GameUIService::CancelActive()
    {
        const u32 active_index = FindActiveNavigationInstanceIndex();
        if (active_index == kInvalidInstanceIndex)
            return false;

        const GameUIHandle active_handle = MakeHandle(active_index);
        Ref<Widget> widget_guard = _instances[active_index]._widget;
        const std::shared_ptr<Delegate<>> cancel_delegate = _instances[active_index]._cancel_delegate;
        auto *manager = UIManager::Get();
        UIElement *focused = manager != nullptr ? manager->GetFocusedElement() : nullptr;
        if (IsElementInWidgetTree(focused, widget_guard.get()))
        {
            UIEvent cancel_event{};
            cancel_event._type = UIEvent::EType::kCancel;
            cancel_event._target = focused;
            for (UIElement *node = focused; node != nullptr; node = node->GetParent())
            {
                cancel_event._current_target = node;
                node->OnEvent(cancel_event);
                if (cancel_event._is_handled)
                    return true;
            }
        }
        if (Find(active_handle) != nullptr && cancel_delegate != nullptr && cancel_delegate->HasSubscribers())
        {
            cancel_delegate->Invoke();
            return true;
        }
        return false;
    }

    Delegate<>::EventView GameUIService::GetWidgetCancelView(GameUIHandle handle)
    {
        Instance *instance = Find(handle);
        if (instance == nullptr)
            return {};
        if (instance->_cancel_delegate == nullptr)
        {
            instance->_cancel_delegate = std::make_shared<Delegate<>>();
            instance->_cancel_alive = MakeRef<bool>(true);
        }
        return instance->_cancel_delegate->GetEventView();
    }

    bool GameUIService::IsElementInteractiveForGameUI(const UIElement *element)
    {
        if (element == nullptr || !element->IsVisible() || !element->IsInteractiveEnabled())
            return false;
        auto *mutable_el = const_cast<UIElement *>(element);
        if (mutable_el->As<Button>() != nullptr || mutable_el->As<Slider>() != nullptr ||
            mutable_el->As<CheckBox>() != nullptr || mutable_el->As<InputBlock>() != nullptr ||
            mutable_el->As<Dropdown>() != nullptr || mutable_el->As<ScrollView>() != nullptr ||
            mutable_el->As<ListView>() != nullptr || mutable_el->As<TreeView>() != nullptr ||
            mutable_el->As<ColorPicker>() != nullptr)
        {
            return true;
        }
        if (auto *text = mutable_el->As<Text>(); text != nullptr && text->IsSelectable())
            return true;
        return element->HasMouseEventListeners();
    }

    bool GameUIService::AcceptsWindowInput(Window *window) const
    {
        if (_instance_count == 0u || window == nullptr)
            return false;
        auto *pipeline = RenderPipeline::Instance();
        if (pipeline != nullptr && pipeline->IsPresentingToWindow())
            return _view._window == nullptr || _view._window == window;
        return _view._is_viewport_active && _view._window == window;
    }

    bool GameUIService::AcceptsKeyboardInput(Window *window) const
    {
        if (!AcceptsWindowInput(window))
            return false;
        auto *pipeline = RenderPipeline::Instance();
        if (pipeline != nullptr && pipeline->IsPresentingToWindow())
            return true;
        return _view._is_viewport_focused;
    }

    GameUIEventView GameUIService::GetGuardedWidgetCancelView(GameUIHandle handle)
    {
        const auto events = GetWidgetCancelView(handle);
        const auto *instance = Find(handle);
        return instance != nullptr ? GameUIEventView{events, instance->_cancel_alive} : GameUIEventView{};
    }

    bool GameUIService::HandleMouseEvent(UIEvent &ue, Window *window, bool from_editor_host, UIElement *capture_target)
    {
        if (!AcceptsWindowInput(window))
            return false;
        const bool preview_button = ue._key_code == kMBUTTON &&
            (ue._type == UIEvent::EType::kMouseDown || ue._type == UIEvent::EType::kMouseUp || ue._type == UIEvent::EType::kMouseDoubleClick);
        const bool preview_wheel = ue._type == UIEvent::EType::kMouseScroll &&
            (Input::IsKeyDown(EKey::kCONTROL) || Input::IsKeyDown(EKey::kLCONTROL) || Input::IsKeyDown(EKey::kRCONTROL));
        if (from_editor_host && (preview_button || preview_wheel))
            return false;
        auto *pipeline = RenderPipeline::Instance();
        const bool is_player = pipeline != nullptr && pipeline->IsPresentingToWindow();
        if (!is_player && !from_editor_host)
            return false;
        if (from_editor_host &&
            (_view._editor_host_rect.z <= 0.0f || _view._editor_host_rect.w <= 0.0f))
            return false;

        if (capture_target != nullptr &&
            (ue._type == UIEvent::EType::kMouseMove || ue._type == UIEvent::EType::kMouseUp))
        {
            RebuildSortedIndices();
            const Vector<u32> sorted_order = _sorted_indices;
            for (const u32 index : sorted_order)
            {
                if (index >= _instances.size())
                    continue;
                Instance &instance = _instances[index];
                if (!instance._alive || instance._widget == nullptr)
                    continue;
                if (!IsElementInWidgetTree(capture_target, instance._widget.get()))
                    continue;
                if (instance._widget->_visibility != EVisibility::kVisible || !instance._widget->_is_receive_event)
                {
                    if (auto *manager = UIManager::Get())
                        manager->ClearMouseCapture();
                    return false;
                }
                Ref<Widget> widget_guard = instance._widget;
                widget_guard->OnEvent(ue);
                ue._is_handled = true;
                return true;
            }
            return false;
        }

        if (from_editor_host && (!IsPointInRect(ue._mouse_position, _view._editor_host_rect) ||
                                 !IsPointInRect(ue._mouse_position, _view._editor_visible_rect)))
        {
            for (const u32 index : _sorted_indices)
            {
                Instance &instance = _instances[index];
                if (instance._alive && instance._widget != nullptr && instance._widget->HasHoverPath())
                    instance._widget->ClearHoverState();
            }
            return false;
        }

        RebuildSortedIndices();
        const Vector<u32> sorted_order = _sorted_indices;
        for (auto it = sorted_order.rbegin(); it != sorted_order.rend(); ++it)
        {
            const u32 instance_index = *it;
            if (instance_index >= _instances.size())
                continue;
            Instance &instance = _instances[instance_index];
            if (!instance._alive || instance._widget == nullptr)
                continue;
            Ref<Widget> widget_guard = instance._widget;
            Widget *widget = widget_guard.get();
            if (widget->_visibility != EVisibility::kVisible || !widget->_is_receive_event)
                continue;
            if (!widget->IsHover(ue._mouse_position))
            {
                if (ue._type == UIEvent::EType::kMouseMove && widget->HasHoverPath())
                    widget->ClearHoverState();
                continue;
            }
            UIElement *hit = widget->HitTestWindow(ue._mouse_position);
            const bool is_blocking = instance._input_mode == EGameUIInputMode::kBlocking;
            const bool is_interactive = IsElementInteractiveForGameUI(hit);
            if (!is_blocking && !is_interactive)
            {
                if (ue._type == UIEvent::EType::kMouseMove && widget->HasHoverPath())
                    widget->ClearHoverState();
                continue;
            }

            if (is_interactive)
            {
                const GameUIHandle hit_handle = MakeHandle(instance_index);
                const Guid hit_guid = hit != nullptr ? hit->GuidValue() : Guid::EmptyGuid();
                const bool hit_focusable = hit != nullptr && hit->CanReceiveFocus();
                widget_guard->OnEvent(ue);
                if (ue._type == UIEvent::EType::kMouseDown && hit_focusable && !hit_guid.IsEmpty())
                {
                    if (Instance *still_alive = Find(hit_handle);
                        still_alive != nullptr && still_alive->_widget.get() == widget &&
                        FindElement(hit_handle, hit_guid) != nullptr)
                    {
                        still_alive->_focused_element_guid = hit_guid;
                    }
                }
            }
            else if (is_blocking && ue._type == UIEvent::EType::kMouseMove && widget->HasHoverPath())
            {
                widget_guard->ClearHoverState();
            }

            // Clear hover on any lower GameUI widgets behind this blocking/interactive hit.
            for (auto lower = std::next(it); lower != sorted_order.rend(); ++lower)
            {
                const u32 lower_index = *lower;
                if (lower_index >= _instances.size())
                    continue;
                Instance &lower_inst = _instances[lower_index];
                if (lower_inst._alive && lower_inst._widget != nullptr && lower_inst._widget->HasHoverPath())
                    lower_inst._widget->ClearHoverState();
            }
            ue._is_handled = true;
            return true;
        }
        return false;
    }

    bool GameUIService::HandleKeyPressed(u32 key_code, Window *window)
    {
        if (!AcceptsKeyboardInput(window))
            return false;
        if (!HasActiveNavigationScope())
            return false;

        const bool shift = Input::IsKeyDown(EKey::kSHIFT) || Input::IsKeyDown(EKey::kLSHIFT) || Input::IsKeyDown(EKey::kRSHIFT);
        switch (static_cast<EKey>(key_code))
        {
        case EKey::kTAB:
            return Navigate(shift ? EUINavigation::kPrevious : EUINavigation::kNext);
        case EKey::kUP:
            return Navigate(EUINavigation::kUp);
        case EKey::kDOWN:
            return Navigate(EUINavigation::kDown);
        case EKey::kLEFT:
            return Navigate(EUINavigation::kLeft);
        case EKey::kRIGHT:
            return Navigate(EUINavigation::kRight);
        case EKey::kRETURN:
        case EKey::kSPACE:
            return SubmitFocused();
        case EKey::kESCAPE:
            return CancelActive();
        default:
            return IsGameplayInputBlocked();
        }
    }

    void GameUIService::EnsureUIInputContext()
    {
        if (_ui_blocking_context != nullptr)
            return;
        Application *app = Application::Instance();
        InputSystem *input_sys = app != nullptr ? app->GetInputSystemPtr() : nullptr;
        if (input_sys == nullptr)
            return;

        _ui_blocking_context = MakeRef<InputContext>(kGameUIBlockingContextName);
        _ui_blocking_context->SetPriority(100000);
        _ui_blocking_context->SetBlocksLowerContexts(true);
        _ui_blocking_context->SetConsumeInput(true);
        _ui_blocking_context->SetIsUIContext(true);

        _ui_action_map = MakeRef<InputActionMap>(kGameUIActionMapName);

        // D-pad 2D composite for discrete UI navigation.
        {
            InputAction dpad("UI_NavigateDpad");
            dpad.SetActionType(EInputActionType::kValue);
            dpad.SetValueType(EInputValueType::kAxis2D);
            auto composite = MakeScope<Axis2DCompositeBinding>();
            composite->_up._control_path = "<Gamepad>/dpad_up";
            composite->_up._resolved_control = input_sys->ResolveControlPath(composite->_up._control_path);
            composite->_down._control_path = "<Gamepad>/dpad_down";
            composite->_down._resolved_control = input_sys->ResolveControlPath(composite->_down._control_path);
            composite->_left._control_path = "<Gamepad>/dpad_left";
            composite->_left._resolved_control = input_sys->ResolveControlPath(composite->_left._control_path);
            composite->_right._control_path = "<Gamepad>/dpad_right";
            composite->_right._resolved_control = input_sys->ResolveControlPath(composite->_right._control_path);
            dpad.SetComposite(std::move(composite));
            _ui_action_map->AddAction(std::move(dpad));
        }
        // Left stick 2D axis for analog UI navigation.
        {
            InputAction stick("UI_NavigateStick");
            stick.SetActionType(EInputActionType::kValue);
            stick.SetValueType(EInputValueType::kAxis2D);
            InputBinding binding;
            binding._control_path = "<Gamepad>/left_stick";
            binding._resolved_control = input_sys->ResolveControlPath(binding._control_path);
            stick.AddBinding(std::move(binding));
            _ui_action_map->AddAction(std::move(stick));
        }
        {
            InputAction submit("UI_Submit");
            submit.SetActionType(EInputActionType::kButton);
            submit.SetValueType(EInputValueType::kButton);
            InputBinding binding;
            binding._control_path = "<Gamepad>/button_south";
            binding._resolved_control = input_sys->ResolveControlPath(binding._control_path);
            submit.AddBinding(std::move(binding));
            _ui_action_map->AddAction(std::move(submit));
        }
        {
            InputAction cancel("UI_Cancel");
            cancel.SetActionType(EInputActionType::kButton);
            cancel.SetValueType(EInputValueType::kButton);
            InputBinding binding;
            binding._control_path = "<Gamepad>/button_east";
            binding._resolved_control = input_sys->ResolveControlPath(binding._control_path);
            cancel.AddBinding(std::move(binding));
            _ui_action_map->AddAction(std::move(cancel));
        }

        _ui_blocking_context->AddActionMap(_ui_action_map);
    }

    void GameUIService::SyncInputRouting()
    {
        Application *app = Application::Instance();
        InputSystem *input_sys = app != nullptr ? app->GetInputSystemPtr() : nullptr;
        if (input_sys == nullptr)
            return;

        auto *pipeline = RenderPipeline::Instance();
        const bool is_player = pipeline != nullptr && pipeline->IsPresentingToWindow();
        const bool viewport_ready = is_player ? (_view._window != nullptr) : _view._is_viewport_active;
        const bool should_block = !_is_shutting_down && IsGameplayInputBlocked() && viewport_ready;

        if (should_block)
        {
            EnsureUIInputContext();
            if (_ui_blocking_context != nullptr && input_sys->FindContext(kGameUIBlockingContextName) == nullptr)
            {
                input_sys->PushContext(_ui_blocking_context);
                _is_ui_blocking_context_pushed = true;
            }
        }
        else if (_is_ui_blocking_context_pushed || input_sys->FindContext(kGameUIBlockingContextName) != nullptr)
        {
            if (input_sys->FindContext(kGameUIBlockingContextName) != nullptr)
                input_sys->PopContext(kGameUIBlockingContextName);
            _is_ui_blocking_context_pushed = false;
            _last_nav_dir = static_cast<u8>(EUINavigation::kNone);
            _nav_repeat_timer = 0.0f;
        }
    }

    void GameUIService::TickNavigation(f32 dt)
    {
        Application *app = Application::Instance();
        InputSystem *input_sys = app != nullptr ? app->GetInputSystemPtr() : nullptr;
        if (input_sys == nullptr || !HasActiveNavigationScope() || !AcceptsKeyboardInput(_view._window))
        {
            _last_nav_dir = static_cast<u8>(EUINavigation::kNone);
            _nav_repeat_timer = 0.0f;
            return;
        }

        if (IsGameplayInputBlocked())
        {
            InputRouteState::Get().Consume(InputChannel::kKeyboard);
            InputRouteState::Get().Consume(InputChannel::kGamepad);
        }

        auto find_ui_action = [&](StringView name) -> const InputAction *
        {
            if (const InputAction *override_action = input_sys->FindAction(name))
                return override_action;
            return _ui_action_map != nullptr ? _ui_action_map->FindAction(name) : nullptr;
        };

        Vector2f nav_axis = Vector2f::kZero;
        if (const InputAction *nav = find_ui_action("UI_Navigate"))
            nav_axis = nav->GetValue().AsAxis2D();
        if (Axis2DToDirection(nav_axis) == EUINavigation::kNone)
        {
            if (const InputAction *dpad = find_ui_action("UI_NavigateDpad"))
                nav_axis = dpad->GetValue().AsAxis2D();
        }
        if (Axis2DToDirection(nav_axis) == EUINavigation::kNone)
        {
            if (const InputAction *stick = find_ui_action("UI_NavigateStick"))
                nav_axis = stick->GetValue().AsAxis2D();
        }

        const EUINavigation dir = Axis2DToDirection(nav_axis);
        const u8 dir_raw = static_cast<u8>(dir);
        if (dir == EUINavigation::kNone)
        {
            _last_nav_dir = dir_raw;
            _nav_repeat_timer = 0.0f;
        }
        else if (dir_raw != _last_nav_dir)
        {
            _last_nav_dir = dir_raw;
            _nav_repeat_timer = kGamepadNavInitialDelay;
            if (Navigate(dir))
                InputRouteState::Get().Consume(InputChannel::kGamepad);
        }
        else
        {
            _nav_repeat_timer -= std::max(0.0f, dt);
            if (_nav_repeat_timer <= 0.0f)
            {
                _nav_repeat_timer = kGamepadNavRepeatInterval;
                if (Navigate(dir))
                    InputRouteState::Get().Consume(InputChannel::kGamepad);
            }
        }

        if (const InputAction *submit = find_ui_action("UI_Submit"); submit != nullptr && submit->WasPerformedThisFrame())
        {
            if (SubmitFocused())
                InputRouteState::Get().Consume(InputChannel::kGamepad);
        }
        if (const InputAction *cancel = find_ui_action("UI_Cancel"); cancel != nullptr && cancel->WasPerformedThisFrame())
        {
            if (CancelActive())
                InputRouteState::Get().Consume(InputChannel::kGamepad);
        }
    }

    void GameUIService::OnWindowLostFocus(Window *window)
    {
        if (window != nullptr && _view._window != window)
            return;
        _last_nav_dir = static_cast<u8>(EUINavigation::kNone);
        _nav_repeat_timer = 0.0f;
        if (_view._editor_host_widget != nullptr)
            ClearEditorInputState();
        else
            ClearEditorHover();
    }

    void GameUIService::OnElementDestroying(UIElement *element)
    {
        if (_pre_blocking_focus == element)
            _pre_blocking_focus = nullptr;
    }

    void GameUIService::OnWidgetUnregistering(Widget *widget)
    {
        if (_pre_blocking_focus != nullptr && widget != nullptr &&
            IsElementInWidgetTree(_pre_blocking_focus, widget))
        {
            _pre_blocking_focus = nullptr;
        }
    }

    bool GameUIService::TryMapGameScreenPosition(Vector2f window_position, Vector2f &output_position) const
    {
        output_position = Vector2f::kZero;
        if (!_view._is_viewport_active || !_view._is_viewport_focused || _view._window == nullptr ||
            !std::isfinite(window_position.x) || !std::isfinite(window_position.y) ||
            !IsPointInRect(window_position, _view._editor_host_rect) || !IsPointInRect(window_position, _view._editor_visible_rect) ||
            _view._size.x <= 0.0f || _view._size.y <= 0.0f)
        {
            return false;
        }
        output_position = {(window_position.x - _view._editor_host_rect.x) * _view._size.x / _view._editor_host_rect.z,
                           (window_position.y - _view._editor_host_rect.y) * _view._size.y / _view._editor_host_rect.w};
        return true;
    }

    void GameUIService::ClearEditorInputState()
    {
        auto *manager = UIManager::Get();
        if (manager != nullptr)
        {
            if (auto *capture = manager->_capture_target; capture != nullptr && OwnsElement(capture))
            {
                capture->SetPressed(false);
                manager->ClearMouseCapture();
            }
            if (auto *focus = manager->GetFocusedElement(); focus != nullptr && OwnsElement(focus))
            {
                focus->SetPressed(false);
                manager->ClearFocus(focus);
            }
            if (auto *hover = manager->_hover_target; hover != nullptr && OwnsElement(hover))
            {
                hover->SetHovered(false);
                manager->_hover_target = nullptr;
            }
        }
        ClearEditorHover();
        _last_nav_dir = static_cast<u8>(EUINavigation::kNone);
        _nav_repeat_timer = 0.0f;
    }

    void GameUIService::ClearEditorHover()
    {
        for (const Instance &instance : _instances)
        {
            if (instance._alive && instance._widget != nullptr && instance._widget->HasHoverPath())
                instance._widget->ClearHoverState();
        }
    }

    UIElement *GameUIService::FindElement(GameUIHandle widget, const Guid &element_guid) const
    {
        const Instance *instance = Find(widget);
        if (instance == nullptr || instance->_widget == nullptr || instance->_widget->Root() == nullptr ||
            element_guid.IsEmpty())
            return nullptr;
        return instance->_widget->Root()->FindChildByGuid(element_guid, true);
    }

    UIElement *GameUIService::FindElementByName(GameUIHandle widget, const String &name, String *error) const
    {
        if (error != nullptr)
            error->clear();
        const Instance *instance = Find(widget);
        if (instance == nullptr || instance->_widget == nullptr || instance->_widget->Root() == nullptr)
        {
            if (error != nullptr)
                *error = "widget handle is invalid";
            return nullptr;
        }
        if (name.empty())
        {
            if (error != nullptr)
                *error = "element name is empty";
            return nullptr;
        }
        Vector<UIElement *> matches;
        std::function<void(UIElement *)> visit = [&](UIElement *element)
        {
            if (element == nullptr)
                return;
            if (element->Name() == name)
                matches.push_back(element);
            for (const auto &child: element->GetChildren())
                visit(child.get());
        };
        visit(instance->_widget->Root());
        if (matches.empty())
        {
            if (error != nullptr)
                *error = std::format("element '{}' not found", name);
            return nullptr;
        }
        if (matches.size() > 1u)
        {
            if (error != nullptr)
                *error = std::format("element name '{}' is ambiguous ({} matches)", name, matches.size());
            return nullptr;
        }
        return matches.front();
    }

    GameUIElementHandle GameUIService::FindElementHandle(GameUIHandle widget, const Guid &element_guid) const
    {
        return FindElement(widget, element_guid) != nullptr ? GameUIElementHandle{widget, element_guid}
                                                            : GameUIElementHandle{};
    }

    GameUIElementHandle GameUIService::FindElementHandleByName(GameUIHandle widget, const String &name,
                                                               String *error) const
    {
        UIElement *element = FindElementByName(widget, name, error);
        return element != nullptr ? GameUIElementHandle{widget, element->GuidValue()} : GameUIElementHandle{};
    }

    bool GameUIService::SetText(GameUIHandle widget, const Guid &element_guid, const String &text)
    {
        UIElement *element = FindElement(widget, element_guid);
        if (auto *text_element = element != nullptr ? element->As<Text>() : nullptr; text_element != nullptr)
        {
            text_element->SetText(text);
            return true;
        }
        if (auto *button = element != nullptr ? element->As<Button>() : nullptr; button != nullptr)
        {
            button->SetText(text);
            return true;
        }
        LOG_ERROR("GameUIService::SetText: element {} is missing or not a Text/Button", element_guid.ToString());
        return false;
    }

    bool GameUIService::GetText(GameUIHandle widget, const Guid &element_guid, String &out_text) const
    {
        UIElement *element = FindElement(widget, element_guid);
        if (auto *text_element = element != nullptr ? element->As<Text>() : nullptr; text_element != nullptr)
        {
            out_text = text_element->GetText();
            return true;
        }
        if (auto *button = element != nullptr ? element->As<Button>() : nullptr; button != nullptr)
        {
            out_text = button->GetText();
            return true;
        }
        return false;
    }

    bool GameUIService::SetImageTexture(GameUIHandle widget, const Guid &element_guid, const String &texture_asset_path)
    {
        UIElement *element = FindElement(widget, element_guid);
        auto *image = element != nullptr ? element->As<Image>() : nullptr;
        if (image == nullptr)
        {
            LOG_ERROR("GameUIService::SetImageTexture: element {} is missing or not an Image", element_guid.ToString());
            return false;
        }
        if (texture_asset_path.empty())
        {
            image->SetTexture(nullptr);
            return true;
        }
        const auto texture = AssetSystem::Get().LoadSnapshot<Render::Texture2D>(texture_asset_path);
        if (texture == nullptr)
        {
            LOG_ERROR("GameUIService::SetImageTexture: texture '{}' failed to load", texture_asset_path);
            return false;
        }
        image->SetTexture(texture.get());
        return true;
    }

    bool GameUIService::SetProgress(GameUIHandle widget, const Guid &element_guid, f32 normalized_value)
    {
        UIElement *element = FindElement(widget, element_guid);
        auto *progress = element != nullptr ? element->As<ProgressBar>() : nullptr;
        if (progress == nullptr)
        {
            LOG_ERROR("GameUIService::SetProgress: element {} is missing or not a ProgressBar", element_guid.ToString());
            return false;
        }
        progress->SetValue(normalized_value);
        return true;
    }

    bool GameUIService::GetProgress(GameUIHandle widget, const Guid &element_guid, f32 &out_value) const
    {
        UIElement *element = FindElement(widget, element_guid);
        auto *progress = element != nullptr ? element->As<ProgressBar>() : nullptr;
        if (progress == nullptr)
            return false;
        out_value = progress->GetValue();
        return true;
    }

    bool GameUIService::SetElementVisible(GameUIHandle widget, const Guid &element_guid, bool visible)
    {
        UIElement *element = FindElement(widget, element_guid);
        if (element == nullptr)
            return false;
        element->SetVisible(visible);
        return true;
    }

    bool GameUIService::IsElementVisible(GameUIHandle widget, const Guid &element_guid) const
    {
        UIElement *element = FindElement(widget, element_guid);
        return element != nullptr && element->IsVisible();
    }

    Ref<GameUIService::ListState> GameUIService::FindList(GameUIListHandle list) const
    {
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            return nullptr;
        }
        const Instance *instance = Find(list._widget);
        const auto *app = Application::Instance();
        const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (!list.IsValid() || instance == nullptr || (instance->_ownership == EGameUIOwnership::kScene &&
            (app == nullptr || !app->_is_playing_mode || scene == nullptr || instance->_scene != scene || instance->_scene_instance_id != scene->ID())))
        {
            return nullptr;
        }
        const auto found = std::find_if(instance->_lists.begin(), instance->_lists.end(), [&](const auto &state)
            { return state->_active && !state->_destroy_requested && state->_handle == list; });
        return found != instance->_lists.end() ? *found : nullptr;
    }

    bool GameUIService::IsListValid(GameUIListHandle list) const
    {
        return FindList(list) != nullptr && FindElement(list._widget, list._container) != nullptr;
    }

    bool GameUIService::IsListItemValid(GameUIListItemHandle item) const
    {
        const auto list = FindList(item._list);
        if (list == nullptr)
        {
            return false;
        }
        const auto *instance = Find(item._list._widget);
        const auto *container = FindElement(item._list._widget, item._list._container);
        return instance != nullptr && container != nullptr &&
            std::any_of(list->_items.begin(), list->_items.end(), [&](const ListItem &row)
            {
                return row._key == item._key && row._root->GuidValue() == item._root && row._root->GetOwningWidget() == instance->_widget.get() &&
                    row._root->GetParent() == container && FindElement(item._list._widget, item._root) == row._root.get();
            });
    }

    GameUIListHandle GameUIService::CreateList(GameUIHandle widget, const Guid &container_guid, const Ref<WidgetAsset> &row_template, String *error)
    {
        if (error != nullptr)
        {
            error->clear();
        }
        const auto fail = [&](const char *code) -> GameUIListHandle
        {
            if (error != nullptr)
            {
                *error = code;
            }
            return {};
        };
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            return fail("wrong_thread");
        }
        Instance *instance = Find(widget);
        UIElement *container = FindElement(widget, container_guid);
        if (instance == nullptr || container == nullptr)
        {
            return fail("invalid_handle");
        }
        const auto *app = Application::Instance();
        const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (instance->_ownership == EGameUIOwnership::kScene &&
            (app == nullptr || !app->_is_playing_mode || scene == nullptr || instance->_scene != scene || instance->_scene_instance_id != scene->ID()))
        {
            return fail("wrong_scene");
        }
        if ((container->As<VerticalBox>() == nullptr && container->As<HorizontalBox>() == nullptr) || !container->GetChildren().empty())
        {
            return fail("invalid_container");
        }
        for (const auto &existing : instance->_lists)
        {
            if (existing->_active && ListDescendant(container, FindElement(widget, existing->_handle._container)))
            {
                return fail("invalid_container");
            }
        }
        Vector<UIElement *> template_nodes;
        u32 template_depth = 0u;
        if (row_template == nullptr || !ListTreeNodes(row_template->Root(), 128u, 128u, template_nodes, template_depth))
        {
            return fail("invalid_template");
        }
        Vector<WidgetValidationDiagnostic> diagnostics;
        if (!ValidateWidgetAsset(*row_template, L"", diagnostics))
        {
            return fail("invalid_template");
        }
        auto state = MakeRef<ListState>();
        state->_prototype = CloneUIElementTree(row_template->RootRef());
        Vector<UIElement *> copied_nodes;
        u32 copied_depth = 0u;
        if (!ListTreeNodes(state->_prototype.get(), 128u, 128u, copied_nodes, copied_depth) || copied_nodes.size() != template_nodes.size())
        {
            return fail("invalid_template");
        }
        state->_handle = {widget, container_guid, _next_list_generation++};
        state->_source = row_template;
        state->_row_size = row_template->DesignSize();
        state->_node_count = static_cast<u32>(template_nodes.size());
        state->_depth = template_depth;
        if (auto *resources = AssetSystem::TryGet(); resources != nullptr)
        {
            state->_source_guid = resources->GetAssetGuid(row_template.get());
            if (!state->_source_guid.IsEmpty())
                state->_source_pin = resources->PinAsset(state->_source_guid);
            const auto source = resources->GetHandle<WidgetAsset>(state->_source_guid);
            if (resources->Database().Find(state->_source_guid) && source.Resolve().get() == row_template.get())
            {
                state->_source_revision = resources->Authoring().EditState(state->_source_guid)._revision;
                state->_snapshot_revision = source.GetRevision();
            }
        }
        instance->_lists.push_back(state);
        return state->_handle;
    }

    bool GameUIService::SetListKeys(GameUIListHandle handle, const Vector<String> &keys, String *error)
    {
        if (error != nullptr)
        {
            error->clear();
        }
        const auto fail = [&](const char *code)
        {
            if (error != nullptr)
            {
                *error = code;
            }
            return false;
        };
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            return fail("wrong_thread");
        }
        const auto list = FindList(handle);
        if (list == nullptr || list->_mutating)
        {
            return fail(list == nullptr ? "invalid_handle" : "busy");
        }
        Instance *instance = Find(handle._widget);
        const Ref<Widget> widget = instance->_widget;
        UIElement *container = FindElement(handle._widget, handle._container);
        if (container == nullptr || container->GetChildren().size() != list->_items.size() ||
            !std::all_of(list->_items.begin(), list->_items.end(), [&](const ListItem &row) { return row._root->GetParent() == container; }))
        {
            return fail("invalid_container");
        }
        if (list->_source_guid.IsValid())
        {
            auto *resources = AssetSystem::TryGet();
            const auto source = resources != nullptr ? resources->GetHandle<WidgetAsset>(list->_source_guid) : AssetHandle<WidgetAsset>{};
            if (resources == nullptr || !resources->Database().Find(list->_source_guid) || source.Resolve().get() != list->_source.get() ||
                resources->Authoring().EditState(list->_source_guid)._revision != list->_source_revision ||
                source.GetRevision() != list->_snapshot_revision)
            {
                return fail("template_revision_conflict");
            }
        }
        if (keys.size() > 128u)
        {
            return fail("capacity");
        }
        std::set<String> unique_keys;
        for (const auto &key : keys)
        {
            if (key.empty() || key.size() > 256u)
            {
                return fail("invalid_key");
            }
            if (!unique_keys.insert(key).second)
            {
                return fail("duplicate_key");
            }
        }
        Vector<UIElement *> all_nodes;
        u32 tree_depth = 0u;
        if (!ListTreeNodes(widget->Root(), 16384u, 128u, all_nodes, tree_depth))
        {
            return fail("capacity");
        }
        u32 container_depth = 0u;
        for (auto *parent = container; parent != nullptr && container_depth <= 128u; parent = parent->GetParent())
        {
            ++container_depth;
        }
        if (container_depth + list->_depth > 128u)
        {
            return fail("capacity");
        }
        u32 added_count = 0u, removed_count = 0u;
        for (const auto &key : keys)
        {
            added_count += std::none_of(list->_items.begin(), list->_items.end(), [&](const ListItem &row) { return row._key == key; }) ? 1u : 0u;
        }
        for (const auto &row : list->_items)
        {
            removed_count += unique_keys.contains(row._key) ? 0u : 1u;
        }
        if (all_nodes.size() - removed_count * list->_node_count + added_count * list->_node_count > 16384u)
        {
            return fail("capacity");
        }
        std::set<Guid> used_guids;
        for (auto *element : all_nodes)
        {
            used_guids.insert(element->GuidValue());
        }
        Vector<ListItem> desired;
        desired.reserve(keys.size());
        for (const auto &key : keys)
        {
            const auto previous = std::find_if(list->_items.begin(), list->_items.end(), [&](const ListItem &row) { return row._key == key; });
            if (previous != list->_items.end())
            {
                desired.push_back(*previous);
                continue;
            }
            ListItem row;
            row._key = key;
            row._root = CloneUIElementTree(list->_prototype);
            Vector<UIElement *> nodes;
            u32 depth = 0u;
            if (!ListTreeNodes(row._root.get(), 128u, 128u, nodes, depth) || nodes.size() != list->_node_count)
            {
                return fail("invalid_template");
            }
            row._element_guids.reserve(nodes.size());
            for (auto *element : nodes)
            {
                const Guid source_guid = element->GuidValue();
                do
                {
                    element->RegenerateGuid();
                } while (!used_guids.insert(element->GuidValue()).second);
                row._element_guids.emplace_back(source_guid, element->GuidValue());
            }
            desired.push_back(std::move(row));
        }
        list->_mutating = true;
        struct MutationGuard
        {
            GameUIService *_owner;
            Ref<ListState> _list;
            ~MutationGuard()
            {
                _list->_mutating = false;
                if (_list->_destroy_requested)
                {
                    _owner->DestroyList(_list->_handle);
                }
            }
        } mutation_guard{this, list};
        const auto current = [&]()
        {
            const auto *owner = Find(handle._widget);
            const bool valid = FindList(handle) == list && owner != nullptr && owner->_widget == widget &&
                FindElement(handle._widget, handle._container) == container;
            if (!valid)
            {
                list->_destroy_requested = true; // A callback lost the owner; retire its exact old rows at the diff boundary as well.
            }
            return valid;
        };
        for (const auto &row : list->_items)
        {
            if (unique_keys.contains(row._key))
            {
                continue;
            }
            instance = Find(handle._widget);
            ReleaseButtonChannels(*instance, row._root.get());
            if (auto *manager = UIManager::Get(); manager != nullptr)
            {
                if (ListDescendant(manager->GetFocusedElement(), row._root.get()))
                {
                    instance->_focused_element_guid = Guid::EmptyGuid();
                    manager->SetFocus(nullptr);
                }
                if (ListDescendant(manager->_capture_target, row._root.get()))
                {
                    manager->ClearMouseCapture();
                }
                if (ListDescendant(manager->_hover_target, row._root.get()))
                {
                    manager->_hover_target = nullptr;
                }
            }
            if (!current())
            {
                return fail("owner_lost");
            }
            container->RemoveChild(row._root);
            if (!current())
            {
                return fail("owner_lost");
            }
        }
        for (u32 index = 0u; index < desired.size(); ++index)
        {
            auto &row = desired[index];
            if (row._root->GetParent() == nullptr)
            {
                container->AddChild(row._root);
                if (!current())
                {
                    return fail("owner_lost");
                }
                const bool vertical = container->As<VerticalBox>() != nullptr;
                row._root->GetSlotAs<LinearSlot>().Size(list->_row_size).SizePolicy(vertical ? ESizePolicy::kFill : ESizePolicy::kFixed,
                    vertical ? ESizePolicy::kFixed : ESizePolicy::kFill);
                instance = Find(handle._widget);
                BindButtonChannels(*instance, row._root.get());
            }
            container->MoveChild(row._root.get(), index);
        }
        list->_items = std::move(desired);
        return true;
    }

    GameUIListItemHandle GameUIService::FindListItem(GameUIListHandle handle, const String &key) const
    {
        const auto list = FindList(handle);
        if (list == nullptr)
        {
            return {};
        }
        const auto found = std::find_if(list->_items.begin(), list->_items.end(), [&](const ListItem &row) { return row._key == key; });
        return found != list->_items.end() ? GameUIListItemHandle{handle, found->_root->GuidValue(), key} : GameUIListItemHandle{};
    }

    GameUIElementHandle GameUIService::FindItemElement(GameUIListItemHandle item, const Guid &template_element) const
    {
        if (!IsListItemValid(item))
        {
            return {};
        }
        const auto list = FindList(item._list);
        const auto row = std::find_if(list->_items.begin(), list->_items.end(), [&](const ListItem &value) { return value._root->GuidValue() == item._root; });
        const auto found = std::find_if(row->_element_guids.begin(), row->_element_guids.end(), [&](const auto &value)
            { return value.first == template_element; });
        return found != row->_element_guids.end() ? FindElementHandle(item._list._widget, found->second) : GameUIElementHandle{};
    }

    GameUIElementHandle GameUIService::FindItemElementByName(GameUIListItemHandle item, const String &name, String *error) const
    {
        if (error != nullptr)
        {
            error->clear();
        }
        if (!IsListItemValid(item) || name.empty())
        {
            if (error != nullptr)
            {
                *error = "invalid_handle";
            }
            return {};
        }
        UIElement *root = FindElement(item._list._widget, item._root);
        Vector<UIElement *> nodes;
        u32 depth = 0u;
        if (!ListTreeNodes(root, 128u, 128u, nodes, depth))
        {
            if (error != nullptr)
            {
                *error = "capacity";
            }
            return {};
        }
        GameUIElementHandle found;
        for (auto *element : nodes)
        {
            if (element->Name() != name)
            {
                continue;
            }
            if (found.IsValid())
            {
                if (error != nullptr)
                {
                    *error = "ambiguous_element";
                }
                return {};
            }
            found = {item._list._widget, element->GuidValue()};
        }
        if (!found.IsValid() && error != nullptr)
        {
            *error = "element_not_found";
        }
        return found;
    }

    bool GameUIService::DestroyList(GameUIListHandle handle)
    {
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            return false;
        }
        // Cleanup uses exact owner generation rather than the live Scene/pending filters used by public reads.
        Instance *instance = Find(handle._widget);
        if (instance == nullptr)
        {
            return false;
        }
        const auto found = std::find_if(instance->_lists.begin(), instance->_lists.end(), [&](const auto &state)
            { return state->_active && state->_handle == handle; });
        if (found == instance->_lists.end())
        {
            return false;
        }
        const Ref<ListState> list = *found;
        if (list->_destroy_requested && list->_mutating)
        {
            return true;
        }
        const Ref<Widget> widget = instance->_widget;
        UIElement *container = FindElement(handle._widget, handle._container);
        list->_destroy_requested = true;
        // Invalidate copied listeners immediately, but do not erase the outer diff's rows/channels while it is iterating.
        for (const auto &binding : instance->_click_bindings)
        {
            if (binding._alive != nullptr && ((container != nullptr && ListDescendant(binding._button, container)) ||
                std::any_of(list->_items.begin(), list->_items.end(), [&](const ListItem &row)
                    { return ListDescendant(binding._button, row._root.get()); })))
            {
                *binding._alive = false;
            }
        }
        if (list->_mutating)
        {
            return true;
        }
        list->_active = false;
        std::erase(instance->_lists, list); // Retire identity before user focus/structure callbacks can create another list.
        Vector<Ref<UIElement>> roots;
        roots.reserve(list->_items.size() + (container != nullptr ? container->GetChildren().size() : 0u));
        for (const auto &row : list->_items)
        {
            roots.push_back(row._root);
        }
        if (container != nullptr)
        {
            for (const auto &root : container->GetChildren())
            {
                if (std::find(roots.begin(), roots.end(), root) == roots.end())
                {
                    roots.push_back(root); // Includes a newly mounted clone from an interrupted AddChild callback.
                }
            }
        }
        for (const auto &root : roots)
        {
            instance = Find(handle._widget);
            if (instance == nullptr || instance->_widget != widget)
            {
                break; // Host teardown already expired its channels; never borrow a reused Widget slot.
            }
            ReleaseButtonChannels(*instance, root.get());
            if (auto *manager = UIManager::Get(); manager != nullptr)
            {
                if (ListDescendant(manager->GetFocusedElement(), root.get()))
                {
                    instance->_focused_element_guid = Guid::EmptyGuid();
                    manager->SetFocus(nullptr);
                }
                if (ListDescendant(manager->_capture_target, root.get()))
                {
                    manager->ClearMouseCapture();
                }
                if (ListDescendant(manager->_hover_target, root.get()))
                {
                    manager->_hover_target = nullptr;
                }
            }
            instance = Find(handle._widget);
            if (instance == nullptr || instance->_widget != widget)
            {
                break;
            }
            if (container != nullptr && root->GetParent() == container && root->GetOwningWidget() == widget.get())
            {
                container->RemoveChild(root);
            }
        }
        list->_items.clear();
        return true;
    }

    Delegate<>::EventView GameUIService::GetButtonClickView(const GameUIElementHandle &element) const
    {
        if (!element.IsValid())
            return {};
        const Instance *instance = Find(element._widget);
        if (instance == nullptr)
            return {};
        const ClickBinding *binding = FindClickBinding(*instance, element._element);
        if (binding == nullptr || binding->_delegate == nullptr)
            return {};
        return binding->_delegate->GetEventView();
    }

    GameUIEventView GameUIService::GetGuardedButtonClickView(const GameUIElementHandle &element) const
    {
        const Instance *instance = Find(element._widget);
        const ClickBinding *binding = instance != nullptr ? FindClickBinding(*instance, element._element) : nullptr;
        return binding != nullptr && binding->_delegate != nullptr ? GameUIEventView{binding->_delegate->GetEventView(), binding->_alive} : GameUIEventView{};
    }

    const GameUIService::ClickBinding *GameUIService::FindClickBinding(const Instance &instance,
                                                                       const Guid &element_guid) const
    {
        const auto it = std::find_if(instance._click_bindings.begin(), instance._click_bindings.end(),
                                     [&element_guid](const ClickBinding &binding)
                                     { return binding._guid == element_guid; });
        return it != instance._click_bindings.end() ? &*it : nullptr;
    }

    void GameUIService::BindButtonChannels(Instance &instance, UIElement *subtree)
    {
        if (instance._widget == nullptr || instance._widget->Root() == nullptr)
            return;
        Vector<Button *> buttons;
        std::function<void(UIElement *)> visit = [&](UIElement *element)
        {
            if (element == nullptr)
                return;
            if (auto *button = element->As<Button>(); button != nullptr)
                buttons.push_back(button);
            for (const auto &child: element->GetChildren())
                visit(child.get());
        };
        visit(subtree != nullptr ? subtree : instance._widget->Root());
        for (Button *button: buttons)
        {
            const Guid element_guid = button->GuidValue();
            if (element_guid.IsEmpty() || FindClickBinding(instance, element_guid) != nullptr)
                continue;
            const auto alive = MakeRef<bool>(true);
            const Weak<bool> weak_alive = alive;
            auto delegate = std::make_shared<Delegate<>>();
            std::weak_ptr<Delegate<>> weak_delegate = delegate;
            const Weak<ObservationChannel> weak_observation = _observation_channel;
            const Weak<Widget> weak_widget = instance._widget;
            const GameUIElementHandle source{MakeHandle(static_cast<u32>(&instance - _instances.data())), element_guid};
            const Guid scene_guid = instance._scene != nullptr ? instance._scene->AssetGuid() : Guid::EmptyGuid();
            const u64 scene_instance_id = instance._scene != nullptr ? instance._scene_instance_id : 0u;
            const Delegate<>::Handle handle = button->OnMouseClick().Subscribe(
                [weak_delegate, weak_observation, weak_widget, weak_alive, source, scene_guid, scene_instance_id](UIEvent &event)
            {
                const auto alive = weak_alive.lock();
                if (alive == nullptr || !*alive)
                {
                    return;
                }
                const auto observation = weak_observation.lock();
                const auto widget = weak_widget.lock();
                if (observation != nullptr && widget != nullptr && observation->_events.HasSubscribers())
                {
                    const auto stamp = widget->CompletedLayout();
                    const GameUIObservationEvent value{source, scene_guid, scene_instance_id, observation->_active_receipt_id,
                        stamp._revision, stamp._frame_index, "click", event._key_code == EKey::kRETURN ? "submit" : "pointer", stamp._ready};
                    observation->_events.Invoke(value);
                }
                if (const auto click_delegate = weak_delegate.lock(); *alive && click_delegate != nullptr)
                {
                    click_delegate->Invoke();
                }
            });
            instance._click_bindings.push_back(ClickBinding{button, element_guid, std::move(delegate), handle, alive});
        }
    }

    void GameUIService::ReleaseButtonChannels(Instance &instance, UIElement *subtree)
    {
        std::erase_if(instance._click_bindings, [&](const ClickBinding &binding)
        {
            if (subtree != nullptr && !ListDescendant(binding._button, subtree))
            {
                return false;
            }
            if (binding._alive != nullptr)
            {
                *binding._alive = false;
            }
            if (binding._button != nullptr)
            {
                binding._button->OnMouseClick().Unsubscribe(binding._handle);
            }
            return true;
        });
    }

    bool GameUIService::DestroyWidget(GameUIHandle handle)
    {
        const Instance *instance = Find(handle);
        if (instance == nullptr)
            return false;
        ReleaseInstance(handle._index);
        SyncInputRouting();
        return true;
    }

    void GameUIService::DestroySceneWidgets(SceneManagement::Scene *scene)
    {
        for (u32 index = 0u; index < _instances.size(); ++index)
        {
            const Instance &instance = _instances[index];
            if (!instance._alive || instance._ownership != EGameUIOwnership::kScene)
                continue;
            if (scene == nullptr || instance._scene == scene)
                ReleaseInstance(index);
        }
        if (scene == nullptr || _auto_scene == scene)
        {
            _auto_scene = nullptr;
            _auto_hud = {};
        }
        SyncInputRouting();
    }

    void GameUIService::Tick()
    {
        if (_is_shutting_down)
            return;
        EnsureAssetReloadListener();
        ApplyViewContext();
        UpdateSceneOwnership();
        SyncInputRouting();
    }

    GameUIDiagnostics GameUIService::GetDiagnostics() const
    {
        GameUIDiagnostics diag;
        diag._active_widget_count = _instance_count;
        diag._total_slot_count = static_cast<u64>(_instances.size());
        diag._free_slot_count = static_cast<u64>(_free_slots.size());
        std::set<ObjectId> texture_ids;
        const auto collect_textures = [&](auto &&self, UIElement *element) -> void
        {
            if (!element)
                return;
            if (auto *image = dynamic_cast<Image *>(element); image && image->HasTexturePin() && image->GetTexture())
                texture_ids.insert(image->GetTexture()->ID());
            for (const auto &child : element->GetChildren())
                self(self, child.get());
        };
        for (const auto &instance : _instances)
            if (instance._alive && instance._widget)
                collect_textures(collect_textures, instance._widget->Root());
        diag._pinned_texture_count = static_cast<u64>(texture_ids.size());
        diag._blocking_context_pushed = _is_ui_blocking_context_pushed;
        for (const Instance &instance : _instances)
        {
            if (!instance._alive)
                continue;
            diag._click_channel_count += static_cast<u64>(instance._click_bindings.size());
            for (const ClickBinding &binding : instance._click_bindings)
            {
                if (binding._delegate != nullptr)
                    diag._click_subscriber_count += static_cast<u64>(binding._delegate->SubscriberCount());
            }
            if (instance._cancel_delegate != nullptr)
            {
                ++diag._cancel_channel_count;
                diag._cancel_subscriber_count += static_cast<u64>(instance._cancel_delegate->SubscriberCount());
            }
            if (instance._widget != nullptr &&
                instance._widget->_visibility == EVisibility::kVisible &&
                instance._input_mode == EGameUIInputMode::kBlocking)
            {
                ++diag._blocking_widget_count;
            }
        }
        if (const auto *manager = UIManager::Get(); manager != nullptr)
        {
            diag._popup_stack_count = static_cast<u64>(manager->PopupCount());
            for (const auto &widget : manager->_widgets)
            {
                if (widget != nullptr && widget->IsGameUI())
                    ++diag._registered_game_widget_count;
            }
        }
        return diag;
    }

    void GameUIService::EnsureAssetReloadListener()
    {
        if (_asset_reload_listener_id != 0u || _is_shutting_down)
            return;
        if (auto *resources = AssetSystem::TryGet(); resources != nullptr)
        {
            _asset_reload_listener_id = resources->AddAssetReloadedListener([this](const Guid &guid)
            {
                OnAssetReloaded(guid);
            });
        }
    }

    void GameUIService::OnAssetReloaded(const Guid &guid)
    {
        if (_is_shutting_down || guid.IsEmpty())
            return;
        const auto asset = AssetSystem::Get().Database().Find(guid);
        if (!asset)
            return;
        if (asset->_type == Render::Texture2D::StaticType())
        {
            return;
        }
        if (asset->_type != WidgetAsset::StaticType())
            return;

        const Guid reloaded_guid = asset->_guid;
        bool rebuild_auto_hud = _auto_scene != nullptr && _auto_scene->GameUIAssetGuid() == reloaded_guid;
        Vector<u32> stale_indices;
        for (u32 index = 0u; index < _instances.size(); ++index)
        {
            const Instance &instance = _instances[index];
            if (instance._alive && instance._asset_guid == reloaded_guid)
                stale_indices.push_back(index);
        }
        for (const u32 index : stale_indices)
        {
            if (_auto_hud.IsValid() && _auto_hud._index == index)
                rebuild_auto_hud = true;
            ReleaseInstance(index);
        }
        if (rebuild_auto_hud)
        {
            _auto_scene = nullptr;
            _auto_hud = {};
            UpdateSceneOwnership();
        }
        SyncInputRouting();
    }

    void GameUIService::ReleaseAll()
    {
        if (_is_shutting_down)
            return;
        _is_shutting_down = true;
        if (_asset_reload_listener_id != 0u)
        {
            if (auto *resources = AssetSystem::TryGet(); resources != nullptr)
                resources->RemoveAssetReloadedListener(_asset_reload_listener_id);
            _asset_reload_listener_id = 0u;
        }
        if (auto *app = Application::Instance(); app != nullptr && app->GetInputSystemPtr() != nullptr)
        {
            if (app->GetInputSystem().FindContext(kGameUIBlockingContextName) != nullptr)
                app->GetInputSystem().PopContext(kGameUIBlockingContextName);
        }
        _is_ui_blocking_context_pushed = false;
        _ui_blocking_context.reset();
        _ui_action_map.reset();
        _pre_blocking_focus = nullptr;
        _last_nav_dir = static_cast<u8>(EUINavigation::kNone);
        _nav_repeat_timer = 0.0f;

        for (u32 index = 0u; index < _instances.size(); ++index)
        {
            if (_instances[index]._alive)
                ReleaseInstance(index);
        }
        _instances.clear();
        _free_slots.clear();
        _sorted_indices.clear();
        _draw_order.clear();
        _instance_count = 0u;
        _auto_scene = nullptr;
        _auto_hud = {};
        _view = {};
    }

    void GameUIService::RecordGameUI(Render::CommandBuffer *cmd)
    {
        if (cmd == nullptr || _instance_count == 0u)
            return;
        RebuildSortedIndices();
        _draw_order.clear();
        _draw_order.reserve(_sorted_indices.size());
        for (u32 index: _sorted_indices)
            _draw_order.push_back(_instances[index]._widget.get());
        UIRenderer::Get()->RecordWidgets(cmd, _draw_order);
    }

    GameUIService::Instance *GameUIService::Find(GameUIHandle handle)
    {
        if (handle._index >= _instances.size())
            return nullptr;
        Instance &instance = _instances[handle._index];
        return instance._alive && instance._generation == handle._generation ? &instance : nullptr;
    }

    const GameUIService::Instance *GameUIService::Find(GameUIHandle handle) const
    {
        if (handle._index >= _instances.size())
            return nullptr;
        const Instance &instance = _instances[handle._index];
        return instance._alive && instance._generation == handle._generation ? &instance : nullptr;
    }

    GameUIHandle GameUIService::MakeHandle(u32 index) const
    {
        if (index >= _instances.size() || !_instances[index]._alive)
            return {};
        return {index, _instances[index]._generation};
    }

    void GameUIService::RebuildSortedIndices()
    {
        _sorted_indices.clear();
        for (u32 index = 0u; index < _instances.size(); ++index)
        {
            const Instance &instance = _instances[index];
            if (instance._alive && instance._widget != nullptr)
                _sorted_indices.push_back(index);
        }
        std::stable_sort(_sorted_indices.begin(), _sorted_indices.end(), [this](u32 lhs, u32 rhs)
        {
            return _instances[lhs]._sort_key < _instances[rhs]._sort_key;
        });
    }

    u32 GameUIService::FindActiveNavigationInstanceIndex() const
    {
        u32 best_blocking = kInvalidInstanceIndex;
        u32 best_sort_key = 0u;
        for (u32 index = 0u; index < _instances.size(); ++index)
        {
            const Instance &instance = _instances[index];
            if (!instance._alive || instance._widget == nullptr ||
                instance._widget->_visibility != EVisibility::kVisible)
                continue;
            if (instance._input_mode == EGameUIInputMode::kBlocking &&
                (best_blocking == kInvalidInstanceIndex || instance._sort_key > best_sort_key))
            {
                best_blocking = index;
                best_sort_key = instance._sort_key;
            }
        }
        if (best_blocking != kInvalidInstanceIndex)
            return best_blocking;

        if (auto *manager = UIManager::Get(); manager != nullptr && manager->GetFocusedElement() != nullptr)
        {
            UIElement *focused = manager->GetFocusedElement();
            for (u32 index = 0u; index < _instances.size(); ++index)
            {
                const Instance &instance = _instances[index];
                if (instance._alive && instance._widget != nullptr &&
                    instance._widget->_visibility == EVisibility::kVisible &&
                    IsElementInWidgetTree(focused, instance._widget.get()))
                {
                    return index;
                }
            }
        }
        return kInvalidInstanceIndex;
    }

    void GameUIService::ActivateScopeFocus(u32 instance_index)
    {
        if (instance_index >= _instances.size())
            return;
        Instance &instance = _instances[instance_index];
        if (!instance._alive || instance._widget == nullptr || instance._widget->Root() == nullptr ||
            instance._widget->_visibility != EVisibility::kVisible)
            return;

        auto *manager = UIManager::Get();
        if (manager == nullptr)
            return;

        // Only allow the topmost active blocking widget to claim focus.
        const u32 active_index = FindActiveNavigationInstanceIndex();
        if (active_index != kInvalidInstanceIndex && active_index != instance_index)
            return;

        UIElement *current_focus = manager->GetFocusedElement();
        if (current_focus != nullptr && !OwnsElement(current_focus))
            _pre_blocking_focus = current_focus;

        UIElement *target = nullptr;
        if (!instance._focused_element_guid.IsEmpty())
        {
            UIElement *saved = FindElement(MakeHandle(instance_index), instance._focused_element_guid);
            if (saved != nullptr && saved->CanReceiveFocus())
                target = saved;
        }
        if (target == nullptr)
        {
            Vector<UIElement *> candidates;
            CollectNavigableElements(instance._widget->Root(), candidates);
            if (!candidates.empty())
                target = candidates.front();
        }
        if (target != nullptr)
        {
            instance._focused_element_guid = target->GuidValue();
            manager->SetFocus(target);
        }
        else if (current_focus != nullptr && !IsElementInWidgetTree(current_focus, instance._widget.get()))
        {
            manager->ClearFocus();
        }
    }

    void GameUIService::DeactivateScopeFocus(u32 instance_index)
    {
        if (instance_index >= _instances.size())
            return;
        Instance &instance = _instances[instance_index];
        auto *manager = UIManager::Get();
        if (manager == nullptr)
            return;

        UIElement *focused = manager->GetFocusedElement();
        const bool had_focus = instance._widget != nullptr && IsElementInWidgetTree(focused, instance._widget.get());
        if (had_focus)
            manager->ClearFocus();

        const u32 next_index = FindActiveNavigationInstanceIndex();
        if (next_index != kInvalidInstanceIndex && next_index != instance_index)
        {
            ActivateScopeFocus(next_index);
            return;
        }
        if (had_focus && _pre_blocking_focus != nullptr)
        {
            UIElement *restore = _pre_blocking_focus;
            _pre_blocking_focus = nullptr;
            if (restore->GetOwningWidget() != nullptr && restore->IsVisible() &&
                restore->IsInteractiveEnabled() && restore->IsStateVisible())
            {
                manager->SetFocus(restore);
            }
        }
        else if (!IsGameplayInputBlocked())
        {
            _pre_blocking_focus = nullptr;
        }
    }

    GameUIHandle GameUIService::AddInstance(Ref<Widget> widget, Ref<WidgetAsset> asset, const Guid &asset_guid,
                                            SceneManagement::Scene *scene, EGameUIOwnership ownership, EGameUILayer layer)
    {
        u32 index;
        if (!_free_slots.empty())
        {
            index = _free_slots.back();
            _free_slots.pop_back();
        }
        else
        {
            index = static_cast<u32>(_instances.size());
            _instances.emplace_back();
        }
        Instance &instance = _instances[index];
        const u32 generation = instance._generation;
        instance._widget = std::move(widget);
        instance._asset = std::move(asset);
        instance._asset_guid = asset_guid;
        instance._origin_asset_revision = 0u;
        instance._origin_snapshot_revision = 0u;
        instance._has_origin_revision = false;
        instance._asset_pin.Reset();
        if (auto *resources = AssetSystem::TryGet(); resources != nullptr && asset_guid.IsValid())
        {
            instance._asset_pin = resources->PinAsset(asset_guid);
            const auto source = resources->GetHandle<WidgetAsset>(asset_guid);
            if (resources->Database().Find(asset_guid) && source.Resolve().get() == instance._asset.get())
            {
                instance._origin_asset_revision = resources->Authoring().EditState(asset_guid)._revision;
                instance._origin_snapshot_revision = source.GetRevision();
                instance._has_origin_revision = true;
            }
        }
        instance._scene = scene;
        instance._scene_instance_id = scene != nullptr ? scene->ID() : 0u;
        instance._ownership = ownership;
        instance._layer = layer;
        instance._input_mode = DefaultInputModeForLayer(layer);
        instance._has_custom_scaler = false;
        instance._design_size = instance._asset != nullptr && instance._asset->DesignSize().x > 0.0f &&
                                        instance._asset->DesignSize().y > 0.0f
                                    ? instance._asset->DesignSize()
                                    : Vector2f{1920.0f, 1080.0f};
        instance._focused_element_guid = Guid::EmptyGuid();
        instance._cancel_delegate.reset();
        instance._cancel_alive.reset();
        instance._sort_key = LayerBase(layer) + _next_order++;
        instance._alive = true;
        ++_instance_count;
        BindButtonChannels(instance);
        RebuildSortedIndices();
        return {index, generation};
    }

    void GameUIService::ReleaseInstance(u32 index)
    {
        if (index >= _instances.size() || !_instances[index]._alive)
            return;
        Instance &instance = _instances[index];
        for (const auto &list : instance._lists)
        {
            list->_active = false;
        }
        if (instance._cancel_alive != nullptr)
        {
            *instance._cancel_alive = false;
        }
        DeactivateScopeFocus(index);
        if (instance._widget != nullptr)
        {
            ReleaseButtonChannels(instance);
            if (auto *manager = UIManager::Get())
                manager->UnRegisterWidget(instance._widget.get());
        }
        if (_auto_hud.IsValid() && _auto_hud._index == index)
            _auto_hud = {};
        instance._lists.clear();
        instance._widget.reset();
        instance._asset.reset();
        instance._asset_pin.Reset();
        instance._asset_guid = Guid::EmptyGuid();
        instance._scene = nullptr;
        instance._focused_element_guid = Guid::EmptyGuid();
        instance._cancel_delegate.reset();
        instance._cancel_alive.reset();
        instance._alive = false;
        ++instance._generation;
        --_instance_count;
        _free_slots.push_back(index);
        RebuildSortedIndices();
    }

    GameUIHandle GameUIService::GetSceneHudHandle()
    {
        if (!_is_shutting_down)
            UpdateSceneOwnership();
        return _auto_hud;
    }

    void GameUIService::UpdateSceneOwnership()
    {
        if (_is_updating_scene_ownership)
            return;
        struct UpdateScope
        {
            bool &_flag;
            ~UpdateScope() { _flag = false; }
        } update_scope{_is_updating_scene_ownership};
        _is_updating_scene_ownership = true;

        Application *app = Application::Instance();
        const bool is_playing = app != nullptr && app->_is_playing_mode;
        SceneManagement::Scene *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();

        if (!is_playing)
        {
            if (_was_playing)
            {
                DestroySceneWidgets(nullptr);
                _auto_scene = nullptr;
                _auto_hud = {};
            }
            _was_playing = false;
            _active_scene = active_scene;
            return;
        }

        _was_playing = true;
        if (active_scene != _active_scene || _auto_scene != active_scene)
        {
            for (u32 index = 0u; index < _instances.size(); ++index)
            {
                const Instance &instance = _instances[index];
                if (instance._alive && instance._ownership == EGameUIOwnership::kScene && instance._scene != active_scene)
                    ReleaseInstance(index);
            }
            // Keep _auto_scene null while loading the HUD snapshot so synchronous publication
            // notifications during LoadSnapshot cannot re-enter and create a duplicate HUD.
            _auto_scene = nullptr;
            _auto_hud = {};
            if (active_scene != nullptr && !active_scene->GameUIAssetGuid().IsEmpty())
            {
                auto asset = AssetSystem::Get().LoadSnapshot<WidgetAsset>(active_scene->GameUIAssetGuid());
                _auto_scene = active_scene;
                if (asset != nullptr)
                {
                    _auto_hud = CreateWidget(asset, EGameUIOwnership::kScene, EGameUILayer::kHud);
                    if (Instance *inst = Find(_auto_hud); inst != nullptr && inst->_asset_guid.IsEmpty())
                        inst->_asset_guid = active_scene->GameUIAssetGuid();
                }
                if (!_auto_hud.IsValid())
                    LOG_ERROR("GameUIService: scene '{}' HUD asset {} failed to load or instantiate", active_scene->Name(),
                              active_scene->GameUIAssetGuid().ToString());
            }
            else
            {
                _auto_scene = active_scene;
            }
        }
        _active_scene = active_scene;
    }

    void GameUIService::ApplyInstanceTransform(Instance &instance)
    {
        if (!instance._alive || instance._widget == nullptr)
            return;
        RenderPipeline *pipeline = RenderPipeline::Instance();
        const GameUIScalerConfig &scaler = instance._has_custom_scaler ? instance._custom_scaler : _view._scaler;
        const GameUIViewportTransform transform =
            ComputeViewportTransform(_view._size, instance._design_size, scaler);
        instance._widget->SetSize(transform._layout_size);
        instance._widget->SetPosition(Vector2f::kZero);
        instance._widget->SetViewportTransform(transform._scale, transform._offset);
        if (_view._output != nullptr)
            instance._widget->BindOutput(_view._output, nullptr);

        const bool is_player = pipeline != nullptr && pipeline->IsPresentingToWindow();
        instance._widget->SetInputWindow(is_player ? _view._window : nullptr);
        instance._widget->SetInputViewport(is_player ? Vector4f::kZero : _view._editor_host_rect, _view._size);
    }

    void GameUIService::ApplyViewContext()
    {
        RenderPipeline *pipeline = RenderPipeline::Instance();
        Render::Camera *camera = Render::Camera::sCurrent;
        if (pipeline == nullptr || camera == nullptr)
            return;
        const Vector2D<u32> output_size = camera->OutputSize();
        if (output_size.x == 0u || output_size.y == 0u)
            return;
        auto *output = pipeline->EnsureGameViewOutput(static_cast<u16>(output_size.x),
                                                      static_cast<u16>(output_size.y));
        if (output == nullptr)
            return;
        const Vector2f size(static_cast<f32>(output_size.x), static_cast<f32>(output_size.y));
        const bool is_player = pipeline->IsPresentingToWindow();
        Window *window = is_player && Application::Instance() != nullptr ? Application::Instance()->GetWindowPtr() : _view._window;
        const GameUIViewportTransform view_transform =
            ComputeViewportTransform(size, _view._design_size, _view._scaler);
        const bool unchanged = _view._output == output && NearbyEqual(_view._size, size) &&
                               _view._window == window &&
                               NearbyEqual(_view._layout_size, view_transform._layout_size) &&
                               NearbyEqual(_view._viewport_scale, view_transform._scale) &&
                               NearbyEqual(_view._viewport_offset, view_transform._offset);
        if (!is_player && !NearbyEqual(_view._size, size))
            ClearEditorInputState();
        _view._window = window;
        _view._output = output;
        _view._size = size;
        _view._layout_size = view_transform._layout_size;
        _view._viewport_scale = view_transform._scale;
        _view._viewport_offset = view_transform._offset;
        if (is_player)
        {
            _view._is_viewport_active = true;
            _view._is_viewport_focused = true;
        }
        if (unchanged)
            return;
        for (Instance &instance: _instances)
        {
            if (!instance._alive || instance._widget == nullptr)
                continue;
            ApplyInstanceTransform(instance);
        }
    }
}// namespace Ailu::UI

namespace Ailu::UI
{
    namespace
    {
        bool ObservationFinite(Vector4f rect)
        {
            return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.z) && std::isfinite(rect.w);
        }

        Vector4f ObservationIntersection(Vector4f first, Vector4f second)
        {
            const f32 left = std::max(first.x, second.x), top = std::max(first.y, second.y);
            return {left, top, std::max(0.0f, std::min(first.x + first.z, second.x + second.z) - left),
                    std::max(0.0f, std::min(first.y + first.w, second.y + second.w) - top)};
        }

        Vector4f ObservationBounds(const Array<Vector2f, 4u> &corners)
        {
            f32 left = corners[0].x, top = corners[0].y, right = left, bottom = top;
            for (const Vector2f point : corners)
            {
                left = std::min(left, point.x);
                top = std::min(top, point.y);
                right = std::max(right, point.x);
                bottom = std::max(bottom, point.y);
            }
            return {left, top, right - left, bottom - top};
        }

        bool ObservationInside(Vector2f point, Vector4f rect)
        {
            return rect.z > 0.0f && rect.w > 0.0f && point.x >= rect.x && point.x < rect.x + rect.z &&
                point.y >= rect.y && point.y < rect.y + rect.w;
        }

        bool ObservationDescendant(const UIElement *hit, const UIElement *target)
        {
            for (const UIElement *node = hit; node != nullptr; node = node->GetParent())
            {
                if (node == target)
                {
                    return true;
                }
            }
            return false;
        }

        bool ObservationEnabled(const UIElement *element)
        {
            for (const UIElement *node = element; node != nullptr; node = node->GetParent())
            {
                if (!node->IsVisible() || node->_visibility != EVisibility::kVisible || !node->IsStateVisible() || !node->IsInteractiveEnabled())
                {
                    return false;
                }
            }
            return true;
        }

        void ObservationDiagnostic(WidgetLayoutObservation &result, const UIElementObservation &element, const String &code,
                                   const String &severity, const String &message, Vector4f expected = Vector4f::kZero)
        {
            result._diagnostics.push_back({code, severity, message, element._path, {}, element._guid, element._pixel_rect, expected, true});
        }
    }

    WidgetLayoutObservation InspectWidgetLayout(Widget &widget, Vector2f pixel_size, u32 max_elements, bool has_owner_window_mapping)
    {
        WidgetLayoutObservation result;
        result._layout = widget.CompletedLayout();
        result._layout_size = widget.GetSize();
        result._pixel_size = pixel_size;
        result._scale = widget.GetViewportScale();
        result._offset = widget.GetViewportOffset();
        result._host_rect = widget.GetInputViewportRect();
        result._has_window_mapping = widget.InputWindow() != nullptr || has_owner_window_mapping;
        result._content_scale = widget.ContentScale();
        result._input_enabled = widget._is_receive_event;
        if (max_elements == 0u || max_elements > 1024u || !std::isfinite(pixel_size.x) || !std::isfinite(pixel_size.y) ||
            pixel_size.x <= 0.0f || pixel_size.y <= 0.0f)
        {
            result._reason = "invalid_argument";
            return result;
        }
        if (widget.Root() == nullptr)
        {
            result._reason = "not_ready";
            return result;
        }
        if (!result._layout._ready)
        {
            result._reason = "not_ready";
        }
        const Vector4f viewport{0.0f, 0.0f, pixel_size.x, pixel_size.y};
        const Vector4f widget_clip = widget.HasViewportTransform() ? ObservationIntersection(viewport,
            {result._offset.x, result._offset.y, result._layout_size.x * result._scale.x, result._layout_size.y * result._scale.y}) : viewport;
        std::set<const UIElement *> visited;
        std::map<Guid, String> identities;
        std::map<String, u32> names;
        struct Pending
        {
            UIElement *_element;
            String _path;
            Guid _parent;
            u32 _index;
            Vector4f _clip;
            bool _visible, _enabled, _intentional_clip;
        };
        Vector<Pending> pending{{widget.Root(), "0", Guid::EmptyGuid(), 0u, widget_clip,
                                 widget._visibility == EVisibility::kVisible, true, false}};
        while (!pending.empty())
        {
            if (result._elements.size() >= max_elements)
            {
                result._truncated = true;
                break;
            }
            Pending current = std::move(pending.back());
            pending.pop_back();
            UIElement *element = current._element;
            if (element == nullptr || !visited.insert(element).second)
            {
                result._reason = "invalid_hierarchy";
                return result;
            }
            UIElementObservation row;
            row._guid = element->GuidValue();
            row._parent = current._parent;
            row._child_index = current._index;
            row._name = element->Name();
            row._type = element->GetType()->FullName();
            row._path = current._path;
            row._visible = current._visible && element->IsVisible() && element->IsStateVisible() && element->_visibility == EVisibility::kVisible;
            row._enabled = current._enabled && element->IsInteractiveEnabled();
            row._hit_test_visible = element->IsHitTestVisible();
            row._focusable = row._visible && row._enabled && element->CanReceiveFocus();
            row._focused = UIManager::Get() != nullptr && UIManager::Get()->GetFocusedElement() == element;
            row._role = "group";
            if (auto *text = dynamic_cast<Text *>(element); text != nullptr)
            {
                row._role = "text";
                row._has_text = true;
                row._text = text->GetText();
                row._has_text_metrics = result._layout._ready && text->InspectTextMetrics(row._text_size);
            }
            else if (auto *button = dynamic_cast<Button *>(element); button != nullptr)
            {
                row._role = "button";
                row._has_text = true;
                row._text = button->GetText();
            }
            else if (auto *progress = dynamic_cast<ProgressBar *>(element); progress != nullptr)
            {
                row._role = "progressbar";
                row._has_value = true;
                row._value = progress->GetValue();
                row._value_units = "normalized";
            }
            else if (auto *slider = dynamic_cast<Slider *>(element); slider != nullptr)
            {
                row._role = "slider";
                row._has_value = true;
                row._value = slider->GetValue();
                row._value_min = slider->_range.x;
                row._value_max = slider->_range.y;
                row._value_units = "control_range";
            }
            else if (auto *checkbox = dynamic_cast<CheckBox *>(element); checkbox != nullptr)
            {
                row._role = "checkbox";
                row._has_checked = true;
                row._checked = checkbox->IsChecked();
            }
            else if (dynamic_cast<Image *>(element) != nullptr)
            {
                row._role = "image";
            }
            else if (dynamic_cast<ScrollView *>(element) != nullptr)
            {
                row._role = "scroll";
            }
            if (row._text.size() > 4096u)
            {
                size_t length = 4096u;
                while (length > 0u && (static_cast<unsigned char>(row._text[length]) & 0xC0u) == 0x80u)
                {
                    --length;
                }
                row._text.resize(length);
                row._text_truncated = true;
                result._truncated = true;
            }
            if (row._name.size() > 512u)
            {
                row._name.clear();
                result._truncated = true;
            }
            const auto identity = identities.emplace(row._guid, row._path);
            if (!row._guid.IsValid() || !identity.second)
            {
                ObservationDiagnostic(result, row, "UI_ELEMENT_GUID_INVALID", "error", "Element GUID is empty or duplicated");
            }
            if (!row._name.empty() && ++names[row._name] > 1u)
            {
                ObservationDiagnostic(result, row, "UI_AMBIGUOUS_NAME", "warning", "Resolve this element by GUID or index path");
            }
            row._geometry_available = result._layout._ready && row._visible && !element->IsLayoutDirty() && !element->IsTransformDirty();
            row._clip_known = true;
            row._pixel_clip = current._clip;
            row._intentional_clip = current._intentional_clip;
            if (row._geometry_available)
            {
                row._local_rect = element->GetLocalLayoutRect();
                row._world_transform = element->GetLayoutWorldMatrix();
                const Vector4f rect = row._local_rect;
                row._logical_quad = {{{rect.x, rect.y}, {rect.x + rect.z, rect.y},
                                      {rect.x + rect.z, rect.y + rect.w}, {rect.x, rect.y + rect.w}}};
                Array<Vector2f, 4u> pixel_quad, window_quad;
                for (u32 index = 0u; index < 4u; ++index)
                {
                    row._logical_quad[index] = Math::TransformCoord(row._world_transform, Vector3f(row._logical_quad[index], 1.0f)).xy;
                    const Vector2f local = row._logical_quad[index];
                    pixel_quad[index] = {local.x * result._scale.x + result._offset.x, local.y * result._scale.y + result._offset.y};
                    window_quad[index] = widget.LocalToWindowPosition(local);
                }
                row._logical_bounds = ObservationBounds(row._logical_quad);
                row._pixel_rect = ObservationBounds(pixel_quad);
                row._window_rect = ObservationBounds(window_quad);
                if (!ObservationFinite(row._pixel_rect) || row._pixel_rect.z < 0.0f || row._pixel_rect.w < 0.0f)
                {
                    ObservationDiagnostic(result, row, "UI_LAYOUT_NONFINITE", "error", "Actual transformed geometry is invalid");
                    row._geometry_available = false;
                }
                else
                {
                    const auto clipped = ObservationIntersection(row._pixel_rect, row._pixel_clip);
                    if (clipped.z + 0.5f < row._pixel_rect.z || clipped.w + 0.5f < row._pixel_rect.w)
                    {
                        ObservationDiagnostic(result, row, row._intentional_clip ? "UI_CONTENT_CLIPPED" : "UI_VIEWPORT_OVERFLOW",
                            row._intentional_clip ? "info" : "error", "Actual geometry extends beyond its native viewport/scissor", row._pixel_clip);
                    }
                    for (u32 sample = 0u; sample < 9u; ++sample)
                    {
                        const f32 u = sample == 0u ? 0.5f : ((sample - 1u) % 3u + 1u) * 0.25f;
                        const f32 v = sample == 0u ? 0.5f : ((sample - 1u) / 3u + 1u) * 0.25f;
                        const Vector2f point = row._logical_quad[0] + (row._logical_quad[1] - row._logical_quad[0]) * u +
                            (row._logical_quad[3] - row._logical_quad[0]) * v;
                        const Vector2f pixel{point.x * result._scale.x + result._offset.x, point.y * result._scale.y + result._offset.y};
                        if (!ObservationInside(pixel, row._pixel_clip))
                        {
                            continue;
                        }
                        const Vector2f window_point = widget.LocalToWindowPosition(point);
                        UIElement *hit = widget.HitTestWindow(window_point);
                        row._probe_known = true;
                        row._probe_window_point = window_point;
                        row._probe_hit = hit != nullptr ? hit->GuidValue() : Guid::EmptyGuid();
                        if (row._enabled && ObservationDescendant(hit, element))
                        {
                            row._probe_reachable = true;
                            break;
                        }
                    }
                    if (row._has_text_metrics)
                    {
                        const auto &padding = element->SlotPadding();
                        const Vector2f available{std::max(0.0f, rect.z - padding._l - padding._r),
                                                 std::max(0.0f, rect.w - padding._t - padding._b)};
                        if (row._text_size.x > available.x + 0.5f || row._text_size.y > available.y + 0.5f)
                        {
                            ObservationDiagnostic(result, row, "UI_TEXT_OVERFLOW", row._intentional_clip ? "info" : "warning",
                                "Native cached glyph layout exceeds available content; check wrapping or intentional clipping");
                        }
                    }
                }
            }
            if (row._role == "button" && row._visible && row._enabled && row._geometry_available)
            {
                if (!row._probe_reachable)
                {
                    ObservationDiagnostic(result, row, "UI_HIT_POINT_NOT_FOUND", "warning",
                        "No sampled native hit-test point reached this Button; full occlusion remains unknown");
                }
                if (!row._focusable)
                {
                    ObservationDiagnostic(result, row, "UI_FOCUS_UNREACHABLE", "warning", "This visible enabled Button cannot receive native focus");
                }
            }
            if (row._has_value && (!std::isfinite(row._value_min) || !std::isfinite(row._value_max) ||
                !(row._value_min < row._value_max) || !std::isfinite(row._value_max - row._value_min)))
            {
                row._has_value = false;
                ObservationDiagnostic(result, row, "UI_VALUE_RANGE_INVALID", "error", "Native control range is invalid or non-finite");
            }
            if (row._has_value && !std::isfinite(row._value))
            {
                row._has_value = false;
                ObservationDiagnostic(result, row, "UI_VALUE_NONFINITE", "error", "Native value is not finite");
            }
            Vector4f child_clip = current._clip;
            bool intentional_clip = current._intentional_clip;
            if (auto *scroll = dynamic_cast<ScrollView *>(element); scroll != nullptr && row._geometry_available)
            {
                Vector4f clip = scroll->InspectScrollClipRect();
                clip = {clip.x * result._scale.x + result._offset.x, clip.y * result._scale.y + result._offset.y,
                        clip.z * result._scale.x, clip.w * result._scale.y};
                child_clip = ObservationIntersection(child_clip, clip);
                intentional_clip = true;
            }
            const auto &children = element->GetChildren();
            for (size_t index = children.size(); index > 0u; --index)
            {
                if (pending.size() >= 16384u)
                {
                    result._truncated = true;
                    break;
                }
                pending.push_back({children[index - 1u].get(), current._path + "/" + std::to_string(index - 1u), row._guid,
                    static_cast<u32>(index - 1u), child_clip, row._visible, row._enabled, intentional_clip});
            }
            result._elements.push_back(std::move(row));
        }
        result._available = true;
        return result;
    }
}

namespace Ailu::UI
{
    Vector<UIObservationDiagnostic> InspectWidgetAssetDiagnostics(const WidgetAsset &asset)
    {
        Vector<UIObservationDiagnostic> result;
        Vector<WidgetValidationDiagnostic> structural;
        ValidateWidgetAsset(asset, {}, structural);
        for (const auto &diagnostic : structural)
        {
            result.push_back({diagnostic._code, "error", diagnostic._message, diagnostic._element_path});
        }
        std::set<const UIElement *> visited;
        std::map<String, u32> names;
        Vector<std::pair<const UIElement *, String>> pending{{asset.Root(), "0"}};
        auto texture = [&](const UIElement &element, const String &path, const String &guid_text)
        {
            if (guid_text.empty() || guid_text == Guid::EmptyGuid().ToString())
            {
                return;
            }
            const Guid guid(guid_text);
            const auto *resources = AssetSystem::TryGet();
            const auto reference = resources != nullptr && guid.IsValid() ? resources->Database().Find(guid) : std::nullopt;
            if (!reference || reference->_type != Render::Texture2D::StaticType())
            {
                result.push_back({"UI_TEXTURE_MISSING", "error", "Expected an existing Texture2D asset", path,
                                  "Resolve the texture through the asset database", element.GuidValue()});
            }
        };
        auto brush = [&](const UIElement &element, const String &path, const UIBrush &value)
        {
            if (value._type == EUIBrushType::kTexture || value._type == EUIBrushType::kNineSlice)
            {
                texture(element, path, value._texture_guid);
            }
        };
        while (!pending.empty() && visited.size() < 16384u)
        {
            auto [element, path] = std::move(pending.back());
            pending.pop_back();
            if (element == nullptr || !visited.insert(element).second)
            {
                continue;
            }
            if (!element->Name().empty() && ++names[element->Name()] > 1u)
            {
                result.push_back({"UI_AMBIGUOUS_NAME", "warning", "Repeated element name; use GUID or index path", path, {}, element->GuidValue()});
            }
            if (auto *image = dynamic_cast<const Image *>(element); image != nullptr)
            {
                texture(*element, path + "._texture_guid", image->_texture_guid);
            }
            if (auto *progress = dynamic_cast<const ProgressBar *>(element); progress != nullptr)
            {
                brush(*element, path + ".background", progress->BackgroundBrush());
                brush(*element, path + ".fill", progress->FillBrush());
            }
            const auto &children = element->GetChildren();
            for (size_t index = 0u; index < children.size() && pending.size() < 16384u; ++index)
            {
                pending.emplace_back(children[index].get(), path + "/" + std::to_string(index));
            }
        }
        if (!pending.empty())
        {
            result.push_back({"UI_INSPECTION_TRUNCATED", "warning", "Tree exceeds bounded asset diagnostic traversal", "0"});
        }
        return result;
    }

    GameUIPointerProbe GameUIService::ProbePointer(Vector2f window_point) const
    {
        GameUIPointerProbe result;
        result._window_point = window_point;
        if (!std::isfinite(window_point.x) || !std::isfinite(window_point.y) || !AcceptsWindowInput(_view._window))
        {
            return result;
        }
        result._known = true;
        Vector<u32> order;
        for (u32 index = 0u; index < _instances.size(); ++index)
        {
            if (_instances[index]._alive && _instances[index]._widget != nullptr)
            {
                order.push_back(index);
            }
        }
        std::sort(order.begin(), order.end(), [&](u32 first, u32 second) { return _instances[first]._sort_key < _instances[second]._sort_key; });
        for (auto iterator = order.rbegin(); iterator != order.rend(); ++iterator)
        {
            const Instance &instance = _instances[*iterator];
            Widget &widget = *instance._widget;
            if (widget._visibility != EVisibility::kVisible || !widget._is_receive_event || !widget.IsHover(window_point))
            {
                continue;
            }
            if (!widget.CompletedLayout()._ready)
            {
                result._known = false;
                return result;
            }
            UIElement *hit = widget.HitTestWindow(window_point);
            const bool interactive = IsElementInteractiveForGameUI(hit);
            const bool blocking = instance._input_mode == EGameUIInputMode::kBlocking;
            if (!interactive && !blocking)
            {
                continue;
            }
            result._hit = {MakeHandle(*iterator), hit != nullptr ? hit->GuidValue() : Guid::EmptyGuid()};
            result._interactive = interactive;
            result._blocked = blocking;
            return result;
        }
        return result;
    }

    GameUIObservation GameUIService::Inspect(const GameUIObservationRequest &request) const
    {
        GameUIObservation result;
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            result._reason = "wrong_thread";
            return result;
        }
        if (request._max_widgets == 0u || request._max_widgets > 128u || request._max_elements == 0u || request._max_elements > 1024u ||
            request._widget_handles.size() > 128u)
        {
            result._reason = "invalid_argument";
            return result;
        }
        Vector<GameUIHandle> handles;
        if (request._has_widget_whitelist)
        {
            std::set<std::pair<u32, u32>> unique;
            for (GameUIHandle handle : request._widget_handles)
            {
                const Instance *instance = Find(handle);
                if (instance == nullptr || !unique.emplace(handle._index, handle._generation).second)
                {
                    result._reason = "invalid_handle";
                    return result;
                }
                if ((request._persistent_only && instance->_ownership != EGameUIOwnership::kPersistent) ||
                    (request._scene != nullptr && (instance->_scene != request._scene || instance->_scene_instance_id != request._scene->ID())))
                {
                    result._reason = "wrong_scene";
                    return result;
                }
                handles.push_back(handle);
            }
        }
        else
        {
            for (u32 index = 0u; index < _instances.size(); ++index)
            {
                const Instance &instance = _instances[index];
                if (instance._alive && (!request._persistent_only || instance._ownership == EGameUIOwnership::kPersistent) && (request._scene == nullptr ||
                    (instance._scene == request._scene && instance._scene_instance_id == request._scene->ID())))
                {
                    handles.push_back(MakeHandle(index));
                }
            }
        }
        result._available = true;
        u32 element_budget = 1024u;
        for (GameUIHandle handle : handles)
        {
            if (result._widgets.size() >= request._max_widgets || element_budget == 0u)
            {
                result._truncated = true;
                break;
            }
            const Instance &instance = *Find(handle);
            GameUIWidgetObservation widget;
            widget._handle = handle;
            widget._asset_guid = instance._asset_guid;
            widget._name = instance._asset != nullptr ? instance._asset->Name() : String{};
            widget._origin_asset_revision = instance._origin_asset_revision;
            widget._origin_snapshot_revision = instance._origin_snapshot_revision;
            widget._has_origin_revision = instance._has_origin_revision;
            widget._visible = instance._widget->_visibility == EVisibility::kVisible;
            widget._ownership = instance._ownership;
            widget._layer = instance._layer;
            widget._blocking = instance._input_mode == EGameUIInputMode::kBlocking;
            widget._design_size = instance._design_size;
            widget._scaler = instance._has_custom_scaler ? instance._custom_scaler : _view._scaler;
            // Editor game widgets deliberately have no InputWindow: UILayer routes through the actual GameView host.
            const bool owner_window_mapping = _view._window != nullptr && _view._is_viewport_active &&
                _view._editor_host_widget != nullptr && _view._editor_host_rect.z > 0.0f && _view._editor_host_rect.w > 0.0f;
            widget._tree = InspectWidgetLayout(*instance._widget, _view._size, std::min(element_budget, request._max_elements), owner_window_mapping);
            widget._tree._input_enabled = widget._tree._input_enabled && AcceptsKeyboardInput(_view._window);
            element_budget -= static_cast<u32>(widget._tree._elements.size());
            if (!widget._tree._available)
            {
                result._available = false;
                result._reason = widget._tree._reason;
            }
            else
            {
                for (UIElementObservation &element : widget._tree._elements)
                {
                    if (!element._probe_known)
                    {
                        continue;
                    }
                    const auto probe = ProbePointer(element._probe_window_point);
                    UIElement *hit = probe._hit._widget.IsValid() ? FindElement(probe._hit._widget, probe._hit._element) : nullptr;
                    UIElement *target = FindElement(handle, element._guid);
                    element._probe_known = probe._known;
                    element._probe_hit = probe._hit._element;
                    element._probe_reachable = probe._known && element._enabled && probe._hit._widget == handle &&
                        ObservationDescendant(hit, target);
                }
            }
            result._truncated = result._truncated || widget._tree._truncated;
            result._widgets.push_back(std::move(widget));
        }
        return result;
    }

    GameUIInteractionReceipt GameUIService::Interact(const GameUIInteractionRequest &request)
    {
        GameUIInteractionReceipt result;
        result._target = request._target;
        const auto observation = _observation_channel;
        result._receipt_id = observation->_next_receipt_id++;
        struct ReceiptScope
        {
            Ref<ObservationChannel> _channel;
            u64 _previous;
            ~ReceiptScope() { _channel->_active_receipt_id = _previous; }
        } receipt_scope{observation, observation->_active_receipt_id};
        observation->_active_receipt_id = result._receipt_id;
        const auto clicked = MakeRef<bool>(false);
        auto event_view = GetObservationEventView();
        const auto event_token = event_view.Subscribe([clicked, receipt = result._receipt_id](const GameUIObservationEvent &event)
        {
            if (event._receipt_id == receipt && event._type == "click")
            {
                *clicked = true;
            }
        });
        struct EventScope
        {
            Delegate<const GameUIObservationEvent &>::EventView _view;
            Delegate<const GameUIObservationEvent &>::Handle _token;
            ~EventScope() { _view.Unsubscribe(_token); }
        } event_scope{event_view, event_token};
        result._route = "semantic_game_ui_input_route";
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            result._reason = "wrong_thread";
            return result;
        }
        const Instance *instance = Find(request._target._widget);
        if (instance == nullptr || instance->_widget == nullptr)
        {
            result._reason = "invalid_handle";
            return result;
        }
        const Ref<Widget> guard = instance->_widget;
        const auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (instance->_ownership == EGameUIOwnership::kScene && (active_scene == nullptr || instance->_scene != active_scene ||
            instance->_scene_instance_id != active_scene->ID()))
        {
            result._reason = "wrong_scene";
            return result;
        }
        const auto stamp = guard->CompletedLayout();
        result._layout_revision = stamp._revision;
        result._frame_index = stamp._frame_index;
        if (!stamp._ready || request._expected_layout_revision == 0u || request._expected_layout_revision != stamp._revision)
        {
            result._reason = stamp._ready ? "layout_revision_conflict" : "not_ready";
            return result;
        }
        if (guard->_visibility != EVisibility::kVisible || !guard->_is_receive_event || !AcceptsKeyboardInput(_view._window))
        {
            result._reason = "input_not_ready";
            return result;
        }
        UIElement *target = FindElement(request._target._widget, request._target._element);
        if ((request._action == "pointer_click" || request._action == "focus") && (target == nullptr || !ObservationEnabled(target)))
        {
            result._reason = target == nullptr ? "element_not_found" : "disabled_or_hidden";
            return result;
        }
        WidgetLayoutObservation layout;
        if (request._action == "pointer_click" || request._action == "focus")
        {
            layout = InspectWidgetLayout(*guard, _view._size, 1024u);
            if (layout._truncated || std::count_if(layout._elements.begin(), layout._elements.end(), [&](const UIElementObservation &row)
                { return row._guid == request._target._element; }) != 1)
            {
                result._reason = layout._truncated ? "truncated" : "ambiguous_element";
                return result;
            }
        }
        if (request._action == "pointer_click")
        {
            const auto element = std::find_if(layout._elements.begin(), layout._elements.end(), [&](const UIElementObservation &row)
                { return row._guid == request._target._element; });
            if (element == layout._elements.end() || !element->_geometry_available)
            {
                result._reason = layout._truncated ? "truncated" : "not_ready";
                return result;
            }
            bool found = false, probe_unknown = false;
            for (u32 sample = 0u; sample < 9u; ++sample)
            {
                const f32 u = (sample % 3u + 1u) * 0.25f, v = (sample / 3u + 1u) * 0.25f;
                const auto &quad = element->_logical_quad;
                const Vector2f point = quad[0] + (quad[1] - quad[0]) * u + (quad[3] - quad[0]) * v;
                const Vector2f pixel{point.x * layout._scale.x + layout._offset.x, point.y * layout._scale.y + layout._offset.y};
                if (!ObservationInside(pixel, element->_pixel_clip))
                {
                    continue;
                }
                const auto probe = ProbePointer(guard->LocalToWindowPosition(point));
                probe_unknown = probe_unknown || !probe._known;
                result._hit = probe._hit;
                result._window_point = probe._window_point;
                UIElement *hit = probe._hit._widget.IsValid() ? FindElement(probe._hit._widget, probe._hit._element) : nullptr;
                if (probe._known && probe._interactive && probe._hit._widget == request._target._widget && ObservationDescendant(hit, target))
                {
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                result._reason = probe_unknown ? "not_ready" : "hit_test_unreachable";
                return result;
            }
            const u64 active_scene_id = active_scene != nullptr ? active_scene->ID() : 0u;
            const auto ownership = instance->_ownership;
            const auto *owner_scene = instance->_scene;
            const u64 owner_scene_id = instance->_scene_instance_id;
            UIElement *expected_capture = FindElement(result._hit._widget, result._hit._element);
            Window *input_window = _view._window;
            const bool from_editor_host = _view._editor_host_widget != nullptr;
            // Semantic pointer_click must always emit a single click regardless of wall-clock interval between steps.
            guard->ResetClickState();
            UIEvent down{};
            down._type = UIEvent::EType::kMouseDown;
            down._mouse_position = result._window_point;
            down._key_code = EKey::kLBUTTON;
            result._consumed = HandleMouseEvent(down, input_window, from_editor_host, nullptr);
            // Revalidate values after callbacks: the old slot can still be alive until the next scene synchronization Tick.
            const Instance *current = Find(request._target._widget);
            const auto *current_scene = SceneManagement::SceneMgr::Get().ActiveScene();
            auto *manager = UIManager::Get();
            UIElement *capture = manager != nullptr ? manager->_capture_target : nullptr;
            const bool scene_matches = current_scene == active_scene && (current_scene == nullptr || current_scene->ID() == active_scene_id);
            const bool target_matches = current != nullptr && current->_widget == guard && current->_ownership == ownership &&
                current->_scene == owner_scene && current->_scene_instance_id == owner_scene_id &&
                FindElement(request._target._widget, request._target._element) == target;
            const bool capture_matches = capture != nullptr && capture == expected_capture && IsElementInWidgetTree(capture, guard.get());
            if (!scene_matches || !target_matches || !capture_matches || _view._window != input_window)
            {
                // Do not clear capture established for a different target/Scene by the callback.
                if (manager != nullptr && capture_matches)
                {
                    capture->SetPressed(false);
                    manager->ClearMouseCapture();
                }
                result._reason = !scene_matches ? "wrong_scene" : !target_matches ? "invalid_handle" : "mouse_capture_changed";
                result._blocking = IsGameplayInputBlocked();
                return result;
            }
            UIEvent up{};
            up._type = UIEvent::EType::kMouseUp;
            up._mouse_position = result._window_point;
            up._key_code = EKey::kLBUTTON;
            result._consumed = HandleMouseEvent(up, input_window, from_editor_host, capture) || result._consumed;
            result._applied = result._consumed;
        }
        else if (request._action == "focus")
        {
            result._route = "semantic_focus_api";
            result._applied = FocusElement(request._target._widget, request._target._element);
        }
        else if (FindActiveNavigationInstanceIndex() != request._target._widget._index)
        {
            result._reason = "inactive_focus_scope";
            return result;
        }
        else if (request._action == "navigate")
        {
            result._route = "semantic_navigation_api";
            result._applied = Navigate(request._direction);
        }
        else if (request._action == "submit")
        {
            result._route = "semantic_submit_route";
            result._applied = SubmitFocused();
        }
        else if (request._action == "cancel")
        {
            result._route = "semantic_cancel_route";
            result._applied = CancelActive();
        }
        else
        {
            result._reason = "unsupported";
        }
        result._clicked = *clicked;
        result._blocking = IsGameplayInputBlocked();
        if (UIElement *focus = GetFocusedGameElement(); focus != nullptr)
        {
            for (u32 index = 0u; index < _instances.size(); ++index)
            {
                if (_instances[index]._alive && IsElementInWidgetTree(focus, _instances[index]._widget.get()))
                {
                    result._focus = {MakeHandle(index), focus->GuidValue()};
                    break;
                }
            }
        }
        return result;
    }
}
