# M14 External Interop Audit and Validation Map

2026-11-02. Source audit only; this document does not declare any M14 runtime test passed.
Read with `m14-rendergraph-migration.md`, `archive/m6-rendergraph-integration.md` and current `progress.md`.

## Current configuration and evidence boundaries

- `F:/AiluEngine/build/debug/CMakeCache.txt` currently has `AILU_WITH_FSR=OFF`, `AILU_WITH_STREAMLINE=OFF`,
  `AILU_WITH_OIDN_GPU=OFF`, profiler ON, and source directory equal to this checkout. Those SDK evaluations are **Not Configured**.
- M13's final Device/capture reports identify RTX 5070 / driver 32.0.16.1742 and real DXR support. This is prior-run evidence;
  M14 must collect the current adapter/capability again when running GPU tests. The read-only CIM query in this audit was unavailable in the sandbox.
- M13 raw boundary-resume artifacts exist under `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M13/2026-11-02/boundary-resume-01/`.
  Prior successful captures/DXR establish a usable procedure, not a runtime result for an M14 binary.
- D101 states: user no longer requires real menu clicks; actual Editor automation through the legacy facade, real capture/replay and restoration remain required.
  Its input preference remains applicable. `-NoWindowInput` is available in both capture and DXR runners. It does not waive any GPU/result evidence.
- Keep capture transport, replay, Debug message availability, numeric analysis and visual acceptance separate.
  RenderDoc's dummy InfoQueue is unavailable evidence. `-SkipRhiProbe -CaptureOnly` intentionally cannot establish zero Debug errors.

## Actual native handle, ownership, state and Fence paths

| Path / owning source | Native handle and owner | Entry / exit states | Completion and lifetime |
| --- | --- | --- | --- |
| Generic `CommandBuffer::RecordNativeCallback` / `D3DContext::ProcessCommand` custom packet | Borrowed `RHICommandBuffer*`; caller must retain captured owners or resolve them while valid | Callback must use the existing `RequireState` / `UavBarrier` protocol for tracked resources; raw native transitions are not automatically inferred | Packet closure survives until recording; state/native references explicitly retained by the list survive its submission Fence. After callback the graphics state cache is reset. No independent interop registry exists |
| `StreamlineSrPass::OnRecordRenderGraph` → `SuperResolution::Evaluate` → `FsrRuntime::Evaluate` | Borrowed native list and four `ID3D12Resource*`; context owns FSR runtime/device/SDK contexts; RG temp leases own transient wrappers during recording | RG declares color/depth/motion SRV and output UAV. FFX descriptors declare COMPUTE_READ input and UNORDERED_ACCESS output. Enabled SDK must return with the stated resource protocol; no `SetExternalState` recovery is issued here | Evaluation records into the same graphics list; existing Queue submit/Fence protects resources acquired by RG state requirements. FSR shutdown follows GPU idle. Current build does not execute this code |
| Same RG pass → `StreamlineSR::Evaluate` | Bridge verifies DirectX12 tag, AddRefs native resources, and caller balances Release; tag structures then borrow them through synchronous evaluate. Context owns runtime/proxy objects | Tags declare combined pixel/nonpixel SRV input and UAV output, valid until evaluate; same list is passed to tag/evaluate. No hidden second queue contract is added | Existing command resource/state retention and graphics submission Fence; runtime API calls serialized by its mutex. Teardown releases swapchain/queue/device proxies in existing order. Current build does not evaluate DLSS |
| `OidnGpuDenoiser::RecordPack` / `RecordUnpack` → `OidnGpuInteropD3D12` | Session owns shared DEFAULT UAV buffers, shared ready/done fences, Win32 exports and OIDN/CUDA imports. `SharedBuffer` wraps a COM-owning `D3DResource`; captured session/ticket owners span recording/background work | Pack input read / shared UAV write, then shared buffer COMMON before leaving DX12. Unpack waits completed done Fence, reads shared output and returns it to COMMON; preview UAV barrier follows dispatch | Ready signal emitted after DX12 batch, OIDN async wait/filter/signal done; production records a completed external wait before DX12 batch. Ticket records submission Fence. Retired session waits native pending and last graphics Fence, then drains OIDN on task pool before releasing imports/handles/resources/DLL |
| `D3DCommandBuffer::AddExternalGpuSignal` / `AddCompletedExternalGpuWait` → `D3DContext::ExecuteRHICommandBuffers` in `D3DQueue.cpp` | Each request owns `ComPtr<ID3D12Fence>` | Does not infer resource state; caller must release/import the resource using the existing tracker protocol | Completed waits precede all lists in the batch; signals follow all lists under submit lock, then Engine Fence signals. Completed-only wait precondition avoids intra-batch dependency deadlock. Post-submit callback means submitted, not GPU-completed |
| `D3DRayTracingGeometry` / `D3DRayTracingScene` and BLAS/TLAS/DispatchRays packets | Backend owns AS/scratch `D3DResource`; selected vertex/index resources and pipeline objects retained by native command | AS creation explicitly registers fixed acceleration-structure state; build/dispatch use existing tracker/UAV barriers and selected upload address | Same Queue/registry/Fence retirement; hardware capability controls execution. Static AS state tests do not replace real AS build/dispatch |
| PIX / RenderDoc facade → context capture functions | Context/device and native HWND are borrowed by tool API; capture target chooses focused Engine window or application primary window | Capture tools observe ordinary registered command lists; they do not become resource-state owners | PIX end follows all registered window Presents. Actual output file must be copied/hashed while usable, then separately replayed. EndFrame/Present and normal teardown drain remain authoritative |

