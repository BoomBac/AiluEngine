# S2-M2 runtime API — implementation candidate / IR010 pending

## Purpose / Scope

Read actual native CPU animation evaluation and assert bounded value copies. No alternate controller, persistent format, runtime-control RPC or renderer capture.
M2 is IMPLEMENTING, not PASS. All runtime/build/MCP results below remain NOT_RUN until the approved shared composition is built and tested.

## Native ownership and time

AnimationSystem::ReadSnapshot(const Register&, Entity) const returns an owning AnimationRuntimeSnapshot. Owner-thread only; no loads, update/advance,
GPU/skinning wait or borrowed pointers. Evaluate completes CPU state/pose before the observer batch; visible skinning is a separate consumer.
AnimationSystem::ObserveEvents returns the existing Delegate EventView model. The owner subscribes by token and copies the completed batch before the next Update clears it.
No subscriber means no controller-condition/provenance-string collection. Normal Lua queue emission and ScriptAnimator delivery are preserved.
A retired Entity's native instance/cache is released; full Entity generation remains authoritative even if its persistent GUID is reused.

## Snapshot schema

Integration passes the actual run Scene explicitly to AutomationAnimationService::Snapshot; null has no fallback.
Arguments: entity_guids (omitted=bounded enumeration; []=none; no duplicates), max_items1..128(default64).
Envelope: source=runtime, available/reason, animators, diagnostics, truncated. Run/scene/step identity comes from the shared session wrapper, not a second clock.
Entity records include mode=controller|direct_clip, source asset GUID and bound/current revision, state/next names, parameters, actual motions/weights,
transition progress/seconds, Sprite GUID/binding, Skeleton joint/consumer/unbound counts and RootMotion evaluated/consumed/applied values.
Direct Clip names are empty and cannot satisfy a controller-state predicate.

| Field | Exact source / units |
| --- | --- |
| state_seconds / next_state_seconds | Actual AnimationInstance raw state clocks, seconds |
| motion_duration_seconds | Actual AnimationInstance duration input used for the current evaluation; each motion also reports its own resolved Clip duration |
| normalized_unwrapped / phase | Playback-scaled state time/duration; phase wraps for loop and clamps for nonloop |
| exit_normalized | Raw state_seconds/runtime duration, matching the existing exit-time predicate (separate from playback-scaled phase) |
| motions[].sample_seconds | Actual AnimationEvaluation sample time converted to Clip seconds when native input is normalized |
| motions[].weight | Actual evaluation weight, never reconstructed from elapsed time |
| evaluated_asset_revision / current_asset_revision | Captured sample revision at evaluation vs current registered revision |
| transition_observation | Only actual ordered CheckTransition/CheckCondition results; later candidates after a winner remain not evaluated |
| root_motion | Actual CPU output and explicit consumed/applied/evaluated facts; reading never consumes it |

Values are bounded:128 parameters/bindings/candidates and total condition observations,256-byte names (oversize names omitted with truncation, never split inside UTF-8) and256KiB serialized Animator collection.
Omitted/oversize data sets truncated; stale source/sample revisions, disabled/not-started/not-initialized/missing sources are explicit.
No matrix or bone-transform output is included. Invalid/unavailable/stale/truncated values cannot satisfy assertions.
Wrong-type/unknown native parameter commands are observed as diagnostics without rewriting existing control behavior.

## Domain predicates

All entry points borrow the actual Scene. Shared Gameplay wrapper validates run_id/run_instance/scene_guid/step_index and actual Scene revision before dispatch.

| type | Fields / comparison |
| --- | --- |
| animation_state | entity_guid,state,slot=current(default) or next |
| animation_parameter | entity_guid,name,value; float tolerance>=0; int/bool/trigger exact typed values |
| animation_transition | entity_guid,min,max; active transition progress within normalized0..1 |
| animation_motion_weight | entity_guid,clip_guid,value,tolerance>=0; sum actual matching sample weights |
| animation_time | entity_guid,field,min,max; explicit fields/units from the table above |
| animation_binding_valid | entity_guid,value bool(defaulttrue) |
| animation_event (shared wrapper) | entity_guid,name XOR event_id,optional clip_guid/state,min_count(default1),max_count(default128),first_step(default0)/last_step(default current) inclusive |

