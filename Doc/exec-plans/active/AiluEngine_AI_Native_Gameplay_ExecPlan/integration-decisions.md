# Integration Decisions

## Review context · 2026-12-04

Owner: Integration Agent. Reviewed baseline: `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`.
Request source: native-ui worktree `S3-ui/integration-request.md`, SHA256 `6b0b72f5ae871495db213a2cb643bd6ed8d2d8db39bde35b177ceab30fad4cec`.
S3 owner reports M1 in progress, not PASS. The native helper and tests are still uncommitted; the public adapter does not exist yet.
This decision approves shared-file access only as stated below; it does not accept the S3 implementation or release a milestone.
No S3 source file was changed by Integration during this review.

## S3-IR-001

Status: **APPROVED** for local validation using a **hashed temporary glue patch**. Not a shared production commit.

Patch: [approved-glue/S3-IR-001.patch](approved-glue/S3-IR-001.patch).
SHA256: `87dce0580d08f72083c86c2d2a5997b4fcaf36f79acc4b5bd75ea9a2b3cc07d4`.
The scoped `.gitattributes` keeps patch bytes LF across checkouts; standard unified-diff blank context prefixes are exempted from blank-at-EOL checks only for patch documents, not C++ sources.

Approved exact changes:

1. `Editor/Src/Launcher/EditorAppProjectHandoff.cpp`: include AutomationUIService and call its static `Register(EditorAutomationRegistry&)` after ContentService registration.
2. `Editor/Src/Assets/WidgetAuthoring.cpp`: include UI/WidgetEditing.h; only the explicit nonempty create-body validation call changes to `ValidateWidgetAuthoringJson`.
3. S3 may add `Editor/Inc/Automation/AutomationUIService.h` and `Editor/Src/Automation/AutomationUIService.cpp` in its existing allowlist. Existing Editor CONFIGURE_DEPENDS globbing discovers the source; no CMake edit/new target is approved or required by this request.

Before applying, S3 must supply the real exported native validator with the declared signature and its own actual AutomationUIService::Register implementation.
Do not add a success stub to satisfy this patch. The reviewed native declaration uses Engine types only; no Engine dependency on Editor/Automation is introduced.
The patch must not tighten legacy load, RegisterExisting, default-create semantics or ordinary asset persistence paths.

Permissions stay as proposed: ui.describe / ui.inspect_asset / ui.validate are read_only; ui.patch is destructive_write and requires expected_revision.
A patch preview must remain nonmutating, recheck revision before apply, and use a genuinely read_only method (ui.validate may accept staged operations).
Do not advertise a destructive method's preview flag as a read_only permission grant. Keep S0 save/conflict/identity and dirty-editor-copy rules.

Validation completed by Integration: source/interface/ownership review; `git apply --check` passed against both clean Integration and the current native-ui worktree.
**No compile, live registration, runtime or M1 PASS is claimed for this glue.**

S3 validation still required:

- Native WidgetAssetValidationSmoke and existing WidgetAuthoringSmoke, including rejected unknown/type/resource/Editor-only inputs without writes.
- Default creation / register_existing / existing legal authored properties and GUID preservation regressions.
- Locked private Editor public create/validate/patch/preview/dirty-conflict/save/reopen evidence, followed by current milestone build-debug.
- Record `validation_context=approved_glue`, exact patch SHA256, original shared-file diff/status, commands/exit codes and artifact paths in S3 progress/request.

Apply only in native-ui after checking the hash and `git apply --check`; do not include either shared file in S3 feature commits.
The patch remains an explicit local validation dependency until branch integration, when Integration applies the same reviewed glue after its real domain files are present.
Do not cherry-pick this approval-only documentation commit as if it implemented the native API.
If the patch fails to apply or needs any semantic change, return a revised request rather than widening its authorization.
Reverse only these owned hunks after reviewing the actual diff; never reset/clean/stash the whole worktree.

## S3-IR-002

Initial status: **NEEDS_CHANGE**. The later [patch-specific review](integration-reviews/S3-IR-002.md) now approves exact 002-A temporary glue for local validation; 002-B remains NEEDS_CHANGE. The original behavior-only request was not application authorization.
The request contains behavioral boundaries rather than an applicable implementation diff. PARALLEL_PROTOCOL section 2 requires a reviewable minimal diff and a selected commit/patch provenance.
This is not a scope reduction or permission for S3 to directly edit shared files. M1 remains blocked on this request.

Return two independently reviewable subitems (002-A / 002-B within the same request is sufficient), with proposed diff text/patch and focused test deltas.
Integration retains ownership and will review/issue the exact hashed glue or implement a coordinated shared commit. Proposed diff text may be prepared without modifying shared files.

### 002-A · Scene HUD binding

