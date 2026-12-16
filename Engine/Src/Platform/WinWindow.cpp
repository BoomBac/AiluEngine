#include "Framework/Common/StringConversion.h"
#include <iostream>
#include "Platform/WinWindow.h"
#include "Framework/Common/Log.h"
#include "Framework/Events/KeyEvent.h"
#include "Framework/Events/MouseEvent.h"
#include "Framework/Events/WindowEvent.h"
#include "Platform/WinInput.h"
#include "pch.h"
#include <dwmapi.h> //dark theme
#include <imm.h>

#ifdef DEAR_IMGUI
#include "Ext/imgui/backends/imgui_impl_win32.h"
#include "Ext/imgui/imgui.h"
#endif
#include "Framework/Common/Path.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Core/StringEncoding.h"


//#define _USE_CONSOLE

#ifdef DEAR_IMGUI
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
#endif// DEAR_IMGUI

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace
{
    Ailu::WString ToNativeWindowTitle(const Ailu::String &title)
    {
        Ailu::WString wide_title;
        if (!Ailu::Utf8ToWide(title, wide_title))
            return L"[invalid UTF-8 window title]";
        return wide_title;
    }

    class MyDropTarget : public IDropTarget
    {
    public:
        explicit MyDropTarget(std::function<void(Ailu::Vector<Ailu::WString> &, POINTL)> on_drop)
            : _on_drop(std::move(on_drop))
        {
        }

        // Implement IUnknown methods
        ULONG STDMETHODCALLTYPE AddRef() override { return ++_ref_count; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            const ULONG ref_count = --_ref_count;
            if (ref_count == 0u)
            {
                auto *self = this;
                AL_DELETE(self);
            }
            return ref_count;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override
        {
            if (riid == IID_IUnknown || riid == IID_IDropTarget)
            {
                *ppvObject = static_cast<IDropTarget *>(this);
                AddRef();
                return S_OK;
            }
            *ppvObject = nullptr;
            return E_NOINTERFACE;
        }

        HRESULT DragEnter(IDataObject *, DWORD, POINTL, DWORD *pdwEffect) override
        {
            *pdwEffect = DROPEFFECT_COPY;
            return S_OK;
        }

        HRESULT DragLeave() override
        {
            return S_OK;
        }

        HRESULT Drop(IDataObject *data_object, DWORD, POINTL point, DWORD *pdwEffect) override
        {
            *pdwEffect = DROPEFFECT_COPY;
            if (data_object == nullptr)
                return S_OK;

            FORMATETC format;
            format.cfFormat = CF_HDROP;
            format.ptd = nullptr;
            format.dwAspect = DVASPECT_CONTENT;
            format.lindex = -1;
            format.tymed = TYMED_HGLOBAL;

            STGMEDIUM medium;
            if (FAILED(data_object->GetData(&format, &medium)))
                return S_OK;

            HDROP drop = static_cast<HDROP>(GlobalLock(medium.hGlobal));
            if (drop != nullptr)
            {
                const UINT file_count = DragQueryFile(drop, 0xFFFFFFFF, nullptr, 0);
                Ailu::Vector<Ailu::WString> dragged_files(file_count);
                for (UINT i = 0; i < file_count; ++i)
                {
                    const UINT path_length = DragQueryFile(drop, i, nullptr, 0);
                    Ailu::WString file_path(path_length + 1u, L'\0');
                    DragQueryFile(drop, i, file_path.data(), path_length + 1);
                    file_path.resize(path_length);
                    dragged_files[i] = std::move(file_path);
                }
                if (_on_drop && !dragged_files.empty())
                    _on_drop(dragged_files, point);
                GlobalUnlock(medium.hGlobal);
            }
            ReleaseStgMedium(&medium);
            return S_OK;
        }

        HRESULT DragOver(DWORD, POINTL, DWORD *pdwEffect) override
        {
            *pdwEffect = DROPEFFECT_COPY;
            return S_OK;
        }

    private:
        std::function<void(Ailu::Vector<Ailu::WString> &, POINTL)> _on_drop;
        ULONG _ref_count = 1u;
    };
}

namespace Ailu
{
    // static const wchar_t *kAppTitleIconPath = ToWChar(kEngineResRootPath + "Icons/app_title_icon.ico");
    // static const wchar_t *kAppIconPath = ToWChar(kEngineResRootPath + "Icons/app_icon.ico");

    static void HideCursor()
    {
        while (::ShowCursor(FALSE) >= 0);// 隐藏鼠标指针，直到它不再可见
    }

    static void ShowCursor()
    {
        while (::ShowCursor(TRUE) < 0);// 显示鼠标指针，直到它可见
    }

    // 禁用输入法
    static void DisableIME(HWND hWnd)
    {
        ImmAssociateContext(hWnd, NULL);
    }

    // 恢复输入法
    static void EnableIME(HWND hWnd)
    {
        HIMC hIMC = ImmGetContext(hWnd);
        if (hIMC)
        {
            ImmAssociateContext(hWnd, hIMC);
            ImmReleaseContext(hWnd, hIMC);
        }
    }

    DWORD cmd_id;
    static void CreateConsoleProcess()
    {
        // 创建用于重定向的管道
        HANDLE hStdOutputRead, hStdOutputWrite;
        HANDLE hStdInputRead, hStdInputWrite;
        SECURITY_ATTRIBUTES sa;
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.lpSecurityDescriptor = nullptr;
        sa.bInheritHandle = TRUE;

        // 创建输出管道
        CreatePipe(&hStdOutputRead, &hStdOutputWrite, &sa, 0);
        SetHandleInformation(hStdOutputRead, HANDLE_FLAG_INHERIT, 0);

        // 创建输入管道
        CreatePipe(&hStdInputRead, &hStdInputWrite, &sa, 0);
        SetHandleInformation(hStdInputWrite, HANDLE_FLAG_INHERIT, 0);

        // 设置启动信息
        STARTUPINFO si = {sizeof(STARTUPINFO)};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hStdOutputWrite;
        si.hStdError = hStdOutputWrite;
        si.hStdInput = hStdInputRead;

        // 进程信息
        PROCESS_INFORMATION pi;
        wchar_t commandLine[] = L"cmd.exe";
        // 创建控制台进程
        if (CreateProcess(
                    nullptr,           // No module name (use command line)
                    commandLine,       // Command line
                    nullptr,           // Process handle not inheritable
                    nullptr,           // Thread handle not inheritable
                    TRUE,              // Set handle inheritance to TRUE
                    CREATE_NEW_CONSOLE,// Create a new console
                    nullptr,           // Use parent's environment block
                    nullptr,           // Use parent's starting directory
                    &si,               // Pointer to STARTUPINFO structure
                    &pi)               // Pointer to PROCESS_INFORMATION structure
        )
        {
            // 关闭不必要的管道句柄
            CloseHandle(hStdOutputWrite);
            CloseHandle(hStdInputRead);
            //::WaitForSingleObject(pi.hProcess, INFINITE);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            cmd_id = pi.dwProcessId;
        }
        else
        {
            std::cerr << "Failed to create console process" << std::endl;
        }
    }

    // Function to redirect standard input/output to the console
    static void RedirectIOToConsole()
    {
        // Open the console's standard input, output, and error streams
        FILE *fp;
        freopen_s(&fp, "CONOUT$", "w", stdout);
        freopen_s(&fp, "CONOUT$", "w", stderr);
        freopen_s(&fp, "CONIN$", "r", stdin);

        // Set the console code page to UTF-8 so console known how to interpret string data
        SetConsoleOutputCP(CP_UTF8);

        std::cout << "Console attached and ready for output!" << std::endl;
    }

    WinWindow::WinWindow(const WindowProps &prop)
    {
        Init(prop);
    }

    WinWindow::~WinWindow()
    {
        Shutdown();
    }

    void WinWindow::Init(const WindowProps &prop)
    {
#ifdef _USE_CONSOLE
        //调用 alloc分配的console无法对字符进行着色，需要手动创建进程，但是
        //需要等待控制台创建完成 attach才能成功，复杂的等待机制以后再写
        // //https://stackoverflow.com/questions/5907917/how-to-use-win32-createprocess-function-to-wait-until-the-child-done-to-write-to
        // CreateConsoleProcess();
        // Sleep(1000);
        // if (AttachConsole(cmd_id))
        // {
        //     RedirectIOToConsole();
        //     std::cout << "Hello from attached console!" << std::endl;
        // }
        // Try to attach to the parent process console
        if (AttachConsole(ATTACH_PARENT_PROCESS))
        {
            RedirectIOToConsole();
            std::cout << "Hello from attached console!" << std::endl;
        }
        else
        {
            // If attaching failed, allocate a new console
            //CreateConsoleProcess();
            AllocConsole();
            RedirectIOToConsole();
            std::cout << "Hello from new console!" << std::endl;
        }
#endif
        _data.Width = prop.Width;
        _data.Height = prop.Height;
        _data.Title = prop.Title;
        _data.Handler = [](Event &e)
        {
            //LOG_INFO("Default Event Handle: {}", e.ToString())
            return true;
        };
        _data._flags = prop._flag;
        _reserver_areas.clear();
        auto hinstance = GetModuleHandle(NULL);
        LOG_INFO("Create window {}, ({},{})", prop.Title, prop.Width, prop.Height);
        // Initialize the window class.
        WNDCLASSEX windowClass = {0};
        windowClass.cbSize = sizeof(WNDCLASSEX);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = hinstance;
        windowClass.hCursor = LoadCursor(NULL, IDC_ARROW);
        windowClass.lpszClassName = L"AiluEngineClass";
        RegisterClassEx(&windowClass);
        const u32 style_flags = WS_OVERLAPPEDWINDOW;
        auto main_win = Application::Get().GetWindowPtr();
        bool is_sub_window = false;//main_win != nullptr;
        RECT windowRect = {0, 0, static_cast<LONG>(prop.Width), static_cast<LONG>(prop.Height)};
        if ((prop._flag & EWindowFlags::kWindow_NoTitleBar) == 0u)
            AdjustWindowRect(&windowRect, style_flags, FALSE);
        // Create the window and store a handle to it.
        const WString native_title = ToNativeWindowTitle(_data.Title);
        _hwnd = CreateWindowExW(
                is_sub_window? WS_EX_TOOLWINDOW: WS_EX_APPWINDOW,
                windowClass.lpszClassName,
                native_title.c_str(),
                style_flags,
                CW_USEDEFAULT,
                CW_USEDEFAULT,
                windowRect.right - windowRect.left,
                windowRect.bottom - windowRect.top,
                nullptr,// We have no parent window.
                nullptr,// We aren't using menus.
                hinstance,
                this);
        if (_hwnd && (prop._flag & EWindowFlags::kWindow_NoTitleBar))
        {
            const DWM_WINDOW_CORNER_PREFERENCE corner_preference = DWMWCP_ROUND;
            DwmSetWindowAttribute(_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner_preference, sizeof(corner_preference));
        }
        //dark mode
        //BOOL value = TRUE;
        //::DwmSetWindowAttribute(_hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&value,sizeof(value));
        //移除调整窗口大小的样式
        LONG_PTR style = GetWindowLongPtr(_hwnd, GWL_STYLE);
        //style = style & ~WS_THICKFRAME;
        SetWindowLongPtr(_hwnd, GWL_STYLE, style);
        if ((prop._flag & EWindowFlags::kWindow_Hidden) == 0u)
        {
            ShowWindow(_hwnd, SW_SHOW);
            UpdateWindow(_hwnd);
        }
        SetWindowTextW(_hwnd, native_title.c_str());
        HANDLE title_icon = nullptr;
        HANDLE app_icon = nullptr;
        if (!prop._icon_directory.empty())
        {
            const Path title_icon_path = prop._icon_directory / "app_title_icon.ico";
            const Path app_icon_path = prop._icon_directory / "app_icon.ico";
            title_icon = LoadImageW(nullptr, title_icon_path.c_str(), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_LOADFROMFILE);
            app_icon = LoadImageW(nullptr, app_icon_path.c_str(), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_LOADFROMFILE);
        }
        else if (main_win != nullptr)
        {
            const HWND main_handle = static_cast<HWND>(main_win->GetNativeWindowPtr());
            title_icon = reinterpret_cast<HANDLE>(SendMessageW(main_handle, WM_GETICON, ICON_SMALL, 0));
            app_icon = reinterpret_cast<HANDLE>(SendMessageW(main_handle, WM_GETICON, ICON_BIG, 0));
        }
        if (title_icon && app_icon)
        {
            //Change both icons to the same icon handle.
            SendMessage(_hwnd, WM_SETICON, ICON_SMALL, (LPARAM) title_icon);
            SendMessage(_hwnd, WM_SETICON, ICON_BIG, (LPARAM) app_icon);

            //This will ensure that the application icon gets changed too.
            SendMessage(GetWindow(_hwnd, GW_OWNER), WM_SETICON, ICON_SMALL, (LPARAM) title_icon);
            SendMessage(GetWindow(_hwnd, GW_OWNER), WM_SETICON, ICON_BIG, (LPARAM) app_icon);
        }
        else
        {
            LOG_WARNING("TitleIcon or AppIcon load failed,please check out the path!")
        }
        if (main_win == nullptr)
            Input::SetupPlatformInput(MakeScope<WinInput>(_hwnd));
        DragAcceptFiles(_hwnd, true);
        ChangeWindowMessageFilterEx(_hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(_hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(_hwnd, 0x0049, MSGFLT_ALLOW, nullptr);
        _is_focused = true;
        //关闭输入法
        DisableIME(_hwnd);
        _reserver_areas = {{0.0f, 0.0f, 100.0f, 20.0f}};
        //注册拖动事件，拖动文件时屏蔽输入
        const HRESULT ole_result = OleInitialize(nullptr);
        _ole_initialized = SUCCEEDED(ole_result);
        if (FAILED(ole_result) && ole_result != RPC_E_CHANGED_MODE)
            LOG_WARNING("WinWindow: OleInitialize failed: 0x{:08X}", static_cast<u32>(ole_result));
        MyDropTarget *target = AL_NEW_TAG(EMemoryTag::kCore, MyDropTarget,
                                          [this](Vector<WString> &dragged_files, POINTL point)
        {
            POINT client_point{point.x, point.y};
            ScreenToClient(_hwnd, &client_point);
            LOG_INFO("WinWindow: drop {} file(s) at {}, {}", dragged_files.size(), client_point.x, client_point.y);
            DragFileEvent e(dragged_files, static_cast<f32>(client_point.x), static_cast<f32>(client_point.y));
            e._window = this;
            _data.Handler(e);
        });
        const HRESULT register_drop_result = RegisterDragDrop(_hwnd, target);
        if (FAILED(register_drop_result))
        {
            LOG_ERROR("WinWindow: RegisterDragDrop failed: 0x{:08X}", static_cast<u32>(register_drop_result));
        }
        else
        {
            LOG_INFO("WinWindow: RegisterDragDrop succeeded");
        }
        target->Release();
    }
    void WinWindow::OnUpdate()
    {
#if defined(SEPARATE_LOGIC_THREAD)
        DWORD result = MsgWaitForMultipleObjects(
                0,// 不等其他内核对象
                nullptr,
                FALSE,
                INFINITE,  // 无限等待
                QS_ALLINPUT// 只要有消息就唤醒
        );

        if (result == WAIT_OBJECT_0)
        {
            MSG msg;
            if (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
        }
#else
        MSG msg = {};
        constexpr u32 kMaxMessagesPerUpdate = 128u;
        u32 processed_message_count = 0u;
        while (processed_message_count++ < kMaxMessagesPerUpdate && PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
#endif
    }
    u32 WinWindow::GetWidth() const
    {
        return _data.Width;
    }
    u32 WinWindow::GetHeight() const
    {
        return _data.Height;
    }
    f32 WinWindow::QueryContentScale() const
    {
        if (_hwnd == nullptr)
            return 1.0f;
        // A DPI-unaware process still reports 96 here; only an aware host asks for physical text pixels.
        const UINT dpi = GetDpiForWindow(_hwnd);
        return dpi != 0u ? static_cast<f32>(dpi) / 96.0f : 1.0f;
    }
    void WinWindow::SetWindowSize(u16 w, u16 h)
    {
        SetWindowPos(_hwnd, nullptr, 0, 0, w, h,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void WinWindow::SetClientSize(u16 w, u16 h)
    {
        RECT rc = {0, 0, (LONG) w, (LONG) h};
        DWORD style = GetWindowLong(_hwnd, GWL_STYLE);
        DWORD exStyle = GetWindowLong(_hwnd, GWL_EXSTYLE);

        AdjustWindowRectEx(&rc, style, FALSE, exStyle);

        int winW = rc.right - rc.left;
        int winH = rc.bottom - rc.top;

        SetWindowPos(_hwnd, nullptr, 0, 0, winW, winH,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void WinWindow::SetMinimumClientSize(u16 w, u16 h)
    {
        _data._minimum_client_width = w;
        _data._minimum_client_height = h;
        SetWindowPos(_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    std::tuple<u16, u16> Ailu::WinWindow::GetWindowSize()
    {
        return std::tuple<u16, u16>((u16)_data.Width, (u16)_data.Height);
    }
    std::tuple<u16, u16> Ailu::WinWindow::GetClientSize()
    {
        RECT rc;
        GetClientRect(_hwnd, &rc);
        u16 w = static_cast<u16>(rc.right - rc.left);
        u16 h = static_cast<u16>(rc.bottom - rc.top);
        return {w, h};
    }

    void WinWindow::SetEventHandler(const EventHandler &handler)
    {
        _data.Handler = handler;
    }
    void WinWindow::SetVSync(bool enabled)
    {
    }
    bool WinWindow::IsVSync() const
    {
        return false;
    }

    void *WinWindow::GetNativeWindowPtr() const
    {
        return static_cast<void *>(_hwnd);
    }

    std::tuple<i32, i32> WinWindow::GetClientPosition() const 
    {
        POINT pt = { 0, 0 };
        ClientToScreen(_hwnd, &pt);
        return { static_cast<i32>(pt.x), static_cast<i32>(pt.y) };
    }

    std::tuple<i32, i32> WinWindow::GetWindowPosition() const
    {
        RECT rc;
        GetWindowRect(_hwnd, &rc);
        return {rc.left, rc.top};// 窗口左上角在屏幕坐标的位置
    }

    void WinWindow::SetTitle(const String& title)
    {
        _data.Title = title;
        const WString native_title = ToNativeWindowTitle(_data.Title);
        SetWindowTextW(_hwnd, native_title.c_str());
    }

    String WinWindow::GetTitle()
    {
        return _data.Title;
    }

    void WinWindow::EmitTextInput(const WString &text)
    {
        String utf8_text;
        if (text.empty() || !WideToUtf8(text, utf8_text))
            return;
        TextInputEvent event(std::move(utf8_text));
        event._window = this;
        _data.Handler(event);
    }

    void WinWindow::Minimize()
    {
        SendMessage(_hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    }

    void WinWindow::ToggleMaximize()
    {
        // 用 Post 而不是 Send：该接口通常从 UI 点击回调里调用，Send 会让
        // WM_SIZE -> ResizeSwapChain 在当前帧的 UI 事件派发中间重入执行。
        // Post 后系统命令在消息泵里处理，resize 落在帧边界。
        // 注意：实测 Post/Send 都还会出现"最大化后旧图标残留"，所以这不是该问题的
        // 修复，只是让 resize 不再重入事件派发。
        PostMessage(_hwnd, WM_SYSCOMMAND, IsZoomed(_hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
    }

    void WinWindow::RequestClose()
    {
        PostMessage(_hwnd, WM_CLOSE, 0, 0);
    }

    bool WinWindow::IsMaximized() const
    {
        return IsZoomed(_hwnd) != FALSE;
    }

    void WinWindow::SetPosition(i32 x, i32 y)
    {
        if ((_data._flags & EWindowFlags::kWindow_Hidden) != 0u)
        {
            SetWindowPos(_hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return;
        }
        SetWindowPos(_hwnd, HWND_TOP, x, y, (i32)_data.Width, (i32)_data.Height, SWP_SHOWWINDOW);
    }

    std::tuple<f32, f32, f32, f32> WinWindow::ReserveArea() const
    {
        return _reserver_areas.empty() ? std::tuple<f32, f32, f32, f32>{0.0f, 0.0f, 0.0f, 0.0f} : _reserver_areas.front();
    }

    void WinWindow::ReserveArea(f32 x, f32 y, f32 w, f32 h)
    {
        _reserver_areas = {{x, y, w, h}};
    }

    void WinWindow::ReserveAreas(const std::vector<std::tuple<f32, f32, f32, f32>> &areas)
    {
        _reserver_areas = areas;
    }

    void WinWindow::Shutdown()
    {
        SetRelativeMouseMode(false);
        if (_hwnd != nullptr)
        {
            HWND hwnd = _hwnd;
            if (_modal_timer != 0)
            {
                KillTimer(hwnd, _modal_timer);
                _modal_timer = 0;
            }
            DestroyWindow(hwnd);
            // WM_DESTROY normally clears the handle and revokes DragDrop. Keep a
            // fallback for a failed or externally destroyed HWND.
            if (_hwnd != nullptr)
            {
                RevokeDragDrop(hwnd);
                _hwnd = nullptr;
            }
        }
        if (_ole_initialized)
        {
            OleUninitialize();
            _ole_initialized = false;
        }
    }

#define HIGH_BIT(x, n) ((x) >> (n))
#define LOW_BIT(x, n) ((x) & ((1 << (n)) - 1))

    bool WinWindow::OwnsRawMouseRegistration() const
    {
        UINT count = 0u;
        if (GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) return false;
        std::vector<RAWINPUTDEVICE> devices(count);
        if (count == 0u || GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) return false;
        for (const auto &device : devices)
            if (device.usUsagePage == 0x01 && device.usUsage == 0x02)
                return device.hwndTarget == _hwnd && device.dwFlags == 0u;
        return false;
    }

    void WinWindow::NotifyMouseModeChanged()
    {
        MouseModeChangedEvent event;
        event._window = this;
        _data.Handler(event);
    }

    void WinWindow::UpdateMouseClip()
    {
        if (!_relative_mouse_active) return;
        if (GetFocus() != _hwnd || GetForegroundWindow() != _hwnd || IsIconic(_hwnd))
        {
            DeactivateRelativeMouse(false);
            return;
        }
        RECT client_rect{};
        GetClientRect(_hwnd, &client_rect);
        MapWindowPoints(_hwnd, nullptr, reinterpret_cast<POINT *>(&client_rect), 2u);
        if (ClipCursor(&client_rect))
        {
            _mouse_clip_rect = client_rect;
            _owns_mouse_clip = true;
        }
    }

    bool WinWindow::ActivateRelativeMouse()
    {
        if (_relative_mouse_active) return true;
        if (_hwnd == nullptr || GetFocus() != _hwnd || GetForegroundWindow() != _hwnd || IsIconic(_hwnd)) return true;
        if (GetCapture() != nullptr && GetCapture() != _hwnd) return false;
        // Raw mouse registration is process-wide. Do not steal another native component's device registration.
        UINT count = 0u;
        if (GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) return false;
        std::vector<RAWINPUTDEVICE> devices(count);
        if (count != 0u && GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) return false;
        for (const auto &device : devices)
        {
            if (device.usUsagePage == 0x01 && device.usUsage == 0x02)
            {
                LOG_ERROR("Relative mouse: another component already owns the process raw mouse registration");
                return false;
            }
        }
        RAWINPUTDEVICE device{0x01, 0x02, 0u, _hwnd}; // Foreground only; keep legacy button/UI messages.
        if (!RegisterRawInputDevices(&device, 1u, sizeof(device)))
        {
            LOG_ERROR("Relative mouse: raw input registration failed: {}", GetLastError());
            return false;
        }
        GetCursorPos(&_restore_mouse_position);
        GetClipCursor(&_restore_mouse_clip);
        _relative_mouse_delta = Vector2f::kZero;
        _relative_mouse_active = true;
        ++_mouse_input_generation;
        SetCapture(_hwnd);
        if (GetCapture() != _hwnd)
        {
            DeactivateRelativeMouse();
            return false;
        }
        UpdateMouseClip();
        if (!_relative_mouse_active || !_owns_mouse_clip)
        {
            DeactivateRelativeMouse();
            return false;
        }
        do { ++_cursor_hide_calls; } while (::ShowCursor(FALSE) >= 0);
        ::SetCursor(nullptr);
        NotifyMouseModeChanged();
        return true;
    }

    void WinWindow::DeactivateRelativeMouse(bool restore_position)
    {
        _relative_mouse_delta = Vector2f::kZero;
        if (!_relative_mouse_active) return;
        _relative_mouse_active = false; // ReleaseCapture may synchronously send WM_CAPTURECHANGED.
        ++_mouse_input_generation;
        if (OwnsRawMouseRegistration())
        {
            RAWINPUTDEVICE device{0x01, 0x02, RIDEV_REMOVE, nullptr};
            RegisterRawInputDevices(&device, 1u, sizeof(device));
        }
        RECT current_clip{};
        if (_owns_mouse_clip && GetClipCursor(&current_clip) && EqualRect(&current_clip, &_mouse_clip_rect))
            ClipCursor(&_restore_mouse_clip);
        _owns_mouse_clip = false;
        if (GetCapture() == _hwnd) ReleaseCapture();
        while (_cursor_hide_calls != 0u)
        {
            ::ShowCursor(TRUE);
            --_cursor_hide_calls;
        }
        if (restore_position && GetForegroundWindow() == _hwnd && GetFocus() == _hwnd)
            SetCursorPos(_restore_mouse_position.x, _restore_mouse_position.y);
        if (GetForegroundWindow() == _hwnd) ::SetCursor(LoadCursor(nullptr, IDC_ARROW));
        NotifyMouseModeChanged();
    }

    bool WinWindow::SetRelativeMouseMode(bool enabled)
    {
        if (_hwnd != nullptr && GetCurrentThreadId() != GetWindowThreadProcessId(_hwnd, nullptr)) return false;
        const bool was_requested = _relative_mouse_requested;
        const u64 previous_generation = _mouse_input_generation;
        _relative_mouse_requested = enabled;
        if (!enabled)
        {
            DeactivateRelativeMouse();
            if (was_requested && previous_generation == _mouse_input_generation)
            {
                ++_mouse_input_generation;
                NotifyMouseModeChanged();
            }
            return true;
        }
        if (_hwnd == nullptr || !ActivateRelativeMouse())
        {
            _relative_mouse_requested = false;
            return false;
        }
        if (!was_requested && previous_generation == _mouse_input_generation)
        {
            ++_mouse_input_generation;
            NotifyMouseModeChanged();
        }
        return true;
    }

    Vector2f WinWindow::ConsumeRelativeMouseDelta()
    {
        const auto delta = _relative_mouse_delta;
        _relative_mouse_delta = Vector2f::kZero;
        return delta;
    }

    LRESULT WinWindow::WindowProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto *window = reinterpret_cast<WinWindow *>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
        // These messages maintain native ownership and must run even when an ImGui handler consumes UI input.
        if (window != nullptr)
        {
            if (message == WM_INPUT && window->_relative_mouse_active)
            {
                RAWINPUT input{};
                UINT size = sizeof(input);
                if (window->_relative_mouse_active && GetFocus() == hWnd && GetForegroundWindow() == hWnd &&
                    GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
                    input.header.dwType == RIM_TYPEMOUSE && (input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0u)
                {
                    window->_relative_mouse_delta.x += static_cast<f32>(input.data.mouse.lLastX);
                    window->_relative_mouse_delta.y += static_cast<f32>(input.data.mouse.lLastY);
                }
                return DefWindowProc(hWnd, message, wParam, lParam); // Required foreground raw-input cleanup.
            }
            // Cross-process deactivation sends CANCELMODE/CAPTURECHANGED before KILLFOCUS; suspend before native capture cleanup.
            if (message == WM_CANCELMODE || message == WM_KILLFOCUS || (message == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) ||
                (message == WM_ACTIVATEAPP && !wParam) || message == WM_ENTERSIZEMOVE ||
                (message == WM_SIZE && wParam == SIZE_MINIMIZED))
                window->DeactivateRelativeMouse(false);
            if (message == WM_CLOSE || message == WM_DESTROY)
                window->SetRelativeMouseMode(false);
            if (message == WM_CAPTURECHANGED && window->_relative_mouse_active && reinterpret_cast<HWND>(lParam) != hWnd)
            {
                if (GetForegroundWindow() == hWnd && GetFocus() == hWnd)
                    window->_relative_mouse_requested = false;
                window->DeactivateRelativeMouse(false);
            }
            if ((message == WM_SETFOCUS || (message == WM_ACTIVATEAPP && wParam) || message == WM_EXITSIZEMOVE) &&
                window->_relative_mouse_requested && !window->ActivateRelativeMouse())
                window->_relative_mouse_requested = false;
            if (message == WM_MOVE || message == WM_SIZE)
                window->UpdateMouseClip();
            if (message == WM_SETCURSOR && window->_relative_mouse_active)
            {
                ::SetCursor(nullptr);
                return TRUE;
            }
        }
#ifdef DEAR_IMGUI
        //ImGui_ImplWin32_WndProcHandler(hWnd, message, wParam, lParam);
        const bool relative_mouse_message = window != nullptr && window->_relative_mouse_active && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST;
        if (!relative_mouse_message && ImGui_ImplWin32_WndProcHandler(hWnd, message, wParam, lParam))
            return true;
#endif// DEAR_IMGUI
        if (message == WM_NCCREATE)
        {
            auto *create_struct = reinterpret_cast<CREATESTRUCT *>(lParam);
            window = static_cast<WinWindow *>(create_struct->lpCreateParams);
            SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
        }
        return window ? window->WindowProcImpl(hWnd, message, wParam, lParam)
                      : DefWindowProc(hWnd, message, wParam, lParam);
    }

#pragma warning(push)
#pragma warning(disable : 4244)
    LRESULT WinWindow::WindowProcImpl(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        static bool s_is_track = false;
        switch (message)
        {
            case WM_NCCALCSIZE:
                if (_data._flags & EWindowFlags::kWindow_NoTitleBar)
                {
                    // A borderless maximized window can cover the monitor instead of its work area.
                    // Keep the client area out of the taskbar and any edge-docked system UI.
                    if (wParam != FALSE && IsZoomed(hWnd))
                    {
                        auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(lParam);
                        MONITORINFO monitor_info{sizeof(MONITORINFO)};
                        const HMONITOR monitor = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
                        if (GetMonitorInfo(monitor, &monitor_info))
                            params->rgrc[0] = monitor_info.rcWork;
                    }
                    return 0;
                }
                break;
            case WM_CREATE:
            {
                //DragAcceptFiles(_hwnd, true);
                //DragAcceptFiles(((LPCREATESTRUCT)lParam)->hwndParent, TRUE);
            }
                return 0;
            case WM_DROPFILES:
            {
                // Handle dropped files
                HDROP hDrop = (HDROP) wParam;
                UINT fileCount = DragQueryFile(hDrop, 0xFFFFFFFF, NULL, 0);
                Vector<WString> draged_files(fileCount);
                for (UINT i = 0; i < fileCount; ++i)
                {
                    UINT pathLength = DragQueryFile(hDrop, i, NULL, 0);
                    wchar_t *filePath = AL_ALLOC_TAG(EMemoryTag::kTemporary, wchar_t, pathLength + 1);
                    DragQueryFile(hDrop, i, filePath, pathLength + 1);
                    draged_files[i] = filePath;
                    AL_FREE(filePath);
                }
                POINT drop_point{};
                DragQueryPoint(hDrop, &drop_point);
                DragFileEvent e(draged_files, static_cast<f32>(drop_point.x), static_cast<f32>(drop_point.y));
                e._window = this;
                _data.Handler(e);

                DragFinish(hDrop);
            }
                return 0;
            case WM_CHAR:
            {
                const wchar_t code_unit = static_cast<wchar_t>(wParam);
                if (code_unit >= 0xD800 && code_unit <= 0xDBFF)
                {
                    _pending_high_surrogate = code_unit;
                    return 0;
                }
                if (code_unit >= 0xDC00 && code_unit <= 0xDFFF)
                {
                    if (_pending_high_surrogate == 0)
                        return 0;
                    WString text{_pending_high_surrogate, code_unit};
                    _pending_high_surrogate = 0;
                    EmitTextInput(text);
                    return 0;
                }
                if (_pending_high_surrogate != 0)
                    _pending_high_surrogate = 0;
                EmitTextInput(WString(1, code_unit));
            }
                return 0;
            case WM_UNICHAR:
            {
                if (wParam == UNICODE_NOCHAR)
                    return TRUE;
                const u32 codepoint = static_cast<u32>(wParam);
                if (codepoint <= 0xFFFFu)
                    EmitTextInput(WString(1, static_cast<wchar_t>(codepoint)));
                else if (codepoint <= 0x10FFFFu)
                {
                    const u32 value = codepoint - 0x10000u;
                    EmitTextInput(WString{static_cast<wchar_t>(0xD800u + (value >> 10u)),
                                          static_cast<wchar_t>(0xDC00u + (value & 0x3FFu))});
                }
            }
                return 0;
            case WM_IME_COMPOSITION:
            {
                if ((lParam & GCS_RESULTSTR) != 0)
                {
                    const HIMC input_context = ImmGetContext(hWnd);
                    if (input_context != nullptr)
                    {
                        const LONG byte_count = ImmGetCompositionStringW(input_context, GCS_RESULTSTR, nullptr, 0);
                        if (byte_count > 0)
                        {
                            WString text(static_cast<size_t>(byte_count) / sizeof(wchar_t), L'\0');
                            ImmGetCompositionStringW(input_context, GCS_RESULTSTR, text.data(), byte_count);
                            EmitTextInput(text);
                        }
                        ImmReleaseContext(hWnd, input_context);
                    }
                }
            }
                return 0;
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN:
            {
                KeyPressedEvent e(static_cast<u8>(wParam), lParam & 0xFFFF);
                e._window = this;
                //LOG_INFO("WM_KEYDOWN: {}", e.GetKeyCode());
                _data.Handler(e);
            }
                return 0;
            case WM_KEYUP:
            case WM_SYSKEYUP:
            {
                KeyReleasedEvent e(wParam);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_PAINT:
            {
                // DX12 presents independently. Validate native damage so WM_PAINT cannot starve WM_TIMER.
                PAINTSTRUCT paint{};
                BeginPaint(hWnd, &paint);
                EndPaint(hWnd, &paint);
                return 0;
            }
            case WM_CLOSE:
            {
                auto *application = Application::Instance();
                WindowCloseEvent e(_hwnd);
                e._window = this;
                _data.Handler(e);
                // Owners may defer child-window destruction until their UI and swapchain are released.
                if (e.Handled() || (application != nullptr && this == application->GetWindowPtr()))
                    return 0;
                break;
            }
            case WM_DESTROY:
            {
                const HWND destroyed_hwnd = _hwnd != nullptr ? _hwnd : hWnd;
                if (_modal_timer != 0)
                {
                    KillTimer(destroyed_hwnd, _modal_timer);
                    _modal_timer = 0;
                }
                RevokeDragDrop(destroyed_hwnd);
                _hwnd = nullptr;
                WindowCloseEvent e(destroyed_hwnd);
                e._window = this;
                _data.Handler(e);
                if (this == Application::Get().GetWindowPtr())
                    PostQuitMessage(0);
            }
                return 0;
            case WM_SETFOCUS:
            {
                WindowFocusEvent e;
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_KILLFOCUS:
            {
                WindowLostFocusEvent e;
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_SIZE:
            {
                if (wParam == SIZE_MINIMIZED)
                {
                    WindowMinimizeEvent e;
                    e._window = this;
                    _data.Handler(e);
                }
                else
                {
                    u32 w = static_cast<u32>(lParam & 0XFFFF), h = static_cast<u32>(lParam >> 16);
                    _data.Width = w;
                    _data.Height = h;
                    WindowResizeEvent e(hWnd, w, h);
                    e._window = this;
                    _data.Handler(e);
                }
            }
                return 0;
            case WM_MOUSEMOVE:
            {
                if (!s_is_track)
                {
                    TRACKMOUSEEVENT tme;
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;// 请求接收 WM_MOUSELEAVE
                    tme.hwndTrack = _hwnd;
                    tme.dwHoverTime = HOVER_DEFAULT;
                    TrackMouseEvent(&tme);
                    s_is_track = true;
                }
                MouseMovedEvent e(static_cast<float>(LOW_BIT(lParam, 16)), static_cast<float>(HIGH_BIT(lParam, 16)));
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_MBUTTONDOWN:
            {
                /*MK_LBUTTON
			0x0001
			The left mouse button is down.
			MK_MBUTTON
			0x0010
			The middle mouse button is down.
			MK_RBUTTON
			0x0002
			The right mouse button is down.
			*/
                MouseButtonPressedEvent e(EKey::kMBUTTON);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_MBUTTONUP:
            {
                MouseButtonReleasedEvent e(EKey::kMBUTTON);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_LBUTTONDOWN:
            {
                MouseButtonPressedEvent e(EKey::kLBUTTON);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_LBUTTONUP:
            {
                MouseButtonReleasedEvent e(EKey::kLBUTTON);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_RBUTTONDOWN:
            {
                MouseButtonPressedEvent e(EKey::kRBUTTON);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_RBUTTONUP:
            {
                MouseButtonReleasedEvent e(EKey::kRBUTTON);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_MOUSEWHEEL:
            {
                auto zDelta = GET_WHEEL_DELTA_WPARAM(wParam);
                MouseScrollEvent e(static_cast<float>(zDelta));
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_TIMER:
            {
                if (_modal_timer != 0 && wParam == _modal_timer)
                {
                    WindowModalTickEvent e;
                    e._window = this;
                    _data.Handler(e);
                    return 0;
                }
                break;
            }
            case WM_ENTERSIZEMOVE:
            {
                // This timer is dispatched by the native modal loop even while DispatchMessage is blocked.
                if (_modal_timer == 0)
                {
                    constexpr UINT_PTR kModalFrameTimer = 0xA11u;
                    _modal_timer = SetTimer(hWnd, kModalFrameTimer, 16, nullptr);
                    if (_modal_timer == 0)
                        LOG_WARNING("WinWindow: modal frame timer creation failed: {}", GetLastError());
                }
                WindowMovedEvent e(true);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_EXITSIZEMOVE:
            {
                if (_modal_timer != 0)
                {
                    KillTimer(hWnd, _modal_timer);
                    _modal_timer = 0;
                }
                WindowMovedEvent e(false);
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_MOUSELEAVE:
            {
                s_is_track = false;
                MouseExitWindowEvent e;
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_MOUSEHOVER:
            {
                MouseEnterWindowEvent e;
                e._window = this;
                _data.Handler(e);
            }
                return 0;
            case WM_GETMINMAXINFO:
            {
                auto *min_max_info = reinterpret_cast<MINMAXINFO *>(lParam);
                if (_data._flags & EWindowFlags::kWindow_NoTitleBar)
                {
                    MONITORINFO monitor_info{sizeof(MONITORINFO)};
                    const HMONITOR monitor = MonitorFromWindow(_hwnd, MONITOR_DEFAULTTONEAREST);
                    if (GetMonitorInfo(monitor, &monitor_info))
                    {
                        const RECT &work = monitor_info.rcWork;
                        const RECT &monitor_rect = monitor_info.rcMonitor;
                        min_max_info->ptMaxPosition.x = work.left - monitor_rect.left;
                        min_max_info->ptMaxPosition.y = work.top - monitor_rect.top;
                        min_max_info->ptMaxSize.x = work.right - work.left;
                        min_max_info->ptMaxSize.y = work.bottom - work.top;
                    }
                }
                if (_data._minimum_client_width != 0u || _data._minimum_client_height != 0u)
                {
                    RECT minimum_rect{0, 0, _data._minimum_client_width, _data._minimum_client_height};
                    const DWORD style = static_cast<DWORD>(GetWindowLongPtr(_hwnd, GWL_STYLE));
                    const DWORD extended_style = static_cast<DWORD>(GetWindowLongPtr(_hwnd, GWL_EXSTYLE));
                    if (AdjustWindowRectEx(&minimum_rect, style, FALSE, extended_style))
                    {
                        min_max_info->ptMinTrackSize.x = minimum_rect.right - minimum_rect.left;
                        min_max_info->ptMinTrackSize.y = minimum_rect.bottom - minimum_rect.top;
                    }
                }
                return 0;
            }
            break;
            case WM_NCHITTEST://无边框窗口的移动/缩放
            {
                static const auto is_point_inside = [](Vector2f point, Vector4f rect) {
                    return point.x >= rect.x && point.x <= rect.x + rect.z && point.y >= rect.y && point.y <= rect.y + rect.w;
                };
                if (_data._flags & EWindowFlags::kWindow_NoTitleBar)
                {
                    // Hit testing must use the queried screen point, including signed multi-monitor coordinates.
                    POINT hit_point{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
                    ScreenToClient(hWnd, &hit_point);
                    const Vector2f pos{static_cast<f32>(hit_point.x), static_cast<f32>(hit_point.y)};
                    const f32 border = 4.0f;
                    if (pos.y < border)
                    {
                        if (pos.x < border)
                            return HTTOPLEFT;
                        else if (pos.x > _data.Width - border)
                            return HTTOPRIGHT;
                        return HTTOP;
                    }
                    if (pos.y > _data.Height - border)
                    {
                        if (pos.x < border)
                            return HTBOTTOMLEFT;
                        else if (pos.x > _data.Width - border)
                            return HTBOTTOMRIGHT;
                        return HTBOTTOM;
                    }
                    if (pos.x < border)
                        return HTLEFT;
                    if (pos.x > _data.Width - border)
                        return HTRIGHT;
                    for (const auto &[x, y, width, height] : _reserver_areas)
                    {
                        if (is_point_inside(pos, {x, y, width, height}))
                            return HTCAPTION;
                    }
                }
            }
            break;
            case WM_SETCURSOR:
            {
                const auto hit_area = LOWORD(lParam);
                MouseSetCursorEvent e(MouseSetCursorEvent::kUseCurrentCursor, hit_area == HTCLIENT);
                if (hit_area == HTLEFT || hit_area == HTRIGHT)
                    e = MouseSetCursorEvent(static_cast<u8>(ECursorType::kSizeEW), false);
                else if (hit_area == HTTOP || hit_area == HTBOTTOM)
                    e = MouseSetCursorEvent(static_cast<u8>(ECursorType::kSizeNS), false);
                else if (hit_area == HTTOPLEFT || hit_area == HTBOTTOMRIGHT)
                    e = MouseSetCursorEvent(static_cast<u8>(ECursorType::kSizeNWSE), false);
                else if (hit_area == HTTOPRIGHT || hit_area == HTBOTTOMLEFT)
                    e = MouseSetCursorEvent(static_cast<u8>(ECursorType::kSizeNESW), false);
                else if (hit_area == HTCAPTION)
                    e = MouseSetCursorEvent(static_cast<u8>(ECursorType::kArrow), false);
                else if (hit_area != HTCLIENT)
                    break;
                e._window = this;
                _data.Handler(e);
                return TRUE;
            }
        }
        // Handle any messages the switch statement didn't.
        //LOG_WARNING("Unhandled message: " + std::to_string(message));
        return DefWindowProc(hWnd, message, wParam, lParam);
    }

#pragma warning(pop)
}// namespace Ailu
