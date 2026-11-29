# Graphics Analyzer full-frame capture

## Purpose / Scope

Make the main Capture action retain the frame's declared texture access boundaries without staging resources first. Retained images support hover/click pixel inspection immediately; Live image clicks request a frozen selected image directly.
User clarification: only one frame's Pass boundaries are needed; no multi-frame history or per-command snapshots. Outputs retain pass-boundary images; unchanged input consumers share that state, with an initial snapshot for imported input contents.

## Non-goals

GPU replay, buffer contents, unsupported texture-format conversion, scene mutation and changes to unrelated parallel work are excluded. Full frame means all declared, observable texture Before/After boundaries and subresources, subject to visible safety budgets and explicit unsupported results.

## Architecture Constraints

Keep Engine capture ownership, immutable qualified identities, native fence retirement and main-thread preview uploads. Never resolve an old transient handle into a future frame. Preserve existing metadata/staged modes and JSON v1. Debugger-internal passes are excluded from automatic image enumeration.

## Baseline

2026-11-29: master at edab2647, substantial accepted but uncommitted Graphics Analyzer changes plus parallel Player/build-pipeline edits. Original M0–M4 plan and subsequent format/volume fixes are completed. Current FullOutputHistory captures only staged selections (16 accesses / 64 images); new windows default to metadata; Live pixel reads require a separate Capture for pick button.

## Target Outcome

Default Full frame capture, explicit metadata/staged alternatives, selectable bounded full-frame memory budget, visible pending/partial results, immediate retained-image picking and direct Live image click capture. Capture and browse do not require Add selected access or a pixel-capture button.

## Relevant Files

FrameCaptureTypes/Session, CapturedTextureCapture; GraphicsAnalyzerWindow; RenderGraphTexturePanel; independent full-frame GPU/native tests; render-graph and editor-runtime-boundary architecture documents.

## Milestones / Current Milestone

M1 — ACCEPTED on2026-11-29: single-frame Pass snapshots, unchanged input sharing, default2GiB/optional4GiB and direct pixel picking.
One bounded delivery milestone; no subsequent milestone is opened.

## Progress

- [x] Verify actual completed baseline, owning sources, UI and render validation contracts.
- [x] Add automatic full-frame Engine capture with complete mip/layer coverage and bounded rejection.
- [x] Default UI to full frame; remove separate pick button and support direct Live click capture.
- [x] Validate CPU/source checks, consolidated Debug builds, GPU values/boundaries and native Light/Dark interaction.
- [x] Review diff, preserve parallel changes, update architecture and outcomes.

## Decision Log

- Append a distinct FullFrame mode; retain old enum values and staged semantics.
- Full-frame capture is explicit user work and has independent bounded slot/memory limits. Failures remain visible rather than silently claiming a complete frame.
- Existing captured hover/lock operates on retained immutable values. Live clicks may request the next frame and switch to that actual frame; hover alone does not freeze Live.
- Real-scene default1GiB capture retained only88/445 slots and lost ToneMappedColor. Preserve that failed native observation; full-frame defaults to2GiB with an explicit4GiB option, and shares identical read-only boundary pixels safely instead of duplicating copies.

## Surprises & Discoveries

The previous FullOutputHistory name describes selected ranges, not automatic coverage. Aggregate GPU preview admission must not make all retained CPU images consume a simultaneously resident GPU cache.
Actual scene validation exposed default-budget starvation despite a896x512 color output: repeated read boundaries and large resources consumed admission before late passes. The first Engine/GPU PASS below predates read-only alias optimization; repeat the relevant checks after it, and do not shrink the fixture to hide this failure.

## Validation