Use `scene.set_hud` at the existing Automation write/transaction boundary; do not add it to AutomationUIService or make a parallel command manager.
Lock the proposed schema for the next diff:

- Permission safe_write, authored Edit mode only, main thread.
- Required `scene_guid` and nonnegative integer `expected_scene_revision`.
- Exactly one of a nonempty canonical `widget_asset_guid`, or `clear:true`; reject null/ambiguous/unknown arguments. `clear:false` requires the GUID.
- Return `scene_guid`, `before_widget_asset_guid`, `widget_asset_guid`, `scene_revision`, `changed`. Saving remains the separate existing scene.save operation.
- Reject Play/Simulate, transient/unregistered scene, wrong active scene identity, stale revision, missing/non-Widget assets.
- Execute through EditorCommandManager/IEditorCommand; command lifetime binds the original authored Scene instance as well as its asset GUID. Re-resolve/check on Execute/Undo/Redo; do not redirect to a different Scene or reloaded instance with the same GUID.
- A real mutation uses existing SetGameUIAssetGuid + MarkEdited and one undo entry. A no-op changes neither revision nor undo history. Preview must not mutate either.

Show the operation builder/transaction path if the method participates in preview/apply_transaction; otherwise clearly identify the existing managed-command path used by its handler.
Tests must cover set/clear, undo/redo, no-op, stale revision, wrong/missing asset, Play/Simulate rejection, scene switch/reload lifetime rejection and save/reopen.
An existing API is acceptable only if its actual schema and these behaviors are demonstrated; none was found in the reviewed baseline.

### 002-B · Persisted brush dependency closure

The actual owning file is `Engine/Src/BuildPipeline/BuildAssetGraph.cpp`, function CollectWidgetElementReferences.
The current collector reads only direct element `_texture_guid`; actual persisted brush GUIDs also exist in UI style overrides and ProgressBar `_fill` / `_background`.
Element `_guid` is identity, not an asset dependency.

- Limit traversal to real serialized style/brush properties from UI/Style/UIStyles.h, UIStyleBasic.h and Basic.h, plus the existing child-tree walk.
- Include nested persisted UIBrush `_texture_guid` under `_style_override` and the ProgressBar brushes. Preserve precise origin_field paths and existing direct Image behavior.
- Do not recursively scan the entire document, arbitrary metadata, `_guid`, Lua text or invent a font-asset field. Do not mutate the document while collecting.
- State explicitly whether masked/inactive but persisted brush references are conservatively collected; keep that rule consistent and tested.
- Extend existing Test/BuildAssetGraphSmoke.cpp with a texture reachable only through a style brush and another through a ProgressBar brush, their origin paths, missing brush texture failure and no false element/metadata GUID dependency.
- Use distinct fixture asset GUIDs so direct Image reachability cannot accidentally satisfy the new tests. Preserve unchanged legacy collection/hash behavior outside the new fields.

The next approval must identify its exact file list and patch hash or shared commit. Source-audit confirmation of the gap is not a runtime/build PASS.

## Next handoff

S3 may finish its real native validator/adapter and use the approved 001 patch for local validation now.
S3 should update its currently stale progress.md from NOT_STARTED to its actual M1 state, cite this decision, retain failures and submit the concrete 002-A/B proposal.
No M2 advance until all M1 acceptance checks and both shared dependencies have passed in the recorded validation context.

### S3 owner follow-up received

The owner now reports AutomationUIService implemented in its allowlist and Editor Debug compiled, plus native validation smoke 97 checks. These are owner reports, not Integration verification or M1 acceptance. The real symbols satisfy 001 application prerequisites once S3 confirms its local definitions; the approved patch itself is unchanged. S3 also confirmed it will only apply explicitly hashed shared glue for 002. The schema and boundaries above answer that coordination request; 002 still needs an applicable diff before any shared application approval.

## Latest S3 patch decisions

See [integration-reviews/S3-IR-002.md](integration-reviews/S3-IR-002.md): 002-A APPROVED exact temporary glue for local validation; 002-B NEEDS_CHANGE because Button states have no serialized _foreground. No M1 PASS. S1/S2 owner requests have also arrived and are under separate review; no approval is implied by receipt.

## Current decision index · handoff round

- [S1 M1](integration-reviews/S1-M1.md): 001 conditional APPROVED scope; 002/003 NEEDS_CHANGE; no application/shared SHA yet.
- [S2 M1](integration-reviews/S2-M1.md): 001 conditional APPROVED scope; 002/003 NEEDS_CHANGE; shared-commit route, no supplied SHA yet.
- [S3 002](integration-reviews/S3-IR-002.md): A and revised B now APPROVED exact temporary glue for local validation only; original B hash remains rejected. 001 approval unchanged.
- No domain M1 is PASS. Earlier decisions in this log are historical when explicitly superseded by the patch-specific reviews.