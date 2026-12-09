# Terrain local master integration

## Purpose / Scope / Non-goals

Merge `codex/terrain-m1@5c4054a5` (accepted M1â€“M5) into local `master@3994b552`.
Preserve existing main staged, unstaged and untracked work. No push, M6, new feature work or renewed visual certification.

## Architecture Constraints

Keep main AssetSystem ownership, Scene streaming, animation, VFX and inter-frame rendering behavior.
Adapt incoming Terrain callers to current APIs; retain immutable snapshots, owner-thread publication and independent render/physics readiness.
Regenerate reflection through AiluHeadTool. Do not edit third-party dependencies or sealed M1â€“M5 outputs.

## Baseline / Target Outcome

Source branch has only its two local isolation presets dirty. Main has staged and unstaged work, including staged reversals of previously merged VFX files.
Backup files, original index and binary patches: `F:/AiluEngine/TestArtifacts/Terrain/MainMerge/20261209-01/baseline/`.
Target: a two-parent merge commit on local master, relevant Debug/CPU integration evidence, and preserved main work with its staged/unstaged separation.

## Relevant Files

Terrain engine/editor/tests; AssetSystem loading and authoring; Scene/Prefab serialization; Physics3D; Automation transactions; MCP schemas;
`Doc/architecture/terrain.md` and related subsystem documents. Incoming streaming task history must not replace newer main task state.

## Milestones / Current Milestone

One independently accepted integration milestone: resolve source conflicts, regenerate/build/test, reconcile original main work, update master and verify preservation.
Current: source/CPU integration accepted; delivery uses the reviewed index/worktree projection and compare-and-swap master update. Do not start Terrain M6.

## Progress

- [x] Identify source and target; protect main files/index/patches.
- [x] Create independent integration worktree and fresh F-drive build/artifact roots.
- [x] Resolve conflicts and inspect automatic merges.
- [x] Regenerate reflection, Debug build and relevant smoke tests.
- [x] Prepare reviewed preservation of all 148 staged paths and 273 original working-file snapshots.
- Final destination/ref/hash verification is recorded in the external `main-integration-final.json` receipt; this document does not embed its own commit hash.

## Decision Log

- Use a fresh worktree; the old `terrain-main-merge` worktree already has an unfinished merge and is left untouched.
- Main AssetSystem and completed VFX/animation/inter-frame work take precedence over the frozen older streaming baseline on the Terrain branch.
- Preserve Terrain M1â€“M5 acceptance history, while keeping original binary identities separate from this integration build.

## Surprises & Discoveries

The incoming branch contains an older frozen streaming baseline. Several conflicts are baseline differences rather than Terrain behavior.
New Terrain files still refer to removed ResourceMgr APIs and require migration to AssetSystem.

## Validation

Debug default ALL_BUILD and affected Terrain/VFX targets PASS in final `build-debug-05.log` (earlier successful targets in build02¨C04).
All CMake build invocations used `cmake --build --preset build-debug` with explicit targets. MCP C# Debug build PASS, zero warnings/errors.
Fifteen CPU smoke executables PASS; exact commands, binary hashes, attempts and logs are in `smoke-results.json`. Highlights:
Terrain query237, LOD4727, authoring8297, Scatter6938, M5 authoring16713, physics1544, Edit91, Automation96, M5 Automation113,
Foundation105, Scene separation156, Character/Terrain serialization selection, VFX authoring/scene and PNG40.
The PNG smoke writes numerical encoder fixtures; it does not certify rendered terrain images.
Paired Player runtime suite static packaging PASS, suite `c762891342fc15a345b9ca7b0b74bf963b669fb28b37c6275db383a1b4403e09`.
TerrainFoundationSmoke additionally validates its synthetic CPU package/closure with that suite. Actual Player execution was not performed.
Engine SHA256 `0710cb3419b6a82c77dd22d5165c527c11ee9ecb48de05ca4df8edf833611f3b`;
Editor `da118b523e65a1fb6de8bb5afc233fcb7f36d8298bdd5a538afe735ddc6f9367`;
Player `b364e470e97bff37991da86bbb711fd23a5c2028345e8caa34b216278128ee95`.

Preserved attempts: build01 TerrainRender NewFrame API failure; build02 new regression fixture Execute API typo;
build03 duplicate PNG encoder linkage; build04 VfxRender standalone frame API failures. All were corrected and rebuilt.
Initial M5 Automation failed Scatter Undo due exact sibling restoration encountering queued-deleted siblings; scoped owned-root deletion fix passes113 checks.
Two VfxScene attempts rejected fixture paths before execution; the third passes under its required dedicated VFX milestone directory
`F:/AiluEngine/TestArtifacts/VFX/M5-TerrainMainMerge-20261209-01/vfx-scene`.
VfxPipelineSmoke is a native rendering fixture, not CPU evidence: its extra attempt returned BLOCKED/exit2,
`A render frame is already being produced`. Its log and artifacts are retained; no native/visual pass is claimed or retried.
No Editor/Player/VfxPipelineSmoke process remained after that attempt. Historical Terrain M1¨CM5 images/GBV/Player receipts keep their original identities.
AHT emits existing trailing whitespace after `#endif` in three new generated headers; generated files were not hand edited.

## Known Follow-ups / Blockers

Terrain M6 remains NOT_STARTED. Original main WIP is outside this merge commit. No push is authorized.
Native VFX pipeline frame-protocol fixture migration remains a follow-up; this merge does not grant visual or performance certification.

## Outcomes

Terrain M1¨CM5 source is integrated with current AssetSystem, streaming, animation, VFX and inter-frame code.
Added symmetric Character/Terrain collision-owner guards, honest Prefab rollback recovery, batch Undo sibling handling, and affected fixture API/linkage fixes.
Original main staged reversals and working changes are independently transplanted, with resolved-overlap decisions in the projection receipt.
The generated WIP AssetDocument header is normal AHT output from the exact projected source; its generated cpp is already equivalent.
The completed delivery receipt is `F:/AiluEngine/TestArtifacts/Terrain/MainMerge/20261209-01/main-integration-final.json`;
its presence with matching HEAD/index/files is the final local-master delivery evidence.

## Resume Protocol

Read this file, `main-integration-final.json`, the projection receipt and current Git states. Preserve all existing main WIP and sealed Terrain evidence.
No M6, push, native revalidation or unrelated WIP commit is authorized by this merge record.
