# S4-M2 Combat Sandbox / current review

## Purpose / scope / architecture constraints

ACTIVE / NOT_PASS. S4-M1 formal integration PASS6f0c3ecc, compiled2cde8e3a. This stage creates and verifies a real third-person game
through public APIs, independent oracle,6defect diagnoses/repairs, newprocess persistence and isolated Cook/actualPlayer. No new domain
owner or duplicate feature implementation; Physics/UI deliveries remain frozen. Animation has only the narrow S4 material follow-up.

## Progress / decisions / relevant files

M5 loaded only after M4 PASS. Cold public creator agentcombat_public_creator sees only its game project, copied public API guides and
verified MCP launcher, no Engine/Editor/Test implementation. Project T/integration-shared/s5/p began from official empty template.
Existing YBot walking cannot stand in for Attack/Hit/Death; public skeletal Patch supports events only, not invented tracks.
Official Quaternius Ultimate Animated Character Pack (CC0, originalLicense.txt) supplied Soldier_Male.fbx, SHAff250924f45de0eb447d353c7d6f665f6864bc7e828075853d8193c1e9dbadfc.
The official-linked public Drive was read through GoogleDrive connector, raw file materialized only under task artifacts. No cloud writes.
Actual cold Agent first scope PASS94calls/308checks,17takes+Mesh+Skeleton,19saved outputs,6materials/zeroexternaltexture,5real motions
with actual32joint/25nativePNG changes. Idle4.1667/Run.875/Punch.75/Hit.625/Death2.2917seconds. Final game orientation/scale NOT_VERIFIED.
See T/integration-shared/combat-sandbox/creator/first-stage-final-audit.json. Game content is publicly saved; first business/movement/Pause smokes have scoped PASS, regular Scene character visual is NOT_PASS. Full oracle/6defects/Cook/Player remain NOT_RUN.

## Background Player shared delta / validation

User requires background native acceptance. Existing Player probe had no hidden initialization option. Minimal explicit CLI suffix
`--run-probe id fresh-output --graphics hidden-compat` chooses existing Application hidden mode before initialization; old probe defaults
windowed. PlayerApp owns the launch value; no Engine/global manager/clock/render-job/skin settings changed. Generic PlayerDeliverySmoke
helper adds optional graphics_mode and CREATE_NO_WINDOW only. Actual M4 binaries archived byte-for-byte before build; original frozen
contexts remain distinct. Python AST/source diff PASS; native compilation and actual hidden Player runtime initially NOT_RUN.

## Known follow-ups / outcomes / resume

Lock prompt/source-assets/replay/acceptance before creator implements game. Provide genuine distinct source motions, inspect actual upright
model in game. Choose normal screen controls so native background Player window messages can prove real movement/attack/pause without
foreground or Editor APIs. New Actor assets must use normal handler/transactions, never raw alasset/GUID edits. Native tests only via
existing wrapper locks. Final gate stays NOT_PASS until all m5 acceptance rows have actual evidence; no generic old M6 result substitutes.


## Cold public authoring finding / thin schema bridge

Game creator could discover126tools but reflection.get_type_schema was absent; no implementation source was read. Scene/Recipe fields
were consequently not discoverable by that documented method. Existing IAutomationTypeAdapter::Describe already implements component
descriptor and reflected property schemas. Added only a ReadOnly registration in AutomationSceneService forwarding Normalize/Resolve/
Describe, bounded type_name and no extra arguments, no registry/instance/builder duplication. C# ToolCatalog dynamically exposes it, no
new server implementation. Native compilation/actual MCP discovery+positive/unknown-type/readonly-state checks are pending.
Earlier optional Player hidden entrypoint ALL_BUILD+package_player PASS39.187s at2c7e23ae, suitef590a3c9; actual Player remains NOT_RUN.
Game oracle v1 locked before creator implementation; imported first scope94/308 PASS, game-content first checkpoint INCOMPLETE while
waiting for this public schema, normal close/restore. All failures/source snapshots remain immutable.


## Regular Scene skeletal material finding / source-only follow-up

