# M5 source-update impact — 2026-12-08

## Purpose / Scope / Non-goals

User requested impact review first and explicitly chose not to import current main-workspace updates. This report performs source/hash checks and an
isolated text-merge preview only. No production source, git index, main workspace or branch baseline was changed; no new validation was launched.

## Architecture Constraints / Baseline

- Main master is still `058eebf910375b46006eea4dd21e628df3580b13`; incoming updates are uncommitted working files, including untracked source.
- Isolated branch remains `codex/inter-frame-render-pipeline`, M4 checkpoint `033494b8` plus current uncommitted M5 implementation.
- Comparison uses master plus original `prerequisite.patch`, reconstructed under task artifacts. The first master-only preview overcounted shared
  prerequisite hunks; it is explicitly superseded by `source-update-review-20261208/corrected-summary.json`.
- Temporary preview normalizes CRLF to LF only inside artifact copies. Automatic text merge is not semantic, threading or build compatibility.

## Target Outcome / Relevant Files

Preserve existing inter-frame ownership changes and identify import cost before changing the baseline. ART is
`F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01`.

- `ART/source-update-impact-20261208.json`: source inventory and original prerequisite hash drift.
- `ART/source-update-review-20261208/corrected-summary.json`: file hashes and individual merge previews.
- Main `Engine/{Inc,Src}/Framework/Common/AssetSystem.*`, EngineRuntime, AssetLoader, Scene, UIRenderer.
- Main `Render/CommandBuffer.cpp`, `DrawSubmission.cpp`, `SceneDrawSubmission.h`, `Features/CommonPasses.cpp`, Editor `Render/PickPass.cpp`.

## Milestones / Current Milestone / Progress

M1–M4 remain accepted on their recorded baseline. M5 remains IN PROGRESS. This is an intervening impact check, not new milestone acceptance.
At inventory capture:322 tracked dirty files,296 code-area paths and55 untracked code-area paths in main. Counts include unrelated concurrent work.
Of62 overlapping C++/header files,16 incoming files match the imported baseline,38 text-merge automatically,7 have text conflicts and1 has a
modify/delete conflict. The counts are a source preview and do not establish a complete import set or validate incoming changes.

## Decision Log / Surprises & Discoveries

| Update | Concrete impact | Required action if imported later |
| --- | --- | --- |
| ResourceMgr removed; AssetSystem added and owned by EngineRuntime | Current isolated ResourceMgr.cpp contains inter-frame retirement/boundary changes. Replacing the facade is a modify/delete conflict, not a safe file overwrite. | Transfer relevant publication/retirement/pause guarantees into the new owner; include transitive header/caller/package migrations and review shutdown order. |
| Geometry binding snapshot cache in CommandBuffer | New cache borrows refs from committed packets and invalidates on reset/clear. It intersects command payload retention and COW/data-version assumptions. | Preserve both implementations' ownership invariants; inspect reset/packet retirement and run affected snapshot/upload canary tests. No cache defect is asserted by this review. |
| Pick/Motion batching and SceneDrawSubmission | Draw grouping, geometry-template/material lookup and upload-before-snapshot behavior changed. These alter CPU cost and can change ordering-sensitive output. | Recheck actual Pick/Motion output and exact source identity on the combined implementation. Measure cap1/cap2 using the same newly built DLL. |
| AssetLoader / Scene / UIRenderer | Text conflicts intersect async callbacks, scene mutation boundaries and immutable UI fallback constants. | Retain explicit Main ownership, finite waits and immutable queued data while adopting new AssetSystem APIs. |
| Shader.gen.h | Generated reflection conflict. | Reconcile owning source header and regenerate through AiluHeadTool; do not hand-merge generated code. |
| New diagnostics / trim / entity mutation | New AssetSystem and Scene retain explicit WaitForPendingRenderFrame calls. Their call sites may affect overlap and special-drain telemetry. | Audit actual triggers; do not label every diagnostic wait a per-frame bug or remove required synchronization blindly. |

The remaining textual conflicts are `AssetLoader.cpp`, `CommandBuffer.cpp`, `Scene.cpp`, `UIRenderer.cpp`,
`RhiLensFlareCBufferValidation.h`, `RhiValidation.cpp` and generated `Shader.gen.h`; `ResourceMgr.cpp` is the modify/delete case.
Several Worker/Application/GraphicsContext prerequisite files are unchanged in main since the original import. They must not overwrite the newer
M1–M5 protocol merely because a master-only merge shows shared prerequisite conflicts.

## Validation

- Source inventory, original prerequisite hashes, actual new owner/API and cache/batching paths inspected.
- Text-merge previews ran only on copies in ART; repository/index untouched. No import, configure, build or native test was part of this review.
- Immediately before the user update, Debug build07 and isolated Release `build-m5-optimized-02.log` both completed Exit0 on the old isolated source.
  The preceding interrupted Release attempt remains FAILED/INTERRUPTED; success of the retry does not rewrite that log.
- Build03 CPU/GPU coordination window was explicitly RELEASED; no own compiler/Editor/native remained at11:10:21 UTC.

## Known Follow-ups / Outcomes / Resume Protocol

No incoming changes were imported. Current Debug/Release binaries and M1–M5 historical results retain their old source identities; they cannot certify
an eventual combined tree. This review does not invalidate unchanged historical results or claim the new main tree is faulty.
New rendering optimizations can reduce backend residual work and therefore change the benefit of inter-frame overlap. Performance results must not
be transferred between baselines. No formal optimized pair had run, so none is presented as current-main performance evidence.

If synchronization is later requested, first snapshot the exact incoming dirty/untracked set and preserve current M5 work. Resolve ownership/API
changes and generated headers, batch related fixes before one default Debug build, then run directly affected correctness/image gates. Rebuild the
isolated optimized host and collect matched pairs on that exact combined source; reuse unaffected checks only with explicit provenance.
Until then retain the existing baseline and opt-in false default. Resume M5 via README/progress/current milestone and this report; do not infer
permission to import from the existence of a successful text preview.
