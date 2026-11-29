#include "Widgets/StyleThemeEditor.h"
#include <map>
#include <limits>
#include "EditorApp.h"
#include "Widgets/GraphicsAnalyzerPreviewState.h"
#include "Automation/AIAssistant.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCaptureService.h"
#include "Automation/AutomationConsoleBridge.h"
#include "Automation/AutomationDestructiveService.h"
#include "Automation/AgentDockService.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationEditorService.h"
#include "Automation/AutomationGameplayService.h"
#include "Automation/AutomationPipeServer.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationReflectionService.h"
#include "Automation/AutomationSceneService.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationSession.h"
#include "Automation/AutomationWriteService.h"
#include "Automation/PluginAutomationHost.h"
#include "Automation/ViewCaptureService.h"
#include "Gameplay/GameplayRunSession.h"
#include "Common/Selection.h"
#include "Common/Undo.h"
#include "Widgets/InputLayer.h"
#include "Widgets/RenderView.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorRegistration.h"
#include "PlaceActor/PlaceActorRegistration.h"
#include "Assets/AssetTypeRegistry.h"
#include "Launcher/LauncherHandoffSmoke.h"

#include "Framework/Common/FileManager.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Input.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Plugin/PluginManager.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/EngineRuntime.h"
#include "Objects/Type.h"
#include "Render/Camera.h"
#include "Render/AssetPreviewGenerator.h"
#include "Render/RenderPipeline.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"

#include "Framework/Parser/TextParser.h"
#include "Objects/JsonArchive.h"

#include "Common/CameraControllers.h"
#include "Common/EditorStyle.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "UI/Widget.h"
#include "UI/Basic.h"
#include "Project/ProjectManager.h"

#include <cstdlib>
#include <format>
#include <shobjidl.h>
#include <wrl/client.h>

using namespace Ailu;

namespace Ailu
{
    using namespace Render;
    namespace Editor
    {
        namespace fs = std::filesystem;

        class LauncherRecentList final : public UI::ScrollView
        {
        public:
            Vector2f ScrollOffset() const { return _current_offset; }
            Vector2f TargetOffset() const { return _target_offset; }
            void EnsureElementVisible(UI::UIElement *element)
            {
                if (element == nullptr || element->IsLayoutCollapsed())
                    return;
                const Vector4f item_rect = element->GetArrangeRect();
                const f32 item_top = TransformCoord(_inv_matrix, Vector3f{item_rect.x, item_rect.y, 0.0f}).y;
                const f32 item_bottom = TransformCoord(_inv_matrix, Vector3f{item_rect.x, item_rect.y + item_rect.w, 0.0f}).y;
                const f32 viewport_height = GetScrollViewportSize().y;
                if (viewport_height <= 0.0f)
                    return;
                const f32 top = item_top - _current_offset.y + _target_offset.y;
                const f32 bottom = item_bottom - _current_offset.y + _target_offset.y;
                f32 offset = _target_offset.y;
                if (top < _content_rect.y)
                    offset += _content_rect.y - top;
                else if (bottom > _content_rect.y + viewport_height)
                    offset -= bottom - (_content_rect.y + viewport_height);
                offset = std::clamp(offset, _max_offset.y, 0.0f);
                if (!NearbyEqual(offset, _target_offset.y))
                {
                    _target_offset.y = offset;
                    InvalidateLayout();
                    InvalidatePaint();
                }
            }
        };

        namespace
        {
            void CollectFocusableElements(UI::UIElement *element, Vector<UI::UIElement *> &out_elements)
            {
                if (element == nullptr || !element->IsVisible())
                    return;
                if (element->CanReceiveFocus() && element->IsInteractiveEnabled())
                    out_elements.push_back(element);
                for (const auto &child : element->GetChildren())
                    CollectFocusableElements(child.get(), out_elements);
            }

            void SetLinearSlot(UI::UIElement *element, UI::ESizePolicy horizontal, UI::ESizePolicy vertical,
                               Vector2f size = Vector2f::kZero)
            {
                if (element == nullptr)
                    return;
                if (auto *slot = dynamic_cast<UI::LinearSlot *>(element->GetSlot().get()))
                {
                    slot->SizePolicy(horizontal, vertical);
                    if (vertical == UI::ESizePolicy::kAuto && horizontal == UI::ESizePolicy::kFill)
                        slot->CrossAlignment(UI::EAlignment::kLeft);
                    if (size != Vector2f::kZero)
                        slot->Size(size);
                }
            }

            bool MoveCursorToElement(Window *window, UI::Widget *widget, UI::UIElement *element)
            {
                if (window == nullptr || widget == nullptr || element == nullptr)
                    return false;
                const Vector4f rect = element->GetArrangeRect();
                const f32 scale = widget->ContentScale();
                POINT point{static_cast<LONG>((rect.x + rect.z * 0.5f) * scale),
                            static_cast<LONG>((rect.y + rect.w * 0.5f) * scale)};
                return ClientToScreen(static_cast<HWND>(window->GetNativeWindowPtr()), &point) != FALSE &&
                       SetCursorPos(point.x, point.y) != FALSE;
            }

            bool SendLauncherMouseClick()
            {
                INPUT input[2]{};
                input[0].type = INPUT_MOUSE;
                input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                input[1].type = INPUT_MOUSE;
                input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
                return SendInput(2u, input, sizeof(INPUT)) == 2u;
            }

