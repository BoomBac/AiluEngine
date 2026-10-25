# M3 Player shutdown investigation — 2026-10-24

> Latest result: the production WM_CLOSE fix is implemented. PIX-on cold/warm close, repeated close requests and
> PIX-off close all exit 0. Main HWND destruction is deferred until graphics teardown. See the final checkpoint;
> diagnosis-only and temporary-revert statements below describe historical experiments.

## Scope and result

Diagnosis only; no production code or original package configuration changed. Chinese rendering remains deferred.
The warm Player shutdown stall reproduces with current Engine binaries. Controlled tests narrow it to the PIX-enabled
path: disabling only `_enable_pix` permits normal exit; re-enabling it reproduces the same wait. This identifies a
trigger, not the internal cause of the PIX/queue interaction. M3 remains BLOCKED pending a production decision and retest.

## Reproduction and controls

- Original package: `Temp/m3-runtime-acceptance/播放器_日本_😀/`.
- Independent package/data copy: `Temp/m3-player-shutdown-diagnosis/播放器_日本_😀/`.
- Current Engine DLL and Player executable; hashes: `current-binary-hashes.json` in the evidence directory.
- Matching symbols from `F:/AiluEngine/artifacts/out/engine/lib/x64/Debug` and Player output directory.
  The old package's copied PDB does not match its DLL; its new variable readings were discarded.
- Same Unicode paths, legacy startup scene, resolution, D3D12 debug layer and multithread rendering settings.
- Close driver filters executable path and `AiluEngineClass`, sends one WM_CLOSE, retains a native process handle
  and records GetExitCodeProcess. Code 259 means still running, not a successful exit.
- Repeat controls wait for SceneTickAndCamera, then run another 15 seconds before closing. Startup-ready detection
  is separate from exit acceptance. No image/visual acceptance is claimed.

| Case | PIX | Result | Evidence under Temp/m3-player-shutdown-diagnosis |
| --- | --- | --- | --- |
| Initial cold current-binary run | on | Shutdown destruction logs complete; exit code unavailable | current-close.log, close-result.json |
| Warm original close | on | Still running after 20 s; GPU fence wait | warm-close-result.json, warm-shutdown-stack.txt |
| First off control | off | Exit 0 | pix-off-close-result.json, pix-off-close.log |
| Off repeat, 15 s after ready | off | Exit 0 | pix-off-repeat-result.json, pix-off-repeat.log |
| On repeat, 15 s after ready | on | Still running after 20 s; same GPU fence wait | pix-on-repeat-result.json, pix-on-repeat-stack.txt |

Both controlled repeats load in about 21–22 seconds. The first independent cold run takes 628.95 seconds to finish
initialization. Sampled stacks show NVIDIA RTPSOBuilder::Build and ComputeShader::GenerateInternalPSO compilation;
this is not the shutdown failure. Evidence: current-compile-stack.txt, current-compile-stack2.txt, compute-kernel.txt.

## Source and stack findings

`D3DContext::D3DContext` loads the installed PIX GPU Capturer when `_enable_pix` is true. The same flag also controls
PIX markers and capture-related calls, so the experiment does not isolate the capturer DLL from those other calls.
The reproduced process loads WinPixGpuCapturer; original stacks identify installation version 2603.25.

The normal close reaches `PlayerApp::Finalize -> D3DContext::WaitForGpu -> WaitForSingleObjectEx(INFINITE)`.
The render worker has already stopped; pipeline deletion has not begun. Queue Signal and SetEventOnCompletion both
return S_OK. In the final reproduction, CPU target fence is 0x147e, last cached GPU completion is 0x1477, and frame
count is 0x9ea. The cached completion is not a fresh GPU query; it cannot prove that the hardware queue remains behind.
A debugger-injected getter did not return a usable reading and is excluded from conclusions.

