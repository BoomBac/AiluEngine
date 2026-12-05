# S4-M2 skeletal material slots / S2 domain follow-up

## Purpose

Integration's real Combat Sandbox reported invisible ordinary Scene skeletal consumers: the public descriptor exposed only Mesh identity,
while the normal render path requires explicitly assigned material slots. Supply that missing authoring field without renderer fallback.

## Scope

Only AutomationAnimationService's CSkeletonMesh descriptor and its existing AnimationMeshBindingFixture. One additive field, no new target.
Integration owns the separate two-file SetPropertyCommand owning-vector Undo change and formal-root validation.

## Non-goals

No Renderer/Scene/Mesh/CMake/preset/shared-source edit, implicit default material, material property authoring, importer change or M3 extension.
No local build, CPU execution, Editor or MCP is authorized for this source-only checkpoint. Previously accepted M3 evidence is immutable.

## Architecture Constraints

Component owns Ref<Material> vector and persistent GUID vector independently. Preserve exact old vector lengths, null slots and retained old objects on Undo.
Mutation remains at existing Editor automation ownership boundary. Use existing typed AssetRegistry/ResourceMgr lifecycle; no CPU special case or global cache.

## Baseline

Parent owner8b8f034977707d24af3df508843c0fefbf295355, branch native-animation. Only managed presets were dirty; index empty.
M1/M2/M3 passed. M3 compiled3b6d baseline and its source/binary/465artifact freeze remain historical accepted contexts, not evidence for this new source.
Integration6f0c3ecc reports S4-M1 PASS and now directs this S4-M2 finding. Existing Inspector explicitly adds/selects slots and uses empty GUID for null Material.

## Target Outcome

Public CSkeletonMesh._material_guids accepts a complete ordered array of0..64 strings. Every nonempty string is a canonical typed Material GUID.
[] clears both vectors. An empty string is an explicit null Ref/empty GUID slot. No default material, padding, GUID inference or mesh-field mutation occurs.
Reader returns the actual persistent GUID vector, including empty strings, without normalizing a differently sized retained Ref vector.

## Relevant Files

- Editor/Src/Automation/AutomationAnimationService.cpp: domain descriptor and explicit Material include.
- Test/AnimationMeshBindingFixture.h: existing target fixture, added material checks after unchanged Mesh/bounds cases.
- Editor/Src/Inspector/MeshInspectorFields.cpp: existing explicit slot/null and owning pair semantics, read-only reference.
- Engine/Inc/Scene/Component.h and Assets/AssetRegistry.h: native ownership/publication, read-only reference.
- Editor/Inc/Automation/AutomationCommand.h and its .cpp: Integration-owned shared Undo delta, not modified here.

## Milestones

One narrow source checkpoint: implement descriptor/tests, static review and commit exact source-only SHA for Integration composition.
Subsequent shared approval/compilation/real Scene material visibility verification belong to Integration; this document does not declare them passed.

## Current Milestone

SOURCE_ONLY / NOT_COMPILED / NOT_RUN. Exact fields/64-slot/null semantics confirmed by Integration before implementation.

## Progress

Descriptor stages all GUIDs and owning Material candidates before moving either vector into the component. Wrong container/item/null/malformed/unknown/wrongtype
or65 slots reject without modifying the component. Ready typed snapshots must match current Asset object identity; otherwise ordinary typed Load is used,
then type/current Asset/published identity/readiness are rechecked. Shader draw readiness is not fabricated by assigning a typed Ref.

CPU source fixture covers invalid later slots, original complete component preservation,64 accepted/65 rejected, readback/empty slots/clear,
empty original GUID vector with nonnull Refs, mismatched vector lengths, same-GUID new Material publication retaining old Ref, failed transaction with exact
Scene/material edit/saved/dirty restoration, complete Remove/Undo and pending-delete/full-generation/different actual Scene refusal.
Materials are registered native metadata snapshots, explicitly not real shader/GPU draw evidence. Ordinary CPU Material Load must still refuse graphics.

## Decision Log

Follow the existing mesh typed-ready candidate route, without changing it. The field is bulk replacement, so caller names every intended slot explicitly.
Undo is a typed owning vector pair captured by Integration; it restores exact old vectors directly rather than resolving old GUIDs again.
Keep all prior Mesh/transaction assertions intact. No generic schema/callback framework or implicit renderer material fallback.

## Surprises & Discoveries

Public mesh assignment alone legally leaves Material vectors empty; Inspector's Add Material action is distinct. This is an exposed authoring capability gap.
The generic pre-fix GUID-array Undo cannot restore an old Material object after same-GUID publication or recover a Ref whose stored GUID was empty.
New source assertions require the Integration shared change and are not claimed to pass on the unchanged owner command implementation.

## Validation

Source inspection, touched-line160-column scan and git diff --check only. No compilation/native/test execution at this checkpoint.
The first fixture write preparation found three overlong lines before writing; final source is reformatted within the limit. No assertion was removed.
M3 Trim86/Adapter149/public/Cook passes remain exact older contexts; no new material-slot result is inferred from them.

## Known Follow-ups

Integration must deliver the narrow command snapshot provenance and validate the combined source, then real ordinary Scene Material visibility in its background E2E.
Any actual failure keeps its own label and strong component/source-revision assertions. No wider rendering, shader, FBX material import or asset API work is implied.

## Outcomes

Source-only implementation and static checks are complete; exact SHA/parent/file hashes are delivered in the task s4 material-slots source receipt.
New descriptor/fixture correctness and formal S4-M2 acceptance are not yet established by execution. Shared Undo delta is not applied here.

## Resume Protocol

Read actual AGENTS, this short follow-up and current progress. Verify actual owner HEAD/dirty/index, managed hashes and original M3 freeze.
Use exact Integration shared delivery if asked; do not import combined root files or modify shared sources. Do not build or launch native without the agreed next scope.
All future acceptance remains background CREATE_NO_WINDOW + hidden-compat + wrapper locks and exact own project/session; no stash/reset/clean/merge/push.