            bool SendLauncherText(const String &text)
            {
                for (const unsigned char character : text)
                {
                    INPUT input[2]{};
                    input[0].type = INPUT_KEYBOARD;
                    input[0].ki.wScan = character;
                    input[0].ki.dwFlags = KEYEVENTF_UNICODE;
                    input[1].type = INPUT_KEYBOARD;
                    input[1].ki.wScan = character;
                    input[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                    if (SendInput(2u, input, sizeof(INPUT)) != 2u)
                        return false;
                }
                return true;
            }

            bool SendLauncherMouseWheel(bool scroll_down = true)
            {
                INPUT input{};
                input.type = INPUT_MOUSE;
                input.mi.mouseData = static_cast<DWORD>(scroll_down ? -WHEEL_DELTA : WHEEL_DELTA);
                input.mi.dwFlags = MOUSEEVENTF_WHEEL;
                return SendInput(1u, &input, sizeof(INPUT)) == 1u;
            }

            bool SendLauncherKey(WORD key_code)
            {
                INPUT input[2]{};
                input[0].type = INPUT_KEYBOARD;
                input[0].ki.wVk = key_code;
                input[1].type = INPUT_KEYBOARD;
                input[1].ki.wVk = key_code;
                input[1].ki.dwFlags = KEYEVENTF_KEYUP;
                return SendInput(2u, input, sizeof(INPUT)) == 2u;
            }

            bool SendLauncherRoutedClick(UI::Widget *widget, UI::UIElement *element)
            {
                if (widget == nullptr || element == nullptr || !element->IsVisible())
                    return false;
                const Vector4f rect = element->GetArrangeRect();
                UI::UIEvent event{};
                event._mouse_position = {rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
                event._key_code = VK_LBUTTON;
                event._type = UI::UIEvent::EType::kMouseDown;
                widget->OnEvent(event);
                event = {};
                event._mouse_position = {rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
                event._key_code = VK_LBUTTON;
                event._type = UI::UIEvent::EType::kMouseUp;
                widget->OnEvent(event);
                return true;
            }

            bool SendLauncherRoutedText(UI::Widget *widget, const String &text)
            {
                if (widget == nullptr)
                    return false;
                UI::UIEvent event{};
                event._type = UI::UIEvent::EType::kTextInput;
                event._text = text;
                widget->OnEvent(event);
                return event._is_handled;
            }

            bool ShouldInjectHandoffFailure(const char *stage_name)
            {
#ifdef _DEBUG
                const char *env_stage = std::getenv("AILU_TEST_LAUNCHER_HANDOFF_FAILURE_STAGE");
                if (env_stage != nullptr && String(env_stage) == stage_name)
                {
                    _putenv_s("AILU_TEST_LAUNCHER_HANDOFF_FAILURE_STAGE", "");
                    return true;
                }
#else
                (void) stage_name;
#endif
                return false;
            }

            const char *ProjectLoadStageName(EProjectLoadStage stage)
            {
                switch (stage)
                {
                case EProjectLoadStage::kBindProject: return "BindProject";
                case EProjectLoadStage::kMountAssets: return "MountAssets";
                case EProjectLoadStage::kRuntimeServices: return "RuntimeServices";
                case EProjectLoadStage::kLoadScene: return "LoadScene";
                case EProjectLoadStage::kEditorServices: return "EditorServices";
                case EProjectLoadStage::kCommitWorkspace: return "CommitWorkspace";
                default: return "None";
                }
            }

            void SetContainerChildrenInteractive(UI::UIElement *element, bool enabled)
            {
                if (element == nullptr)
                    return;
                for (const auto &child : element->GetChildren())
                {
                    if (child == nullptr)
                        continue;
                    if (auto *button = dynamic_cast<UI::Button *>(child.get()))
                        button->SetInteractiveEnabled(enabled);
                    SetContainerChildrenInteractive(child.get(), enabled);
                }
            }
        }

        CommandManager *g_pCommandMgr = nullptr;

        EditorStyle g_editor_style = {};
        UI::UITheme g_editor_ui_theme = {};

        String ResolveStartupScenePath()
        {
            if (!ProjectManager::Get().HasOpenedProject())
                return {};

            const auto &project = ProjectManager::Get().CurrentProject();
            String startup_scene = ToChar(project.Descriptor()._startup_scene);
            if (startup_scene.empty())
                return {};

            if (startup_scene.starts_with("project://"))
                return ResourceMgr::NormalizeAssetPath(startup_scene, EAssetDomain::kProject);

            startup_scene = PathUtils::FormatFilePath(startup_scene);
            if (PathUtils::IsSystemPath(startup_scene))
                return ResourceMgr::NormalizeAssetPath(startup_scene, EAssetDomain::kProject);

            const String asset_directory =
                    PathUtils::NormalizeRelativeDirectory(ToChar(project.Descriptor()._asset_directory));
            const String asset_prefix = asset_directory.empty() ? String{} : asset_directory + '/';
            if (!asset_prefix.empty() && startup_scene.starts_with(asset_prefix))
                startup_scene = startup_scene.substr(asset_prefix.size());

            return ResourceMgr::NormalizeAssetPath("project://" + startup_scene, EAssetDomain::kProject);
        }

        Ref<GraphicsAnalyzerPreviewState> EditorApp::GetGraphicsAnalyzerPreviewState()
        {
            if (!_graphics_analyzer_preview_state)
                _graphics_analyzer_preview_state = MakeRef<GraphicsAnalyzerPreviewState>();
            return _graphics_analyzer_preview_state;
        }

        EditorApp::EditorApp()
        {
        }

        EditorApp::~EditorApp()
        {
        }
        int EditorApp::Initialize()
        {
            return Initialize(ApplicationInitContext{});
        }

        int EditorApp::Initialize(ApplicationInitContext init_ctx)
        {
            TimeMgr timer;
            timer.Mark();
            _init_ctx = init_ctx;
            _is_batch_mode = init_ctx._batch;
            const bool is_offscreen = init_ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = init_ctx._graphics_mode == EApplicationGraphicsMode::kNone;
            LogMgr::Init();
            _log_service = MakeScope<EditorLogService>();
            if (!_log_service->Initialize())
            {
                _log_service.reset();
                LogMgr::Shutdown();
                return 1;
            }
            LOG_INFO("[BuildIdentity] {}", DescribeBuildIdentity(GetEditorBuildIdentity(), true));
            LOG_INFO("[LoadedEngine] {}", DescribeBuildIdentity(GetEngineBuildIdentity(), true));
            g_pCommandMgr = AL_NEW_TAG(EMemoryTag::kEditor, CommandManager);
            _console_registry = MakeScope<ConsoleCommandRegistry>();
            _task_service = MakeScope<EditorTaskService>();
            Enum::InitTypeInfo();

            const WString ailu_root = Application::GetAiluRoot();
            const bool default_profile = init_ctx._launcher_config_dir.empty();
            const fs::path state_dir = default_profile ? RecentProjectStore::DefaultPath().parent_path() / L"Editor" : fs::path(init_ctx._launcher_config_dir);
            std::error_code state_error;
            fs::create_directories(state_dir, state_error);
            if (state_error)
            {
                LOG_ERROR("Cannot create Editor state directory {}: {}", state_dir.string(), state_error.message());
                return -1;
            }
            const auto seed = [&](const wchar_t *name)
            {
                const fs::path legacy = fs::path(Application::GetWorkingPath()) / name;
                return default_profile && fs::is_regular_file(legacy) ? legacy.wstring() : (fs::path(ailu_root) / L"Editor" / name).wstring();
            };
            Application::SetEngineConfigPath((state_dir / L"EngineConfig.json").wstring(), seed(L"EngineConfig.json"));
            s_editor_root_path = ailu_root + L"Editor/";
            s_editor_config_path = (state_dir / L"EditorConfig.json").wstring();
            s_editor_config_seed = seed(L"EditorConfig.json");
            ApplicationDesc desc;
            desc._window_width = init_ctx._ui_only ? 1040u : 1600u;
            desc._window_height = init_ctx._ui_only ? 680u : 900u;
            desc._gameview_width = desc._window_width;
            desc._gameview_height = desc._window_height;
            desc._window_flags = EWindowFlags::kWindow_NoTitleBar;
            _desc = desc;
            if (!init_ctx._ui_only)
            {
                _camera_controller = MakeScope<FirstPersonCameraController>();
                LoadEditorConfig(desc, false);
            }
            if (init_ctx._render_width != 0u && init_ctx._render_height != 0u)
            {
                desc._gameview_width = init_ctx._render_width;
                desc._gameview_height = init_ctx._render_height;
            }
            if (!init_ctx._scene_path.empty())
                _opened_scene_path = init_ctx._scene_path;
            if (init_ctx._ui_only)
            {
                _previous_app_cache_path = Application::GetAppCachePath();
                Application::SetAppCachePath(default_profile ? Application::GetUserHomePath() + L"AppData/Local/AiluEngine/Cache/Launcher/"
                    : PathUtils::NormalizeDirectoryPath((state_dir / L"Cache/Launcher").wstring()));
            }
            auto ret = Application::Initialize(desc,init_ctx);
            if (ret != 0)
            {
                Finalize();
                return ret;
            }
            if (init_ctx._ui_only)
            {
                _workspace_committed = false;
                _launcher_state = EEditorLauncherState::kBrowsing;
                _launcher_load_stage = EProjectLoadStage::kNone;
                _launcher_theme_overridden = (init_ctx._ui_only_theme_preset != "Dark");
                _launcher_template_root = init_ctx._ui_only_template_root.empty()
                    ? fs::path(ResourceMgr::EngineResRootPath()) / L"ProjTemplate"
                    : fs::path(init_ctx._ui_only_template_root);
                _launcher_template_close_smoke_mode = init_ctx._ui_only_template_close_smoke;
                _launcher_template_close_smoke_parent = init_ctx._ui_only_template_create_parent;
                if (GetWindowPtr() != nullptr)
                    GetWindow().SetMinimumClientSize(800u, 560u);
                _editor_config._theme_preset = init_ctx._ui_only_theme_preset;
                if (init_ctx._ui_only_fail_font_init)
                {
                    const Path original_editor_root = ResourceMgr::EditorResRootPath();
                    ResourceMgr::ConfigEditorResRoot(Path(Application::GetAppCachePath()) / L"LauncherMissingEditorResources");
                    try
                    {
                        InitializeEditorTheme();
                    }
                    catch (...)
                    {
                        ResourceMgr::ConfigEditorResRoot(original_editor_root);
                        throw;
                    }
                    ResourceMgr::ConfigEditorResRoot(original_editor_root);
                    _initialization_error_code = "launcher_font_injected_failure";
                    _initialization_error_message = "Injected Editor font resource failure during theme initialization.";
                    LOG_ERROR("{}", _initialization_error_message);
                    Finalize();
                    return 1;
                }
                InitializeEditorTheme();
                if (init_ctx._ui_only_fail_after_theme)
                {
                    _initialization_error_code = "launcher_ui_injected_failure";
                    _initialization_error_message = "Injected launcher UI startup failure after theme initialization.";
                    LOG_ERROR("{}", _initialization_error_message);
                    Finalize();
                    return 1;
                }
                _launcher_widget = MakeRef<UI::Widget>();
                auto root = MakeRef<UI::VerticalBox>();
                _launcher_root = root.get();
                root->SetPadding({48.0f, 36.0f, 48.0f, 36.0f});
                UI::UIBrush shell_background;
                shell_background._type = UI::EUIBrushType::kColor;
                const auto *ui_theme = UI::UIManager::Get()->GetTheme();
                shell_background._tint = ui_theme != nullptr ? ui_theme->_colors._surface : Color(0.12f, 0.12f, 0.12f, 1.0f);
                root->GetStyleOverride().SetBackground(shell_background);
                auto *title_row = root->AddChild<UI::HorizontalBox>();
                SetLinearSlot(title_row, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {900.0f, 40.0f});
                auto *title = title_row->AddChild<UI::Text>("AiluEngine");
                title->FontSize(28.0f);
                SetLinearSlot(title, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *theme_button = title_row->AddChild<UI::Button>(
                    _editor_config._theme_preset == "Light" ? "Switch to Dark" : "Switch to Light");
                _launcher_theme_button = theme_button;
                SetLinearSlot(theme_button, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {150.0f, 32.0f});
                theme_button->OnMouseClick() += [this, theme_button](UI::UIEvent &event)
                {
                    _editor_config._theme_preset = _editor_config._theme_preset == "Light" ? "Dark" : "Light";
                    _launcher_theme_overridden = true;
                    InitializeEditorTheme();
                    if (_launcher_root != nullptr)
                    {
                        const auto *active_theme = UI::UIManager::Get()->GetTheme();
                        UI::UIBrush bg;
                        bg._type = UI::EUIBrushType::kColor;
                        bg._tint = active_theme != nullptr ? active_theme->_colors._surface : Color(0.12f, 0.12f, 0.12f, 1.0f);
                        _launcher_root->GetStyleOverride().SetBackground(bg);
                    }
                    SelectLauncherRecentItem(_launcher_selected_recent_index, false);
                    theme_button->SetText(_editor_config._theme_preset == "Light" ? "Switch to Dark" : "Switch to Light");
                    event._is_handled = true;
                };
                auto *subtitle = root->AddChild<UI::Text>("Select a project to continue");
                subtitle->FontSize(14.0f);
                SetLinearSlot(subtitle, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *browser_page = root->AddChild<UI::VerticalBox>();
                _launcher_browser_page = browser_page;
                SetLinearSlot(browser_page, UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                auto *project_path = browser_page->AddChild<UI::InputBlock>(String{});
                project_path->SetPlaceholder("Project file path");
                SetLinearSlot(project_path, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {640.0f, 32.0f});
                _launcher_input = project_path;
                auto *action_row = browser_page->AddChild<UI::HorizontalBox>();
                SetLinearSlot(action_row, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {440.0f, 36.0f});
                auto *browse = action_row->AddChild<UI::Button>("Browse...");
                _launcher_browse_button = browse;
                SetLinearSlot(browse, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {132.0f, 36.0f});
                auto *action = action_row->AddChild<UI::Button>("Open Project");
                SetLinearSlot(action, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {160.0f, 36.0f});
                _launcher_action = action;
                auto *cancel_open = action_row->AddChild<UI::Button>("Cancel");
                SetLinearSlot(cancel_open, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {120.0f, 36.0f});
                cancel_open->SetVisibility(UI::EVisibility::kCollapsed);
                cancel_open->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    CancelLauncherOpen();
                    event._is_handled = true;
                };
                _launcher_cancel_load_button = cancel_open;
                auto *status = browser_page->AddChild<UI::Text>("Choose a recent project or browse for an .ailuproject file.");
                SetLinearSlot(status, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                _launcher_status = status;
                project_path->OnKeyDown() += [this](UI::UIEvent &event)
                {
                    if (event._key_code == VK_RETURN)
                    {
                        HandleLauncherOpen(_launcher_input != nullptr ? ToWChar(_launcher_input->GetContent()) : WString{});
                        event._is_handled = true;
                    }
                    else if (event._key_code == VK_ESCAPE)
                    {
                        if (GetWindowPtr() != nullptr)
                            GetWindow().RequestClose();
                        event._is_handled = true;
                    }
                };
                auto *recent_title = browser_page->AddChild<UI::Text>("Recent Projects");
                recent_title->FontSize(18.0f);
                SetLinearSlot(recent_title, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *recent_list = browser_page->AddChild<LauncherRecentList>();
                _launcher_recent_list = recent_list;
                SetLinearSlot(recent_list, UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                recent_list->SetViewportHeight(280.0f);
                auto recent_content = MakeRef<UI::VerticalBox>();
                _launcher_recent_content = recent_content.get();
                recent_content->SetPadding({0.0f, 0.0f, 18.0f, 0.0f});
                recent_list->AddChild(recent_content);
                auto *new_project_button = browser_page->AddChild<UI::Button>("New Project");
                _launcher_new_project_button = new_project_button;
                SetLinearSlot(new_project_button, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {160.0f, 32.0f});
                auto *create_page = root->AddChild<UI::VerticalBox>();
                _launcher_create_page = create_page;
                create_page->SetVisibility(UI::EVisibility::kCollapsed);
                SetLinearSlot(create_page, UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                auto *template_label = create_page->AddChild<UI::Text>("Template");
                SetLinearSlot(template_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *template_picker = create_page->AddChild<UI::Dropdown>();
                template_picker->Name("Launcher.Template");
                _launcher_template_picker = template_picker;
                SetLinearSlot(template_picker, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {640.0f, 32.0f});
                template_picker->_on_selected_changed += [this](i32 index)
                {
                    if (index < 0 || static_cast<size_t>(index) >= _launcher_templates.size())
                        return;
                    const auto &selected = _launcher_templates[static_cast<size_t>(index)];
                    _launcher_template_id = selected._id;
                    if (_launcher_create_status != nullptr)
                        _launcher_create_status->SetText(selected._is_available ? selected._description : selected._unavailable_reason);
                    if (_launcher_create_action != nullptr)
                        _launcher_create_action->SetInteractiveEnabled(selected._is_available && !_launcher_create_in_progress);
                };
                auto *name_label = create_page->AddChild<UI::Text>("Project name");
                SetLinearSlot(name_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *name_input = create_page->AddChild<UI::InputBlock>(String{});
                name_input->SetPlaceholder("Project name");
                SetLinearSlot(name_input, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {640.0f, 32.0f});
                _launcher_project_name_input = name_input;
                auto *parent_label = create_page->AddChild<UI::Text>("Parent directory");
                SetLinearSlot(parent_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *parent_row = create_page->AddChild<UI::HorizontalBox>();
                SetLinearSlot(parent_row, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {800.0f, 36.0f});
                auto *parent_input = parent_row->AddChild<UI::InputBlock>(ToChar(Application::GetUserHomePath()));
                parent_input->SetPlaceholder("Parent directory");
                SetLinearSlot(parent_input, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {620.0f, 32.0f});
                _launcher_project_parent_input = parent_input;
                auto *parent_browse = parent_row->AddChild<UI::Button>("Browse...");
                _launcher_project_parent_browse = parent_browse;
                SetLinearSlot(parent_browse, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {132.0f, 32.0f});
                auto *path_preview = create_page->AddChild<UI::Text>("Project path: enter a name");
                SetLinearSlot(path_preview, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                _launcher_project_path_preview = path_preview;
                auto *create_action_row = create_page->AddChild<UI::HorizontalBox>();
                SetLinearSlot(create_action_row, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {360.0f, 36.0f});
                auto *create_action = create_action_row->AddChild<UI::Button>("Create Project");
                _launcher_create_action = create_action;
                SetLinearSlot(create_action, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {168.0f, 32.0f});
                auto *cancel_action = create_action_row->AddChild<UI::Button>("Back");
                _launcher_create_back_action = cancel_action;
                SetLinearSlot(cancel_action, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {120.0f, 32.0f});
                auto *create_status = create_page->AddChild<UI::Text>("Choose a template for the new project.");
                SetLinearSlot(create_status, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                _launcher_create_status = create_status;
                const auto recent_path = init_ctx._launcher_recent_file_path.empty()
                    ? RecentProjectStore::DefaultPath() : fs::path(init_ctx._launcher_recent_file_path);
                _launcher_recent_store = MakeScope<RecentProjectStore>(recent_path);
                RefreshLauncherRecentProjects();
                action->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    ++_launcher_button_click_count;
                    if (_launcher_input != nullptr)
                        HandleLauncherOpen(ToWChar(_launcher_input->GetContent()));
                    event._is_handled = true;
                };
                browse->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    BrowseLauncherProjects();
                    event._is_handled = true;
                };
                new_project_button->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    ShowLauncherCreatePage(true);
                    event._is_handled = true;
                };
                parent_browse->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    BrowseLauncherProjectParent();
                    event._is_handled = true;
                };
                create_action->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    CreateLauncherProject();
                    event._is_handled = true;
                };
                cancel_action->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    CancelLauncherProjectCreation();
                    event._is_handled = true;
                };
                name_input->_on_content_changed += [this](const String &)
                {
                    UpdateLauncherProjectPathPreview();
                };
                parent_input->_on_content_changed += [this](const String &)
                {
                    UpdateLauncherProjectPathPreview();
                };
                UpdateLauncherProjectPathPreview();
                root->OnKeyDown() += [this](UI::UIEvent &event)
                {
                    if (event._key_code <= 0xFFu && HandleLauncherNavigationKey(static_cast<u8>(event._key_code)))
                    {
                        event._is_handled = true;
                        return;
                    }
                    if (event._key_code == VK_RETURN)
                    {
                        UI::UIElement *focused = UI::UIManager::Get() != nullptr
                            ? UI::UIManager::Get()->GetFocusedElement() : nullptr;
                        if (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                        {
                            if (auto *button = dynamic_cast<UI::Button *>(focused))
                            {
                                UI::UIEvent submit{};
                                submit._type = UI::UIEvent::EType::kSubmit;
                                submit._target = button;
                                submit._current_target = button;
                                submit._key_code = VK_RETURN;
                                button->OnEvent(submit);
                            }
                            else
                                CreateLauncherProject();
                        }
                        else
                        {
                            const auto item_it = std::find(_launcher_recent_item_buttons.begin(),
                                                           _launcher_recent_item_buttons.end(), focused);
                            if (item_it != _launcher_recent_item_buttons.end())
                            {
                                OpenLauncherRecentItem(static_cast<i32>(
                                    std::distance(_launcher_recent_item_buttons.begin(), item_it)));
                            }
                            else if (auto *button = dynamic_cast<UI::Button *>(focused))
                            {
                                UI::UIEvent submit{};
                                submit._type = UI::UIEvent::EType::kSubmit;
                                submit._target = button;
                                submit._current_target = button;
                                submit._key_code = VK_RETURN;
                                button->OnEvent(submit);
                            }
                            else if (_launcher_input != nullptr)
                            {
                                HandleLauncherOpen(ToWChar(_launcher_input->GetContent()));
                            }
                        }
                        event._is_handled = true;
                    }
                    else if (event._key_code == VK_ESCAPE)
                    {
                        if (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                            CancelLauncherProjectCreation();
                        else if (GetWindowPtr() != nullptr)
                            GetWindow().RequestClose();
                        event._is_handled = true;
                    }
                };
                _launcher_widget->AddToWidget(root);
                _launcher_widget->SetSize({static_cast<f32>(desc._window_width), static_cast<f32>(desc._window_height)});
                UI::UIManager::Get()->RegisterWidget(_launcher_widget);
                if (_launcher_input != nullptr && UI::UIManager::Get() != nullptr)
                    UI::UIManager::Get()->SetFocus(_launcher_input);
                LOG_INFO("[LauncherShell] Mounted native UI shell without project services.");
                _launcher_create_poll_handle = _before_update.Subscribe([this]
                {
                    if (IsUIOnlyMode() && _launcher_widget != nullptr && UI::UIManager::Get() != nullptr &&
                        UI::UIManager::Get()->GetFocusedElement() == nullptr)
                    {
                        UI::UIElement *fallback_focus = (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                            ? static_cast<UI::UIElement *>(_launcher_project_name_input)
                            : static_cast<UI::UIElement *>(_launcher_input);
                        if (fallback_focus != nullptr)
                            UI::UIManager::Get()->SetFocus(fallback_focus);
                    }
                    PollLauncherProjectCreation();
                });
                if (init_ctx._ui_only_native_input_smoke)
                {
                    const auto original_cursor = []()
                    {
                        POINT point{};
                        GetCursorPos(&point);
                        return point;
                    }();
                    _launcher_input_smoke_handle = _before_update.Subscribe([this, original_cursor]
                    {
                        const u64 frame = GetFrameCount();
                        if (frame == 1u)
                            SetForegroundWindow(static_cast<HWND>(GetWindow().GetNativeWindowPtr()));
                        if (frame == 2u && MoveCursorToElement(GetWindowPtr(), _launcher_widget.get(), _launcher_action))
                            SendLauncherMouseClick();
                        if (frame == 4u && MoveCursorToElement(GetWindowPtr(), _launcher_widget.get(), _launcher_input))
                            SendLauncherMouseClick();
                        if (frame == 5u)
                            SendLauncherText("Probe");
                        if (frame == 8u && MoveCursorToElement(GetWindowPtr(), _launcher_widget.get(), _launcher_recent_list))
                            SendLauncherMouseWheel();
                        if (frame == 32u)
                            SendLauncherKey(VK_RETURN);
                        if (frame == 52u)
                            SendLauncherKey(VK_TAB);
                        if (frame == 30u)
                        {
                            _launcher_input_smoke_passed = _launcher_button_click_count == 1u &&
                                _launcher_input != nullptr && _launcher_input->GetContent() == "Probe" &&
                                _launcher_recent_list != nullptr && _launcher_recent_list->ScrollOffset().y < -1.0f;
                            _launcher_enter_smoke_passed = _launcher_status != nullptr &&
                                _launcher_status->GetText().find("invalid_extension") != String::npos &&
                                !HasLauncherOpenRequest();
                            SetCursorPos(original_cursor.x, original_cursor.y);
                            LOG_INFO("[LauncherShell] native_input_probe={} button_clicks={} input='{}' status='{}' scroll_y={}",
                                     _launcher_input_smoke_passed ? "PASS" : "FAIL", _launcher_button_click_count,
                                     _launcher_input != nullptr ? _launcher_input->GetContent() : "",
                                     _launcher_status != nullptr ? _launcher_status->GetText() : "",
                                     _launcher_recent_list != nullptr ? _launcher_recent_list->ScrollOffset().y : 0.0f);
                        }
                        if (frame == 54u)
                        {
                            _launcher_tab_smoke_passed = UI::UIManager::Get()->GetFocusedElement() == _launcher_browse_button;
                            LOG_INFO("[LauncherShell] tab_focus={} focused_browse={}",
                                     _launcher_tab_smoke_passed ? "PASS" : "FAIL",
                                     _launcher_tab_smoke_passed);
                        }
                        if (frame == 70u)
                        {
                            if (!_launcher_request_smoke_passed)
                            {
                                if (!_launcher_recent_entries.empty())
                                    HandleLauncherOpen(_launcher_recent_entries.front()._project_file);
                                _launcher_request_smoke_passed = _launcher_open_request.has_value() &&
                                    _launcher_open_request->_is_valid && !_launcher_recent_entries.empty() &&
                                    _launcher_open_request->_project_file == _launcher_recent_entries.front()._project_file;
                                LOG_INFO("[LauncherShell] recent_open_request={} code={} project='{}'",
                                         _launcher_request_smoke_passed ? "PASS" : "FAIL",
                                         _launcher_open_request ? _launcher_open_request->_error_code : String("no_request"),
                                         _launcher_open_request ? ToChar(_launcher_open_request->_project_file) : String{});
                            }
                        }
                    });
                }
                if (init_ctx._ui_only_template_close_smoke)
                {
                    _launcher_template_create_smoke_handle = _before_update.Subscribe(
                        [this, parent_directory = init_ctx._ui_only_template_create_parent,
                         template_root = init_ctx._ui_only_template_root]
                    {
                        const u64 frame = GetFrameCount();
                        if (frame == 2u)
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_new_project_button);
                        if (frame == 4u)
                        {
                            if (_launcher_project_name_input != nullptr)
                                _launcher_project_name_input->SetContent("Close During Copy");
                            if (_launcher_project_parent_input != nullptr)
                                _launcher_project_parent_input->SetContent(ToChar(parent_directory));
                        }
                        if (frame != 6u)
                            return;

                        SendLauncherRoutedClick(_launcher_widget.get(), _launcher_create_action);
                        const Path slow_source = Path(template_root) / L"empty" / L"Assets" / L"SlowCopy";
                        std::error_code filesystem_error;
                        size_t expected_file_count = 0u;
                        for (std::filesystem::recursive_directory_iterator iterator(slow_source, filesystem_error), end;
                             iterator != end && !filesystem_error; iterator.increment(filesystem_error))
                        {
                            if (iterator->is_regular_file(filesystem_error))
                                ++expected_file_count;
                        }
                        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                        while (!filesystem_error && std::chrono::steady_clock::now() < deadline)
                        {
                            for (const auto &entry : fs::directory_iterator(parent_directory, filesystem_error))
                            {
                                if (!entry.path().filename().wstring().starts_with(L".ailu-create-"))
                                    continue;
                                const Path copied_slow_folder = entry.path() / L"content" / L"Assets" / L"SlowCopy";
                                if (!fs::is_directory(copied_slow_folder, filesystem_error))
                                    continue;
                                size_t copied_file_count = 0u;
                                for (std::filesystem::directory_iterator file(copied_slow_folder, filesystem_error), end;
                                     file != end && !filesystem_error; file.increment(filesystem_error))
                                {
                                    if (file->is_regular_file(filesystem_error))
                                        ++copied_file_count;
                                }
                                if (!filesystem_error && copied_file_count > 0u && copied_file_count < expected_file_count)
                                {
                                    _launcher_template_close_smoke_observed_copy = true;
                                    break;
                                }
                            }
                            if (_launcher_template_close_smoke_observed_copy || filesystem_error)
                                break;
                            std::this_thread::sleep_for(std::chrono::milliseconds(2));
                        }
                        LOG_INFO("[LauncherShell] close_smoke_copy_observed={} expected_files={}",
                                 _launcher_template_close_smoke_observed_copy ? "true" : "false", expected_file_count);
                        GetWindow().RequestClose();
                    });
                }
                else if (init_ctx._ui_only_template_create_smoke)
                {
                    _launcher_template_create_smoke_handle = _before_update.Subscribe(
                        [this, parent_directory = init_ctx._ui_only_template_create_parent]
                    {
                        const u64 frame = GetFrameCount();
                        if (frame == 2u)
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_new_project_button);
                        if (frame == 4u)
                        {
                            if (_launcher_project_name_input != nullptr)
                                _launcher_project_name_input->SetContent("Cancelled Project");
                            if (_launcher_project_parent_input != nullptr)
                                _launcher_project_parent_input->SetContent(ToChar(parent_directory));
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_create_back_action);
                        }
                        if (frame == 6u)
                        {
                            const Path cancelled_path = Path(parent_directory) / L"Cancelled Project";
                            _launcher_template_create_smoke_passed = _launcher_create_page != nullptr &&
                                !_launcher_create_page->IsVisible() && !fs::exists(cancelled_path);
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_new_project_button);
                        }
                        if (frame == 8u)
                        {
                            if (_launcher_project_name_input != nullptr)
                            {
                                _launcher_project_name_input->SetContent(String{});
                                SendLauncherRoutedClick(_launcher_widget.get(), _launcher_project_name_input);
                                SendLauncherRoutedText(_launcher_widget.get(), "Routed Empty");
                            }
                            if (_launcher_project_parent_input != nullptr)
                                _launcher_project_parent_input->SetContent(ToChar(parent_directory));
                        }
                        if (frame == 10u)
                        {
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_create_action);
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_create_action);
                        }
                        if (frame >= 12u && _launcher_create_result_processed && !_launcher_template_create_result_checked)
                        {
                            const Path project_file = Path(parent_directory) / L"Routed Empty" / L"Routed Empty.ailuproject";
                            const auto preflight = PreflightProject(project_file.wstring());
                            const Path opened_project_path = _launcher_input == nullptr ? Path{} :
                                Path(ToWChar(_launcher_input->GetContent())).lexically_normal();
                            _launcher_template_create_smoke_passed = _launcher_template_create_smoke_passed &&
                                _launcher_create_last_succeeded && _launcher_create_request_count == 1u &&
                                preflight._is_valid && _launcher_input != nullptr &&
                                opened_project_path == project_file.lexically_normal() &&
                                _launcher_create_page != nullptr && !_launcher_create_page->IsVisible() &&
                                _launcher_project_path_preview != nullptr &&
                                _launcher_project_path_preview->GetText().find("Routed Empty") != String::npos;
                            _launcher_template_create_result_checked = true;
                            LOG_INFO("[LauncherShell] template_create_event_route={} project='{}' cancelled_target_absent={}",
                                     _launcher_template_create_smoke_passed ? "PASS" : "FAIL",
                                     ToChar(project_file.wstring()),
                                     !fs::exists(Path(parent_directory) / L"Cancelled Project"));
                        }
                        if (frame >= 14u && _launcher_template_create_result_checked &&
                            !_launcher_template_create_capture_page_opened)
                        {
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_new_project_button);
                            _launcher_template_create_capture_page_opened = true;
                        }
                        if (frame >= 16u && _launcher_template_create_capture_page_opened &&
                            _launcher_project_name_input != nullptr &&
                            _launcher_project_name_input->GetContent() != "Visual Check")
                        {
                            _launcher_project_name_input->SetContent(String{});
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_project_name_input);
                            SendLauncherRoutedText(_launcher_widget.get(), "Visual Check");
                            if (_launcher_project_parent_input != nullptr)
                                _launcher_project_parent_input->SetContent(ToChar(parent_directory));
                        }
                    });
                }
                if (init_ctx._ui_only_window_smoke)
                {
                    const auto [initial_width, initial_height] = GetWindow().GetClientSize();
                    const HWND native_window = static_cast<HWND>(GetWindow().GetNativeWindowPtr());
                    _launcher_window_smoke_handle = _before_update.Subscribe(
                        [this, native_window, initial_width, initial_height]
                    {
                        const u64 frame = GetFrameCount();
                        if (frame == 40u)
                            GetWindow().SetClientSize(1200u, 700u);
                        if (frame == 55u)
                            GetWindow().SetClientSize(initial_width, initial_height);
                        if (frame == 70u && !_launcher_restore_thread.joinable())
                        {
                            GetWindow().Minimize();
                            _launcher_restore_thread = std::thread([native_window]
                            {
                                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                                ShowWindow(native_window, SW_RESTORE);
                                SetForegroundWindow(native_window);
                            });
                        }
                        if (frame == 110u)
                        {
                            const auto [width, height] = GetWindow().GetClientSize();
                            const Vector2f widget_size = _launcher_widget->GetSize();
                            _launcher_window_smoke_passed = _launcher_resize_event_count >= 2u &&
                                _launcher_minimize_seen && width > 0u && height > 0u &&
                                std::abs(widget_size.x - static_cast<f32>(width)) <= 1.0f &&
                                std::abs(widget_size.y - static_cast<f32>(height)) <= 1.0f &&
                                State() == EApplicationState::EApplicationState_Running;
                            LOG_INFO("[LauncherShell] window_smoke={} initial={}x{} client={}x{} widget={}x{} resize_events={} minimized={} state={}",
                                     _launcher_window_smoke_passed ? "PASS" : "FAIL", initial_width, initial_height,
                                     width, height, widget_size.x, widget_size.y, _launcher_resize_event_count,
                                     _launcher_minimize_seen, static_cast<u32>(State()));
                        }
                    });
                }
                _launcher_handoff_poll_handle = _before_update.Subscribe([this] { TickLauncherHandoff(); });
                _launcher_after_update_handle = _after_update.Subscribe([this]
                {
                    if (_launcher_state == EEditorLauncherState::kCommittingWorkspace && _stage_ui_mode_switched)
                        _committing_frame_rendered = true;
                });
                if (!init_ctx._launcher_handoff_smoke_spec.empty())
                {
                    _launcher_handoff_smoke_handle = _before_update.Subscribe([this] { TickLauncherHandoffSmoke(); });
                }
                return 0;
            }

            _stage_project_opened = true;
            _stage_assets_mounted = true;
            _stage_runtime_services = true;
            _stage_imgui_attached = !is_offscreen && !is_cpu_only;

            String stage_error_code;
            String stage_error_message;
            if (!RunStageRuntimeServices(false, _init_ctx, stage_error_code, stage_error_message) ||
                !RunStageLoadScene(false, _init_ctx, stage_error_code, stage_error_message) ||
                !RunStageEditorServices(false, _init_ctx, stage_error_code, stage_error_message) ||
                !RunStageCommitWorkspace(false, desc, stage_error_code, stage_error_message))
            {
                _initialization_error_code = std::move(stage_error_code);
                _initialization_error_message = std::move(stage_error_message);
                if (!_initialization_error_message.empty())
                    LOG_ERROR("{}", _initialization_error_message);
                Finalize();
                return 1;
            }

            _workspace_committed = !_is_batch_mode;
            _launcher_state = EEditorLauncherState::kWorkspaceReady;
            SaveAutomationSessionIfActive();
            LOG_INFO("EditorApp::Initialize {} cost {}ms", ret, timer.GetElapsedSinceLastMark());
            return ret;
        }
        void EditorApp::RefreshLauncherRecentProjects()
        {
            if (_launcher_recent_store == nullptr || _launcher_recent_content == nullptr)
                return;
            String warning;
            if (!_launcher_recent_store->Load(_launcher_recent_entries, warning))
                warning = "Recent projects could not be loaded.";
            _launcher_recent_item_buttons.clear();
            _launcher_recent_remove_buttons.clear();
            _launcher_recent_item_paths.clear();
            _launcher_selected_recent_index = -1;
            _launcher_recent_content->ClearChildren();
            if (_launcher_recent_entries.empty())
                _launcher_recent_content->AddChild<UI::Text>("No recent projects yet.");
            for (const auto &entry : _launcher_recent_entries)
            {
                const i32 row_index = static_cast<i32>(_launcher_recent_item_buttons.size());
                auto *row = _launcher_recent_content->AddChild<UI::HorizontalBox>();
                SetLinearSlot(row, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {900.0f, 34.0f});
                String label = entry._display_name.empty() ? ToChar(PathUtils::GetFileName(entry._project_file)) : entry._display_name;
                std::error_code error;
                if (!std::filesystem::exists(entry._project_file, error) || error)
                    label += "  (missing)";
                auto *open = row->AddChild<UI::Button>(label);
                SetLinearSlot(open, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {230.0f, 34.0f});
                String project_path = ToChar(entry._project_file);
                if (project_path.size() > 36u)
                    project_path = project_path.substr(0u, 10u) + "..." + project_path.substr(project_path.size() - 23u);
                auto *path_label = row->AddChild<UI::Text>(project_path);
                SetLinearSlot(path_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {0.0f, 34.0f});
                const WString project_file = entry._project_file;
                _launcher_recent_item_buttons.push_back(open);
                _launcher_recent_item_paths.push_back(project_file);
                open->OnMouseClick() += [this, row_index](UI::UIEvent &event)
                {
                    if (event._key_code == VK_RETURN)
                        OpenLauncherRecentItem(row_index);
                    else
                        SelectLauncherRecentItem(row_index, false);
                    event._is_handled = true;
                };
                open->OnMouseDoubleClick() += [this, row_index](UI::UIEvent &event)
                {
                    OpenLauncherRecentItem(row_index);
                    event._is_handled = true;
                };
                auto *remove = row->AddChild<UI::Button>("Remove");
                SetLinearSlot(remove, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {88.0f, 34.0f});
                _launcher_recent_remove_buttons.push_back(remove);
                remove->OnMouseClick() += [this, project_file, row_index](UI::UIEvent &event)
                {
                    const bool focus_was_remove = UI::UIManager::Get() != nullptr &&
                        UI::UIManager::Get()->GetFocusedElement() == _launcher_recent_remove_buttons[static_cast<size_t>(row_index)];
                    String error;
                    if (!_launcher_recent_store->Remove(project_file, error) && _launcher_status != nullptr)
                        _launcher_status->SetText(error);
                    RefreshLauncherRecentProjects();
                    if (focus_was_remove && UI::UIManager::Get() != nullptr)
                    {
                        if (!_launcher_recent_item_buttons.empty())
                        {
                            const i32 next_row = std::min(row_index,
                                static_cast<i32>(_launcher_recent_item_buttons.size()) - 1);
                            SelectLauncherRecentItem(next_row, true);
                        }
                        else if (_launcher_input != nullptr)
                        {
                            UI::UIManager::Get()->SetFocus(_launcher_input);
                        }
                    }
                    event._is_handled = true;
                };
            }
            if (!warning.empty() && _launcher_status != nullptr)
                _launcher_status->SetText(warning);
        }

        void EditorApp::SelectLauncherRecentItem(i32 index, bool focus_item)
        {
            if (index < 0 || index >= static_cast<i32>(_launcher_recent_item_buttons.size()))
            {
                _launcher_selected_recent_index = -1;
                for (UI::Button *button : _launcher_recent_item_buttons)
                {
                    if (button != nullptr)
                    {
                        button->GetStyleOverride().ClearOverride(UI::EUIButtonStyleOverride::kNormal);
                        button->InvalidateStyle();
                    }
                }
                return;
            }
            _launcher_selected_recent_index = index;
            const auto *ui_theme = UI::UIManager::Get() != nullptr ? UI::UIManager::Get()->GetTheme() : nullptr;
            for (i32 i = 0; i < static_cast<i32>(_launcher_recent_item_buttons.size()); ++i)
            {
                UI::Button *button = _launcher_recent_item_buttons[static_cast<size_t>(i)];
                if (button == nullptr)
                    continue;
                if (i == index && ui_theme != nullptr)
                {
                    UI::UIControlVisual selected_visual = ui_theme->_button_style._normal;
                    selected_visual._background._type = UI::EUIBrushType::kColor;
                    selected_visual._background._tint = ui_theme->_colors._surface_hovered;
                    selected_visual._border_color = ui_theme->_colors._accent;
                    selected_visual._border_width = Vector4f(1.0f);
                    selected_visual._content_color = ui_theme->_colors._text_primary;
                    button->GetStyleOverride().SetNormal(selected_visual);
                }
                else
                {
                    button->GetStyleOverride().ClearOverride(UI::EUIButtonStyleOverride::kNormal);
                }
                button->InvalidateStyle();
            }
            const WString &project_file = _launcher_recent_item_paths[static_cast<size_t>(index)];
            if (_launcher_input != nullptr)
                _launcher_input->SetContent(ToChar(project_file));
            if (_launcher_status != nullptr)
            {
                std::error_code error;
                if (!std::filesystem::exists(project_file, error) || error)
                    _launcher_status->SetText("Selected recent project is missing on disk (file_missing).");
                else
                {
                    const String &name = _launcher_recent_entries[static_cast<size_t>(index)]._display_name;
                    _launcher_status->SetText(std::format("Selected {}. Double-click, press Enter, or click Open Project.",
                                                          name.empty() ? ToChar(PathUtils::GetFileName(project_file)) : name));
                }
            }
            UI::Button *selected_button = _launcher_recent_item_buttons[static_cast<size_t>(index)];
            if (focus_item && selected_button != nullptr && UI::UIManager::Get() != nullptr)
            {
                UI::UIManager::Get()->SetFocusVisible(true);
                UI::UIManager::Get()->SetFocus(selected_button);
            }
            if (_launcher_recent_list != nullptr && selected_button != nullptr)
                _launcher_recent_list->EnsureElementVisible(selected_button);
        }

        void EditorApp::OpenLauncherRecentItem(i32 index)
        {
            if (index < 0 || index >= static_cast<i32>(_launcher_recent_item_paths.size()))
                return;
            SelectLauncherRecentItem(index, false);
            const WString project_file = _launcher_recent_item_paths[static_cast<size_t>(index)];
            std::error_code error;
            if (!std::filesystem::exists(project_file, error) || error)
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Preflight failed: The project file does not exist. (file_missing)");
                return;
            }
            HandleLauncherOpen(project_file);
        }

        Vector2f EditorApp::LauncherRecentScrollOffset() const
        {
            return _launcher_recent_list != nullptr ? _launcher_recent_list->ScrollOffset() : Vector2f::kZero;
        }

        Vector2f EditorApp::LauncherRecentTargetOffset() const
        {
            return _launcher_recent_list != nullptr ? _launcher_recent_list->TargetOffset() : Vector2f::kZero;
        }

        void EditorApp::HandleLauncherOpen(const WString &project_file)
        {
            if (_init_ctx._ui_only_native_input_smoke)
            {
                if (_launcher_open_request.has_value())
                {
                    const WString pending_path = PathUtils::FormatFilePath(_launcher_open_request->_project_file);
                    const WString incoming_path = PathUtils::FormatFilePath(project_file);
                    if (_wcsicmp(pending_path.c_str(), incoming_path.c_str()) == 0)
                        return;
                    if (_launcher_status != nullptr)
                        _launcher_status->SetText("A project open request is already pending.");
                    return;
                }
                if (_launcher_status == nullptr || project_file.empty())
                {
                    if (_launcher_status != nullptr)
                        _launcher_status->SetText("Select a project file first.");
                    return;
                }
                ProjectPreflightResult result = PreflightProject(project_file);
                if (!result._is_valid)
                {
                    _launcher_status->SetText(std::format("{} ({})", result._message, result._error_code));
                    return;
                }
                _launcher_open_request = std::move(result);
                _launcher_status->SetText(std::format("{} is valid. Workspace handoff is not available yet.",
                                                      _launcher_open_request->_display_name));
                LOG_INFO(L"[Launcher] Project preflight passed for {}", _launcher_open_request->_project_file);
                return;
            }

            if (_launcher_state != EEditorLauncherState::kBrowsing || _launcher_create_in_progress)
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("A project open request is already in progress.");
                return;
            }
            if (_launcher_status == nullptr || project_file.empty())
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Select a project file first.");
                return;
            }

