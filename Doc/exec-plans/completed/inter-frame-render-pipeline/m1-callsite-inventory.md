# M1 Frame Counter Callsite Inventory

Audited 2026-12-07 against master `058eebf9` plus the authorized streaming prerequisite import. This is implementation guidance, not a claim that migration or runtime validation passed.

## Frontend submission identity

| Source / consumers | Required ownership / migration |
| --- | --- |
| RenderPipeline Render, Setup, RenderCameraViews, EnsureGameViewOutput | One shared admission ID; cache work and all views use that ID. Output allocation can occur outside admission and needs explicit creation metadata. |
| Renderer SetupFrameResource, PrepareFrameViews, scene extraction, RenderView | Bind one RenderFrameContext, copy into view/pass data; do not re-read backend progress. |
| Camera PrepareRenderFrame / ProcessJitter | Propagate the already supplied frame ID into Halton jitter; retain same-frame preparation deduplication. |
| CommandBuffer material snapshots | Capture ID, slot and allocator together before passing the command buffer to joined frontend jobs. Preserve standalone preview recording outside admission. |
| FrameResourceManager NewFrame | Take explicit frontend ID for allocator epoch; retain existing CPU wait/slot/fence behavior. |
| TemporalAA, AutoExposure, VolumetricClouds/Fog, DDGI, RayTraceGI, SunVisibility, StreamlineSrPass, Surfel shader debug | Read pass context; exposure getters/PostprocessStack need explicit frame arguments. SDK callback captures ID by value. |
| RenderGraph compile/record, texture debugger, capture bridge, frontend statistics | Tag at record source and preserve in delayed callbacks; no callback-time backend lookup. |
| GraphicsContext terminal frontend stats, Worker group/BeginBackendFrame | Producing versus consuming IDs explicitly; Prelude/standalone groups have no-frame metadata until assigned at Begin. |
| EditorMain completed submission snapshot | Match RenderingStates frame identity rather than live backend progress. |

## Intentional domains / exceptions

| Source | Domain / reason retained |
| --- | --- |
| GpuResource constructor/Bind; D3D VB/IB BindSnapshot; memory diagnostics | Backend age telemetry. Bind runs on backend/jobs and cannot read Main-only producing state. Creation can be outside frames. |
| RenderTexturePool pending-fence inference | Existing backend-age/fence retirement; M2/M3 own its replacement. |
| ResourcePool GetFrameCout / ReleaseUnused | Shared frontend/backend maintenance age; keep one domain and guard subtraction. |
| FrameResourceManager FrameCleanup | Backend maintenance cadence, distinct from allocator production ID. |
| DescriptorManager stale blocks, D3DContext tracked maps, FSR Collect | Existing logic/backend age plus actual fence; audit M2/M3 rather than mechanically replacing. |
| ImageCaptureService Tick | Called by Main, Worker begin and DX12 terminal. Keep timeout progress separate from source submission ID. |
| Application/UI Widget/UIRenderer animation/layout, automation warmup/timeouts, Profiler | Logic tick, not submission ID. |
| PlayerRunProbe / EditorPickingAcceptance / AutomationSceneService reports | Backend progress observations; do not require active producing frame. |
| Surfel authoring fixture/reference result callbacks | Logic/authoring time; callbacks can occur outside render admission. |
| StreamlineSR ResolveCamera failure cache | Can be called outside frames; keep explicit progress/logic age. |
| FBX duration.GetFrameCount | Asset timecode, unrelated. |

## Discovered edge cases

- Animation preview executes real DrawMesh/ExecuteCommandBuffer in `_before_render_delegate`, before pipeline admission. Pool acquisition must support standalone commands without a bogus render ID.
- The joined UI job uses a buffer created on Main but calls MainWindowUI capture inside the job. Pass its immutable source metadata; never call a Main-only accessor there.
- ViewCaptureService Tick may read the previous output before the next admission. Capture metadata must describe the recorded source, not callback-time progress.
- Widget debug panel formerly used backend modulo 2 for a three-slot cache; corrected to the actual active slot after reading both UI design documents.
- Memory lifecycle marker zero-as-default must become an explicit invalid/optional marker if submission IDs are passed; zero is a valid frame.

## Acceptance

Re-run the inventory after migration; every remaining GetFrameCount caller must have an explicit domain. M1 cannot pass with unresolved frontend identity or lifetime callers. CPU capacity stays one and WaitForRender remains.
