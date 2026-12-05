# S3 M2 frozen delivery review · 2026-12-05

## Decision · NEEDS_CHANGE

Reviewed domain f296738c384e2ef9ff689dfd69db0f495c7a2ab5, parent270b7c5a, approved_glue. M3 remains held.
Independent evidence review matched22 owned sources,19 shared,7 binaries,10 frozen receipts; commit paths exactly22. Seven approved patches/93hunks reconstruct19
shared files with no extra edits. public03 remains overallFAIL; only declared passed phases are reused in05 with source/host-only transition qualifications.
Current observation235, public05 naturalexit0/runtime/session restoration, actual input and associated/legacy capture, preview lifecycle cancel/recapture limits are
valid evidence. Build05 is four related build-debug targets, not a new default full build. Current status stays NEEDS_CHANGE for the actual source findings below.

## Required repairs, one batched validation

1. AutomationUIService.cpp around1181 compares only cached GameplayRunStatus.scene_revision. Real UI/Lua Scene mutation without a fixed step can leave this stale.
   Assert against actual validated RuntimeScene EditRevision. Integration IR006 corrects public status/snapshot and generic value_within(scene_revision) projection.
   Real click callback changes Scene while step stays fixed: old revision rejected; refreshed public status/snapshot token accepted. Do not advance a step to hide it.
2. AutomationUIPreviewService.cpp around358 accepts rawPNG up to16MiB then Base64+metadata exceeds native pipe16MiB. Bound the fully serialized response including
   envelope/metadata, return artifact_too_large while preserving connection, and cover encoded-size boundary. Existing small image receipts remain reusable.
3. GameUI.cpp around2562 rechecks handle/element after Down but not active Scene instance. Synchronous Down callback can OpenScene/ExitPlay before nextTick destroys
   oldHUD; Up/click can reach oldWidget. Revalidate original Widget/fullhandle/ownerScene/capture, cancel only the old target capture and never redirect.
   Native Down callback switches actualScene without interveningTick: no old/newClick, capture clean and receipt notclicked. Ordinary deferred ownership stays intact.

## IR006 · APPROVED exact temporary glue for local validation

File approved-glue/S3-IR-006.patch, SHA256 d6e473a1efe5b837c225acae064e205039cda955a0888ebc36156306ea66376d.
One shared file AutomationGameplayService.cpp, base f296738c plus existing seven patches; rawbase a42fd6d549886558fc29a29532f48da4ff01379d496f8c04e75c25170cc5c73b.
BuildStatus uses actual validated RuntimeScene revision if active/current; historical cached revision remains for inactive/ended/no-currentScene.
The same source is used for generic value_within(scene_revision). No step/frame/UI mutation or new registry/state is introduced.
Artifact-only index apply-check and added160-column checks PASS; owner source unchanged. No build/runtime by Integration yet.
Receipt F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s3-ir006-20261205-01/receipt.json.
Owner applies exact committed blob/hash, recordsprovenance, excludes shared hunk. This is an eighth patch on the existing19 sharedpaths, not a domain commit.
Finish all three related domain fixes/fixtures/static review, then one necessary affected target batch after S2 CPU release and only new correctness checks.
Reuse unaffected PNG/theme/MCP phases with exact scope; do not repeat fullM1/defaultDebug/multi-resolutioncapture merely for the review.

## Evidence qualifications

Native point probes prove GameUI-layer reachability, not arbitrary Editor-window occlusion. Before-host source hashes are reverse-patch reconstruction, not an
independent old-binary freeze. Three generatedheaders contain only corresponding line-macro changes; Widget has actual build03 AHT logging, Basic/Container lack
independent complete generation logs (first build01log empty). These are recorded provenance limits, not proof of hand editing or cause for blind full rebuild.
Owner's original PNG/visual observations stay separate from this review's hash/dimension/manifest checks. No new independent visual inspection claimed.


### Oversized-response fixture boundary

Approved only for a fresh private run: preserve the original completed native PNG bytes/hash and manifest, losslessly reencode to a large valid PNG for the read-boundary
case, prove identical decodedRGBA, record the variant hash/size, and restore the original path/hash afterward. Existing03/05 artifacts remain untouched.
This tests serialized-response limits and connection survival; it does not prove native PNG compression, new rendering quality or additional visual acceptance.
Native Down Scene-switch fix must also avoid Widget::OnEvent overwriting a capture deliberately changed by the Down callback; owner may fix that narrow owned path
and test both oldcapture cleanup and preservation of a new callback-owned capture, without new global capture machinery.


## Repair checkpoint review · 0db781a1

All three production findings closed at source review: actualScene revision, full serialized response budget, and Down callback Scene/capture identity protection.
Native32 focused checks PASS; current source/binary/IR006 and public revision/PNG-budget/restoration receipts verified. Existing passed phases remain reusable.
One evidence wording gap remains before final gate: RpcClient.Call opens a new pipe per request, so publicReview01 proves the same client can call again,
not that the same OS pipe connection survives the error. Owner will perform only a fresh budget-only session with two requests over one open handle,
retain current production freeze, and supply a test-only followup/receipt. No extra compilation or full-phase replay is required. M2 final gate pending this precise check.


## Final gate · M2 PASS (approved_glue) · 2026-12-05

