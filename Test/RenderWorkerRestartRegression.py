"""Exercise production render mode/notification methods and the worker stop-wake gate with real threads."""
import argparse
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from DockRegression import extract


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    source = (repo / 'Engine/Src/Framework/Common/Application.cpp').read_text(encoding='utf-8-sig')
    methods = '\n'.join(extract(source, marker) for marker in [
        'void Application::SetMultiThreadRendering(', 'void Application::WaitForMain(',
        'void Application::WaitForRender(', 'void Application::NotifyMain(', 'void Application::NotifyRender('])
    worker = (repo / 'Engine/Src/RHI/DX12/D3DContext.cpp').read_text(encoding='utf-8-sig')
    loop = extract(worker, 'void GpuCommandWorker::RunAsync(')
    begin = loop.index('// Stop wakes WaitForMain')
    gate = loop[begin:loop.index('GpuResourceRegistry::Get().Sync', begin)]
    args.output.mkdir(parents=True, exist_ok=False)
    program = r'''
#define PROFILE_BLOCK_CPU(...)
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>
namespace Render {
struct RenderPipeline {
    static RenderPipeline* Instance() { return nullptr; }
    bool NeedWaitForRenderThread() { return false; }
    void SetRenderThreadFramePending(bool) {}
};
}
enum class EApplicationState { EApplicationState_Exit, Running };
struct Context { void SetMultiThreadRendering(bool); };
Context context;
Context* g_pGfxContext=&context;
struct Application {
    std::atomic<bool> _is_multi_thread_rendering{false};
    std::mutex _mutex;
    std::condition_variable _render_wait, _main_wait;
    bool _main_finished=false, _render_finished=false;
    EApplicationState State() { return EApplicationState::Running; }
    int GetFrameCount() { return 10; }
    void SetMultiThreadRendering(bool);
    void WaitForMain(); void WaitForRender(); void NotifyMain(); void NotifyRender();
};
Application app;
std::atomic<bool> _is_stop{false};
std::atomic<int> sync_count{0};
std::thread worker_thread;
void Context::SetMultiThreadRendering(bool enabled) {
    if(enabled) {
        _is_stop=false;
        worker_thread=std::thread([] {
            while(!_is_stop.load()) {
                app.WaitForMain();
''' + gate + r'''
                ++sync_count;
                app.NotifyMain();
            }
        });
    } else {
        _is_stop=true;
        app.NotifyRender();
        if(worker_thread.joinable()) worker_thread.join();
    }
}
''' + methods + r'''
int main() {
    for(int i=0;i<200;i++) {
        // A previous stop/completion must never be interpreted as new work on restart.
        {std::lock_guard lock(app._mutex);app._main_finished=true;app._render_finished=true;}
        const int before=sync_count;
        app.SetMultiThreadRendering(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        assert(sync_count==before);
        app.NotifyRender();app.WaitForRender();
        assert(sync_count==before+1);
        app.SetMultiThreadRendering(false);
        assert(sync_count==before+1);
    }
    std::cout<<"PASS 200 real-thread restart cycles: one sync per submitted frame, no stop-wake frame, no stale completion\n";
}
'''
    (args.output / 'restart.cpp').write_text(program, encoding='utf-8')
    command = args.output / 'run.cmd'
    command.write_text('@echo off\ncall "D:/VS2026/VC/Auxiliary/Build/vcvars64.bat" >nul\n'
                       'cl /nologo /utf-8 /std:c++20 /EHsc restart.cpp /Fe:restart.exe\n'
                       'exit /b %errorlevel%\n', encoding='utf-8')
    subprocess.run(['cmd.exe', '/c', str(command.resolve())], cwd=args.output, check=True)
    subprocess.run([str((args.output / 'restart.exe').resolve())], cwd=args.output, check=True, timeout=30)


if __name__ == '__main__':
    Main()
