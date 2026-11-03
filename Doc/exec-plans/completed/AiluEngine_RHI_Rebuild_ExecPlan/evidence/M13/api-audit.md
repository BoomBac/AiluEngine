# M13 API / ownership / thread audit

Date: 2026-11-02. Static source audit only; this document is not runtime acceptance evidence. Production changes remain with the integrating agent. The starting worktree already contained M11/M12 changes; none were removed or attributed to M13 here.

Read scope: README, current/decision portions of progress, m13-device-context, its explicit archive/m5-rhi-boundaries reference, contracts/api-sketch sections 5–6, contracts/validation-matrix, architecture/index, rhi-dx12 and threading. No later milestone was read or implemented.

## Existing ownership and data flow

`GraphicsContext::InitGlobalContext` creates the existing RenderTexturePool, then the unique D3DContext, then command/resource/PSO/frame pools. `GraphicsContext::FinalizeGlobalContext` stops/joins the render worker and drains the GPU before releasing packet and native command pools. D3DContext destruction separately joins its PSO workers before destroying the pipeline cache, registry resources and native queue. A new Device facade must borrow this owner; creating a second global Device, registry or submit tracker would break existing ownership.

| Owned state | Current owner / important uses | Migration constraint |
| --- | --- | --- |
| Native device | D3DContext::m_device; resource factories, shader/root-signature/PSO construction and SDK bridges borrow it | A public Device facade must not expose ID3D12Device; native access remains explicit backend interop |
| DIRECT queue | D3DContext::m_commandQueue; one production submission domain | Current engine does not own independent production Copy/Compute queues; report this accurately and reject unsupported queue requests |
| Submission fence/value/event | D3DContext::_p_cmd_buffer_fence, _fence_value, _p_cmd_buffer_fence_event | Queue completion drives descriptor, upload, resource and command retirement; it is not the frame number or backbuffer index |
| Queue states and failure latch | D3DContext::_queue_state_tracker, _submission_failed | Exactly one owner. Preserve the existing overlay/commit and unfenced-execution failure semantics |
| Packet queue and recording jobs | D3DContext owns GpuCommandWorker; worker owns command groups, pending shader queue and submission index | Keep existing main/render/JobSystem handoff; a Device must not accept Material, Mesh or GfxCommand |
| Sampler/descriptors | Existing D3DDescriptorMgr singleton/cache and M1 allocator | Reuse existing handles, immutable cache and recording/fence retirement; no second sampler/view registry |
| Pipeline cache/worker | D3DContext owns D3DPipelineCache and PsoCompiler | Preserve immutable shader snapshots, single flight and shutdown before native device/cache release |
| Readback pool | D3DContext::_readback_pool | Post-submit callback captures pool lease, source COM resource and fence; JobSystem completion waits actual submission fence before mapping |
| Window contexts | D3DContext::_render_windows, protected by _render_windows_mtx | Keep per-window lifecycle; do not reduce to the primary window |
| Window backbuffer and RTV heap | RenderWindowCtx owns Ref<D3DSwapchainTexture> and CPUVisibleDescriptorAllocation; swapchain owns COM backbuffers/view cache | Unregister removes discovery immediately; physical resource destruction remains registry/fence deferred. Caller must stop/drain before retiring descriptor/window state |
| Window frame fence/index/event | Each RenderWindowCtx owns its own _fence, _fence_value[], _frame_index and _fence_event | Separate timeline from submission fence; new Queue API must not reinterpret one as the other |
| SDKs/timer/capture | D3DContext owns FsrRuntime, StreamlineRuntime and GPU timer; PIX/RDC requests are backend state | Keep backend capture/marker operations; expose service routes without duplicating native owners |

Existing submission route (`D3DContext.cpp`, ExecuteRHICommandBuffers): Close command lists → lock `_command_submit_mtx` → collect retired states → resolve initial barriers into one planned state overlay → add per-list external queue waits → mark execution started → ExecuteCommandLists → external signals → lock `_cmd_fence_mtx` and signal unique submission fence → commit planned states → MarkSubmitted/Finalize every owner → callbacks → collect completed references. Failures after execution stop later submissions and pin native ownership. Any extraction must preserve this order and the submit-then-fence mutex order.