Domain Assert returns passed/type/actual/expected/message; invalid arguments return invalid_argument. No private state writes or RPC animation advance.
animation.inspect additionally accepts entity_guid+scene_guid instead of authored asset identity; animation.validate remains authored-only.

## Events and lifecycle

Existing Clip format stores hashed event_id and kind, not original event names. event_name_available=false is truthful;
a caller's name selector uses the existing AnimationEventNameHash, with no reverse lookup/new global name registry.
Observed messages add Clip GUID/state/key_seconds/sample_seconds/provenance_available, keeping original entity/event_id/kind and Lua rules.
The existing collector emits forward(previous,current], loop tail then head, and each key once when a delta covers at least a whole loop.
No new multi-loop duplication or cosmetic/gameplay filtering is introduced by observation.

Shared IR010 must opt in with observe_domains:[animation] at Start, preserve one earliest128/drop-new queue and sequence on every emission attempt,
expire weak run lifetime before unsubscribe/Scene retirement, and reject invalid actual Scene/full identity. Snapshot never enables historical observation.
Unknown/disabled/truncated event history cannot prove occurrence counts or absence. There is no second run recorder.

## Validation / Resume

Prepared native AnimationRuntimeSmoke and AnimationRuntimeAutomationSmoke use actual systems/handlers, independent60Hz/weight/root-motion oracles,
two replay comparison, invisible CPU Sprite/Skeleton, wrong parameter/unbound/missing faults, revision/generation/disable/unsubscribe and capacity checks.
Actual C# MCP replay still required after shared approval: gameplay.step/snapshot/assert, actual Lua events, Stop/new-run/Scene and bounded queue loss.
No build or runtime test has run at this checkpoint. Read current progress, this API and IR010; do not read M3 before M2 PASS.


## IR010 source review follow-up / still NOT_RUN

Shared new predicates require run_id/run_instance/scene_guid/step_index/scene_revision/entity_guid per assertion.
run_instance is a fresh opaque Guid every Start, including repeated caller run_id; wrapper validates and strips identity before domain dispatch.
Time units are required by shared (s or unitless) and stripped before domain Assert.
Event event_id is a canonical decimal u32 string (no JSON integer or leading zero); name remains existing hash lookup.
Prepared actual C# MCP runner copies identity from status and rejects an old run_instance after Stop/Start with identical four legacy fields.

Domain source review found three boundaries before the first compiler batch: removed/disabled/replaced current Sprite/Skeleton consumers,
dropped invalid-command diagnostics after128, and retained BlendSpace snapshots after same-GUID publication.
ReadSnapshot now revalidates current component/mesh/Skeleton ownership against evaluated binding, propagates diagnostic loss into truncated,
and compares only evaluated current/next BlendSpace snapshot identity and original bound revision against current assets.
Native and adapter fixtures include real129-command loss, component mutation between Update and Snapshot, and true PublishEditedAsset replacement
with unchanged Controller/Clips, old weight refusal and a newly bound runtime using the independent revised weight oracle.
These are prepared source/static checks only; no runtime PASS is implied. Existing control behavior, reload boundary and evaluator remain unchanged.


## Current owner validation / source2ec26656

Approved07155439 shared applied-x; independent wrapper Debug/native84/adapter55/animation16/Script13 all PASS.
Real C# MCP main363checks/134calls, full including cleanup365/135 PASS; actual runtime inspection/step/nonadvance, two replays,
11 expected negative assertions, samecaller exact stale token refusal, event ID strict schema and complete-history/lifecycle all recorded.
See m2-acceptance.md and public-mcp-audit-01.json. Final Integration gate PASS by5a3285a1; original source-only NOT_RUN sections remain historical context.
