# M5 acceptance — PASS / STOP M5

## Purpose / Scope / Non-goals

Track the M5 hard gates in [m5-scene-integration.md](m5-scene-integration.md). Implemented source, CPU business, Debug build, MCP transport,
numerical/image analysis, native input and actual visual review are separate evidence levels. No M6 work and no push.

## Architecture Constraints / Baseline / Relevant Files

Immutable CPU TerrainAsset remains authoritative. TerrainAuthoring/TerrainEditSession/Recipe, Registry, existing command/Undo, Scene/Prefab and
Automation retain ownership. CPU publication does not establish renderer/physics readiness. Terrain revision is a decimal snapshot string;
asset.save editing_revision remains an independent integer. Protection requires explicit override plus trusted destructive permission.

Starting HEAD `4187dc62361fecc8bfcd08a2f21e9983242f2fb0` retains the M4/M3 checkpoints as ancestors. M4 accepted source
`e728cf9f742e34593f0ea9522b6e9e437796c852`, its actual native08 and only-built Editor13 receipts remain separate historical identities.
All evidence paths below are relative to `F:/AiluEngine/TestArtifacts/Terrain/M5/20261206-01/`; M1–M4 artifacts are preserved.
Source ownership/isolation/commands and current scheduling are recorded in [progress.md](progress.md).

## Target Outcome / Milestones / Current Milestone

M5 is the functional delivery milestone. Every A1–A8 gate and final restoration/checkpoint must complete before STOP M5.
A1–A7 now pass their required cases. A8 Debug/review also passes; the coordinator's closing receipt records the final diff check and local checkpoint
identity, which is not invented here. STOP M5 after that recorded closure; no M6/no push. Native12 establishes its listed authoring/world/Play cases under
native-bin-11; CPU18/Debug19 and native20/21/22 cover subsequent protection/history repairs. Package23 and source-unavailable Player26 complete A6.
These receipts remain bound to their actual binaries, and the final plugin/source restoration receipt passes.

## Validation

| Gate | Current evidence level | Evidence / remaining |
|---|---|---|
| A1 spline | PASS | Authoring16713 in cpu-review-18 covers paths/oracles/budgets. Independent12 actually carves river and flattens road/profile; new-identity saved-world reopen20c also passes. |
| A2 mask | PASS | Registry110 covers protection, permission, immutable preview, exact Undo/Redo and save/reopen. Three actual mask PNGs independently match persisted bytes969/969. |
| A3 scatter determinism | PASS | Original cpu-early-02 numerical6938 retains its own identity; Registry110 exact replay and scene persistence, independent12 72 real Prefab roots with full-footprint exclusions. |
| A4 transaction / placement | PASS | Registry110 adds unchanged source header, source-change Redo, Scene B/same-GUID clone, full-generation substitution and whole-Undo foreign-child refusal. Actual Play Undo/Redo refusal and Edit recovery pass in reopen20c. |
| A5 benchmark world | PASS within declared scope | Connected core8736m², eight building footprints0deg, 32 trees/32 rocks, actual query/image correction, explicit current renderer/physics owners; details below. |
| A6 play/restart/package | PASS | Native12 Play support, reopen20c, strict package23 and source-unavailable Player26 support/intended-X-seam/capture pass; Player GBV is explicitly not_run. |
| A7 automation | PASS | Actual239 author calls/223 schema checks; newer-pair Play guards, Script/Recipe/Prefab regression, read-only17 calls/five denied writes and version/protection22 eight refusals pass. No author source/Shader/mouse edits. |
| A8 build/diff | Debug/review PASS; closing identity in parent receipt | CPU18 Authoring16713/Registry110, Debug19 Editor/paired Player and required review pass. Plugin restoration20 hashes passes. Coordinator records final diff and local checkpoint; no commit hash fabricated here. |

### Latest CPU review and Debug build identity

`cpu-review-18/result.json`, `cpu-review-18/TerrainM5AuthoringSmoke.log`, and `cpu-review-18/m5/result.json` record:

