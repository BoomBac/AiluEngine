#include "Common/EditorTaskService.h"
#include "Widgets/EditorLayer.h"
#include "UI/Style/UITheme.h"
#include "Assets/AssetEditor.h"
#include "Widgets/EditorDebugImGuiPanels.h"
#include "EditorWidgetCache.h"
#include <cstdlib>
#include <filesystem>
#include "Widgets/EditorProgressPanel.h"
#include "Framework/Common/Allocator.hpp"
#include "Common/Selection.h"
#include "Common/EditorStyle.h"
#include "Common/EditorIconButton.h"
#include "EditorApp.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Render/Features/VolumetricClouds.h"
#include "Render/Features/RayTraceGI.h"
#include "Render/Features/VolumetricFog.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsContext.h"
#include "Render/GpuResource.h"
#include "Render/Camera.h"
#include "Render/Texture.h"
#include "Render/ShaderInterop.h"
#include "Render/RenderingData.h"
#include "UI/TextRenderer.h"
//#include <Framework/Common/Application.h>
#include <Objects/Type.h>


#include "Framework/Common/Input.h"
#include "Framework/Events/MouseEvent.h"

#include "Framework/Common/Profiler.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Color.h"
#include "Scene/Components/CameraComponents.h"

#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/UILayer.h"
#include "UI/UIRenderer.h"
#include "UI/Menu.h"
#include "UI/Widget.h"
#include "Widgets/FrameDebuggerWindow.h"
#include "Widgets/GraphicsAnalyzerWindow.h"
#include "Widgets/RenderGraphTextureWindow.h"
#include "Widgets/OutputWindow.h"
#include "Widgets/TerminalWindow.h"
#include "Widgets/EditorPreferencesWindow.h"
#include "Widgets/BuildWindow.h"
#include "Widgets/SceneStreamingWindow.h"
#include "Widgets/BlenderLinkWindow.h"
#include "Widgets/SceneSettingsWindow.h"
#include "Widgets/WeatherEditor.h"
#include "Widgets/PlaceActor.h"
#include "Editors/ProjectSettingsEditor.h"

#include "Objects/JsonArchive.h"

#include "Animation/Curve.hpp"
#include "Common/Undo.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Events/KeyEvent.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.h"
#include "Render/ImageCapture/ImageCaptureService.h"

#include "Widgets/UIAnimationDemo.h"
#include "Widgets/RenderView.h"
#include "Widgets/ResourceBrowser.h"

#include "Platform/Process.h"
//todo remove
#include "Render/RenderingStates.h"

#include "Graph/GraphEditorWindow.h"


namespace Ailu
{
    using namespace Render;
    namespace Editor
    {
        namespace fs = std::filesystem;
        namespace
        {
            const char *ThreadStatusToString(Core::EThreadStatus status)
            {
                switch (status)
                {
                    case Core::EThreadStatus::kNotStarted:
                        return "kNotStarted";
                    case Core::EThreadStatus::kRunning:
                        return "kRunning";
                    case Core::EThreadStatus::kIdle:
                        return "kIdle";
                    default:
                        return "kNotStarted";
                }
            }

            const wchar_t *GetPackagePlayerWorkflowPresetName()
            {
#ifdef _DEBUG
                return L"package-player-debug";
#else
                return L"package-player-release";
#endif
            }

            WString BuildPackagePlayerCommandLine()
            {
                WString command = L"cmd.exe /d /s /c \"cmake --workflow --preset ";
                command += GetPackagePlayerWorkflowPresetName();
                command += L"\"";
                return command;
            }

            bool IsTerminalTaskState(EEditorTaskState state)
            {
                return state == EEditorTaskState::kSucceeded || state == EEditorTaskState::kFailed ||
                       state == EEditorTaskState::kCanceled || state == EEditorTaskState::kLaunchFailed;
            }

            String FormatPackagePlayerStatus(const EditorTaskStatus &status)
            {
                switch (status._state)
                {
                    case EEditorTaskState::kStarting: return "package_player starting";
                    case EEditorTaskState::kRunning: return "package_player running";
                    case EEditorTaskState::kExitedDraining: return "package_player draining";
                    case EEditorTaskState::kCanceling: return "package_player canceling";
                    case EEditorTaskState::kSucceeded: return "package_player finished";
                    case EEditorTaskState::kCanceled: return "package_player canceled";
                    case EEditorTaskState::kLaunchFailed: return "package_player failed to start";
                    case EEditorTaskState::kFailed:
                    {
                        String result = "package_player failed";
                        if (status._has_exit_code)
                            result += " (exit=" + std::to_string(status._exit_code) + ")";
                        return result;
                    }
                    default: return "package_player queued";
                }
            }

            void OpenBuildWindow()
            {
                const auto type_name = BuildWindow::StaticType()->FullName();
                if (!DockManager::Get().ActivateDock(type_name) && !DockManager::Get().HasDock(type_name))
                    DockManager::Get().AddDock(MakeRef<BuildWindow>());
            }

        }// namespace

        using SceneManagement::SceneMgr;


        EditorLayer::EditorLayer() : EditorLayer("EditorLayer")
        {
        }

        EditorLayer::EditorLayer(const String &name) : Layer(name)
        {
            EditorDebugImGuiPanels::InitializeProfileWindow();

            _selection_changed_handle = Selection::on_selection_changed += [this]()
            {
                _selected_entity = Selection::FirstEntity();
                if (_selected_entity != ECS::kInvalidEntity)
                {
                    auto &r = SceneMgr::Get().ActiveScene()->GetRegister();
                    if (r.HasComponent<ECS::CCamera>(_selected_entity))
                        Camera::sSelected = &r.GetComponent<ECS::CCamera>(_selected_entity)->_camera;
                    else
                        Camera::sSelected = nullptr;
                }
                else
                {
                    Camera::sSelected = nullptr;
                }
            };
        }

        EditorLayer::~EditorLayer()
        {
            if (_selection_changed_handle != Delegate<>::kInvalidHandle)
            {
                Selection::on_selection_changed -= _selection_changed_handle;
                _selection_changed_handle = Delegate<>::kInvalidHandle;
            }
            if (_deferred_lighting_capture_session_id != 0u)
            {
                ImageCaptureService::Cancel(_deferred_lighting_capture_session_id);
                RenderGraphImageCaptureBridge::RemoveSelector(_deferred_lighting_capture_session_id);
            }
            EditorDebugImGuiPanels::ShutdownProfileWindow();
        }
        UI::Text *g_text = nullptr;
        static void FindFirstText(UI::Widget *w)
        {
            for (auto c: *w)
            {
                if (c->GetType() == UI::Text::StaticType())
                {
                    g_text = dynamic_cast<UI::Text *>(c.get());
                    break;
                }
            }
        }

        namespace
        {

            UI::Button *AddToolbarButton(UI::HorizontalBox *toolbar, const String &text, f32 width, EEditorIcon icon = EEditorIcon::None,
                                         f32 left_margin = 2.0f, f32 icon_size = 15.0f, f32 icon_left_padding = 8.0f,
                                         f32 icon_text_gap = 5.0f)
            {
                auto *button = toolbar->AddChild<EditorIconButton>(icon, text, icon == EEditorIcon::None ? 0.0f : icon_size,
                                                                 icon_left_padding, icon == EEditorIcon::None ? 0.0f : icon_text_gap);
                button->EnableToolbarFocusRing();
                button->Name("Toolbar" + text);
                button->SetStyleId("Editor.ToolbarButton");
                button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size({width, 26.0f})
                        .Margin({left_margin, 0.0f, 0.0f, 0.0f})
                        .CrossAlignment(UI::EAlignment::kCenter);
                return button;
            }

            UI::Border *AddToolbarSeparator(UI::HorizontalBox *toolbar, Vector<UI::Border *> &separators)
            {
                auto *separator = toolbar->AddChild<UI::Border>();
                separator->Thickness(0.0f);
                separator->_bg_color = g_editor_style._toolbar_border_color;
                separator->GetStyleOverride().SetBorderWidth({0.0f, 0.0f, 0.0f, 0.0f});
                separator->GetStyleOverride().SetBorderColor(Colors::kTransparent);
                UI::UIBrush background;
                background._type = UI::EUIBrushType::kColor;
                background._tint = g_editor_style._toolbar_border_color;
                separator->GetStyleOverride().SetBackground(background);
                separator->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size({1.0f, 18.0f})
                        .Margin({6.0f, 0.0f, 6.0f, 0.0f})
                        .CrossAlignment(UI::EAlignment::kCenter);
                separators.push_back(separator);
                return separator;
            }

