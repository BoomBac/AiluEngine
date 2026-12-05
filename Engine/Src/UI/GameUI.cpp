#include "UI/GameUI.h"

#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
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
            return point.x >= rect.x && point.x <= rect.x + rect.z &&
                   point.y >= rect.y && point.y <= rect.y + rect.w;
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

    GameUIService::GameUIService()
    {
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
        auto asset = ResourceMgr::Get().LoadSnapshot<WidgetAsset>(asset_path);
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
        if (auto *resources = ResourceMgr::TryGet(); resources != nullptr)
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
                                              bool is_active, bool is_focused)
    {
        const bool changed = _view._editor_host_widget != host_widget ||
                             !RectNearbyEqual(_view._editor_host_rect, content_rect) ||
                             _view._is_viewport_active != is_active ||
                             _view._is_viewport_focused != is_focused ||
                             (window != nullptr && _view._window != window);
        if (window != nullptr)
            _view._window = window;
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
        _view._editor_host_widget = nullptr;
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
            instance->_cancel_delegate = std::make_shared<Delegate<>>();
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

    bool GameUIService::HandleMouseEvent(UIEvent &ue, Window *window, bool from_editor_host, UIElement *capture_target)
    {
        if (!AcceptsWindowInput(window))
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

        if (from_editor_host && !IsPointInRect(ue._mouse_position, _view._editor_host_rect))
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
        const auto texture = ResourceMgr::Get().LoadSnapshot<Render::Texture2D>(texture_asset_path);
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

    const GameUIService::ClickBinding *GameUIService::FindClickBinding(const Instance &instance,
                                                                       const Guid &element_guid) const
    {
        const auto it = std::find_if(instance._click_bindings.begin(), instance._click_bindings.end(),
                                     [&element_guid](const ClickBinding &binding)
                                     { return binding._guid == element_guid; });
        return it != instance._click_bindings.end() ? &*it : nullptr;
    }

    void GameUIService::BindButtonChannels(Instance &instance)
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
        visit(instance._widget->Root());
        for (Button *button: buttons)
        {
            const Guid element_guid = button->GuidValue();
            if (element_guid.IsEmpty())
                continue;
            auto delegate = std::make_shared<Delegate<>>();
            std::weak_ptr<Delegate<>> weak_delegate = delegate;
            const Delegate<>::Handle handle = button->OnMouseClick().Subscribe([weak_delegate](UIEvent &)
            {
                if (const auto click_delegate = weak_delegate.lock(); click_delegate != nullptr)
                    click_delegate->Invoke();
            });
            instance._click_bindings.push_back(ClickBinding{button, element_guid, std::move(delegate), handle});
        }
    }

    void GameUIService::ReleaseButtonChannels(Instance &instance)
    {
        for (const ClickBinding &binding: instance._click_bindings)
        {
            if (binding._button != nullptr)
                binding._button->OnMouseClick().Unsubscribe(binding._handle);
        }
        instance._click_bindings.clear();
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
        if (auto *resources = ResourceMgr::TryGet(); resources != nullptr)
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
        const auto asset = ResourceMgr::Get().Database().Find(guid);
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
            if (auto *resources = ResourceMgr::TryGet(); resources != nullptr)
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
        instance._asset_pin = ResourceMgr::Get().PinAsset(asset_guid);
        instance._scene = scene;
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
        DeactivateScopeFocus(index);
        if (instance._widget != nullptr)
        {
            ReleaseButtonChannels(instance);
            if (auto *manager = UIManager::Get())
                manager->UnRegisterWidget(instance._widget.get());
        }
        if (_auto_hud.IsValid() && _auto_hud._index == index)
            _auto_hud = {};
        instance._widget.reset();
        instance._asset.reset();
        instance._asset_pin.Reset();
        instance._asset_guid = Guid::EmptyGuid();
        instance._scene = nullptr;
        instance._focused_element_guid = Guid::EmptyGuid();
        instance._cancel_delegate.reset();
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
            _auto_scene = active_scene;
            _auto_hud = {};
            if (active_scene != nullptr && !active_scene->GameUIAssetGuid().IsEmpty())
            {
                auto asset = ResourceMgr::Get().LoadSnapshot<WidgetAsset>(active_scene->GameUIAssetGuid());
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
        Window *window = Application::Instance() != nullptr ? Application::Instance()->GetWindowPtr() : nullptr;
        const bool is_player = pipeline->IsPresentingToWindow();
        const GameUIViewportTransform view_transform =
            ComputeViewportTransform(size, _view._design_size, _view._scaler);
        const bool unchanged = _view._output == output && NearbyEqual(_view._size, size) &&
                               _view._window == window &&
                               NearbyEqual(_view._layout_size, view_transform._layout_size) &&
                               NearbyEqual(_view._viewport_scale, view_transform._scale) &&
                               NearbyEqual(_view._viewport_offset, view_transform._offset);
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