Cold creator game-authoring-02 completed actual Attack step31 -> native Damage step46 -> native ray hit2m -> Enemy75/UI.75,
movement x1.9999994m and strict Pause/Resume with blocked movement while30Session steps advanced. Both native processes exited0,
runtime restored/session absent. These are scoped numerical/business PASS on formal f0cbb088, not complete visual acceptance.
Regular GameView still omitted both Soldiers: RegisterSkeletonMesh exposes only mesh Ref/GUID, new CSkeletonMesh material arrays stay
empty; SceneRenderPreparation.cpp198 emits null material and Features/CommonPasses.cpp259/321 skips it. No Renderer fallback is added.

Candidate a67901769f2edc5ff6e8ba511395411470a4d606 adds only two shared Command paths: material Ref/GUID vector snapshots, actual weak
Scene/fullEntity/pending-delete checks and direct owning Undo. The two snapshot arrays may have different lengths; Undo preserves both
exactly. Copies are staged before mutation. Animation owner resumes only a narrow typed _material_guids descriptor and fixture, retaining
M3 source/binary context. Contract:0..64string entries, canonical nonempty Material GUID or explicit empty slot; [] clears both arrays;
all candidates validated/staged before committing either array, no implicit mesh/material mutation or new global registry.

Status SOURCE_ONLY / NOT_COMPILED / NOT_RUN. R/s4-m2-skeletal-materials-20261205-01/source-candidate.json preserves five trees, empty
indexes, prior dirty files and shared patch provenance. Next: independent S2 shared-only delivery, formal minimal increment/affected CPU,
then actual normal Scene material/animation output. Full fixed replay, six defects, blind repair, cold/Cook/actual hidden Player remain open.


Animation source3c3aa5f9db79ebd06410427ca741069bbc60e06e (parent8b8f0349) reviewed: only domain writer, existing binding fixture and3owned
documents. Staged Material candidates bind current ready publication or normal typed Load, then write both arrays. New regressions cover
later-slot invalidity,64/65slots, mismatched array lengths, empty GUID retained refs, same-GUID publication replacement, complete failed
transaction rollback and pending/fullEntity/actual Scene replacement. No original mesh assertions removed. APPROVED_SOURCE_FOR_COMBINATION;
all new native checks still NOT_RUN. Minimal batch is Editor/AnimationPreviewAutomationSmoke/package_player, not an unaffected M1/M2 rerun.


## Material repair formal build and affected CPU

Formal source2041abbe3c223c66737ce22d9158333f74114169: necessary one-batch Debug targets Editor/AnimationPreviewAutomationSmoke/package_player
PASS63.002s/exit0; actual affected adapter187/0PASS/exit0. Existing149checks retained plus38material checks. Normal AHT produced no source
delta; private remains only its two managed preset differences. Paired runtime suite50051999766eb024aecd357343aa31c48203b0c576553d4da1b8fa4069a89737.
Independent S2 shared-only7c6681eb parent3c3aa5f9 is approved in S2-S4-MATERIALS.md and R/s4-m2-skeletal-materials-20261205-01/approval.json.
No owner native rerun requested. Actual normal Scene material binding/character rendering still NOT_RUN; S4-M2 remains NOT_PASS.


## Public query discovery follow-up / not yet compiled

Actual game-authoring-02 tools/list advertised physics.query geometry as strings. Independent S1 audit found its older shared registry uses
string, while the formal root already uses kAny. The formal C# ToolCatalog default maps native any to string. Integration owns the repair:
origin/direction/half_extents use existing array metadata; rotation retains Any with the actual2Dfinite-radians/3Dunit-quaternion distinction;
C# Any emits an unconstrained schema and leaves concrete validation to the unchanged native reader. No new schema framework or reader change.
Candidate is two shared source files, NOT_COMPILED/NOT_RUN; recorded in R/s4-m2-schema-20261206-01. S1 made no source changes or native runs.
The initial material visual preflight on compiled2041/MCPd269 was blocked by an external Terrain Editor before any own native started.
Integration now uses the free task CPU window to batch the necessary schema increment and PrepareMcp; no extra Editor restart is consumed.
Next necessary source batch must validate actual tools/list and real readonly dimension-specific query/state-unchanged evidence.


## Current551a actual game findings / 2026-12-06