            // Editor.* named styles are B1-only; Dark keeps its own default button visuals.
            void ApplyToolbarButtonStyle(UI::Button *button, const char *preferred, const char *fallback = nullptr)
            {
                if (button == nullptr) return;
                UI::UITheme *theme = UI::UIManager::Get()->GetTheme();
                UI::UIStyleId style_id;
                if (theme != nullptr)
                {
                    if (theme->FindButtonStyle(preferred) != nullptr)
                        style_id = preferred;
                    else if (fallback != nullptr && theme->FindButtonStyle(fallback) != nullptr)
                        style_id = fallback;
                }
                if (button->GetStyleId() != style_id)
                    button->SetStyleId(style_id);
            }

            bool SetColorIfChanged(Color &dst, const Color &src)
            {
                if (dst == src)
                    return false;
                dst = src;
                return true;
            }

            void ResizeWidgetRoot(const Ref<UI::Widget> &widget, Vector2f position, Vector2f size)
            {
                if (!widget || !widget->Root())
                    return;
                widget->SetPosition(position);
                widget->SetSize(size);
                auto *root = widget->Root();
                const Vector4f root_rect{0.0f, 0.0f, size.x, size.y};
                if (root->IsLayoutDirty() || root->IsTransformDirty() || !NearbyEqual(root->GetArrangeRect(), root_rect))
                    root->Arrange(0.0f, 0.0f, size.x, size.y);
            }
        }

        RenderView *render_view;
        void EditorLayer::OnAttach()
        {
            _resource_browser = MakeScope<ResourceBrowserState>();
            DockManager::Init();

            _main_widget = MakeRef<UI::Widget>();
            _main_widget->SetParent(&Application::Get().GetWindow());

            auto p = EditorApp::GetUserStateDirectory() / L"main_widget.json";
            if (!fs::is_regular_file(p))
                p = AssetSystem::GetResSysPath(EAssetDomain::kEditor,"UI/main_widget.json");
            JsonArchive ar;
            ar.Load(p);
            ar >> *_main_widget;
            FindFirstText(_main_widget.get());
            _file_changed_handle = dynamic_cast<EditorApp &>(Application::Get())._on_file_changed += [this](const fs::path &file)
            {
                const WString cur_path = PathUtils::FormatFilePath(file.wstring());
                if (PathUtils::GetFileName(cur_path) == L"main_widget")
                {
                    LOG_INFO(L"Reload widget {}", cur_path);
                    JsonArchive ar;
                    ar.Load(cur_path);
                    UI::UIManager::Get()->UnRegisterWidget(_main_widget.get());
                    _main_widget.reset();
                    _main_widget = MakeRef<UI::Widget>();
                    _main_widget->SetParent(&Application::Get().GetWindow());
                    _main_widget->BindOutput(RenderTexture::s_backbuffer, nullptr);
                    ar >> *_main_widget;
                    UI::UIManager::Get()->RegisterWidget(_main_widget);
                    FindFirstText(_main_widget.get());
                }
            };

            _progress_panel = MakeScope<EditorProgressPanel>(EditorApp::GetEditor()->GetProgressService());
            BuildEditorChrome();

            if (!DockManager::Get().HasDock("Ailu::Editor::PlaceActor"))
            {
                auto place_actor = MakeRef<PlaceActor>();
                place_actor->SetPosition({8.0f, g_editor_style._toolbar_height + 8.0f});
                DockManager::Get().AddDock(std::move(place_actor));
            }

            // Serialized layouts can replace constructor-created Widgets; reapply runtime-only policy afterwards.
            if (const char *cache_override = std::getenv("AILU_EDITOR_UI_TEXTURE_CACHE");
                cache_override != nullptr ? (cache_override[0] == '2' && cache_override[1] == '\0')
                                          : g_engine_config._enable_editor_widget_texture_cache)
                for (const auto &widget: UI::UIManager::Get()->_widgets)
                    if (IsTextureCacheCandidate(widget->Name()))
                        widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);

            auto *renderer = Render::RenderPipeline::Get().GetRenderer();
            renderer->AddFeature(&_pick);
            renderer->AddFeature(&_editor_debug);
            renderer->SetShadingMode(EShadingMode::kLit);
        }

        void EditorLayer::OnDetach()
        {
            _resource_browser.reset();
            auto *pipeline = Render::RenderPipeline::Instance();
            if (auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr)
            {
                renderer->RemoveFeature(&_pick);
                renderer->RemoveFeature(&_editor_debug);
            }
            if (Application::Instance() != nullptr &&
                _file_changed_handle != Delegate<const std::filesystem::path &>::kInvalidHandle)
            {
                dynamic_cast<EditorApp &>(Application::Get())._on_file_changed -= _file_changed_handle;
                _file_changed_handle = Delegate<const std::filesystem::path &>::kInvalidHandle;
            }
            _progress_panel.reset();
            if (_toolbar_widget && UI::UIManager::Get() != nullptr)
                UI::UIManager::Get()->UnRegisterWidget(_toolbar_widget.get());
            if (_status_bar_widget && UI::UIManager::Get() != nullptr)
                UI::UIManager::Get()->UnRegisterWidget(_status_bar_widget.get());
            if (_tool_rail_widget && UI::UIManager::Get() != nullptr)
                UI::UIManager::Get()->UnRegisterWidget(_tool_rail_widget.get());
            if (_main_widget && UI::UIManager::Get() != nullptr)
                UI::UIManager::Get()->UnRegisterWidget(_main_widget.get());
            _toolbar_widget.reset();
            _status_bar_widget.reset();
            _tool_rail_widget.reset();
            _tool_rail_border = nullptr;
            _tool_rail_top_strip = nullptr;
            _tool_rail_entries.clear();
            _toolbar_border = nullptr;
            _window_drag_area = nullptr;
            _maximize_button = nullptr;
            _toolbar_brand_mark = nullptr;
            _toolbar_menu_button = nullptr;
            _toolbar_open_scene_button = nullptr;
            _toolbar_save_scene_button = nullptr;
            _toolbar_project_button = nullptr;
            _toolbar_fps = nullptr;
            _toolbar_separators.clear();
            _play_button = nullptr;
            _pause_button = nullptr;
            _step_button = nullptr;
            _simulate_button = nullptr;
            _stop_button = nullptr;
            _status_bar_border = nullptr;
            _status_left_text = nullptr;
            _status_right_text = nullptr;
            DockManager::Shutdown();
            if (_main_widget != nullptr && EditorApp::GetEditor() != nullptr && EditorApp::GetEditor()->CanPersistWorkspace())
            {
                JsonArchive ar;
                ar << *_main_widget;
                auto p = EditorApp::GetUserStateDirectory() / L"main_widget.json";
                LOG_INFO("Save widget to {}", PathUtils::ToUtf8(p));
                ar.Save(p);
            }
            _main_widget.reset();
        }

        void EditorLayer::StartRenderGraphCapture(const String &pass_name, const String &resource_name,
                                                  u32 access_index, bool capture_output, u32 camera_ordinal,
                                                  const String &file_prefix, u32 frame_count)
        {
            if (_deferred_lighting_capture_session_id != 0u)
            {
                ImageCaptureService::Cancel(_deferred_lighting_capture_session_id);
                RenderGraphImageCaptureBridge::RemoveSelector(_deferred_lighting_capture_session_id);
                _deferred_lighting_capture_session_id = 0u;
            }

            if (frame_count == 0u)
            {
                _deferred_lighting_capture_status = "Image Capture: frame count must be greater than 0";
                return;
            }

            ImageCaptureSequenceDesc desc;
            desc._frame_count = frame_count;
            desc._frame_interval = 1u;
            desc._file_prefix = file_prefix.empty() ? String("capture") : file_prefix;
            desc._output_format = EImageCaptureOutputFormat::kPng;
            desc._output_directory = L"Saved/RenderCapture/AutoCapture";
            _deferred_lighting_capture_session_id = ImageCaptureService::BeginSequence(desc);
            if (_deferred_lighting_capture_session_id == 0u)
            {
                _deferred_lighting_capture_status = "Image Capture: failed to start";
                LOG_ERROR("[AutoCapture] BeginSequence failed for pass '{}'", pass_name);
                return;
            }

            RenderGraphCaptureSelector selector;
            selector._pass_name = pass_name;
            selector._pass_name_ordinal = 0u;
            selector._resource_name = resource_name;
            selector._input_access_index = access_index;
            selector._capture_output = capture_output;
            selector._camera_ordinal = camera_ordinal;
            RenderGraphImageCaptureBridge::SetSelector(_deferred_lighting_capture_session_id, std::move(selector));
            _deferred_lighting_capture_status = std::format(
                "Image Capture: armed session {} ({} -> {})",
                _deferred_lighting_capture_session_id, pass_name,
                resource_name.empty() ? String("<any>") : resource_name);
            LOG_INFO("[AutoCapture] armed session {} pass='{}' resource='{}' output={} frames={}",
                     _deferred_lighting_capture_session_id, pass_name,
                     resource_name.empty() ? String("<any>") : resource_name, capture_output, frame_count);
        }

