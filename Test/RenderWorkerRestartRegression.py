"""Exercise extracted Application facade calls; real Worker CV/outcomes live in GpuCommandWorkerSmoke, not a modeled worker."""
import argparse
import json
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
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--vcvars', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Regression artifacts must remain below F:/AiluEngine/TestArtifacts')
    repo = Path(__file__).resolve().parents[1]
    source = (repo / 'Engine/Src/Framework/Common/Application.cpp').read_text(encoding='utf-8-sig')
    methods = '\n'.join(extract(source, marker) for marker in [
        'void Application::RequestMultiThreadRendering(', 'void Application::SetMultiThreadRendering(',
        'void Application::WaitForRender(', 'void Application::NotifyRender(',
        'void Application::NotifyRenderFailure(', 'void Application::WaitForPendingRenderFrame('])
    header = (repo / 'Engine/Inc/Framework/Common/Application.h').read_text(encoding='utf-8-sig')
    for obsolete in ['_render_finished', '_main_finished', 'void WaitForMain(', 'void NotifyMain(']:
        if obsolete in header or obsolete in methods:
            raise ValueError('Obsolete application completion handshake remains: ' + obsolete)
    worker = (repo / 'Engine/Src/Render/GpuCommandWorker.cpp').read_text(encoding='utf-8-sig')
    loop = extract(worker, 'void GpuCommandWorker::RunAsync(')
    if 'WaitForWorkerFrameStart' in loop or 'WaitForMain' in loop:
        raise ValueError('Normal Worker still depends on the removed Application handshake')
    output.mkdir(parents=True, exist_ok=False)
    program = r'''
#define PROFILE_BLOCK_CPU(...)
#include <atomic>
#include <cassert>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using u64 = std::uint64_t;
namespace Render { inline constexpr u64 kInvalidRenderingFrameId = ~u64(0); }
struct Context
{
    bool _producing = false, _outstanding = false, _protocol = true, _fail_wait = false, _resource_pending = false;
    bool _fail_drain = false, _fail_prefix = false;
    u64 _last_id = Render::kInvalidRenderingFrameId, _waited_id = Render::kInvalidRenderingFrameId;
    int _compat_waits = 0, _exact_waits = 0, _legacy_notifications = 0;
    std::vector<std::string> _events;
    bool HasProducingFrame() const { return _producing; }
    bool HasOutstandingSubmissionFrames() const { return _outstanding; }
    bool HasSubmissionFrameProtocol() const { return _protocol; }
    u64 LastSubmissionFrameId() const { return _last_id; }
    void WaitForSubmissionFrame(u64 frame_id)
    {
        ++_exact_waits;
        _waited_id = frame_id;
        throw std::logic_error("Application must delegate mixed lifecycle selection to the compatibility facade");
    }
    void WaitForSubmissionFrame()
    {
        ++_compat_waits;
        if (_fail_wait)
            throw std::runtime_error("injected facade wait failure");
    }
    void DrainSubmissionFrames()
    {
        assert(!_producing);
        _events.push_back("drain");
        if (_fail_drain)
            throw std::runtime_error("injected facade drain failure");
        _outstanding = false;
    }
    void FlushPendingCommands()
    {
        _events.push_back("prefix");
        if (_fail_prefix)
            throw std::runtime_error("injected facade prefix failure");
        _resource_pending = false;
    }
    void NotifyLegacyWorkerFrame() { ++_legacy_notifications; }
    void SetMultiThreadRendering(bool enabled)
    {

        _events.push_back(enabled ? "start" : "stop");
        if (!enabled)
        {
            _producing = false;
            _outstanding = false;
            _resource_pending = false;
        }
    }
};
Context context;
Context *g_pGfxContext = &context;
struct Application
{
    std::atomic<bool> _is_multi_thread_rendering{false};
    int _pending_render_mode = -1;
    bool _exit_requested = false;
    void RequestExit() { _exit_requested = true; }
    void SetMultiThreadRendering(bool);
    void RequestMultiThreadRendering(bool);
    void WaitForRender();
    void NotifyRender();
    void NotifyRenderFailure(const char *reason);
    void WaitForPendingRenderFrame();
};
''' + methods + r'''
int main()
{
    Application app;
    app.WaitForRender();
    assert(context._compat_waits == 1 && context._exact_waits == 0);
    context._last_id = 41u;
    app.WaitForRender();
    assert(context._compat_waits == 2 && context._exact_waits == 0);
    context._fail_wait = true;
    bool failed = false;
    try
    {
        app.WaitForRender();
    }
    catch (const std::runtime_error &)
    {
        failed = true;
    }
    assert(failed && context._compat_waits == 3 && context._exact_waits == 0);
    context._fail_wait = false;
    context._protocol = false;
    app.WaitForRender();
    assert(context._compat_waits == 4 && context._exact_waits == 0);
    context._protocol = true;
    app.NotifyRender();
    assert(context._legacy_notifications == 1);
    app.NotifyRenderFailure("worker-owned failure outcome");
    assert(app._exit_requested);

    app.SetMultiThreadRendering(true);
    context._events.clear();
    context._outstanding = true;
    context._resource_pending = true;
    app.SetMultiThreadRendering(false);
    assert((context._events == std::vector<std::string>{"drain", "prefix", "stop"}));
    assert(!app._is_multi_thread_rendering.load());
    for (int cycle = 0; cycle < 200; ++cycle)
    {
        app.SetMultiThreadRendering(true);
        assert(app._is_multi_thread_rendering.load());
        const auto before = context._events.size();
        app.SetMultiThreadRendering(true);
        assert(context._events.size() == before);
        app.SetMultiThreadRendering(false);
        assert(!app._is_multi_thread_rendering.load() && context._legacy_notifications == 1);
    }
    app.SetMultiThreadRendering(true);
    context._producing = true;
    context._outstanding = true;
    context._events.clear();
    app.RequestMultiThreadRendering(false);
    assert(app._pending_render_mode == 0 && app._is_multi_thread_rendering.load() && context._events.empty());
    app.WaitForPendingRenderFrame();
    assert(context._events.empty());
    app.SetMultiThreadRendering(false);
    assert((context._events == std::vector<std::string>{"stop"}) && !context._producing);
    context._events.clear();
    context._outstanding = true;
    app.WaitForPendingRenderFrame();
    assert((context._events == std::vector<std::string>{"drain", "prefix"}));
    for (const bool fail_drain : {true, false})
    {
        app.SetMultiThreadRendering(true);
        context._outstanding = true;
        context._resource_pending = true;
        context._fail_drain = fail_drain;
        context._fail_prefix = !fail_drain;
        context._events.clear();
        bool propagated = false;
        try
        {
            app.SetMultiThreadRendering(false);
        }
        catch (const std::runtime_error &error)
        {
            const std::string expected = fail_drain ? "injected facade drain failure" : "injected facade prefix failure";
            propagated = std::string(error.what()).find(expected) != std::string::npos;
        }
        const std::vector<std::string> expected = fail_drain ? std::vector<std::string>{"drain", "stop"} :
            std::vector<std::string>{"drain", "prefix", "stop"};
        assert(propagated && context._events == expected && !app._is_multi_thread_rendering.load());
        context._fail_drain = context._fail_prefix = false;
    }
    // Even an enable request must stop and retain the boundary error rather than washing it away through Start.
    context._outstanding = true;
    context._fail_drain = true;
    context._events.clear();
    bool enable_failed = false;
    try
    {
        app.SetMultiThreadRendering(true);
    }
    catch (const std::runtime_error &error)
    {
        enable_failed = std::string(error.what()).find("injected facade drain failure") != std::string::npos;
    }
    assert(enable_failed && !app._is_multi_thread_rendering.load() &&
           (context._events == std::vector<std::string>{"drain", "stop"}));
    context._fail_drain = false;
    std::cout << "PASS extracted Application facade: mixed-lifecycle delegation, finite drain/prefix/stop, unsealed defer/abort, "
                 "boundary-failure Stop/rethrow, 200 mode cycles\n";
}
'''
    (output / 'restart.cpp').write_text(program, encoding='utf-8')
    vcvars = FindVcvars(args.vcvars)
    if vcvars is not None:
        vcvars_line = f'call "{vcvars}" >nul\n'
    elif shutil.which('cl'):
        vcvars_line = ''
    else:
        raise FileNotFoundError('Could not locate vcvars64.bat or cl.exe; pass --vcvars')
    command = output / 'run.cmd'
    command.write_text('@echo off\n' + vcvars_line + 'cl /nologo /utf-8 /std:c++20 /EHsc restart.cpp /Fe:restart.exe\n' +
                       'exit /b %errorlevel%\n', encoding='utf-8')
    subprocess.run(['cmd.exe', '/c', str(command)], cwd=output, check=True)
    subprocess.run([str(output / 'restart.exe')], cwd=output, check=True, timeout=30)
    (output / 'result.json').write_text(json.dumps({'passed': True, 'scope': 'Extracted Application facade delegation only',
        'worker_cv_exact_outcomes': 'Validated separately by native GpuCommandWorkerSmoke; not modeled here'}, indent=2), encoding='utf-8')


if __name__ == '__main__':
    Main()