- TerrainM5AuthoringSmoke:16713 checks,0 failures; executable SHA256 `f10396ad4f5bd2508bfcacdf3d3bf5128e065383f2d60245a9b16ce9d1da1ba7`.
- TerrainM5AutomationSmoke:110 checks,PASS; executable SHA256 `36a76a25d7677613828f1a6f911961620b1630cd172192029d90dd60cfeb30fb`.
- Both ran against Engine SHA256 `dac1cd569540bbed911602ccc255d1fae8a555831921896ea56cc32b6d66a43e`.
- New protection cases charge progressive/repeated growth, including writes before protection is enabled. Refusal leaves output/result and publication unchanged.
- Prefab history regressions preserve complete Scene documents, tags/transforms/parents/Prefab instances, live GUIDs, revisions and Undo/Redo counts on
  refused cross-Scene/same-GUID-lifetime/foreign-child/full-generation/source-version requests. A repaired owner state permits retry.
- This CPU harness uses real persisted native Mesh bytes/decoder and exact bounds, then explicitly prepared CPU snapshots through the normal owner.
  It does not claim CPU-only graphics hydration or a native renderer test. Native load/reopen is a separate gate.

`build-final-debug-19.log` completes the Debug Editor and Player build and statically validates the official paired Player runtime suite:
`suiteId=d31aad888b07bc2588b05dae34b149a9df059779042d0880c86dfb509255e70f`,8 files. It does not establish that the final package or Player ran.
The older `official-suite-08` copy and earlier CPU numerical/physics/regression receipts retain their original binaries and results; they are not relabeled
as CPU18/Debug19. Latest native identity and its remaining runtime checks must be recorded by the coordinator after completion.

### Native12 executable and host scope

`native-agent-12/result.json` records the actually exercised frozen pair:

| Component | SHA256 |
|---|---|
| Editor, native-bin-11 | `54754a7c3821909e0edc18d0bfce071b2b611e431f1fb9835fbb8c6f07e22b81` |
| Engine, native-bin-11 | `9e21cbb73f3549881600387e00cf97a5d590fa6143b6bb2becdc30df7131fac3` |

The owned host exited normally0;83535 GBV frames/errors0, native ERROR/FATAL0, binary files unchanged. Startup used STARTUPINFO/SW_HIDE and the
owned-PID-only guard recorded43580 visibility checks with zero visible events. MT/jobs/async PSO stayed enabled. Recorded warnings remain in original logs;
no performance, memory-leak or GI/RT claim follows from these counters. CPU18/Debug19 later changed protection preflight and Editor history guards, so
native12 is retained under the pair above and never presented as a run of the newer binaries.

### Independent authoring, numerical world and source guard

`independent-agent-12/final-report.json`, `metrics.json`, `mcp-transcript.json`, `identity.json` and the actual query/capture files establish:

- Actual discovery-led task:239 tool calls/241 RPC requests,2 structured tool refusals corrected,0 RPC failures,0 human content interventions,
  395.762862s initialize-to-last-RPC and24.839144s summed measured RPC time. One local driver syntax correction is separately disclosed.
- No engine/Shader/direct asset or scene-file edits, mouse actions or imagegen calls by the content Agent. The1557-production-file guard before deliberate
  coordinator fixes reports drift0 (`independent12-source-guard-before-review-fixes.json`). Parent camera framing is separately identified below.
- Terrain asset `69c5492d-db13-4e6d-8222-c86b48154aa4`, instance `d0488263-3bae-4484-b324-198ef2f19f19`, saved Scene
  `d2000000-0000-4000-8000-000000000028`;1024×1024m,513² samples, translation[-512,5,-512], baked content hash `536bf1a16af4bfe1`.
  Registry revision6/editing_revision3 are that process's distinct concurrency tokens, not cross-restart identity promises.
- Real bounded output:one Terrain instance,8 dwelling/32 tree/32 rock Prefab roots,3 scatter groups and one dynamic sphere probe;151 Scene entities.
  The supplied capsule/sphere geometry and flat-color materials are original test art, not realistic houses/trees or a complete FPS.
- Agent used queries, slope maps and actual Scene before/after capture to correct the village platform from max15.64534deg/11.0658m span to0deg/0m.
  Protected mask ordering was also corrected after an explicit refused preview; no failed preview was applied.