        void EditorLayer::StartDeferredLightingCapture()
        {
            StartRenderGraphCapture("DeferredLightingPass", RenderResourceName::kCameraColorA, 0u, true,
                                    RenderPipeline::Get().HasPreviewCamera() ? 1u : 0u,
                                    "deferred_lighting",
                                    _deferred_lighting_capture_frame_count > 0
                                        ? static_cast<u32>(_deferred_lighting_capture_frame_count)
                                        : 0u);
        }

        void EditorLayer::UpdateAutoCapture()
        {
            if (_auto_capture_done)
                return;
            if (_auto_capture_frame < 0)
            {
                char buffer[32] = {};
                const DWORD length = GetEnvironmentVariableA("AILU_AUTOCAP_FRAME", buffer,
                                                             static_cast<DWORD>(sizeof(buffer)));
                _auto_capture_frame = (length > 0u && length < sizeof(buffer))
                    ? std::atoll(buffer) : -1;
                if (_auto_capture_frame < 0)
                {
                    _auto_capture_done = true;
                    return;
                }
                LOG_INFO("[AutoCapture] armed at tick {}", _auto_capture_frame);
                if (auto *editor = EditorApp::GetEditor())
                {
                    if (Camera *camera = editor->GetSceneCamera())
                    {
                        const Vector3f p = camera->Position();
                        const Quaternion &q = camera->Rotation();
                        LOG_INFO("[AutoCapture] camera pos=({},{},{}) rot=({},{},{},{})",
                                 p.x, p.y, p.z, q.x, q.y, q.z, q.w);
                    }
                }
            }

            ++_auto_capture_tick;
            // The capture is armed one frame ahead so that the deferred-lighting pass of the
            // requested tick is the one written out.
            if (_auto_capture_tick == _auto_capture_frame)
            {
                // 抓哪个 pass / 资源由环境变量决定，默认沿用延迟光照 pass。
                const auto read_env_string = [](const char *name, const String &fallback) -> String
                {
                    char buffer[256] = {};
                    const DWORD length = GetEnvironmentVariableA(name, buffer, static_cast<DWORD>(sizeof(buffer)));
                    return (length > 0u && length < sizeof(buffer)) ? String(buffer) : fallback;
                };
                const String pass_name = read_env_string("AILU_AUTOCAP_PASS", "DeferredLightingPass");
                const String resource_name = read_env_string("AILU_AUTOCAP_RESOURCE", String{});
                // 文件名里不能带空格，pass 名含空格时退回通用前缀。
                const String prefix = read_env_string("AILU_AUTOCAP_PREFIX",
                                                      pass_name.find(' ') == String::npos
                                                          ? pass_name
                                                          : String("capture"));
                // 一个 pass 可能有多个输出（RayTrace GI 就是 5 个），默认取第 0 个。
                char index_buffer[16] = {};
                const DWORD index_length = GetEnvironmentVariableA("AILU_AUTOCAP_ACCESS_INDEX", index_buffer,
                                                                   static_cast<DWORD>(sizeof(index_buffer)));
                const u32 access_index = (index_length > 0u && index_length < sizeof(index_buffer))
                                             ? static_cast<u32>(std::max(0, std::atoi(index_buffer)))
                                             : 0u;
                _deferred_lighting_capture_frame_count = 1;
                StartRenderGraphCapture(pass_name, resource_name, access_index, true,
                                        RenderPipeline::Get().HasPreviewCamera() ? 1u : 0u, prefix, 1u);
                LOG_INFO("[AutoCapture] capture requested at tick {} for pass '{}' output {}",
                         _auto_capture_tick, pass_name, access_index);
            }
            else if (_auto_capture_tick > _auto_capture_frame && _deferred_lighting_capture_session_id == 0u)
            {
                _auto_capture_done = true;
                LOG_INFO("[AutoCapture] done, closing editor");
                Application::Get().GetWindow().RequestClose();
            }
        }

        void EditorLayer::UpdateDeferredLightingCaptureStatus()
        {
            if (_deferred_lighting_capture_session_id == 0u)
                return;

            const ImageCaptureStatus status = ImageCaptureService::GetStatus(_deferred_lighting_capture_session_id);
            const char *state_name = "Unknown";
            switch (status._state)
            {
            case EImageCaptureState::kPending: state_name = "Pending"; break;
            case EImageCaptureState::kCapturing: state_name = "Capturing"; break;
            case EImageCaptureState::kFinalizing: state_name = "Finalizing"; break;
            case EImageCaptureState::kCompleted: state_name = "Completed"; break;
            case EImageCaptureState::kCancelled: state_name = "Cancelled"; break;
            case EImageCaptureState::kFailed: state_name = "Failed"; break;
            }

            _deferred_lighting_capture_status = std::format(
                "Image Capture: {} {}/{} submitted {}", state_name, status._completed_frame_count,
                status._requested_frame_count, status._submitted_frame_count);
            if (!status._error.empty())
                _deferred_lighting_capture_status += std::format(" | {}", status._error);

            if (status._state == EImageCaptureState::kCompleted || status._state == EImageCaptureState::kFailed ||
                status._state == EImageCaptureState::kCancelled)
            {
                RenderGraphImageCaptureBridge::RemoveSelector(_deferred_lighting_capture_session_id);
                _deferred_lighting_capture_session_id = 0u;
            }
        }

        void EditorLayer::OnEvent(Event &e)
        {
            // Restoring/destroying native hosts reenters the main WndProc during Dock lifetime transitions.
            if (!DockManager::IsInitialized())
                return;
            DockManager::Get().OnEvent(e);
            if (e.GetEventType() == EEventType::kWindowLostFocus ||
                (e.GetEventType() == EEventType::kKeyReleased &&
                 static_cast<KeyReleasedEvent &>(e).GetKeyCode() == EKey::kDELETE))
                _delete_key_held = false;
            if (e.GetEventType() == EEventType::kKeyPressed)
            {
                auto &key_e = static_cast<KeyPressedEvent &>(e);
                if (key_e.GetKeyCode() == EKey::kF11)
                {
                    LOG_INFO("Capture frame...");
                    g_pGfxContext->TakePixCapture();
                }
                if (key_e.GetKeyCode() == EKey::kS)
                {
                    if (Input::IsKeyDownAccurate(EKey::kCONTROL))
                    {
                        LOG_INFO("Save dirty assets...");
                        //只保存被修改过的 Asset，且在主线程直接序列化，避免 worker 线程修改正在编辑的 live Object。
                        if (SceneManagement::SceneMgr::Get().SaveAllScenes())
                            AssetSystem::Get().Authoring().SaveAllDirty();
                    }
                }
                if (key_e.GetKeyCode() == EKey::kZ)
                {
                    if (Input::IsKeyDownAccurate(EKey::kCONTROL))
                    {
                        if (Input::IsKeyDownAccurate(EKey::kSHIFT))
                        {
                            EditorCommandManager::Get().Redo();
                        }
                        else
                        {
                            EditorCommandManager::Get().Undo();
                        }
                    }
                }
                if (key_e.GetKeyCode() == EKey::kD)
                {
                    if (Input::IsKeyDownAccurate(EKey::kCONTROL))
                    {
                        List<ECS::Entity> new_entities;
                        for (auto e: Selection::SelectedEntities())
                        {
                            new_entities.push_back(SceneMgr::Get().ActiveScene()->DuplicateEntity(e));
                        }
                        Selection::RemoveSlection();
                        for (auto &e: new_entities)
                            Selection::AddSelection(e);
                    }
                }
                if (key_e.GetKeyCode() == EKey::kDELETE)
                {
                    // Text editing and modal widgets take priority. Do not delete multiple regions on key repeat.
                    const auto *focused = UI::UIManager::Get()
                        ? dynamic_cast<const UI::InputBlock *>(UI::UIManager::Get()->GetFocusedElement()) : nullptr;
                    if (e.Handled() || (focused && focused->IsEditing()) ||
                        (UI::UIManager::Get() && UI::UIManager::Get()->GetModalPopupWidget()))
                        return;
                    if (_delete_key_held)
                    {
                        e.SetHandled();
                        return;
                    }
                    _delete_key_held = true;
                    if (auto *view = dynamic_cast<SceneView *>(DockManager::Get().FindDockWindow(SceneView::StaticType()->FullName()));
                        view && view->TryDeleteSelectedCloudRegion())
                    {
                        e.SetHandled();
                        return;
                    }
                    auto *scene = SceneMgr::Get().ActiveScene();
                    if (scene && !SceneMgr::Get().IsPlaying() && !SceneMgr::Get().IsSimulating())
                    {
                        const auto &selected = Selection::SelectedEntities();
                        const Vector<ECS::Entity> to_delete(selected.begin(), selected.end());
                        DeleteEntitiesWithUndo(*scene, to_delete);
                    }
                    e.SetHandled();
                }
            }
        }
        void EditorLayer::OnUpdate(f32 dt)
        {
            PROFILE_BLOCK_CPU("EditorLayer::OnUpdate")
            if (!Input::IsKeyDownAccurate(EKey::kDELETE))
                _delete_key_held = false;
            MemoryDebugService::Get().Tick(dt);
            if (auto *task_service = EditorApp::GetEditor()->GetTaskService(); task_service != nullptr)
                task_service->Tick();
            UpdateEditorChrome(dt);
            UpdateDeferredLightingCaptureStatus();
            UpdateAutoCapture();
            DockManager::Get().Update(dt);
        }