The current window procedure handles WM_DESTROY after the default WM_CLOSE destroys the HWND. This ordering remains
a candidate interaction, but is not established as the root cause. A direct application-state exit experiment reaches
a separate CPU wait: `PlayerApp::Finalize -> SetMultiThreadRendering(false) -> Application::WaitForRender`.
`GpuCommandWorker::RunAsync` can leave its loop on Exit before delivering the pending frame completion notification;
WaitForRender only accepts `_render_finished`. This direct-state experiment therefore does not rule the HWND issue in
or out. Evidence: internal-exit-result.json and internal-exit-stack.txt. No CPU synchronization fix was applied.

## Follow-up

1. Decide the intended PIX policy for packaged Player. PIX-off is a verified workaround for this fixture, not a fix
   for PIX-enabled shutdown. Do not treat disabling a diagnostic feature as proof of the enabled path's correctness.
2. Isolate capturer loading from marker calls, then check whether shutdown needs message servicing or explicit PIX
   lifecycle handling. Do not skip GPU completion or add a timeout that releases in-use resources.
3. Address the independent direct-exit completion notification before claiming RequestExit shutdown coverage.
4. Retest cold/warm normal close and application-requested exit with the intended production configuration.

## Preservation and validation boundary

All task-owned Player processes ended; no unrelated process stopped. Original package configuration and project/data
files were preserved. Player user data restored: 1887 original files, zero changed original files, 978 newly created
cache files removed individually, zero hash mismatches. Evidence: userdata-before.json and userdata-restored.json.
No production source/build configuration changed, so no new build was needed. This checkpoint is runtime diagnosis,
not a new build, rendering acceptance or completed M3 gate.

## PIX cause isolation — 2026-10-24 follow-up

Evidence directory: `Temp/m3-pix-cause/`. Tests use the same package, scene, debug layer and multi-threaded rendering;
valid close tests require SceneTickAndCamera followed by another 15 seconds of execution.

| Controlled change | Result | Evidence |
| --- | --- | --- |
| Capturer loaded, then disable PIX flag at D3DContext::Init before GPU initialization | Same GPU fence stall | capturer-only-repeat-debugger.txt, capturer-only-repeat-result.json, capturer-only-stacks.txt |
| Keep PIX flag/markers, bypass only PIXLoadLatestWinPixGpuCapturerLibrary in debugger | Exit 0 | markers-only-debugger.txt, markers-only-result.json |
| Full PIX, temporary WM_CLOSE handler requests exit without destroying main HWND | Exit 0 twice | deferred-window-result.json, deferred-window-repeat-result.json |
| Restore original window source exactly, rebuild and repeat full PIX | Same GPU fence stall | restored-order-result.json, restored-order-stack.txt |

The capturer-only test disables markers and PIXSetTargetWindow/HUD calls before their first use. Its module listing
confirms WinPixGpuCapturer 2603.25 remains loaded. Thus marker imbalance and explicit HUD setup are not required for
this reproduction. At the stalled wait, a getter executed on the debugger's dedicated thread returns completion
0x1457; target is 0x145c. This is a fresh API-visible value (live-gpu-fence.txt, live-fence-state.txt), unlike the earlier
cached reading. The application-visible queue completion remains below target; this is not merely a missed event.

The application-level cause is main-window destruction before GPU/swapchain shutdown finishes:

1. WinWindow::WindowProcImpl has no WM_CLOSE handler; DefWindowProc performs destruction immediately.
2. WM_DESTROY clears `_hwnd` and dispatches WindowCloseEvent. Application::OnWindowClose then requests exit.
3. PlayerApp::Finalize stops the render worker and calls WaitForGpu while the swapchain/context still exists, but
   the native window is already gone. With the PIX capturer loaded, this order reproducibly stalls completion.
4. The temporary handler dispatches the same close event from WM_CLOSE and returns 0, preserving the main HWND until
   WinWindow::Shutdown. Both tests complete the existing GPU waits and exit 0. Restoring the old order restores failure.

