# M4 validation — accepted 2026-12-07

## Outcome / scope

**M4 PASS for the planned native authoring / shared Agent workflow. M5 is NOT_STARTED.**
Final build18 passes; private Editor lifecycle/control checks pass120; GUI/Agent parity passes12 comparisons; the complete hidden native-window
workflow exits0 and produces real GUI/Agent PNGs. Root reviewed final Light/Dark layouts and verified their preview pixels quantitatively.
Physical mouse input, artistic quality, performance and exhaustive per-control/theme-state certification are not claimed.

## Baseline / ownership

- Checkout: `C:/Users/BoomBac/.codex/worktrees/vfx-m4/AiluEngine`, branch `codex/vfx-m4`.
- Main HEAD at snapshot: `058eebf910375b46006eea4dd21e628df3580b13`. Current dirty/untracked files were byte-copied and hashed in `baseline.json`.
- Isolated checkpoint `c8fcde32` contains pre-existing work, not just M4. Review M4 relative to that checkpoint; preserve the frozen baseline.
- Evidence root: `F:/AiluEngine/TestArtifacts/VFX/M4-20261207/`; paths below are relative to this root unless stated otherwise.
- CMake binary/cache/output and private project/user/cache/resource paths are isolated. Local `CMakePresets.json` and original `FileAppender_log.txt`
  are environment/baseline-only and excluded from delivery. Dependencies are read-only existing junctions; third-party source was not changed.
- Two independently changed main files found during baseline recheck were preserved and not copied over the frozen worktree.
- All task-owned Editors exited normally. No user's Editor was closed, no global cursor/keyboard state was changed, and no push occurred.
- Final task patch and hashes: `review-final/vfx-m4-task.patch`, `review-final/vfx-m4-manifest.json`. Source changes remain uncommitted.

## Delivered behavior / architecture

- Registered native VfxAssetEditor, project VFX Create menu/icon, multi-emitter/module forms, typed material/texture pickers and renderer arrays.
- Canonical local drafts; Apply uses one shared VfxAuthoring command. Agent and GUI share schema, validation, stable identities, revisions and history.
  Stale dirty drafts reject without overwrite. Save/close/discard handle local drafts; Discard validates saved identity/body/resources and republishes
  a fresh snapshot. The generic mutable AssetEditor clone cannot overwrite shared VFX publication.
- Constant/random range, linear curve keys/plots/presets, HDR RGBA gradient keys and validated array copy/paste. Editor and runtime call the same
  evaluator. Plot dragging uses the native captured pressed state; movement remains a draft until Apply.
- Timeline seek/zoom/pan and emission/drain/loop display. Start/duration/burst drags invoke one draft callback on release; stable sorting preserves
  equal-time events/counts, the duration interval is half-open, and Escape/capture loss cancel without publication.
- Shared blank/fountain/fire/smoke/explosion templates are exposed by vfx.describe, with fresh emitter/renderer identities on each creation.
- M3 VfxPreview owns the separate runtime Scene and capture output. Business Update only requests work; simulation/resource allocation occurs at the
  actual frontend upload phase. GUI playback, seek, seed, speed, camera, isolate, ground/background and PNG use existing runtime/capture services.
- VfxComponent Inspector uses the existing shared property adapter/command and actual VfxSystem controls. Scene/entity/weak-lifetime guards reject
  obsolete controls. Custom editors close owner popups before controls are removed; speed round-trips f32 and skips unchanged submissions.
- VFX-local Ctrl+Z/Shift+Ctrl+Z uses shared history and retains content focus after Enter. Physical modifier-key routing is not separately certified.

## Final evidence

| Gate | Evidence | Result |
| --- | --- | --- |
| Debug Engine/Editor/Player + three VFX smoke targets | `build-18-result.json`, `build-18.log` | PASS, exit0 |
| Codec / CPU simulation | `cpu-01/results.json` | Both exit0; later changes only add editor/test behavior |
| Authoring / shared templates | `cpu-02/results.json` | PASS, exit0 |
| Real registered editor business/lifecycle | `runtime-01/ui-09/report.json` | PASS120 |
| Curve/HDR widgets | Same report + `Test/VfxAssetEditorControlsSmoke.h` | Real plot/input/toolbar public events: draft-only drag, release stop, Cancel, separate Apply/Undo/Redo; subsequent disk reload/reopen preserves values |
| Timeline | Same report + `Test/VfxEditorTimelineSmoke.h` | Seven groups: one release callback, no per-move publication, sort/ties/counts, endpoint clamp, Escape/capture loss, seek and timing edges |
| Component Inspector | Same report + `Test/VfxComponentEditorSmoke.h` | Six groups: unchanged1.23456f exact/no history, Enter focus, actual edit one Undo/Redo, removed component/entity and destroyed editor callbacks, live picker popup teardown |
| GUI/Agent simulation parity | `gui-agent-parity-01/result.json`, `comparisons.json` | PASS12; exact tick/time, per-emitter counts and particle bounds/velocity/size/HDR color/age/lifetime observations |
| Hidden native-window authoring | `native-09/result.json` | PASS_SYNTHETIC_POSTMESSAGE_ROUTING_ONLY, client exit0 |
| Final images | `final-pixel-review.json` | Light/Dark preview max RGBA delta0;683 colored preview pixels each; real GUI capture has206 colored pixels |
| Same-tick repaint | `native-09/result.json` paused_repaint | Four identical visible frames in each theme, unchanged simulation and revision tokens |
| Normal shutdown | `final-process-cleanup.json`, `runtime-01/logs/ui-09.launch.json` | Own PID34156 exit0; private asset/Scene saved |