Evidence: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261129-full-frame-01. Full main build-debug PASS exit0; focused Editor/RhiValidation/four CPU targets PASS exit0.
CPU PASS: Analyzer model168, immutable image2059, layout75, canvas4495. Private Editor build-debug PASS exit0; final product/codegen parity9/9.
GRAPHICS-FULL-FRAME native02 PASS: 2777 checks, three recording modes, three executions/capture, 75 results/capture, 232 ready images and 6348 texels/voxels.
Includes full declared mip/layer ranges, 4 whole 3D mips, later overwrite/history immutability, metadata zero-work, independent budgets, image-count guard,
unsupported/discarded results, legacy staged compatibility and debugger-internal exclusion. D3D Debug Layer errors0; GBV not run.
Original CAPTURED-TEXTURE regression PASS:344 checks/43 images/1352 texels, real transient reuse and cancellation/fence retirement, D3D errors0.
Native ui-all-01 stopped before input because an external full-screen app obscured the private Editor; owned-only temporary topmost/normal title click acquired focus without changing external windows.
ui-all-02 was paused while checking desktop availability; it preserves the actual1GiB capacity failure. User then authorized showing the private Editor.
That host exited normally and released the lease;10/10 unrelated shared hashes match. Its task-owned dock-layout update is preserved, not restored over shared user changes.
Alias/final-budget implementation required repeated Debug/CPU/GPU and new ui-all validation; the earlier PASS counts above remain historical, with final results below.
First native launch did not enter validation because runner split its quoted output argument; exit3 and original host/arguments are retained.
Build only build-debug. Reuse task-owned private host paths after preserving baseline and sync hashes; shared GPU/Desktop lease required. Distinguish build, transport, numerical and actual visual/native input gates.

### Final acceptance

- Main complete build-debug03 and RhiValidation/CapturedTextureImageSmoke/AnalyzerModel targets04 PASS exit0. Private Editor build-debug02 PASS exit0.
- Final CPU: immutable conversion/alias ownership2080 and Analyzer model168 PASS. Unchanged layout75/canvas4495 were also checked earlier in this run.
- Final GRAPHICS-FULL-FRAME native03 PASS:2872 checks,250 ready images,6852 texels/voxels. Actual sorted pass ordering, internal-write invalidation,
  independent identities/shared input pixels and reduced readback/CPU bytes passed without weakening the original numerical oracle. D3D errors0.
- Final original CAPTURED-TEXTURE regression02 PASS:344 checks/43 images/1352 texels, including cancellation and fence retention; D3D errors0.
- ui-all-04 PASS exit0 after retaining the ui-all-03 driver-only duplicate-screenshot-name failure. No product change was needed after final builds.
  Default2GiB Capture2/Frame14716 retained445 results:432 ready/0 pending/13 unavailable. No staging actions; color and exact uint resources were browsed,
  navigated and picked without requesting another capture. Missing/capability-limited results remain explicit, not silently counted as retained pixels.
- Native Light/Dark retained the same six affected control rectangles and locked value/identity. Primary inspected both presented theme PNGs and the
  real color, shadow-array and Live-click captures at1491x902, scale1. This is scoped Analyzer visual/input acceptance, not full Editor certification.
- Four2048x2048 shadow layers were Ready in the same capture. Cumulative263MiB of visited display payload crossed the256MiB cache limit, demonstrated
  one eviction/re-upload and preserved the source identity on revisiting the original layer.
- Live hover did not capture. Clicking the image captured the actual next frame, automatically locked the original coordinates before another mouse move,
  and preserved the draft mode/range/staged settings. Metadata-only alternative retained no image slots.
- Both owned Editors exited normally; final-native-cleanup.json records source parity11/11, unrelated shared hashes10/10, no owned process alive and
  an independently reopened free GPU/Desktop lease. Only task-owned private dock state changed, with its original backup retained.
- git diff --check PASS; branch remains master/edab2647. Architecture contracts updated. No commit/push.

## Known Follow-ups

MSAA/packed-depth limitations and non-Graph commands remain outside observable texture history. Full-frame resource capture adds significant readback/CPU memory during an explicitly requested frame.

## Outcomes

ACCEPTED and archived. The main Capture action now preserves single-frame Pass texture snapshots by default, with direct pixel inspection and explicit
bounded partial results. Final machine evidence and scoped screenshots are under the artifact root above; final-validation.json and acceptance-report.md
index the layers. All earlier failures remain available; parallel workspace edits were preserved.

## Resume Protocol

Completed. Read this record, git status/diff and owning sources before further changes. Historical evidence does not certify changed code. Do not reuse
historical PID/coordinates or overwrite parallel edits. New native validation requires fresh artifacts and the shared GPU/Desktop lease; no private host
is left running. The initial1GiB coverage failure is retained as evidence for the input-sharing/default-budget decisions.
