# Native Dock gesture repair and live acceptance

## Purpose
Fix external-window content/split drags starting whole-node docking and verify real native input against Debug Editor.

## Scope / Non-goals
Native floating windows: content split controls, Dock splits, native move/resize, panel detach, center/edge docking,
Tab extraction, cancellation, re-docking and native close. Preserve existing user layout, config and unrelated dirty changes.
No broad UI/input refactor. Native title whitespace moves the OS window; panel title/grip/Tab starts docking.

## Architecture constraints
DockManager owns Dock gestures and tree transfers. WinWindow owns OS move/resize. Content controls own their drags.
Do not infer Dock intent from arbitrary client MouseMoved events. Observe state without mutation for acceptance assertions.

## Relevant files
Editor/Src/Dock/DockManager.cpp, Editor/Inc/Dock/DockManager.h, Editor/Src/Automation/AutomationService.cpp,
Test/EditorNativeDockAcceptance.py, Test/RunEditorNativeDockAcceptance.ps1, Test/DockRegression.py.

## Current milestone
Complete: M1 implementation, M2 live native input matrix, M3 lifecycle/restart coverage.

## Progress
- Removed generic client MouseMoved -> BeginFloatNode fallback; content/column/split drags keep their own ownership.
- Added read-only Debug host handles, node topology/rects/ratios and content SplitView observations.
- Fixed source-node retention/focus refresh after center merge, external Tab title host binding, native shutdown reentry,
  and frame-safe empty host reclamation/close.
- Fixed backbuffer discovery retirement and old destructor/address reuse protection.
- Fixed render worker stop-wake executing a phantom frame and stale restart completion flags causing concurrent Sync.
- Completed Debug build, host-body regressions, backbuffer mapping regression and 200 real-thread restart cycles.
- Completed full native-input matrix (29 cases), single-render-thread matrix (17 cases), saved native layout restart (1 case).

## Decision Log
- Use existing explicit Dock title/Tab handlers for docking; native title whitespace remains OS movement.
- Test artifacts: F:/AiluEngine/TestArtifacts/DockNativeAcceptance_<run>/.

## Surprises & Discoveries
- WM_ENTERSIZEMOVE covers resize and move, so it alone cannot establish a docking gesture.
- Real native input exposed stale source focus after center merge (live13/native_stack.log).
- Immediate source host retirement left a discoverable backbuffer until deferred destruction, recording invalid clears.
- Pausing/restarting the render worker exposed a stop-wake phantom frame and stale completion flags. Concurrent
  GpuResourceRegistry::Sync triggered !was_syncing and then duplicate resource destruction (live20/live21 logs).
- A debugger must not treat intentional assertion breakpoints as successful runtime progress; final runs use no debugger
  and explicitly fail on ASSERT FAILED. Failed exploratory runs are retained and do not count as acceptance.
- Output widths below 480 collapse the detail SplitView; the real controls test ensures its visible two-child state.
- Foreground game activation required asynchronous minimization; runner restores blocker/foreground state in finally.
- Doc/exec-plans/TEMPLATE.md is absent; required sections reproduced here.

## Validation
All evidence under F:/AiluEngine/TestArtifacts/DockNativeGesture_20261030/.

| Check | Result | Evidence |
| --- | --- | --- |
| Debug compilation/link | PASS | cmake --build --preset build-debug |
| Production Dock method host regressions | PASS | host_pretransfer/ |
| Backbuffer undiscovery/deferred destructor/address reuse | PASS | backbuffer_registry_01/ |
| 200 real-thread stop/start cycles with production methods | PASS | restart_02/ |
| Full real Win32 input / Debug Editor | 29 PASS | live24/result.json, rpc.json, PNGs, engine.log |
| Single-render-thread native docking | 17 PASS | single26/result.json and target-host screenshots |
| Saved native layout restart/exit | 1 PASS | restore25/result.json, fixture.json, restored.png |
| Runtime assertions, process exit, protected file restoration | 0 assertions, exit 0, all hashes restored | all three result.json files |
| Binary hashes | recorded | final-summary.json |

Full input cases cover content SplitView, table-column resize (pixel translation oracle), Dock split ratio, native title
movement, exact dimensions for all eight native resize directions, source-title cancellation, external center Tab merge,
Tab extraction, all four external edge docks and re-detach, external-to-main docking, main-to-native and native WM_CLOSE.
The tests drive actual mouse input; read-only RPC observes topology/ratio/host changes and never performs docking.
Targeted PNGs were inspected; screenshot completion is separate from state assertions. Scope is the tested Dark UI on
this desktop/DPI and the replayable empty-scene fixture, not arbitrary project rendering or every OS/DPI configuration.

## Outcomes
Complete. User layout/config/scene/material files were restored against exact pre-run bytes. Temporary diagnostics removed.
No user processes were terminated. Only isolated test processes were closed; crashed test processes were bounded/stopped.

## Re-run

```powershell
python Test/EditorNativeDockAcceptance.py --editor F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe `
  --project C:/Users/BoomBac/OneDrive/AiluTestProj/empty.ailuproject `
  --output F:/AiluEngine/TestArtifacts/DockNativeAcceptance_NEW
```

Use a fresh output directory. Requires an interactive desktop and may temporarily minimize foreground blockers,
restoring them afterward. --quick-center runs the docking matrix without repeated controls/resize cases;
--render-mode single selects and restores single-thread rendering configuration; --restore-fixture accepts a saved layout.
