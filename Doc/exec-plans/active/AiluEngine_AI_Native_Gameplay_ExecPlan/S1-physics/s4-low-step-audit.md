# S4 low-step source audit — 2026-12-06 HKT

Scope: narrow owned source audit, reproduction and subsequently approved World.cpp candidate requested by Integration. NOT_COMPILED / NOT_RUN.
Production candidate changes only World.cpp; no shared/SDK edits, build, native process or Editor. Existing M3 gate and compiled0d8 binary context retain their original scope.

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
Primary and speed control run30zero intent +60Z2 +60X, with X1m/s primary and X2m/s control. Every native update writes position/delta/velocity/ground state/normal/support/
blocked/contact completeness/truncation/trigger count/update count. All three CSVs and summary are closed before the aggregate strong assertion.
Primary final x1±.08/y.2±.08/z2±.08 and actual LowStep support/grounded/fullproof; control final x2 with the same tolerances and support proof.
The third independent World repeats1m/s with an upper-capsule sensor touching the stair transition; it requires actual sensor6 membership during ascent
and the same final position/support oracle. No alternate stepping loop/solver or adjusted SDK parameters. Source-only: there are no new runtime CSVs or results yet.

## Narrow production proposal and next checkpoint

The existing public FAIL is the red evidence; no intermediate test-only build is requested. Once Integration approves the exact production candidate,
combine the necessary build with S2 and run the focused native comparator plus directly affected regressions before the original public oracle.

Owned-only World.cpp change (Integration-approved source candidate, now implemented; NOT_COMPILED / NOT_RUN):
1. Add CharacterSlot::_support_refresh_pending independently of `_contacts_current`. Initial creation already performs a successful solid-only refresh;
   reset pending=false there, including reused slots. Failed native refresh keeps the existing failure latch/capacity/error path.
2. Existing actual body create/destroy/SetPose and changed collision-filter invalidation marks both proof stale and pending=true. Character teleport sets
   both. Ordinary World::Step only makes proof stale; it must not turn on support pending or discard the previous completed SDK stair support.
3. Pre-update refresh only when pending OR genuine sensor-contaminated SDK support: ground BodyID maps to an actual sensor, or state is neither OnGround
   nor InAir and an existing native active contact is sensor. Use the already bounded native contacts; no second event store or physics stepping loop.
   Otherwise retain the SDK completed support state. After successful solid-only refresh clear pending; keep the existing full-filter ExtendedUpdate.
   The sensor branch is essential: structural-only pending would reintroduce the older airborne sensor-side clipping at the next steep cancellation.
   A real solid stair OnGround is preserved even with unrelated sensor contacts. Do not force OnGround, mutate contacts, synthesize velocity or alter SDK.
4. Actual ExtendedUpdate still controls native end contacts/proof, pose/velocity and trigger membership. Readers remain passive and identity guarded.

Existing World::Step559 invalidates proof every step, so `_contacts_current` cannot be reused as this flag. These exact guards were approved by Integration
before implementation; runtime validation is still pending. Retain moving sensor/no-sensor and stationary gravity0/zeroXZ air proof, steep-slope/high-step,
actual geometry/filter/teleport
invalidation regressions. If the combined native result does not reproduce/resolve this failure, stop and compare the System/Scene bridge before further
production changes. No new production or runtime result is claimed; all new validation is NOT_RUN.

## Preparation correction

49351dea was NOT_COMPILED/NOT_RUN and mistakenly encoded60idle+30Z2, which would end the approach atz1. The source-only followup corrects it to the
actual30idle+60Z2+60X timing, retaining the strong step90 x0/y0/z2 prerequisite. That earlier preparation is not a valid reproduction or runtime FAIL.

## Implemented candidate / static validation

- `_support_refresh_pending` is private Impl slot state; create/reuse clears it only after the existing successful solid refresh. Existing structural,
  changed-filter and body-pose invalidations mark it; ordinary World Step passes false and only invalidates public proof. Character teleport marks it.
- Before preserving support, noninvalid ground BodyID and all bounded native contact BodyIDs are checked through existing FindId full-index-and-sequence
  equality; invalid contact IDs or unknown/stale IDs fail closed with the existing failed latch and proof false. No SDK body is accessed through a raw ID.
  InAir with no ground ID is valid; other native ground states without a valid owned ID are refused. When a real edit is pending, obsolete contacts are
  refreshed rather than accessed. Actual sensor decisions use the matched owned slot's trigger flag. No new public header/type or CMake change.
- Existing SDK scratch/capacity failure latch is retained. Refresh SDK diagnostics are checked before advancing and before clearing the pending flag.
  No SDK state setters, desired-velocity compensation, stair settings, reader changes or unbounded contact/event storage were added.
