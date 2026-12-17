#include "Assets/WidgetAsset.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Events/KeyEvent.h"
#include "Framework/Events/MouseEvent.h"
#include "Framework/Events/WindowEvent.h"
#include "Input/Devices/GamepadDevice.h"
#include "Input/InputAction.h"
#include "Input/InputActionAsset.h"
#include "Input/InputActionMap.h"
#include "Input/InputBinding.h"
#include "Input/InputComposite.h"
#include "Input/InputContext.h"
#include "Input/InputSystem.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Features/RenderFeature.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Features/RenderFeature.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/GameUI.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/UISlot.h"
#include "UI/Widget.h"

#include <cmath>
#include <filesystem>
#include <format>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <Windows.h>

using namespace Ailu;

namespace
{
    class SyntheticInputPlatform final : public InputPlatform
    {
    public:
        static Vector2f &CursorPos()
        {
            static Vector2f s_pos = Vector2f::kZero;
            return s_pos;
        }
        bool IsKeyPressed(EKey) override { return false; }
        Vector2f GetMousePos(Window *) override { return CursorPos(); }
        Vector2f GetGlobalMousePos() override { return CursorPos(); }
        WString GetCharFromKeyCode(EKey) override { return L""; }
    };

    class GameUIScalingSmokePipeline final : public Render::RenderPipeline
    {
    };

    class GameUIScalingSmokeApp final : public Application
    {
    public:
        void TickInput(f32 dt)
        {
            InputRouteState::Get().BeginFrame();
            UpdateInputAndEvents(dt);
        }

        void TickBeginFrame()
        {
            BeginFrame();
        }

        void DispatchEvent(Event &e)
        {
            OnEvent(e);
        }

        void RenderFrameOnce()
        {
            BeginFrame();
            UpdateResources(1.0f / 60.0f);
            UpdateScenes(1.0f / 60.0f);
            RenderFrame();
            RenderEditor();
            PresentFrame();
            EndFrame();
        }
    };

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void RequireNear(f32 actual, f32 expected, f32 tol, const char *label)
    {
        if (std::abs(actual - expected) > tol)
        {
            std::ostringstream oss;
            oss << label << ": expected " << expected << " +- " << tol << ", got " << actual;
            throw std::runtime_error(oss.str());
        }
    }

    void TickUIFrame(GameUIScalingSmokeApp &app, Render::Camera &camera, u32 width, u32 height)
    {
        camera.OutputSize(width, height);
        camera.Aspect(static_cast<f32>(width) / static_cast<f32>(height));
        if (auto *svc = UI::GameUIService::Get())
            svc->Tick();
        app.RenderFrameOnce();
    }

    void CaptureGameViewPng(Render::RenderTexture *target, const std::filesystem::path &output_dir, const String &prefix)
    {
        Require(target != nullptr, "CaptureGameViewPng requires a valid RenderTexture target");
        std::filesystem::create_directories(output_dir);
        auto cmd = Render::CommandBufferPool::Get("GameUISmokeCapture");
        Render::ImageCaptureTextureDesc tex_desc;
        tex_desc._debug_name = prefix;
        tex_desc._has_explicit_restore_state = true;
        tex_desc._restore_state = Render::EResourceState::kCommon;
        Render::ImageCaptureSequenceDesc seq_desc;
        seq_desc._frame_count = 1u;
        seq_desc._output_format = Render::EImageCaptureOutputFormat::kPng;
        seq_desc._output_directory = output_dir.wstring();
        seq_desc._file_prefix = prefix;
        seq_desc._write_manifest = false;
        seq_desc._tone_map_hdr = false;
        const Render::ImageCaptureSessionId session = Render::ImageCaptureService::CaptureOnce(*cmd, target, tex_desc, seq_desc);
        Require(session != 0u, "ImageCaptureService::CaptureOnce returned invalid session");
        Render::GraphicsContext::Get().ExecuteCommandBufferSync(cmd);
        Render::CommandBufferPool::Release(cmd);
        Render::GraphicsContext::Get().WaitForGpu();
        for (u32 i = 0u; i < 600u; ++i)
        {
            Render::ImageCaptureService::Tick();
            const auto status = Render::ImageCaptureService::GetStatus(session);
            if (status._state == Render::EImageCaptureState::kCompleted)
                return;
            if (status._state == Render::EImageCaptureState::kFailed || status._state == Render::EImageCaptureState::kCancelled)
                throw std::runtime_error("ImageCaptureService failed: " + status._error);
            Sleep(10);
        }
        throw std::runtime_error("ImageCaptureService timed out writing PNG");
    }

    Ref<WidgetAsset> CreateAnchoredHudAsset()
    {
        auto root = MakeRef<UI::Canvas>();
        root->Name("HudRoot");

        // Top-left HP bar.
        auto *hp_bar = root->AddChild<UI::Border>();
        hp_bar->Name("HpBar");
        hp_bar->_bg_color = Color(0.18f, 0.72f, 0.30f, 0.92f);
        hp_bar->_border_color = Colors::kWhite;
        hp_bar->Thickness(2.0f);
        hp_bar->GetSlotAs<UI::CanvasSlot>()
            .Anchor({0.0f, 0.0f})
            .Alignment(UI::EAlignment::kLeft, UI::EAlignment::kTop)
            .UseAnchorLayout(true)
            .Position({24.0f, 24.0f})
            .Size({240.0f, 28.0f});

        // Non-interactive decorative watermark badge in empty lower-left space.
        auto *decor = root->AddChild<UI::Image>();
        decor->Name("HudDecor");
        decor->_tint_color = Color(0.25f, 0.45f, 0.85f, 0.8f);
        decor->GetSlotAs<UI::CanvasSlot>()
            .Anchor({0.0f, 1.0f})
            .Alignment(UI::EAlignment::kLeft, UI::EAlignment::kBottom)
            .UseAnchorLayout(true)
            .Position({24.0f, -24.0f})
            .Size({120.0f, 40.0f});

        // Center crosshair anchored to middle of viewport.
        auto *crosshair = root->AddChild<UI::Border>();
        crosshair->Name("Crosshair");
        crosshair->_bg_color = Color(0.95f, 0.85f, 0.20f, 0.95f);
        crosshair->_border_color = Colors::kBlack;
        crosshair->Thickness(1.0f);
        crosshair->GetSlotAs<UI::CanvasSlot>()
            .Anchor({0.5f, 0.5f})
            .Alignment(UI::EAlignment::kCenter, UI::EAlignment::kCenter)
            .UseAnchorLayout(true)
            .Position({0.0f, 0.0f})
            .Size({24.0f, 24.0f});

        // Top-right Pause button anchored to top-right corner.
        auto *pause_btn = root->AddChild<UI::Button>();
        pause_btn->Name("PauseButton");
        pause_btn->SetText("Pause");
        pause_btn->GetSlotAs<UI::CanvasSlot>()
            .Anchor({1.0f, 0.0f})
            .Alignment(UI::EAlignment::kRight, UI::EAlignment::kTop)
            .UseAnchorLayout(true)
            .Position({-24.0f, 24.0f})
            .Size({140.0f, 44.0f});

        auto asset = MakeRef<WidgetAsset>();
        asset->SetDesignSize({1920.0f, 1080.0f});
        asset->SetRoot(root);
        return asset;
    }

