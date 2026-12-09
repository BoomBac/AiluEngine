# M3 validation — Terrain Authoring & Editor

## Scope and outcome

**PASS / STOP M3 — 2026-12-06**. All A1–A8 gates below passed; source restoration and local checkpoint are recorded in the final receipt. M3 only; no M4–M6 implementation, streaming sync, reset or push.
Worktree `C:/Users/BoomBac/.codex/worktrees/terrain-m1/AiluEngine`, branch `codex/terrain-m1`. Actual starting HEAD `b5015f83f45f7d05c1cff4a882cafb5b17597fb1` preserves documentation after M2 source `dbd8130930e87b7ce971f1eee41a56a5da22db0b`.
All relative artifacts below are under **`F:/AiluEngine/TestArtifacts/Terrain/M3/20261205-01/`**. M2 sealed files are outside all build/run destinations.

## Acceptance matrix

| ID | Evidence | Result |
|---|---|---|
| A1 region | boundary/empty/outside/falloff/invalid polygon oracle | PASS CPU8297/0fail |
| A2 operations | analytic height, frozen Smooth, deterministic noise/Stamp, footprint and rejection without mutation | PASS CPU8297/0fail |
| A3 materials | height/slope/feather/ordered rule oracle, UNorm sum255/ties/inactive channels | PASS CPU8297/0fail |
| A4 transactions | actual managed publication, exact Undo/Redo, external same-bytes publication conflict, cancel/failure/budget and durable Discard | PASS transaction91 |
| A5 history | immutable-base replay/edit/disable/reorder, exact Recipe+baked save/reopen, stale/missing input refusal | PASS CPU8297 + transaction91 + native receipts |
| A6 derived | private preview, shared instances, boundary edits/skipped versions, actual render/physics; fresh Discard version | PASS GPU4175 + native09 version3 |
| A7 native | dual-theme create/sculpt/paint/UndoRedo/shared/MakeUnique/save/reopen/cancel/Play/state/layout and closing boundaries | PASS `A7-native-aggregate-final.json`; final native12/theme receipt |
| A8 build/source | Debug and key regressions; dependency/ownership/new-file/diff audit | PASS builds/source/diff/seal,20hash source restoration and local checkpoint |

## Final binary and source identity

Production18 compiled/linked Editor and Engine; test20 and paired static Player suite passed. Only `cmake --build --preset build-debug` was used.

- Final Editor **070a3c7786994cc7ac2a2c6d13884d64e1fad13a7eab128b6f994037811e2c85**.
- Final Engine **80485d559eb71043d5b9de3e681c5315c04fe4d2b4dd2597812434aa5f26c972**.
- Frozen pair `native-bin-build20/identity.json`; static eight-file suite **c28054582bed488034a3f87612f8c62ba41aa3c13161675ad5023246d5efcf74**.
- `sealed-final-04/` contains1611 production inputs, changed source snapshots, exact Editor/suite/focused-test files, theme/style JSON and manifests. Earlier seals01/02/03 are build11/13/17 candidates, preserved unchanged.
- Build identity is starting HEAD with `sourceDirty=true`; the accepted local commit is recorded externally after commit. No post-commit rebuild is implied.
- Source manifests distinguish old receipts: after build07 TerrainAuthoring differs only by terminal newlines; later Engine changes are UI routing/theme and explicit AssetEditor/Loader discard. Terrain query/render/physics algorithms remain unchanged. Latest discard/load regressions cover that owner-path change; final theme changes do not alter it.

## Actual test receipts and original identities

| Receipt | Engine SHA prefix | Result |
|---|---|---|
| `logs/cpu-authoring-final-build10.log` | 81c78dd3 | 8297 /0fail |
| `transaction-final-build16/result.json` | 30615210 | 91 PASS /exit0 |
| `load-pipeline-final-build16/result.json` | 30615210 | 1232 PASS /exit0 |
| `residency-final-build16/result.json` | 30615210 | 182 PASS /exit0 |
| `foundation-final-build16/result.json` | 30615210, paired suite8debbc52 | 105 PASS /exit0; strict source-free CPU loading, Player runtime=not_run |
| `gpu-m3-final-02/result.json` | e4fb6ac6 | 4175 PASS; 54 GBV frames/errors0 |
| `popup-routing-final-build20/result.json` | 80485d55 | 87 PASS /exit0 |
| Query/Physics/References key logs | 3ada7be2 | Query237, Jolt1534, scene refs21/prefab refs19 PASS |