- Added native functional boundary checks in the existing target/mode: supporting floor moved away/restored, actual BodyID retirement/recreation and
  character teleport. Immediate reads must lose proof; the next real update must report the actual air/support/new identity. Existing changed/no-op
  filter, moving sensor/no-sensor, stationary zero-gravity sensor and full air-proof tests retain their original strong checks.
- Static diff/ownership/BodyID sequence/30+60+60 timing/CSV column review only. No compile, native run or new PASS. Historical public FAIL remains red.
  The earlier49351dea timing preparation was never run; the correct baseline is1f316f39. This new production candidate is not part of the old M3 approval.

## First combined runtime result / diagnostic followup

Integration formal04109434598fb6e1bf8e0752413f9a4e638078de built Editor/Native/PreviewAdapter/MotionGpu/package_player Debug PASS91.719s.
Its fresh full Character Native FAILexit1/checks1323 at unchanged `Native ExtendedUpdate walks allowed step`; flat/release/jump/ceiling passed first.
No new low-step CSV was reached, so the earlier root-cause hypothesis is not yet demonstrated/resolved. Adapter/CharacterScript were NOT_RUN.
Exact independent evidence: `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/combined-cpu-01/`
`character.stdout.log`, `character.stderr.log`, `receipt.json`; source/binary freeze `combat-sandbox/binary-context-combined-fixes.json`.
The existing stderr contains only the assertion label, no actual x/highest/support values. Retain this FAIL; do not infer which conjunct failed.

This next owner checkpoint is test-only diagnostics, NOT_COMPILED/NOT_RUN: unchanged legacy step geometry/120ticks/X2 intent/oracle, one post-update
read per tick as before, added complete120row CSV and flushed final stdout checkpoint before the original assertion. CSV includes actual position/delta/
velocity/highest/ground state/normal/support/grounded/blocked/contact proof/truncation/trigger count/update count. No additional updates or support refresh.
Only the test helper receives the existing absolute artifact directory. Production4a7c7a28 stays frozen. Root may perform the next necessary narrow
Native build/run; owner starts no build/native/Editor. Diagnose actual values before changing production again or relaxing any oracle.

## Actual diagnostic values / public discrepancy / yaw-only followup

Integration557c8adb importedf223 diagnostic and built only Native PASS10.717s. Fresh full Native FAIL1324 at the same original allowed-step assertion;
the initial passive read accounts for the extra check. Actual `stair-diagnostic-native-01/data/legacy-step-low.csv`: final x3.76629472, highest.201683983,
y~0, vx2, ground OnGround, normal(0,1,0), floor support1, full proof,120updates. Thus height>.15 passes and x>3.8 fails. Actual loss is concentrated at
steps37..42 and44..52; e.g. step37dx.007485,38dx.004733,42dx.009011 while vx2; step43dx.033333/y.106797 then continued rounded-edge ascent.
This establishes real horizontal displacement loss, not missing intent, incomplete contact proof or a fully blocked step. It does not prove which SDK
contact/stair branch caused that loss, and supports no velocity compensation, tolerance change or SDK parameter change.

Independent041094 focused Native1592 PASS:1m/s x.946473956/y.195881546,2m/s x1.95163965/y.200000122; actual nearby sensor1m/s identical to no sensor.
But real public041094 `fixed-low-step-repaired-01/low_step-step150.json` remains FAIL x.7740352154/y.1065834761, vx1, LowStep support/full proof.
The public failure and complete legacy failure remain open; focused PASS does not close either. All C paths use the same task combat-sandbox evidence root.

Static Scene audit: formal041094 and owner System.cpp share blob1a80822b819ffa10a35b28a143ff5d7ce0a0ca0c. Scene.FixedUpdate synchronizes before scripts;
System.Update synchronizes again. These calls only mutate changed bodies/config or !SamePose characters; ordinary repeated sync itself does not imply
support pending. Writeback stores actual ECS accepted pose. Identical authored masks/names and unchanged World matrices are no-ops. Repeated Initialize
with the same runtime/root/Scene does not restage owner config. Real Lua writes yaw each moving fixed step, but repeated teleport is not dynamically proven.
Current Main.almap twoAnimator root_motion_mode=0; AnimationSystem only applies root Transform deltas for kApply. TransformSystem does not modify local
poses. Actual enemy_overlap reads character_state, not native overlap query. Character state/intent facades do not synchronize; ray/overlap/cast APIs can.

Integration-approved next checkpoint adds only a fourth pure Native World: exact same geometry/config/30idle+60Z2+60X1 as the existing no-yaw case,
but fixed31 changes yaw to signed180 and fixed91 to-90 through real World::TeleportCharacter(handle,pose), using its default clear_velocity=true exactly
as the System changed-pose branch. Each call preserves the then-current native position. Quaternion components use the same double atan2/sin/cos result
converted to float as Lua; CSV records native_yaw and actual native quaternion each step. File `low-step-speed1-native-yaw.csv` distinguishes it from
`low-step-speed1.csv`; summary labels NativeYaw. NoYaw, speed2 and nearby-sensor cases retain their checks. Final x1/y.2/z2±.08 and complete LowStep support
oracle are identical; all four CSVs/summary close before the aggregate assertion. No production changes or extra updates. NOT_COMPILED / NOT_RUN.

