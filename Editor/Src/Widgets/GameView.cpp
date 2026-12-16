#include "Widgets/RenderView.h"
#include "EditorApp.h"
#include "Common/EditorTheme.h"
#include "Dock/DockManager.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Render/Camera.h"
#include "Render/RenderPipeline.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/GameUI.h"
#include "UI/Widget.h"
#include "UI/UIFramework.h"
#include "Framework/Common/Input.h"
#include <cmath>
#include <charconv>
#include <format>

namespace Ailu::Editor
{
    using namespace UI;
    using Render::Camera;
    namespace
    {
        constexpr f32 kToolbarHeight = 32.0f;
        constexpr f32 kStatusHeight = 24.0f;
        class GameViewImage final : public Image
        {
        public:
            std::function<void()> _on_arranged;
        private:
            void PostArrange() override
            {
                if (_on_arranged)
                    _on_arranged();
            }
        };
        const Vector<String> kResolutionLabels = {"Free Aspect", "16:9", "21:9", "4:3", "9:16", "1920x1080", "2400x1080",
                                                   "2560x1440", "3840x2160", "Custom"};
        const Vector2UInt kAspectPresets[] = {{16u, 9u}, {21u, 9u}, {4u, 3u}, {9u, 16u}};
        const Vector2UInt kResolutionPresets[] = {{1920u, 1080u}, {2400u, 1080u}, {2560u, 1440u}, {3840u, 2160u}};
        constexpr f32 kZoomPresets[] = {0.25f, 0.5f, 1.0f, 2.0f};
    }
    GameView::GameView()
    {
        SetTitle("GameView");
        _preview_canvas = _view_canvas->AddChild<Canvas>();
        _preview_canvas->SetClipChildren(true);
        _preview_canvas->SetWantsMouseEvents(true);
        _preview_canvas->Name("GameViewPreviewCanvas");
        _view_canvas->RemoveChild(_source);
        _source = _preview_canvas->AddChild<GameViewImage>();
        _source->Name("RenderViewportImage");
        _source->SetHitTestVisible(false);
        static_cast<GameViewImage *>(_source)->_on_arranged = [this]() { UpdateGameUIHost(_host_active); };
        BuildToolbar();
        LoadPreviewSettings();
        _preview_canvas->OnMouseDown() += [this](UIEvent &event)
        {
            if (event._key_code != kMBUTTON)
                return;
            _is_panning = true;
            _pan_last_mouse = event._mouse_position;
            event._is_handled = true;
        };
        _preview_canvas->OnMouseMove() += [this](UIEvent &event)
        {
            if (!_is_panning || UIManager::Get()->_capture_target != _preview_canvas)
                return;
            const Vector2f delta = event._mouse_position - _pan_last_mouse;
            _pan_last_mouse = event._mouse_position;
            if (!_preview_settings._fit_to_window && (delta.x != 0.0f || delta.y != 0.0f))
            {
                _preview_settings._pan += delta;
                UpdatePreviewLayout();
            }
            event._is_handled = true;
        };
        _preview_canvas->OnMouseUp() += [this](UIEvent &event)
        {
            if (!_is_panning || event._key_code != kMBUTTON)
                return;
            _is_panning = false;
            event._is_handled = true;
        };
        _preview_canvas->OnMouseScroll() += [this](UIEvent &event)
        {
            if (event._scroll_delta == 0.0f)
                return;
            const f32 old_zoom = _preview_layout._preview_scale;
            if (old_zoom <= 0.0f || _preview_layout._image_rect.z <= 0.0f || _preview_layout._image_rect.w <= 0.0f)
                return;
            constexpr f32 kWheelDelta = 120.0f;
            const f32 wheel_steps = std::clamp(event._scroll_delta / kWheelDelta, -8.0f, 8.0f);
            const f32 new_zoom = std::clamp(old_zoom * std::pow(1.1f, wheel_steps), 0.1f, 4.0f);
            const f32 ratio = new_zoom / old_zoom;
            const Vector4f canvas_rect = _preview_canvas->GetContentRect();
            const Vector2f content_center = canvas_rect.xy + canvas_rect.zw * 0.5f;
            const Vector2f image_center_old = canvas_rect.xy + (_preview_layout._image_rect.xy - _preview_layout._content_rect.xy) +
                                              _preview_layout._image_rect.zw * 0.5f;
            const Vector2f current_pan = image_center_old - content_center;
            _preview_settings._fit_to_window = false;
            _preview_settings._zoom = new_zoom;
            _preview_settings._pan = current_pan + (event._mouse_position - image_center_old) * (1.0f - ratio);
            SyncToolbarControls();
            UpdatePreviewLayout();
            SavePreviewSettings();
            event._is_handled = true;
        };
        _preview_canvas->OnMouseDoubleClick() += [this](UIEvent &event)
        {
            if (event._key_code != kMBUTTON)
                return;
            _preview_settings._fit_to_window = true;
            _preview_settings._pan = Vector2f::kZero;
            SyncToolbarControls();
            UpdatePreviewLayout();
            SavePreviewSettings();
            event._is_handled = true;
        };
        _status_text = _view_canvas->AddChild<Text>();
        _status_text->Name("GameViewStatus");
        _status_text->SetFontRole(EUIFontRole::kMonospace);
        _status_text->FontSize(11.5f);
        _no_main_camera_text = _view_canvas->AddChild<Text>("no main camera");
        _no_main_camera_text->FontSize(18.0f);
        _no_main_camera_text->GetSlotAs<CanvasSlot>().Anchor({0.5f, 0.5f}).Position(Vector2f::kZero)
            .SizeToContent(true).Alignment(EAlignment::kCenter, EAlignment::kCenter);
    }
    GameView::~GameView()
    {
        static_cast<GameViewImage *>(_source)->_on_arranged = {};
        SavePreviewSettings();
        if (auto *game_ui = GameUIService::Get())
            game_ui->ClearEditorGameViewHost(ContentWidget());
    }
    void GameView::BuildToolbar()
    {
        _toolbar_scroll = _view_canvas->AddChild<ScrollView>();
        _toolbar = _toolbar_scroll->AddChild<HorizontalBox>();
        _toolbar->GetSlotAs<LinearSlot>().Size({594.0f, 26.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
        _toolbar->Name("GameViewToolbar");
        _resolution_dropdown = _toolbar->AddChild<Dropdown>(kResolutionLabels);
        _resolution_dropdown->Name("GameViewResolution");
        _resolution_dropdown->GetSlotAs<LinearSlot>().Size({150.0f, 26.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
        _resolution_dropdown->SetSelectedIndex(0, false);
        _resolution_dropdown->_on_selected_changed += [this](i32 index)
        {
            _preview_settings._resolution_mode = index == 0 ? EGameViewResolutionMode::kFreeAspect :
                index < 5 ? EGameViewResolutionMode::kFixedAspect : EGameViewResolutionMode::kFixedResolution;
            if (index > 0 && index < 5)
                _preview_settings._aspect_ratio = kAspectPresets[index - 1];
            else if (index >= 5 && index < 9)
                _preview_settings._resolution = kResolutionPresets[index - 5];
            _custom_width->SetContent(std::to_string(_preview_settings._resolution.x), false);
            _custom_height->SetContent(std::to_string(_preview_settings._resolution.y), false);
            _resolution_error = false;
            _force_output_commit = true;
            UpdatePreviewLayout();
            SavePreviewSettings();
        };
        _custom_width = _toolbar->AddChild<InputBlock>("1920");
        _custom_height = _toolbar->AddChild<InputBlock>("1080");
        for (auto *input : {_custom_width, _custom_height})
        {
            input->SetIntegerMode();
            input->GetSlotAs<LinearSlot>().Size({56.0f, 24.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
            input->OnSubmit() += [this](UIEvent &) { CommitCustomResolution(); };
        }
        _custom_width->Name("GameViewCustomWidth");
        _custom_height->Name("GameViewCustomHeight");
        auto *apply = _toolbar->AddChild<Button>("Apply");
        apply->Name("GameViewApplyResolution");
        apply->GetSlotAs<LinearSlot>().Size({52.0f, 26.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
        apply->OnMouseClick() += [this](UIEvent &) { CommitCustomResolution(); };
        _zoom_dropdown = _toolbar->AddChild<Dropdown>(Vector<String>{"Fit", "25%", "50%", "100%", "200%"});
        _zoom_dropdown->Name("GameViewZoom");
        _zoom_dropdown->GetSlotAs<LinearSlot>().Size({76.0f, 26.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
        _zoom_dropdown->SetSelectedIndex(0, false);
        _zoom_dropdown->_on_selected_changed += [this](i32 index)
        {
            _preview_settings._fit_to_window = index == 0;
            if (index >= 1 && index <= 4)
                _preview_settings._zoom = kZoomPresets[index - 1];
            _preview_settings._pan = Vector2f::kZero;
            UpdatePreviewLayout();
            SavePreviewSettings();
        };
        auto *reset = _toolbar->AddChild<Button>("Reset");
        reset->GetSlotAs<LinearSlot>().Size({52.0f, 26.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
        reset->OnMouseClick() += [this](UIEvent &)
        {
            _preview_settings._fit_to_window = true;
            _preview_settings._pan = Vector2f::kZero;
            _zoom_dropdown->SetSelectedIndex(0, false);
            UpdatePreviewLayout();
            SavePreviewSettings();
        };
        auto *rotate = _toolbar->AddChild<Button>("Rotate");
        rotate->Name("GameViewRotate");
        rotate->GetSlotAs<LinearSlot>().Size({56.0f, 26.0f}).SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed);
        rotate->OnMouseClick() += [this](UIEvent &)
        {
            if (_preview_settings._resolution_mode == EGameViewResolutionMode::kFreeAspect)
                return;
            if (_preview_settings._resolution_mode == EGameViewResolutionMode::kFixedResolution)
                std::swap(_preview_settings._resolution.x, _preview_settings._resolution.y);
            else
                std::swap(_preview_settings._aspect_ratio.x, _preview_settings._aspect_ratio.y);
            _resolution_error = false;
            _force_output_commit = true;
            SyncToolbarControls();
            UpdatePreviewLayout();
            SavePreviewSettings();
        };
    }
    void GameView::SyncToolbarControls()
    {
        i32 res_index = -1;
        if (_preview_settings._resolution_mode == EGameViewResolutionMode::kFreeAspect)
        {
            res_index = 0;
        }
        else if (_preview_settings._resolution_mode == EGameViewResolutionMode::kFixedAspect)
        {
            for (i32 i = 0; i < 4; ++i)
            {
                if (kAspectPresets[i] == _preview_settings._aspect_ratio)
                {
                    res_index = i + 1;
                    break;
                }
            }
        }
        else
        {
            for (i32 i = 0; i < 4; ++i)
            {
                if (kResolutionPresets[i] == _preview_settings._resolution)
                {
                    res_index = i + 5;
                    break;
                }
            }
        }
        _resolution_dropdown->SetSelectedIndex(res_index, false);
        if (res_index < 0)
        {
            const auto size = _preview_settings._resolution_mode == EGameViewResolutionMode::kFixedResolution ?
                _preview_settings._resolution : _preview_settings._aspect_ratio;
            const char *sep = _preview_settings._resolution_mode == EGameViewResolutionMode::kFixedResolution ? "x" : ":";
            _resolution_dropdown->SetDisplayText(std::format("{}{}{}", size.x, sep, size.y));
        }
        _custom_width->SetContent(std::to_string(_preview_settings._resolution.x), false);
        _custom_height->SetContent(std::to_string(_preview_settings._resolution.y), false);
        i32 zoom_index = _preview_settings._fit_to_window ? 0 : -1;
        if (zoom_index < 0)
        {
            for (i32 i = 0; i < 4; ++i)
            {
                if (std::abs(kZoomPresets[i] - _preview_settings._zoom) < 1e-4f)
                {
                    zoom_index = i + 1;
                    break;
                }
            }
        }
        _zoom_dropdown->SetSelectedIndex(zoom_index, false);
        if (zoom_index < 0)
            _zoom_dropdown->SetDisplayText(std::format("{:.0f}%", _preview_settings._zoom * 100.0f));
    }
    void GameView::LoadPreviewSettings()
    {
        const auto &config = EditorApp::GetEditor()->GetEditorConfig();
        if (config._game_view_mode <= 2u && IsGameViewOutputSizeValid(config._game_view_resolution) &&
            IsGameViewOutputSizeValid(config._game_view_aspect) && std::isfinite(config._game_view_zoom) &&
            config._game_view_zoom >= 0.1f && config._game_view_zoom <= 4.0f)
        {
            _preview_settings._resolution_mode = static_cast<EGameViewResolutionMode>(config._game_view_mode);
            _preview_settings._resolution = config._game_view_resolution;
            _preview_settings._aspect_ratio = config._game_view_aspect;
            _preview_settings._fit_to_window = config._game_view_fit;
            _preview_settings._zoom = config._game_view_zoom;
        }
        SyncToolbarControls();
    }
    void GameView::SavePreviewSettings()
    {
        auto &config = EditorApp::GetEditor()->GetEditorConfig();
        config._game_view_mode = static_cast<u32>(_preview_settings._resolution_mode);
        config._game_view_resolution = _preview_settings._resolution;
        config._game_view_aspect = _preview_settings._aspect_ratio;
        config._game_view_fit = _preview_settings._fit_to_window;
        config._game_view_zoom = _preview_settings._zoom;
    }
    void GameView::CommitCustomResolution()
    {
        Vector2UInt size;
        auto parse = [](const String &text, u32 &value)
        {
            const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
            return result.ec == std::errc{} && result.ptr == text.data() + text.size();
        };
        if (!parse(_custom_width->GetContent(), size.x) || !parse(_custom_height->GetContent(), size.y) || !IsGameViewOutputSizeValid(size))
        {
            _resolution_error = true;
            return;
        }
        _preview_settings._resolution = size;
        _preview_settings._resolution_mode = EGameViewResolutionMode::kFixedResolution;
        _resolution_error = false;
        _force_output_commit = true;
        SyncToolbarControls();
        UpdatePreviewLayout();
        SavePreviewSettings();
    }
    void GameView::LayoutSource(Vector2f content_size)
    {
        _content_size = content_size;
        UpdatePreviewLayout();
    }
    void GameView::UpdatePreviewLayout()
    {
        if (_toolbar == nullptr)
            return;
        _toolbar_scroll->GetSlotAs<CanvasSlot>().Position({0.0f, 0.0f}).Size({_content_size.x, kToolbarHeight});
        if (_status_text != nullptr)
            _status_text->GetSlotAs<CanvasSlot>().Position({4.0f, std::max(kToolbarHeight, _content_size.y - kStatusHeight)})
                .Size({std::max(0.0f, _content_size.x - 8.0f), kStatusHeight});
        const Vector4f content = {0.0f, kToolbarHeight, _content_size.x, std::max(0.0f, _content_size.y - kToolbarHeight - kStatusHeight)};
        _preview_layout = CalculateGameViewPreviewLayout(_preview_settings, content, _displayed_output_size);
        _preview_settings._pan = _preview_settings._fit_to_window ? Vector2f::kZero :
            ClampGameViewPan(_preview_settings._pan, _preview_layout._image_rect.zw, content.zw);
        _preview_canvas->GetSlotAs<CanvasSlot>().Position(content.xy).Size(content.zw);
        _source->GetSlotAs<CanvasSlot>().Position(_preview_layout._image_rect.xy - content.xy).Size(_preview_layout._image_rect.zw);
    }
    void GameView::UpdateCameraOutputSize(Camera &camera, f32 dt)
    {
        const auto requested = ResolveGameViewOutputSize(_preview_settings, _preview_layout._content_rect.zw);
        if (requested != _requested_output_size)
        {
            _requested_output_size = requested;
            _resize_stable_time = 0.0f;
        }
        else
            _resize_stable_time += std::max(0.0f, dt);
        if (!IsGameViewOutputSizeValid(_requested_output_size))
            return;
        const bool new_camera = _camera_identity != camera.RuntimeId();
        const bool immediate = new_camera || _committed_output_size == Vector2UInt::kZero || _force_output_commit ||
                               _preview_settings._resolution_mode == EGameViewResolutionMode::kFixedResolution;
        if (!immediate && _resize_stable_time < 0.15f)
            return;
        if (new_camera || _committed_output_size != _requested_output_size || camera.OutputSize() != _requested_output_size)
        {
            camera.OutputSize(static_cast<u16>(_requested_output_size.x), static_cast<u16>(_requested_output_size.y));
            camera.RecalculateMatrix(true);
            _committed_output_size = _requested_output_size;
            _camera_identity = camera.RuntimeId();
        }
        _force_output_commit = false;
    }
    void GameView::UpdateGameUIHost(bool active)
    {
        _host_active = active && !_is_panning;
        active = _host_active;
        auto *widget = ContentWidget();
        if (auto *game_ui = GameUIService::Get())
        {
            auto *window = widget != nullptr ? const_cast<Window *>(widget->InputWindow()) : nullptr;
            const bool focused = active && DockManager::Get().IsDockFocused(GameView::StaticType()->FullName());
            const Vector4f rect = _source->GetArrangeRect();
            const Vector4f clip = _preview_canvas->GetContentRect();
            const f32 left = std::max(rect.x, clip.x), top = std::max(rect.y, clip.y);
            const Vector4f visible = {left, top, std::max(0.0f, std::min(rect.x + rect.z, clip.x + clip.z) - left),
                                     std::max(0.0f, std::min(rect.y + rect.w, clip.y + clip.w) - top)};
            game_ui->SetEditorGameViewHost(window, widget, rect, active, focused, visible);
        }
    }
    void GameView::UpdateStatus(Camera *camera)
    {
        if (camera == nullptr)
        {
            _status_text->SetText("No main camera");
            return;
        }
        if (_resolution_error)
        {
            _status_text->SetText("Invalid resolution: each axis must be 1..4095");
            return;
        }
        const auto render_size = camera->RenderSize();
        const bool resizing = IsGameViewOutputSizeValid(_requested_output_size) &&
                              (_displayed_output_size != _requested_output_size || _committed_output_size != _requested_output_size);
        _status_text->SetText(std::format("Output {}x{}  Render {}x{}  Preview {:.0f}%{}", _displayed_output_size.x, _displayed_output_size.y,
            render_size.x, render_size.y, _preview_layout._preview_scale * 100.0f, resizing ? "  Resizing..." : ""));
    }
    void GameView::Update(f32 dt)
    {
        RenderView::Update(dt);
        if (_is_panning && UIManager::Get()->_capture_target != _preview_canvas)
            _is_panning = false;
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        auto *camera = scene != nullptr ? scene->FindMainCamera() : nullptr;
        const bool playing = Application::Get()._is_playing_mode;
        if (camera != nullptr)
            Camera::sCurrent = camera;
        else if (!playing)
            Camera::sCurrent = Camera::sScene;
        _source->SetVisible(camera != nullptr);
        _no_main_camera_text->SetVisible(camera == nullptr);
        if (camera == nullptr)
        {
            _camera_identity = 0u;
            _source->SetTexture(nullptr);
            _source_texture.reset();
            _displayed_output_size = Vector2UInt::kZero;
            UpdateGameUIHost(false);
            UpdateStatus(nullptr);
            return;
        }
        UpdateCameraOutputSize(*camera, dt);
        auto *game_ui = GameUIService::Get();
        const bool has_game_ui = game_ui != nullptr && game_ui->HasWidgets();
        const auto &produced = Render::RenderPipeline::Get().GetProducedGameViewOutput();
        Render::RenderTexture *display_target = produced._texture.get();
        if (display_target == nullptr)
            display_target = Render::RenderPipeline::Get().GetGameViewTarget();
        if (display_target != nullptr)
        {
            SetSource(display_target);
            _displayed_output_size = {display_target->Width(), display_target->Height()};
        }
        else
        {
            _source->SetTexture(nullptr);
            _source_texture.reset();
            _displayed_output_size = Vector2UInt::kZero;
        }
        const bool scene_matches = produced._texture != nullptr && scene != nullptr && produced._scene_identity == scene->ID();
        const bool camera_matches = produced._texture != nullptr && produced._camera_identity == camera->RuntimeId();
        const bool ui_matches = produced._texture != nullptr && produced._has_game_ui == has_game_ui;
        const Vector2f produced_size(static_cast<f32>(produced._extent.x), static_cast<f32>(produced._extent.y));
        const bool game_ui_layout_matches = !has_game_ui ||
            (NearbyEqual(game_ui->ViewContext()._size, produced_size) &&
             game_ui->ViewContext()._output == produced._texture.get());
        const bool output_ready = display_target != nullptr && scene_matches && camera_matches && ui_matches &&
                                  game_ui_layout_matches && _displayed_output_size == camera->OutputSize() &&
                                  _displayed_output_size == _requested_output_size;
        UpdatePreviewLayout();
        UpdateGameUIHost(playing && ContentWidget()->_visibility == EVisibility::kVisible && output_ready);
        UpdateStatus(camera);
    }
    void GameView::TickBackground(f32)
    {
        if (ContentWidget()->_visibility != EVisibility::kVisible)
        {
            _is_panning = false;
            if (UIManager::Get()->_capture_target == _preview_canvas)
                UIManager::Get()->ClearMouseCapture();
            UpdateGameUIHost(false);
            if (!Application::Get()._is_playing_mode)
                Camera::sCurrent = Camera::sScene;
        }
    }
}