## Complete GraphicsContext compatibility inventory

Counts below are production source call sites, not runtime frequency. Scope: Engine/Src, Editor/Src and Player C++ files; tests and D3DContext's own implementation/worker calls are excluded from the numerical column. Ambiguous same-named methods (Application, ShaderReflection, RenderGraph, DXGI, etc.) were removed by inspecting their receiver. Inline calls in headers and future callers are outside this source count. Zero callers does not authorize API removal; M15 owns compatibility cleanup.

Thread notation: M = application/main thread; R = GPU command worker (or M when RunSync is selected); J = JobSystem parallel native recording. A public reader/creator does not gain unrestricted thread safety merely because it has no explicit assertion.

| Virtual entry | External sites / example | Current execution and synchronization | Recommended responsibility / route |
| --- | --- | --- | --- |
| GetSamplerIndex(legacy desc) | 0 | D3DDescriptorMgr compatibility lookup | Device sampler adapter; retain old overload |
| GetOrCreateSampler(public desc) | 1, Material.cpp:1481 | Material authoring → existing normalized sampler cache | Device → D3DDescriptorMgr |
| GetSamplerCapabilities | 0 | Immutable descriptor-manager query | Device capability query |
| GetSamplerIndex(handle) | 1, Material.cpp:1481 | Validate owner/generation before resolving index | Device compatibility binding bridge |
| Init | 1, GraphicsContext.cpp:36 | M lifecycle, before render work | Existing owner initializes Device/Queue/services |
| Present | 1, Application.cpp:937 | M enqueues Present packet; R records/submits and presents each active window | Facade → existing worker → swapchain domain |
| EndFrame | 1, Application.cpp:935 | M enqueues offscreen end-frame; R or RunSync completes frame | Keep offscreen compatibility; no swapchain assumption |
| GetPresentCount | 3, AutomationBatchRunner | Automation observations after synchronization | Diagnostic facade; preserve actual present meaning |
| GetSwapchainCount | 3, AutomationBatchRunner | Window mutex guards container query | Swapchain/diagnostic query |
| SetMultiThreadRendering | 4, Application.cpp:123/130/366 and GraphicsContext.cpp:59 | M lifecycle starts/stops/joins worker | Existing worker service, not Queue ownership |
| RegisterWindow | 2, EngineRuntime.cpp:69; DockManager.cpp:4268 | M window lifecycle; window mutex; creates RTV allocation/swapchain/per-window fence | Swapchain/window adapter |
| UnRegisterWindow | 3, EngineRuntime.cpp:224; DockManager.cpp:1426/3835 | M lifecycle; removes discovery under window mutex; GPU drain is caller prerequisite | Swapchain/window adapter; document prerequisite |
| GetFenceValueGPU | 6, FrameResource/GpuResource/RenderPipeline/Texture/D3DCommandBuffer/DescriptorManager | Native submission fence GetCompletedValue; queried by resource/frame owners | Queue::CompletedValue |
| GetFenceValueCPU | 2, FrameResource.cpp:229; Texture.cpp:1185 | Atomic last submitted/signaled value; slots capture after final frame submissions | Queue::LastSubmittedValue |
| ExecuteCommandBuffer | 44, RenderGraph.cpp:971 plus Renderer/passes/Editor/automation | Packet ownership transfers to worker; R/J native recording then ordered submit | Keep frontend facade; never downcast packet into Device API |
| ExecuteCommandBufferSync | 5, Environment/RayTracingScene/EditorMain/AssetPreviewGenerator | Asserts M through SyncGpuResourcesForImmediateRecording; waits render frame as necessary; registry sync; immediate native recording | Frontend compatibility adapter → Queue |
| WaitForGpu | 8, GraphicsContext/EngineRuntime/EditorMain/DockManager | Submit mutex then fence mutex; signal and wait submission fence. Application.cpp:370 calls EngineRuntime, not GraphicsContext | Queue::WaitIdle; does not itself drain unconsumed packet queue |
| WaitForFence | 2, FrameResource.cpp:244; ImGuiRenderer.cpp:98 | Fence event serialized by _cmd_fence_mtx | Queue::Wait(completion value) |
| GetFrameCount | 10, FrameResource/RenderPipeline/ResourcePool/Texture/ImageCapture/bridge | Atomic render-frame count; pool released-frame tracking depends on rollover after submission | Diagnostic/frame facade, not Queue fence |
| CreateResource(no params) | 13, Skinning/Buffer/Gizmo/GpuResource/Mesh/SpriteBatcher | RenderTexture/GraphicsPSO Upload immediately; other resources transfer upload packet to worker | Device resource domain, with old packet-upload adapter |
| CreateResource(with params) | 0 outside context; no-params overload forwards internally | UploadParams ownership transfers/deletes in existing upload flow | Preserve transfer and pending registry semantics |
| CreateResourceSync(no params) | 6, Buffer/GpuResource/GraphicsPipelineStateObject/DrawerBlock | Direct upload for RT/PSO; otherwise immediate native upload + submission fence | Device compatibility creation; no alternate registry publication |
| CreateResourceSync(with params) | 0 outside context | Same path; pending resource pointer intentionally usable before registry publish | Preserve current owned pointer and upload snapshot |
| ReadBack | 1 base site, D3DBuffer.cpp:506 | Blocks actual command fence before mapping; no raw CPU-scope lifetime assumption | Transfer/readback implementation using Queue fence |
| ReadBackAsync | 2 concrete backend overload sites, D3DBuffer.cpp:514/534; base whole-buffer overload 0 | Submit callback retains source + pool lease + fence; completion callback executes J after fence | Transfer service; callback thread and buffer mapping lifetime must remain explicit |
| ProcessGpuCommand | 1, CommandBuffer.cpp:1503; two additional internal worker sites | M immediate or R/J recording; packet/resources must remain immutable during recording | Frontend decoder → D3DCommandBuffer; not Device |
| SubmitGpuCommandSync | 0 | M assert/sync path, one packet native record then Queue submission | Keep legacy frontend adapter |
| CompileShaderAsync(Shader*) | 1, FileWatcher.cpp:235 | ResourceReloadService enqueues Object* into worker queue; R EndFrame does PreProcess/Compile and referenced Material updates | Shader compiler service may own processing helper; enqueue/frame boundary remain unchanged |
| CompileShaderAsync(ComputeShader*) | 1, FileWatcher.cpp:256 | Same queue; preprocess/compile at EndFrame | Same service route |
| CompileShaderAsync(RayTracingShader*) | 1, FileWatcher.cpp:273 | Same queue; compile at EndFrame | Same service route |
| TakeCapture | 0 | PIX compatibility alias | Capture service adapter |
| TakePixCapture | 4, RenderSystem/AutomationCaptureService/EditorLayer | Main/tool request; backend performs begin/end around frame | Capture service with backend native hooks |
| TakeRenderDocCapture | 1, EditorLayer.cpp:2824 | Main/tool request; RDC API availability and active window checks | Capture service with explicit unsupported/failure reason |
| ResizeSwapChain | 3, Application.cpp:574; EngineRuntime.cpp:71; DockManager.cpp:4129 | M window event only stores packed pending dimensions under window mutex | Swapchain::RequestResize, never immediate UI-thread ResizeBuffers |
| ApplyPendingSwapChainResizes | 0 external; internal worker RunAsync/RunSync | R or M sync frame boundary: per-window GPU wait → release completed command references → resize → wait | Swapchain boundary helper; retain exact safe point |
| GetTimer | 1, Profiler.cpp:66 | Profiler borrows context-owned timer across frames | Diagnostics service; returned pointer dies with context |
| CurBackbufIndex | 2, D3DGPUTimer.cpp:77/127 | Primary-window index queried through window mutex | Diagnostic compatibility bridge; not general frame slot identity |
| TryReleaseUnusedResources | 0 | Existing context resource cleanup | Keep facade/diagnostic cleanup route |
| TotalGPUMemeryUsage | 0 | Read-only adapter/driver memory query | Diagnostics, preserve spelling for compatibility |
| ExecuteRHICommandBuffer | 1, D3DBuffer.cpp:546 | Also called by internal immediate/readback/worker routes | Queue::Submit one-list adapter |
| ExecuteRHICommandBuffers | 1, ImGuiRenderer.cpp:98 | Serialized actual submission path described above; returns precise fence for ImGui wait | Queue::Submit; existing algorithm is the implementation |
| IsHardwareRayTracingSupported | 3, RayTraceGI and AutomationCaptureService | Initialized from queried DXR tier != NONE | Device capabilities; false must prevent AS/DXR creation |
| IsInlineRayTracingSupported | 3, D3DShader/DDGI/SurfelGI | Initialized from queried DXR tier >= 1.1 | Device capabilities; false must prevent inline-ray compilation path |