            if (_launcher_preflight_thread.joinable())
                _launcher_preflight_thread.join();

            ++_launcher_open_request_id;
            const u64 request_id = _launcher_open_request_id;
            _launcher_state = EEditorLauncherState::kPreflighting;
            _launcher_load_stage = EProjectLoadStage::kNone;
            _launcher_load_cancel_requested = false;
            _last_handoff_failure.reset();
            _launcher_open_request.reset();
            _launcher_preflight_result_ready.store(false, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lock(_launcher_preflight_mutex);
                _launcher_preflight_result.reset();
                _launcher_preflight_result_request_id = 0u;
            }

            SetLauncherControlsInteractive(false);
            if (_launcher_cancel_load_button != nullptr)
            {
                _launcher_cancel_load_button->SetVisibility(UI::EVisibility::kVisible);
                _launcher_cancel_load_button->SetInteractiveEnabled(true);
            }
            _launcher_status->SetText("Preflighting project...");

            _launcher_preflight_thread = std::thread([this, project_file, request_id]()
            {
                ProjectPreflightResult result = PreflightProject(project_file);
                if (result._is_valid && ShouldInjectHandoffFailure("Preflight"))
                {
                    result._is_valid = false;
                    result._error_code = "preflight_injected_failure";
                    result._message = "Injected failure at Preflight.";
                }
                {
                    std::lock_guard<std::mutex> lock(_launcher_preflight_mutex);
                    _launcher_preflight_result = std::move(result);
                    _launcher_preflight_result_request_id = request_id;
                }
                _launcher_preflight_result_ready.store(true, std::memory_order_release);
            });
        }