These are separate binary runs, never relabeled as all final20 tests. Unaffected M2 full matrices were not repeated. No general Player runtime, performance, GI/RT or universal temporal-quality claim is made.
CPU transaction16 durable identity: `f8c538a6-7a7f-468c-b401-848c195ee57d`, baked hash10666381874686300924, Recipe530099B. Default1025² history measured33,589,489B first command and83,974,489B for two. Default64MiB explicitly rejects excess while preserving candidate/history; owner-configured128MiB retry and exact Undo pass. No silent eviction or inverse Add.
Pure CPU authoring has no Editor/Scene/RHI/Jolt/ResourceMgr/IO dependency. Runtime consumes baked data; embedded base/Stamp inputs, bounded Recipe and stable operation ordering remain authoring metadata, not another runtime authority.

## Render, collision and image evidence

GPU fixture publishes twice before any consumer frame. Both shared instances upload/record/apply latest complete immutable source; eight affected tiles rebuild and unchanged tiles reuse. Preview causes zero depth differences/no collision rebuild; commit changes118 depth pixels.
Independent oracle matches424/424 depth/color samples, maximum depth error2.56114e-9 and color error0.00187808. Root inspected the real `gpu-m3-final-02/m3-after-skipped-publications-Final.png`.
NativeValidation reports54 GBV frames/errors0/warnings265; earlier observer reports228 warnings before shutdown. Counts are distinct. Jolt key regression maximum height error1.52587891e-5m, seam1.33514404e-5m.
Native09 additionally measured saved1/c398 → temporary edit2/901 → actual Discard3/c398; render ready/uploaded/recorded and collision applied all reach3, unique B remains1/4afb. CPU publication and each derived completion are separate observations.

## Native UI, actual input and visual review

`A7-native-aggregate-final.json` is the per-case map, with each run's original Editor/Engine hashes and excluded probes. It is not a claim that all cases ran on final20.
Ordinary controls use genuine native Win32 window messages and actual widget hit routing. Continuous brush uses OS mouse/key input with owned foreground HWND/WindowFromPoint guards. Capture transport completion, numerical data, native input and decoded PNG review are separate layers. No image generation, static overlay or fabricated business state was used.

- Native03: Light/Dark129²/128m creation, sculpt/paint and exact UndoRedo/Save, shared2 and MakeUnique isolation, continuous release-once and cancellations. Normal WM_CLOSE/completed22014GBVframes/errors0; no exact exit-code receipt, so exit0 is not claimed.
- Native04: true disk reopen14/4 history and hashes, history replay private/commit/UndoRedo, scene cancellation and both original overlap-Create positions. Host/agent recovery lost PID/watcher: termination UNKNOWN, not exit0/completed GBV. Completed individual cases only.
- Native05/06: focus-independent texture confirmation and typed reference save/reopen, established Private OS strokes, strict Esc/scene/Play cancellation without release publication; disabled/focus/hover/pressed states and1280x900 scroll/layout. Exact exits0 with12771/7332GBVframes, errors0, original fixture/binary guards.
- Native07: quick2ms release then next Private stroke; real modal Delete after moving tool. Exit0/12161GBVframes/errors0. Earlier Delete attempts without a modal failed harness prerequisites; accidental isolated scene deletions were not saved.
- Native08: true disk reopen Main8entities, A c39854dcd08191ea/history42 and B4afb94e3d26bc054/history4 with Layer2 AlbedoLayer1. DefaultY70 close and separately created Light/Dark modal Delete keep8entities/selection. Exit0/658GBVframes/errors0. Actual Discard failed and later error-overlay images are excluded.
- Native09: fixed real Discard restored exact saved baked+Recipe as new revision3, derived ready/applied3, clean reopen/close and both themes. Exit0/685GBVframes/errors0. Root independently inspected Light clean and Dark history PNGs.
- Native10: dirty close in Play opens no prompt; pre-Play prompt Discard and post-stop stale prompt Save reject changed context and preserve dirty snapshot. Fresh Edit-mode Discard succeeds. Exit0/546GBVframes/errors0.
- Native11: same modal pointer/native handle/rectangle persists; Dark198/262 → Light295/360/420 → Dark450/517/585. Stable Light body remains dark with black text, actual FAIL confirmed by both agents. Exit0/691GBVframes/errors0. Raw images/receipt retained.
- Native12: final same modal1641932/rect608,86,320,130, Dark203/264 → Light296/358/418 → Dark447/511/575. Body RGB23,24,28 →247,246,242 →23,24,28; Light stable ROI difference0, Dark-return maximum delta1. Immediate/stable images readable, no recreation/residual. Discard restores revision3/c398 and all render/collision consumers reach3; unique B unchanged. Exit0/679GBVframes/errors0/warnings291, native ERROR/FATAL0, source fixture/binary guards PASS. Both agents independently inspected the actual images.