    Ref<WidgetAsset> CreatePauseMenuAsset()
    {
        auto root = MakeRef<UI::Canvas>();
        root->Name("PauseRoot");

        auto *backdrop = root->AddChild<UI::Border>();
        backdrop->Name("Backdrop");
        backdrop->_bg_color = Color(0.05f, 0.07f, 0.11f, 0.72f);
        backdrop->GetSlotAs<UI::CanvasSlot>()
            .Anchor({0.0f, 0.0f})
            .Alignment(UI::EAlignment::kLeft, UI::EAlignment::kTop)
            .UseAnchorLayout(true)
            .Position({0.0f, 0.0f})
            .Size({1920.0f, 1080.0f});

        auto *panel = root->AddChild<UI::VerticalBox>();
        panel->Name("MenuColumn");
        panel->GetSlotAs<UI::CanvasSlot>()
            .Anchor({0.5f, 0.5f})
            .Alignment(UI::EAlignment::kCenter, UI::EAlignment::kCenter)
            .UseAnchorLayout(true)
            .Position({0.0f, 0.0f})
            .Size({320.0f, 340.0f});

        auto *resume = panel->AddChild<UI::Button>();
        resume->Name("ResumeButton");
        resume->SetText("Resume");
        resume->GetSlotAs<UI::LinearSlot>().Size({280.0f, 44.0f}).Margin({0.0f, 8.0f, 0.0f, 8.0f});

        auto *disabled_btn = panel->AddChild<UI::Button>();
        disabled_btn->Name("DisabledButton");
        disabled_btn->SetText("Disabled");
        disabled_btn->SetInteractiveEnabled(false);
        disabled_btn->GetSlotAs<UI::LinearSlot>().Size({280.0f, 44.0f}).Margin({0.0f, 8.0f, 0.0f, 8.0f});

        auto *slider = panel->AddChild<UI::Slider>();
        slider->Name("VolumeSlider");
        slider->_range = {0.0f, 100.0f};
        slider->SetValue(50.0f, false);
        slider->GetSlotAs<UI::LinearSlot>().Size({280.0f, 36.0f}).Margin({0.0f, 8.0f, 0.0f, 8.0f});

        auto *hidden_btn = panel->AddChild<UI::Button>();
        hidden_btn->Name("HiddenButton");
        hidden_btn->SetText("Hidden");
        hidden_btn->_visibility = UI::EVisibility::kCollapsed;
        hidden_btn->SetVisible(false);
        hidden_btn->GetSlotAs<UI::LinearSlot>().Size({280.0f, 44.0f}).Margin({0.0f, 8.0f, 0.0f, 8.0f});

        auto *quit = panel->AddChild<UI::Button>();
        quit->Name("QuitButton");
        quit->SetText("Quit");
        quit->GetSlotAs<UI::LinearSlot>().Size({280.0f, 44.0f}).Margin({0.0f, 8.0f, 0.0f, 8.0f});

        auto asset = MakeRef<WidgetAsset>();
        asset->SetDesignSize({1920.0f, 1080.0f});
        asset->SetRoot(root);
        return asset;
    }

    void SendSyntheticMouseMove(GameUIScalingSmokeApp &app, Vector2f window_pos)
    {
        SyntheticInputPlatform::CursorPos() = window_pos;
        MouseMovedEvent move_evt(window_pos.x, window_pos.y);
        move_evt._window = &app.GetWindow();
        app.DispatchEvent(move_evt);
    }

    bool SendSyntheticMouseClick(GameUIScalingSmokeApp &app, Vector2f window_pos)
    {
        SyntheticInputPlatform::CursorPos() = window_pos;
        MouseMovedEvent move_evt(window_pos.x, window_pos.y);
        move_evt._window = &app.GetWindow();
        app.DispatchEvent(move_evt);
        MouseButtonPressedEvent down_evt(kLBUTTON);
        down_evt._window = &app.GetWindow();
        app.DispatchEvent(down_evt);
        MouseButtonReleasedEvent up_evt(kLBUTTON);
        up_evt._window = &app.GetWindow();
        app.DispatchEvent(up_evt);
        return down_evt.Handled() || up_evt.Handled();
    }

    void SendSyntheticKeyPress(GameUIScalingSmokeApp &app, u8 keycode, int repeat_count = 0)
    {
        KeyPressedEvent press_evt(keycode, repeat_count);
        press_evt._window = &app.GetWindow();
        app.DispatchEvent(press_evt);
        KeyReleasedEvent rel_evt(keycode);
        rel_evt._window = &app.GetWindow();
        app.DispatchEvent(rel_evt);
    }