FileWatcher source is a reload service, not proof of a background compile thread. Its overloads enqueue and do not compile there. The worker's EndFrame drains pending shader Objects only after all recording and submissions for that frame complete. Do not replace this with a new ThreadPool or change raw Object lifetime during this boundary refactor.

## ProcessGpuCommand boundary

Pure native command work includes clear, viewport/scissor, barrier/access conversion, copy/counter, indirect validation and the eventual D3DCommandBuffer Draw/Dispatch operations. High-level translation remains in the packet decoder: shader/vertex/index/resource handle resolution, immutable Material draw snapshots, Shader binding layouts/PSO requests, RenderTexture lookup and Readback/ImageCapture sessions. AS build and ray dispatch similarly resolve high-level geometry/shader snapshots before native recording.

The minimal defensible extraction is a named frontend translation function/helper for one or two complete cases, receiving the existing context and recording object; it need not add another virtual interface. Device methods must not accept Material*, Mesh*, RenderGraph passes or GfxCommand*. Native callbacks execute on the selected recording thread, reset graphics state cache afterwards, and remain responsible for external state declarations and retained native ownership. A callback is not permission to bypass queue state tracking or signal retirement early.

## Minimal design recommendation

1. Add one small public Device surface for immutable queried capabilities and validated resource/view/sampler/pipeline creation; reuse the existing registry handles and snapshot owners. A non-owning concrete DX12 implementation held by D3DContext is sufficient. Public headers may forward-declare resource/command objects where necessary; no DX12 SDK includes or Material/Scene/RG dependencies.
2. Add one Queue surface (Submit, WaitIdle, Wait, CompletedValue, LastSubmittedValue, Type). Route to the existing serialized submission body, not a second native queue owner/state tracker. Expose only the real graphics queue; Copy/Compute requests return explicit unsupported until implemented.
3. Use the existing D3DSwapchainTexture / RenderWindowCtx as the native swapchain owner and window adapter. RequestResize and ApplyPendingResize must remain separate. Imported backbuffer views borrow the existing RTV allocation and retain physical resources through commands; stale view handles fail after resize.
4. Shader/capture processing can use small named functions/services with retained old wrappers. Do not create a compiler pool, capture singleton, per-Draw std::function, additional map or shared mutable state. Keep timer/memory read-only queries on the compatibility facade if no second consumer requires another object.

