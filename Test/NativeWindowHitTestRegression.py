"""Exercise the production WM_NCHITTEST body against a real hidden Win32 window."""
import argparse
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    source = (root / "Engine/Src/Platform/WinWindow.cpp").read_text(encoding="utf-8-sig")
    body = source[source.index("case WM_NCHITTEST:"):source.index("case WM_SETCURSOR:")]
    args.output.mkdir(parents=True, exist_ok=True)
    host = r'''#include <windows.h>
#include <cassert>
#include <tuple>
#include <vector>
#include <iostream>
using f32 = float;
struct Vector2f { float x,y; };
struct Vector4f { float x,y,z,w; };
struct EWindowFlags { static constexpr int kWindow_NoTitleBar=1; };
struct Host {
    struct Data { int _flags=1, Width=400, Height=300; } _data;
    std::vector<std::tuple<float,float,float,float>> _reserver_areas{{120,4,200,28}};
    LRESULT Handle(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
        switch(message) {
''' + body + r'''
        }
        return HTCLIENT;
    }
};
int main() {
    HWND hwnd=CreateWindowExW(0,L"STATIC",L"Dock hit regression",WS_OVERLAPPEDWINDOW,
                              40,40,400,300,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(hwnd);
    Host host;
    auto check=[&](int x,int y,LRESULT expected) {
        POINT point{x,y}; ClientToScreen(hwnd,&point);
        assert(host.Handle(hwnd,WM_NCHITTEST,0,MAKELPARAM(point.x,point.y))==expected);
    };
    auto verify=[&]() {
        check(1,1,HTTOPLEFT); check(399,1,HTTOPRIGHT);
        check(1,299,HTBOTTOMLEFT); check(399,299,HTBOTTOMRIGHT);
        check(200,1,HTTOP); check(200,299,HTBOTTOM);
        check(1,150,HTLEFT); check(399,150,HTRIGHT);
        check(200,16,HTCAPTION); check(20,16,HTCLIENT);
        check(380,16,HTCLIENT); check(200,100,HTCLIENT);
    };
    POINT cursor_before{},cursor_after{}; GetCursorPos(&cursor_before);
    verify();
    SetWindowPos(hwnd,nullptr,-500,-400,400,300,SWP_NOZORDER|SWP_NOACTIVATE);
    verify(); GetCursorPos(&cursor_after);
    assert(cursor_before.x==cursor_after.x && cursor_before.y==cursor_after.y);
    host._reserver_areas.clear(); check(200,16,HTCLIENT);
    DestroyWindow(hwnd);
    std::cout<<"PASS production hit test: eight resize directions, title blank, controls/client, negative screen coordinates; cursor unchanged\n";
}
'''
    (args.output / "native_hit.cpp").write_text(host, encoding="utf-8")
    command = args.output / "run_native.cmd"
    command.write_text('@echo off\ncall "D:/VS2026/VC/Auxiliary/Build/vcvars64.bat" >nul\n'
                       'cl /nologo /utf-8 /std:c++20 /EHsc native_hit.cpp user32.lib /Fe:native_hit.exe\n'
                       'exit /b %errorlevel%\n', encoding="utf-8")
    subprocess.run(["cmd.exe", "/c", str(command.resolve())], cwd=args.output, check=True)
    subprocess.run([str((args.output / "native_hit.exe").resolve())], cwd=args.output, check=True)


if __name__ == "__main__":
    main()
