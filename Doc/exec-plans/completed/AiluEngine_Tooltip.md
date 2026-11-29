# Native Tooltip and Graphics Analyzer summaries

## Purpose / Scope

Provide reusable native hover tooltips for UI elements, then remove the preview-status and pixel-row ScrollViews. Show key state/coordinates/values directly; retain qualified identity and diagnostics in hover details.

## Non-goals / Architecture Constraints

No new singleton, ImGui overlay, input capture, menu focus transition or persistent UI asset-schema change. UIManager owns one Tooltip presentation; UIElement stores runtime-only text. Registration/removal occurs outside widget iteration. Theme geometry/content is shared by Light/Dark.

## Baseline / Target Outcome

master edab2647 with accepted but uncommitted Pass capture and parallel changes. Evidence: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261129-preview-summary-01.
Existing ScrollViews display full diagnostic text. An initial Editor-local helper was drafted; user explicitly requested a reusable Tooltip. That provisional build is not final validation.
Final API: UIElement::SetTooltip/GetTooltip usable by Text/Button/other elements, with 0.35s delay, complete wrapped text, window clamping and no focus/preview-owner changes.

## Relevant Files / Milestones / Current Milestone

One bounded milestone M1: reusable Tooltip plus its actual Analyzer integration and scoped native acceptance.
Engine UI Tooltip, UIElement, UIFramework; Editor GraphicsAnalyzerSummaryText, RenderGraphTexturePanel, GraphicsAnalyzerWindow; chrome observation and acceptance helpers.

## Progress

- [x] Audit UI ownership, hover routing, themes and source baseline.
- [x] Implement shared Tooltip and compact summaries; preserve full diagnostic observation without moving the pointer.
- [x] Consolidated build-debug, native Text/Button reuse, focus/lifetime, pixel and paired-theme validation.
- [x] Final diff, source/unrelated-file hashes, owned-host cleanup and archive.

## Decision Log / Surprises & Discoveries

- Native Tooltip was absent. Popup menus send focus-lost notifications, so their lifecycle cannot implement a passive tooltip.
- User requested a reusable control after the provisional Editor-only implementation. Move hover presentation to Engine/UI; leave only summary fitting in Editor.
- Use runtime-only tooltip data and existing UIManager lifecycle, including destruction/host/focus hooks; do not serialize new properties.
- Keep visible chrome text separate from raw tooltip data so existing diagnostic consumers do not move the pointer during pixel/drag sampling.
- First actual screenshot review found Light tooltip black-on-black despite automated text/geometry PASS. Preserve ui-summary-01 and visual-review-01 FAIL; final Tooltip uses opaque semantic surface with Popup border/shape and requires fresh paired-theme review.
- Second actual review found transparent padding around the background: Border paints its content rectangle. Move text spacing to the child slot's Margin and include resolved border in the measured size. Preserve visual-review-02 FAIL; native state assertions alone do not certify coverage.
- BringToFrontSilently now refreshes stacking indices even for an already-frontmost registered widget. This maintains index consistency; current renderer consumes widget order, so index checks do not prove surface coverage.
- Actual ui-summary-04 padding regression found a remaining Dock shadow over the otherwise opaque hint. Normal widgets render before window decorations;
  Tooltip uses the existing popup rendering flag without entering the menu stack, and unregistered passive overlays skip popup backdrops.

## Validation / Known Follow-ups

Final main full build-debug07 and private Editor build07 PASS exit0. Final UIAnimationSmoke CPU run02 PASS:
composition/hierarchy/hit/clip, lifecycle/callback/frame guards. Native ui-summary-05 PASS, including Text/Button reuse, original identity/value
preservation, unchanged focus/locked sample, hover leave/source/hide cleanup, Live/Frozen details and paired-theme geometry.
Strict actual PNG padding checks PASS. Primary reviewed six final presented images (four ToneMappedColor Light/Dark status/pixel,
Capture Button and uint Dark pixel): readable contrast, complete opaque surface without Dock shadow, compact rows without scrollbars.
This is scoped UI acceptance at the tested scale/window, not a new full-frame GPU, GBV, performance or broad DPI certification.
Final cleanup PASS: product source parity20/20, shared unrelated baseline10/10, private scenes/project/EditorConfig unchanged;
only task-private Dock layout updated. Owned Editor50164 exited normally with0; own GPU/Desktop lease released and handed off to
parallel Player validation (exclusive probe FREE at handoff). Do not assume the shared lease remains free afterward.
ui-summary-03 stopped on a new overly broad test assumption: Tooltip order20 exceeds source18, but disjoint EditorStatusBar order21
was also required to be lower. Preserve that failed run; correct the assertion to source ordering, retaining other indices as diagnostics.
ui-summary-04 retained the strict padding-pixel assertion and failed on Dock shadow coverage; preserve that run and its PNGs.
Earlier ui-summary-01/02 automation passed but primary actual visual reviews failed on Light contrast and transparent padding respectively.
Provisional Editor-only main01 passed/private01 link failed on new SummaryText symbols; explicit configure before final builds resolved the
new-TU MSBuild reload issue. Keep all of these historical results separate from final acceptance.
Use private Editor resources/config/project and the shared GPU/Desktop lease. Preserve the newer shared dock layout rather than restoring any previous-task checkpoint.

## Outcomes / Resume Protocol

M1 ACCEPTED. Shared Tooltip/UIElement/UIFramework, Analyzer summaries and architecture are implemented and validated. No commit or push.
Evidence: ui-summary-05/result.json, visual-review-05.json, final-padding-coverage.json, final-native-cleanup.json and acceptance-report.md
under the evidence root above. All11 presented PNGs/22 padding bands passed the strict pixel regression; earlier failed evidence remains intact.
For follow-up work, read owning sources and current git diff; preserve all parallel edits. Never reuse old PID or input coordinates.
Keep compilation, native state observations and actual visual review as distinct evidence levels.