The API sketch's five handle types are illustrative: current resource/view/sampler handles already encode owner/generation and current Ref ownership pins resources. Returning a bare newly created registry handle without retaining an owning resource would be a regression; define that ownership in the actual chosen return value. Pipeline creation must reuse existing immutable shader/root ownership, artifact keys and PsoCompiler rather than fabricate a parallel pipeline manager.

## Concrete risks found before implementation

- **Window event lifetime:** RenderWindowCtx creates `_fence_event` in RegisterWindow (D3DContext.cpp:2136 at audit time), but has no destructor/CloseHandle. Unregister/Destroy erase the context and leak the raw Win32 event. Add local RAII cleanup and validate repeated registered-window churn with process HANDLE counts. This is correctness, not postponed RSS performance.
- **Descriptor owner vs deferred swapchain:** RTV allocation belongs to RenderWindowCtx but Ref<D3DSwapchainTexture> retires through the registry. Existing dock teardown stops the render worker and WaitForGpu before unregistering. Preserve and document that precondition or make the new adapter enforce a drain; mutex protection alone does not make GPU reuse safe.
- **Resize request coalescing:** pending packed size is loaded then separately reset. Window mutex currently serializes request/application, so this is safe under that lock; do not replace it with unlocked operations without atomic exchange. Width/height are packed to 16 bits by existing code; public validation must not silently widen then truncate.
- **Native backbuffer initial state:** D3DSwapchainTexture registers each new physical backbuffer as Present. Resize clears view cache and all retained old backbuffer references before ResizeBuffers, then renews state identities. Keep this route and the present final access.
- **Queried capability failure:** existing DXR helper creates a temporary device for the selected adapter. A new DeviceCapabilities record should query the actual owned device and conservatively clear unsupported/failed fields; separate real hardware support from configured enablement. FormatCaps/SamplerCaps already exist and should be reused.

