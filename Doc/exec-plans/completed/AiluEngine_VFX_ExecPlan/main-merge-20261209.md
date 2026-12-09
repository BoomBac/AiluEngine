# VFX main integration — 2026-12-09

## Scope and outcome

The user requested merging the VFX branch into main. Source worktree `codex/vfx-m4` was based on snapshot `c8fcde32`; its completed VFX changes were committed as
`05b2fa41`. Local presets and `FileAppender_log.txt` were excluded. Main started at `259700ec`. Integration is local; nothing was pushed.

The existing functional release and `USER_SKIPPED_NOT_VALIDATED` performance decision remain unchanged. No new visual, physical-input or performance acceptance is claimed.

## Integration decisions

- Retain current main implementations for 64 paths changed only by the early workspace snapshot, including the newer inter-frame submission protocol and its tests.
- Preserve VFX native authoring, Mesh/Trail output, typed parameters, Lua controls, child effects, package verification and completed-plan archive.
- Adapt incoming VFX consumers to current `AssetSystem`, `GetHandle` and owning snapshot APIs; retain child-version guards and cold-current authoring saves.
- Keep the main RenderPipeline reservation guard and invoke the existing VFX frontend update after acquiring the submission slot.
- Validate the native VFX editor lifecycle graphics mode inside the argument error boundary, consistently requiring hidden-compat.
- Include EditorProgressService in authoring smoke support sources: restored main AutomationAssetService work calls its load-progress implementation.

## Validation

- Clean integration: `cmake --build --preset build-debug` passed, including Engine, Editor and Player.
- Explicit Debug builds passed for six excluded VFX smoke targets.
- 25 CPU/authoring smoke variants passed: Codec 4, Simulation 5, RenderData 2, Scene 5, Script 2, Authoring 7.
- Scene smoke initially rejected the merge artifact folder name before initialization. All five variants passed in its allowed M5 fixture directory; original failure logs remain intact.
- Restored-WIP complete Debug build passed. Its authoring smoke initially exposed the missing progress-service link dependency above; the failed log is retained.
  The corrected six-target build and 25 smoke variants are recorded in the external result receipt below.
- Incoming generated ScriptVfx header retains the generator's existing trailing whitespace convention; it was not manually edited.

## Existing work preservation

Before integration, 135 main and 148 VFX worktree dirty paths were snapshotted with hashes and original bytes. VFX source bytes remained unchanged by its commit;
only its local preset and log remain uncommitted. Main recovery stash `1ade850c248be6703e8b0d5ab1a4e54bd2489178` is retained.

Main's 125 nonoverlapping files were restored byte-for-byte. Ten overlapping paths combine incoming VFX changes with the original WIP. All ten original WIP
patches pass reverse application checks; two require zero-context checks because incoming edits changed surrounding lines. The asset-system documentation conflict
retains both VFX packaging/cold-save rules and the WIP streaming delivery diagnostics. Restored WIP is unstaged and excluded from the integration commit.

Evidence: `F:/AiluEngine/TestArtifacts/VFX/merge-20261209-01/` contains snapshots, patches, preservation checks, build/smoke logs and final `merge-result.json`.
Scene retry fixtures are under `F:/AiluEngine/TestArtifacts/VFX/M5-merge-20261209-01/`.

## Resume

Continue from main's actual HEAD and its existing dirty work. Do not apply the retained recovery stash a second time. Performance testing remains skipped unless
explicitly requested again; this merge does not authorize GPU simulation or another milestone.
