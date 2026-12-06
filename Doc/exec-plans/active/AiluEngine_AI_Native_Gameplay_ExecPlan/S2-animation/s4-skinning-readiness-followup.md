# S4-M2 Skinning readiness follow-up

## Purpose / scope

Integration explicitly resumes only the owned SkinningSystem readiness/cache fixes after the formal551a ordinary Soldier Scene remained invisible.
The material-slot source3c3aa5f9 and approved shared7c6681eb/application00b64d62 remain intact. This follow-up does not reopen accepted M3.

## Non-goals / architecture constraints

No Shader, RHI, Renderer, RenderGraph, CommandBuffer, CMake, presets or other-owner edits; no global compute disable, GPU wait, new owner or simulation clock.
Use the current CPU fallback and frame/Graph order. Allocation readiness, ready command recording and GPU completion are distinct.
M3 original source/binary contexts and all failed runtime/capture evidence stay frozen. All future acceptance launches must be background via the wrapper.

## Baseline / target outcome

Baseline c4a7be33d69c16a5ad1a07139fa8b055912afbe0; prior audit under native-animation/s4/skinning-readiness-audit-20261206-01.
Confirmed source defects: early successful cache marking before an unavailable dispatch; failed acquisition after stream rotation; CPU/GPU input-version alias.
Target: strict readiness before selection, distinct scheduled selection versus reusable recorded output, same-pose retry, and producer-aware cache reuse.
Runtime visibility and exact rejected-snapshot cause remain unproved; formal551a failed images/logs are not overwritten or promoted.

## Relevant files

- Engine/Inc/Animation/SkinningSystem.h
- Engine/Src/Animation/SkinningSystem.cpp
- Read-only existing GPU closure: Test/MotionVectorGpuAcceptance.cpp, Test/CMakeLists.txt:962–974.
- Read-only dependencies: Shader.cpp CaptureDispatchState; Buffer.cpp CreateSync; Renderer prepare/RecordViewGraph; SceneRayTracingProxy skin-version consumption.

## Milestones / current milestone

One narrow follow-up: SOURCE_READY / STATIC_REVIEW_PENDING; build, GPU regression and ordinary Scene visual acceptance NOT_RUN.
No broader domain extension or milestone promotion is authorized.

## Progress

- BeginFrame enables GPU only after both active variant states and owned palette/job allocation readiness pass; otherwise existing AnimationSystem CPU Submit is selected.
- Owned output/palette/job buffers use existing CreateSync allocation-only semantics. SetData retains command-local immutable upload versions.
- Acquire validates source VB/streams, required SRVs, target readiness/UAVs, palette range and supported dispatch capacity before changing selected streams/version.
- u16 CalculateDispatchNum capacity is explicitly rejected when exceeded; the old silent65535 vertex truncation is removed, with no new dispatch API.
- A selected GPU generation is reserved uniquely; ready dispatch recording commits GPU input/version reuse. An unrecorded schedule is discarded.
- Rejected recording completes the same pose through existing CPU Submit+WaitFor into the already-selected backing, preserving actual previous Ref/history.
  This commits initialized CPU output under the selected generation, never a GPU success key, and avoids an uninitialized current-frame Draw/AS consumer.
- Render consumers retain pre-Graph scheduled selection/version semantics. The selected generation is not a GPU-completion claim and is never reused after rejection.
- GPU input identity is pose handle+pose version+producer; CPU reuse requires CPU producer and its actual CPU pose snapshot.
- Repeated acquisition in the same frame does not rotate/collapse previous positions a second time; every view graph imports selected outputs, including reused results.
- CPU-upload-stamped position/normal/tangent targets are staged as fresh same-owner GPU buffers before GPU writes. Immutable CPU uploads are not cleared;
  the real previous position Ref remains history, and pure GPU frames do not allocate new outputs each frame.
- Private BeginCpuFrame still does not replace the active runtime owner. No preview source mesh/Scene mutation is introduced.

## Decision log

A reserved output generation is necessary because Renderer and RT choose VB/version before Graph recording. Simply delaying output selection until the callback
would render the wrong buffer. Rejected generations are not recycled; only the successful recording updates the committed input key and reusable flag.
Domain preflight uses public CaptureDispatchState with the two command-local override bindings. Existing cmd.SetGlobalBuffer supplies the same resources
for Dispatch's own immutable capture. The shared ComputeShader binding state is never mutated by this owner.
No actual packet acknowledgement or GPU-completion API is claimed. A demonstrated need for cross-layer packet acknowledgement requires a separate Integration IR.