        void EditorApp::CancelLauncherOpen()
        {
            if (_launcher_state != EEditorLauncherState::kPreflighting &&
                _launcher_state != EEditorLauncherState::kLoadingProject)
                return;

            _launcher_load_cancel_requested = true;
            if (_launcher_cancel_load_button != nullptr)
                _launcher_cancel_load_button->SetInteractiveEnabled(false);
            if (_launcher_status != nullptr)
                _launcher_status->SetText("Cancelling project open...");
            LOG_INFO("[LauncherHandoff] Cancel requested during state={} stage={}",
                     static_cast<u32>(_launcher_state), ProjectLoadStageName(_launcher_load_stage));
        }

        void EditorApp::SetLauncherControlsInteractive(bool enabled)
        {
            if (_launcher_input != nullptr)
                _launcher_input->SetInteractiveEnabled(enabled);
            if (_launcher_action != nullptr)
                _launcher_action->SetInteractiveEnabled(enabled);
            if (_launcher_browse_button != nullptr)
                _launcher_browse_button->SetInteractiveEnabled(enabled);
            if (_launcher_new_project_button != nullptr)
                _launcher_new_project_button->SetInteractiveEnabled(enabled);
            if (_launcher_theme_button != nullptr)
                _launcher_theme_button->SetInteractiveEnabled(enabled);
            SetContainerChildrenInteractive(_launcher_recent_content, enabled);
            if (_launcher_cancel_load_button != nullptr && enabled)
                _launcher_cancel_load_button->SetVisibility(UI::EVisibility::kCollapsed);
        }

        void EditorApp::CaptureLauncherBaselineSnapshot()
        {
            _launcher_baseline = {};
            _launcher_baseline._captured = true;
            _launcher_baseline._engine_config = g_engine_config;
            _launcher_baseline._engine_config_path = Application::GetEngineConfigPath();
            _launcher_baseline._engine_config_fallback_path = Application::GetEngineConfigFallbackPath();
            _launcher_baseline._app_cache_path = Application::GetAppCachePath();
            _launcher_baseline._project_root_path = Application::GetStoredProjectRootPath();
            _launcher_baseline._editor_config = _editor_config;
            _launcher_baseline._theme_overridden = _launcher_theme_overridden;
            if (GetWindowPtr() != nullptr)
            {
                const auto [w, h] = GetWindow().GetClientSize();
                _launcher_baseline._window_width = w;
                _launcher_baseline._window_height = h;
                _launcher_baseline._window_title = GetWindow().GetTitle();
            }
        }

        void EditorApp::DestroyLauncherUI()
        {
            if (_launcher_widget != nullptr)
            {
                if (auto *ui_manager = UI::UIManager::Get())
                    ui_manager->UnRegisterWidget(_launcher_widget.get());
                _launcher_widget.reset();
            }
            _launcher_recent_item_buttons.clear();
            _launcher_recent_remove_buttons.clear();
            _launcher_recent_item_paths.clear();
            _launcher_selected_recent_index = -1;
            _launcher_root = nullptr;
            _launcher_recent_content = nullptr;
            _launcher_recent_list = nullptr;
            _launcher_input = nullptr;
            _launcher_action = nullptr;
            _launcher_cancel_load_button = nullptr;
            _launcher_theme_button = nullptr;
            _launcher_browse_button = nullptr;
            _launcher_new_project_button = nullptr;
            _launcher_create_action = nullptr;
            _launcher_create_back_action = nullptr;
            _launcher_project_parent_browse = nullptr;
            _launcher_status = nullptr;
            _launcher_browser_page = nullptr;
            _launcher_create_page = nullptr;
            _launcher_template_picker = nullptr;
            _launcher_templates.clear();
            _launcher_project_name_input = nullptr;
            _launcher_project_parent_input = nullptr;
            _launcher_project_path_preview = nullptr;
            _launcher_create_status = nullptr;
        }