- Parent independent persisted-payload oracle (`final-world-core-platform-oracle.json`) checks both canonical triangles for each selected core cell:
  2184 four-connected cells×4m²=8736m², max0deg. The broader mask/falloff candidate10724m² is separately labeled and is not substituted for that core.
- All72 saved Scene Prefab root conservative transformed-bounds footprints and group-spacing checks pass. Eight actual dwelling footprints have max0deg≤8deg;
  tree/rock footprints avoid the explicit village/road/river forbidden masks. These are closed-AABB/source-cell checks, not arbitrary-mesh collision clearance.
- River profile has264 samples/max sampled centerline grade0.834226deg; road has110/max6.373809deg. Neither is a continuous derivative certificate.
  All four PBR layers are observed, with full weight-sum checks; the detailed landform statistics remain in `final-world-oracle.json`.
- `actual-schema-validation-12.json`:PowerShell Test-Json223 actual tool input/output checks,PASS,0 errors. This is actual MCP evidence,
  distinct from CPU Registry fixtures or Debug compilation.

### Capture, numeric masks, visual review and Play subset

- `mask-png-pixel-oracle.json`:independent PNG decoding versus persisted UNorm8 payload,3 maps×17×19=969 exact pixels pass; columns+X/rows+Z,
  including transition values. No height/slope truth is inferred from visualization colors.
- `parent-probe-13/result.json` and `terrain-validation.json` report actual current CPU/render/physics owner checks. CPU publication and different owner
  epochs are not equated. The built-in `height_query_vs_collision` remains explicitly unsupported; it never counts as a pass.
- Independent12 `play-trajectory.json` records600 fixed steps/10s, world X[-9.934749,9.630819], sphere center Y[57.996284,58.001759] over canonical
  ground57/radius1. Two actual crossings at worldX0/localX512 traverse a256m logical-tile seam without falling. This is a dynamic physics harness,
  not native keyboard input or complete first-person gameplay; final restart/package/Player support still needs its own receipt.
- Parent reviewed real Scene terrain/materials/instances captures. The first far-view shadow A/B was inconclusive/failed for the requested visual check
  (RMS0.0096,3 changed pixels); it remains preserved in `parent-visual-14`.
- Near-view control in `parent-shadow-near-15/shadow-image-oracle.json`:on/on baseline RMS0; on/off RMS17.8708467/P99=115/44724 changed RGB pixels.
  Source default CSM distance is80m and the view was63.25m away; no shader quality or threading switch was used. Parent reviewed the actual
  `near-player-camera.png` showing ground shadows. `restoration-and-camera-delta.json` records temporary Sun/SceneView restoration and the explicitly
  saved MainCamera delivery framing; Terrain and72 placements were unchanged. This coordinator framing is separate from the Agent's zero human interventions.

### Final native20 reopen and native21 read-only evidence

Both final hosts actually exercised Debug19's newer pair, rather than reusing native12 receipts:

| Component | SHA256 |
|---|---|
| Editor19, native20/21 | `6a99d3f3deeee793b87b72588d9b9c2dc0008de508ad19e30a18bb42a52d1344` |
| Engine18/19, native20/21 | `dac1cd569540bbed911602ccc255d1fae8a555831921896ea56cc32b6d66a43e` |

`native-reopen-20/result.json` records normal exit0,3724 GBV frames/errors0, native ERROR/FATAL0,2555 owned-PID window checks/zero visible events,
and unchanged executable/DLL hashes. `reopen-final-20c/result.json` is the passing business receipt on the actual saved-world copy:

- Real saved-project reopen retains Terrain baked hash `536bf1a16af4bfe1`, saved persistence, instance binding and actual renderer/physics readiness.
  The new process's snapshot revision is1; it is not relabeled as the authoring process's revision6.
- Actual tools-list discovery and current camera capture complete. `reopen-final-20c/replay-preview.json` and `replay-apply.json` establish exact
  Scatter replay without duplicate output or structural change through the public schema.
- `reopen-final-20b/existing-content-authoring-mcp-regression.json` and the passing20c summary retain the existing Script create/update,
  GameRecipe preview/apply/idempotency/source-conflict and Prefab create/inspect regression results. This is that explicit content-authoring smoke scope.