        void EditorLayer::BuildEditorChrome()
        {
            _toolbar_widget = MakeRef<UI::Widget>();
            _toolbar_widget->SetParent(&Application::Get().GetWindow());
            _toolbar_widget->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
            _toolbar_widget->Name("EditorToolbar");


            if (const char *cache_override = std::getenv("AILU_EDITOR_UI_TEXTURE_CACHE"); cache_override != nullptr)
            {
                if ((cache_override[0] == '1' || cache_override[0] == '2') && cache_override[1] == '\0')
                    _toolbar_widget->SetTextureCacheMode(cache_override[0] == '1'
                        ? UI::EWidgetTextureCacheMode::kOpaqueTexture : UI::EWidgetTextureCacheMode::kTexture);
            }
            else if (g_engine_config._enable_editor_widget_texture_cache)
                _toolbar_widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);
            if (auto atlas = LoadEditorIconAtlas(); atlas != nullptr)
                _toolbar_widget->SetTextureCacheStaticImage(std::move(atlas));
            auto toolbar_border = MakeRef<UI::Border>();
            toolbar_border->_bg_color = g_editor_style._toolbar_bg_color;
            toolbar_border->_border_color = g_editor_style._toolbar_border_color;
            toolbar_border->Thickness({0.0f, 0.0f, 0.0f, 1.0f});
            {
                // Resolve-time base Border styles otherwise replace the shell colors when the editor
                // starts directly in a preset whose colors already match the constructor values.
                UI::UIBrush background;
                background._type = UI::EUIBrushType::kColor;
                background._tint = g_editor_style._toolbar_bg_color;
                toolbar_border->GetStyleOverride().SetBackground(background);
                toolbar_border->GetStyleOverride().SetBorderColor(g_editor_style._toolbar_border_color);
                toolbar_border->GetStyleOverride().SetBorderWidth({0.0f, 0.0f, 0.0f, 1.0f});
            }
            auto *toolbar_canvas = toolbar_border->AddChild<UI::Canvas>();
            auto *toolbar = toolbar_canvas->AddChild<UI::HorizontalBox>();
            _toolbar_left = toolbar;
            const bool has_brand_toolbar_style =
                UI::UIManager::Get()->GetTheme() != nullptr &&
                UI::UIManager::Get()->GetTheme()->FindButtonStyle("Editor.ToolbarBrand") != nullptr;
            auto *brand_mark = toolbar->AddChild<UI::Button>("A");
            _toolbar_brand_mark = brand_mark;
            brand_mark->SetStyleId(has_brand_toolbar_style ? "Editor.ToolbarBrand" : "Primary");
            brand_mark->GetStyleOverride().SetFontSize(14.0f);
            brand_mark->GetStyleOverride().SetFontRole(UI::EUIFontRole::kEmphasis);
            brand_mark->GetStyleOverride().SetPadding(UI::Padding(0.0f));
            brand_mark->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                .Size({26.0f, 26.0f}).Margin(UI::Padding(0.0f, 0.0f, 9.0f, 0.0f)).CrossAlignment(UI::EAlignment::kCenter);
            auto *brand = toolbar->AddChild<UI::Text>("AiluEngine");
            brand->SetFontRole(UI::EUIFontRole::kEmphasis);
            brand->FontSize(14.0f);
            brand->GetSlotAs<UI::LinearSlot>().Size({78.0f, 0}).SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                .Margin({0.0f, 0.0f, 10.0f, 0.0f}).CrossAlignment(UI::EAlignment::kCenter);
            AddToolbarSeparator(toolbar, _toolbar_separators);
            _toolbar_center = toolbar_canvas->AddChild<UI::HorizontalBox>();
            _toolbar_right = toolbar_canvas->AddChild<UI::HorizontalBox>();

            auto *menu_button = AddToolbarButton(toolbar, "Menu", 66.0f, EEditorIcon::Menu, 0.0f);
            _toolbar_menu_button = menu_button;
            menu_button->OnMouseClick() += [this, menu_button](UI::UIEvent &e)
            {
                Vector<UI::MenuEntry> scene_entries;
                scene_entries.push_back({"Open Scene", [this]()
                {
                    _editor_status_message = "Open Scene is not wired yet";
                    LOG_INFO("EditorToolbar: Open Scene clicked");
                }});
                scene_entries.push_back({"Save All Assets", [this]() { SaveAllAssets(); }});

                Vector<UI::MenuEntry> play_entries;
                play_entries.push_back({"Play", [this]()
                {
                    if (!Application::Get()._is_playing_mode)
                    {
                        Selection::RemoveSlection();
                        SceneMgr::Get().EnterPlayMode();
                        DockManager::Get().ActivateDock(GameView::StaticType()->FullName());
                        _editor_status_message = "Play mode";
                    }
                }});
                play_entries.push_back({"Pause / Resume 3D Physics", [this]()
                {
                    auto &scene_manager = SceneMgr::Get();
                    if (scene_manager.IsPlaying() || scene_manager.IsSimulating())
                    {
                        scene_manager.SetPhysics3DPaused(!scene_manager.IsPhysics3DPaused());
                        _editor_status_message = scene_manager.IsPhysics3DPaused() ? "3D physics paused" : "3D physics resumed";
                    }
                }});
                play_entries.push_back({"Stop", [this]()
                {
                    if (Application::Get()._is_playing_mode)
                    {
                        Selection::RemoveSlection();
                        SceneMgr::Get().ExitPlayMode();
                        DockManager::Get().ActivateDock(SceneView::StaticType()->FullName());
                        _editor_status_message = "Edit mode";
                    }
                }});

                Vector<UI::MenuEntry> entries;
                entries.push_back({"Scene", {}, false, std::move(scene_entries)});
                entries.push_back({"Play Mode", {}, false, std::move(play_entries)});
                Vector<UI::MenuEntry> window_entries;
                window_entries.push_back({"Output", [this]()
                {
                    const auto type_name = OutputWindow::StaticType()->FullName();
                    if (!DockManager::Get().ActivateDock(type_name) && !DockManager::Get().HasDock(type_name))
                        DockManager::Get().AddDock(MakeRef<OutputWindow>());
                }});
                window_entries.push_back({"Terminal", [this]()
                {
                    const auto type_name = TerminalWindow::StaticType()->FullName();
                    if (!DockManager::Get().ActivateDock(type_name) && !DockManager::Get().HasDock(type_name))
                        DockManager::Get().AddDock(MakeRef<TerminalWindow>());
                }});
                window_entries.push_back({"Editor Preferences", [this]()
                {
                    const auto type_name = EditorPreferencesWindow::StaticType()->FullName();
                    if (!DockManager::Get().ActivateDock(type_name) && !DockManager::Get().HasDock(type_name))
                        DockManager::Get().AddDock(MakeRef<EditorPreferencesWindow>());
                }});
                window_entries.push_back({"Build Profiles", []() { OpenBuildWindow(); }});
                window_entries.push_back({"Memory Insights", []() { DockManager::Get().EnsureDockVisible("Ailu::Editor::MemoryInsightsWindow"); }});
                window_entries.push_back({"Foliage", []() { DockManager::Get().EnsureDockVisible("Ailu::Editor::FoliageToolPanel"); }});
                window_entries.push_back({"Weather", []()
                {
                    if (!DockManager::Get().ActivateDock("Ailu::Editor::WeatherEditor") &&
                        !DockManager::Get().HasDock("Ailu.WeatherEditor"))
                        DockManager::Get().AddDock(MakeRef<WeatherEditor>());
                }});
                window_entries.push_back({"Scene Settings", []()
                {
                    if (!DockManager::Get().ActivateDock("Ailu::Editor::SceneSettingsWindow") &&
                        !DockManager::Get().HasDock("Ailu.SceneSettingsWindow"))
                        DockManager::Get().AddDock(MakeRef<SceneSettingsWindow>());
                }});
                window_entries.push_back({"Scene Streaming", []()
                {
                    if (!DockManager::Get().ActivateDock("Ailu::Editor::SceneStreamingWindow") &&
                        !DockManager::Get().HasDock("Ailu.SceneStreamingWindow"))
                        DockManager::Get().AddDock(MakeRef<SceneStreamingWindow>());
                }});
                Vector<UI::MenuEntry> plugin_entries;
                plugin_entries.push_back({"BlenderLink", []()
                {
                    if (!DockManager::Get().ActivateDock("Ailu::Editor::BlenderLinkWindow") &&
                        !DockManager::Get().HasDock("Ailu.BlenderLinkWindow"))
                        DockManager::Get().AddDock(MakeRef<BlenderLinkWindow>());
                }});
                window_entries.push_back({"Plugins", {}, false, std::move(plugin_entries)});
                window_entries.push_back({"Asset Doctor", []() { DockManager::Get().EnsureDockVisible("Ailu::Editor::AssetDoctorWindow"); }});
                window_entries.push_back({"Graphics Analyzer", []()
                {
                    DockManager::Get().EnsureDockVisible("Ailu::Editor::GraphicsAnalyzerWindow");
                }});
                Vector<UI::MenuEntry> legacy_graphics_entries;
                legacy_graphics_entries.push_back({"Frame Debugger", []()
                {
                    if (!DockManager::Get().ActivateDock("Ailu::Editor::FrameDebuggerWindow"))
                        DockManager::Get().AddDock(MakeRef<FrameDebuggerWindow>());
                }});
                legacy_graphics_entries.push_back({"Render Graph Textures", []()
                {
                    if (!DockManager::Get().ActivateDock("Ailu::Editor::RenderGraphTextureWindow") &&
                        !DockManager::Get().HasDock("Ailu.RenderGraphTextureWindow"))
                        DockManager::Get().AddDock(MakeRef<RenderGraphTextureWindow>());
                }});
                window_entries.push_back({"Legacy Graphics Tools", {}, false, std::move(legacy_graphics_entries)});
                window_entries.push_back({"Common Debug", [this]()
                {
                    _show_common_debug_window = !_show_common_debug_window;
                }});
                Vector<UI::MenuEntry> layout_entries;
                layout_entries.push_back({"Reset to B-1 Default (backup current)", [this]()
                {
                    if (DockManager::Get().RequestResetDefaultLayout())
                    {
                        _editor_status_message = "Reset Layout requested (previous layout will be backed up)";
                        LOG_INFO("EditorToolbar: reset layout requested");
                    }
                }});
                layout_entries.push_back({"Cancel", []() {}});
                window_entries.push_back({"Layout", {}, false, std::move(layout_entries)});
                entries.push_back({"Window", {}, false, std::move(window_entries)});
#ifdef _DEBUG
                entries.push_back({"Progress Demo", []() { EditorApp::GetEditor()->StartProgressDemo(); }});
                entries.push_back({"UI Animation Demo", []() { ShowUIAnimationDemo(); }});
                entries.push_back({"UI Style Animation Demo", []() { RunUIAnimationDemoAction("visual_show"); }});
#endif
                UI::Menu::ShowAt(menu_button, entries);
                e._is_handled = true;
            };