Accepted domain repair0db781a16188aad0120eddb7a6076d5c9927a90d plus test-only followup29044653c17dceb7a342f338e312dffd015e6881.
All three required findings close at independent source review and focused evidence: actualScene revision with fixedstep unchanged; full encoded-response budget;
Down callbacks switching actualScene without Tick, with original capture cancellation and preservation of new callback-owned capture.
Current22 owned,19 shared,8 approvedpatches,7 binary hashes and new receipts match. Followup290 changes only the Python test driver; remaining21 owned/source,
allproduction/shared/binary hashes remain exactly the0db repairfreeze. No extra product compilation occurred for the final pipe evidence.

Native review32/32 PASS and relevant Editor/ObservationDebug link, publicreview01 actual Lua Scene mutation6→7 with step fixed, oldtoken reject/newtoken success,
generic statusassert and encodedbudget/losslessoriginalrestoration all pass. Budget-pipe02 proves two requests900000001/2 on one open OS handle616:
first returns structured artifact_too_large, second preview_inspect succeeds without closing/reopening. Driver source explicitly owns one handle; responses correlate IDs.
PID41728 naturalexit0/runtime restored/session absent. This closes the prior same-client versus same-connection evidence distinction, without rewriting oldreceipt.

Owner evidence: native-ui/m2-review-freeze-20261205-01 and m2-review-budget-pipe-20261205-02/{followup-freeze,persistent-pipe,report}.json.
Integration independent receipt F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s3-m2-final-review-20261205-01/receipt.json.
Initial frozen235/layout profiles/stale/route/defaultobserver/queue, realMCP/threePNG/B1/physicalinput, associated+legacycapture and preview cancel/recapture evidence
remain valid in their stated contexts. No blanket replay was needed for these scoped repairs; old compile/runtime failures remain visible.

Preserve all previously documented qualifiers: nativepointprobe is not full Editorocclusion; lossless largePNG is reader input not nativecompression/visual proof;
old beforehost SHA is reconstructed; Basic/Container AHT logs incomplete rather than invented; this review did not repeat visual inspection.
**S3 M2 PASS, validation_context=approved_glue.** Owner may proceed to its M3 as explicitly requested by the user, with new shared requests still Integration-owned.
Keep all19shared hunks out of domaincommits and preserve8patch provenance. No clean-head integration, jointCook/Player/E2E or S4 PASS is implied.

## Shared run identity and safe-point correction · 2026-12-05

Confirmed source defect: caller-supplied run_id can be reused after Stop, while the next clone can have the same Scene GUID, step and edit revision.
The old four-field token is therefore insufficient. Preserve caller run_id (legacy MCP/E2E capture checks depend on it), add status.run_instance as a
fresh opaque Guid string for every Start. New domain assertions and physics.query must require it; shared adapters strip it before domain calls.
No ID-history registry. Legacy assertions and original run_id/capture fields retain their behavior; status/capture gain only additive identity metadata.

New domain observation also rejects IsStepInProgress(): a PrePhysics/input callback can otherwise read last SDK state under an already incremented step.
Session RuntimeScene remains usable by internal value-recording callbacks. Tick rejects recursive entry; RAII covers manual stepping; Stop does not clear
that guard early. Start and service HandleStart reject a restart from the old step stack before input installation. No implicit Synchronize/Step.

Required focused regressions: same caller run_id Stop/Start with equal old four fields rejects the old run_instance; fresh instance passes;
actual PrePhysics/input callback sees new domain reads not_ready, and ordinary completed-step reads remain available.
Original UI M2 PASS evidence is retained, but this new shared correctness addendum is NEEDS_SHARED_IDENTITY_FIX until its focused closure.
Existing M3 source is preserved; one combined build is allowed, but M3 runtime/Cook/Player acceptance waits for this M2 correction.

## Final identity addendum gate · 2026-12-05 · PASS (approved_glue)

Accept domain checkpoint14eecf43a50efa972b826edfb49bac033942e4aa with exact IR008/IR009 and the frozen11patch/21shared context.
Independent review verified all30owned/21shared/11patch/5binary/3receipt hashes; the later progress-only update is separately documented, not product drift.
Native17 actual on_fixed_update checks prove the step guard and completed-step restoration; the legacy native Snapshot success is explicitly not a safe UI projection.
Real MCP repeats the same caller ID/Scene/revision5/step0: new instance succeeds, old instance rejects assertion/interaction without click. Two completed capture jobs
retain different run_instance values; the old completed metadata and PNG bytes remain unchanged after restart. Public Editor naturalexit0, Scene Undo/save bytes and runtime restore passed.
The native report is emitted after Application finalization; owner wrapper/native exit0 is recorded. No unchanged235/32/visual matrix was replayed.

Pending capture across restart is still NOT_VERIFIED dynamically for this increment. The existing weak_run invalidation path is unchanged and the new instance/step
checks only add conjunctions; source review plus completed capture identity checks are the minimum sufficient closure here, not a claim of new pending-job runtime PASS.
Engine/Editor include frozen M3 dirty production source: this is exact tested context, not clean-HEAD or M3 acceptance. Original M2 passes retain their original context.

Current M2 identity addendum is CLOSED/PASS; the user already authorized M3 after M2 PASS, so that domain may continue M3 under its existing ownership/resource rules.
Integration itself is stopping at the user's request; this gate records review already completed before handoff, with no additional build/test.
Independent receipt: `F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s3-m2-identity-final-review-20261205-01/receipt.json`.
