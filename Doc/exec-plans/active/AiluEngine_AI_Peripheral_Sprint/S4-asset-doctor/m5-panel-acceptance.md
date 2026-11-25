# S4 · M5 — Real panel input and paired-theme acceptance

## Purpose / Scope / Target Outcome

Validate the actual native panel in the isolated Editor with B1 Light and B1 Dark. This stage begins only after M4 PASS.

## Non-goals / Architecture Constraints

No static overlay/fake UI; no S1/S2 changes. Use unified Desktop lock and own Editor/project/config/session. Preserve failed evidence and restore temporary shared menu patch before final delivery.

## Baseline / Relevant Files

M4 commit plus approved temporary menu patch; own Suite binary and immutable reports. Read ui-design-system/ui-layout/editor-theme-visual-validation and render-frame-validation skill.

## Milestones / Current Milestone / Progress

M5 independent acceptance. M4 build/CPU PASS is required, not visual acceptance.

## Validation / Acceptance Criteria

Real menu opens reflected Dock; scan/report data, cancel, missing Python, invalid report, no project/project switch, close during scan and reopening behave correctly. Native filtering/select/reveal/dependency controls and report open work. Check narrow resize, scroll and Light/Dark round trip with actual screenshots. Record dimensions/DPI, control states, capture transport, image review and native input separately. Do not downgrade missing evidence to PASS.

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

Record in progress with absolute evidence roots. Formal menu glue remains pending; tested temporary glue is reversed by its exact patch, never committed.

## Resume Protocol

Start from M4-accepted binary, use Suite Invoke Desktop lock, verify own PID/project/session, restore theme/layout and close own processes. Commit actual validation/docs independently.
