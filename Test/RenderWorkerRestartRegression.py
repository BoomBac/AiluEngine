"""Exercise production render mode/notification methods and the worker stop-wake gate with real threads."""
import argparse
import re
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True

from DockRegression import extract


def FindVcvars(explicit):
    if explicit:
        return explicit
    for candidate in (
        Path('D:/VS2026/VC/Auxiliary/Build/vcvars64.bat'),
        Path('C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/Auxiliary/Build/vcvars64.bat'),
        Path('C:/Program Files/Microsoft Visual Studio/18/Community/VC/Auxiliary/Build/vcvars64.bat'),
    ):
        if candidate.is_file():
            return candidate
    return None


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--vcvars', type=Path)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    source = (repo / 'Engine/Src/Framework/Common/Application.cpp').read_text(encoding='utf-8-sig')
    methods = '\n'.join(extract(source, marker) for marker in [
        'void Application::RequestMultiThreadRendering(', 'void Application::SetMultiThreadRendering(', 'void Application::WaitForMain(',
        'void Application::WaitForRender(', 'void Application::NotifyMain(', 'void Application::NotifyRender(',
        'void Application::NotifyRenderFailure(', 'void Application::WaitForPendingRenderFrame('])
    pipeline_header = (repo / 'Engine/Inc/Render/RenderPipeline.h').read_text(encoding='utf-8-sig')
    initial_pending = re.search(r'_is_need_wait_for_render_thread\s*=\s*(true|false)', pipeline_header)
    if initial_pending is None:
        raise ValueError('RenderPipeline initial pending state not found')
    worker = (repo / 'Engine/Src/Render/GpuCommandWorker.cpp').read_text(encoding='utf-8-sig')
    loop = extract(worker, 'void GpuCommandWorker::RunAsync(')
    begin = loop.index('// Stop wakes WaitForMain')
    stop_check = re.search(r'if \(_is_stop\.load\(std::memory_order_acquire\)\)\s*break;', loop[begin:])
    if stop_check is None:
        raise ValueError('Production worker stop-wake check not found')
    gate = loop[begin:begin + stop_check.end()]
    args.output.mkdir(parents=True, exist_ok=False)
    program = r'''
#define PROFILE_BLOCK_CPU(...)
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
namespace Render {
struct RenderPipeline {
    inline static RenderPipeline* s_instance=nullptr;
    bool _pending=PIPELINE_INITIAL_PENDING;
    static RenderPipeline* Instance() { return s_instance; }
    bool NeedWaitForRenderThread() { return _pending; }
    void SetRenderThreadFramePending(bool pending) { _pending=pending; }
};
}
enum class EApplicationState { EApplicationState_Exit, Running };
struct Application;
struct Context {
    void SetMultiThreadRendering(bool);
    std::atomic<bool> _frame_open{false}, _frame_sealed{false}, _wait_started{false};
    bool HasSubmissionFrameProtocol() const { return false; }
    bool IsSubmissionFrameOpen() const { return _frame_open.load(); }
    bool IsSubmissionFrameSealed() const { return _frame_sealed.load(); }
    void WaitForSubmissionFrame();
    void FlushPendingCommands() {}
};
Context context;
Context* g_pGfxContext=&context;
struct Application {
    std::atomic<bool> _is_multi_thread_rendering{false};
    std::mutex _mutex;
    std::condition_variable _render_wait, _main_wait;
    bool _main_finished=false, _render_finished=false;
    bool _render_notification_pending=false;
    std::exception_ptr _render_failure;
    int _pending_render_mode=-1;
    EApplicationState State() { return EApplicationState::Running; }
    int _frame_count=0;
    int GetFrameCount() { return _frame_count; }
    void SetMultiThreadRendering(bool);
    void RequestMultiThreadRendering(bool);
    void WaitForMain(); void WaitForRender(); void NotifyMain(); void NotifyRender();
    void NotifyRenderFailure(const char *reason);
    void WaitForPendingRenderFrame();
};
Application app;
void Context::WaitForSubmissionFrame() {
    _wait_started=true;
    std::unique_lock lock(app._mutex);
    app._main_wait.wait(lock, [] { return app._render_finished || app._render_failure; });
    if (app._render_failure) std::rethrow_exception(app._render_failure);
}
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
        _frame_open=false;
        app.NotifyRender();
        if(worker_thread.joinable()) worker_thread.join();
    }
}
''' + methods + r'''
int main() {
    Render::RenderPipeline pipeline;
    Render::RenderPipeline::s_instance=&pipeline;
    assert(!pipeline.NeedWaitForRenderThread());
    app.SetMultiThreadRendering(true);
    app.WaitForPendingRenderFrame();
    assert(sync_count==0);
    app.SetMultiThreadRendering(false);
    assert(sync_count==0);

    // First Present is pending even while application frame count is zero; early join must signal exactly once.
    app.SetMultiThreadRendering(true);
    pipeline.SetRenderThreadFramePending(true);
    app._render_notification_pending=true;
    app.WaitForPendingRenderFrame();
    assert(sync_count==1 && !pipeline.NeedWaitForRenderThread() && !app._render_notification_pending);
    assert(!std::exchange(app._render_notification_pending,false));
    app.SetMultiThreadRendering(false);
    assert(sync_count==1);
    app._frame_count=10;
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
    app.NotifyRenderFailure("injected submission failure");
    bool propagated=false;
    try { app.WaitForRender(); }
    catch (const std::runtime_error &error) { propagated=std::string(error.what()).find("injected")!=std::string::npos; }
    assert(propagated);
    app.SetMultiThreadRendering(true);
    assert(!app._render_failure);
    app.SetMultiThreadRendering(false);
    // A sealed streaming frame must finish before a Dock/teardown caller regains ownership.
    app.SetMultiThreadRendering(true);
    context._frame_open=true; context._frame_sealed=true; context._wait_started=false;
    bool completion_observed=false;
    std::jthread completion([&] {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(!context._wait_started && std::chrono::steady_clock::now()<deadline) std::this_thread::yield();
        completion_observed=context._wait_started && app._is_multi_thread_rendering.load();
        context._frame_open=false;
        app.NotifyMain();
    });
    app.SetMultiThreadRendering(false);
    completion.join();
    assert(completion_observed && !app._is_multi_thread_rendering && !context._frame_open && !worker_thread.joinable());

    // UI/config requests defer an unsealed mode change; an explicit Stop must cancel/join synchronously.
    app.SetMultiThreadRendering(true);
    context._frame_open=true; context._frame_sealed=false; context._wait_started=false;
    app.RequestMultiThreadRendering(false);
    assert(app._is_multi_thread_rendering && app._pending_render_mode==0 && context._frame_open);
    app.SetMultiThreadRendering(false);
    assert(!app._is_multi_thread_rendering && !context._frame_open && !worker_thread.joinable() && !context._wait_started);
    std::cout<<"PASS startup without pending work, frame-zero Present early join exactly once, 200 restart cycles; failure propagated and reset\n";
}
'''
    program = program.replace('PIPELINE_INITIAL_PENDING', initial_pending.group(1))
    (args.output / 'restart.cpp').write_text(program, encoding='utf-8')
    vcvars = FindVcvars(args.vcvars)
    command = args.output / 'run.cmd'
    if vcvars is not None:
        vcvars_line = f'call "{vcvars}" >nul\n'
    elif shutil.which('cl'):
        vcvars_line = ''
    else:
        raise FileNotFoundError('Could not locate vcvars64.bat or cl.exe; pass --vcvars')
    command.write_text('@echo off\n' + vcvars_line +
                       'cl /nologo /utf-8 /std:c++20 /EHsc restart.cpp /Fe:restart.exe\n'
                       'exit /b %errorlevel%\n', encoding='utf-8')
    subprocess.run(['cmd.exe', '/c', str(command.resolve())], cwd=args.output, check=True)
    subprocess.run([str((args.output / 'restart.exe').resolve())], cwd=args.output, check=True, timeout=30)


if __name__ == '__main__':
    Main()