These tests establish the lifecycle interaction and a validated repair direction. They do not reveal which private
instruction inside PIX/driver stops progress; no PIX private symbols are available. Thread dumps did not establish a
SendMessage cycle, so message-pump starvation is not asserted as the mechanism. Microsoft's
[DXGI multithreading guidance](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/dxgi-best-practices#multithreading-and-dxgi)
describes message-related deadlocks as a general concern, not proof of that specific mechanism here.

Repair direction: consume the main-window WM_CLOSE as a close request; stop/drain rendering, complete GPU work and
release graphics/swapchain state before destroying the HWND through its existing owner. Keep actual WM_DESTROY as
the destruction notification/fallback, and check notification idempotence, secondary windows and initialization failure.
The separate direct RequestExit completion-notification issue remains outside this validated WM_CLOSE experiment.

Excluded experiments: the first capturer-only run queued close before startup-ready and is not a runtime verdict;
live-window debugger notification injection exits with 0xC0000005 and is not treated as a valid lifecycle comparison.
The native temporary WM_CLOSE implementation replaced that invalid comparison.

Temporary source snapshot: WinWindow.cpp.before / WinWindow.cpp.experiment. The production source is byte-identical
to the before snapshot (source-restored.json). Rebuilding restored code explicitly recompiles WinWindow.cpp and exits 0
(restored-debug-build-final.log). Diagnostic package DLL is also back on the restored implementation.
All task-owned processes ended. User cache restored: 1887 original files, zero changed originals, zero hash mismatches,
564 new cache files removed individually (userdata-restored.json). Original package and unrelated dirty work preserved.
No production repair is retained; M3 remains BLOCKED until the intended repair and runtime acceptance are completed.

## Production fix and runtime acceptance — 2026-10-24

WinWindow::WindowProcImpl now handles the application main window's WM_CLOSE by dispatching WindowCloseEvent and
returning 0. The HWND remains alive through Player's render-worker stop, GPU wait, pipeline deletion and runtime
graphics/swapchain release. The existing WinWindow::Shutdown performs actual destruction afterward.
Application::OnWindowClose disables event handling on the first request; subsequent WM_CLOSE/WM_DESTROY notifications
cannot re-enter application teardown. Secondary windows and windows without an Application owner retain default close
behavior. No new global state or special PIX bypass was added; all existing GPU waits remain in place.

`cmake --build --preset build-debug` exits 0 (`Temp/m3-pix-close-fix-build.log`). Runtime evidence is under
`Temp/m3-pix-close-fix/`, using the production DLL identified by binary.json and the existing isolated Unicode package.
Each valid case observes a newly created process log, waits for SceneTickAndCamera, then runs another 15 seconds.
The driver filters the process executable and main-window class and retains a native handle for the exit code.

| Case | Close requests | Result | Evidence |
| --- | --- | --- | --- |
| PIX on, rebuilt cold shader cache | 1 | Exit 0 | pix-on-cold-verified-result.json, pix-on-cold-verified.log |
| PIX on, warm startup | 1 | Exit 0 | pix-on-warm-result.json, pix-on-warm.log |
| PIX on, repeated close | 2 | Exit 0 | pix-on-double-close-result.json, pix-on-double-close.log |
| PIX off, warm baseline | 1 | Exit 0 | pix-off-result.json, pix-off.log |

All four logs contain render-worker stop and D3DContext destruction. The cold case reaches startup-ready in 153.89 s;
the warm cases take about 21.2 s. The initial pix-on-cold case used a stale startup log and is excluded from acceptance;
the driver was corrected to move the prior log before launching and the cold case was rerun above.
These are startup/shutdown checks, not visual rendering or actual PIX capture-file acceptance.

No task-owned Player remains. User cache restoration verifies all 1887 original file hashes, with zero changed original
files and 564 new cache files removed; diagnostic package config is restored (userdata-restored.json).
The independent direct RequestExit completion-notification issue is not changed by this WM_CLOSE fix.
The Player window-close blocker is resolved for this fixture. Overall M3 still requires final AST review and outstanding
interactive asset acceptance; this checkpoint does not mark the whole milestone PASSED.