            auto *open_scene = AddToolbarButton(toolbar, "Open Scene", 78.0f);
            _toolbar_open_scene_button = open_scene;
            open_scene->SetInteractiveEnabled(false); // Existing Open action has no implementation.
            open_scene->OnMouseClick() += [this](UI::UIEvent &e)
            {
                _editor_status_message = "Open Scene is not wired yet";
                LOG_INFO("EditorToolbar: Open Scene clicked");
                e._is_handled = true;
            };

            auto *save_scene = AddToolbarButton(toolbar, "Save Scene", 80.0f);
            _toolbar_save_scene_button = save_scene;
            save_scene->OnMouseClick() += [this](UI::UIEvent &e)
            {
                SaveAllAssets();
                e._is_handled = true;
            };

            const bool has_outlined_toolbar_style =
                UI::UIManager::Get()->GetTheme() != nullptr &&
                UI::UIManager::Get()->GetTheme()->FindButtonStyle("Editor.ToolbarButtonOutlined") != nullptr;

            auto *play = AddToolbarButton(_toolbar_center, "Play", 78.0f, EEditorIcon::Play, 0.0f, 13.0f, 18.0f, 5.0f);
            _play_button = play;
            ApplyToolbarButtonStyle(play, "Editor.ToolbarPlay", "Primary");
            play->GetStyleOverride().SetFontRole(UI::EUIFontRole::kBody);
            play->OnMouseClick() += [this](UI::UIEvent &e)
            {
                if (!Application::Get()._is_playing_mode)
                {
                    // 运行时副本是新的 Scene 实例，清理旧句柄避免误选中另一 Scene 的实体。
                    Selection::RemoveSlection();
                    SceneMgr::Get().EnterPlayMode();
                    DockManager::Get().ActivateDock(GameView::StaticType()->FullName());
                    _editor_status_message = "Play mode";
                    LOG_INFO("EditorToolbar: enter play mode");
                }
                e._is_handled = true;
            };

            auto *pause = AddToolbarButton(_toolbar_center, "Pause", 68.0f, EEditorIcon::Pause, 6.0f);
            _pause_button = pause;
            if (has_outlined_toolbar_style)
                pause->SetStyleId("Editor.ToolbarButtonOutlined");
            pause->OnMouseClick() += [this](UI::UIEvent &e)
            {
                auto &scene_manager = SceneMgr::Get();
                if (scene_manager.IsPlaying() || scene_manager.IsSimulating())
                {
                    scene_manager.SetPhysics3DPaused(!scene_manager.IsPhysics3DPaused());
                    _editor_status_message = scene_manager.IsPhysics3DPaused() ? "3D physics paused" : "3D physics resumed";
                }
                e._is_handled = true;
            };

            _step_button = AddToolbarButton(_toolbar_center, "Step", 52.0f, EEditorIcon::None, 6.0f);
            ApplyToolbarButtonStyle(_step_button, "Editor.ToolbarButtonOutlined", "Editor.ToolbarButton");
            _step_button->OnMouseClick() += [](UI::UIEvent &e)
            {
                auto &scene_manager = SceneMgr::Get();
                if ((scene_manager.IsPlaying() || scene_manager.IsSimulating()) && scene_manager.IsPhysics3DPaused())
                    scene_manager.RequestPhysics3DStep();
                e._is_handled = true;
            };
            _simulate_button = AddToolbarButton(_toolbar_center, "Simulate", 84.0f, EEditorIcon::None, 6.0f);
            ApplyToolbarButtonStyle(_simulate_button, "Editor.ToolbarButtonOutlined", "Editor.ToolbarButton");
            _simulate_button->OnMouseClick() += [this](UI::UIEvent &e)
            {
                auto &scene_manager = SceneMgr::Get();
                if (!scene_manager.IsPlaying())
                {
                    // Simulate keeps the same Scene/entities, so selection and collider Gizmos remain valid.
                    if (scene_manager.IsSimulating()) scene_manager.ExitSimulateMode();
                    else scene_manager.EnterSimulateMode();
                    _editor_status_message = scene_manager.IsSimulating() ? "Simulate mode" : "Edit mode";
                }
                e._is_handled = true;
            };
            auto *stop = AddToolbarButton(_toolbar_center, "Stop", 66.0f, EEditorIcon::Stop, 6.0f);
            if (has_outlined_toolbar_style)
                stop->SetStyleId("Editor.ToolbarButtonOutlined");
            _stop_button = stop;
            stop->OnMouseClick() += [this](UI::UIEvent &e)
            {
                if (Application::Get()._is_playing_mode)
                {
                    Selection::RemoveSlection();
                    SceneMgr::Get().ExitPlayMode();
                    DockManager::Get().ActivateDock(SceneView::StaticType()->FullName());
                    _editor_status_message = "Edit mode";
                    LOG_INFO("EditorToolbar: exit play mode");
                }
                else if (SceneMgr::Get().IsSimulating())
                {
                    SceneMgr::Get().ExitSimulateMode();
                    _editor_status_message = "Edit mode";
                }
                e._is_handled = true;
            };