        void EditorApp::TickLauncherHandoff()
        {
            if (_launcher_state == EEditorLauncherState::kBrowsing ||
                _launcher_state == EEditorLauncherState::kWorkspaceReady ||
                _launcher_state == EEditorLauncherState::kRollingBack ||
                _launcher_state == EEditorLauncherState::kShuttingDown)
                return;

            if (State() == EApplicationState::EApplicationState_Exit)
                return;

            if (_launcher_state == EEditorLauncherState::kCommittingWorkspace)
            {
                if (!_committing_frame_rendered)
                    return;

                const ProjectPreflightResult opened = _launcher_open_request.value_or(ProjectPreflightResult{});
                DestroyLauncherUI();
                _workspace_committed = true;
                SetCanPersistEngineConfig(true);
                _launcher_state = EEditorLauncherState::kWorkspaceReady;
                _launcher_load_stage = EProjectLoadStage::kNone;
                _launcher_open_request.reset();

                if (_launcher_recent_store != nullptr && !opened._project_file.empty())
                {
                    String recent_error;
                    if (!_launcher_recent_store->RecordOpened(opened._project_file, opened._display_name, recent_error))
                        LOG_WARNING("[LauncherHandoff] Failed to record recent project: {}", recent_error);
                }
                SaveAutomationSessionIfActive();
                LOG_INFO(L"[LauncherHandoff] Workspace committed for {} ({})",
                         opened._project_file, ToWChar(opened._display_name));
                return;
            }

            if (_launcher_state == EEditorLauncherState::kPreflighting)
            {
                if (!_launcher_preflight_result_ready.load(std::memory_order_acquire))
                    return;

                if (_launcher_preflight_thread.joinable())
                    _launcher_preflight_thread.join();
                _launcher_preflight_result_ready.store(false, std::memory_order_release);

                std::optional<ProjectPreflightResult> result;
                u64 result_request_id = 0u;
                {
                    std::lock_guard<std::mutex> lock(_launcher_preflight_mutex);
                    result = std::move(_launcher_preflight_result);
                    result_request_id = _launcher_preflight_result_request_id;
                    _launcher_preflight_result.reset();
                }

                if (_launcher_load_cancel_requested || result_request_id != _launcher_open_request_id)
                {
                    _launcher_load_cancel_requested = false;
                    _launcher_state = EEditorLauncherState::kBrowsing;
                    _launcher_load_stage = EProjectLoadStage::kNone;
                    SetLauncherControlsInteractive(true);
                    if (_launcher_status != nullptr)
                        _launcher_status->SetText("Project open cancelled.");
                    return;
                }

                if (!result.has_value() || !result->_is_valid)
                {
                    const String error_code = result ? result->_error_code : String("preflight_no_result");
                    const String message = result ? result->_message : String("Preflight returned no result.");
                    _last_handoff_failure = ProjectHandoffFailure{
                        ._stage = EProjectLoadStage::kNone,
                        ._error_code = error_code,
                        ._message = message,
                        ._project_file = result ? result->_project_file : WString{}
                    };
                    _launcher_state = EEditorLauncherState::kBrowsing;
                    _launcher_load_stage = EProjectLoadStage::kNone;
                    SetLauncherControlsInteractive(true);
                    if (_launcher_status != nullptr)
                        _launcher_status->SetText(std::format("Preflight failed: {} ({})", message, error_code));
                    LOG_ERROR("[LauncherHandoff] Preflight failed: {} ({})", message, error_code);
                    return;
                }

                CaptureLauncherBaselineSnapshot();
                _launcher_open_request = std::move(*result);
                _launcher_state = EEditorLauncherState::kLoadingProject;
                _launcher_load_stage = EProjectLoadStage::kBindProject;
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Loading project: BindProject...");
                return;
            }

            if (_launcher_state != EEditorLauncherState::kLoadingProject || !_launcher_open_request.has_value())
                return;

            if (_launcher_load_cancel_requested)
            {
                const WString project_file = _launcher_open_request->_project_file;
                _last_handoff_failure = ProjectHandoffFailure{
                    ._stage = _launcher_load_stage,
                    ._error_code = "cancelled",
                    ._message = "Project load cancelled by user.",
                    ._project_file = project_file
                };
                RollbackProjectStages(true);
                if (_launcher_status != nullptr)
                    _launcher_status->SetText(std::format("Project load cancelled at {}.",
                                                          ProjectLoadStageName(_last_handoff_failure->_stage)));
                return;
            }

            const ProjectPreflightResult request = *_launcher_open_request;
            const EProjectLoadStage stage = _launcher_load_stage;
            String error_code;
            String error_message;
            bool ok = false;

            switch (stage)
            {
            case EProjectLoadStage::kBindProject:
                _handoff_desc = {};
                _handoff_desc._window_width = 1600u;
                _handoff_desc._window_height = 900u;
                _handoff_desc._gameview_width = 1600u;
                _handoff_desc._gameview_height = 900u;
                _handoff_desc._window_flags = _desc._window_flags;
                ok = RunStageBindProject(true, request, _handoff_desc, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kMountAssets;
                break;
            case EProjectLoadStage::kMountAssets:
                ok = RunStageMountAssets(request, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kRuntimeServices;
                break;
            case EProjectLoadStage::kRuntimeServices:
                ok = RunStageRuntimeServices(true, _init_ctx, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kLoadScene;
                break;
            case EProjectLoadStage::kLoadScene:
                ok = RunStageLoadScene(true, _init_ctx, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kEditorServices;
                break;
            case EProjectLoadStage::kEditorServices:
                ok = RunStageEditorServices(true, _init_ctx, error_code, error_message);
                if (ok)
                    _launcher_load_stage = EProjectLoadStage::kCommitWorkspace;
                break;
            case EProjectLoadStage::kCommitWorkspace:
                _launcher_state = EEditorLauncherState::kCommittingWorkspace;
                _committing_frame_rendered = false;
                ok = RunStageCommitWorkspace(true, _handoff_desc, error_code, error_message);
                break;
            default:
                error_code = "invalid_stage";
                error_message = "Invalid project load stage.";
                ok = false;
                break;
            }

            if (!ok)
            {
                LOG_ERROR("[LauncherHandoff] Stage {} failed: {} ({})",
                          ProjectLoadStageName(stage), error_message, error_code);
                _last_handoff_failure = ProjectHandoffFailure{
                    ._stage = stage,
                    ._error_code = error_code,
                    ._message = error_message,
                    ._project_file = request._project_file
                };
                RollbackProjectStages(true);
                if (_launcher_status != nullptr)
                {
                    _launcher_status->SetText(std::format("{} failed: {} ({})",
                                                          ProjectLoadStageName(stage), error_message, error_code));
                }
                return;
            }

            if (_launcher_state == EEditorLauncherState::kLoadingProject && _launcher_status != nullptr)
            {
                _launcher_status->SetText(std::format("Loading project: {}...",
                                                      ProjectLoadStageName(_launcher_load_stage)));
            }
        }

        bool EditorApp::RunStageBindProject(bool from_launcher, const ProjectPreflightResult &request,
                                            ApplicationDesc &desc, String &out_error_code, String &out_error_message)
        {
            if (!from_launcher)
                return true;

            auto &proj_mgr = ProjectManager::Get();
            if (!proj_mgr.OpenProject(request._project_file))
            {
                out_error_code = "open_project_failed";
                out_error_message = std::format("Failed to open project descriptor '{}'.",
                                                ToChar(request._project_file));
                return false;
            }
            _stage_project_opened = true;

            Project &project = proj_mgr.CurrentProject();
            Application::SetProjectRootPath(project.RootDirectory());
            Application::SetAppCachePath(project.LibraryDirectory());
            ResourceMgr::ConfigProject(&project);
            Application::LoadEngineConfig();
            if (_init_ctx._graphics_mode == EApplicationGraphicsMode::kNone)
                g_engine_config.isMultiThreadRender = false;

            _camera_controller = MakeScope<FirstPersonCameraController>();
            LoadEditorConfig(desc, true);
            if (_init_ctx._render_width != 0u && _init_ctx._render_height != 0u)
            {
                desc._gameview_width = _init_ctx._render_width;
                desc._gameview_height = _init_ctx._render_height;
            }
            if (!_init_ctx._scene_path.empty())
                _opened_scene_path = _init_ctx._scene_path;

            if (ShouldInjectHandoffFailure("BindProject"))
            {
                out_error_code = "bind_project_injected_failure";
                out_error_message = "Injected failure at BindProject.";
                return false;
            }
            return true;
        }

        bool EditorApp::RunStageMountAssets(const ProjectPreflightResult &request, String &out_error_code,
                                            String &out_error_message)
        {
            (void) request;
            if (!ProjectManager::Get().HasOpenedProject())
            {
                out_error_code = "project_not_open";
                out_error_message = "No project is bound before mounting assets.";
                return false;
            }

            const Project &project = ProjectManager::Get().CurrentProject();
            ResourceMgrProjectMountConfig mount_cfg;
            mount_cfg._project_root = project.RootDirectory();
            mount_cfg._project_asset_root = project.AssetDirectory();
            mount_cfg._project_library_root = project.LibraryDirectory();
            mount_cfg._project_database_path = Path(project.LibraryDirectory()) / "AssetDatabase.json";
            mount_cfg._cache_root = project.LibraryDirectory();
            mount_cfg._fallback_cache_root = _launcher_baseline._captured
                ? Path(_launcher_baseline._app_cache_path)
                : Path(Application::GetAppCachePath());
            mount_cfg._read_only = project.IsReadOnly();

            if (ResourceMgr::Get().MountProject(mount_cfg) != 0)
            {
                out_error_code = "mount_assets_failed";
                out_error_message = std::format("Failed to mount project assets under '{}'.",
                                                ToChar(project.RootDirectory()));
                return false;
            }
            _stage_assets_mounted = true;

            if (ShouldInjectHandoffFailure("MountAssets"))
            {
                out_error_code = "mount_assets_injected_failure";
                out_error_message = "Injected failure at MountAssets.";
                return false;
            }
            return true;
        }

        bool EditorApp::RunStageRuntimeServices(bool from_launcher, const ApplicationInitContext &ctx,
                                                String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (from_launcher)
            {
                if (!InitializeProjectServicesForHandoff(ctx))
                {
                    out_error_code = "runtime_services_init_failed";
                    out_error_message = "Failed to initialize runtime project services.";
                    return false;
                }
                _stage_runtime_services = true;
            }

            if (!is_cpu_only)
            {
                _plugin_manager = MakeScope<PluginManager>();
                if (!_plugin_manager->Initialize())
                {
                    LOG_ERROR("[Plugin] Failed to initialize PluginManager");
                    _plugin_manager.reset();
                    out_error_code = "plugin_manager_init_failed";
                    out_error_message = "Failed to initialize PluginManager.";
                    return false;
                }
                _plugin_manager->SetProgressCallback([this, tasks = std::map<String, EditorProgressHandle>{}]
                    (const char *title, const char *message, u64 completed, EPluginProgressState state) mutable
                {
                    const String key = title ? title : "Plugin task";
                    if (state == EPluginProgressState::kBegin)
                    {
                        auto found = tasks.find(key);
                        if (found != tasks.end())
                            found->second.Cancel();
                        tasks[key] = _progress_service.BeginTask(key, 0, false);
                    }
                    auto found = tasks.find(key);
                    if (found == tasks.end())
                        return;
                    auto &handle = found->second;
                    handle.SetCompleted(completed);
                    handle.SetMessage(message ? message : "");
                    if (state == EPluginProgressState::kCompleted)
                        handle.Complete();
                    else if (state == EPluginProgressState::kFailed)
                        handle.Fail(message ? message : "Plugin task failed");
                    else if (state == EPluginProgressState::kCancelled)
                        handle.Cancel();
                    if (state != EPluginProgressState::kBegin && state != EPluginProgressState::kRunning)
                        tasks.erase(found);
                });
                _plugin_tick_handle = _before_update.Subscribe([this]
                {
                    if (_plugin_manager)
                        _plugin_manager->Tick(TimeMgr::s_delta_time);
                });
                LOG_INFO("[Plugin] Editor host initialized");
                _plugin_manager->ScanPlugins({(fs::path(Application::GetAiluRoot()) / L"Plugins").wstring(),
                    (fs::path(ProjectManager::Get().CurrentProject().RootDirectory()) / L"Plugins").wstring()});
            }

            if (!is_offscreen && !is_cpu_only)
            {
                _p_input_layer = AL_NEW_TAG(EMemoryTag::kEditor, InputLayer);
                PushLayer(_p_input_layer);
                _stage_input_layer_pushed = true;
            }

            if (!is_cpu_only)
            {
                _pipeline = AL_NEW_TAG(EMemoryTag::kEditor, Render::RenderPipeline);
                Render::RenderPipeline::Register(_pipeline);
            }

            if (from_launcher && ShouldInjectHandoffFailure("RuntimeServices"))
            {
                out_error_code = "runtime_services_injected_failure";
                out_error_message = "Injected failure at RuntimeServices.";
                return false;
            }
            return true;
        }

        bool EditorApp::RunStageLoadScene(bool from_launcher, const ApplicationInitContext &ctx,
                                          String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (!is_cpu_only)
            {
                Selection::RemoveSlection();
                if (!ctx._scene_path.empty())
                {
                    _opened_scene_path = ctx._scene_path;
                }
                else
                {
                    const String startup_scene = ResolveStartupScenePath();
                    if (!from_launcher && !_opened_scene_path.empty())
                    {
                        Path resolved_scene_path;
                        std::error_code fs_error;
                        if (!ResourceMgr::TryResolveAssetUri(_opened_scene_path, resolved_scene_path) ||
                            !fs::exists(resolved_scene_path, fs_error) || fs_error)
                        {
                            if (!startup_scene.empty())
                            {
                                LOG_WARNING("[EditorApp] Cached scene '{}' not found in project; falling back to startup scene '{}'.",
                                            _opened_scene_path, startup_scene);
                                _opened_scene_path = startup_scene;
                            }
                        }
                    }
                    else
                    {
                        _opened_scene_path = startup_scene;
                    }
                }

                if (_opened_scene_path.empty())
                {
                    out_error_code = "scene_not_found";
                    out_error_message = "failed to load scene: no startup scene configured";
                    return false;
                }
                if (from_launcher && ShouldInjectHandoffFailure("LoadScene"))
                {
                    out_error_code = "load_scene_injected_failure";
                    out_error_message = "Injected failure at LoadScene.";
                    return false;
                }
                const auto opened_scene = SceneManagement::SceneMgr::Get().OpenScene(_opened_scene_path);
                if (opened_scene == nullptr)
                {
                    out_error_code = "scene_not_found";
                    out_error_message = std::format("failed to load scene '{}'", _opened_scene_path);
                    return false;
                }
            }
            if (!is_cpu_only && (is_offscreen || _is_batch_mode))
            {
                if (auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene(); active_scene != nullptr)
                {
                    if (auto *main_camera = active_scene->FindMainCamera(); main_camera != nullptr)
                        Camera::sCurrent = main_camera;
                }
                if (auto *target = GetOffscreenTarget(); target != nullptr && Camera::sCurrent != nullptr)
                {
                    Camera::sCurrent->OutputSize(target->Width(), target->Height());
                    Camera::sCurrent->TargetTexture(target);
                }
            }
            return true;
        }

        bool EditorApp::RunStageEditorServices(bool from_launcher, const ApplicationInitContext &ctx,
                                               String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (from_launcher && !is_offscreen && !is_cpu_only && !_stage_imgui_attached)
            {
                if (!CreateAndPushImGuiLayerForHandoff())
                {
                    out_error_code = "imgui_init_failed";
                    out_error_message = "Failed to initialize ImGui layer.";
                    return false;
                }
                _stage_imgui_attached = true;
            }

            if (!is_offscreen && !is_cpu_only)
            {
                LoadEditorResource();
                UI::ObjectAssetDropdown::SetAssetIconProvider([](Asset *asset)
                { return AssetTypeRegistry::Get().GetTypeIcon(asset); });
                if (!_is_batch_mode)
                    ResourceMgr::Get().MigrateLegacyAssetDocuments();
                InitializeEditorTheme();
            }

            if (!is_cpu_only && !_editor_registries_registered)
            {
                RegisterComponentEditors();
                RegisterPlaceActors();
                RegisterDefaultComponentDescriptors();
                AutomationAdapterRegistry::Get().Initialize();
                _editor_registries_registered = true;
            }

            if (!_console_registry)
                _console_registry = MakeScope<ConsoleCommandRegistry>();

            _view_capture_service = MakeScope<ViewCaptureService>();
            _view_capture_tick_handle = _before_update.Subscribe([this]
            {
                if (_view_capture_service)
                    _view_capture_service->Tick();
            });
            _view_capture_render_handle = _before_render.Subscribe([this]
            {
                if (_view_capture_service)
                    _view_capture_service->BeforeRender();
            });

            _automation_service = MakeScope<EditorAutomationService>();
            _automation_service->Initialize();
            _automation_tick_handle = _before_update.Subscribe([this]
            {
                if (_automation_service)
                    _automation_service->Tick();
            });

            _agent_dock_service = MakeScope<AgentDockService>();
            _agent_dock_service->SetRegistry(&_automation_service->Registry());
            _agent_dock_tick_handle = _before_update.Subscribe([this]
            {
                if (_agent_dock_service)
                    _agent_dock_service->Tick();
            });

            _gameplay_session = MakeScope<GameplayRunSession>();
            _gameplay_tick_handle = _before_update.Subscribe([this]
            {
                if (_gameplay_session)
                    _gameplay_session->Tick();
            });
            _gameplay_service = MakeScope<AutomationGameplayService>(*_gameplay_session, _view_capture_service.get());
            _gameplay_service->Register(_automation_service->Registry());
            {
                AutomationSceneService::Register(_automation_service->Registry());
                AutomationAssetService::Register(_automation_service->Registry());
                AutomationContentService::Register(_automation_service->Registry());
                AutomationReflectionService::Register(_automation_service->Registry());
                AutomationWriteService::Register(_automation_service->Registry());
                AutomationDestructiveService::Register(_automation_service->Registry());
                AutomationCaptureService::Register(_automation_service->Registry(), *_view_capture_service);
                RegisterEditorAutomationMethods(_automation_service->Registry(), _view_capture_service.get());
                const u32 automation_command_count =
                    RegisterAutomationConsoleCommands(*_console_registry, _automation_service->Registry());
                LOG_INFO("Registered {} automation commands in Terminal", automation_command_count);
            }

            if (_plugin_manager != nullptr)
            {
                _plugin_automation_host = MakeScope<EditorPluginAutomationHost>(_automation_service->Registry());
                _plugin_manager->SetAutomationService(_plugin_automation_host.get());
                if (!_is_batch_mode)
                {
                    _plugin_manager->LoadAutoloadPlugins();
                    if (!_startup_plugin_path.empty())
                        _plugin_manager->LoadPlugin(_startup_plugin_path);
                }
                AIAssistantService::Get().SetRegistry(&_automation_service->Registry());
                AIAssistantService::Get().SetProvider(MakeScope<DemoAIProvider>());
            }

            if (!is_cpu_only && !_is_batch_mode)
            {
                _pipe_server = MakeScope<AutomationPipeServer>();
                _pipe_server->Initialize(*_automation_service, _automation_host_policy);
            }

            if (from_launcher && ShouldInjectHandoffFailure("EditorServices"))
            {
                out_error_code = "editor_services_injected_failure";
                out_error_message = "Injected failure at EditorServices.";
                return false;
            }
            return true;
        }

        bool EditorApp::RunStageCommitWorkspace(bool from_launcher, const ApplicationDesc &desc,
                                                String &out_error_code, String &out_error_message)
        {
            const bool is_offscreen = _init_ctx._graphics_mode == EApplicationGraphicsMode::kOffscreen;
            const bool is_cpu_only = _init_ctx._graphics_mode == EApplicationGraphicsMode::kNone;

            if (from_launcher && _launcher_widget != nullptr)
            {
                if (auto *ui_manager = UI::UIManager::Get())
                    ui_manager->UnRegisterWidget(_launcher_widget.get());
            }

            if (!is_offscreen && !is_cpu_only && !_is_batch_mode)
            {
                _p_editor_layer = AL_NEW_TAG(EMemoryTag::kEditor, EditorLayer);
                PushLayer(_p_editor_layer);
                _stage_editor_layer_pushed = true;
            }

            _is_playing_mode = false;
            _is_simulate_mode = false;

            if (!is_offscreen && !is_cpu_only)
                ConfigureResourceReloading();

            if (from_launcher)
            {
                SetUIOnlyMode(false);
                _stage_ui_mode_switched = true;

                if (GetWindowPtr() != nullptr)
                {
                    const u32 target_w = desc._window_width > 0u ? desc._window_width : 1600u;
                    const u32 target_h = desc._window_height > 0u ? desc._window_height : 900u;
                    GetWindow().SetMinimumClientSize(640u, 480u);
                    const auto [cur_w, cur_h] = GetWindow().GetClientSize();
                    if (cur_w != target_w || cur_h != target_h)
                    {
                        GetWindow().SetClientSize(static_cast<u16>(target_w), static_cast<u16>(target_h));
                        Render::GraphicsContext::Get().ApplyPendingSwapChainResizes();
                        Render::RenderTexture::s_backbuffer = Render::RenderTexture::WindowBackBuffer(GetWindowPtr());
                    }
                    GetWindow().SetTitle(g_engine_config.isMultiThreadRender ? "AiluEngine -mt" : "AiluEngine");
                }

                if (!is_cpu_only && g_engine_config.isMultiThreadRender)
                {
                    SetMultiThreadRendering(true);
                    _stage_mt_switched = true;
                }

                if (ShouldInjectHandoffFailure("CommitWorkspace"))
                {
                    out_error_code = "commit_workspace_injected_failure";
                    out_error_message = "Injected failure at CommitWorkspace.";
                    return false;
                }
            }
            return true;
        }

        void EditorApp::ShutdownEditorServices()
        {
            _before_update.Unsubscribe(_plugin_tick_handle);
            _plugin_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_automation_tick_handle);
            _automation_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_view_capture_tick_handle);
            _view_capture_tick_handle = Delegate<>::kInvalidHandle;
            _before_render.Unsubscribe(_view_capture_render_handle);
            _view_capture_render_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_gameplay_tick_handle);
            _gameplay_tick_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_agent_dock_tick_handle);
            _agent_dock_tick_handle = Delegate<>::kInvalidHandle;

            // Batch mode has no EditorLayer, but ImGui, previews and the pipeline can still own in-flight GPU resources.
            SetMultiThreadRendering(false);
            if (g_pGfxContext != nullptr)
                g_pGfxContext->WaitForGpu();

            if (_p_editor_layer != nullptr)
            {
                if (_stage_editor_layer_pushed)
                {
                    GetLayerStack().PopLayer(_p_editor_layer);
                }
                AL_DELETE(_p_editor_layer);
                _p_editor_layer = nullptr;
                _stage_editor_layer_pushed = false;
            }
            if (_pipe_server)
            {
                _pipe_server->Finalize();
                _pipe_server.reset();
            }
            if (_plugin_manager)
            {
                _plugin_manager->Shutdown();
                _plugin_manager.reset();
            }
            if (_plugin_automation_host)
            {
                _plugin_automation_host->UnregisterAll();
                _plugin_automation_host.reset();
            }
            if (_agent_dock_service)
            {
                _agent_dock_service->Shutdown();
                _agent_dock_service.reset();
            }
            if (_gameplay_service)
            {
                _gameplay_service->Shutdown();
                _gameplay_service.reset();
            }
            if (_gameplay_session)
                _gameplay_session.reset();
            if (_view_capture_service)
            {
                _view_capture_service->Shutdown();
                _view_capture_service.reset();
            }
            if (_automation_service)
            {
                _automation_service->Finalize();
                _automation_service.reset();
            }
            AssetPreviewGenerator::Shutdown();
            AssetTypeRegistry::Get().ClearProjectPreviews();
            if (_stage_imgui_attached)
            {
                DestroyImGuiLayerForRollback();
                _stage_imgui_attached = false;
            }
            if (_is_resource_reload_configured)
            {
                ResourceMgr::SetFileWatchService(nullptr);
                _resource_reload_service.Clear();
                _file_change_dispatcher.Clear();
                _file_watch_service.Clear();
                _watched_theme_paths.clear();
                _is_resource_reload_configured = false;
            }
            if (_is_multi_thread_rendering.load())
                SetMultiThreadRendering(false);
            Render::RenderPipeline::Register(nullptr);
            AL_DELETE(_pipeline);
            _pipeline = nullptr;
            if (_p_input_layer != nullptr)
            {
                if (_stage_input_layer_pushed)
                    GetLayerStack().PopLayer(_p_input_layer);
                AL_DELETE(_p_input_layer);
                _p_input_layer = nullptr;
                _stage_input_layer_pushed = false;
            }
            Camera::sScene = nullptr;
            Camera::sCurrent = nullptr;
            AL_DELETE(_p_scene_camera);
            _p_scene_camera = nullptr;
            _camera_controller.reset();
            _opened_scene_path.clear();
            Selection::RemoveSlection();
            _console_registry.reset();
        }

