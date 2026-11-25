# S4 · M4 — Native Dock panel and process lifecycle

## Purpose / Scope / Target Outcome

Implement the newly requested real Editor Asset Doctor panel: explicit Python/project/engine/output paths, scan/cancel/status, report loading/export opening, diagnostic filtering/reveal and typed forward/reverse dependencies. Reuse the existing standalone scanner and immutable report; no second asset scanner.

## Non-goals / Architecture Constraints

No Engine/asset/scene changes, shared task framework, S1/S2 work or GPU shader preview. EditorTaskService owns the subprocess; EditorProgressService owns progress state. UI/main thread owns all controls and snapshots. Child process never accesses live UI/ECS/ResourceMgr. Project switch/close cancel the old task and reject late results.

## Baseline / Relevant Files

Start `4b8fd7fd`, Suite manifests unchanged. New files only under Editor/Inc/AssetDoctor, Editor/Src/AssetDoctor, Tools/AssetDoctor, Test/AssetDoctor and this task directory. Editor source/header GLOB and AHT collect reflected Dock automatically. Existing menu is hardcoded; one exact temporary menu line is approved by coordinator, stored as patch and never committed to shared source.

## Milestones / Current Milestone / Progress

M4 is current implementation/CPU/build Gate. M5 begins only after this Gate PASS and commit.

## Implementation

- Reflected AssetDoctorWindow owns existing native controls and an immutable parsed report model.
- Direct Python process through existing task service; explicit argument vector and task-scoped fresh output.
- Poll terminal task, accept exits 0/1 when a validated report exists; distinguish diagnostics errors from launch/report failure.
- Bind generation to exact current project path; clear stale report on switch, cancel on close/destruction, no callbacks from process into panel.
- Bounded report read/schema checks, source evidence, typed edges and unavailable coverage displayed.

## Validation / Acceptance Criteria

Existing 18 CLI tests, report-schema/model and lifecycle CPU checks, new-baseline build-debug Editor compilation and generated registration. Verify write allowlist and temporary-menu hash/patch status. No image/transport/native acceptance claimed at M4.

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

Progress file is authoritative; actual commands/results recorded there. Formal menu registration remains pending integration.

## Resume Protocol

Read task progress, M4 and corresponding code. Build only through Suite wrappers. Do not proceed to M5 until PASS.
