# Dock lifecycle and interaction fixes

## Purpose

Resolve the six Dock findings from the 2026-10-28 source audit without replacing the existing Dock tree.

## Scope / Non-goals

- Fix close-time node lifetime, invalid Tab/leaf drops, short-drag release, native child-window close,
  and activation of ordinary floating docks.
- Preserve saved layout format and existing unrelated worktree changes.
- No rendering feature changes, layout migration, or Dock redesign.

## Architecture constraints

- DockManager owns floating native windows and root-node references; UIManager owns registered Widgets.
- Keep a strong node reference while removing its tree ownership.
- Native WM_CLOSE may be handled by the owner to defer HWND destruction.
- Close requests are deduplicated and drained in Dock Update, outside the native callback.
- Drain the existing render thread and wait for GPU completion before unregistering a window's swapchain
  and destroying its HWND; restore the previous rendering mode afterward.

## Relevant files

- `Editor/Inc/Dock/DockManager.h`
- `Editor/Src/Dock/DockManager.cpp`
- `Engine/Src/Platform/WinWindow.cpp`
- `Test/DockRegression.py`

## Current milestone

Implementation and source-body regressions complete. Real Editor interaction/GPU teardown acceptance is deferred.

## Progress

- [x] Hold a node reference through RemoveDock and clear/recompute transient interaction/focus state.
- [x] Cancel invalid docking drops before extracting the active Tab; retain the original layout.
- [x] Clear all preview state on completion, cancellation, focus loss, and release below the drag threshold.
- [x] Search all tracked floating-node trees when activating a dock; ignore invalid nodes.
- [x] Defer owned child-window closes, release contained UI/tree state, and synchronize GPU/window teardown.
- [x] Run narrow regressions, Debug build, negative control, and diff whitespace review.
- [ ] Real Editor mouse/Alt-F4/repeated-close checks with DX12 and multithread rendering enabled.

## Decision Log

- Invalid drops outside another node's docking hints cancel the operation and preserve the source tree.
  Existing valid hints and the explicit self-drop detach behavior remain available.
- Reuse Application::SetMultiThreadRendering(false) to drain pending CPU rendering before GPU wait;
  waiting only on the GPU fence would not drain queued CPU work.
- Use production function bodies with host doubles for focused control-flow/lifetime regression coverage.
  These checks do not establish real Win32 delivery, actual layout geometry, or GPU teardown correctness.

## Surprises & Discoveries

- No Dock-specific target was found in Test/CMakeLists.txt.
- The documented ExecPlan template was absent; this record uses the required sections directly.
- The VS environment emits a missing vswhere.exe diagnostic, but the compiler and linker execute successfully.

## Validation

Artifacts: `F:/AiluEngine/TestArtifacts/dock-system-fixes-20261028/`.

- `python Test/DockRegression.py --output <artifact-directory>/regression`: PASS, ten host-double cases.
- Coverage: sole-owned floating leaf removal, split-owned leaf removal, floating activation, invalid leaf/Tab
  drops, valid leaf/Tab hints, below-threshold release, child-tree/focus cleanup, deferred/deduplicated native
  close, and default behavior for an unhandled close.
- Negative control: removing the node guard in the isolated generated fixture produces exit 42 as expected.
- `cmake --build --preset build-debug`: PASS, including Engine and Editor compile/link.
- `git diff --check` for touched production files: PASS.
- Native Editor input, actual DX12 teardown, captures and visual acceptance: NOT RUN.

## Outcomes

All six source findings have fixes and focused regression coverage. Layout data was not edited by this task.
The runtime acceptance items above remain explicitly deferred; build success is not visual/GPU acceptance.