- `reopen-final-20c/play-undo-redo-guards.json` records a real public Prefab transaction, actual Play-mode Undo and Redo requests refused with
  `editor_in_play_mode`, then successful Undo/Redo after return to Edit. No CPU flag or background RPC is presented as native keyboard input.
- `reopen-final-20c/schema-validation.json`:PowerShell Test-Json12 input/output checks,PASS,0 errors.

Two earlier harness failures remain unchanged: `reopen-final-20/result.json` expected an absent `no_change` boolean instead of the actual status field;
`reopen-final-20b/result.json` used a paginated entity query as an exhaustive existence check. Their failed receipts are preserved, not rewritten as passes.
The corrected20c driver uses the discovered response contract and targeted identity lookup; no production acceptance assertion was weakened.

`native-readonly-21/result.json` records normal exit0,5166 GBV frames/errors0, native ERROR/FATAL0,2792 owned-PID window checks/zero visible events,
and unchanged executable/DLL hashes. `readonly-final-21c/result.json` establishes actual MCP stdio against a host granted read_only:

- 100 tools discovered;17 real calls complete. Terrain describe/query/preview and Scatter preview are permitted.
- Five valid mutations (`terrain.apply`, `scatter.apply`, `scene.instantiate_prefab`, `asset.save`, `asset.create`) all return permission_denied.
  asset.save uses its real integer editing token0; Terrain snapshot token remains the distinct string"1".
- Snapshot hash/revision/edit token, Scene revision/entities, numeric query values and all31 guarded editing files' bytes/mtime remain unchanged.
- `readonly-final-21c/schema-validation.json`:PowerShell Test-Json15 checks,PASS,0 errors. This host receipt does not add lifecycle/input/capture claims
  to the read-only client's business scope; native host cleanup/visibility is established separately by native-readonly-21.

These passing reopen/read-only receipts complete their listed final-native cases. Strict package and Player runtime acceptance are established by their
separate23/26 receipts below, rather than inferred from Editor reopen or read-only transport.

### Native22 actual version/protection refusals

`version-final-22/result.json` passes eight actual negative requests against the newer Editor/Engine pair above: stale Terrain preview/apply snapshot
tokens; stale Scene tokens for Scatter preview/apply and public Prefab creation; mismatched integer asset.save editing token; and protected preview/apply
without explicit override, even under an all-grant host. Expected conflict codes are returned, all31 guarded editing files and complete observed state remain
unchanged. `version-final-22/schema-validation.json` passes11 PowerShell Test-Json checks with0 errors.

`native-version-22/result.json` records normal exit0,3991 GBV frames/errors0, native ERROR/FATAL0,2213 owned-PID window checks and zero visible events.
This is real permission/version/protection transport evidence under Editor19/Engine dac1c, independent of CPU fixtures and original native12.

### Strict package23 and actual source-unavailable Player26

`package-final-23-report.json` records successful Collect/Cook/Stage/Verify,104 assets cooked, strict static dependency/structure/runtime-suite checks,
and485 verified package files. Its runtime status is honestly `not_run`; the later Player receipt supplies runtime evidence.
The paired suite is `d31aad888b07bc2588b05dae34b149a9df059779042d0880c86dfb509255e70f`.
`delivery-package-23-copy.json` verifies the delivery copy's487 total files by exact source/destination hashes, including extra package metadata.
The static485-file count and full487-file delivery count refer to different documented scopes, not lost files.

`player-final-26/result.json` is the accepted final Player run, from an exact private copy of `delivery-package-23`:

| Component | SHA256 |
|---|---|
| Player26 | `fc514116eb216bb1799248dcade18dd9d06301b3ec4026908b21695d69c8e8df` |
| Engine26 | `dac1cd569540bbed911602ccc255d1fae8a555831921896ea56cc32b6d66a43e` |

- Both actual source-project paths (`seed-03/project` and `reopen-regression-17/project`) were unavailable during runtime. The official paired suite
  configuration was unchanged, and MT/jobs/async PSO remained true. Runtime loading and images therefore do not rely on live Editor/Agent/authoring projects.
- Actual dynamic sphere support has15 observations; intended local-X seam512 uses a0.5m margin, with11 supported observations on the left and3 on the right.
  Measured travel is12.897067m. Tiny Z drift or a generic count of visited tile coordinates is not the accepted seam oracle.
