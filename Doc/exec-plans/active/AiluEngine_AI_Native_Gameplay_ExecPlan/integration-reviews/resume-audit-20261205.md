# Integration resume audit · 2026-12-05 HKT

## Authorization / Current milestone

The user supplied the coordinator handoff and requested “阅读，继续担任协调工作”. Integration coordination is resumed. Physics, Animation and UI remain stopped; no owner was messaged or resumed. Gate states remain S1 M1 REVIEW_PENDING, S2 M1 FAILED_RECIPE_ORACLE, S3 M1 PASS approved_glue / M2 SOURCE_ONLY, S4 NOT_STARTED.

## Environment / Verification

Read the supplied handoff, repository AGENTS, root README/protocol/contract/progress and three owner handoffs. Fresh Git inspection:

| Tree | HEAD | State |
| --- | --- | --- |
| Integration | fddad8817f8b25aa5edaa5f38be73a851a3f9015 | Clean before this documentation update |
| integration-shared | ea56c386f884463dfa0a1cfe6a01e4d68d677306 | Managed presets and two approved UI graph files preserved |
| native-physics | 0f1202973f6b28d60ebe16b5089e9d1a91ccba13 | Managed presets and handoff/review documents preserved |
| native-animation | b84cd7cf52dfc13611c93e2eeada0bc7321e6f8d | Managed presets and handoff/progress preserved |
| native-ui | 270b7c5ad4889ab08f78b4e9bcef2dc6243b1797 | M2 source, approved shared glue and documents preserved |

All five indexes empty. Suite/four task manifests inspected; existing integration-shared PeripheralWorkspace Check PASS. All four project editor_session.json files absent. Read-only process query found no matching suite Editor/Player/MCP/cmake/MSBuild/smoke process. This is an observation, not a future resource reservation; wrapper locks remain mandatory.

No setup, build, product test, Editor, capture, source edit, commit, merge or push performed. Initial sandbox Git/CIM access failed; approved elevated read-only retry succeeded. An initial binary-path guess did not exist; hashes below were then read from actual out/editor and out/engine paths.

## Animation Recipe diagnosis

Inspected recipe-own-01/02 receipts/checks and recipe-own-02 raw final calls under native-animation/m1/local-20261204-04 in the established test artifact root.

Confirmed source defects / boundaries:

- AutomationContentService.cpp:1972-1979 creates a fresh AutomationResult failure and forwards only Recipe asset rollback_failures. Transaction command details (including state_restored and child failures) are discarded. The two rollback failure collections must not overwrite one another when corrected.
- AutomationTransaction.cpp:279-288 snapshots only Scene edit revision and resets it immediately when child Undo calls report success.
- AutomationSceneCommands.cpp:180-192 CreateEntityCommand::Undo calls Scene::RemoveObject and immediately reports success. RemoveObject queues deletion; it does not complete it.
- Scene.cpp:941-999 processes queued deletion later, then calls TouchStructure. TouchStructure increments structure and edit revisions and MarkDirty forwards to ResourceMgr::MarkAssetDirty. The latter calls linked Asset::MarkDirty. This supplies a concrete source explanation consistent with edit4→5 after rollback and continuing asset revision changes. Exact per-operation attribution of all ten asset increments has not been instrumented or proved.
- The observed negative response is command_failed with only rollback_failures:[]; subsequent real responses report edit5, asset18 and entity_count2. Full post-negative entity/property/disk comparison remains NOT_RUN. No content-restoration claim follows from count2.

Next shared repair must preserve Scene identity/lifetime, existing deferred deletion safety, unrelated pending deletions and genuine partial rollback reporting. Do not blindly flush the whole deletion queue, reset a later unrelated edit, weaken wrong-type writers, or relax the owner oracle. Establish exact completion and linked-asset revision/dirty restoration semantics first. This shared behavior also affects generic create-entity transactions and must be reviewed across consumers, not treated as an Animation-only field fix.

Minimum eventual validation: failed create/add/property transaction observed across the real deletion boundary; prior entities/properties/disk bytes and edit/asset revision/dirty state; preservation of unrelated pending work; existing partial recovery behavior; structured Recipe error propagation. Owner fixture improvements must be made by its owner after resume, with independent assertions that do not short-circuit other evidence.

## Physics freeze review

Fresh git diff faf89633908e99cca2a86152c5ca0a6b88cef112..HEAD over Engine/Editor/Tools is empty. Read production-freeze-check.json and static-batch build-fixture-only.stdout.log; the Engine compilation listed there is BuildIdentity.cpp, followed by Engine link and the changed fixture compilation. GenerateBuildIdentity.cmake embeds actual Git HEAD/dirty metadata and writes changed generated identity content.

Fresh actual binary hashes match the handoff:

- Editor.exe: 0CAD5F5155B1C4F451EA225DD6A50458223B86EC2C965B5EEF52F8E453CFABFF.
- Engine_d.dll: FF072F900FDEC05F8984C9B7A817F5F14C213EDF1043D696CC842982FAC65516.
- Historical native-tested Engine hash remains 2A013D5E27895D385561687CC85B4F164276EA0741EE492BF0946EB98E54BAE3.

Decision: retain SOURCE_EQUIVALENT_NOT_BINARY_IDENTICAL; metadata relink is supported by the log and source comparison. No full Editor/capture rerun is justified solely by this bookkeeping mismatch. This narrow freeze review does not constitute final review of all domain implementation or a new current-binary runtime PASS. S1 M1 remains REVIEW_PENDING, with generic transaction recovery implications to assess before final acceptance.

## Next step / Outcome

Coordinator takeover and initial independent audit complete. Continue the shared Recipe transaction completion/revision design and final S1 source/evidence review. Do not wake the three stopped owners without user resume authorization. Batch any eventual shared repairs and use only necessary correctness checks. Existing handoff remains the broader evidence/provenance index; this note supersedes its coordinator-stopped status only.
