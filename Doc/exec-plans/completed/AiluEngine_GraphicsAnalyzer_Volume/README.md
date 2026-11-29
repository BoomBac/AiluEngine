# Graphics Analyzer volume preview

## Purpose / Scope / Non-goals

Repair the verified legacy volume-rendering defects, pass the correctness gate, then migrate 3D preview into Graphics Analyzer and remove the old window/entry.
Preserve existing 2D/integer/BC/pick behavior and parallel edits. No new scene fog estimator, physical reconstruction from cumulative FogAccum, or RHI rewrite.

## Architecture Constraints

Engine owns render requests/targets and native fence lifetime; Editor owns controls and CPU-image uploads. Live views observe the actual selected pass boundary.
Never retain or resolve a future transient resource from captured metadata. A 3D W index is not an array subresource; captured mip array_slice remains zero.
Density and cumulative-transmittance inputs have distinct semantics. Projected/orbit/volume pixels are not unique voxel picks. No global preview singleton.
Normal reflection generation updates generated files. All checks use build-debug; no shared Editor launch or source/configuration overwrite.

## Baseline / Target Outcome

Baseline audit: Doc/exec-plans/completed/AiluEngine_VolumePreview_RenderAudit.md. Seven native cases / 63 RGB checks: four numerical failures, zero setup or D3D errors.
Premultiplication, duplicate faces, box mismatch and FogAccum alpha misuse are established. Raw pixels and failed runs remain immutable.
Target: correct volume integration/mip/HDR and slice coordinates; native Analyzer 3D controls, historical XYZ slice/pick, old-layout migration and removal of old UI.

## Relevant Files

Engine MiscPasses, texture3d_drawer shader, RenderGraphTextureDebugger/Renderer/RenderGraph and CapturedTextureImage/Capture;
Editor RenderGraphTexturePanel/TexturePreviewWidget, old RenderView/EditorLayer and DockManager; native/CPU regression and acceptance scripts.

## Milestone Overview / Global Rules

1. M1 rendering correctness: repair and validate the existing renderer. Do not implement migration until this gate passes.
2. M2 migration: integrate native controls and safe access/capture ownership, migrate old layout nodes and remove the legacy window/entry; verify end to end.

Use disjoint agent file ownership. Batch implementation before each milestone's build. Do not reset or checkout dirty files. Keep evidence under
F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-volume-fix-migrate-01. Read progress.md and only the current milestone on resume.

## Known Follow-ups / Resume Protocol

MSAA and 3D BC/depth preview/capture remain unsupported. Cumulative fog permits raw slices; it is not a density field for arbitrary orbit reintegration.
Historical 3D capture offers XYZ planes, not a retained GPU raymarch. Nonuniform-density convergence is unvalidated; volume uses 32 debug integration steps.
Review current source and git status, retain previous failures, and distinguish build, transport, numerical and actual native visual evidence.

## Outcomes

M1 and M2 accepted on 2026-11-28. Rendering repaired first, then native 3D controls/capture/voxel picking integrated and the old reflected window/entry removed.
See progress.md for final gates and retained failures, and m2-integration.md for the acceptance evidence map. No commit or push requested.

Follow-up: `Doc/exec-plans/completed/AiluEngine_GraphicsAnalyzer_VolumeMotion/` repairs the subsequently reported continuous orbit flicker and adds explicit
Volume density gain. That follow-up includes before/after during-motion sampling; this milestone's stop-and-inspect UI checks did not establish that property.