## Surprises & discoveries

The existing same-frame job-handle guard must remain effective after recording; otherwise a second view could collapse current/previous positions.
The original recorded/no-jobs early return also omitted output imports in subsequent view graphs. This fix imports current selected resources for each graph.
Base kReady alone does not mean D3D PSO future ready; the virtual compilation-state query is checked as well.

## Validation

- Manual data-flow/API/state-transition audit and git diff --check: source-only. No compilation or runtime success is claimed.
- Proposed smallest GPU regression is a new skinning_readiness mode in the existing MotionVectorGpuAcceptance target, Engine+d3d12, no CMake change.
- Use its real hidden Application,4-vertex SkeletonQuad, Graph dependency and GPUBuffer ReadBack facilities; verify independent expected transformed positions.
- Cases: source-notready then same-pose retry; acquired-but-unrecorded then retry; stable pose two updates; CPU-to-GPU-to-CPU; changed pose; original VB;
  same-frame two-view/Graph history/dependencies. A deterministic shader-notready native case can use ComputeShader::Create(path,true) with normal asset publication,
  then ordinary Compile, preserving/restoring the original published asset in the isolated process. No private flag injection or fake GPU is proposed.
- Integration requested an owned body plus review-only shared hook. Test/AnimationSkinningReadinessFixture.h now contains18 finite real GPU cases;
  own s4-skinning-readiness-main.patch supplies only shared main include, hidden-compat mode initialization and normal lifecycle/cleanup branch.
- Existing shared Test/MotionVectorGpuAcceptance.cpp and Test/CMakeLists remain byte-identical; patch apply-check passed without applying it.
- Actual validation is NOT_RUN. The fixture verifies native buffers/Graph dependencies and consumer binding snapshots, not ordinary Scene raster visibility.
- No intermediate build/native is allowed.

## Known follow-ups / blockers

Integration must review/apply the shared GPU test hook through an independent shared-only source, then schedule one necessary affected batch.
The owner does not directly edit that shared main or CMake.
Exact GPU execution/readback and fresh background ordinary Soldier Idle/different-pose visual verification remain required. Bind-pose visibility is insufficient.
Shared architecture wording, if needed, remains Integration-owned; current rendering contract is history plus explicit separation of recording and completion.

## Outcomes / resume protocol

Implementation source is ready for review; BUILD_NOT_RUN / GPU_NOT_RUN / VISUAL_NOT_RUN. S4-M2 gate stays NOT_PASS.
On resume read AGENTS, this file and current progress; verify actual HEAD/index, only owned source/docs changes and unchanged managed presets/binaries/shared postimages.
Do not repeat accepted M1/M2/M3 suites or apply combinedRoot source. Continue the approved test closure only, batch before the necessary wrapper build-debug.


## Source-review followup / precise scheduling and capture boundaries

- Current-frame late failure now completes CPU skinning before later consumer snapshot capture; leaving only valid=false was insufficient.
- Application::RenderFrame:1126 directly calls RenderPipeline::Render; that CPU path reaches Renderer and RenderGraph::Execute.
- RenderGraph.cpp:1177–1209 invokes pass callbacks sequentially and only afterwards enqueues CommandBuffer packets; callbacks are not native worker jobs.
- CommandBuffer.cpp:207–211/544–548 captures the current VB binding at actual Draw recording. No other producer caches that snapshot before the pass callback.
- Native worker parallel recording consumes immutable command packets; it does not execute these feature callbacks or mutate SkinningSystem cache fields.
- RenderPipeline.cpp:170–179 joins prior worker cleanup and states cache metadata is main-thread owned; FrameCleanup:441–447 touches texture/renderer/frame slots,
  not SkinningSystem. Renderer::FrameCleanup is empty; source cache mutation stays in main Scene update and sequential Graph callback execution.
- No new locks, clocks, queues, global owner, Shader/RHI/Graph/Renderer edit or actual-packet acknowledgement is introduced.
- The fixture18case sequence includes both pre-Record and post-Record/pre-Execute genuine deferred-shader publications and checks the current selected VB,
  initialized position/normal/tangent uploads and consumer snapshot versions before the next Application frame. It then proves fresh GPU recovery.
- The explicit65535-vertex GPU capacity check is before CreateEntry. Supporting larger jobs would require a separate dispatch change and is out of scope.
