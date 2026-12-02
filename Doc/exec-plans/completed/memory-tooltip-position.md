# Native hover tooltip position

## Purpose / Scope
Fix Memory Insights timeline hover help appearing at the entire chart's lower-left rather than near the cursor. Small task: one native Tooltip controller fix, no new overlay/framework or collection change.
## Non-goals
No telemetry, chart data, general input routing or theme redesign.
## Architecture Constraints
UIManager owns passive Tooltip; source/host/window remain borrowed and destruction/reset rules stay unchanged. Use actual source-native client coordinates, not focused/main-window assumptions. Preserve delay, popup suppression, input transparency and font/theme wrapping.
## Baseline / Target Outcome
Refresh anchored below source GetArrangeRect and returned early when text stayed unchanged. Target cursor+offset, edge flip/clamp and independent text-layout/position updates for large controls and native floating windows.
## Relevant Files
Engine/Inc/UI/Tooltip.h; Engine/Src/UI/Tooltip.cpp; Doc/architecture/ui-layout.md; Editor InsightsTimeline uses existing SetTooltip.
## Milestones / Current Milestone
COMPLETE: implementation/static review, single incremental Debug Editor build and focused native acceptance PASS. No commit/push.
## Progress
- Reused existing native controller; positioned with Input::GetMousePosAccurate(source window). Text/size changes rewrap; pointer changes only reposition existing widget. No source UIElement API/ABI extension.
- Native Dark/Light timeline left/center/right geometry PASS: cursor183/684/1247,463 -> tooltip195/696/1259,481 (+12,+18). Same-anchor sample updates observed0.136–0.186s (<0.35s delay), exit hides0.14–0.17s. Unchanged Card3 detail text moves and flips left at right edge. Parent inspected Dark center/Light right native PNGs; readable and correctly placed.
- Final native run PASS: four focused cases/13 probes, no command errors. PID51560 normal exit/no forced close, subsequent process absent;17 backed-up files restored byte-for-byte, zero failures. No extra build or smoke run.
## Decision Log
- Apply pointer anchoring consistently in native Tooltip rather than creating a chart-only overlay or introducing heuristic size thresholds. Button hints remain passive and window-clamped.
## Surprises & Discoveries
- User image reflects current intentional element-bottom anchoring, not a proven screen/client conversion error. Large charts make this policy unusable.
## Validation
Static review PASS: WinInput subtracts the requested native client's screen origin; pointer/result coordinates match output window pixels. Widget positioning independently invalidates transform and has an equal-value early return. Hover delay, suppression and destruction hooks unchanged. Artifacts F:/AiluEngine/TestArtifacts/MemoryInsightsTooltip/20261201-01/RESULT.md. One combined Debug Editor build PASS exit0 (Tooltip.cpp/UIFramework.cpp compiled; Editor linked). Four focused native checks PASS: dynamic timeline tracking, unchanged-text motion/right flip, exit, Light/Dark readability.13 probes retained;12 placement/timing probes independently analyzed. No telemetry smoke rerun.
Delivery actual PNGs: native-run01/01_dark_timeline_center/session_2/window_0000.png and04_light_timeline_right/session_5/window_0000.png. Engine captures omit hardware cursor; actual GetCursorPos/ScreenToClient JSON supplies measured cursor evidence. Separate external native window and bottom-edge flip were not runtime-tested (source reviewed only); no added Dock fixture. Final Engine DLL SHA25624063e0f2e7085b6f471e5f2b278082ddf4c5be32cb87f212373d4ff25941263; Editor SHA2563fea7311b65ff399255cbb33351b619cd460a5a59a9dda8cd5ce145331c42e76. Final diff check PASS.
## Known Follow-ups / Blockers
None identified. Long content larger than client remains existing capability boundary; no generic scroll-tooltip redesign.
## Outcomes
Fixed reported timeline tooltip offset through the existing native Tooltip owner. Hints follow actual cursor in their own window, reposition unchanged text, flip/clamp at client bounds and retain passive hover behavior. Requested fix complete at the validation levels above.
## Resume Protocol
Read this small plan and source diff; preserve all existing dirty Memory Insights changes; continue validation without rerunning prior suites.
