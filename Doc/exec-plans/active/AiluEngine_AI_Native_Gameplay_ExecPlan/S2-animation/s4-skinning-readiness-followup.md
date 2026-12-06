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
- A selected GPU generation is reserved uniquely but not committed to reusable output until ready dispatch recording. Unrecorded/rejected schedules are discarded.
- Render consumers retain pre-Graph scheduled selection/version semantics. The selected generation is not a GPU-completion claim and is never reused after rejection.
- GPU input identity is pose handle+pose version+producer; CPU reuse requires CPU producer and its actual CPU pose snapshot.
- Repeated acquisition in the same frame does not rotate/collapse previous positions a second time; every view graph imports selected outputs, including reused results.
- Private BeginCpuFrame still does not replace the active runtime owner. No preview source mesh/Scene mutation is introduced.

## Decision log

A reserved output generation is necessary because Renderer and RT choose VB/version before Graph recording. Simply delaying output selection until the callback
would render the wrong buffer. Rejected generations are not recycled; only the successful recording updates the committed input key and reusable flag.
Domain preflight uses public CaptureDispatchState with the pass's same sequential bindings, then existing CommandBuffer Dispatch captures its own snapshot.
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
- Test source ownership/closure approval is pending; Test and CMake remain unchanged. No intermediate build/native is allowed.

## Known follow-ups / blockers

Integration must approve the existing shared GPU test's narrow mode before it is edited, then review the combined source and schedule one necessary affected batch.
Exact GPU execution/readback and fresh background ordinary Soldier Idle/different-pose visual verification remain required. Bind-pose visibility is insufficient.
Shared architecture wording, if needed, remains Integration-owned; current rendering contract is history plus explicit separation of recording and completion.

## Outcomes / resume protocol

Implementation source is ready for review; BUILD_NOT_RUN / GPU_NOT_RUN / VISUAL_NOT_RUN. S4-M2 gate stays NOT_PASS.
On resume read AGENTS, this file and current progress; verify actual HEAD/index, only owned source/docs changes and unchanged managed presets/binaries/shared postimages.
Do not repeat accepted M1/M2/M3 suites or apply combinedRoot source. Continue the approved test closure only, batch before the necessary wrapper build-debug.
