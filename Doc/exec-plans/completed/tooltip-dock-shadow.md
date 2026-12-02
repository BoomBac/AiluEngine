# Tooltip floating Dock shadow
## Purpose / Scope / Non-goals
Give native Tooltip the same edge shadow as floating Dock windows. Small UI task; reuse the existing ui_shadow material and geometry path. No new shader, dependencies, effects framework or telemetry work.
## Architecture Constraints
Engine UI does not depend on Editor. UIRenderer owns the existing shadow material and shared16px spread/.26 opacity; Dock and Tooltip use these constants. Tooltip remains passive, manager-owned, window-clamped and outside the popup input stack.
## Baseline / Target Outcome
Tooltip currently paints opaque Popup Border/text only. Target widget-order shadow then Popup surface/text, with no extra layout/hit area; Light/Dark visual check and exit/move cleanup.
## Relevant Files
Engine/Inc/UI/UIRenderer.h; Engine/Src/UI/UIRenderer.cpp; Engine/Src/UI/Tooltip.cpp; Editor/Src/Dock/DockManager.cpp; Doc/architecture/ui-layout.md.
## Milestones / Current Milestone
COMPLETE: implementation/static second review, one combined incremental Debug Editor build and focused native acceptance PASS. No commit/push.
## Progress
- Shared existing shadow material/spread/opacity; current-widget DrawShadow uses the same shader instead of the earlier global window-overlay submission order.
- Tooltip uses a small non-clipping VerticalBox shadow host around its existing single-child Popup Border; body size and pointer placement unchanged.
- Static review: popup widgets bypass texture-cache material substitution; the custom shadow node stays in the current widget's geometry block, ahead of its opaque border. Existing material initialized white; wrapper keeps single-child Border contract and all hit testing disabled.
- Second read-only review confirmed AppendQuadToBlock/AppendNode/SubmitBlock preserve shadow material and node order, wrapper has no clip/padding, lifecycle remains safe. Single build-debug Editor invocation PASS exit0; native validation starting.
- Actual Dark/Light native shadow images reviewed by parent: readable soft edge, including over the floating Dock boundary. Independent16px ring17088px changes at13391 Dark/15637 Light pixels, average darkening; move old-only footprint20480px and exit union52672px exactly match hidden baseline in both themes (zero residual difference). Move remains under0.35s initial delay and preserves static text.
- Final native-run01 PASS: three focused cases/eight probes, no command errors/forced close. PID52324 normal exit, subsequent process absent;17 backed-up files restored byte-for-byte, zero failures.
## Decision Log
- Border RenderImpl is final; wrapper avoids changing general Border rendering or introducing a global shadow flag. Native popup widgets already bypass texture-cache composition.
## Surprises & Discoveries
- DrawWindowShadow submits before popup widgets, so calling that path directly would put a hint's shadow behind floating Dock content. Reuse material in the hint's own draw nodes instead.
## Validation
Source/second review and one Debug Editor build PASS exit0. Final native three cases/eight probes PASS; parent Dark/Light image review and independent outside-body pixel analysis PASS. Artifacts F:/AiluEngine/TestArtifacts/MemoryInsightsTooltipShadow/20261201-01/RESULT.md and native-run01/shadow-band-analysis.json. No unchanged telemetry smoke/full panel matrix. Final diff check PASS.
Delivery PNGs: native-run01/02_dark_shadow_shown/session_3/window_0000.png and06_light_shadow_shown/session_7/window_0000.png. Editor SHA2565d06cd12b3e7c1da289e9aea9340a57eaff5074678261b921dfccd845b6f7606; Engine DLL SHA256bfc406ad1289467ab46c7e0a58b0b60114e3e6c81003ae11c9bd0edf9f29346f. Normal exit/17-file exact restoration verified.
## Known Follow-ups / Blockers
None identified. Shadow outside native client is clipped, matching existing window output bounds.
## Outcomes
Tooltip now shares the floating Dock shadow material/spread/opacity, painted in correct popup order. Pointer tracking and passive behavior remain intact; moved/hidden shadow leaves no residual pixels in scoped native checks. Requested scope complete.
## Resume Protocol
Read this plan and current diff; preserve all previous dirty changes, continue current gate and archive when scoped checks pass.
