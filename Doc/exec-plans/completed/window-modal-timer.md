# Native window move/size timer frames

## Purpose

Keep the Editor rendering while a native title or border drag holds the Win32 modal move/size loop.

## Scope / Non-goals

Main and floating native windows, existing single-thread and multi-thread rendering modes.
Do not enable or redesign SEPARATE_LOGIC_THREAD, change UI design, or replace native window dragging.

## Architecture constraints

Window emits WindowModalTickEvent; Application owns frame execution on the main thread.
Use existing LogicLoop and render synchronization without pumping native messages from the timer.
Frame and modal callback guards reject reentry. Exit, pause, batch and separate-logic-thread paths skip modal ticks.
Keep simulation time advancing during move/size. Preserve unrelated dirty work and test configuration.

## Relevant files

- Engine/Inc/Framework/Events/Event.h and WindowEvent.h
- Engine/Inc/Platform/WinWindow.h and Engine/Src/Platform/WinWindow.cpp
- Engine/Inc/Framework/Common/Application.h and Engine/Src/Framework/Common/Application.cpp
- Editor/Src/Dock/DockManager.cpp
- Test/EditorNativeDockAcceptance.py (--modal-loop-only)
- Doc/architecture/runtime-lifecycle.md

## Current milestone

Completed 2026-10-31: implementation, Debug build and native input regression.

## Progress

- [x] Per-window 16 ms timer inside native move/size; cancel on exit and destruction.
- [x] Shared frame execution with reentry and application lifecycle guards.
- [x] Consume modal tick before main-window and floating-host layer dispatch.
- [x] Validate WM_PAINT region to prevent timer starvation.
- [x] Debug build and real desktop move/resize regression in both rendering modes.
- [x] Review diffs, restore files, and document architecture.

## Decision Log

Use the existing platform event route rather than adding platform-to-Editor dependencies.
Keep the old logic-thread branch disabled. Use a window-local timer ID; different HWNDs may share that ID.

## Surprises & Discoveries

Initial timer variants timed out during real dragging. Limited message tracing exposed repeated WM_PAINT.
The existing WM_PAINT handler returned zero without validating the update region. Adding BeginPaint/EndPaint
allowed lower-priority WM_TIMER delivery. Callback timers and alternate IDs alone did not fix this.
All temporary probes were removed. Failed runs remain under the evidence root.
The repository path Doc/exec-plans/TEMPLATE.md was unavailable; this record uses the required section structure.

## Validation

- Build: cmake --build --preset build-debug passed after final C++ edits.
- Static: git diff --check passed; Python syntax compilation passed.
- Native input: Test/EditorNativeDockAcceptance.py --modal-loop-only, AiluTestProj/empty.ailuproject.
- single07: PASS, render_mode=single, clean exit=0, all backed-up files restored byte-for-byte.
- multi01: PASS, render_mode=multi, clean exit=0, all backed-up files restored byte-for-byte.
- Each run: two main-title moves, main-border resize, real panel detach, floating-title move,
  floating-border resize, floating close, and continued responsiveness after releasing the mouse.
- Native GUI_INMOVESIZE and target HWND checked while held. Three render-frame samples advanced in each drag.
- Example single main move: 164 -> 177 -> 191; floating resize: 1506 -> 1520 -> 1533.
- Example multi main move: 171 -> 185 -> 198; floating resize: 1677 -> 1691 -> 1704.
- Main move and floating resize screenshots inspected: native Editor content presents normally.
- Evidence: F:/AiluEngine/TestArtifacts/WindowModalTimer_20261031/{single07,multi01}/result.json,
  rpc.json, engine.log and PNGs. Earlier single01..single06 retain failed diagnostic runs.
- No RenderGraph capture/image continuity analysis, cross-monitor DPI acceptance, menu-modal support,
  paused/minimized interactive acceptance, or gameplay animation acceptance claimed.

## Outcomes

Native move/size keeps rendering through a guarded main-thread timer path in both tested rendering modes.
No configuration, layout, scene or test project changes were retained from validation.