## Key correctness acceptance mapping (recommendations, not executed results)

| Gate | Minimum useful evidence |
| --- | --- |
| DEV-01/02 | Device factory uses real texture/buffer/sampler/view/graphics+compute pipeline routes; invalid descriptions, stale/foreign handles and explicit disabled features fail; Format/MSAA/DXR values compare to native CheckFeatureSupport |
| DEV-03 / BND-01/03 | Old async and sync packet entrypoints plus new Queue submission; six parallel recording batches with deterministic buffer results, monotonic exact returned submission fence, state overlay and descriptor retirement; repeat existing CMD-WORKER/CMD-POSTSUBMIT/STATE-OVERLAY/STATE-SUBMIT-FAILURE as applicable |
| DEV-04/06 / BND-06 | Real two-window register/render/present, resize while GPU gate is pending, minimize/restore/focus and unregister/re-register; stale old views rejected, original backbuffer Present state retained, no premature RTV reuse or deadlock, event handle count returns to baseline |
| DEV-05 / BND-02 | Real file-change reload for graphics, compute and ray types where supported; same artifact policy/key behavior and PSO recreation, one consumed request per enqueue, no dropped pending tasks on normal frame/shutdown |
| BND-04 | BUFFER-READBACK plus immediate caller resource release; exact expected contents and callback count = 1 after actual queue fence; retain source and readback lease through completion |
| BND-05 | Existing Editor PIX and RenderDoc menu routes plus GPU timer/markers. Available tool capture completes; unavailable tool path supplies a concrete failure reason. A service unit test alone is not an Editor menu regression test |
| DEV-07/08 / BND-07 | This compatibility inventory has a forwarding route for every old virtual entry; public Device/Queue header compile with no D3D12/DXGI headers; recursively scan include graph and disallow new Material/Scene/RG dependencies |
| DEV-09 | Debug + GPU validation, descriptor/state lifetime core cases and window/resource churn; no new messages, unbounded live resources, HANDLE leak or fence errors |
| BND-08 | Real unsupported-DXR hardware path plus supported-DXR ASBuild/DispatchRays path. CPU capability masking is useful negative coverage but cannot substitute for the supported GPU run |
| DEV-10 | Keep single observed wrapper/submit/record cost and allocation counts with exact DLL identity. Full frozen performance matrix is deferred by D036 and user key-correctness scope; do not relabel unrun comparison as PASS |

Existing M11 sky/pipeline validation failures and M12 DXR/ST-AS unverified results remain explicitly released historical limitations. They are not proof of an M13 regression and must not be silently relabeled as M13 PASS. M13's new boundary tests still require their own evidence; inaccessible supported-DXR hardware or native Editor/capture prerequisites remain BLOCKED/UNVERIFIED unless the user explicitly changes this milestone's gate.
