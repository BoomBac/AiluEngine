#include "Launcher/LauncherHandoffSmoke.h"

#include "EditorApp.h"
#include "Automation/ViewCaptureService.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Events/LayerStack.h"
#include "Project/ProjectManager.h"
#include "Render/Camera.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderPipeline.h"
#include "Scene/Scene.h"
#include "Launcher/ProjectBrowser.h"
#include "UI/Basic.h"
#include "UI/UIFramework.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <windows.h>
#include <dbghelp.h>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>

namespace Ailu::Editor
{
    namespace fs = std::filesystem;

    namespace
    {
        fs::path s_smoke_crash_path;
        LPTOP_LEVEL_EXCEPTION_FILTER s_prev_exception_filter = nullptr;

        LONG WINAPI LauncherHandoffUnhandledExceptionFilter(EXCEPTION_POINTERS *info)
        {
            const DWORD code = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionCode : 0u;
            const void *addr = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionAddress : nullptr;
            void *frames[48]{};
            const USHORT count = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
            if (!s_smoke_crash_path.empty())
            {
                std::ofstream out(s_smoke_crash_path, std::ios::binary | std::ios::trunc);
                if (out)
                {
                    out << "ExceptionCode=0x" << std::hex << code << " Address=" << addr << "\n";
                    HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
                    using SymInitFn = BOOL(WINAPI *)(HANDLE, PCSTR, BOOL);
                    using SymFromAddrFn = BOOL(WINAPI *)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
                    using SymGetLineFn = BOOL(WINAPI *)(HANDLE, DWORD64, PDWORD, PIMAGEHLP_LINE64);
                    auto sym_init = dbghelp ? reinterpret_cast<SymInitFn>(GetProcAddress(dbghelp, "SymInitialize")) : nullptr;
                    auto sym_from_addr = dbghelp ? reinterpret_cast<SymFromAddrFn>(GetProcAddress(dbghelp, "SymFromAddr")) : nullptr;
                    auto sym_get_line = dbghelp ? reinterpret_cast<SymGetLineFn>(GetProcAddress(dbghelp, "SymGetLineFromAddr64")) : nullptr;
                    HANDLE proc = GetCurrentProcess();
                    if (sym_init)
                        sym_init(proc, nullptr, TRUE);
                    alignas(SYMBOL_INFO) char sym_buf[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
                    for (USHORT i = 0; i < count; ++i)
                    {
                        const DWORD64 pc = reinterpret_cast<DWORD64>(frames[i]);
                        HMODULE mod = nullptr;
                        char mod_name[MAX_PATH]{};
                        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                               reinterpret_cast<LPCSTR>(frames[i]), &mod) &&
                            mod != nullptr)
                            GetModuleFileNameA(mod, mod_name, MAX_PATH);
                        auto *sym = reinterpret_cast<SYMBOL_INFO *>(sym_buf);
                        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
                        sym->MaxNameLen = MAX_SYM_NAME;
                        DWORD64 disp64 = 0;
                        DWORD disp32 = 0;
                        IMAGEHLP_LINE64 line{sizeof(IMAGEHLP_LINE64)};
                        out << "  #" << std::dec << i << " " << mod_name << " +0x" << std::hex
                            << (mod ? (pc - reinterpret_cast<DWORD64>(mod)) : pc);
                        if (sym_from_addr && sym_from_addr(proc, pc, &disp64, sym))
                            out << " " << sym->Name;
                        if (sym_get_line && sym_get_line(proc, pc, &disp32, &line))
                            out << " (" << line.FileName << ":" << std::dec << line.LineNumber << ")";
                        out << "\n";
                    }
                    if (dbghelp)
                        FreeLibrary(dbghelp);
                }
            }
            return s_prev_exception_filter ? s_prev_exception_filter(info) : EXCEPTION_EXECUTE_HANDLER;
        }

        const char *LoadStageName(EProjectLoadStage stage)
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

        const char *LauncherStateName(EEditorLauncherState state)
        {
            switch (state)
            {
            case EEditorLauncherState::kBrowsing: return "Browsing";
            case EEditorLauncherState::kPreflighting: return "Preflighting";
            case EEditorLauncherState::kLoadingProject: return "LoadingProject";
            case EEditorLauncherState::kCommittingWorkspace: return "CommittingWorkspace";
            case EEditorLauncherState::kWorkspaceReady: return "WorkspaceReady";
            case EEditorLauncherState::kRollingBack: return "RollingBack";
            case EEditorLauncherState::kShuttingDown: return "ShuttingDown";
            default: return "Unknown";
            }
        }

        void WriteSnapshot(rapidjson::PrettyWriter<rapidjson::StringBuffer> &writer,
                           const LauncherHandoffRuntimeSnapshot &s)
        {
            writer.StartObject();
            writer.Key("captured");
            writer.Bool(s._captured);
            writer.Key("pid");
            writer.Uint(s._pid);
            writer.Key("gfx_context_ptr");
            writer.Uint64(s._gfx_context_ptr);
            writer.Key("ui_manager_ptr");
            writer.Uint64(s._ui_manager_ptr);
            writer.Key("resource_mgr_ptr");
            writer.Uint64(s._resource_mgr_ptr);
            writer.Key("asset_count");
            writer.Uint64(s._asset_count);
            writer.Key("has_mounted_project");
            writer.Bool(s._has_mounted_project);
            writer.Key("has_opened_project");
            writer.Bool(s._has_opened_project);
            writer.Key("opened_project_file");
            writer.String(s._opened_project_file.c_str());
            writer.Key("active_scene_path");
            writer.String(s._active_scene_path.c_str());
            writer.Key("layer_count");
            writer.Uint64(s._layer_count);
            writer.Key("camera_scene_ptr");
            writer.Uint64(s._camera_scene_ptr);
            writer.Key("camera_current_ptr");
            writer.Uint64(s._camera_current_ptr);
            writer.Key("pipeline_ptr");
            writer.Uint64(s._pipeline_ptr);
            writer.Key("plugin_manager_ptr");
            writer.Uint64(s._plugin_manager_ptr);
            writer.Key("editor_layer_ptr");
            writer.Uint64(s._editor_layer_ptr);
            writer.Key("multi_thread_render");
            writer.Bool(s._multi_thread_render);
            writer.Key("client_width");
            writer.Uint(s._client_width);
            writer.Key("client_height");
            writer.Uint(s._client_height);
            writer.Key("launcher_state");
            writer.Uint(s._launcher_state);
            writer.Key("launcher_load_stage");
            writer.Uint(s._launcher_load_stage);
            writer.Key("workspace_committed");
            writer.Bool(s._workspace_committed);
            writer.Key("ui_only_mode");
            writer.Bool(s._ui_only_mode);
            writer.Key("last_failure_stage");
            writer.String(s._last_failure_stage.c_str());
            writer.Key("last_failure_code");
            writer.String(s._last_failure_code.c_str());
            writer.Key("last_failure_message");
            writer.String(s._last_failure_message.c_str());
            writer.Key("status_text");
            writer.String(s._status_text.c_str());
            writer.Key("recent_count");
            writer.Uint64(s._recent_count);
            writer.Key("top_recent_project");
            writer.String(s._top_recent_project.c_str());
            writer.Key("launcher_widget_alive");
            writer.Bool(s._launcher_widget_alive);
            writer.EndObject();
        }