GUI/Agent parity uses seeds7 and18446744073709551615, speeds1/2, seeks .5/.1/.8, pause, step and restart. Tick sequences29/6/47/47/48/0 agree exactly;
preview controls do not author the asset. The private Inspector fixture intentionally adds/removes its own leaf and advances Scene revisions normally;
preview isolation assertions begin after that cleanup, with no version rollback or active-Scene switch.

The lifecycle harness also covers Create/non-overwrite/project-path guards, emitter/renderer operations with Undo/Redo, clean GUI refresh after Agent
publication, stale-draft conflict without content/token/history mutation, illegal ranges/resource rejection, saved-document Discard, and real Save /
Close / disk Reload / Reopen. The Debug-only test.vfx_editor method is registered only for the explicitly requested private HOLD fixture; its direct
widget callbacks are labeled native_input=false and are kept separate from Win32 evidence.

## Hidden native input / final image review

The client attaches to a selected private PID/executable/project and never launches/closes it. It posts window/keyboard messages. To match current
UILayer GetCursorPos button routing, it temporarily repositions only the hidden owner HWND beneath the sampled stationary cursor and restores the
exact original position. Each action checks ownership, hidden state and unchanged foreground; user cursor motion aborts safely. It never calls
SendInput, SetCursorPos, foreground activation or ShowWindow. This is synthetic native routing, not physical mouse acceptance.

Native09 completed template composition, Apply, Undo/Redo, rename, duplicate/reorder/delete, Save, seek/pause and GUI Capture. Final theme windows:

- `native-09/captures/light-authored/session_6/window_0000.png`
- `native-09/captures/dark-authored/session_7/window_0000.png`
- GUI PNG: `runtime-01/project/.ailu/VfxEditorCaptures/10fcabd5-935f-4529-baef-b919792701cd/session_8/preview_0000.png`

Root inspected layout/control presentation and real preview output, then checked original RGBA values. Theme preview ROI is identical; transport,
image content, synthetic input and physical input remain distinct validation levels. This does not certify every hover/focus/disabled transition.

## Failures, fixes and correction audit

All intermediate logs/runs are preserved; they do not become passing evidence:

- Early GUI preview creation outside the submission upload phase caused next-frame-prelude errors. Allocation/advance now runs in native frontend
  update; model-only business Update keeps it queued. Hidden fixture uses the actual graphical Editor lifecycle, not batch mode without DockManager.
- Preview output is aspect-preserving and bounded to the M3 max512. Module/emitter ScrollView fill sizing was corrected after real layout captures.
- Old removal smoke assumed ordinary unregister could bypass current dirty/pin policy; the test explicitly requests force removal for that fixture.
- Inspector audit fixed popup/control destruction order, speed rounding/no-op commands, and local shared-history shortcut ownership.
- Native05/06 exposed a real Capture self-cancellation: auto-height pending text resized the producer. Fixed status/message geometry prevents that
  resize; cancellation is explicit. `capture-regression-01/result.json` and final Native09 prove the repair.
- Native07/08 safely aborted on user cursor movement and retained RPC fallback as PARTIAL. Native09 is the final complete native-routing run.
- Build14 exposed a non-const existing widget accessor in the HOLD observer; corrected in build15. Final build18 is the compilation gate.

**Earlier blank/alternating-frame claims were an assistant visual misreading and are retracted.** Original file analysis in
`visual-misreading-correction.json` proves gui-diagnostic-06's four PNGs are byte-identical (SHA prefix940c5e04eafeba6d), gui-diagnostic-07's four PNGs
are byte-identical (prefix2a0753ab85891975), each has359 colored pixels, and native03/native08 Light/Dark ROI max RGBA delta is0. No Renderer fix was
made for this false allegation. Temporary raw-camera/persistent-instance paths were removed. A Debug-only no-redraw/node probe also demonstrated
four unchanged visible RT/window pairs in build17 (`current-rt-01`); that unnecessary extension was removed from final source, with its source saved
as `diagnostic-probe-build17.cpp` for audit. The bounded read-only particle observer remains solely for GUI/Agent parity in the HOLD test fixture.

## Acceptance mapping / boundaries

All six M4 milestone criteria are met by the evidence above: GUI creation/save/reopen; bidirectional Agent editing/conflict; curve/color/structure
single-command Undo and persistence; same-runtime time/seed control; diagnostics and independent Scene behavior; documented field/operation parity.
See [m4-parity-matrix.md](m4-parity-matrix.md) and [m4-agent-template-example.md](m4-agent-template-example.md).

Unavailable as planned: Hermite, random-between-curves, GPU simulation, Mesh/Trail, motion vectors. No second MCP server/simulator or GUI-only asset
fields were added. Artistic/performance/platform work and exhaustive physical/native theme-state coverage are not implied by this functional gate.

## Coordination / resume

Four CPU/GPU windows were coordinated with the co-located render-submission chat. Each ready receipt followed normal own-process exit; no new
heavy work ran during the requested windows. Window04 was explicitly returned before build18 and final acceptance.

M4 is accepted; do not reopen disproved visual allegations or rerun unaffected checks. Read README/progress and the next milestone only when
continuing M5. No M5 implementation, remote push or broad integration is part of this delivery. Local task changes remain reviewable in the worktree.