### Optional SDK inspection limits

FSR declares compute-only input state while the RG read adapter historically requests combined shader-read state. No enabled FSR trace was collected here.
Do not infer a concrete state mismatch or silently change the SDK contract without an enabled-path trace and local SDK semantics.
Likewise, source ownership review is not evidence of DLSS/OIDN GPU success. Their current OFF configuration must remain visible in the final matrix.
If any becomes a required project path, configure and validate that SDK as an explicit follow-up or keep its applicable gate blocked.
The archived RG10 permits a functioning native callback to cover the generic boundary while optional SDK-specific execution is skipped.

## Minimal runnable command map

The existing executable is `F:/AiluEngine/artifacts/out/test/bin/x64/Debug/RhiValidation.exe`.
All new outputs must use a **fresh** subdirectory of `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M14/2026-11-02/`.
For the cases below use the real runner interface:

```powershell
pwsh -NoProfile -File Test/RunRhiValidation.ps1 -Executable F:/AiluEngine/artifacts/out/test/bin/x64/Debug/RhiValidation.exe `
    -OutputDirectory <fresh-F-directory> -Case <existing-case> -Seed 17 -Iterations <count> -EnableGBV
python Test/AnalyzeRhiValidation.py <fresh-F-directory>
```

The generic analyzer covers the existing graph/resize pixel outputs; case-specific newer tests require their own analyzer or assertions/report format.
Do not assume every case is accepted by that analyzer. The runner's environment query currently uses CIM; unavailable environment collection must be
reported separately from the actual process exit/GPU result or rerun with an available, authorized environment query.

| Archived case | Existing executable coverage to reuse | Remaining M14-specific assertion / limitation |
| --- | --- | --- |
| RG01 Import/read/write/export | `RG-IMPORT`, `RG-UAV` | Existing fixture has real Fill/Consume/capture and import/export identity. Add explicit Immediate↔RG shared resource and final-state checks where absent |
| RG02 same-name Native A→B | `RG-IMPORT` creates a fresh same-name owner each iteration | Existing fixture waits every iteration; does not prove old A in flight while B is imported. Need targeted in-flight identity assertion |
| RG03 repeated static read / 1000 frames | `RG-UAV -Iterations 1000`, `STATE-LIFETIME` | Current RG fixture recreates logical resources; add or identify a fixed imported/static resource loop and bounded state/descriptor measurements |
| RG04 4mip × 2array subresources | `STATE-CORRECTNESS`, `VIEW-INTEGRATION` | These cover tracker and typed-view ranges, not RG declaration of exact ranges. Need an actual RG subresource case and untouched-state/data assertions |
| RG05 UAV same / multiple lists | `RG-UAV`, `STATE-CORRECTNESS`, `CMD-WORKER`, `STATE-OVERLAY` | Preserve exact pattern and same-resource multi-list GPU checks; combine with RG→Immediate where changed |
| RG06 delayed readback/capture owner | `BUFFER-READBACK`, `CMD-POSTSUBMIT`, real capture runners | Readback completion and cancellation must not be replaced by post-submit acknowledgment |
| RG07 resize/multiwindow | `RESIZE-CHURN`, `CMD-RESIZE-STOP`, `DEVICE-INTEGRATION`, `DESC-IMGUI` | Hidden native windows prove lifecycle, not actual Editor resize/minimize/restore. Record which level is actually exercised |
| RG08 two hot reloads with in-flight old resources | `DEVICE-INTEGRATION` compiles async + creates owned PSO, binding/view tests retain descriptors | Existing Device test is not two in-flight material reloads. Need focused real snapshot/revision/descriptor correctness assertion |
| RG09 AS Build/DispatchRays | `RunRhiDxrEditor.ps1 -NoWindowInput`, then `AnalyzeRhiDxrState.py` | Must use current production shaders/binary and actual hardware; ST-AS or reflection-only library test is insufficient |
| RG10 native/SDK boundary | `CMD-WORKER` custom callbacks, `STATE-LIFETIME` external Fence case; enabled SDK-specific smoke only if configured | Explicitly record native entry/exit state, real callback GPU result and final Fence. OFF SDKs remain Not Configured |

| M14 ID | Coverage / decision |
| --- | --- |
| RG-01 | New/updated graph contract fixture: relative dimensions resolved before physical creation; canonical pool equality independent of pass clear/load/store |
| RG-02 | Archived RG01/RG05 plus actual Immediate↔RG shared resource |
| RG-03 | Archived RG02/RG07/RG10; imported swapchain and external owner/Fence |
| RG-04 | Resource-pool collision smoke, `FRAME-POOL`, `TEXTURE-POOL`, lifecycle stress; no premature reuse |
| RG-05 | Actual Editor numeric/render evidence for active Depth/GBuffer/Bloom/TAA/Cloud/Fog; single 3D screenshot is limited evidence |
| RG-06 | Real DXR runner, explicitly identify PathTracer/RTXDI paths actually used |
| RG-07 | Archived RG07/RG08; distinguish hidden lifecycle from live Editor workflow |
| RG-08 | `BIND-INTEGRATION`, sampler/legacy resource tests, current old assets; hot reload boundary where changed |
| RG-09 | OFF FSR/Streamline/OIDN_GPU = Not Configured; native boundary runtime, fresh PIX/RDC file+replay if applicable |
| RG-10 | Account for all archived RG01..10 using individual evidence rows; no aggregate PASS over missing items |
| RG-11 | 1000+ real GPU frames plus bounded active/pending resource/Fence observations. D033 previously accepted layered 100k Debug + 10k GBV; do not relabel historical 100k GBV FAIL |
| RG-12 | Full performance comparison deferred by D036 / current key-correctness instruction; preserve frozen limits and old FAIL, report any collected samples honestly |

### Existing Editor/capture interfaces

```powershell
pwsh -NoProfile -File Test/RunRhiDxrEditor.ps1 -EditorExecutable <current-Editor.exe> `
    -SceneFixtureRoot <existing-baseline-fixture> -OutputDirectory <fresh-F-directory> -NoWindowInput
python Test/AnalyzeRhiDxrState.py <session-directory>
pwsh -NoProfile -File Test/RunRhiEditorCapture.ps1 -EditorExecutable <current-Editor.exe> `
    -SceneFixtureRoot <existing-baseline-fixture> -OutputDirectory <fresh-F-directory> -Backend PIX `
    -Trigger Automation -NoWindowInput
pwsh -NoProfile -File Test/RunRhiPixReplay.ps1 -PixTool <installed-pixtool.exe> `
    -CaptureFile <actual-wpix-file> -OutputDirectory <fresh-F-replay-directory>