`native06 asset.save` did not publish. Native07 reimport was rejected by dirty/active edit-pin policy before type preparation; type support NOT_DETERMINED. Both native external-publication probes remain NOT_ESTABLISHED, not PASS. Mandatory A4 external conflict is proven by real CPU91 managed publication, including identical bytes; no M4 write hook was added.

## Resolved failures and implementation decisions

- Initial configure lacked new reflection output; first full AHT scan did not complete. Copying read-only M2 cache into new M3 output enabled normal incremental AHT. Source namespace declaration fixed; no manual generated edits.
- build01 ambiguous Array helper; build02 hidden HistoryBytes helper; resolved in scoped source. build04 deploy/build06 plugin relink failed because frozen Editor still used source-side output; all later builds and native work serialized. Earlier failed logs preserved.
- transaction01 duplicate-ID fixture; transaction02 real decoder omission of `_recipe_json`; fixed and durable replay passed.
- Native Create popup and default floating-tool close overlapped underlying Dock zones. Minimal real widget-stack priority fix preserves same-owner/global zones, hidden/retired/other-window and capture behavior; focused regression checks actual hover/press/capture/click with zero background activation.
- Deferred texture reset originally vanished under picker HidePopup, then required tool focus. Pending confirmation now consumes once from foreground/background updates with frozen GUID/revision/context; not a fake confirmation overlay.
- Scene/asset/Play/close cancel private sessions. Press freezes exact snapshot/GUID/revisions; down/up clear pending GPU pick. Close callbacks guard mode, GUID, scene, generation and weak session identity.
- Ordinary reload intentionally refuses dirty or edit-pinned assets. Explicit `AssetEditor::DiscardChanges` authorizes a writable current session through private Loader admission and full worker/dependency/GPU pipeline; edit/saved/next revision guards, clean-before-notify, failure retaining exact snapshot/dirty/pin. CPU91 covers malformed disk, stale session, reentry and old Undo conflict. Independent review included revision chronology and lifetime.
- Same-modal theme failure came from a stale opaque background override. Creation and SetTheme now share a source-local refresh of the active modal's current semantic surface; no recreation/movement, alpha remains1 over separate blurred backdrop. Dialog borders use dynamic Popup style. Focused87, independent source review and native12 same-popup visual round trip all PASS. The original native11 FAIL and raw artifacts remain.
- Popup test01 mistook legacy retained hover as dispatch. Tests13/14 assumed Button press sets handled although it captures without that flag; corrected to genuine event/capture/business observations. Test12 hidden enum and18/19 private-theme/void-Load API assumptions caused compile failures; corrected fixtures use existing serialization/public APIs. Original failures remain; no product behavior was weakened to pass tests.
- Native02 wrong-window capture is invalid; native04 unknown exit is retained; no failed image becomes visual PASS. Initial final11 popup startup used nonexistent project filename; correct-path retry passed.

## Source checks, preservation and stop

Hand-written staged whitespace check passes; normal AHT TerrainAssetEditor.gen.h:4 keeps generator `#endif ` trailing space, an explicit format limitation, not hand-edited or claimed as universal generated whitespace PASS. New C++ is within160 columns; three descriptive test calls are161–168 (two existing M2 calls indented under preserved branch). No added inline if/for statement. Source size/dependency and Python AST receipts are in final seal.
One AssetReferences smoke ran from checkout and touched tracked zero-byte FileAppender_log.txt. Its output was archived to new F logs and the exact empty baseline placeholder restored; archive/restoration receipts retained.
Final real plugin source roots restored with20 matching original tracked hashes (`baseline/plugin-runtime-layout-restored-final.json`); no owned process remains.1611 production inputs, four theme/style JSONs and local presets match seal (`sealed-final-04/final-drift-and-root-review.json`). Staged audit/checkpoint identity is recorded in `m3-final-acceptance.json`. CMakePresets.json and untracked CMakeUserPresets.json are local isolation configuration, excluded from commit. Plugin manifest/library canonical containment remains enforced.
Architecture, handoff and progress are updated; local checkpoint records this accepted source. **STOP M3**. Overall plan stays active; M4–M6 require new authorization.

Final acceptance record: `m3-final-acceptance.json` includes accepted_commit after the local checkpoint, original gate identities, source/binary seals and preservation checks. No push.
