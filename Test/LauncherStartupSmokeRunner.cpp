#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

namespace
{
    struct WindowSearch
    {
        DWORD _process_id = 0u;
        HWND _window = nullptr;
    };

    BOOL CALLBACK FindProcessWindow(HWND window, LPARAM parameter)
    {
        auto *search = reinterpret_cast<WindowSearch *>(parameter);
        DWORD process_id = 0u;
        GetWindowThreadProcessId(window, &process_id);
        if (process_id == search->_process_id && IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr)
        {
            search->_window = window;
            return FALSE;
        }
        return TRUE;
    }

    bool HasLauncherStarted(const std::filesystem::path &log_path)
    {
        std::ifstream input(log_path, std::ios::binary);
        if (!input)
            return false;
        const std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        return contents.find("[LauncherShell] Mounted native UI shell without project services.") != std::string::npos;
    }

    bool PostClose(HWND window, bool use_escape)
    {
        if (use_escape)
            return PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0u) != FALSE &&
                   PostMessageW(window, WM_KEYUP, VK_ESCAPE, 0u) != FALSE;
        return PostMessageW(window, WM_CLOSE, 0u, 0u) != FALSE;
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 3 || argc > 4)
    {
        std::wcerr << L"usage: LauncherStartupSmokeRunner <Editor.exe> <empty-artifact-directory> [escape|wm_close]\n";
        return 2;
    }
    const std::filesystem::path editor_path = std::filesystem::absolute(argv[1]);
    const std::filesystem::path artifact_directory = std::filesystem::absolute(argv[2]);
    const bool use_escape = argc == 3 || std::wstring_view(argv[3]) == L"escape";
    if (argc == 4 && !use_escape && std::wstring_view(argv[3]) != L"wm_close")
    {
        std::wcerr << L"close mode must be escape or wm_close\n";
        return 2;
    }
    if (!std::filesystem::exists(editor_path) ||
        (std::filesystem::exists(artifact_directory) && !std::filesystem::is_empty(artifact_directory)))
    {
        std::wcerr << L"Editor path is missing or artifact directory is not empty.\n";
        return 2;
    }
    std::filesystem::create_directories(artifact_directory);

    STARTUPINFOW startup_info{};
    startup_info.cb = sizeof(startup_info);
    PROCESS_INFORMATION process_info{};
    std::wstring command_line = L"\"" + editor_path.wstring() + L"\"";
    if (!CreateProcessW(editor_path.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0u, nullptr,
                        artifact_directory.c_str(), &startup_info, &process_info))
    {
        std::wcerr << L"CreateProcessW failed: " << GetLastError() << L'\n';
        return 1;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    const auto log_path = artifact_directory / L"FileAppender_log.txt";
    HWND launcher_window = nullptr;
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (WaitForSingleObject(process_info.hProcess, 0u) == WAIT_OBJECT_0)
            break;
        WindowSearch search{process_info.dwProcessId};
        EnumWindows(FindProcessWindow, reinterpret_cast<LPARAM>(&search));
        if (search._window != nullptr)
        {
            launcher_window = search._window;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (launcher_window == nullptr)
    {
        TerminateProcess(process_info.hProcess, 3u);
        WaitForSingleObject(process_info.hProcess, 5000u);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        std::cerr << "No-argument Editor launch did not create a visible launcher window.\n";
        return 1;
    }

    SetForegroundWindow(launcher_window);
    SetActiveWindow(launcher_window);
    std::this_thread::sleep_for(std::chrono::seconds(4));
    const bool close_posted = PostClose(launcher_window, use_escape);
    const DWORD wait_result = WaitForSingleObject(process_info.hProcess, 20000u);
    DWORD process_exit_code = 1u;
    const bool exited = wait_result == WAIT_OBJECT_0 && GetExitCodeProcess(process_info.hProcess, &process_exit_code);
    if (!exited)
    {
        TerminateProcess(process_info.hProcess, 4u);
        WaitForSingleObject(process_info.hProcess, 5000u);
    }
    CloseHandle(process_info.hThread);
    CloseHandle(process_info.hProcess);
    const bool mounted_shell = exited && HasLauncherStarted(log_path);
    const bool passed = close_posted && exited && process_exit_code == 0u && mounted_shell;
    std::cout << (passed ? "LauncherStartupSmokeRunner PASS" : "LauncherStartupSmokeRunner FAIL")
              << " mode=" << (use_escape ? "escape" : "wm_close") << " close_posted=" << close_posted
              << " exited=" << exited << " exit_code=" << process_exit_code
              << " mounted_shell=" << mounted_shell << '\n';
    return passed ? 0 : 1;
}