```

Inspect actual analyzer help/session output and installed tool paths before invoking. RenderDoc replay must separately open the produced RDC through its
available native replay API/tool; the Editor transport report deliberately leaves `ReplayVerified=false`.
The capture runner copies current Engine resources into its isolated project. The older `RunRhiEditorBaseline.ps1` does not refresh those resources itself;
ensure its input fixture already contains current Engine resources, or use the current capture/DXR fixture preparation before visual comparisons.

## Result

Final executor evidence (2026-11-03, D106): `dxr-editor-final-01` passed actual RenderThread DXR→Compute→DXR12 native frames and restoration.
`capture-pix-final-01` / `capture-renderdoc-final-01` produced real files; `replay-pix-final-01` / `replay-renderdoc-final-01` performed
native playback bound to those exact SHA256 values, exit0. The RenderDoc thumbnail was inspected. RenderDoc message evidence remains unavailable;
separate native Debug/GBV and production message evidence passed. FSR/Streamline/OIDN_GPU remain OFF / Not Configured. Details in `validation.md`.

The following describes the audit agent's source-only contribution, not the final executor's runtime result:

T14.3 source/ownership audit is complete. No build, GPU command, desktop input or external SDK evaluation was run by this audit agent.
Only this documentation file was added. The main M14 executor owns runtime validation, final evidence/version binding and acceptance decisions.
