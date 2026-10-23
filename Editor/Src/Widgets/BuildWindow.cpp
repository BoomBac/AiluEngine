#include "Widgets/BuildWindow.h"

#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Project/ProjectManager.h"
#include "UI/Basic.h"
#include "UI/Container.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/istreamwrapper.h>

#include <Windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>
#include <fstream>

#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")

namespace Ailu::Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        bool IsRunning(EEditorTaskState state)
        {
            return state == EEditorTaskState::kQueued || state == EEditorTaskState::kStarting ||
                   state == EEditorTaskState::kRunning || state == EEditorTaskState::kExitedDraining ||
                   state == EEditorTaskState::kCanceling;
        }

        WString BuildToolPath()
        {
#ifdef AILU_BUILD_ARTIFACT_ROOT
#ifdef _DEBUG
            return (fs::path(ToWChar(AILU_BUILD_ARTIFACT_ROOT)) / L"out/test/bin/x64/debug/AiluBuild.exe").wstring();
#else
            return (fs::path(ToWChar(AILU_BUILD_ARTIFACT_ROOT)) / L"out/test/bin/x64/release/AiluBuild.exe").wstring();
#endif
#else
            return L"AiluBuild.exe";
#endif
        }

        bool ReadProfileNames(const WString &path, Vector<String> &names)
        {
            std::ifstream input(fs::path(path), std::ios::binary);
            if (!input)
                return false;
            rapidjson::Document document;
            rapidjson::IStreamWrapper stream(input);
            document.ParseStream(stream);
            if (!document.IsObject() || !document.HasMember("profiles") || !document["profiles"].IsObject())
                return false;
            for (auto it = document["profiles"].MemberBegin(); it != document["profiles"].MemberEnd(); ++it)
                names.emplace_back(it->name.GetString(), it->name.GetStringLength());
            return true;
        }

        void AddButton(UI::HorizontalBox *row, const char *label, UI::Button *&button, f32 width)
        {
            button = row->AddChild<UI::Button>(label);
            button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                .Size({width, 0.0f});
        }

        WString DefaultOutputDirectory(const Project &project, const String &profile_name)
        {
            return (fs::path(project.BuildDirectory()) / L"Windows-x64" / ToWChar(profile_name)).wstring();
        }

        String TruncateForBuildWindow(const String &text, size_t max_characters)
        {
            if (text.size() <= max_characters)
                return text;
            if (max_characters <= 3u)
                return text.substr(0u, max_characters);
            return text.substr(0u, max_characters - 3u) + "...";
        }
    }

    BuildWindow::BuildWindow() : DockWindow("Build Profiles", {720.0f, 420.0f})
    {
        BuildUI();
        RefreshProfiles();
    }

    BuildWindow::~BuildWindow()
    {
        _lifetime.reset();
    }

    void BuildWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        PollTask();
    }

    void BuildWindow::BuildUI()
    {
        auto *root = _content_root->AddChild<UI::VerticalBox>();
        root->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *profile_row = root->AddChild<UI::HorizontalBox>();
        profile_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 30.0f});
        auto *profile_label = profile_row->AddChild<UI::Text>("Profile");
        profile_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({80.0f, 0.0f});
        _profile_dropdown = profile_row->AddChild<UI::Dropdown>();
        _profile_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _profile_dropdown->_on_selected_changed += [this](i32)
        {
            if (_summary_text != nullptr && _profile_dropdown->GetSelectedIndex() >= 0)
            {
                _summary_text->SetText("Selected profile: " + _profile_dropdown->GetSelectedText(), false);
                if (!_output_path_explicit && ProjectManager::Get().HasOpenedProject())
                {
                    const Project &project = ProjectManager::Get().CurrentProject();
                    _output_input->SetContent(
                        ToChar(DefaultOutputDirectory(project, _profile_dropdown->GetSelectedText())), false);
                }
            }
        };

        auto *output_row = root->AddChild<UI::HorizontalBox>();
        output_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 30.0f});
        output_row->AddChild<UI::Text>("Output")->GetSlotAs<UI::LinearSlot>()
            .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({80.0f, 0.0f});
        _output_input = output_row->AddChild<UI::InputBlock>();
        _output_input->SetCommitLogEnabled(false);
        _output_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
            .Margin(UI::Padding(0.0f, 0.0f, 4.0f, 0.0f));
        _output_input->_on_content_changed += [this](const String &) { _output_path_explicit = true; };
        AddButton(output_row, "Browse...", _browse_output_button, 90.0f);
        _browse_output_button->OnMouseClick() += [this](UI::UIEvent &event)
        {
            BrowseOutputDirectory();
            event._is_handled = true;
        };

        _target_text = root->AddChild<UI::Text>("Target: Windows x64 | Configuration: from profile");
        _target_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
        _summary_text = root->AddChild<UI::Text>("Build uses the saved project profile and CLI closure.");
        _summary_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});

        auto *button_row = root->AddChild<UI::HorizontalBox>();
        button_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 30.0f});
        AddButton(button_row, "Build", _build_button, 82.0f);
        AddButton(button_row, "Build && Run", _build_run_button, 104.0f);
        AddButton(button_row, "Cancel", _cancel_button, 82.0f);
        AddButton(button_row, "Open Folder", _open_folder_button, 104.0f);
        _build_button->OnMouseClick() += [this](UI::UIEvent &event) { StartBuild(false); event._is_handled = true; };
        _build_run_button->OnMouseClick() += [this](UI::UIEvent &event) { StartBuild(true); event._is_handled = true; };
        _cancel_button->OnMouseClick() += [this](UI::UIEvent &event) { CancelBuild(); event._is_handled = true; };
        _open_folder_button->OnMouseClick() += [this](UI::UIEvent &event)
        {
            OpenPublishedFolder();
            event._is_handled = true;
        };

        _status_text = root->AddChild<UI::Text>("Idle");
        _status_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
    }

    void BuildWindow::RefreshProfiles()
    {
        _profile_names.clear();
        if (!ProjectManager::Get().HasOpenedProject())
        {
            SetStatus("No project is open");
            return;
        }
        const Project &project = ProjectManager::Get().CurrentProject();
        const WString profile_path = (fs::path(project.ConfigDirectory()) / L"BuildProfiles.json").wstring();
        if (!ReadProfileNames(profile_path, _profile_names))
        {
            SetStatus("BuildProfiles.json missing or invalid: " + ToChar(profile_path));
            return;
        }
        if (_profile_names.empty())
        {
            SetStatus("No profiles in BuildProfiles.json: " + ToChar(profile_path));
            return;
        }
        _profile_dropdown->SetItems(_profile_names);
        _profile_dropdown->SetSelectedIndex(0, false);
        _summary_text->SetText("Selected profile: " + _profile_names.front(), false);
        if (!_output_path_explicit)
            _output_input->SetContent(ToChar(DefaultOutputDirectory(project, _profile_names.front())), false);
    }

    void BuildWindow::BrowseOutputDirectory()
    {
        if (!ProjectManager::Get().HasOpenedProject())
        {
            SetStatus("No project is open");
            return;
        }
        const WString current_path = _output_input == nullptr ? WString{} : ToWChar(_output_input->GetContent());
        const Project &project = ProjectManager::Get().CurrentProject();
        const WString initial_path = current_path.empty() ? project.BuildDirectory() : current_path;
        Microsoft::WRL::ComPtr<IFileDialog> dialog;
        HRESULT result = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                             IID_PPV_ARGS(&dialog));
        if (FAILED(result))
        {
            SetStatus("Failed to create output directory picker");
            return;
        }

        DWORD options = 0u;
        if (FAILED(dialog->GetOptions(&options)) || FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)) ||
            FAILED(dialog->SetTitle(L"Select build output directory")))
        {
            SetStatus("Failed to configure output directory picker");
            return;
        }

        Microsoft::WRL::ComPtr<IShellItem> initial_folder;
        if (SUCCEEDED(::SHCreateItemFromParsingName(initial_path.c_str(), nullptr, IID_PPV_ARGS(&initial_folder))))
            dialog->SetFolder(initial_folder.Get());

        const HWND owner_window = static_cast<HWND>(Application::Get().GetWindow().GetNativeWindowPtr());
        result = dialog->Show(owner_window);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return;
        if (FAILED(result))
        {
            SetStatus("Failed to open output directory picker");
            return;
        }

        Microsoft::WRL::ComPtr<IShellItem> selected;
        PWSTR selected_path = nullptr;
        if (FAILED(dialog->GetResult(&selected)) ||
            FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &selected_path)))
        {
            if (selected_path != nullptr)
                ::CoTaskMemFree(selected_path);
            SetStatus("Failed to read selected output directory");
            return;
        }
        if (_output_input != nullptr)
            _output_input->SetContent(ToChar(WString(selected_path)));
        ::CoTaskMemFree(selected_path);
    }

    void BuildWindow::StartBuild(bool run_after_build)
    {
        auto *editor = EditorApp::GetEditor();
        auto *task_service = editor == nullptr ? nullptr : editor->GetTaskService();
        if (task_service == nullptr)
        {
            SetStatus("Editor task service is unavailable");
            return;
        }
        if (_build_task_id != 0u && IsRunning(task_service->GetStatus(_build_task_id)._state))
        {
            SetStatus("A build is already running");
            return;
        }
        if (!ProjectManager::Get().HasOpenedProject())
        {
            SetStatus("No project is open");
            return;
        }
        if (_profile_dropdown == nullptr || _profile_names.empty())
        {
            SetStatus("No build profile is available");
            return;
        }
        const String profile_name = _profile_dropdown->GetSelectedText();
        if (profile_name.empty() || profile_name == "null")
        {
            SetStatus("Select a build profile first");
            return;
        }
        const Project &project = ProjectManager::Get().CurrentProject();
        EditorTaskRequest request;
        request._mode = EEditorTaskLaunchMode::kDirect;
        request._executable = BuildToolPath();
        request._working_directory = project.RootDirectory();
        request._label = run_after_build ? "Build and Run" : "Build";
        request._arguments = {L"build", L"--project", project.ProjectFilePath(), L"--profile", ToWChar(profile_name),
                              L"--events=jsonl"};
        if (_output_input != nullptr && !_output_input->GetContent().empty())
        {
            request._arguments.push_back(L"--output");
            request._arguments.push_back(ToWChar(_output_input->GetContent()));
        }
        String error;
        _build_task_id = task_service->StartTask(request, error);
        if (_build_task_id == 0u)
        {
            SetStatus(error.empty() ? "Failed to start AiluBuild" : error);
            return;
        }
        _last_transcript_line_id = 0u;
        _last_task_revision = 0u;
        _report_path.clear();
        _last_diagnostic.clear();
        _package_path.clear();
        _published_player_path.clear();
        _run_after_build = run_after_build;
        _task_finalized = false;
        _progress = EditorApp::GetEditor()->GetProgressService().BeginTask(request._label, 0u, true);
        LOG_INFO("AiluBuild started: profile={} output={}", profile_name,
                 _output_input == nullptr ? String{} : _output_input->GetContent());
        SetStatus("Build started");
    }

    void BuildWindow::CancelBuild()
    {
        auto *task_service = EditorApp::GetEditor()->GetTaskService();
        if (task_service == nullptr || _build_task_id == 0u)
            return;
        const EditorTaskStatus status = task_service->GetStatus(_build_task_id);
        if (IsRunning(status._state))
        {
            task_service->CancelTask(_build_task_id);
            _progress.SetMessage("cancel requested");
            SetStatus("cancel requested");
        }
    }

    void BuildWindow::PollTask()
    {
        if (_build_task_id == 0u)
            return;
        auto *task_service = EditorApp::GetEditor()->GetTaskService();
        if (task_service == nullptr)
            return;
        const EditorTaskStatus status = task_service->GetStatus(_build_task_id);
        if (status._revision != _last_task_revision)
        {
            _last_task_revision = status._revision;
            ConsumeEvents();
        }
        if (_progress.IsCancellationRequested() && IsRunning(status._state))
            task_service->CancelTask(_build_task_id);
        if (!_task_finalized && !IsRunning(status._state))
        {
            _task_finalized = true;
            if (status._state == EEditorTaskState::kSucceeded)
            {
                _progress.Complete();
                LOG_INFO("AiluBuild finished: succeeded");
                if (ResolvePublishedPackage())
                {
                    LOG_INFO("AiluBuild output executable: {}", ToChar(_published_player_path));
                }
                else
                {
                    LOG_ERROR("AiluBuild succeeded but the output executable could not be resolved");
                }
                SetStatus("Build succeeded");
                if (_run_after_build && !_published_player_path.empty())
                    LaunchPublishedPlayer();
            }
            else if (status._state == EEditorTaskState::kCanceled)
            {
                _progress.Cancel();
                LOG_INFO("AiluBuild finished: canceled");
                SetStatus("Build canceled");
            }
            else
            {
                const String error = !_last_diagnostic.empty()
                    ? _last_diagnostic
                    : (status._error.empty() ? "AiluBuild failed" : status._error);
                if (_last_diagnostic.empty())
                    LOG_ERROR("Build failed: {}", error);
                LOG_ERROR("AiluBuild finished: failed{}", status._has_exit_code
                    ? " (exit code " + std::to_string(status._exit_code) + ")" : String{});
                _progress.Fail("Build failed");
                SetStatus("Build failed");
            }
        }
    }

    void BuildWindow::ConsumeEvents()
    {
        const auto *task_service = EditorApp::GetEditor()->GetTaskService();
        const TerminalTranscript *transcript = task_service == nullptr ? nullptr : task_service->GetTranscript(_build_task_id);
        if (transcript == nullptr)
            return;
        for (const auto &line : transcript->Lines())
        {
            if (line._id <= _last_transcript_line_id)
                continue;
            _last_transcript_line_id = line._id;
            constexpr StringView kPrefix = "AILUBUILD_EVENT:";
            if (!line._text.starts_with(kPrefix))
            {
                if (!line._text.empty())
                    LOG_INFO("AiluBuild: {}", line._text);
                continue;
            }
            rapidjson::Document document;
            document.Parse(line._text.c_str() + kPrefix.size());
            if (!document.IsObject() || !document.HasMember("kind") || !document["kind"].IsString())
                continue;
            const String kind(document["kind"].GetString(), document["kind"].GetStringLength());
            if (document.HasMember("report") && document["report"].IsString())
                _report_path.assign(document["report"].GetString(), document["report"].GetStringLength());
            if (kind == "finished")
            {
                const bool success = document.HasMember("success") && document["success"].IsBool() &&
                                     document["success"].GetBool();
                const i32 exit_code = document.HasMember("exitCode") && document["exitCode"].IsInt()
                    ? document["exitCode"].GetInt() : -1;
                LOG_INFO("AiluBuild finished event: success={} exit_code={}", success, exit_code);
            }
            if (kind == "diagnostic")
            {
                _last_diagnostic = document.HasMember("code") && document["code"].IsString()
                    ? String(document["code"].GetString(), document["code"].GetStringLength()) + ": "
                    : String{};
                if (document.HasMember("message") && document["message"].IsString())
                    _last_diagnostic += String(document["message"].GetString(), document["message"].GetStringLength());
                if (document.HasMember("source") && document["source"].IsString() &&
                    document["source"].GetStringLength() > 0u)
                    _last_diagnostic += " [" +
                        String(document["source"].GetString(), document["source"].GetStringLength()) + "]";
                LOG_ERROR("Build failed: {}", _last_diagnostic);
            }
            if (kind == "progress")
            {
                const u64 completed = document.HasMember("completed") && document["completed"].IsUint64()
                    ? document["completed"].GetUint64() : 0u;
                const u64 total = document.HasMember("total") && document["total"].IsUint64()
                    ? document["total"].GetUint64() : 0u;
                if (total != 0u)
                    _progress.SetTotal(total);
                _progress.SetCompleted(completed);
                if (document.HasMember("stage") && document["stage"].IsString())
                {
                    const String stage(document["stage"].GetString(), document["stage"].GetStringLength());
                    _progress.SetMessage(stage);
                    const String message = document.HasMember("message") && document["message"].IsString()
                        ? String(document["message"].GetString(), document["message"].GetStringLength()) : String{};
                    LOG_INFO("AiluBuild progress: stage={} completed={}/{} message={}", stage, completed, total, message);
                }
            }
        }
    }

    bool BuildWindow::ResolvePublishedPackage()
    {
        if (_report_path.empty())
        {
            LOG_ERROR("AiluBuild succeeded but the build report path is missing");
            return false;
        }
        std::ifstream input(fs::path(ToWChar(_report_path)), std::ios::binary);
        rapidjson::Document report;
        rapidjson::IStreamWrapper stream(input);
        report.ParseStream(stream);
        if (!report.IsObject() || !report.HasMember("package") || !report["package"].IsString())
        {
            LOG_ERROR("AiluBuild report does not contain a valid package path: {}", _report_path);
            return false;
        }
        _package_path = ToWChar(String(report["package"].GetString(), report["package"].GetStringLength()));
        std::error_code error;
        _published_player_path.clear();
        for (const auto &entry : fs::directory_iterator(fs::path(_package_path), error))
        {
            if (entry.path().extension() == L".exe")
            {
                _published_player_path = entry.path().wstring();
                break;
            }
        }
        if (_published_player_path.empty() || error)
        {
            LOG_ERROR(L"AiluBuild package does not contain an executable: {}", _package_path);
            return false;
        }
        return true;
    }

    void BuildWindow::LaunchPublishedPlayer()
    {
        if (_published_player_path.empty() && !ResolvePublishedPackage())
        {
            SetStatus("Build succeeded");
            return;
        }
        EditorTaskRequest request;
        request._mode = EEditorTaskLaunchMode::kDirect;
        request._executable = _published_player_path;
        request._working_directory = _package_path;
        request._label = "Build Player Run";
        String start_error;
        const u64 run_task_id = EditorApp::GetEditor()->GetTaskService()->StartTask(request, start_error);
        SetStatus(run_task_id == 0u ? (start_error.empty() ? "Failed to launch Player" : start_error) : "Player launched");
    }

    void BuildWindow::OpenPublishedFolder()
    {
        if (_package_path.empty() && !ResolvePublishedPackage())
        {
            SetStatus("No published package is available");
            return;
        }
        EditorTaskRequest request;
        request._mode = EEditorTaskLaunchMode::kDirect;
        request._executable = L"explorer.exe";
        request._arguments = {_package_path};
        request._working_directory = _package_path;
        request._label = "Open Build Folder";
        String error;
        EditorApp::GetEditor()->GetTaskService()->StartTask(request, error);
        if (!error.empty())
            SetStatus(error);
    }

    void BuildWindow::SetStatus(const String &status)
    {
        if (_status_text != nullptr)
            _status_text->SetText(TruncateForBuildWindow(status, 112u), false);
    }
}