        void EditorApp::RollbackProjectStages(bool restore_launcher_ui)
        {
            _launcher_state = EEditorLauncherState::kRollingBack;
            _launcher_load_cancel_requested = false;
            _committing_frame_rendered = false;

            if (_stage_mt_switched || _is_multi_thread_rendering.load())
            {
                SetMultiThreadRendering(false);
                _stage_mt_switched = false;
            }
            if (_stage_ui_mode_switched)
            {
                SetUIOnlyMode(true);
                _stage_ui_mode_switched = false;
            }
            SetCanPersistEngineConfig(false);
            _workspace_committed = false;

            ShutdownEditorServices();

            if (_stage_runtime_services)
            {
                ShutdownProjectServicesForHandoff();
                _stage_runtime_services = false;
            }
            if (_stage_assets_mounted)
            {
                const Path fallback_cache = _launcher_baseline._captured
                    ? Path(_launcher_baseline._app_cache_path)
                    : Path{};
                ResourceMgr::Get().UnmountProject(fallback_cache);
                _stage_assets_mounted = false;
            }
            if (_stage_project_opened)
            {
                ProjectManager::Get().CloseProject();
                _stage_project_opened = false;
            }

            if (_launcher_baseline._captured)
            {
                g_engine_config = _launcher_baseline._engine_config;
                Application::SetEngineConfigPath(_launcher_baseline._engine_config_path,
                                                 _launcher_baseline._engine_config_fallback_path);
                Application::SetAppCachePath(_launcher_baseline._app_cache_path);
                Application::SetProjectRootPath(_launcher_baseline._project_root_path);
                _editor_config = _launcher_baseline._editor_config;
                _launcher_theme_overridden = _launcher_baseline._theme_overridden;
                if (restore_launcher_ui && GetWindowPtr() != nullptr)
                {
                    GetWindow().SetMinimumClientSize(800u, 560u);
                    const auto [cur_w, cur_h] = GetWindow().GetClientSize();
                    if (cur_w != _launcher_baseline._window_width || cur_h != _launcher_baseline._window_height)
                    {
                        GetWindow().SetClientSize(static_cast<u16>(_launcher_baseline._window_width),
                                                  static_cast<u16>(_launcher_baseline._window_height));
                        Render::GraphicsContext::Get().ApplyPendingSwapChainResizes();
                        Render::RenderTexture::s_backbuffer = Render::RenderTexture::WindowBackBuffer(GetWindowPtr());
                    }
                    GetWindow().SetTitle(_launcher_baseline._window_title);
                }
            }

            _launcher_open_request.reset();
            _launcher_load_stage = EProjectLoadStage::kNone;

            if (restore_launcher_ui)
            {
                _console_registry = MakeScope<ConsoleCommandRegistry>();
                if (_launcher_widget != nullptr)
                {
                    if (auto *ui_manager = UI::UIManager::Get())
                        ui_manager->RegisterWidget(_launcher_widget);
                }
                InitializeEditorTheme();
                SetLauncherControlsInteractive(true);
                _launcher_state = EEditorLauncherState::kBrowsing;
            }
        }

        void EditorApp::SaveAutomationSessionIfActive()
        {
            const bool is_cpu_only = _init_ctx._graphics_mode == EApplicationGraphicsMode::kNone;
            if (!is_cpu_only && !_is_batch_mode && _pipe_server && ProjectManager::Get().HasOpenedProject())
            {
                AutomationSessionInfo session_info;
                session_info._pid = GetCurrentProcessId();
                session_info._session_id = _pipe_server->SessionId();
                session_info._pipe_name = _pipe_server->PipeName();
                session_info._project_path = ToChar(ProjectManager::Get().CurrentProject().RootDirectory());
                session_info._editor_version = GetEditorBuildIdentity()._product_version;
                session_info._component_identity = GetEditorBuildIdentity()._identity_json;
                session_info._engine_identity = GetEngineBuildIdentity()._identity_json;
                AutomationSession::Save(ProjectManager::Get().CurrentProject().RootDirectory(), session_info);
            }
        }

        void EditorApp::TickLauncherHandoffSmoke()
        {
            if (_init_ctx._launcher_handoff_smoke_spec.empty())
                return;
            if (!_launcher_handoff_smoke)
                _launcher_handoff_smoke = MakeScope<LauncherHandoffSmokeContext>();
            _launcher_handoff_smoke->Tick(*this);
        }