            _window_drag_area = _toolbar_right->AddChild<UI::Border>();
            _window_drag_area->Thickness(0.0f);
            _window_drag_area->_bg_color = Colors::kTransparent;
            _window_drag_area->GetStyleOverride().SetBorderWidth(0.0f);
            _window_drag_area->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);

            const bool has_project_toolbar_style =
                UI::UIManager::Get()->GetTheme() != nullptr &&
                UI::UIManager::Get()->GetTheme()->FindButtonStyle("Editor.ToolbarProject") != nullptr;
            const Color accent_color = UI::UIManager::Get()->GetTheme() != nullptr
                ? UI::UIManager::Get()->GetTheme()->_colors._accent
                : g_editor_style._toolbar_border_color;
            auto *project = _toolbar_right->AddChild<EditorProjectButton>(String("AiluEngine"), accent_color);
            _toolbar_project_button = project;
            project->Name("ToolbarProject");
            project->SetStyleId(has_project_toolbar_style ? "Editor.ToolbarProject" : "Editor.ToolbarButton");
            project->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                    .Size({136.0f, 26.0f})
                    .Margin({0.0f, 0.0f, 10.0f, 0.0f})
                    .CrossAlignment(UI::EAlignment::kCenter);
            project->OnMouseClick() += [project](UI::UIEvent &e)
            {
                Vector<UI::MenuEntry> entries;
                entries.push_back({"Project Settings", []()
                {
                    auto editor = MakeRef<ProjectSettingsEditor>();
                    editor->Open();
                    DockManager::Get().AddDock(editor);
                }});
                UI::Menu::ShowAt(project, entries);
                e._is_handled = true;
            };

            _toolbar_fps = _toolbar_right->AddChild<UI::Text>("FPS");
            _toolbar_fps->SetFontRole(UI::EUIFontRole::kMonospace);
            _toolbar_fps->FontSize(11.5f);
            _toolbar_fps->_horizontal_align = UI::EAlignment::kRight;
            _toolbar_fps->_color = UI::UIManager::Get()->GetTheme() != nullptr
                ? UI::UIManager::Get()->GetTheme()->_colors._text_disabled
                : Colors::kGray;
            _toolbar_fps->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({132.0f, 0.0f})
                    .Margin({0.0f, 0.0f, 4.0f, 0.0f})
                    .CrossAlignment(UI::EAlignment::kCenter);
            AddToolbarSeparator(_toolbar_right, _toolbar_separators);

            auto add_window_button = [this](EEditorIcon icon) -> UI::Button *
            {
                auto *button = _toolbar_right->AddChild<EditorIconButton>(icon, String{}, 15.0f);
                button->SetStyleId("WindowControl");
                button->EnableToolbarFocusRing();
                button->Name("ToolbarWindow" + std::to_string(static_cast<u32>(icon)));
                button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size({22.0f, 22.0f})
                        .Margin({0.0f, 0.0f, 0.0f, 0.0f})
                        .CrossAlignment(UI::EAlignment::kCenter);
                return button;
            };
            auto *minimize = add_window_button(EEditorIcon::Minus);
            minimize->OnMouseClick() += [](UI::UIEvent &e)
            {
                Application::Get().GetWindow().Minimize();
                e._is_handled = true;
            };
            _maximize_button = add_window_button(EEditorIcon::Expand);
            _maximize_button->GetSlotAs<UI::LinearSlot>().Margin({6.0f, 0.0f, 0.0f, 0.0f});
            _maximize_button->OnMouseClick() += [](UI::UIEvent &e)
            {
                Application::Get().GetWindow().ToggleMaximize();
                e._is_handled = true;
            };
            auto *close = add_window_button(EEditorIcon::Close);
            close->GetSlotAs<UI::LinearSlot>().Margin({6.0f, 0.0f, 12.0f, 0.0f});
            close->OnMouseClick() += [](UI::UIEvent &e)
            {
                Application::Get().GetWindow().RequestClose();
                e._is_handled = true;
            };
            _toolbar_widget->AddToWidget(toolbar_border);
            _toolbar_border = toolbar_border.get();
            UI::UIManager::Get()->RegisterWidget(_toolbar_widget);

            _status_bar_widget = MakeRef<UI::Widget>();
            _status_bar_widget->SetParent(&Application::Get().GetWindow());
            if (const char *cache_override = std::getenv("AILU_EDITOR_UI_TEXTURE_CACHE");
                cache_override != nullptr ? (cache_override[0] == '2' && cache_override[1] == '\0')
                                          : g_engine_config._enable_editor_widget_texture_cache)
                _status_bar_widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);
            _status_bar_widget->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
            _status_bar_widget->Name("EditorStatusBar");
            _status_bar_widget->_is_receive_event = false;
            auto status_border = MakeRef<UI::Border>();
            status_border->_bg_color = g_editor_style._status_bar_bg_color;
            status_border->_border_color = g_editor_style._toolbar_border_color;
            status_border->Thickness({0.0f, 1.0f, 0.0f, 0.0f});
            {
                UI::UIBrush background;
                background._type = UI::EUIBrushType::kColor;
                background._tint = g_editor_style._status_bar_bg_color;
                status_border->GetStyleOverride().SetBackground(background);
                status_border->GetStyleOverride().SetBorderColor(g_editor_style._toolbar_border_color);
                status_border->GetStyleOverride().SetBorderWidth({0.0f, 1.0f, 0.0f, 0.0f});
            }
            auto *status = status_border->AddChild<UI::HorizontalBox>();
            status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);

            _status_left_text = status->AddChild<UI::Text>("Ready");
            _status_left_text->SetFontRole(UI::EUIFontRole::kMonospace);
            _status_left_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
                    .Margin({8.0f, 0.0f, 0.0f, 0.0f});
            _status_left_text->_color = Colors::kGray;

            _status_right_text = status->AddChild<UI::Text>("");
            _status_right_text->SetFontRole(UI::EUIFontRole::kMonospace);
            _status_right_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFill)
                    .Margin({0.0f, 0.0f, 8.0f, 0.0f});
            _status_right_text->_color = Colors::kGray;

            _status_bar_border = status_border.get();
            _status_bar_widget->AddToWidget(status_border);
            UI::UIManager::Get()->RegisterWidget(_status_bar_widget);
            BuildToolRail();
            UpdateEditorChrome(0.0f);
        }

        void EditorLayer::BuildToolRail()
        {
            _tool_rail_widget = MakeRef<UI::Widget>();
            _tool_rail_widget->SetParent(&Application::Get().GetWindow());
            _tool_rail_widget->SetUpdateMode(UI::EWidgetUpdateMode::kOnDemand);
            if (const char *cache_override = std::getenv("AILU_EDITOR_UI_TEXTURE_CACHE");
                cache_override != nullptr ? (cache_override[0] == '2' && cache_override[1] == '\0')
                                          : g_engine_config._enable_editor_widget_texture_cache)
                _tool_rail_widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);
            if (auto atlas = LoadEditorIconAtlas(); atlas != nullptr)
                _tool_rail_widget->SetTextureCacheStaticImage(std::move(atlas));
            _tool_rail_widget->Name("EditorToolRail");

            auto border = MakeRef<UI::Border>();
            border->_bg_color = g_editor_style._tab_hover_bg_color;
            border->_border_color = g_editor_style._window_border_color;
            border->Thickness({0.0f, 0.0f, 1.0f, 0.0f});
            border->GetStyleOverride().SetBorderWidth({0.0f, 0.0f, 1.0f, 0.0f});
            auto *canvas = border->AddChild<UI::Canvas>();

            auto *top_strip = canvas->AddChild<UI::Border>();
            top_strip->_bg_color = g_editor_style._tab_bg_color;
            top_strip->_border_color = Colors::kTransparent;
            top_strip->Thickness(0.0f);
            top_strip->GetStyleOverride().SetBorderWidth(0.0f);
            _tool_rail_top_strip = top_strip;

            struct RailEntryDesc
            {
                const char *_label;
                const char *_type_name;
                EEditorIcon _icon;
            };
            const RailEntryDesc entries[] = {
                {"Out", "Ailu::Editor::WorldOutline", EEditorIcon::Outline},
                {"Add", "Ailu::Editor::PlaceActor", EEditorIcon::Add},
                {"Ast", "Ailu::Editor::AssetBrowser", EEditorIcon::Assets},
                {"Log", "Ailu::Editor::OutputWindow", EEditorIcon::Output},
                {"Set", "Ailu::Editor::EditorPreferencesWindow", EEditorIcon::Settings},
            };
            for (const auto &desc : entries)
            {
                auto *button = canvas->AddChild<EditorIconButton>(desc._icon);
                button->SetStyleId("Editor.IconButton");
                button->GetStyleOverride().SetPadding(UI::Padding(0.0f));
                button->GetSlotAs<UI::CanvasSlot>().Size({32.0f, 28.0f});
                const String type_name = desc._type_name;
                button->OnMouseClick() += [type_name](UI::UIEvent &e)
                {
                    if (!DockManager::Get().EnsureDockVisible(type_name))
                        LOG_WARNING("EditorToolRail: failed to show {}", type_name);
                    e._is_handled = true;
                };
                ToolRailEntry entry;
                entry._type_name = type_name;
                entry._label = desc._label;
                entry._button = button;
                _tool_rail_entries.push_back(std::move(entry));
            }

            _tool_rail_border = border.get();
            auto apply_border_background = [](UI::Border *target, Color color)
            {
                if (target == nullptr)
                    return;
                UI::UIBrush background;
                background._type = UI::EUIBrushType::kColor;
                background._tint = color;
                target->GetStyleOverride().SetBackground(background);
            };
            apply_border_background(_tool_rail_border, g_editor_style._tab_hover_bg_color);
            _tool_rail_border->GetStyleOverride().SetBorderColor(g_editor_style._window_border_color);
            apply_border_background(_tool_rail_top_strip, g_editor_style._tab_bg_color);
            _tool_rail_top_strip->GetStyleOverride().SetBorderWidth(0.0f);
            _tool_rail_widget->AddToWidget(border);
            UI::UIManager::Get()->RegisterWidget(_tool_rail_widget);
            UpdateToolRail(0.0f, 0.0f);
        }

        void EditorLayer::UpdateToolRail(f32 dt, f32 rail_height)
        {
            (void) dt;
            if (!_tool_rail_widget || _tool_rail_entries.empty())
                return;
            const f32 rail_width = std::max(0.0f, g_editor_style._editor_rail_width);
            _tool_rail_widget->_visibility = rail_width > 0.5f ? UI::EVisibility::kVisible : UI::EVisibility::kHide;

            if (_tool_rail_border)
            {
                const bool bg_changed = SetColorIfChanged(_tool_rail_border->_bg_color, g_editor_style._tab_hover_bg_color);
                const bool border_changed = SetColorIfChanged(_tool_rail_border->_border_color, g_editor_style._window_border_color);
                if (bg_changed || border_changed)
                {
                    UI::UIBrush background;
                    background._type = UI::EUIBrushType::kColor;
                    background._tint = _tool_rail_border->_bg_color;
                    _tool_rail_border->GetStyleOverride().SetBackground(background);
                    _tool_rail_border->GetStyleOverride().SetBorderColor(_tool_rail_border->_border_color);
                    _tool_rail_border->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                }
            }
            if (_tool_rail_top_strip)
            {
                auto &strip_slot = _tool_rail_top_strip->GetSlotAs<UI::CanvasSlot>();
                const Vector2f strip_size{rail_width, g_editor_style._workspace_tab_height};
                if (!NearbyEqual(strip_slot._position, Vector2f::kZero) || !NearbyEqual(strip_slot._size, strip_size))
                    strip_slot.Position({0.0f, 0.0f}).Size(strip_size);
                if (SetColorIfChanged(_tool_rail_top_strip->_bg_color, g_editor_style._tab_bg_color))
                {
                    UI::UIBrush background;
                    background._type = UI::EUIBrushType::kColor;
                    background._tint = _tool_rail_top_strip->_bg_color;
                    _tool_rail_top_strip->GetStyleOverride().SetBackground(background);
                    _tool_rail_top_strip->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                }
            }

            auto make_visual = [](Color bg, Color text) -> UI::UIControlVisual
            {
                UI::UIControlVisual visual;
                visual._background._type = UI::EUIBrushType::kColor;
                visual._background._tint = bg;
                visual._content_color = text;
                visual._border_color = Colors::kTransparent;
                visual._border_width = Vector4f::kZero;
                visual._corner_radius = Vector4f(4.0f, 4.0f, 4.0f, 4.0f);
                return visual;
            };
            const Color normal_text = g_editor_style._window_title_text_color;
            const Color active_text = g_editor_style._window_focus_border_color;
            const Color hover_bg = g_editor_style._tab_bg_color;
            const Color active_bg = g_editor_style._tab_active_bg_color;
            const f32 top = g_editor_style._workspace_tab_height + 8.0f;
            const f32 bottom_reserved = 40.0f;
            for (size_t index = 0; index < _tool_rail_entries.size(); ++index)
            {
                ToolRailEntry &entry = _tool_rail_entries[index];
                if (!entry._button)
                    continue;
                const bool is_last = index + 1 == _tool_rail_entries.size();
                const f32 y = is_last ? std::max(top + static_cast<f32>(index) * 32.0f, rail_height - bottom_reserved)
                                      : top + static_cast<f32>(index) * 32.0f;
                auto &button_slot = entry._button->GetSlotAs<UI::CanvasSlot>();
                const Vector2f button_pos{(rail_width - 32.0f) * 0.5f, y};
                const Vector2f button_size{32.0f, 28.0f};
                if (!NearbyEqual(button_slot._position, button_pos) || !NearbyEqual(button_slot._size, button_size))
                    button_slot.Position(button_pos).Size(button_size);
                const bool active = DockManager::Get().IsDockFocused(entry._type_name);
                if (active == entry._is_active)
                    continue;
                entry._is_active = active;
                auto &style = entry._button->GetStyleOverride();
                style.SetNormal(make_visual(active ? active_bg : Colors::kTransparent, active ? active_text : normal_text));
                style.SetHovered(make_visual(hover_bg, active ? active_text : normal_text));
                style.SetPressed(make_visual(active_bg, active_text));
                style.SetFocused(style._hovered);
                style.SetDisabled(make_visual(Colors::kTransparent, Color(0.55f, 0.53f, 0.49f, 1.0f)));
                style.SetPadding(UI::Padding(0.0f));
                style.SetMinSize({0.0f, 0.0f});
                entry._button->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
            }
        }

        void EditorLayer::UpdateEditorChrome(f32 dt)
        {
            (void) dt;
            auto &window = Application::Get().GetWindow();
            const Vector2f window_size{(f32) window.GetWidth(), (f32) window.GetHeight()};
            const f32 dock_height = std::max(0.0f, window_size.y - g_editor_style._toolbar_height - g_editor_style._status_bar_height);
            ResizeWidgetRoot(_toolbar_widget, Vector2f::kZero, {window_size.x, g_editor_style._toolbar_height});
            ResizeWidgetRoot(_status_bar_widget, {0.0f, g_editor_style._toolbar_height + dock_height}, {window_size.x, g_editor_style._status_bar_height});
            const f32 rail_width = std::max(0.0f, g_editor_style._editor_rail_width);
            if (_tool_rail_widget)
                ResizeWidgetRoot(_tool_rail_widget, {0.0f, g_editor_style._toolbar_height}, {rail_width, dock_height});
            UpdateToolRail(dt, dock_height);
            if (_toolbar_left)
            {
                const f32 height = g_editor_style._toolbar_height;
                _toolbar_left->GetSlotAs<UI::CanvasSlot>().Position({12, 0}).Size({364, height});
                _toolbar_center->GetSlotAs<UI::CanvasSlot>().Position({window_size.x * 0.5f - 186, 0}).Size({372, height});
                _toolbar_right->GetSlotAs<UI::CanvasSlot>().Position({window_size.x - 394, 0}).Size({394, height});
            }
            ApplyToolbarButtonStyle(_toolbar_brand_mark, "Editor.ToolbarBrand", "Primary");
            ApplyToolbarButtonStyle(_toolbar_menu_button, "Editor.ToolbarButton");
            ApplyToolbarButtonStyle(_toolbar_open_scene_button, "Editor.ToolbarButton");
            ApplyToolbarButtonStyle(_toolbar_save_scene_button, "Editor.ToolbarButton");
            ApplyToolbarButtonStyle(_play_button, "Editor.ToolbarPlay", "Primary");
            ApplyToolbarButtonStyle(_pause_button, "Editor.ToolbarButtonOutlined", "Editor.ToolbarButton");
            ApplyToolbarButtonStyle(_step_button, "Editor.ToolbarButtonOutlined", "Editor.ToolbarButton");
            ApplyToolbarButtonStyle(_simulate_button, "Editor.ToolbarButtonOutlined", "Editor.ToolbarButton");
            ApplyToolbarButtonStyle(_stop_button, "Editor.ToolbarButtonOutlined", "Editor.ToolbarButton");
            ApplyToolbarButtonStyle(_toolbar_project_button, "Editor.ToolbarProject", "Editor.ToolbarButton");
            if (UI::UITheme *theme = UI::UIManager::Get()->GetTheme(); theme != nullptr &&
                theme->Revision() != _toolbar_theme_revision)
            {
                _toolbar_theme_revision = theme->Revision();
                // The paired theme apply resolves fonts and styles in the same frame; refresh the
                // cached toolbar surface once more after that frame so no old themed text survives.
                _toolbar_repaint_frames = 2u;
            }
            if (_toolbar_repaint_frames > 0u && _toolbar_widget && _toolbar_widget->Root())
            {
                _toolbar_widget->Root()->InvalidatePaint();
                _toolbar_widget->RequestUpdate();
                --_toolbar_repaint_frames;
            }
            if (_toolbar_left && _toolbar_center && _toolbar_right && _window_drag_area)
            {
                const Vector4f left_rect = _toolbar_left->GetArrangeRect();
                const Vector4f center_rect = _toolbar_center->GetArrangeRect();
                const Vector4f right_rect = _toolbar_right->GetArrangeRect();
                const Vector4f title_rect = _window_drag_area->GetArrangeRect();
                std::vector<std::tuple<f32, f32, f32, f32>> drag_areas;
                if (center_rect.x > left_rect.x + left_rect.z)
                    drag_areas.emplace_back(left_rect.x + left_rect.z, 0.0f, center_rect.x - left_rect.x - left_rect.z, g_editor_style._toolbar_height);
                if (right_rect.x > center_rect.x + center_rect.z)
                    drag_areas.emplace_back(center_rect.x + center_rect.z, 0.0f, right_rect.x - center_rect.x - center_rect.z, g_editor_style._toolbar_height);
                drag_areas.emplace_back(title_rect.x, title_rect.y, title_rect.z, title_rect.w);
                window.ReserveAreas(drag_areas);
            }
            DockManager::Get().SetMainDockArea({rail_width, g_editor_style._toolbar_height},
                                               {std::max(0.0f, window_size.x - rail_width), dock_height});

            auto *scene = SceneMgr::Get().ActiveScene();
            if (_progress_panel) _progress_panel->Update(dt, window_size, g_editor_style._toolbar_height, g_editor_style._status_bar_height);
            const String scene_name = scene ? scene->Name() : String("No Scene");
            String selection_name = "No Selection";
            if (scene && _selected_entity != ECS::kInvalidEntity && scene->IsValidEntity(_selected_entity))
            {
                auto &r = scene->GetRegister();
                if (auto *tag = r.GetComponent<ECS::TagComponent>(_selected_entity); tag != nullptr && !tag->_name.empty())
                    selection_name = tag->_name;
                else
                    selection_name = "Entity";
            }

            const bool is_playing = Application::Get()._is_playing_mode;
            const bool is_prefab_editing = SceneMgr::Get().IsTemporaryPrefabScene();
            const bool is_simulating = SceneMgr::Get().IsSimulating();
            if (_play_button) _play_button->SetInteractiveEnabled(!is_playing && !is_simulating);
            if (_pause_button) _pause_button->SetInteractiveEnabled(is_playing || is_simulating);
            if (_step_button) _step_button->SetInteractiveEnabled((is_playing || is_simulating) && SceneMgr::Get().IsPhysics3DPaused());
            if (_simulate_button)
            {
                _simulate_button->SetInteractiveEnabled(!is_playing);
                _simulate_button->SetText(is_simulating ? "Exit Sim" : "Simulate");
            }
            if (_stop_button) _stop_button->SetInteractiveEnabled(is_playing || is_simulating);
            const Color status_background = is_prefab_editing ? g_editor_style._status_bar_prefab_bg_color :
                (is_playing ? g_editor_style._status_bar_play_bg_color : g_editor_style._status_bar_bg_color);
            const f32 status_luminance = status_background.r * 0.2126f + status_background.g * 0.7152f + status_background.b * 0.0722f;
            const Color status_text = status_luminance > 0.3f ? Colors::kBlack : Color::FromSrgb({216.0f / 255, 213.0f / 255, 204.0f / 255, 1});
            if (_status_left_text && SetColorIfChanged(_status_left_text->_color, status_text)) _status_left_text->InvalidatePaint();
            if (_status_right_text && SetColorIfChanged(_status_right_text->_color, status_text)) _status_right_text->InvalidatePaint();

            // Sync toolbar & status bar colors from EditorStyle every frame
            if (_toolbar_border)
            {
                bool toolbar_changed = false;
                toolbar_changed |= SetColorIfChanged(_toolbar_border->_bg_color, g_editor_style._toolbar_bg_color);
                toolbar_changed |= SetColorIfChanged(_toolbar_border->_border_color, g_editor_style._toolbar_border_color);
                if (toolbar_changed)
                {
                    UI::UIBrush background;
                    background._type = UI::EUIBrushType::kColor;
                    background._tint = g_editor_style._toolbar_bg_color;
                    _toolbar_border->GetStyleOverride().SetBackground(background);
                    _toolbar_border->GetStyleOverride().SetBorderColor(g_editor_style._toolbar_border_color);
                    _toolbar_border->InvalidateStyle();
                }
            }
            for (auto *separator : _toolbar_separators)
            {
                if (separator == nullptr || !SetColorIfChanged(separator->_bg_color, g_editor_style._toolbar_border_color))
                    continue;
                UI::UIBrush background;
                background._type = UI::EUIBrushType::kColor;
                background._tint = g_editor_style._toolbar_border_color;
                separator->GetStyleOverride().SetBackground(background);
                separator->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
            }
            if (_status_bar_border)
            {
                const Color status_bar_bg_color = is_prefab_editing ? g_editor_style._status_bar_prefab_bg_color :
                    (is_playing ? g_editor_style._status_bar_play_bg_color : g_editor_style._status_bar_bg_color);
                if (SetColorIfChanged(_status_bar_border->_bg_color, status_bar_bg_color))
                {
                    UI::UIBrush background_brush;
                    background_brush._type = UI::EUIBrushType::kColor;
                    background_brush._tint = status_bar_bg_color;
                    _status_bar_border->GetStyleOverride().SetBackground(background_brush);
                    _status_bar_border->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                }
                _status_bar_border->_border_color = g_editor_style._toolbar_border_color;
            }

            if (_status_left_text)
            {
                const String progress_summary = _progress_panel ? _progress_panel->Summary() : String{};
                if (!_has_chrome_status_snapshot || _last_chrome_status_message != _editor_status_message ||
                    _last_chrome_scene_name != scene_name || _last_chrome_selection_name != selection_name ||
                    _last_chrome_progress_summary != progress_summary)
                {
                    const String text = std::format("{}  |  Scene: {}  |  Selection: {}{}{}", _editor_status_message, scene_name,
                        selection_name, progress_summary.empty() ? "" : "  |  ", progress_summary);
                    if (_status_left_text->GetText() != text)
                        _status_left_text->SetText(text, false);
                    _last_chrome_status_message = _editor_status_message;
                    _last_chrome_scene_name = scene_name;
                    _last_chrome_selection_name = selection_name;
                    _last_chrome_progress_summary = progress_summary;
                    _has_chrome_status_snapshot = true;
                }
            }
            _chrome_stats_refresh_elapsed += dt;
            if (_status_right_text && _chrome_stats_refresh_elapsed >= 0.25f)
            {
                _chrome_stats_refresh_elapsed = 0.0f;
                const auto& ds = RenderingStates::DisplayData();
                if (_toolbar_project_button)
                {
                    const String project_name = Path(Application::GetProjectRootPath()).parent_path().filename().string();
                    String display_name = project_name.empty() ? String("No Project") : project_name;
                    if (display_name.size() > 12)
                        display_name = display_name.substr(0, 11) + "...";
                    if (_toolbar_project_button->GetText() != display_name)
                        _toolbar_project_button->SetText(display_name, false);
                    if (auto *theme = UI::UIManager::Get()->GetTheme())
                        _toolbar_project_button->SetAccentColor(theme->_colors._accent);
                }
                if (_toolbar_fps)
                {
                    if (auto *theme = UI::UIManager::Get()->GetTheme())
                    {
                        if (SetColorIfChanged(_toolbar_fps->_color, theme->_colors._text_disabled))
                            _toolbar_fps->InvalidatePaint();
                    }
                    _toolbar_fps->SetText(std::format("{:.1f} FPS  |  {:.1f} ms", ds.FrameRate, ds.FrameTime), false);
                }
                _status_right_text->SetText(std::format("FPS: {:.1f}   Frame: {:.2f} ms",
                                                        ds.FrameRate,
                                                        ds.FrameTime),
                                            false);
            }
            auto *ui_mgr = UI::UIManager::Get();
            if (_status_bar_widget)
                ui_mgr->BringToFrontSilently(_status_bar_widget.get());
        }

        void EditorLayer::SaveAllAssets()
        {
            if (!SceneManagement::SceneMgr::Get().SaveAllScenes())
            {
                _editor_status_message = "Scene save failed; see log";
                return;
            }
            _editor_status_message = AssetSystem::Get().Authoring().SaveAllUnsaved() ? "Assets saved" : "Asset save failed; see log";
        }


        void EditorLayer::OnImguiRender()
        {
            static String s_package_player_status = "Idle";

            auto *task_service = EditorApp::GetEditor()->GetTaskService();
            EditorTaskStatus package_status;
            bool is_packaging_player = false;
            if (task_service != nullptr && _package_player_task_id != 0u)
            {
                package_status = task_service->GetStatus(_package_player_task_id);
                is_packaging_player = !IsTerminalTaskState(package_status._state);
                if (_package_player_status_revision != package_status._revision)
                {
                    s_package_player_status = FormatPackagePlayerStatus(package_status);
                    if (package_status._state == EEditorTaskState::kSucceeded)
                    {
                        LOG_INFO("package_player finished");
                    }
                    else if (package_status._state == EEditorTaskState::kFailed ||
                             package_status._state == EEditorTaskState::kLaunchFailed)
                    {
                        LOG_ERROR("{}", s_package_player_status);
                    }
                    _package_player_status_revision = package_status._revision;
                }
            }
            EditorDebugImGuiPanels::Draw(*this, is_packaging_player);
        }

    }// namespace Editor
}// namespace Ailu
