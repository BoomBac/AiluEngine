#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Window.h"
#include "Framework/Events/KeyEvent.h"
#include "Objects/JsonArchive.h"
#include "Framework/Events/MouseEvent.h"
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/UILayer.h"
#include "UI/Widget.h"
#include "UI/Style/UITheme.h"
#include <Windows.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::UI;

namespace
{
    u32 s_checks = 0u;
    void Require(bool value, const char *message)
    {
        if (!value)
            throw std::runtime_error(message);
        ++s_checks;
        std::cout << "PASS " << message << '\n';
    }

    struct CursorRestore
    {
        POINT _position{};
        CursorRestore() { Require(GetCursorPos(&_position) != FALSE, "retain native cursor position"); }
        ~CursorRestore() { SetCursorPos(_position.x, _position.y); }
    };

    void PositionCursor(Window &window, Vector2f position)
    {
        POINT point{static_cast<LONG>(std::lround(position.x)), static_cast<LONG>(std::lround(position.y))};
        Require(ClientToScreen(static_cast<HWND>(window.GetNativeWindowPtr()), &point) != FALSE && SetCursorPos(point.x, point.y) != FALSE,
                "position native cursor for actual button event coordinates");
        const auto actual = Input::GetMousePosAccurate(&window);
        Require(std::abs(actual.x - position.x) < 1.1f && std::abs(actual.y - position.y) < 1.1f, "platform input reads matching host coordinates");
    }

    bool Move(UILayer &layer, Window &window, Vector2f position)
    {
        PositionCursor(window, position);
        InputRouteState::Get().BeginFrame();
        MouseMovedEvent event(position.x, position.y);
        event._window = &window;
        layer.OnEvent(event);
        return event.Handled();
    }

    bool Press(UILayer &layer, Window &window)
    {
        InputRouteState::Get().BeginFrame();
        MouseButtonPressedEvent event(EKey::kLBUTTON);
        event._window = &window;
        layer.OnEvent(event);
        return event.Handled();
    }

    bool Release(UILayer &layer, Window &window)
    {
        InputRouteState::Get().BeginFrame();
        MouseButtonReleasedEvent event(EKey::kLBUTTON);
        event._window = &window;
        layer.OnEvent(event);
        return event.Handled();
    }

    struct PopupTarget
    {
        Ref<Border> _content;
        Button *_button = nullptr;
        Widget *_widget = nullptr;
        Vector2f _point;
    };