- The real final hidden capture at engine frame335 is1600×900, PNG SHA256
  `489309728d8985e81527e233389dbedc7e157d1ac9c27368760daefb5179d5b7`, under
  `player-final-26/probe/captures/m5-final-hidden/session_2/m5-final-hidden_0000.png`.
  Parent actually viewed it and accepted Terrain/four material classes/instances/shadows. Pixel transport statistics do not replace that visual review;
  `sample_roi_verification` stays `not_run` as recorded.
- Player normal exit0 and157 owned-PID window checks/zero visible events are recorded. Source restoration is recorded separately in
  `player-final-26-source-restoration.json`. This remains a dynamic physics harness, not a full FPS or native keyboard-input acceptance.
- Player GBV is explicitly **not_run** because the unchanged official suite has runtime debug layer disabled. Editor20/21/22 GBV evidence remains separate;
  it is not copied into a Player pass claim.

Original Player failures/audits remain intact. Run24 rejected actual desktop font-hook modules. Runs25/26 permit only the three actually observed
MacType font-hook DLL paths and exact SHA256 identities in `player-desktop-modules-25.json`; no Engine/Editor/Agent/plugin exception was added.
Run25's raw passed receipt is **not accepted for the seam gate**: `player-final-25-acceptance-audit.json` identifies the incorrect sensitivity to tiny
Z-boundary drift and absence of supported positive-X travel. The helper was corrected to the intended X-seam margin/side-count oracle and run26 was
actually repeated; run25 was not relabeled. Run24 failure, run25 raw receipt/audit and all original binary identities are preserved.

### Final plugin/source layout restoration

`baseline/plugin-runtime-layout-restored-final.json` passes:both original real plugin source directories restored, all20 tracked source SHA256 checks
match, owned native processes0, original canonical containment policy unchanged and sealed M1–M4 untouched. AHT/plugin bin junctions retain M5 output
targets; future native work must prepare a complete canonical manifest/library root again. The locally modified/untracked isolation presets remain
excluded from the source checkpoint. This receipt establishes restoration, not a future GPU/Desktop window reservation.

## Progress / Decision Log / Surprises & Discoveries

- Earlier native11 discovery failed because Scatter descriptors had empty names. The Agent refused to guess hidden methods; the original run/trace/source
  guard remain in `independent-agent-11`/`native-agent-11`. The coordinator corrected descriptor names and restarted; only native12 supplies the world evidence.
- Earlier CPU failures remain: unsupported CPU-only Mesh hydration assumption, strict-preview misuse of apply-only hash, test-held Windows payload read
  handle during atomic save, and the published Prefab header/Registry identity mismatch. Tests now model explicit CPU preparation; production loading policy
  was not weakened. Private Prefab identity copying preserves the immutable source.
- Final review repaired progressive protection-cost undercount and new Prefab transaction Scene-lifetime/full-generation/whole-Undo guards, verified in
  CPU18 and built in Debug19. These fixes were not deferred to M6 and do not retroactively change native12's binary identity.
- Default64MiB history still refuses overflow without discarding prior Undo. Explicit Discard, ordinary dirty/edit-pin reload, immutable CPU publication,
  permission/save-failure behavior and separate renderer/collision readiness contracts remain in force.

## Known Follow-ups / Outcomes / Resume Protocol

A1–A7 are PASS with the scopes and honest unsupported/not_run results above. A8 Debug/review and final restoration pass; the coordinator's closing
receipt confirms final diff and local checkpoint identity. This file deliberately supplies no invented commit hash. After that recorded closure,
STOP M5:do not enter M6, auto-sync streaming or push. The overall multi-milestone Terrain plan remains active for separately authorized future work.

Keep earlier failures, raw/audited Player25, accepted Player26, native12, newer native20/21/22 and all M1–M4 binaries under their original identities.
Capture transport, numerical/pixel analysis, actual visual review and native input remain separate. Current limitations are original proxy art,
conservative AABB footprints, unsupported built-in height_query_vs_collision, Player GBV not_run and the recorded absence of a full FPS/GI/RT/performance
claim. Future native work must reacquire the serial window and complete canonical plugin layout; restored directories are not ready-to-run authorization.