        String ReadFileBytes(const fs::path &path)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input)
                return {};
            return String((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        }

        bool MoveCursorToElementCenter(Window *window, UI::Widget *widget, UI::UIElement *element)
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

        bool SendLeftMouseClick()
        {
            INPUT input[2]{};
            input[0].type = INPUT_MOUSE;
            input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            input[1].type = INPUT_MOUSE;
            input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
            return SendInput(2u, input, sizeof(INPUT)) == 2u;
        }

        bool SendVirtualKey(WORD vk)
        {
            INPUT input[2]{};
            input[0].type = INPUT_KEYBOARD;
            input[0].ki.wVk = vk;
            input[1].type = INPUT_KEYBOARD;
            input[1].ki.wVk = vk;
            input[1].ki.dwFlags = KEYEVENTF_KEYUP;
            return SendInput(2u, input, sizeof(INPUT)) == 2u;
        }

        void DispatchLauncherClick(HWND hwnd, Window *window, UI::Widget *widget, UI::UIElement *element,
                                 bool use_sendinput)
        {
            if (use_sendinput)
            {
                if (MoveCursorToElementCenter(window, widget, element))
                    SendLeftMouseClick();
                return;
            }
            if (widget == nullptr || element == nullptr || !element->IsVisible())
                return;
            const Vector4f rect = element->GetArrangeRect();
            const Vector2f pos = widget->LocalToWindowPosition({rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f});
            UI::UIEvent down{};
            down._mouse_position = pos;
            down._key_code = VK_LBUTTON;
            down._type = UI::UIEvent::EType::kMouseDown;
            widget->OnEvent(down);
            UI::UIEvent up{};
            up._mouse_position = pos;
            up._key_code = VK_LBUTTON;
            up._type = UI::UIEvent::EType::kMouseUp;
            widget->OnEvent(up);
        }

        void DispatchLauncherKey(HWND hwnd, WORD vk, bool use_sendinput)
        {
            if (use_sendinput)
            {
                SendVirtualKey(vk);
                return;
            }
            if (hwnd != nullptr)
            {
                PostMessageW(hwnd, WM_KEYDOWN, vk, 0u);
                PostMessageW(hwnd, WM_KEYUP, vk, 0u);
            }
        }

        struct DialogSearch
        {
            HWND _owner = nullptr;
            DWORD _pid = 0u;
            HWND _dialog = nullptr;
        };

        BOOL CALLBACK FindOwnedDialogProc(HWND hwnd, LPARAM lparam)
        {
            auto *search = reinterpret_cast<DialogSearch *>(lparam);
            DWORD pid = 0u;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != search->_pid || !IsWindowVisible(hwnd))
                return TRUE;
            wchar_t cls[64]{};
            GetClassNameW(hwnd, cls, 64);
            wchar_t title[128]{};
            GetWindowTextW(hwnd, title, 128);
            if ((std::wstring_view(cls) == L"#32770" && GetWindow(hwnd, GW_OWNER) == search->_owner) ||
                std::wstring_view(title) == L"Select an Ailu project")
            {
                search->_dialog = hwnd;
                return FALSE;
            }
            return TRUE;
        }
    }// namespace

    LauncherHandoffSmokeContext::~LauncherHandoffSmokeContext()
    {
        if ((_spec._scenario == "close_during_load" || _spec._scenario == "close_during_preflight") &&
            _close_triggered && !_spec._result_json.empty())
        {
            const bool clean = !ProjectManager::Get().HasOpenedProject() &&
                               !ResourceMgr::Get().HasMountedDomain(EAssetDomain::kProject);
            _passed = clean;
            if (!clean)
                _error_detail = "Project remained open or mounted after close finalization.";
            WriteReport(nullptr, true);
        }
        if (s_prev_exception_filter != nullptr)
        {
            SetUnhandledExceptionFilter(s_prev_exception_filter);
            s_prev_exception_filter = nullptr;
        }
        s_smoke_crash_path.clear();
    }

    bool LauncherHandoffSmokeContext::LoadSpec(const WString &spec_path)
    {
        _spec_loaded = true;
        std::ifstream file(fs::path(spec_path), std::ios::binary);
        if (!file)
        {
            _error_detail = "Failed to open handoff smoke spec JSON.";
            return false;
        }
        const String contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        rapidjson::Document doc;
        doc.Parse(contents.c_str());
        if (doc.HasParseError() || !doc.IsObject())
        {
            _error_detail = "Malformed handoff smoke spec JSON.";
            return false;
        }

        auto get_str = [&doc](const char *key) -> String
        {
            if (doc.HasMember(key) && doc[key].IsString())
                return doc[key].GetString();
            return {};
        };
        auto get_bool = [&doc](const char *key, bool fallback = false) -> bool
        {
            if (doc.HasMember(key) && doc[key].IsBool())
                return doc[key].GetBool();
            return fallback;
        };

        _spec._scenario = get_str("scenario");
        _spec._open_project = ToWChar(get_str("open_project"));
        _spec._retry_project = ToWChar(get_str("retry_project"));
        _spec._create_parent = ToWChar(get_str("create_parent"));
        _spec._create_name = get_str("create_name");
        _spec._inject_failure_stage = get_str("inject_failure_stage");
        _spec._expected_failure_stage = get_str("expected_failure_stage");
        _spec._expected_failure_code = get_str("expected_failure_code");
        _spec._cancel_at_stage = get_str("cancel_at_stage");
        _spec._close_at_stage = get_str("close_at_stage");
        _spec._click_spam = get_bool("click_spam", false);
        _spec._capture_scene_view = get_bool("capture_scene_view", false);
        const String capture_dir = get_str("capture_dir");
        if (!capture_dir.empty())
            _spec._capture_dir = fs::path(ToWChar(capture_dir));
        const String result_json = get_str("result_json");
        if (!result_json.empty())
            _spec._result_json = fs::path(ToWChar(result_json));
        _spec_valid = !_spec._scenario.empty() && !_spec._result_json.empty();
        if (!_spec_valid)
            _error_detail = "Handoff smoke spec missing scenario or result_json.";
        else
        {
            s_smoke_crash_path = _spec._result_json;
            s_smoke_crash_path += L".crash.txt";
            s_prev_exception_filter = SetUnhandledExceptionFilter(LauncherHandoffUnhandledExceptionFilter);
        }
        return _spec_valid;
    }

    void LauncherHandoffSmokeContext::CaptureSnapshot(EditorApp &app,
                                                      LauncherHandoffRuntimeSnapshot &out_snapshot) const
    {
        out_snapshot = {};
        out_snapshot._captured = true;
        out_snapshot._pid = GetCurrentProcessId();
        out_snapshot._gfx_context_ptr = reinterpret_cast<uintptr_t>(Render::g_pGfxContext);
        out_snapshot._ui_manager_ptr = reinterpret_cast<uintptr_t>(UI::UIManager::Get());
        out_snapshot._resource_mgr_ptr = reinterpret_cast<uintptr_t>(&ResourceMgr::Get());
        out_snapshot._asset_count = ResourceMgr::Get().AssetNum();
        out_snapshot._has_mounted_project = ResourceMgr::Get().HasMountedDomain(EAssetDomain::kProject);
        out_snapshot._has_opened_project = ProjectManager::Get().HasOpenedProject();
        if (out_snapshot._has_opened_project)
            out_snapshot._opened_project_file = ToChar(ProjectManager::Get().CurrentProject().ProjectFilePath());
        if (app._stage_runtime_services && SceneManagement::SceneMgr::Get().ActiveScene() != nullptr)
            out_snapshot._active_scene_path = ResourceMgr::Get().GetAssetPath(
                SceneManagement::SceneMgr::Get().ActiveScene());
        out_snapshot._layer_count = static_cast<size_t>(
            std::distance(app.GetLayerStack().begin(), app.GetLayerStack().end()));
        out_snapshot._camera_scene_ptr = reinterpret_cast<uintptr_t>(Render::Camera::sScene);
        out_snapshot._camera_current_ptr = reinterpret_cast<uintptr_t>(Render::Camera::sCurrent);
        out_snapshot._pipeline_ptr = reinterpret_cast<uintptr_t>(Render::RenderPipeline::Instance());
        out_snapshot._plugin_manager_ptr = reinterpret_cast<uintptr_t>(app._plugin_manager.get());
        out_snapshot._editor_layer_ptr = reinterpret_cast<uintptr_t>(app._p_editor_layer);
        out_snapshot._multi_thread_render = app._is_multi_thread_rendering.load();
        if (app.GetWindowPtr() != nullptr)
        {
            const auto [w, h] = app.GetWindow().GetClientSize();
            out_snapshot._client_width = w;
            out_snapshot._client_height = h;
        }
        out_snapshot._launcher_state = static_cast<u32>(app._launcher_state);
        out_snapshot._launcher_load_stage = static_cast<u32>(app._launcher_load_stage);
        out_snapshot._workspace_committed = app._workspace_committed;
        out_snapshot._ui_only_mode = app.IsUIOnlyMode();
        if (app._last_handoff_failure.has_value())
        {
            out_snapshot._last_failure_stage = LoadStageName(app._last_handoff_failure->_stage);
            out_snapshot._last_failure_code = app._last_handoff_failure->_error_code;
            out_snapshot._last_failure_message = app._last_handoff_failure->_message;
        }
        if (app._launcher_status != nullptr)
            out_snapshot._status_text = app._launcher_status->GetText();
        out_snapshot._launcher_widget_alive = app._launcher_widget != nullptr;
        if (app._launcher_recent_store != nullptr)
        {
            Vector<RecentProjectEntry> entries;
            String warning;
            app._launcher_recent_store->Load(entries, warning);
            out_snapshot._recent_count = entries.size();
            if (!entries.empty())
                out_snapshot._top_recent_project = ToChar(entries.front()._project_file);
        }
    }

    void LauncherHandoffSmokeContext::WriteReport(EditorApp *app, bool final_write) const
    {
        if (_spec._result_json.empty())
            return;
        std::error_code ec;
        fs::create_directories(_spec._result_json.parent_path(), ec);

        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("scenario");
        writer.String(_spec._scenario.c_str());
        writer.Key("passed");
        writer.Bool(_passed);
        writer.Key("final_write");
        writer.Bool(final_write);
        writer.Key("click_spam_verified");
        writer.Bool(_click_spam_verified);
        writer.Key("cancel_triggered");
        writer.Bool(_cancel_triggered);
        writer.Key("close_triggered");
        writer.Bool(_close_triggered);
        writer.Key("browser_nav_verified");
        writer.Bool(_browser_nav_verified);
        writer.Key("browser_single_click_verified");
        writer.Bool(_browser_single_click_verified);
        writer.Key("browser_missing_dblclick_verified");
        writer.Bool(_browser_missing_dblclick_verified);
        writer.Key("browser_remove_verified");
        writer.Bool(_browser_remove_verified);
        writer.Key("browser_dialog_cancel_verified");
        writer.Bool(_browser_dialog_cancel_verified);
        writer.Key("browser_config_unchanged_verified");
        writer.Bool(_browser_config_unchanged_verified);
        writer.Key("browser_input_transport");
        writer.String(_browser_input_transport.c_str());
        writer.Key("error_detail");
        writer.String(_error_detail.c_str());
        writer.Key("captured_png_path");
        writer.String(ToChar(_captured_png_path.wstring()).c_str());
        writer.Key("launcher_state");
        writer.String(app != nullptr ? LauncherStateName(app->_launcher_state) : "Finalized");
        writer.Key("initial_snapshot");
        WriteSnapshot(writer, _initial_snapshot);
        writer.Key("rollback_snapshot");
        WriteSnapshot(writer, _rollback_snapshot);
        writer.Key("commit_snapshot");
        WriteSnapshot(writer, _commit_snapshot);
        writer.Key("close_pre_snapshot");
        WriteSnapshot(writer, _close_pre_snapshot);
        writer.EndObject();

        std::ofstream out(_spec._result_json, std::ios::binary | std::ios::trunc);
        if (out)
            out.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
    }

    bool LauncherHandoffSmokeContext::ValidateSnapshots(const EditorApp &app) const
    {
        (void) app;
        if (!_initial_snapshot._captured)
            return false;

        if (_spec._scenario == "open_commit" || _spec._scenario == "create_and_open")
        {
            return _commit_snapshot._captured &&
                   _commit_snapshot._pid == _initial_snapshot._pid &&
                   _commit_snapshot._gfx_context_ptr == _initial_snapshot._gfx_context_ptr &&
                   _commit_snapshot._ui_manager_ptr == _initial_snapshot._ui_manager_ptr &&
                   _commit_snapshot._resource_mgr_ptr == _initial_snapshot._resource_mgr_ptr &&
                   _commit_snapshot._workspace_committed &&
                   !_commit_snapshot._ui_only_mode &&
                   _commit_snapshot._has_mounted_project &&
                   _commit_snapshot._has_opened_project &&
                   !_commit_snapshot._active_scene_path.empty() &&
                   _commit_snapshot._pipeline_ptr != 0u &&
                   _commit_snapshot._plugin_manager_ptr != 0u &&
                   _commit_snapshot._editor_layer_ptr != 0u &&
                   _commit_snapshot._camera_scene_ptr != 0u &&
                   _commit_snapshot._camera_current_ptr != 0u &&
                   !_commit_snapshot._launcher_widget_alive &&
                   _commit_snapshot._recent_count >= _initial_snapshot._recent_count &&
                   !_commit_snapshot._top_recent_project.empty();
        }

        if (_spec._scenario == "browser_native_interaction")
        {
            return _browser_nav_verified &&
                   _browser_single_click_verified &&
                   _browser_missing_dblclick_verified &&
                   _browser_remove_verified &&
                   _browser_dialog_cancel_verified &&
                   _browser_config_unchanged_verified &&
                   _commit_snapshot._captured &&
                   _commit_snapshot._workspace_committed &&
                   !_commit_snapshot._ui_only_mode &&
                   _commit_snapshot._has_mounted_project &&
                   _commit_snapshot._has_opened_project &&
                   !_commit_snapshot._launcher_widget_alive;
        }

        if (_spec._scenario == "create_then_cancel_open")
        {
            std::error_code ec;
            const bool created_on_disk = !_spec._open_project.empty() && fs::is_regular_file(_spec._open_project, ec) && !ec;
            const bool created_valid = created_on_disk && PreflightProject(_spec._open_project)._is_valid;
            return _create_triggered &&
                   _cancel_triggered &&
                   created_on_disk &&
                   created_valid &&
                   _rollback_snapshot._captured &&
                   !_rollback_snapshot._workspace_committed &&
                   _rollback_snapshot._ui_only_mode &&
                   !_rollback_snapshot._has_mounted_project &&
                   !_rollback_snapshot._has_opened_project &&
                   _rollback_snapshot._pipeline_ptr == 0u &&
                   _rollback_snapshot._plugin_manager_ptr == 0u &&
                   _rollback_snapshot._launcher_widget_alive &&
                   _rollback_snapshot._recent_count == _initial_snapshot._recent_count;
        }

        if (_spec._scenario == "fail_rollback_retry")
        {
            const bool rollback_ok =
                _rollback_snapshot._captured &&
                !_rollback_snapshot._workspace_committed &&
                _rollback_snapshot._ui_only_mode &&
                !_rollback_snapshot._has_mounted_project &&
                !_rollback_snapshot._has_opened_project &&
                _rollback_snapshot._pipeline_ptr == 0u &&
                _rollback_snapshot._plugin_manager_ptr == 0u &&
                _rollback_snapshot._editor_layer_ptr == 0u &&
                _rollback_snapshot._camera_scene_ptr == 0u &&
                _rollback_snapshot._camera_current_ptr == 0u &&
                _rollback_snapshot._launcher_widget_alive &&
                _rollback_snapshot._recent_count == _initial_snapshot._recent_count &&
                (_spec._expected_failure_stage.empty() ||
                 _rollback_snapshot._last_failure_stage == _spec._expected_failure_stage) &&
                (_spec._expected_failure_code.empty() ||
                 _rollback_snapshot._last_failure_code == _spec._expected_failure_code);

            const bool commit_ok =
                _commit_snapshot._captured &&
                _commit_snapshot._pid == _initial_snapshot._pid &&
                _commit_snapshot._gfx_context_ptr == _initial_snapshot._gfx_context_ptr &&
                _commit_snapshot._ui_manager_ptr == _initial_snapshot._ui_manager_ptr &&
                _commit_snapshot._resource_mgr_ptr == _initial_snapshot._resource_mgr_ptr &&
                _commit_snapshot._workspace_committed &&
                !_commit_snapshot._ui_only_mode &&
                _commit_snapshot._has_mounted_project &&
                _commit_snapshot._has_opened_project &&
                !_commit_snapshot._active_scene_path.empty() &&
                _commit_snapshot._pipeline_ptr != 0u &&
                _commit_snapshot._plugin_manager_ptr != 0u &&
                _commit_snapshot._editor_layer_ptr != 0u &&
                _commit_snapshot._camera_scene_ptr != 0u &&
                _commit_snapshot._camera_current_ptr != 0u &&
                !_commit_snapshot._launcher_widget_alive;

            return rollback_ok && commit_ok;
        }

        if (_spec._scenario == "click_spam_cancel")
        {
            return _click_spam_verified &&
                   _cancel_triggered &&
                   _rollback_snapshot._captured &&
                   !_rollback_snapshot._workspace_committed &&
                   _rollback_snapshot._ui_only_mode &&
                   !_rollback_snapshot._has_mounted_project &&
                   !_rollback_snapshot._has_opened_project &&
                   _rollback_snapshot._pipeline_ptr == 0u &&
                   _rollback_snapshot._plugin_manager_ptr == 0u &&
                   _rollback_snapshot._launcher_widget_alive &&
                   _rollback_snapshot._recent_count == _initial_snapshot._recent_count;
        }

        return false;
    }

    void LauncherHandoffSmokeContext::Tick(EditorApp &app)
    {
        if (_phase == EPhase::kFinished)
            return;

        if (!_spec_loaded)
        {
            if (!LoadSpec(app._init_ctx._launcher_handoff_smoke_spec))
            {
                _passed = false;
                _phase = EPhase::kFinished;
                WriteReport(&app, true);
                if (app.GetWindowPtr() != nullptr)
                    app.GetWindow().RequestClose();
                return;
            }
        }

        const u64 frame = app.GetFrameCount();
        if (_phase == EPhase::kInit)
        {
            if (frame < 2u)
                return;
            CaptureSnapshot(app, _initial_snapshot);
            if (_spec._scenario == "create_and_open" || _spec._scenario == "create_then_cancel_open")
            {
                app.ShowLauncherCreatePage(true);
                if (app._launcher_project_name_input != nullptr)
                    app._launcher_project_name_input->SetContent(_spec._create_name);
                if (app._launcher_project_parent_input != nullptr)
                    app._launcher_project_parent_input->SetContent(ToChar(_spec._create_parent));
                app.CreateLauncherProject();
                _create_triggered = true;
                _phase = EPhase::kCreateProjectWait;
                return;
            }
            if (_spec._scenario == "browser_native_interaction")
            {
                if (!app._init_ctx._launcher_config_dir.empty())
                {
                    const fs::path cfg_dir(app._init_ctx._launcher_config_dir);
                    _browser_editor_cfg_before = ReadFileBytes(cfg_dir / L"EditorConfig.json");
                    _browser_engine_cfg_before = ReadFileBytes(cfg_dir / L"EngineConfig.json");
                }
                _browser_initial_recent_count = app._launcher_recent_entries.size();
                _browser_step = 0u;
                _browser_step_frame = frame;
                _phase = EPhase::kBrowserDrive;
                return;
            }
            _phase = EPhase::kOpenInitial;
        }

        if (_phase == EPhase::kBrowserDrive)
        {
            const HWND hwnd = app.GetWindowPtr() != nullptr
                ? static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()) : nullptr;
            if (hwnd == nullptr || app._launcher_widget == nullptr)
            {
                _error_detail = "Launcher window or widget missing during browser_native_interaction.";
                _passed = false;
                _phase = EPhase::kFinished;
                WriteReport(&app, true);
                return;
            }

            if (_browser_step == 0u)
            {
                if (frame < 20u)
                    return;
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
                SetForegroundWindow(hwnd);
                SetActiveWindow(hwnd);
                if (!ProjectManager::Get().HasOpenedProject() &&
                    app._launcher_recent_item_buttons.size() >= 10u &&
                    UI::UIManager::Get() != nullptr &&
                    UI::UIManager::Get()->GetFocusedElement() == app._launcher_input)
                {
                    MoveCursorToElementCenter(app.GetWindowPtr(), app._launcher_widget.get(), app._launcher_input);
                    SendLeftMouseClick();
                    _browser_step = 100u;
                    _browser_step_frame = frame;
                }
                else
                {
                    SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    _error_detail = "Initial browser state invalid (opened project, insufficient recent items, or initial focus).";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                }
                return;
            }
            if (_browser_step == 100u && frame >= _browser_step_frame + 6u)
            {
                SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                _browser_using_sendinput = (GetForegroundWindow() == hwnd);
                _browser_input_transport = _browser_using_sendinput ? "SendInput" : "Win32PostMessage+WidgetOnEvent";
                DispatchLauncherKey(hwnd, VK_DOWN, _browser_using_sendinput);
                _browser_step = 1u;
                _browser_step_frame = frame;
                return;
            }
            if (_browser_step == 1u && frame >= _browser_step_frame + 6u)
            {
                // Verify Down moved focus from input to row 0, then move Down to row 1 and End to last row.
                if (app._launcher_selected_recent_index == 0 &&
                    UI::UIManager::Get()->GetFocusedElement() == app._launcher_recent_item_buttons[0])
                {
                    DispatchLauncherKey(hwnd, VK_DOWN, _browser_using_sendinput);
                    _browser_step = 2u;
                    _browser_step_frame = frame;
                }
                else
                {
                    _error_detail = std::format(
                        "VK_DOWN from input did not select recent row 0 (transport={} fg={} selected={} focused_is_input={}).",
                        _browser_input_transport, GetForegroundWindow() == hwnd,
                        app._launcher_selected_recent_index,
                        UI::UIManager::Get()->GetFocusedElement() == app._launcher_input);
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                }
                return;
            }
            if (_browser_step == 2u && frame >= _browser_step_frame + 4u)
            {
                if (app._launcher_selected_recent_index == 1)
                {
                    DispatchLauncherKey(hwnd, VK_END, _browser_using_sendinput);
                    _browser_step = 3u;
                    _browser_step_frame = frame;
                }
                else
                {
                    _error_detail = "VK_DOWN did not advance selection to recent row 1.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                }
                return;
            }
            if (_browser_step == 3u && frame >= _browser_step_frame + 6u)
            {
                const i32 last_index = static_cast<i32>(app._launcher_recent_item_buttons.size()) - 1;
                if (app._launcher_selected_recent_index == last_index &&
                    app.LauncherRecentTargetOffset().y < -1.0f &&
                    app.LauncherState() == EEditorLauncherState::kBrowsing)
                {
                    DispatchLauncherKey(hwnd, VK_HOME, _browser_using_sendinput);
                    _browser_step = 4u;
                    _browser_step_frame = frame;
                }
                else
                {
                    _error_detail = "VK_END did not select last recent row or scroll list.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                }
                return;
            }
            if (_browser_step == 4u && frame >= _browser_step_frame + 8u)
            {
                if (app._launcher_selected_recent_index == 0 &&
                    app.LauncherRecentTargetOffset().y > -1.0f &&
                    app._launcher_input != nullptr &&
                    ToWChar(app._launcher_input->GetContent()) == app._launcher_recent_item_paths[0])
                {
                    _browser_nav_verified = true;
                    // Single click row 0: must select without launching.
                    DispatchLauncherClick(hwnd, app.GetWindowPtr(), app._launcher_widget.get(),
                                          app._launcher_recent_item_buttons[0], _browser_using_sendinput);
                    _browser_step = 5u;
                    _browser_step_frame = frame;
                }
                else
                {
                    _error_detail = "VK_HOME did not return selection/scroll to row 0.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                }
                return;
            }
            if (_browser_step == 5u && frame >= _browser_step_frame + 4u)
            {
                _browser_single_click_verified =
                    app._launcher_selected_recent_index == 0 &&
                    app.LauncherState() == EEditorLauncherState::kBrowsing &&
                    !app.HasLauncherOpenRequest();
                if (!_browser_single_click_verified)
                {
                    _error_detail = "Single click on recent item unexpectedly triggered project open.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                    return;
                }
                // Double click missing row (row 1): click 1.
                if (app._launcher_recent_item_buttons.size() >= 2u)
                {
                    DispatchLauncherClick(hwnd, app.GetWindowPtr(), app._launcher_widget.get(),
                                          app._launcher_recent_item_buttons[1], _browser_using_sendinput);
                    _browser_step = 6u;
                    _browser_step_frame = frame;
                }
                return;
            }
            if (_browser_step == 6u && frame >= _browser_step_frame + 2u)
            {
                // Double click missing row (row 1): click 2.
                DispatchLauncherClick(hwnd, app.GetWindowPtr(), app._launcher_widget.get(),
                                      app._launcher_recent_item_buttons[1], _browser_using_sendinput);
                _browser_step = 7u;
                _browser_step_frame = frame;
                return;
            }
            if (_browser_step == 7u && frame >= _browser_step_frame + 4u)
            {
                const String status_text = app._launcher_status != nullptr ? app._launcher_status->GetText() : String{};
                _browser_missing_dblclick_verified =
                    app.LauncherState() == EEditorLauncherState::kBrowsing &&
                    status_text.find("file_missing") != String::npos;
                if (!_browser_missing_dblclick_verified)
                {
                    _error_detail = "Double-clicking missing recent project did not stay browsing with file_missing.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                    return;
                }
                // Click Remove on row 2 (valid project on disk).
                if (app._launcher_recent_remove_buttons.size() >= 3u)
                {
                    _browser_removed_project_file = fs::path(app._launcher_recent_item_paths[2]);
                    _browser_removed_project_bytes = ReadFileBytes(_browser_removed_project_file);
                    DispatchLauncherClick(hwnd, app.GetWindowPtr(), app._launcher_widget.get(),
                                          app._launcher_recent_remove_buttons[2], _browser_using_sendinput);
                    _browser_step = 8u;
                    _browser_step_frame = frame;
                }
                return;
            }
            if (_browser_step == 8u && frame >= _browser_step_frame + 4u)
            {
                std::error_code ec;
                const bool disk_preserved = !_browser_removed_project_file.empty() &&
                    fs::is_regular_file(_browser_removed_project_file, ec) && !ec &&
                    ReadFileBytes(_browser_removed_project_file) == _browser_removed_project_bytes;
                _browser_remove_verified =
                    app._launcher_recent_entries.size() + 1u == _browser_initial_recent_count &&
                    disk_preserved;
                if (!_browser_remove_verified)
                {
                    _error_detail = "Remove recent entry failed to update list or modified project file on disk.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                    return;
                }
                // Test IFileOpenDialog cancel: preserve input and focus.
                if (app._launcher_input != nullptr && app._launcher_browse_button != nullptr &&
                    UI::UIManager::Get() != nullptr)
                {
                    app._launcher_input->SetContent("KeepDialogCancelPath");
                    UI::UIManager::Get()->SetFocus(app._launcher_browse_button);
                    std::atomic_bool cancel_done = false;
                    std::thread dialog_canceller([hwnd, &cancel_done]()
                    {
                        const DWORD pid = GetCurrentProcessId();
                        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                        while (std::chrono::steady_clock::now() < deadline && !cancel_done.load())
                        {
                            DialogSearch search{hwnd, pid, nullptr};
                            EnumWindows(FindOwnedDialogProc, reinterpret_cast<LPARAM>(&search));
                            if (search._dialog != nullptr)
                            {
                                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                                PostMessageW(search._dialog, WM_CLOSE, 0u, 0);
                                return;
                            }
                            std::this_thread::sleep_for(std::chrono::milliseconds(20));
                        }
                    });
                    app.BrowseLauncherProjects();
                    cancel_done = true;
                    dialog_canceller.join();
                    _browser_dialog_cancel_verified =
                        app._launcher_input->GetContent() == "KeepDialogCancelPath" &&
                        UI::UIManager::Get()->GetFocusedElement() == app._launcher_browse_button &&
                        app.LauncherState() == EEditorLauncherState::kBrowsing;
                }
                if (!_browser_dialog_cancel_verified)
                {
                    _error_detail = "Cancelling IFileOpenDialog altered input or focus.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                    return;
                }
                // Verify isolated configs & ProjectManager remained untouched across all browse/preflight actions.
                if (!app._init_ctx._launcher_config_dir.empty())
                {
                    const fs::path cfg_dir(app._init_ctx._launcher_config_dir);
                    _browser_config_unchanged_verified =
                        !ProjectManager::Get().HasOpenedProject() &&
                        ReadFileBytes(cfg_dir / L"EditorConfig.json") == _browser_editor_cfg_before &&
                        ReadFileBytes(cfg_dir / L"EngineConfig.json") == _browser_engine_cfg_before;
                }
                else
                {
                    _browser_config_unchanged_verified = !ProjectManager::Get().HasOpenedProject();
                }
                if (!_browser_config_unchanged_verified)
                {
                    _error_detail = "ProjectManager or launcher config changed during browsing before commit.";
                    _passed = false;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, true);
                    app.GetWindow().RequestClose();
                    return;
                }
                // Drain any pending window events from modal file dialog before double-clicking row 0.
                _browser_step = 85u;
                _browser_step_frame = frame;
                return;
            }
            if (_browser_step == 85u && frame >= _browser_step_frame + 3u)
            {
                // Double-click valid recent row 0 to open and commit workspace: click 1.
                DispatchLauncherClick(hwnd, app.GetWindowPtr(), app._launcher_widget.get(),
                                      app._launcher_recent_item_buttons[0], _browser_using_sendinput);
                _browser_step = 9u;
                _browser_step_frame = frame;
                return;
            }
            if (_browser_step == 9u && frame >= _browser_step_frame + 1u)
            {
                // Double-click valid recent row 0: click 2.
                DispatchLauncherClick(hwnd, app.GetWindowPtr(), app._launcher_widget.get(),
                                      app._launcher_recent_item_buttons[0], _browser_using_sendinput);
                _phase = EPhase::kWaitInitialOutcome;
                return;
            }
            return;
        }

        if (_phase == EPhase::kCreateProjectWait)
        {
            if (app._launcher_create_in_progress || !app._launcher_create_result_processed)
                return;
            if (!app._launcher_create_last_succeeded)
            {
                _error_detail = "Template project creation failed before handoff.";
                _passed = false;
                _phase = EPhase::kFinished;
                app._launcher_handoff_smoke_passed = false;
                WriteReport(&app, true);
                if (app.GetWindowPtr() != nullptr)
                    app.GetWindow().RequestClose();
                return;
            }
            if (app._launcher_input != nullptr)
                _spec._open_project = ToWChar(app._launcher_input->GetContent());
            _phase = EPhase::kOpenInitial;
        }

        if (_phase == EPhase::kOpenInitial)
        {
#ifdef _DEBUG
            if (!_spec._inject_failure_stage.empty())
                _putenv_s("AILU_TEST_LAUNCHER_HANDOFF_FAILURE_STAGE", _spec._inject_failure_stage.c_str());
#endif
            if (app._launcher_input != nullptr)
                app._launcher_input->SetContent(ToChar(_spec._open_project));
            app.HandleLauncherOpen(_spec._open_project);
            if (_spec._scenario == "close_during_preflight")
            {
                if (app.LauncherState() == EEditorLauncherState::kPreflighting)
                {
                    CaptureSnapshot(app, _close_pre_snapshot);
                    _close_triggered = true;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, false);
                    app._launcher_handoff_smoke_passed = true;
                    if (app.GetWindowPtr() != nullptr)
                        app.GetWindow().RequestClose();
                    return;
                }
                _error_detail = "Launcher did not enter kPreflighting state.";
                _passed = false;
                _phase = EPhase::kFinished;
                WriteReport(&app, true);
                if (app.GetWindowPtr() != nullptr)
                    app.GetWindow().RequestClose();
                return;
            }
            if (_spec._click_spam)
            {
                const EEditorLauncherState state_after_first = app.LauncherState();
                app.HandleLauncherOpen(_spec._open_project);
                if (!app._launcher_status ||
                    app._launcher_status->GetText().find("already in progress") == String::npos ||
                    app.LauncherState() != state_after_first)
                {
                    _click_spam_verified = false;
                    _error_detail = "Duplicate click during open was not rejected cleanly.";
                }
            }
            _phase = EPhase::kWaitInitialOutcome;
            return;
        }

        if (_phase == EPhase::kWaitInitialOutcome)
        {
            if ((_spec._scenario == "click_spam_cancel" || _spec._scenario == "create_then_cancel_open") &&
                !_cancel_triggered)
            {
                const String current_state = LauncherStateName(app.LauncherState());
                const String current_stage = LoadStageName(app.LauncherLoadStage());
                if (_spec._cancel_at_stage == current_state || _spec._cancel_at_stage == current_stage)
                {
                    app.CancelLauncherOpen();
                    _cancel_triggered = true;
                }
            }

            if (_spec._scenario == "close_during_preflight" && !_close_triggered &&
                app.LauncherState() == EEditorLauncherState::kPreflighting)
            {
                CaptureSnapshot(app, _close_pre_snapshot);
                _close_triggered = true;
                _phase = EPhase::kFinished;
                WriteReport(&app, false);
                app._launcher_handoff_smoke_passed = true;
                if (app.GetWindowPtr() != nullptr)
                    app.GetWindow().RequestClose();
                return;
            }

            if (_spec._scenario == "close_during_load" && !_close_triggered)
            {
                const String current_stage = LoadStageName(app.LauncherLoadStage());
                if (current_stage == _spec._close_at_stage)
                {
                    CaptureSnapshot(app, _close_pre_snapshot);
                    _close_triggered = true;
                    _phase = EPhase::kFinished;
                    WriteReport(&app, false);
                    app._launcher_handoff_smoke_passed = true;
                    if (app.GetWindowPtr() != nullptr)
                        app.GetWindow().RequestClose();
                    return;
                }
            }

            if (app.LauncherState() == EEditorLauncherState::kWorkspaceReady)
            {
                _phase = EPhase::kWaitWorkspaceWarmup;
                _workspace_warmup_frames = 0u;
                return;
            }

            if (app.LauncherState() == EEditorLauncherState::kBrowsing)
            {
                CaptureSnapshot(app, _rollback_snapshot);
                if (_spec._scenario == "fail_rollback_retry" && !_spec._retry_project.empty())
                {
                    _phase = EPhase::kOpenRetry;
                    return;
                }
                _passed = ValidateSnapshots(app);
                _phase = EPhase::kFinished;
                app._launcher_handoff_smoke_passed = _passed;
                WriteReport(&app, true);
                if (app.GetWindowPtr() != nullptr)
                    app.GetWindow().RequestClose();
            }
            return;
        }

        if (_phase == EPhase::kOpenRetry)
        {
            if (app._launcher_input != nullptr)
                app._launcher_input->SetContent(ToChar(_spec._retry_project));
            app.HandleLauncherOpen(_spec._retry_project);
            _phase = EPhase::kWaitRetryOutcome;
            return;
        }

        if (_phase == EPhase::kWaitRetryOutcome)
        {
            if (app.LauncherState() == EEditorLauncherState::kWorkspaceReady)
            {
                _phase = EPhase::kWaitWorkspaceWarmup;
                _workspace_warmup_frames = 0u;
                return;
            }
            if (app.LauncherState() == EEditorLauncherState::kBrowsing)
            {
                CaptureSnapshot(app, _rollback_snapshot);
                _error_detail = std::format("Retry open unexpectedly failed: {} ({})",
                                            _rollback_snapshot._last_failure_message,
                                            _rollback_snapshot._last_failure_code);
                _passed = false;
                _phase = EPhase::kFinished;
                app._launcher_handoff_smoke_passed = false;
                WriteReport(&app, true);
                if (app.GetWindowPtr() != nullptr)
                    app.GetWindow().RequestClose();
            }
            return;
        }

        if (_phase == EPhase::kWaitWorkspaceWarmup)
        {
            ++_workspace_warmup_frames;
            if (_workspace_warmup_frames < 8u)
                return;
            CaptureSnapshot(app, _commit_snapshot);
            if (_spec._capture_scene_view && app._view_capture_service != nullptr)
            {
                ViewCaptureService::RequestOptions req;
                req._view_kind = ViewCaptureService::EViewKind::kScene;
                req._width = 640u;
                req._height = 360u;
                req._run_id = "m5_handoff";
                const AutomationResult res = app._view_capture_service->Request(req);
                if (res._success)
                {
                    const auto &obj = res._data.AsObject();
                    if (auto it = obj.find("capture_id"); it != obj.end())
                        _capture_id = it->second.AsUInt(0u);
                    _phase = EPhase::kWaitCapture;
                    _capture_wait_frames = 0u;
                    return;
                }
            }
            _passed = ValidateSnapshots(app);
            _phase = EPhase::kFinished;
            app._launcher_handoff_smoke_passed = _passed;
            WriteReport(&app, true);
            if (app.GetWindowPtr() != nullptr)
                app.GetWindow().RequestClose();
            return;
        }

        if (_phase == EPhase::kWaitCapture)
        {
            ++_capture_wait_frames;
            if (_capture_id != 0u && app._view_capture_service != nullptr)
            {
                const AutomationResult status = app._view_capture_service->GetStatus(_capture_id);
                if (status._success)
                {
                    const auto &obj = status._data.AsObject();
                    auto state_it = obj.find("state");
                    const String state = state_it != obj.end() ? state_it->second.AsString("") : "";
                    if (state == "completed")
                    {
                        if (auto files_it = obj.find("files"); files_it != obj.end())
                        {
                            const auto &files = files_it->second.AsArray();
                            if (!files.empty())
                            {
                                const fs::path src = fs::path(ToWChar(files.front().AsString("")));
                                if (!src.empty() && fs::exists(src))
                                {
                                    if (!_spec._capture_dir.empty())
                                    {
                                        std::error_code ec;
                                        fs::create_directories(_spec._capture_dir, ec);
                                        const fs::path dst = _spec._capture_dir / src.filename();
                                        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
                                        _captured_png_path = !ec ? dst : src;
                                    }
                                    else
                                    {
                                        _captured_png_path = src;
                                    }
                                }
                            }
                        }
                        _passed = ValidateSnapshots(app) && !_captured_png_path.empty() &&
                                  fs::exists(_captured_png_path);
                        if (!_passed && _captured_png_path.empty())
                            _error_detail = "SceneView capture completed without output file.";
                        _phase = EPhase::kFinished;
                        app._launcher_handoff_smoke_passed = _passed;
                        WriteReport(&app, true);
                        if (app.GetWindowPtr() != nullptr)
                            app.GetWindow().RequestClose();
                        return;
                    }
                    if (state == "failed" || state == "cancelled")
                    {
                        _error_detail = "ViewCaptureService finished in non-completed state: " + state;
                        _passed = false;
                        _phase = EPhase::kFinished;
                        app._launcher_handoff_smoke_passed = false;
                        WriteReport(&app, true);
                        if (app.GetWindowPtr() != nullptr)
                            app.GetWindow().RequestClose();
                        return;
                    }
                }
            }
            if (_capture_wait_frames >= 120u)
            {
                _error_detail = "Timed out waiting for SceneView capture after handoff.";
                _passed = false;
                _phase = EPhase::kFinished;
                app._launcher_handoff_smoke_passed = false;
                WriteReport(&app, true);
                if (app.GetWindowPtr() != nullptr)
                    app.GetWindow().RequestClose();
            }
        }
    }
}// namespace Ailu::Editor
