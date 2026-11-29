# Graphics Analyzer motion and volume visibility

## Purpose / Scope / Non-goals

Fix the user's reproduced right-pane orbit flicker and nearly invisible Volume rendering. Preserve parallel changes and raw/captured voxel values.
No fog-world reconstruction, global PSO ABI changes, automatic data normalization or scene/configuration saves in the shared Editor.

## Architecture Constraints / Baseline / Target Outcome

Keep Renderer ownership, exact access-boundary observers and native fence retention. Hard source/access/mip/layout changes still invalidate stale requests;
camera and display-density updates retain the last actual image and allow in-flight same-source draws to publish. Reuse targets until layout changes.
Baseline source clears target/drawer and bumps cancellation generation on each camera event. The unit-cube integral uses world extinction at debug length scale,
so low-density Fog is almost transparent at gain1. Add an explicit positive debug density multiplier; Engine default1 preserves quantitative old tests,
UI default100 is visibly labeled and never changes raw source alpha or historical values.

## Relevant Files / Milestones / Global Rules

Debugger.cpp; DebugTexturePreviewTypes; MiscPasses and texture3d_drawer; right-pane Panel; native volume and continuous-input acceptance.
One milestone: implementation plus CPU/GPU/publication, actual continuous orbit/wheel sequences and paired-theme UI acceptance. See m1-fix.md.
Artifacts: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261129-volume-motion-01. Reuse only the previous task-owned private host/cache after preserving
its baseline binary/PDB/source inputs. No shared Editor launch or unrelated file reset. Build only build-debug; batch frozen product edits before compilation.

## Known Follow-ups / Resume Protocol / Outcomes

Fixed32 integration remains a debug approximation; convergence for arbitrary nonuniform density is outside scope. Projection has no unique voxel.
Read this file, progress.md, current source and m1-fix.md before resuming. The previous Volume milestone remains a historical record, not a temporal-motion proof.
Accepted on 2026-11-29: both Debug builds, focused native numerical/generation tests, continuous native motion, real gain/voxel/theme and 2D regression checks pass.
Source parity and normal owned-host cleanup pass; user/parallel changes retained. See m1-fix.md and the final-validation.json artifact for exact scope.