Necessary query metadata increment compiled551a1474c1c86c8efaab89c448e11fdc3980008a: Editor/package_player PASS27.479s; isolated PrepareMcp
PASS6.434s. Actual background creator material-authoring-01 C#schema smoke PASS: three numeric vector array schemas and uncoerced Any,
read-only hint retained. Formal StandardPBR query/type and six explicit material slots apply/readback/save PASS. Steady native frame4924 at
fixed step30 still contains no Soldier; actual image reviewed independently. Binding32/consumer1 does not establish rendered geometry.
Editor45128/MCP44780 normalexit0; all only Main.almap material writes, runtime restored/session absent. Other authored sources/oracles exact.

Source review and S2 audit identify premature GPU skin cache success before an unavailable immutable dispatch snapshot, mutation before
UAV validation and CPU/GPU version aliasing. S2 is authorized only owned SkinningSystem h/cpp source repair using existing readiness/CPU
fallback and no-initial-data allocation; no RHI/Shader/Renderer/Graph changes or global compute-off bypass. GPU regression closure pending.

Independent fixed-numerical-01 on the same formal binary: movement_wall_jump complete PASS30/60/90/150/180/201/270, native x1/x2/wall3.45,
release, jumpvy1.5665/height>.7 and landing. Next low_step FAIL at150: x.77131629 versus locked1±.08, y.103839, vx0, grounded/blocked,
supportLowStep/complete/noTrunc. Native body geometry matches the locked.2m step, actual Speed.5 and native weights.5/.5. No tolerance or
scene workaround applied. Physics owner read-only audit/proposal authorized; no SDK/solver/velocity compensation. Later cases not reached.
Editor52496/MCP48608 normalexit0/runtime restored/session absent; every authored Assets byte unchanged by failed baseline and cleanup.

R/s4-m2-game-findings-20261206-01/receipt.json links exact raw receipts/snapshots/hash evidence. Current S4-M2 remains NOT_PASS. Current
resources released; next step collect S1/S2 narrow candidates and meaningful target closure, then batch only affected Debug/native/GPU checks.


## Additional numerical/red-green scope and reviewed source batch

fixed-remaining-and-defects-02 used original compiled551a with document-only checkout7a05: combat_win, hit_lose and pause_resume numerical
oracles PASS, then enemy layer mismatch / unsatisfied legal Attack condition / missing Damage event each proved original oracle FAIL and
normal public content repair restored PASS. Actual257calls/943checks, no failed checks, Editor37224/MCP13172 normalexit0/runtime restored/
session absent. Independent audit also checks bad health100 versus repaired75, actual query misses or event/state cause, complete traces and
fresh run identities. These scoped passes do not close known character visual or low-step failures. Other Assets are byte-identical; Main
changed during the required layer Save. Original Main SHA and public geometry/repair evidence remain; exact serialization delta review is
open rather than falsely asserting byte identity. Current29Assets raw bytes archived for subsequent before/after audits.

Source-only Physics4a7c7a28 (including test preparations49351dea/1f316f39) and Animation9aec7e9c+0f879f73 are formally merged. Source review
closed pending-support/sensor isolation and staged GPU readiness/producer/version paths. Skinning callback ownership follows synchronous
Graph pass execution before command packet capture; command-local buffer overrides avoid shared shader mutation. Late-rejected selected
outputs complete the same pose through existing CPU Submit/WaitFor into the same selected backing before later consumers snapshot their
versions. CPU-upload-version backings are not GPU-written. No new clock, queue, global owner, SDK, RHI/Shader/Renderer/Graph edit.

Integration applied only25line shared MotionVectorGpuAcceptance hook, exactly matching S2 reviewed postimage. Independent S2-only origin
4d06d00560aec4b8cac8090f89bc3e4f20f7cdf3 parent0f879f737569fd9604de59429da9dd5c25985c2d contains only Test/MotionVectorGpuAcceptance.cpp;
existing target/Engine+d3d12 closure unchanged, hidden-compat set before Initialize, bounded18case actual GPU readback mode. No new target.
R/s4-m2-combined-fixes-20261206-01 records source review, exact hook and original551a raw binaries. All new build/native/GPU/raster NOT_RUN.
Next one-batch targets:Editor, Physics3DCharacterSmoke, AnimationPreviewAutomationSmoke, MotionVectorGpuAcceptance, package_player.
Direct CPU:full affected character geometry/support/sensor regressions, old unchanged Adapter/Script executables against fresh matching DLL
with exact original EXE hashes, and rebuilt187preview/material adapter. Then focused GPU readiness and only failed/new Game phases.