        void EditorApp::BrowseLauncherProjects()
        {
            Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
            HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                               IID_PPV_ARGS(&dialog));
            if (FAILED(result))
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Failed to open the project file picker.");
                return;
            }
            const COMDLG_FILTERSPEC filters[] = {{L"Ailu Project", L"*.ailuproject"}, {L"All Files", L"*.*"}};
            dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
            dialog->SetTitle(L"Select an Ailu project");
            const HWND owner = GetWindowPtr() != nullptr ? static_cast<HWND>(GetWindow().GetNativeWindowPtr()) : nullptr;
            result = dialog->Show(owner);
            if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
                return;
            if (FAILED(result))
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("The project file picker failed.");
                return;
            }
            Microsoft::WRL::ComPtr<IShellItem> item;
            PWSTR selected_path = nullptr;
            if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &selected_path)))
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("The selected project path could not be read.");
                return;
            }
            const WString project_file(selected_path);
            CoTaskMemFree(selected_path);
            if (_launcher_input != nullptr)
                _launcher_input->SetContent(ToChar(project_file));
            HandleLauncherOpen(project_file);
        }

        void EditorApp::ShowLauncherCreatePage(bool show)
        {
            if (_launcher_browser_page == nullptr || _launcher_create_page == nullptr)
                return;
            _launcher_browser_page->SetVisibility(show ? UI::EVisibility::kCollapsed : UI::EVisibility::kVisible);
            _launcher_create_page->SetVisibility(show ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
            if (auto *manager = UI::UIManager::Get())
            {
                UI::UIElement *next_focus = show
                    ? static_cast<UI::UIElement *>(_launcher_project_name_input)
                    : static_cast<UI::UIElement *>(_launcher_input);
                if (next_focus != nullptr)
                    manager->SetFocus(next_focus);
            }
            if (show && _launcher_create_status != nullptr)
            {
                String error;
                if (!LoadProjectTemplates(_launcher_template_root, _launcher_templates, error))
                {
                    _launcher_create_status->SetText(error);
                    _launcher_create_action->SetInteractiveEnabled(false);
                }
                else if (_launcher_template_picker != nullptr)
                {
                    Vector<String> names;
                    i32 selected_index = 0;
                    for (size_t index = 0; index < _launcher_templates.size(); ++index)
                    {
                        const auto &entry = _launcher_templates[index];
                        names.push_back(entry._name + (entry._is_available ? "" : " (unavailable)"));
                        if (entry._id == _launcher_template_id)
                            selected_index = static_cast<i32>(index);
                    }
                    _launcher_template_picker->SetItems(names);
                    _launcher_template_picker->SetSelectedIndex(-1, false);
                    _launcher_template_picker->SetSelectedIndex(selected_index);
                }
            }
        }

        void EditorApp::UpdateLauncherProjectPathPreview()
        {
            if (_launcher_project_path_preview == nullptr || _launcher_project_parent_input == nullptr ||
                _launcher_project_name_input == nullptr)
                return;
            const WString parent = ToWChar(_launcher_project_parent_input->GetContent());
            const String name = _launcher_project_name_input->GetContent();
            if (parent.empty() || name.empty())
            {
                _launcher_project_path_preview->SetText("Project path: enter a name and parent directory.");
                return;
            }
            const WString path = (fs::path(parent) / fs::path(ToWChar(name))).wstring();
            _launcher_project_path_preview->SetText("Project path: " + ToChar(path));
        }

        void EditorApp::BrowseLauncherProjectParent()
        {
            if (_launcher_project_parent_input == nullptr)
                return;
            const WString current_path = ToWChar(_launcher_project_parent_input->GetContent());
            Microsoft::WRL::ComPtr<IFileDialog> dialog;
            HRESULT result = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(&dialog));
            if (FAILED(result))
            {
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("Failed to create the parent directory picker.");
                return;
            }
            DWORD options = 0u;
            if (FAILED(dialog->GetOptions(&options)) ||
                FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)) ||
                FAILED(dialog->SetTitle(L"Choose the parent directory for the new project")))
            {
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("Failed to configure the parent directory picker.");
                return;
            }
            Microsoft::WRL::ComPtr<IShellItem> initial_folder;
            if (!current_path.empty() && SUCCEEDED(::SHCreateItemFromParsingName(current_path.c_str(), nullptr,
                                                                                   IID_PPV_ARGS(&initial_folder))))
                dialog->SetFolder(initial_folder.Get());
            const HWND owner_window = GetWindowPtr() == nullptr ? nullptr :
                static_cast<HWND>(GetWindow().GetNativeWindowPtr());
            result = dialog->Show(owner_window);
            if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
                return;
            if (FAILED(result))
            {
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("The parent directory picker failed.");
                return;
            }
            Microsoft::WRL::ComPtr<IShellItem> selected;
            PWSTR selected_path = nullptr;
            if (FAILED(dialog->GetResult(&selected)) || FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &selected_path)))
            {
                if (selected_path != nullptr)
                    ::CoTaskMemFree(selected_path);
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("The selected parent directory could not be read.");
                return;
            }
            _launcher_project_parent_input->SetContent(ToChar(selected_path));
            ::CoTaskMemFree(selected_path);
        }

        void EditorApp::CreateLauncherProject()
        {
            if (_launcher_project_name_input == nullptr || _launcher_project_parent_input == nullptr ||
                _launcher_create_status == nullptr || _launcher_create_in_progress)
                return;
            if (_launcher_create_thread.joinable())
                _launcher_create_thread.join();
            const String project_name = _launcher_project_name_input->GetContent();
            const WString parent_directory = ToWChar(_launcher_project_parent_input->GetContent());
            const Path template_root = _launcher_template_root;
            const String template_id = _launcher_template_id;
            _launcher_create_cancel_requested = false;
            _launcher_create_result_ready = false;
            _launcher_create_result_processed = false;
            _launcher_create_last_succeeded = false;
            _launcher_create_request_count++;
            _launcher_create_in_progress = true;
            _launcher_create_status->SetText("Creating project...");
            if (_launcher_template_picker != nullptr)
                _launcher_template_picker->SetInteractiveEnabled(false);
            _launcher_project_name_input->SetInteractiveEnabled(false);
            _launcher_project_parent_input->SetInteractiveEnabled(false);
            if (_launcher_project_parent_browse != nullptr)
                _launcher_project_parent_browse->SetInteractiveEnabled(false);
            _launcher_create_action->SetInteractiveEnabled(false);
            if (_launcher_create_back_action != nullptr)
                _launcher_create_back_action->SetText("Cancel");
            try
            {
                _launcher_create_thread = std::thread([this, template_root, template_id, parent_directory, project_name]
                {
                    ProjectCreationResult result;
                    try
                    {
                        result = CreateProjectFromTemplate(template_root, template_id, parent_directory, project_name,
                                                           &_launcher_create_cancel_requested);
                    }
                    catch (const std::exception &error)
                    {
                        result._error_code = "creation_exception";
                        result._message = error.what();
                    }
                    catch (...)
                    {
                        result._error_code = "creation_exception";
                        result._message = "Unknown project creation error.";
                    }
                    {
                        std::lock_guard<std::mutex> lock(_launcher_create_result_mutex);
                        _launcher_create_result = std::move(result);
                    }
                    _launcher_create_result_ready.store(true, std::memory_order_release);
                });
            }
            catch (const std::exception &error)
            {
                _launcher_create_in_progress = false;
                _launcher_create_status->SetText(std::format("Unable to start project creation: {}", error.what()));
                if (_launcher_template_picker != nullptr)
                    _launcher_template_picker->SetInteractiveEnabled(true);
                _launcher_project_name_input->SetInteractiveEnabled(true);
                _launcher_project_parent_input->SetInteractiveEnabled(true);
                if (_launcher_project_parent_browse != nullptr)
                    _launcher_project_parent_browse->SetInteractiveEnabled(true);
                _launcher_create_action->SetInteractiveEnabled(true);
                if (_launcher_create_back_action != nullptr)
                    _launcher_create_back_action->SetText("Back");
            }
        }

        void EditorApp::CancelLauncherProjectCreation()
        {
            if (_launcher_create_in_progress)
            {
                _launcher_create_cancel_requested.store(true, std::memory_order_relaxed);
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("Cancelling project creation...");
                if (_launcher_create_back_action != nullptr)
                    _launcher_create_back_action->SetInteractiveEnabled(false);
                return;
            }
            ShowLauncherCreatePage(false);
        }

        void EditorApp::PollLauncherProjectCreation()
        {
            if (!_launcher_create_in_progress || !_launcher_create_result_ready.load(std::memory_order_acquire))
                return;
            if (_launcher_create_thread.joinable())
                _launcher_create_thread.join();
            std::optional<ProjectCreationResult> result;
            {
                std::lock_guard<std::mutex> lock(_launcher_create_result_mutex);
                result = std::move(_launcher_create_result);
                _launcher_create_result.reset();
            }
            _launcher_create_result_processed = true;
            _launcher_create_in_progress = false;
            _launcher_create_last_succeeded = result.has_value() && result->_succeeded;
            if (_launcher_template_picker != nullptr)
                _launcher_template_picker->SetInteractiveEnabled(true);
            _launcher_project_name_input->SetInteractiveEnabled(true);
            _launcher_project_parent_input->SetInteractiveEnabled(true);
            if (_launcher_project_parent_browse != nullptr)
                _launcher_project_parent_browse->SetInteractiveEnabled(true);
            _launcher_create_action->SetInteractiveEnabled(true);
            if (_launcher_create_back_action != nullptr)
            {
                _launcher_create_back_action->SetInteractiveEnabled(true);
                _launcher_create_back_action->SetText("Back");
            }
            if (!result.has_value())
            {
                _launcher_create_status->SetText("Project creation returned no result.");
                return;
            }
            if (!result->_succeeded)
            {
                const String message = result->_error_code == "cancelled"
                    ? "Project creation cancelled. No project was committed."
                    : std::format("{} ({})", result->_message, result->_error_code);
                _launcher_create_status->SetText(message);
                return;
            }
            if (_launcher_input != nullptr)
                _launcher_input->SetContent(ToChar(result->_project_file));
            if (_launcher_status != nullptr)
                _launcher_status->SetText(std::format("Project created at {}. Select Open Project to continue.",
                                                       ToChar(result->_project_file)));
            ShowLauncherCreatePage(false);
        }

        void EditorApp::Finalize()
        {
            _launcher_state = EEditorLauncherState::kShuttingDown;
            if (_launcher_create_in_progress || _launcher_template_close_smoke_mode)
                _launcher_create_cancel_requested.store(true, std::memory_order_relaxed);
            if (_launcher_create_thread.joinable())
                _launcher_create_thread.join();
            _launcher_load_cancel_requested = true;
            if (_launcher_preflight_thread.joinable())
                _launcher_preflight_thread.join();
            if (_launcher_template_close_smoke_mode)
            {
                std::optional<ProjectCreationResult> create_result;
                {
                    std::lock_guard<std::mutex> lock(_launcher_create_result_mutex);
                    create_result = std::move(_launcher_create_result);
                    _launcher_create_result.reset();
                }
                bool staging_remains = false;
                std::error_code error;
                for (const auto &entry : fs::directory_iterator(_launcher_template_close_smoke_parent, error))
                    staging_remains |= entry.path().filename().wstring().starts_with(L".ailu-create-");
                const Path target = Path(_launcher_template_close_smoke_parent) / L"Close During Copy";
                _launcher_template_close_smoke_passed = _launcher_template_close_smoke_observed_copy &&
                    create_result.has_value() && !create_result->_succeeded && create_result->_error_code == "cancelled" &&
                    !fs::exists(target, error) && !staging_remains && !_launcher_create_thread.joinable();
                LOG_INFO("[LauncherShell] close_during_copy={} copy_observed={} result={} target_absent={} staging_absent={}",
                         _launcher_template_close_smoke_passed ? "PASS" : "FAIL",
                         _launcher_template_close_smoke_observed_copy ? "true" : "false",
                         create_result ? create_result->_error_code : String("no_result"),
                         !fs::exists(target), !staging_remains);
            }
            _launcher_create_in_progress = false;
            _before_update.Unsubscribe(_launcher_create_poll_handle);
            _launcher_create_poll_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_launcher_input_smoke_handle);
            _launcher_input_smoke_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_launcher_window_smoke_handle);
            _launcher_window_smoke_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_launcher_template_create_smoke_handle);
            _launcher_template_create_smoke_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_launcher_handoff_poll_handle);
            _launcher_handoff_poll_handle = Delegate<>::kInvalidHandle;
            _after_update.Unsubscribe(_launcher_after_update_handle);
            _launcher_after_update_handle = Delegate<>::kInvalidHandle;
            _before_update.Unsubscribe(_launcher_handoff_smoke_handle);
            _launcher_handoff_smoke_handle = Delegate<>::kInvalidHandle;
            if (_launcher_restore_thread.joinable())
                _launcher_restore_thread.join();
            if (_task_service != nullptr)
            {
                _task_service->BeginShutdown();
                _task_service->Finalize();
                _task_service.reset();
            }
            _progress_service.Shutdown();
            JobSystem::Get().Wait(_progress_demo_jobs);
            if (!_workspace_committed &&
                (_stage_mt_switched || _stage_ui_mode_switched || _stage_editor_layer_pushed ||
                 _stage_imgui_attached || _stage_input_layer_pushed || _stage_runtime_services ||
                 _stage_assets_mounted || _stage_project_opened))
            {
                RollbackProjectStages(false);
            }
            else
            {
                if (CanPersistWorkspace())
                    SaveEditorConfig();
                ShutdownEditorServices();
                if (_stage_runtime_services)
                {
                    ShutdownProjectServicesForHandoff();
                    _stage_runtime_services = false;
                }
                if (_stage_assets_mounted)
                {
                    ResourceMgr::Get().UnmountProject(
                        _launcher_baseline._captured ? Path(_launcher_baseline._app_cache_path) : Path{});
                    _stage_assets_mounted = false;
                }
                if (_stage_project_opened)
                {
                    ProjectManager::Get().CloseProject();
                    _stage_project_opened = false;
                }
            }
            _launcher_handoff_smoke.reset();
            DestroyLauncherUI();
            LOG_INFO("[Plugin] Editor tick unsubscribed and host shut down before Application teardown");
            AL_DELETE(g_pCommandMgr);
            g_pCommandMgr = nullptr;
            Application::Finalize();
            if (!_previous_app_cache_path.empty())
            {
                Application::SetAppCachePath(_previous_app_cache_path);
                _previous_app_cache_path.clear();
            }
            ShutdownLogService();
            LogMgr::Shutdown();
        }

        void EditorApp::ShutdownLogService()
        {
            if (_log_service == nullptr)
                return;
            _log_service->BeginShutdown();
            _log_service->DrainPending(std::numeric_limits<u32>::max(), {});
            _log_service->Finalize();
            _log_service.reset();
        }

        void EditorApp::StartProgressDemo()
        {
#ifdef _DEBUG
            for (u32 index = 0; index < 3; ++index)
            {
                auto handle = _progress_service.BeginTask(index == 0 ? "Progress demo: complete" :
                    (index == 1 ? "Progress demo: failure" : "Progress demo: cancel"), index == 2 ? 0 : 100, index == 2);
                if (!handle.Id()) continue;
                JobSystem::Get().Dispatch(_progress_demo_jobs, [handle, index]() mutable
                {
                    try
                    {
                        handle.SetMessage("Background work (safe cancellation points)");
                        for (u32 step = 0; step < 100; ++step)
                        {
                            if (handle.IsCancellationRequested()) { handle.Cancel(); return; }
                            std::this_thread::sleep_for(std::chrono::milliseconds(80 + index * 40));
                            handle.Advance();
                            if (index == 1 && step == 50) { handle.Fail("Simulated failure: dismiss to close"); return; }
                        }
                        handle.Complete();
                    }
                    catch (const std::exception &error) { handle.Fail(error.what()); LOG_ERROR("Progress demo: {}", error.what()); }
                    catch (...) { handle.Fail("Unknown demo exception"); LOG_ERROR("Progress demo: unknown exception"); }
                });
            }
#endif
        }
        void EditorApp::Tick(f32 delta_time)
        {
            // Application::Tick enters the main loop and does not return, so the
            // automation service is drained per frame from EditorLayer::OnUpdate.
            Application::Tick(delta_time);
        }
        void EditorApp::OnEvent(Event &event)
        {
            Application::OnEvent(event);
        }

        bool EditorApp::HandleLauncherNavigationKey(u8 key_code)
        {
            const bool tab = key_code == VK_TAB;
            const bool vertical_navigation = key_code == VK_UP || key_code == VK_DOWN;
            const bool edge_navigation = key_code == VK_HOME || key_code == VK_END;
            if (!tab && !vertical_navigation && !edge_navigation)
                return false;
            UI::UIManager *manager = UI::UIManager::Get();
            if (manager == nullptr)
                return false;
            UI::UIElement *focused = manager->GetFocusedElement();
            if (focused == nullptr && tab)
            {
                focused = (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                    ? static_cast<UI::UIElement *>(_launcher_project_name_input)
                    : static_cast<UI::UIElement *>(_launcher_input);
            }
            if (vertical_navigation || edge_navigation)
            {
                if (_launcher_browser_page == nullptr || !_launcher_browser_page->IsVisible() ||
                    _launcher_recent_item_buttons.empty())
                    return false;
                bool focus_in_recent_list = false;
                for (UI::UIElement *node = focused; node != nullptr; node = node->GetParent())
                    focus_in_recent_list |= node == _launcher_recent_list;
                if (!focus_in_recent_list)
                {
                    if (key_code == VK_DOWN && focused == _launcher_input)
                    {
                        SelectLauncherRecentItem(0, true);
                        return true;
                    }
                    return false;
                }
                i32 current_row = _launcher_selected_recent_index;
                for (i32 i = 0; i < static_cast<i32>(_launcher_recent_item_buttons.size()); ++i)
                {
                    if (_launcher_recent_item_buttons[static_cast<size_t>(i)] == focused ||
                        (i < static_cast<i32>(_launcher_recent_remove_buttons.size()) &&
                         _launcher_recent_remove_buttons[static_cast<size_t>(i)] == focused))
                    {
                        current_row = i;
                        break;
                    }
                }
                const i32 count = static_cast<i32>(_launcher_recent_item_buttons.size());
                i32 next_row = 0;
                if (key_code == VK_HOME)
                    next_row = 0;
                else if (key_code == VK_END)
                    next_row = count - 1;
                else if (key_code == VK_UP)
                    next_row = current_row < 0 ? 0 : std::max(0, current_row - 1);
                else
                    next_row = current_row < 0 ? 0 : std::min(count - 1, current_row + 1);
                SelectLauncherRecentItem(next_row, true);
                return true;
            }
            UI::UIElement *scope = _launcher_widget != nullptr ? _launcher_widget->Root() : nullptr;
            Vector<UI::UIElement *> candidates;
            CollectFocusableElements(scope, candidates);
            if (candidates.empty())
                return false;
            i32 current_index = -1;
            for (i32 index = 0; index < static_cast<i32>(candidates.size()); ++index)
            {
                if (candidates[static_cast<size_t>(index)] == focused)
                {
                    current_index = index;
                    break;
                }
            }
            if (tab && current_index < 0 && focused == _launcher_input && _launcher_browse_button != nullptr)
            {
                manager->SetFocusVisible(true);
                manager->SetFocus(_launcher_browse_button);
                return true;
            }
            if (current_index < 0)
                current_index = 0;
            const bool backward = Input::IsKeyDown(EKey::kSHIFT) || Input::IsKeyDownAccurate(EKey::kSHIFT);
            const i32 count = static_cast<i32>(candidates.size());
            const i32 next_index = (current_index + (backward ? count - 1 : 1)) % count;
            manager->SetFocusVisible(true);
            UI::UIElement *next_element = candidates[static_cast<size_t>(next_index)];
            manager->SetFocus(next_element);
            if (_launcher_recent_list != nullptr)
            {
                for (UI::UIElement *node = next_element; node != nullptr; node = node->GetParent())
                {
                    if (node == _launcher_recent_list)
                    {
                        _launcher_recent_list->EnsureElementVisible(next_element);
                        break;
                    }
                }
            }
            return true;
        }

        bool EditorApp::OnGetFocus(WindowFocusEvent &e)
        {
            Application::OnGetFocus(e);
            WatchDirectory();
            return true;
        }
        bool EditorApp::OnLostFocus(WindowLostFocusEvent &e)
        {
            Application::OnLostFocus(e);
            return true;
        }

        bool EditorApp::OnWindowMinimize(WindowMinimizeEvent &e)
        {
            if (_launcher_widget && e._window == GetWindowPtr())
                _launcher_minimize_seen = true;
            return Application::OnWindowMinimize(e);
        }

        bool EditorApp::OnWindowResize(WindowResizeEvent &e)
        {
            const bool handled = Application::OnWindowResize(e);
            if (_launcher_widget && e.GetWidth() > 0 && e.GetHeight() > 0)
            {
                ++_launcher_resize_event_count;
                _launcher_widget->SetSize({static_cast<f32>(e.GetWidth()), static_cast<f32>(e.GetHeight())});
            }
            return handled;
        }
        void EditorApp::LoadEditorConfig(ApplicationDesc &desc, bool from_launcher_handoff)
        {
            const String launcher_theme_preset = _editor_config._theme_preset;
            JsonArchive ar;
            const WString &load_path = fs::exists(s_editor_config_path) ? s_editor_config_path : s_editor_config_seed;
            ar.Load(load_path);
            const Type *type = EditorConfig::StaticType();
            for (auto &it: type->GetProperties())
                if (ar.IsLoaded() && ar.HasField(it.Name())) it.Deserialize(&_editor_config, ar);
            if (from_launcher_handoff && _launcher_theme_overridden)
                _editor_config._theme_preset = launcher_theme_preset;
            _p_scene_camera = AL_NEW_TAG(EMemoryTag::kEditor, Camera);
            _p_scene_camera->_anti_aliasing = EAntiAliasing::kNone;
            _p_scene_camera->Name("SceneCamera");
            _p_scene_camera->Position(_editor_config._position);
            _p_scene_camera->Rotation(_editor_config._rotation);
            _p_scene_camera->FovH(_editor_config._fov);
            _p_scene_camera->Aspect(_editor_config._aspect);
            _p_scene_camera->Near(_editor_config._near);
            _p_scene_camera->Far(_editor_config._far);
            Camera::sScene = _p_scene_camera;
            Camera::sCurrent = _p_scene_camera;
            _camera_controller->_rotation = _editor_config._controller_rot;
            _camera_controller->_base_camera_move_speed = _editor_config._move_speed;
            _p_scene_camera->RecalculateMatrix(true);
            if (!from_launcher_handoff)
                _opened_scene_path = _editor_config._scene_path;
            if (_editor_config._window_size.x > 0u && _editor_config._window_size.y > 0u)
            {
                desc._window_width = _editor_config._window_size.x;
                desc._window_height = _editor_config._window_size.y;
            }
            if (_editor_config._viewport_size.x > 0u && _editor_config._viewport_size.y > 0u)
            {
                desc._gameview_width = _editor_config._viewport_size.x;
                desc._gameview_height = _editor_config._viewport_size.y;
            }
        }

        void EditorApp::SaveEditorConfig()
        {
            Camera::sCurrent = _p_scene_camera;
            _editor_config._window_size = Vector2UInt(_p_window->GetWidth(), _p_window->GetHeight());
            //_editor_config._viewport_size = Vector2UInt((u32)_p_editor_layer->_p_scene_view->Size().x, (u32)_p_editor_layer->_p_scene_view->Size().y);
            _editor_config._position = Camera::sCurrent->Position();
            _editor_config._rotation = Vector4f(Camera::sCurrent->Rotation().x, Camera::sCurrent->Rotation().y, Camera::sCurrent->Rotation().z, Camera::sCurrent->Rotation().w);
            _editor_config._fov = Camera::sCurrent->FovH();
            _editor_config._aspect = Camera::sCurrent->Aspect();
            _editor_config._near = Camera::sCurrent->Near();
            _editor_config._far = Camera::sCurrent->Far();
            _editor_config._move_speed = _camera_controller->_base_camera_move_speed;
            _editor_config._controller_rot = _camera_controller->_rotation;
            _editor_config._scene_path =
                ResourceMgr::Get().GetAssetPath(SceneManagement::SceneMgr::Get().ActiveScene());

            JsonArchive ar;
            const Type *type = EditorConfig::StaticType();
            for (auto &it: type->GetProperties())
                it.Serialize(&_editor_config, ar);
            ar.Save(s_editor_config_path);

            //INIParser ini_parser;
            //
            //for (auto &prop: EditorConfig::StaticType()->GetProperties())
            //{
            //    ini_parser.SetValue(prop.MetaInfo()._category, prop.Name(), prop.StringValue(&_editor_config));
            //}
            //ini_parser.Save(s_editor_config_path);
        }
        void EditorApp::LoadEditorResource()
        {
            TimerBlock t("LoadEditorResource");
            TextureImportSetting color_tex_setting, normal_tex_setting;
            color_tex_setting._generate_mipmap = false;
            normal_tex_setting._is_srgb = false;
            auto& job_sys = JobSystem::Get();
            Vector<String> texture_sys_path = {
                    EnginePath::kEngineIconPath + "folder.alasset",
                    EnginePath::kEngineIconPath + "file.alasset",
                    EnginePath::kEngineIconPath + "3d.alasset",
                    EnginePath::kEngineIconPath + "shader.alasset",
                    EnginePath::kEngineIconPath + "image.alasset",
                    EnginePath::kEngineIconPath + "dark/material.alasset",
                    EnginePath::kEngineIconPath + "dark/scene.alasset",
                    EnginePath::kEngineIconPath + "point_light.alasset",
                    EnginePath::kEngineIconPath + "directional_light.alasset",
                    EnginePath::kEngineIconPath + "spot_light.alasset",
                    EnginePath::kEngineIconPath + "area_light.alasset",
                    EnginePath::kEngineIconPath + "camera.alasset",
                    EnginePath::kEngineIconPath + "light_probe.alasset",
                    EnginePath::kEngineIconPath + "dark/anim_clip.alasset",
                    EnginePath::kEngineIconPath + "dark/skeleton.alasset",
                    EnginePath::kEngineTexturePath + "ibl_brdf_lut.alasset",
                    EnginePath::kEngineTexturePath + "T_Default_Material_Grid_M.alasset"
                };
            for (auto &path: texture_sys_path)
            {
                job_sys.Dispatch([path, color_tex_setting]()
                                          { ResourceMgr::Get().Load<Texture2D>(path, &color_tex_setting); });
            }
            job_sys.Dispatch(
                    [normal_tex_setting]()
                    {
                        ResourceMgr::Get().Load<Texture2D>(EnginePath::kEngineTexturePath +
                                                                   "T_Default_Material_Grid_N.alasset",
                                                           &normal_tex_setting);
                    });
            job_sys.Wait();
            auto mat_creator = [this](const String &shader_path, const String &mat_path,
                                      const String &mat_name) -> Material *
            {
                auto mat = MakeRef<Material>(ResourceMgr::Get().Get<Shader>(shader_path), mat_name);
                ResourceMgr::Get().RegisterResource(mat_path, mat);
                return mat.get();
            };
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/PointLightBillboard",
                        "PointLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/DirectionalLightBillboard",
                        "DirectionalLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/SpotLightBillboard", "SpotLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/AreaLightBillboard", "AreaLightBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/CameraBillboard", "CameraBillboard");
            mat_creator("Shaders/hlsl/billboard.alasset", "Runtime/Material/LightProbeBillboard",
                        "LightProbeBillboard");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/PointLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "point_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/DirectionalLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "directional_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/SpotLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "spot_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/AreaLightBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "area_light.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/CameraBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "camera.alasset");
            ResourceMgr::Get()
                    .Get<Material>("Runtime/Material/LightProbeBillboard")
                    ->SetTexture("_MainTex", EnginePath::kEngineIconPath + "light_probe.alasset");
            mat_creator("Shaders/hlsl/plane_grid.alasset", "Runtime/Material/GridPlane", "GridPlane")
                    ->SetFloat("_grid_alpha", 1.0f);
            Material::s_checker =
                    ResourceMgr::Get().Load<Material>(EnginePath::kEngineMaterialPath + "M_Default.alasset");
        }

        void EditorApp::WatchEditorThemeFiles()
        {
            for (const auto &text : {_editor_config._theme_style_path, _editor_config._theme_ui_path})
            {
                if (text.empty()) continue;
                const fs::path path(text);
                // The stock theme directory is already watched recursively; do not dispatch its files twice.
                if (fs::equivalent(path.parent_path(), fs::path(s_editor_root_path) / L"Res/UI")) continue;
                if (std::find(_watched_theme_paths.begin(), _watched_theme_paths.end(), path) != _watched_theme_paths.end()) continue;
                _watched_theme_paths.push_back(path);
                _file_watch_service.AddFile(path);
            }
        }

        void EditorApp::ConfigureResourceReloading()
        {
            if (_is_resource_reload_configured)
                return;

            _resource_reload_service.SetEngineConfigPath(Application::GetEngineConfigPath());
            _resource_reload_service.SetConfigReloadCallback([this]()
                                                             { ReloadEngineConfig(); });

            _file_change_dispatcher.SetReloadService(&_resource_reload_service);
            _file_change_dispatcher.RegisterExtensionHandler(L".json", [](const FileChangeEvent &event)
                                                             {
                                                                 ReloadActiveEditorTheme(fs::path(event._path));
                                                              });
            _file_change_dispatcher.AddPostDispatchHandler([this](const FileChangeEvent &event)
                                                           { _on_file_changed_delegate.Invoke(fs::path(event._path)); });

            _file_watch_service.AddDirectory(ResourceMgr::EngineResRootPath() / EnginePath::kEngineShaderPath);
            _file_watch_service.AddDirectory(ResourceMgr::EngineResRootPath() / EnginePath::kEngineTexturePath);
            _file_watch_service.AddDirectory(ResourceMgr::EngineResRootPath() / EnginePath::kEngineScriptPath);
            _file_watch_service.AddDirectory(ResourceMgr::ProjectRootPath() / "Assets");
            _file_watch_service.AddDirectory(s_editor_root_path + L"/Res/UI/");
            _file_watch_service.AddFile(Application::GetEngineConfigPath());
            _file_watch_service.Snapshot();
            ResourceMgr::SetFileWatchService(&_file_watch_service);

            _is_resource_reload_configured = true;
        }

        void EditorApp::WatchDirectory()
        {
            if (!_is_resource_reload_configured)
                ConfigureResourceReloading();

            for (const auto &event: _file_watch_service.PollChanges())
            {
                LOG_INFO(L"file {} changed", event._path);
                _file_change_dispatcher.Dispatch(event);
            }
        }

    }// namespace Editor
}// namespace Ailu
