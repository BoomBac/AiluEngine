# S4 low-step source audit — 2026-12-06 HKT

Scope: narrow owned source audit and reproduction preparation requested by Integration. NOT_COMPILED / NOT_RUN. No production/shared/SDK changes,
new build, native process or Editor. Existing M3 gate and compiled0d8 binary context retain their original scope.

## Evidence and exact source

Owner baseline4f389d3c4458dedf4aeb227d03c9eb73acd55c39. Formal failed context551a1474c1c86c8efaab89c448e11fdc3980008a uses exactly the same
Physics3DWorld.cpp Git blob78a17ac0b5b040c7b53def35a2886dd0a4c9881c. Local Jolt remains clean at pinned e77f175595e64cb44218cc9d9d56fc365ad0e36a.

Evidence root `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/fixed-numerical-01`:
`low_step-step90.json`, `low_step-step150.json`, `sources-after-failed-run.json`, `receipt.json`.
Actual step90 is x0/y~0/z1.9999994. At step150 x0.77131629/y0.10383913/z1.9999994, vx0/vy-0.327, grounded/blocked true,
LowStep support, normal[0,1,0], complete nontruncated proof. Original x1±0.08 and top y0.2 remain unchanged. Receipt FAIL is retained;
Editor52496/MCP48608 exited normally with runtime restored and source bytes unchanged. This audit does not rerun or relabel that evidence.

## Static mechanism and uncertainty

- World UpdateCharacter886 unconditionally RefreshContacts(solid-only) before every ExtendedUpdate902.
- Jolt CharacterVirtual.cpp1486 RefreshContacts calls StoreActiveContacts1251, which unconditionally recomputes support via UpdateSupportingContact1072.
- WalkStairs1762 explicitly overrides mGroundState=OnGround after its secondary forward test succeeds, even if the first edge contact was steep.
- CancelVelocityTowardsSteepSlopes1357 explicitly documents why that OnGround state must survive: it skips horizontal cancellation in that state.
- ExtendedUpdate1803 runs that cancellation before actual movement; it uses default min-forward0.02m and secondary-test0.15m.
- Official CharacterVirtualTest.cpp80 uses ExtendedUpdate each step; HandleInput136 updates ground velocity without per-step RefreshContacts.
- Existing owned WallsStepsAndSlope only exercised stair travel at2m/s, with different box/capsule half-height. It does not establish this1m/s case.

This establishes an integration hazard: our unconditional refresh can overwrite Jolt's intentional stair-transition support state. It is a strong root-cause
hypothesis, not yet a demonstrated causal trace for the reported plateau. Do not tune step distances, raise tolerances, infer missed Lua input or modify SDK.

## Source-only reproduction

`Test/Physics3DCharacterSmoke.cpp`: new focused `low-step` mode, plus normal-suite coverage. Pure CPU World; no Application/Lua/graphics needed.
Exact actual boxes: floor center(0,-.5,0)/half(10,.5,8), low step(1.5,.1,2)/half(.5,.1,.6), wall(4,1.5,0)/half(.25,1.5,3),
trigger layer2(0,.9,-2.5)/half(.5,.9,.5), trigger layer3(1,.5,0)/half(.5,.5,.5). Character layer1/maskall, r.3/half.5/centerY.8,
step.3/slope45/gravity9.81/maxspeed2/jump5. Start feetY.2 is an explicit settling setup; the actual comparison is checked at settled step90 x0/y0/z2.
Both cases run60zero intent +30Z2 +60X, with X1m/s primary and X2m/s control. Every native update writes position/delta/velocity/ground state/normal/support/
blocked/contact completeness/truncation/trigger count/update count. Both CSVs and summary are closed before the aggregate strong assertion.
Primary final x1±.08/y.2±.08/z2±.08 and actual LowStep support/grounded/fullproof; control final x2 with the same tolerances and support proof.
No alternate stepping loop/solver or adjusted SDK parameters. Source-only: there are no new runtime CSVs or results yet.

## Narrow production proposal and next checkpoint

First compile/run only this focused mode in the next approved necessary batch to establish the native red and speed control. If reproduced, preserve
Jolt's completed stair-transition support across ordinary steps; refresh only for actual structural/filter/pose changes and genuine sensor-contaminated
support, keeping the existing solid-only preparation when needed and the full filter for real ExtendedUpdate/trigger evidence. Contact-proof invalidation
and support refresh are different: World::Step559 invalidates proof every step, so reusing `_contacts_current` as a refresh-needed flag cannot fix this.
Exact minimal guard/state change is pending the red trace; no production implementation is claimed. Do not simply remove solid refresh and regress the
previous sensor-side clipping/jump-support defect. Retain air-filter moving/stationary sensor, steep-slope/high-step and changed-filter proof guards.
If native reproduction does not match, stop and compare the real System/Scene bridge before any production change. All validation remains NOT_RUN.