If actual yaw cannot explain the public difference, next proposal is temporary existing-log output only at truly taken mutation/support-refresh branches,
including Worldepoch/entity/native updates, old/new pose and pending-vs-sensor reason; no new API/clock/queue/global or solver/timing change. Such logs
would be diagnostics only, never absence/PASS evidence. Do not implement them until Integration approves the exact diagnostic hunks and expected volume.

## Temporary contact diagnostic candidate — separate removable commit

Integration301219ce fresh Native yaw mode FAIL1837 directly matches the public x.774035215/y.106583476/z1.9999994 exactly. Evidence
`stair-yaw-native-01/data/low-step-summary.json` and `low-step-speed1-native-yaw.csv`. NoYaw/Yaw positions match through132; first divergence133:
NoYaw dx.0233494/y.0408423/LowStep support/normal(-.864509,.502618,0), Yaw dx.00518626/y.00459217/floor support/normal(0,1,0). The actual heading
already changed at31 and91 with no immediate position divergence. Do not expand Scene synchronization diagnostics or infer lost input.

The SDK sFillContactProperties selects a box surface normal and may replace it with a more-upward penetration contact normal; CanWalkStairs and
WalkStairs steep-contact selection consume mSurfaceNormal. CSV's aggregate ground normal cannot prove which raw contact triggered that decision.
Translated capsule construction matches official CharacterBaseTest106; changing capsule representation, canonicalizing yaw, tuning SDK step distances or
compensating speed is not justified by current evidence. A safe production semantic fix remains unproven.

Approved diagnostic-only World.cpp additions use the existing warning logger, removable before final product delivery:
- Save this call's pre-ExtendedUpdate pose/rotation/ground/requested velocity and bounded native Contact values in a local std::array[128]. No persistent
  recorder/global/queue/public API. Pre is after any actual solid support refresh; ground_before_refresh is separately recorded. No SDK state is mutated.
- Invoke the existing const public CanWalkStairs(requested_velocity) before/after the existing sole ExtendedUpdate. Do not invoke extra Update/WalkStairs.
- Emit only when pre/post has a real nondiscarded nonsensor HadCollision opposing intended XZ at dot<-.001. If native hit/record capacity is truncated,
  emit explicit truncated=true even if an opposing contact could be among missing rows. A missing/disabled log is never evidence of absence or PASS.
- TEMP_STAIR_FRAME carries existing World token/entity/update count, pending/sensor-ground/sensor-contact refresh reasons and sensor_checked flag (false
  means the pending branch did not scan sensor reasons). TEMP_STAIR_STATE labels pre/post pose, actual quaternion, full requested velocity, ground state,
  CanWalkStairs result, native/emitted counts and truncation. TEMP_STAIR_CONTACT labels stage, full BodyID index+sequence, validity/owned flag and Entity,
  actual contact/surface normals, distance, HadCollision/Discarded/Sensor. Unknown IDs are printed owned=false; never dereferenced as an SDK body.
- Hard cap128 records per phase, so at most3+128+128=259 lines per traced update, bounded by the existing native cap. Typical floor+step contacts produce
  about7..9 lines per blocked update. Native diagnostic mode below normally uses720 updates (one120step legacy World plus four150step low-step Worlds). If the old low step unexpectedly
  passes, its original high step adds120updates; the conservative840update bound is217560 lines if every update were blocked and both phases at capacity. Actual expected volume is hundreds to low thousands.
  Logging/copying is temporary diagnostic overhead, not a product feature or performance result. Root retains exact source/binary/log provenance.

Explicit temporary test-order change: new existing-target `stair-diagnostic` mode runs the unchanged legacy stair geometry/oracles first, catching and
remembering its original assertion exception; then completes all four existing low-step CSVs/summary and remembers that original exception too. It logs
both expected oracle failures and rethrows the first original exception after both groups, so expected result remains FAIL, never a synthetic PASS.
Unexpected API/allocation/SDK failures are rethrown immediately rather than continuing additional Worlds. Only this mode skips
unrelated flat/jump, wall-slide and slope groups. Normal full/air-filter/low-step modes retain their former order and assertions. The legacy height loop
itself is unchanged and still stops at its first failing original oracle. If it unexpectedly passes the low step, it also runs its original high-step check.
No new inputs, geometry, dt, speed, tolerances, SDK parameters or production algorithm. Diagnostic-only source remains NOT_COMPILED / NOT_RUN by owner;
root reviews and builds the necessary target. Remove TEMP_STAIR logging, stack snapshots and diagnostic exception deferral before final product delivery;
retain these source SHA/logs/binary contexts and all original FAILs historically.