    void CheckResolutionAndDpiMatrix(GameUIScalingSmokeApp &app, Render::Camera &camera,
                                     GameUIScalingSmokePipeline &pipeline, const std::filesystem::path &capture_dir)
    {
        auto *svc = UI::GameUIService::Get();
        auto hud_asset = CreateAnchoredHudAsset();

        pipeline.SetWindowPresentation(true);
        UI::GameUIHandle hud = svc->CreateWidget(hud_asset, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
        Require(hud.IsValid(), "HUD handle must be valid");
        UI::Widget *hud_widget = svc->GetWidget(hud);
        Require(hud_widget != nullptr, "HUD widget must exist");

        struct ResolutionCase
        {
            u32 w;
            u32 h;
            bool capture;
        };
        const std::vector<ResolutionCase> resolutions = {
            {1280u, 720u, true},
            {1600u, 900u, false},
            {1920u, 1080u, false},
            {3440u, 1440u, true},
            {800u, 600u, true},
        };

        // 1) kExpand matrix + DPI invariance
        svc->SetScalerConfig({UI::EGameUIScaleMode::kExpand, Vector2f::kZero, 0.5f});
        const std::vector<f32> dpi_scales = {1.0f, 1.5f, 2.0f};
        for (const auto &res : resolutions)
        {
            camera.OutputSize(res.w, res.h);
            camera.Aspect(static_cast<f32>(res.w) / static_cast<f32>(res.h));
            for (const f32 dpi : dpi_scales)
            {
                app.GetWindow().SetContentScaleOverride(dpi);
                svc->Tick();
                hud_widget->PreUpdate(0.0f);
                hud_widget->Update(0.0f);
                const UI::GameUIViewportTransform xform = UI::GameUIService::ComputeViewportTransform(
                    {static_cast<f32>(res.w), static_cast<f32>(res.h)}, {1920.0f, 1080.0f}, svc->GetScalerConfig());
                const f32 expected_scale = std::min(static_cast<f32>(res.w) / 1920.0f, static_cast<f32>(res.h) / 1080.0f);
                RequireNear(hud_widget->ContentScale(), std::max(0.25f, expected_scale), 1e-4f,
                            "GameUI widget ContentScale must match viewport scale and ignore OS DPI");
                RequireNear(xform._scale.x, expected_scale, 1e-4f, "kExpand uniform scale X");
                RequireNear(xform._scale.y, expected_scale, 1e-4f, "kExpand uniform scale Y");
                RequireNear(xform._layout_size.x, static_cast<f32>(res.w) / expected_scale, 0.1f, "kExpand layout width");
                RequireNear(xform._layout_size.y, static_cast<f32>(res.h) / expected_scale, 0.1f, "kExpand layout height");

                UI::UIElement *hp = svc->FindElementByName(hud, "HpBar");
                UI::UIElement *crosshair = svc->FindElementByName(hud, "Crosshair");
                UI::UIElement *pause_btn = svc->FindElementByName(hud, "PauseButton");
                Require(hp != nullptr && crosshair != nullptr && pause_btn != nullptr, "HUD elements must exist");

                const Vector4f hp_rect = hp->GetArrangeRect();
                RequireNear(hp_rect.x, 24.0f, 0.5f, "HP bar left margin");
                RequireNear(hp_rect.y, 24.0f, 0.5f, "HP bar top margin");
                RequireNear(hp_rect.z, 240.0f, 0.5f, "HP bar width");

                const Vector4f ch_rect = crosshair->GetArrangeRect();
                const Vector2f ch_center_win = hud_widget->LocalToWindowPosition({ch_rect.x + ch_rect.z * 0.5f,
                                                                                  ch_rect.y + ch_rect.w * 0.5f});
                RequireNear(ch_center_win.x, static_cast<f32>(res.w) * 0.5f, 1.5f, "Crosshair window X center");
                RequireNear(ch_center_win.y, static_cast<f32>(res.h) * 0.5f, 1.5f, "Crosshair window Y center");

                const Vector4f pause_rect = pause_btn->GetArrangeRect();
                RequireNear(pause_rect.x + pause_rect.z, xform._layout_size.x - 24.0f, 0.75f, "Pause right margin in kExpand");
                const Vector2f pause_center_local{pause_rect.x + pause_rect.z * 0.5f, pause_rect.y + pause_rect.w * 0.5f};
                const Vector2f pause_center_win = hud_widget->LocalToWindowPosition(pause_center_local);
                const Vector2f roundtrip = hud_widget->WindowToLocalPosition(pause_center_win);
                RequireNear(roundtrip.x, pause_center_local.x, 0.05f, "WindowToLocal roundtrip X");
                RequireNear(roundtrip.y, pause_center_local.y, 0.05f, "WindowToLocal roundtrip Y");

                UI::UIElement *hit = hud_widget->HitTestWindow(pause_center_win);
                Require(hit == pause_btn, "HitTestWindow at PauseButton center must hit PauseButton");
                const Vector2f outside_pause_win{pause_center_win.x - 200.0f, pause_center_win.y};
                Require(hud_widget->HitTestWindow(outside_pause_win) != pause_btn, "HitTestWindow outside PauseButton must not hit");
            }
            if (res.capture)
            {
                app.GetWindow().SetContentScaleOverride(1.0f);
                TickUIFrame(app, camera, res.w, res.h);
                CaptureGameViewPng(pipeline.GetGameViewTarget(), capture_dir,
                                   std::format("expand_{}x{}", res.w, res.h));
            }
        }

        // 2) kLetterbox on ultrawide 3440x1440 & 4:3 800x600
        svc->SetScalerConfig({UI::EGameUIScaleMode::kLetterbox, Vector2f::kZero, 0.5f});
        TickUIFrame(app, camera, 3440u, 1440u);
        {
            const UI::GameUIViewportTransform lb = UI::GameUIService::ComputeViewportTransform(
                {3440.0f, 1440.0f}, {1920.0f, 1080.0f}, svc->GetScalerConfig());
            RequireNear(lb._scale.x, 1440.0f / 1080.0f, 1e-4f, "Letterbox scale on 3440x1440");
            RequireNear(lb._offset.x, (3440.0f - 1920.0f * (1440.0f / 1080.0f)) * 0.5f, 0.5f, "Letterbox pillarbox offset X");
            UI::UIElement *pause_btn = svc->FindElementByName(hud, "PauseButton");
            const Vector4f pause_rect = pause_btn->GetArrangeRect();
            const Vector2f pause_win = hud_widget->LocalToWindowPosition({pause_rect.x + pause_rect.z * 0.5f,
                                                                          pause_rect.y + pause_rect.w * 0.5f});
            Require(hud_widget->HitTestWindow(pause_win) == pause_btn, "Letterbox HitTestWindow must hit PauseButton");
            CaptureGameViewPng(pipeline.GetGameViewTarget(), capture_dir, "letterbox_3440x1440");
        }

        // 3) kScaleWithScreenSize & kConstantPixelSize
        svc->SetScalerConfig({UI::EGameUIScaleMode::kScaleWithScreenSize, Vector2f::kZero, 0.5f});
        TickUIFrame(app, camera, 3440u, 1440u);
        {
            const UI::GameUIViewportTransform sw = UI::GameUIService::ComputeViewportTransform(
                {3440.0f, 1440.0f}, {1920.0f, 1080.0f}, svc->GetScalerConfig());
            const f32 expected_sw = std::pow(2.0f, 0.5f * (std::log2(3440.0f / 1920.0f) + std::log2(1440.0f / 1080.0f)));
            RequireNear(sw._scale.x, expected_sw, 1e-4f, "ScaleWithScreenSize log blend scale");
            UI::UIElement *pause_btn = svc->FindElementByName(hud, "PauseButton");
            const Vector4f pr = pause_btn->GetArrangeRect();
            Require(hud_widget->HitTestWindow(hud_widget->LocalToWindowPosition({pr.x + pr.z * 0.5f, pr.y + pr.w * 0.5f})) == pause_btn,
                    "ScaleWithScreenSize HitTestWindow must hit PauseButton");
        }

        svc->SetScalerConfig({UI::EGameUIScaleMode::kConstantPixelSize, Vector2f::kZero, 0.5f});
        TickUIFrame(app, camera, 1280u, 720u);
        {
            const UI::GameUIViewportTransform cp = UI::GameUIService::ComputeViewportTransform(
                {1280.0f, 720.0f}, {1920.0f, 1080.0f}, svc->GetScalerConfig());
            RequireNear(cp._scale.x, 1.0f, 1e-4f, "ConstantPixelSize scale");
            RequireNear(cp._layout_size.x, 1280.0f, 0.1f, "ConstantPixelSize layout width");
        }

        svc->DestroyWidget(hud);
        svc->SetScalerConfig({UI::EGameUIScaleMode::kExpand, Vector2f::kZero, 0.5f});
        app.GetWindow().SetContentScaleOverride(1.0f);
        std::cout << "M3 resolution matrix (1280x720..3440x1440..800x600), scaler presets & DPI 1.0/1.5/2.0 checks PASS\n";
    }

    void CheckEditorGameViewSubRectRouting(GameUIScalingSmokeApp &app, Render::Camera &camera,
                                           GameUIScalingSmokePipeline &pipeline)
    {
        auto *svc = UI::GameUIService::Get();
        auto hud_asset = CreateAnchoredHudAsset();

        pipeline.SetWindowPresentation(false); // Simulate Editor mode hosting GameView inside a 1600x900 window.
        UI::GameUIHandle hud = svc->CreateWidget(hud_asset, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
        UI::Widget *hud_widget = svc->GetWidget(hud);
        Require(hud_widget != nullptr, "HUD widget valid in Editor routing test");

        UI::GameUIElementHandle pause_handle = svc->FindElementHandleByName(hud, "PauseButton");
        Require(pause_handle.IsValid(), "PauseButton handle must resolve");
        u32 pause_clicks = 0u;
        svc->GetButtonClickView(pause_handle).Subscribe([&]() { ++pause_clicks; });

        // Host Editor widget occupies {180, 90, 800, 450} inside a 1600x900 Editor window.
        auto *ui_mgr = UI::UIManager::Get();
        auto editor_host = MakeRef<UI::Widget>();
        editor_host->Name("FakeEditorGameViewHost");
        auto host_root = MakeRef<UI::Canvas>();
        host_root->Name("FakeEditorGameViewRoot");
        editor_host->AddToWidget(host_root);
        editor_host->SetInputWindow(&app.GetWindow());
        editor_host->SetPosition({180.0f, 90.0f});
        editor_host->SetSize({800.0f, 450.0f});
        ui_mgr->RegisterWidget(editor_host);
        editor_host->PreUpdate(0.0f);
        editor_host->Update(0.0f);
        const Math::Vector4f host_rect{180.0f, 90.0f, 800.0f, 450.0f};
        camera.OutputSize(800u, 450u);
        camera.Aspect(800.0f / 450.0f);
        svc->Tick();
        svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), host_rect, true, true);
        app.RenderFrameOnce();

        UI::UIElement *pause_btn = svc->FindElementByName(hud, "PauseButton");
        UI::UIElement *decor = svc->FindElementByName(hud, "HudDecor");
        Require(pause_btn != nullptr && decor != nullptr, "HUD elements must exist for Editor subrect test");
        const Vector4f pr = pause_btn->GetArrangeRect();
        const Vector2f pause_win = hud_widget->LocalToWindowPosition({pr.x + pr.z * 0.5f, pr.y + pr.w * 0.5f});
        Require(pause_win.x >= host_rect.x && pause_win.x <= host_rect.x + host_rect.z &&
                pause_win.y >= host_rect.y && pause_win.y <= host_rect.y + host_rect.w,
                "PauseButton window position must lie inside Editor subrect");

        // 1) Click outside host_rect must NOT trigger HUD or consume mouse.
        InputRouteState::Get().BeginFrame();
        const bool outside_handled = SendSyntheticMouseClick(app, {60.0f, 60.0f});
        Require(!outside_handled && pause_clicks == 0u && !InputRouteState::Get().IsConsumed(InputChannel::kMouse),
                "Outside GameView click must not hit GameUI");

        // 2) Inactive host must reject HUD clicks.
        svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), host_rect, false, false);
        InputRouteState::Get().BeginFrame();
        const bool inactive_handled = SendSyntheticMouseClick(app, pause_win);
        Require(!inactive_handled && pause_clicks == 0u, "Inactive Editor GameView must reject GameUI clicks");

        // 3) Active & focused host: non-interactive Image/empty HUD click must pass through to gameplay.
        svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), host_rect, true, true);
        const Vector4f dr = decor->GetArrangeRect();
        const Vector2f decor_win = hud_widget->LocalToWindowPosition({dr.x + dr.z * 0.5f, dr.y + dr.w * 0.5f});
        InputRouteState::Get().BeginFrame();
        const bool decor_handled = SendSyntheticMouseClick(app, decor_win);
        Require(!decor_handled && !InputRouteState::Get().IsConsumed(InputChannel::kMouse) && pause_clicks == 0u,
                "Decorative Image / empty HUD must pass mouse through to gameplay");

        // 4) Interactive PauseButton inside subrect must trigger callback & consume mouse.
        InputRouteState::Get().BeginFrame();
        const bool button_handled = SendSyntheticMouseClick(app, pause_win);
        Require(button_handled && pause_clicks == 1u && InputRouteState::Get().IsConsumed(InputChannel::kMouse),
                "PauseButton inside Editor subrect must handle click and consume mouse");

        // Full-image mapping must remain independent of the visible clip and preview zoom/pan.
        camera.OutputSize(2400u, 1080u);
        svc->Tick();
        app.RenderFrameOnce();
        const Vector4f button_rect = pause_btn->GetArrangeRect();
        const Vector2f button_local{button_rect.x + button_rect.z * 0.5f, button_rect.y + button_rect.w * 0.5f};
        for (const f32 zoom : {0.25f, 0.5f, 1.0f, 2.0f})
        {
            for (const f32 dpi : {1.0f, 1.5f, 2.0f})
            {
                app.GetWindow().SetContentScaleOverride(dpi);
                const Vector4f full_rect{-125.0f, 70.0f, 2400.0f * zoom, 1080.0f * zoom};
                svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), full_rect, true, true);
                const Vector2f point = hud_widget->LocalToWindowPosition(button_local);
                const Vector4f clip{point.x - 8.0f, point.y - 8.0f, 16.0f, 16.0f};
                svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), full_rect, true, true, clip);
                const Vector2f local = hud_widget->WindowToLocalPosition(point);
                RequireNear(local.x, button_local.x, 0.01f, "Zoom/pan inverse x");
                RequireNear(local.y, button_local.y, 0.01f, "Zoom/pan inverse y");
                Vector2f output;
                Require(svc->TryMapGameScreenPosition(point, output), "Visible full-image point must map to game output");
                const Vector2f expected = (point - full_rect.xy) / zoom;
                RequireNear(output.x, expected.x, 0.5f, "Game output pointer x");
                RequireNear(output.y, expected.y, 0.5f, "Game output pointer y");
                Require(!svc->TryMapGameScreenPosition({clip.x + clip.z, point.y}, output), "Clip right edge must be half-open");
                Require(!svc->TryMapGameScreenPosition({point.x, clip.y + clip.w}, output), "Clip bottom edge must be half-open");
                UI::UIEvent down{};
                down._type = UI::UIEvent::EType::kMouseDown;
                down._key_code = kLBUTTON;
                down._mouse_position = point;
                Require(svc->HandleMouseEvent(down, &app.GetWindow(), true, nullptr), "Visible HUD press must route at every zoom");
                Require(ui_mgr->_capture_target == pause_btn, "HUD press must capture");
                UI::UIEvent release{};
                release._type = UI::UIEvent::EType::kMouseUp;
                release._key_code = kLBUTTON;
                release._mouse_position = {full_rect.x - 30.0f, full_rect.y - 30.0f};
                Require(svc->HandleMouseEvent(release, &app.GetWindow(), true, pause_btn), "Capture release outside clip must route");
                Require(ui_mgr->_capture_target == nullptr && !pause_btn->IsPressed(), "Outside release must clear capture/pressed");
                UI::UIEvent clipped_press{};
                clipped_press._type = UI::UIEvent::EType::kMouseDown;
                clipped_press._key_code = kLBUTTON;
                clipped_press._mouse_position = {clip.x + clip.z, point.y};
                Require(!svc->HandleMouseEvent(clipped_press, &app.GetWindow(), true, nullptr), "Clipped new press must be rejected");
                down._is_handled = false;
                Require(svc->HandleMouseEvent(down, &app.GetWindow(), true, nullptr), "Re-capture before host deactivation");
                svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), full_rect, false, false, clip);
                Require(ui_mgr->_capture_target == nullptr && !pause_btn->IsPressed(), "Inactive host must clear game capture");
                Require(svc->GetFocusedGameElement() == nullptr, "Inactive host must clear game focus");
                Require(!svc->TryMapGameScreenPosition(point, output), "Inactive host must reject game pointer query");
            }
        }
        app.GetWindow().SetContentScaleOverride(1.0f);

        svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), host_rect, true, true);
        svc->SetInputMode(hud, UI::EGameUIInputMode::kBlocking);
        UI::UIEvent preview_down{};
        preview_down._type = UI::UIEvent::EType::kMouseDown;
        preview_down._key_code = kMBUTTON;
        preview_down._mouse_position = {host_rect.x + 400.0f, host_rect.y + 225.0f};
        Require(!svc->HandleMouseEvent(preview_down, &app.GetWindow(), true, nullptr), "Blocking HUD must preserve middle-button preview gesture");
        Require(ui_mgr->_capture_target == nullptr, "Preview gesture must not capture a game widget");
        svc->DestroyWidget(hud);
        svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), host_rect, true, true);
        Vector2f no_hud_position;
        Require(svc->TryMapGameScreenPosition({host_rect.x + 400.0f, host_rect.y + 225.0f}, no_hud_position),
                "Game screen mapping must remain available with no HUD instances");
        RequireNear(no_hud_position.x, 1200.0f, 0.5f, "No-HUD output x");
        RequireNear(no_hud_position.y, 540.0f, 0.5f, "No-HUD output y");
        WindowFocusEvent focused_host;
        focused_host._window = &app.GetWindow();
        app.DispatchEvent(focused_host);
        SendSyntheticMouseMove(app, {host_rect.x + 400.0f, host_rect.y + 225.0f});
        app.TickBeginFrame();
        InputRouteState::Get().BeginFrame();
        Require(Input::TryGetGameScreenPosition(no_hud_position), "Gameplay query must use the active game host without HUD");
        RequireNear(no_hud_position.x, 1200.0f, 0.5f, "Gameplay query output x");
        InputRouteState::Get().Consume(InputChannel::kMouse);
        Require(!Input::TryGetGameScreenPosition(no_hud_position), "Consumed preview gesture must suppress gameplay pointer query");
        svc->ClearEditorGameViewHost(editor_host.get());
        ui_mgr->UnRegisterWidget(editor_host.get());
        std::cout << "Editor GameView sub-rect hit, inactive rejection, empty pass-through & mouse consumption PASS\n";
    }

    void CheckProducedGameViewConsistency(GameUIScalingSmokeApp &app, Render::Camera &camera,
                                          GameUIScalingSmokePipeline &pipeline)
    {
        auto *svc = UI::GameUIService::Get();
        auto *ui_mgr = UI::UIManager::Get();
        auto editor_host = MakeRef<UI::Widget>();
        editor_host->Name("ConsistencyHost");
        ui_mgr->RegisterWidget(editor_host);

        auto hud_asset = CreateAnchoredHudAsset();
        const UI::GameUIHandle hud = svc->CreateWidget(hud_asset, UI::EGameUIOwnership::kPersistent);
        Require(hud.IsValid(), "Consistency HUD must instantiate");
        Render::Camera::sCurrent = &camera;
        TickUIFrame(app, camera, 1280u, 720u);
        const auto &produced_initial = pipeline.GetProducedGameViewOutput();
        Require(produced_initial._texture != nullptr &&
                    produced_initial._extent == Vector2UInt(1280u, 720u) &&
                    produced_initial._camera_identity == camera.RuntimeId() &&
                    produced_initial._has_game_ui,
                "Produced GameView output must reflect composited 1280x720 frame");
        Render::RenderTexture *initial_tex = produced_initial._texture.get();

        // Pre-allocating a new output extent before Render() composites must not publish an uncomposited frame.
        Render::RenderTexture *pending_tex = pipeline.EnsureGameViewOutput(1920u, 1080u);
        Require(pending_tex != nullptr && pending_tex != initial_tex, "EnsureGameViewOutput must allocate new extent");
        Require(pipeline.GetProducedGameViewOutput()._texture.get() == initial_tex &&
                    pipeline.GetProducedGameViewOutput()._extent == Vector2UInt(1280u, 720u),
                "Uncomposited output allocation must not prematurely advance produced output");

        // Completing a render at 1920x1080 publishes the new composited output.
        TickUIFrame(app, camera, 1920u, 1080u);
        Require(pipeline.GetProducedGameViewOutput()._texture.get() == pending_tex &&
                    pipeline.GetProducedGameViewOutput()._extent == Vector2UInt(1920u, 1080u) &&
                    pipeline.GetProducedGameViewOutput()._has_game_ui,
                "RenderFrameOnce must publish the composited 1920x1080 output");

        // Switching camera at identical resolution must keep old camera identity until the new camera renders.
        Render::Camera camera_b(16.0f / 9.0f, 0.1f, 100.0f);
        camera_b.OutputSize(1920u, 1080u);
        Require(pipeline.GetProducedGameViewOutput()._camera_identity == camera.RuntimeId() &&
                    pipeline.GetProducedGameViewOutput()._camera_identity != camera_b.RuntimeId(),
                "Switched camera must be treated as unproduced before its render");
        Render::Camera::sCurrent = &camera_b;
        TickUIFrame(app, camera_b, 1920u, 1080u);
        Require(pipeline.GetProducedGameViewOutput()._camera_identity == camera_b.RuntimeId(),
                "Produced output must track new camera identity after render");

        // Preview zoom/pan updates (100 iterations) must not trigger output resize, texture change, or cache growth.
        Render::RenderTexture *stable_tex = pipeline.GetProducedGameViewOutput()._texture.get();
        const Vector2D<u32> stable_render_size = camera_b.RenderSize();
        const size_t stable_cache_size = pipeline.GameViewOutputCacheSize();
        for (u32 step = 0u; step < 100u; ++step)
        {
            const f32 zoom = 0.25f + 0.0175f * static_cast<f32>(step);
            const Vector4f host_rect{-20.0f + static_cast<f32>(step % 11u), 30.0f + static_cast<f32>(step % 7u),
                                     1920.0f * zoom, 1080.0f * zoom};
            svc->SetEditorGameViewHost(&app.GetWindow(), editor_host.get(), host_rect, true, true,
                                       Vector4f{0.0f, 32.0f, 1000.0f, 600.0f});
        }
        Require(camera_b.OutputSize() == Vector2D<u32>(1920u, 1080u) &&
                    camera_b.RenderSize() == stable_render_size &&
                    pipeline.GetProducedGameViewOutput()._texture.get() == stable_tex &&
                    pipeline.GameViewOutputCacheSize() == stable_cache_size,
                "100 preview zoom/pan changes must not resize camera or allocate output textures");

        // Rapid preset cycling keeps _game_view_output_cache bounded.
        const std::pair<u32, u32> presets[] = {
            {1280u, 720u}, {1920u, 1080u}, {2400u, 1080u}, {2560u, 1440u}, {3840u, 2160u}};
        for (u32 cycle = 0u; cycle < 4u; ++cycle)
        {
            for (const auto &[pw, ph] : presets)
                TickUIFrame(app, camera_b, pw, ph);
        }
        Require(pipeline.GameViewOutputCacheSize() <= 8u,
                "Repeated preset switches must keep _game_view_output_cache bounded");

        // Removing HUD switches produced output cleanly back to the scene target path.
        svc->DestroyWidget(hud);
        app.RenderFrameOnce();
        Require(!pipeline.GetProducedGameViewOutput()._has_game_ui &&
                    pipeline.GetProducedGameViewOutput()._texture.get() == pipeline.GetTarget(0),
                "Destroying HUD must update produced output to scene target");

        // Preview Canvas with SetClipChildren + SetWantsMouseEvents + Image child must receive
        // middle-button pan, bare mouse wheel stepless zoom (120.0f delta), and middle double-click.
        {
            auto preview_widget = MakeRef<UI::Widget>();
            preview_widget->Name("PreviewInteractionSmoke");
            auto root = MakeRef<UI::Canvas>();
            auto *preview_canvas = root->AddChild<UI::Canvas>();
            preview_canvas->SetClipChildren(true);
            preview_canvas->SetWantsMouseEvents(true);
            auto *image = preview_canvas->AddChild<UI::Image>();
            image->SetHitTestVisible(false);
            preview_widget->AddToWidget(root);
            preview_widget->SetInputWindow(&app.GetWindow());
            preview_widget->SetPosition({0.0f, 0.0f});
            preview_widget->SetSize({800.0f, 600.0f});
            preview_canvas->GetSlotAs<UI::CanvasSlot>().Position({0.0f, 32.0f}).Size({800.0f, 544.0f});
            image->GetSlotAs<UI::CanvasSlot>().Position({100.0f, 50.0f}).Size({600.0f, 400.0f});
            Vector2f total_pan = Vector2f::kZero;
            Vector2f last_pan_pos = Vector2f::kZero;
            bool is_panning = false;
            f32 zoom = 1.0f;
            u32 down_count = 0u;
            u32 up_count = 0u;
            u32 single_clicks = 0u;
            u32 double_clicks = 0u;
            preview_canvas->OnMouseDown() += [&](UI::UIEvent &e)
            {
                if (e._key_code == kMBUTTON)
                {
                    ++down_count;
                    is_panning = true;
                    last_pan_pos = e._mouse_position;
                    e._is_handled = true;
                }
            };
            preview_canvas->OnMouseMove() += [&](UI::UIEvent &e)
            {
                if (is_panning && ui_mgr->_capture_target == preview_canvas)
                {
                    total_pan += e._mouse_position - last_pan_pos;
                    last_pan_pos = e._mouse_position;
                    e._is_handled = true;
                }
            };
            preview_canvas->OnMouseUp() += [&](UI::UIEvent &e)
            {
                if (is_panning && e._key_code == kMBUTTON)
                {
                    ++up_count;
                    is_panning = false;
                    e._is_handled = true;
                }
            };
            preview_canvas->OnMouseScroll() += [&](UI::UIEvent &e)
            {
                const f32 steps = std::clamp(e._scroll_delta / 120.0f, -8.0f, 8.0f);
                zoom = std::clamp(zoom * std::pow(1.1f, steps), 0.1f, 4.0f);
                e._is_handled = true;
            };
            preview_canvas->OnMouseClick() += [&](UI::UIEvent &e)
            {
                if (e._key_code == kMBUTTON)
                    ++single_clicks;
            };
            preview_canvas->OnMouseDoubleClick() += [&](UI::UIEvent &e)
            {
                if (e._key_code == kMBUTTON)
                {
                    ++double_clicks;
                    e._is_handled = true;
                }
            };
            ui_mgr->RegisterWidget(preview_widget);
            preview_widget->PreUpdate(0.0f);
            preview_widget->Update(0.0f);

            // Bare wheel stepless zoom inside preview area (including over Image child).
            InputRouteState::Get().BeginFrame();
            SendSyntheticMouseMove(app, {300.0f, 200.0f});
            MouseScrollEvent scroll_up(120.0f);
            scroll_up._window = &app.GetWindow();
            app.DispatchEvent(scroll_up);
            Require(scroll_up.Handled(), "Preview canvas must handle bare wheel scroll");
            RequireNear(zoom, 1.1f, 1e-4f, "Single 120 wheel notch must zoom by 1.1x");
            InputRouteState::Get().BeginFrame();
            MouseScrollEvent half_scroll(60.0f);
            half_scroll._window = &app.GetWindow();
            app.DispatchEvent(half_scroll);
            RequireNear(zoom, 1.1f * std::pow(1.1f, 0.5f), 1e-4f, "Fractional wheel delta must zoom steplessly");

            // Toolbar area outside preview_canvas must not zoom.
            InputRouteState::Get().BeginFrame();
            SendSyntheticMouseMove(app, {300.0f, 10.0f});
            MouseScrollEvent toolbar_scroll(120.0f);
            toolbar_scroll._window = &app.GetWindow();
            app.DispatchEvent(toolbar_scroll);
            Require(!toolbar_scroll.Handled(), "Scroll outside preview_canvas must not trigger preview zoom");

            // Middle-button drag pan & double-click reset inside preview_canvas.
            InputRouteState::Get().BeginFrame();
            SendSyntheticMouseMove(app, {300.0f, 200.0f});
            MouseButtonPressedEvent mmb_down(kMBUTTON);
            mmb_down._window = &app.GetWindow();
            app.DispatchEvent(mmb_down);
            Require(mmb_down.Handled() && ui_mgr->_capture_target == preview_canvas, "MMB down must capture preview_canvas");
            InputRouteState::Get().BeginFrame();
            SendSyntheticMouseMove(app, {345.0f, 225.0f});
            RequireNear(total_pan.x, 45.0f, 0.01f, "MMB drag pan x must not double-count");
            RequireNear(total_pan.y, 25.0f, 0.01f, "MMB drag pan y must not double-count");
            InputRouteState::Get().BeginFrame();
            MouseButtonReleasedEvent mmb_up(kMBUTTON);
            mmb_up._window = &app.GetWindow();
            app.DispatchEvent(mmb_up);
            Require(ui_mgr->_capture_target == nullptr, "MMB up must clear capture");
            InputRouteState::Get().BeginFrame();
            SendSyntheticMouseMove(app, {300.0f, 200.0f});
            for (u32 click_idx = 0u; click_idx < 2u; ++click_idx)
            {
                InputRouteState::Get().BeginFrame();
                MouseButtonPressedEvent click_down(kMBUTTON);
                click_down._window = &app.GetWindow();
                app.DispatchEvent(click_down);
                InputRouteState::Get().BeginFrame();
                MouseButtonReleasedEvent click_up(kMBUTTON);
                click_up._window = &app.GetWindow();
                app.DispatchEvent(click_up);
            }
            if (!(down_count == 3u && up_count == 3u && single_clicks == 2u && double_clicks == 1u))
            {
                std::ostringstream oss;
                oss << "Unexpected MMB click/double-click counts: downs=" << down_count
                    << " ups=" << up_count << " single_clicks=" << single_clicks
                    << " double_clicks=" << double_clicks;
                throw std::runtime_error(oss.str());
            }
            ui_mgr->UnRegisterWidget(preview_widget.get());
        }

        svc->ClearEditorGameViewHost(editor_host.get());
        ui_mgr->UnRegisterWidget(editor_host.get());
        Render::Camera::sCurrent = &camera;
        std::cout << "Produced GameView output consistency, zoom/pan non-resize & bounded cache PASS\n";
    }

    void CheckBlockingInputShieldAndCaptureCleanup(GameUIScalingSmokeApp &app, Render::Camera &camera,
                                                   GameUIScalingSmokePipeline &pipeline)
    {
        auto *svc = UI::GameUIService::Get();
        auto *ui_mgr = UI::UIManager::Get();
        InputSystem &input_sys = app.GetInputSystem();
        auto *gamepad = dynamic_cast<GamepadDevice *>(input_sys.FindDeviceByType(EInputDeviceType::kGamepad));
        Require(gamepad != nullptr, "GamepadDevice must be registered by WinInputBackend");
        gamepad->SetSimulatedEnabled(true);
        gamepad->ClearSimulatedState();

        // Build Gameplay InputActionAsset using simulated Gamepad stick/button so test is hardware-independent.
        InputActionAsset asset("SmokeInputAsset");
        InputActionMap gameplay_map("Gameplay");
        {
            InputAction fire("SmokeFire");
            fire.SetActionType(EInputActionType::kButton);
            fire.SetValueType(EInputValueType::kButton);
            InputBinding binding;
            binding._control_path = "<Gamepad>/button_south";
            fire.AddBinding(std::move(binding));
            gameplay_map.AddAction(std::move(fire));
        }
        {
            InputAction move("SmokeMove");
            move.SetActionType(EInputActionType::kValue);
            move.SetValueType(EInputValueType::kAxis2D);
            InputBinding binding;
            binding._control_path = "<Gamepad>/left_stick";
            move.AddBinding(std::move(binding));
            gameplay_map.AddAction(std::move(move));
        }
        asset.AddActionMap(std::move(gameplay_map));

        InputContext gameplay_ctx("Gameplay");
        gameplay_ctx.SetPriority(0);
        auto ref_map = MakeRef<InputActionMap>("Gameplay");
        gameplay_ctx.AddActionMap(ref_map);
        asset.AddContext(std::move(gameplay_ctx));

        input_sys.LoadAsset(asset);
        input_sys.PushContext("Gameplay");

        pipeline.SetWindowPresentation(true);
        WindowFocusEvent gain_focus;
        gain_focus._window = &app.GetWindow();
        app.DispatchEvent(gain_focus);
        TickUIFrame(app, camera, 1280u, 720u);

        auto hud_asset = CreateAnchoredHudAsset();
        UI::GameUIHandle hud = svc->CreateWidget(hud_asset, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);

        // Non-blocking HUD allows gameplay input.
        gamepad->SetSimulatedAxis(EGamepadControl::kLeftStickX, 0.85f);
        gamepad->SetSimulatedButton(EGamepadControl::kButtonSouth, true);
        app.TickInput(1.0f / 60.0f);
        const InputAction *move_action = input_sys.FindAction("SmokeMove");
        const InputAction *fire_action = input_sys.FindAction("SmokeFire");
        Require(move_action != nullptr && fire_action != nullptr, "Gameplay actions must resolve");
        RequireNear(move_action->GetValue().AsAxis2D().x, 0.85f, 0.05f, "Non-blocking HUD allows Move");
        Require(fire_action->GetValue().AsButton(), "Non-blocking HUD allows Fire");

        // Show blocking PauseMenu (kScreen defaults to kBlocking): shields gameplay without clearing Gameplay context.
        auto pause_asset = CreatePauseMenuAsset();
        UI::GameUIHandle pause = svc->CreateWidget(pause_asset, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kScreen);
        if (UI::UIElement *disabled_el = svc->FindElementByName(pause, "DisabledButton"))
            disabled_el->SetInteractiveEnabled(false);
        TickUIFrame(app, camera, 1280u, 720u);

        Require(svc->IsGameplayInputBlocked(), "Visible kScreen widget must block gameplay input");
        app.TickInput(1.0f / 60.0f);
        Require(input_sys.FindContext("Gameplay") != nullptr, "Blocking UI must preserve Gameplay context on stack");
        RequireNear(move_action->GetValue().AsAxis2D().x, 0.0f, 1e-4f, "Blocking PauseMenu must reset Move to neutral");
        Require(!fire_action->GetValue().AsButton(), "Blocking PauseMenu must reset Fire to neutral");

        // Mouse capture cancellation via element destruction & WindowLostFocusEvent.
        UI::Widget *pause_widget = svc->GetWidget(pause);
        UI::UIElement *slider_el = svc->FindElementByName(pause, "VolumeSlider");
        Require(pause_widget != nullptr && slider_el != nullptr, "Slider must exist");
        const Vector4f sr = slider_el->GetArrangeRect();
        const Vector2f slider_win = pause_widget->LocalToWindowPosition({sr.x + sr.z * 0.5f, sr.y + sr.w * 0.5f});
        SendSyntheticMouseMove(app, slider_win);
        MouseButtonPressedEvent down_evt(kLBUTTON);
        down_evt._window = &app.GetWindow();
        app.DispatchEvent(down_evt);
        Require(ui_mgr->_capture_target == slider_el, "Pressing Slider must capture mouse");

        WindowLostFocusEvent lost_focus;
        lost_focus._window = &app.GetWindow();
        app.DispatchEvent(lost_focus);
        Require(ui_mgr->_capture_target == nullptr, "WindowLostFocusEvent must cancel mouse capture");
        WindowFocusEvent focus_back;
        focus_back._window = &app.GetWindow();
        app.DispatchEvent(focus_back);

        // Re-capture on ResumeButton and destroy widget synchronously -> capture must clear safely.
        UI::UIElement *resume_el = svc->FindElementByName(pause, "ResumeButton");
        const Vector4f rr = resume_el->GetArrangeRect();
        const Vector2f resume_win = pause_widget->LocalToWindowPosition({rr.x + rr.z * 0.5f, rr.y + rr.w * 0.5f});
        SendSyntheticMouseMove(app, resume_win);
        MouseButtonPressedEvent down_resume(kLBUTTON);
        down_resume._window = &app.GetWindow();
        app.DispatchEvent(down_resume);
        Require(ui_mgr->_capture_target == resume_el, "Pressing ResumeButton must capture mouse");
        svc->DestroyWidget(pause);
        Require(ui_mgr->_capture_target == nullptr, "Destroying captured widget must clear mouse capture");

        // Closing blocking menu restores gameplay Move/Fire.
        Require(!svc->IsGameplayInputBlocked(), "Closing blocking widget must unblock gameplay");
        app.TickInput(1.0f / 60.0f);
        RequireNear(move_action->GetValue().AsAxis2D().x, 0.85f, 0.05f, "Restored Gameplay Move after PauseMenu close");
        Require(fire_action->GetValue().AsButton(), "Restored Gameplay Fire after PauseMenu close");

        gamepad->ClearSimulatedState();
        gamepad->SetSimulatedEnabled(false);
        input_sys.RemoveAllContexts();
        svc->DestroyWidget(hud);
        std::cout << "Blocking context shielding, context preservation, capture cleanup & restore PASS\n";
    }

    void CheckKeyboardGamepadNavAndFocusScope(GameUIScalingSmokeApp &app, Render::Camera &camera,
                                              GameUIScalingSmokePipeline &pipeline, const std::filesystem::path &capture_dir)
    {
        auto *svc = UI::GameUIService::Get();
        auto *ui_mgr = UI::UIManager::Get();
        pipeline.SetWindowPresentation(true);
        WindowFocusEvent gain_focus;
        gain_focus._window = &app.GetWindow();
        app.DispatchEvent(gain_focus);
        TickUIFrame(app, camera, 1280u, 720u);

        auto hud_asset = CreateAnchoredHudAsset();
        UI::GameUIHandle hud = svc->CreateWidget(hud_asset, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);

        auto pause_asset = CreatePauseMenuAsset();
        UI::GameUIHandle pause = svc->CreateWidget(pause_asset, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kScreen);
        if (UI::UIElement *disabled_el = svc->FindElementByName(pause, "DisabledButton"))
            disabled_el->SetInteractiveEnabled(false);
        TickUIFrame(app, camera, 1280u, 720u);

        // Give HUD pause button initial focus, then verify PauseMenu creates its own Focus Scope and restores HUD focus on close.
        Require(svc->FocusElementByName(hud, "PauseButton"), "Focus HUD PauseButton");
        Require(svc->FocusElementByName(pause, "ResumeButton"), "Focus PauseMenu ResumeButton");

        UI::UIElement *resume = svc->FindElementByName(pause, "ResumeButton");
        UI::UIElement *slider = svc->FindElementByName(pause, "VolumeSlider");
        UI::UIElement *quit = svc->FindElementByName(pause, "QuitButton");
        UI::UIElement *pause_hud_btn = svc->FindElementByName(hud, "PauseButton");
        UI::Widget *pause_widget = svc->GetWidget(pause);
        Require(resume && slider && quit && pause_hud_btn && pause_widget, "Navigation targets must exist");

        // Focused != Hovered: hovering QuitButton must not move focus, focusing Resume must not set IsHovered().
        const Vector4f qr = quit->GetArrangeRect();
        SendSyntheticMouseMove(app, pause_widget->LocalToWindowPosition({qr.x + qr.z * 0.5f, qr.y + qr.w * 0.5f}));
        Require(quit->IsHovered() && !resume->IsHovered() && svc->GetFocusedGameElement() == resume,
                "Hovering Quit must keep Focus on Resume and not fake hover on Resume");

        // Tab skips DisabledButton and HiddenButton: Resume -> Slider -> Quit -> Resume.
        SendSyntheticKeyPress(app, kTAB);
        Require(svc->GetFocusedGameElement() == slider && ui_mgr->IsFocusVisible(),
                "Tab must step from Resume to VolumeSlider (skipping DisabledButton)");
        SendSyntheticKeyPress(app, kTAB);
        Require(svc->GetFocusedGameElement() == quit, "Tab must step from VolumeSlider to QuitButton (skipping HiddenButton)");
        SendSyntheticKeyPress(app, kTAB);
        Require(svc->GetFocusedGameElement() == resume, "Tab must wrap from QuitButton to ResumeButton");

        // Shift+Tab steps backward: Resume -> Quit -> Slider -> Resume.
        {
            KeyPressedEvent shift_down(kLSHIFT, 0);
            shift_down._window = &app.GetWindow();
            app.DispatchEvent(shift_down);
            app.TickBeginFrame();
            SendSyntheticKeyPress(app, kTAB);
            Require(svc->GetFocusedGameElement() == quit, "Shift+Tab must wrap backward from Resume to QuitButton");
            SendSyntheticKeyPress(app, kTAB);
            Require(svc->GetFocusedGameElement() == slider, "Shift+Tab must step backward from Quit to VolumeSlider");
            SendSyntheticKeyPress(app, kTAB);
            Require(svc->GetFocusedGameElement() == resume, "Shift+Tab must step backward from VolumeSlider to ResumeButton");
            KeyReleasedEvent shift_up(kLSHIFT);
            shift_up._window = &app.GetWindow();
            app.DispatchEvent(shift_up);
            app.TickBeginFrame();
        }

        // Arrow Down / Up and Slider Left / Right adjustment.
        SendSyntheticKeyPress(app, kDOWN);
        Require(svc->GetFocusedGameElement() == slider, "Down arrow must move from Resume to Slider");
        auto *slider_ctrl = slider->As<UI::Slider>();
        const f32 before_slider = slider_ctrl->GetValue();
        SendSyntheticKeyPress(app, kRIGHT);
        Require(slider_ctrl->GetValue() > before_slider, "Right arrow on focused Slider must increment value");
        SendSyntheticKeyPress(app, kUP);
        Require(svc->GetFocusedGameElement() == resume, "Up arrow must return from Slider to Resume");

        // Capture focused PauseMenu PNG for visual verification of visible focus ring.
        TickUIFrame(app, camera, 1280u, 720u);
        CaptureGameViewPng(pipeline.GetGameViewTarget(), capture_dir, "pause_menu_focused_1280x720");

        // Enter submit triggers Button::on_click.
        UI::GameUIElementHandle resume_handle = svc->FindElementHandleByName(pause, "ResumeButton");
        Require(resume_handle.IsValid(), "ResumeButton handle must resolve");
        u32 resume_clicks = 0u;
        u32 cancel_count = 0u;
        svc->GetButtonClickView(resume_handle).Subscribe([&]() { ++resume_clicks; });
        svc->GetWidgetCancelView(pause).Subscribe([&]() { ++cancel_count; svc->ShowWidget(pause, false); });
        SendSyntheticKeyPress(app, kRETURN);
        Require(resume_clicks == 1u, "Enter key must Submit focused ResumeButton");

        // Popup focus restoration test.
        auto popup_root = MakeRef<UI::Canvas>();
        popup_root->Name("SmokePopup");
        popup_root->GetSlot()->Size({120.0f, 80.0f});
        auto *popup_btn = popup_root->AddChild<UI::Button>("PopupButton");
        popup_btn->SetText("OK");
        ui_mgr->ShowPopupAt(100.0f, 100.0f, popup_root, nullptr, &app.GetWindow(), false, false);
        ui_mgr->SetFocus(popup_btn);
        Require(ui_mgr->GetFocusedElement() == popup_btn, "Popup child must receive focus");
        ui_mgr->HidePopup();
        Require(ui_mgr->GetFocusedElement() == resume, "Closing UIManager popup must restore prior focused element");

        // Gamepad simulated D-pad / LeftStick hold-repeat + Submit + Cancel.
        InputSystem &input_sys = app.GetInputSystem();
        auto *gamepad = dynamic_cast<GamepadDevice *>(input_sys.FindDeviceByType(EInputDeviceType::kGamepad));
        Require(gamepad != nullptr, "GamepadDevice required for Gamepad UI navigation");
        gamepad->SetSimulatedEnabled(true);
        gamepad->ClearSimulatedState();

        gamepad->SetSimulatedButton(EGamepadControl::kDpadDown, true);
        app.TickInput(1.0f / 60.0f);
        Require(svc->GetFocusedGameElement() == slider, "Gamepad DPadDown must move focus to Slider");
        Require(InputRouteState::Get().IsConsumed(InputChannel::kGamepad), "Gamepad navigation must consume kGamepad");

        gamepad->SetSimulatedButton(EGamepadControl::kDpadDown, false);
        app.TickInput(1.0f / 60.0f);

        // Push LeftStick down: Slider -> Quit, and confirm directional nav stops cleanly at the bottom edge.
        gamepad->SetSimulatedAxis(EGamepadControl::kLeftStickY, -0.9f);
        app.TickInput(0.02f);
        Require(svc->GetFocusedGameElement() == quit, "LeftStick initial push must move Slider -> Quit");
        app.TickInput(0.45f);
        Require(svc->GetFocusedGameElement() == quit, "Directional Down at bottom edge must stay on QuitButton");

        // Hold LeftStick up across initial delay (0.40s): initial push Quit -> Slider, repeat Slider -> Resume.
        gamepad->SetSimulatedAxis(EGamepadControl::kLeftStickY, 0.9f);
        app.TickInput(0.02f);
        Require(svc->GetFocusedGameElement() == slider, "LeftStickUp initial push must move Quit -> Slider");
        app.TickInput(0.45f);
        Require(svc->GetFocusedGameElement() == resume, "LeftStickUp hold repeat must advance Slider -> Resume");
        gamepad->SetSimulatedAxis(EGamepadControl::kLeftStickY, 0.0f);
        app.TickInput(0.02f);

        // Gamepad South -> Submit -> ResumeButton click #2.
        gamepad->SetSimulatedButton(EGamepadControl::kButtonSouth, true);
        app.TickInput(0.02f);
        Require(resume_clicks == 2u, "Gamepad button_south must trigger UI_Submit on focused ResumeButton");
        gamepad->SetSimulatedButton(EGamepadControl::kButtonSouth, false);
        app.TickInput(0.02f);

        // Gamepad East -> Cancel -> hides PauseMenu & restores HUD focus scope (PauseButton).
        gamepad->SetSimulatedButton(EGamepadControl::kButtonEast, true);
        app.TickInput(0.02f);
        Require(cancel_count == 1u && !svc->IsWidgetVisible(pause),
                "Gamepad button_east must trigger UI_Cancel and close PauseMenu");
        gamepad->SetSimulatedButton(EGamepadControl::kButtonEast, false);
        gamepad->ClearSimulatedState();
        gamepad->SetSimulatedEnabled(false);

        // Keyboard Esc Cancel when re-shown.
        svc->ShowWidget(pause, true);
        Require(svc->IsWidgetVisible(pause), "PauseMenu re-shown");
        SendSyntheticKeyPress(app, kESCAPE);
        Require(cancel_count == 2u && !svc->IsWidgetVisible(pause), "Esc key must trigger UI_Cancel on PauseMenu");

        svc->DestroyWidget(pause);
        svc->DestroyWidget(hud);
        std::cout << "Keyboard/Gamepad Navigation, Focus Scope, UIManager Popup restore, Submit & Cancel PASS\n";
    }
} // namespace