    PopupTarget Open(UIManager &manager, Window &window, f32 x, u32 &clicks, u64 group = 0u, bool modal = false, bool animated = false)
    {
        PopupTarget target;
        target._content = MakeRef<Border>();
        target._content->GetSlot()->Size({160.0f, 80.0f});
        target._button = target._content->AddChild<Button>("Terrain creation");
        target._button->OnMouseClick() += [&clicks](UIEvent &) { ++clicks; };
        UIPopupTransition transition;
        transition._exit_duration = animated ? 0.1f : 0.0f;
        manager.ShowPopupAt(x, 20.0f, target._content, nullptr, &window, modal, false, group, transition);
        target._widget = manager.GetPopupWidget();
        Require(target._widget != nullptr && target._widget->InputWindow() == &window, "real popup is registered on its native host");
        target._widget->Update(0.0f);
        const auto rect = target._button->GetArrangeRect();
        target._point = {rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
        Require(rect.z > 1.0f && rect.w > 1.0f && target._widget->IsHover(target._point), "popup button has a genuine arranged hit rectangle");
        return target;
    }

    Ref<Widget> Background(UIManager &manager, Window &window, u32 &clicks, u32 &presses, Button *&button)
    {
        auto widget = MakeRef<Widget>();
        widget->SetParent(&window);
        widget->SetSize({800.0f, 400.0f});
        auto root = MakeRef<Canvas>();
        button = root->AddChild<Button>("Underlying Dock content");
        button->GetSlotAs<CanvasSlot>().Size({800.0f, 400.0f});
        button->OnMouseClick() += [&clicks](UIEvent &) { ++clicks; };
        button->OnMouseDown() += [&presses](UIEvent &) { ++presses; };
        widget->AddToWidget(root);
        manager.RegisterWidget(widget);
        widget->Update(0.0f);
        return widget;
    }

    void CheckRouting(const Path &repo)
    {
        CursorRestore cursor_restore;
        auto *manager = UIManager::Get();
        Require(manager != nullptr && manager->GetPopupWidget() == nullptr, "actual Application owns a clean UIManager");
        auto first = WindowFactory::Create("Terrain popup route host A", 800u, 400u, kWindow_Hidden);
        auto second = WindowFactory::Create("Terrain popup route host B", 800u, 400u, kWindow_Hidden);
        Require(first && second, "two real hidden native windows");
        first->SetPosition(80, 80);
        second->SetPosition(80, 80);
        u32 background_clicks = 0u, other_clicks = 0u, popup_clicks = 0u;
        u32 background_presses = 0u, other_presses = 0u;
        Button *background_button = nullptr, *other_button = nullptr;
        auto background = Background(*manager, *first, background_clicks, background_presses, background_button);
        auto other = Background(*manager, *second, other_clicks, other_presses, other_button);
        const auto zone = manager->RegisterInteractionZone({0.0f, 0.0f, 380.0f, 120.0f}, background.get());
        const auto other_zone = manager->RegisterInteractionZone({0.0f, 0.0f, 380.0f, 120.0f}, other.get());
        bool other_zone_live = true;
        const auto cleanup = [&]
        {
            manager->ClosePopups();
            manager->UnRegisterInteractionZone(zone);
            if (other_zone_live)
                manager->UnRegisterInteractionZone(other_zone);
            manager->UnRegisterWidget(other.get());
            manager->UnRegisterWidget(background.get());
            manager->Update(0.0f);
        };
        try
        {
            UILayer layer;
            Require(!InputRouteState::Get().IsMouseCaptured(), "no unrelated input layer owns mouse capture");
            Move(layer, *first, {500.0f, 250.0f});
            Press(layer, *first);
            Release(layer, *first);
            Require(background_clicks == 1u, "normal background widget receives real UILayer mouse sequence outside zones");
            background_clicks = background_presses = 0u;
            Move(layer, *first, {100.0f, 60.0f});
            const bool zone_press_handled = Press(layer, *first);
            const bool zone_release_handled = Release(layer, *first);
            // Legacy Widget::OnEvent(kMouseExit) re-hit-tests this same inside coordinate; its old hover flag is not a routing receipt.
            std::cout << "ordinary-zone hover=" << background_button->IsHovered() << " press_handled=" << zone_press_handled
                      << " release_handled=" << zone_release_handled << " background_presses=" << background_presses
                      << " background_clicks=" << background_clicks << " capture=" << (manager->_capture_target != nullptr) << '\n';
            Require(!zone_press_handled && !zone_release_handled && background_presses == 0u && background_clicks == 0u &&
                        !background_button->IsPressed() && manager->_capture_target == nullptr,
                    "ordinary Dock zone receives no underlying press, capture or click without a popup");

            auto popup = Open(*manager, *first, 20.0f, popup_clicks);
            Move(layer, *first, popup._point);
            Require(popup._button->IsHovered() && background_presses == 0u, "popup above Dock zone receives native route hover without background dispatch");
            Press(layer, *first);
            Require(popup._button->IsPressed() && manager->_capture_target == popup._button, "overlapping popup receives actual press and capture");
            Release(layer, *first);
            Require(!popup._button->IsPressed() && manager->_capture_target == nullptr && popup_clicks == 1u &&
                        background_clicks == 0u && background_presses == 0u,
                    "overlapping popup receives release and click without underlying activation");
            Move(layer, *first, popup._point);
            Press(layer, *first);
            Move(layer, *first, {300.0f, 60.0f});
            Release(layer, *first);
            Require(!popup._button->IsPressed() && manager->_capture_target == nullptr && popup_clicks == 1u &&
                        background_clicks == 0u && background_presses == 0u,
                    "capture release outside popup into Dock zone cancels click and clears press");
            manager->ClosePopups(first.get());

            const auto group = manager->CreatePopupGroup();
            auto parent_popup = Open(*manager, *first, 20.0f, popup_clicks, group);
            auto submenu = Open(*manager, *first, 200.0f, popup_clicks, group);
            Move(layer, *first, parent_popup._point);
            Press(layer, *first);
            Release(layer, *first);
            Require(popup_clicks == 2u && manager->PopupCount() == 2u, "non-top popup group member beats overlapping Dock zone without closing its submenu");
            Move(layer, *second, parent_popup._point);
            const bool other_zone_press = Press(layer, *second);
            const bool other_zone_release = Release(layer, *second);
            Require(!other_zone_press && !other_zone_release && other_presses == 0u && other_clicks == 0u && manager->_capture_target == nullptr,
                    "nonmodal popup on another window cannot override this window's Dock zone");
            manager->UnRegisterInteractionZone(other_zone);
            other_zone_live = false;
            Move(layer, *second, {500.0f, 250.0f});
            Press(layer, *second);
            Release(layer, *second);
            Require(other_clicks == 1u && popup_clicks == 2u, "other native window retains its own ordinary widget routing");
            manager->ClosePopups(first.get());

            auto closing = Open(*manager, *first, 20.0f, popup_clicks, 0u, false, true);
            manager->HidePopup();
            Require(manager->GetPopupWidget() == closing._widget && !closing._widget->_is_receive_event,
                    "animated exit retains drawable popup while retiring input");
            Move(layer, *first, closing._point);
            Require(!Press(layer, *first) && !Release(layer, *first) && background_clicks == 0u && popup_clicks == 2u,
                    "closing popup no longer overrides underlying exclusive zone");
            manager->Animations().Tick(1.0f);
            manager->Update(0.0f);
            Require(manager->GetPopupWidget() == nullptr, "animated popup fully retires");
            Move(layer, *first, {100.0f, 60.0f});
            Require(!Press(layer, *first) && !Release(layer, *first) && background_clicks == 0u,
                    "Dock zone remains exclusive after popup closes");

            u32 foreground_clicks = 0u;
            auto foreground = MakeRef<Widget>();
            foreground->SetParent(first.get());
            foreground->SetPosition({20.0f, 20.0f});
            foreground->SetSize({160.0f, 80.0f});
            auto foreground_root = MakeRef<Border>();
            foreground_root->GetSlot()->Size({160.0f, 80.0f});
            auto *foreground_button = foreground_root->AddChild<Button>("Terrain floating close");
            foreground_button->OnMouseClick() += [&foreground_clicks](UIEvent &) { ++foreground_clicks; };
            foreground->AddToWidget(foreground_root);
            manager->RegisterWidget(foreground);
            foreground->Update(0.0f);
            const auto foreground_rect = foreground_button->GetArrangeRect();
            const Vector2f foreground_point{foreground_rect.x + foreground_rect.z * 0.5f, foreground_rect.y + foreground_rect.w * 0.5f};
            std::cout << "foreground rect=" << foreground_rect.ToString() << " widget_hover=" << foreground->IsHover(foreground_point) << '\n';
            Require(foreground_rect.z > 1.0f && foreground_rect.w > 1.0f && foreground->IsHover(foreground_point) &&
                        UIElement::IsPointInside(foreground_point, {0.0f, 0.0f, 380.0f, 120.0f}),
                    "ordinary floating button genuinely overlaps underlying Dock interaction zone");
            Move(layer, *first, foreground_point);
            const bool foreground_press = Press(layer, *first);
            std::cout << "foreground press=" << foreground_press << " pressed=" << foreground_button->IsPressed()
                      << " capture=" << (manager->_capture_target == foreground_button) << " background=" << background_presses << '\n';
            // Existing Button mouse-down captures without setting UIEvent handled; capture and actual dispatch are the contract here.
            Require(foreground_button->IsPressed() && manager->_capture_target == foreground_button && background_presses == 0u,
                    "foreground non-popup Widget receives press and capture above another Widget's Dock zone");
            Require(Release(layer, *first) && foreground_clicks == 1u && background_presses == 0u && background_clicks == 0u,
                    "foreground floating button receives click without underlying activation");
            Move(layer, *first, foreground_point);
            Press(layer, *first);
            Move(layer, *first, {300.0f, 60.0f});
            Release(layer, *first);
            Require(foreground_clicks == 1u && !foreground_button->IsPressed() && manager->_capture_target == nullptr,
                    "foreground capture outside into Dock zone cancels and releases normally");
            const auto own_zone = manager->RegisterInteractionZone({20.0f, 20.0f, 160.0f, 80.0f}, foreground.get());
            Move(layer, *first, foreground_point);
            Require(!Press(layer, *first) && !Release(layer, *first) && foreground_clicks == 1u,
                    "foreground Widget's own zone remains exclusive");
            manager->UnRegisterInteractionZone(own_zone);
            const auto global_zone = manager->RegisterInteractionZone({20.0f, 20.0f, 160.0f, 80.0f});
            Move(layer, *first, foreground_point);
            Require(!Press(layer, *first) && !Release(layer, *first) && foreground_clicks == 1u,
                    "ownerless explicit zone remains exclusive above ordinary Widgets");
            manager->UnRegisterInteractionZone(global_zone);
            foreground->_is_receive_event = false;
            Move(layer, *first, foreground_point);
            Require(!Press(layer, *first) && !Release(layer, *first) && foreground_clicks == 1u,
                    "retired foreground Widget cannot bypass underlying Dock zone");
            foreground->_is_receive_event = true;
            foreground->_visibility = EVisibility::kHide;
            Move(layer, *first, foreground_point);
            Require(!Press(layer, *first) && !Release(layer, *first) && foreground_clicks == 1u,
                    "hidden foreground Widget cannot bypass underlying Dock zone");
            manager->UnRegisterWidget(foreground.get());
            foreground.reset();

            auto modal = Open(*manager, *first, 20.0f, popup_clicks, 0u, true);
            Move(layer, *first, modal._point);
            Press(layer, *first);
            Release(layer, *first);
            Require(popup_clicks == 3u && background_clicks == 0u, "same-window modal button also routes above Dock zones");
            Move(layer, *first, {300.0f, 60.0f});
            Require(Press(layer, *first) && Release(layer, *first) && background_clicks == 0u,
                    "same-window modal preserves outside input blocking over ordinary zones");
            {
                UITheme dark = UITheme::DefaultDark();
                UITheme light = UITheme::DefaultLight();
                JsonArchive dark_input, light_input;
                std::ifstream dark_file(repo / "Editor/Res/UI/UITheme_Dark.json"), light_file(repo / "Editor/Res/UI/UITheme_Light.json");
                const String dark_json{std::istreambuf_iterator<char>(dark_file), {}}, light_json{std::istreambuf_iterator<char>(light_file), {}};
                Require(dark_file.is_open() && light_file.is_open() && dark_input.LoadFromString(dark_json) && light_input.LoadFromString(light_json),
                        "read actual repository Light and Dark semantic themes through existing serialization");
                dark_input >> dark;
                light_input >> light;
                Require(dark.FindBorderStyle("Popup") && light.FindBorderStyle("Popup"), "both loaded themes declare actual semantic Popup surfaces");
                struct ThemeRestore
                {
                    UIManager &_manager;
                    UITheme *_theme;
                    ~ThemeRestore() { _manager.SetTheme(_theme); }
                } restore{*manager, manager->GetTheme()};
                const auto rect = modal._content->GetArrangeRect();
                for (auto *theme : {&dark, &light, &dark})
                {
                    manager->SetTheme(theme);
                    const auto expected = theme->FindBorderStyle("Popup")->_visual._background._tint;
                    const auto &surface = modal._content->GetStyleOverride()._background;
                    const auto now = modal._content->GetArrangeRect();
                    Require(surface._type == EUIBrushType::kColor && surface._tint.a == 1.0f &&
                                std::abs(surface._tint.r - expected.r) < 0.000001f && std::abs(surface._tint.g - expected.g) < 0.000001f &&
                                std::abs(surface._tint.b - expected.b) < 0.000001f,
                            "same live modal refreshes opaque surface from current theme across Dark-Light-Dark");
                    Require(manager->GetModalPopupWidget() == modal._widget && now.x == rect.x && now.y == rect.y && now.z == rect.z && now.w == rect.w,
                            "theme round trip does not recreate, close or move the active modal");
                }
            }
            manager->SetFocus(nullptr);
            InputRouteState::Get().BeginFrame();
            KeyPressedEvent delete_press(EKey::kDELETE, 0);
            delete_press._window = first.get();
            layer.OnEvent(delete_press);
            Require(delete_press.Handled() && InputRouteState::Get().IsConsumed(InputChannel::kKeyboard),
                    "modal consumes unhandled Delete before Editor scene commands without a focused input");
            InputRouteState::Get().BeginFrame();
            KeyReleasedEvent delete_release(EKey::kDELETE);
            delete_release._window = first.get();
            layer.OnEvent(delete_release);
            Require(delete_release.Handled() && InputRouteState::Get().IsConsumed(InputChannel::kKeyboard),
                    "modal consumes matching unhandled key release");
            cleanup();
            InputRouteState::Get().BeginFrame();
            KeyPressedEvent ordinary_delete(EKey::kDELETE, 0);
            ordinary_delete._window = first.get();
            layer.OnEvent(ordinary_delete);
            Require(!ordinary_delete.Handled() && !InputRouteState::Get().IsConsumed(InputChannel::kKeyboard),
                    "closing modal restores unhandled keys to ordinary Editor command routing");
        }
        catch (...)
        {
            cleanup();
            throw;
        }
    }
}

int main(int argc, char **argv)
{
    if (argc != 4)
    {
        std::cerr << "usage: TerrainPopupRoutingSmoke <fresh-F-output> <fixture-project> <repo-root>\n";
        return 2;
    }
    namespace fs = std::filesystem;
    const auto output = fs::absolute(argv[1]).lexically_normal();
    if (!output.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(output))
        return 2;
    const auto project = fs::absolute(argv[2]).lexically_normal();
    const auto repo = fs::absolute(argv[3]).lexically_normal();
    fs::create_directories(output);
    fs::current_path(output);
    std::cout << std::unitbuf;
    LogMgr::Init();
    Application app;
    bool initialized = false;
    String failure;
    try
    {
        const auto config_path = output / "EngineConfig.json";
        std::ofstream(config_path) << R"json({"isMultiThreadRender":true,"enable_graphics_job":true,"_enable_async_pso_compilation":true})json";
        Application::SetEngineConfigPath(config_path.wstring());
        Application::SetAppCachePath((output / "Cache").wstring());
        ApplicationInitContext context;
        context._project_file_path = project.wstring();
        context._runtime_engine_root = (repo / "Engine/Res").wstring();
        context._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        context._batch = true;
        context._enable_audio = false;
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = 800u;
        desc._window_height = desc._gameview_height = 400u;
        Require(app.Initialize(desc, context) == 0, "real Application initializes production UI without visible Editor or full animation suite");
        initialized = true;
        CheckRouting(repo);
    }
    catch (const std::exception &error)
    {
        failure = error.what();
    }
    if (initialized)
        app.Finalize();
    std::ofstream(output / "result.json") << "{\"success\":" << (failure.empty() ? "true" : "false") << ",\"checks\":" << s_checks << "}\n";
    if (!failure.empty())
    {
        std::cerr << "TerrainPopupRoutingSmoke FAIL: " << failure << '\n';
        return 1;
    }
    std::cout << "TerrainPopupRoutingSmoke PASS " << s_checks << " checks\n";
    return 0;
}