int wmain(int argc, wchar_t **argv)
{
    if (argc < 3 || argc > 5 || (argc == 5 && std::wstring(argv[4]) != L"--m3-input-cleanup-only"))
    {
        return 2;
    }
    const bool m3_input_cleanup_only = argc == 5;
    const std::filesystem::path artifact_root =
        argc >= 4 ? std::filesystem::path(argv[3]) : std::filesystem::path(L"F:/AiluEngine/TestArtifacts/GameUI/m3");
    const std::filesystem::path capture_dir = artifact_root / "captures";

    LogMgr::Init();
    InstallCrashHandler();
    Application::SetEngineConfigPath(argv[2]);
    GameUIScalingSmokeApp app;
    ApplicationInitContext init;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    init._project_file_path = argv[1];
    init._enable_audio = false;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 1280;
    desc._window_height = desc._gameview_height = 720;
    if (app.Initialize(desc, init) != 0)
        return 3;
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    Input::SetupPlatformInput(MakeScope<SyntheticInputPlatform>());

    int result = 0;
    UI::UITheme theme = UI::UITheme::DefaultDark();
    UI::UIManager::Get()->SetTheme(&theme);
    Render::Camera camera(16.0f / 9.0f, 0.1f, 100.0f);
    camera.OutputSize(1280u, 720u);
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = &camera;
    auto pipeline = MakeScope<GameUIScalingSmokePipeline>();
    Render::RenderPipeline::Register(pipeline.get());
    auto scene = MakeRef<SceneManagement::Scene>("GameUIInputScalingSmoke");
    SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
    for (auto *feature : pipeline->GetRenderer()->GetFeatures())
        feature->SetActive(false);

    try
    {
        if (!m3_input_cleanup_only)
        {
            std::cout << "[stage 1] Resolution & DPI matrix..." << std::endl;
            CheckResolutionAndDpiMatrix(app, camera, *pipeline, capture_dir);
            std::cout << "[stage 2] Editor GameView sub-rect routing..." << std::endl;
            CheckEditorGameViewSubRectRouting(app, camera, *pipeline);
            CheckProducedGameViewConsistency(app, camera, *pipeline);
        }
        else
        {
            std::cout << "M3 focused mode: reuse unaffected M2 resolution/DPI/sub-rect evidence; run cleanup and focus routes only\n";
        }
        std::cout << "[stage 3] Blocking shield & capture cleanup..." << std::endl;
        CheckBlockingInputShieldAndCaptureCleanup(app, camera, *pipeline);
        std::cout << "[stage 4] Keyboard/Gamepad navigation & Focus Scope..." << std::endl;
        CheckKeyboardGamepadNavAndFocusScope(app, camera, *pipeline, capture_dir);
        std::cout << "GameUIInputScalingSmoke PASSED" << std::endl;
    }
    catch (const std::exception &error)
    {
        std::cerr << "GameUIInputScalingSmoke FAILED: " << error.what() << '\n';
        result = 1;
    }

    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
    scene.reset();
    pipeline.reset();
    Render::RenderPipeline::Register(nullptr);
    UI::UIManager::Get()->SetTheme(nullptr);
    app.Finalize();
    return result;
}
