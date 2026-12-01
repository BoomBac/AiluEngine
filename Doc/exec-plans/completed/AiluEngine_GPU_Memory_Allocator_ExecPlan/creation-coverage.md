# M0 — Native creation coverage

## Evidence boundary

Source audit against frozen local master **17ace692e590b3c982005f475f66cbe7621e4f8e** (2026-11-30), in isolated branch codex/gpu-memory-allocator.
The user checkout's uncommitted allocator, render-scratch, diagnostics and UI changes are not part of this baseline.
All facts below are **SOURCE** unless explicitly labeled **EXPECTED**. Test names are existing entry points, not claims that they ran or passed.
Actual baseline execution and adapter/capability data belong to baseline.md and the external M0 artifacts.

Audit searches covered tracked Engine/Editor/Player source outside Engine/Ext, with a separate Test inventory:
CreateCommittedResource (including version suffixes), CreatePlacedResource, CreateReservedResource, CreateHeap, CreateCommittedBuffer/Texture,
GetBuffer, Create/OpenSharedHandle, direct native output addresses and D3DResource adoption.
There are no production CreateHeap, CreatePlacedResource or CreateReservedResource calls at the frozen HEAD.
CreateDescriptorHeap and CreateQueryHeap create descriptor/query objects; they are not GPU physical resource heaps and are outside the proposed allocator.

## Reading the tables

D = DEFAULT heap, U = UPLOAD heap, R = READBACK heap; heap flags are NONE unless specified.
COMMON, GENERIC_READ, COPY_DEST and AS name native initial states. Native resource flags are stated separately.
Map=yes means the current path intentionally maps the resource; it does not imply any new public mapping permission.
"Eligible" is **EXPECTED M4 scope**, not an implemented placed-resource path.
The successful factory returns one native COM reference. Resource publication remains the existing GpuResourceRegistry/CreateResourceSync protocol.
Ordinary recording flows through D3DCommandBuffer and D3DContext::SubmitCommandBuffersImpl on the production DIRECT queue
(Engine/Src/RHI/DX12/D3DQueue.cpp:72). CPU frame, GPU frame and submission fence remain distinct.

## Common factories and ordinary production resources

| Native creation / exact source seam | Native description, heap / initial state / map / optimized clear | Owner and native identity | Recording / submission; proposed coverage | Existing regression entry points |
|---|---|---|---|---|
| D3DBufferFactory.cpp:5–68, CreateCommittedBuffer | Buffer, ROW_MAJOR, 1 subresource. D/U/R from EMemoryUsage; COMMON/GENERIC_READ/COPY_DEST. AS is D+AS state. Storage/AS add ALLOW_UNORDERED_ACCESS. No optimized clear. CPU paths map; ordinary D does not. | Factory has no lasting ownership. It validates BufferDesc, device address limits, allocation size and AS capabilities, then returns COM. | **Eligible only ordinary kGpuOnly buffers**. Preserve validation, HRESULT/error, requested vs allocated byte distinction. AS/U/R remain committed. | RhiBufferTypesSmoke.cpp, RhiBufferDx12Smoke.cpp, RhiBufferLegacySmoke.cpp; BUFFER-READBACK / BUFFER-DYNAMIC |
| D3DGPUBuffer base resource, D3DBuffer.cpp:135–145,319–367 | Above factory. kGpuOnly storage/SRV/vertex/index/indirect/copy/uniform combinations remain as validated. Initial upload uses UploadDataToBuffer. | _p_d3d_res is a D3DResource constructed from a successful replacement, with fresh ResourceStateId. Views cleared after allocation succeeds; each re-upload is a new native version. Bindless descriptors own native references. | **Eligible** for ordinary D; RequireState/RetainResource and recorded view snapshots retain selected native versions. Do not attach one allocation only to the logical GPUBuffer. | BUFFER-READBACK, VIEW-INTEGRATION, BIND-INTEGRATION, DESC-BINDLESS, STATE-LIFETIME |
| Legacy append/counter/indirect counter, D3DBuffer.cpp:340–348 | Separate 4-byte requested storage/copy-source/copy-destination/indirect D buffer, UAV flag, COMMON, no map/clear; initialized by upload. | _counter_buffer has its own D3DResource/StateId and native COM. View entries also snapshot external counters (235–286). Native counter cannot share the parent's allocation identity. | **Eligible as an independent allocation**. Counter uploads, indirect/UAV state and typed views retain its exact version. | RhiBufferReadbackValidation.h:293–335 checks separate native/StateId and values; RhiViewIntegrationValidation.h:310 onward checks external counter/version lifetime |
| Legacy static vertex streams, D3DBuffer.cpp:622–675 | One D buffer per nonempty static stream, vertex/copy-source/copy-destination plus optional SRV, COMMON, no map/clear. Existing external GPU-backed stream borrows a selected D3DGPUBuffer version (632). | _vertex_buffers[stream] contains a distinct D3DResource. Each created stream needs a separate allocation; externally supplied stream must reuse its existing native identity, not allocate twice. | **Eligible static streams only**; UploadDataToBuffer then per-stream RequireState. Binding refreshes selected GPU-backed stream versions. | BUFFER-READBACK / BUFFER-DYNAMIC; binding and geometry draw fixtures in RhiBufferDx12Smoke.cpp |
| Legacy static index buffer, D3DBuffer.cpp:701–734 | D buffer, index/copy-source/copy-destination plus optional SRV, COMMON, no map/clear. | _index_buf D3DResource; creation replacement preserves prior native COM while replacing. | **Eligible static version only**; upload, RequireState and native IA address follow selected version. | BUFFER-READBACK / BUFFER-DYNAMIC; RhiBufferDx12Smoke.cpp |
| Public RHIDevice Buffer path, D3DDevice.cpp:40–50 | Normalized/validated RHI BufferDesc, then D3DGPUBuffer above. No extra native allocation at RHIDevice itself. | AdoptGpuResource + existing registry; CreateResourceSync drives UploadImpl. | **Eligible indirectly** under identical factory policy; public API unchanged. | DEVICE-INTEGRATION (RhiDeviceValidation.h:20), BUFFER-READBACK |
| D3DTextureFactory.cpp:6–80, CreateCommittedTexture | D, COMMON at all production callers, no map. Native 1D/2D/3D dimensions, explicit array/mips/samples. Storage→UAV; color→RT; depth→DS. Typed format/capability/BC/MSAA validation precedes allocation. Optional optimized clear must be a matching typed attachment clear. | Factory returns COM; caller owns native/version/subresource count. No Heap or aliasing ownership currently exists. | **Eligible only non-RT/non-DS, sample-count 1**. Preserve validated native desc and clear semantics. RTDS/MSAA production remain committed; native M3 RTDS fixture is separate. | RhiTextureTypesSmoke.cpp / RhiTextureDx12Smoke.cpp / RhiFormatDx12Smoke.cpp |
| Legacy Texture2D, D3DTexture.cpp:225–237,306–312 | Ordinary sampled/copy-source/copy-destination D texture, optional storage UAV, COMMON, no map/clear. Physical helper at 196–221 supplies exact format/mips/dimensions. | _p_d3dres receives successful COM, then subresource count and ResetStateId. Old views/cache cleared after allocation success. Bindless SRV/UAV are republished against new native version. | **Eligible**; upload uses COPY_DEST and tracked staging. Material/view/bindless/state paths remain existing owners. | TEXTURE-INTEGRATION / TEXTURE-CPU / VIEW-INTEGRATION / DESC-BINDLESS |
| Legacy CubeMap and Texture3D, D3DTexture.cpp:540–575,677–744 | Cube is six-layer 2D array with explicit mip chain; volume has depth per mip and one array layer. D, COMMON, optional UAV, no map/clear. Upload row/slice/placed-subresource footprints remain unchanged. | One native allocation per texture version (all faces/mips or all depth slices). Fresh ResetStateId at 575/687. | **Eligible**. Physical allocation offset is distinct from GetCopyableFootprints staging offsets. | TEXTURE-INTEGRATION / TEXTURE-CPU / SKY-CUBEMAP / VIEW-INTEGRATION; historical/volume fixtures |
| D3DDeviceTexture, D3DDeviceTexture.cpp:29–45; RHIDevice::CreateTexture, D3DDevice.cpp:30–37 | Exact normalized physical RHI desc: includes 1D, 2D, 3D, arrays and cube arrays where legal. D/COMMON, no map/clear; no implicit SRV or bindless flags. | Successful replacement becomes a D3DResource with native subresource count incl. format planes; _view_cache uses exact native identity. | **Eligible when non-RTDS/single-sample**, irrespective of legacy wrapper metadata limitations. | DEVICE-INTEGRATION / VIEW-INTEGRATION; RhiTextureDx12Smoke.cpp tests factory shapes separately |
| Legacy RenderTexture, D3DTexture.cpp:876–918 | D/COMMON, RT or DS flags, optional UAV for valid color cases; typed optimized clear from _clear_color/_clear_depth. Includes 2D/array/cube/cube-array; legacy cube-array remains one mip. No map. | _p_d3dres and fresh StateId; attachment views and cache are owned by wrapper. | **Excluded production RTDS** even if sampled or storage usage is also present. M3 fixture must prove initialization independently; do not broaden pass Load/Store/Clear. | TEXTURE-POOL / VIEW-INTEGRATION / VIEW-MIPMAP / RG-CONTRACT / CMD-RESIZE-STOP |
| MSAA through physical texture factory | D, COMMON at production callers; legal attachment usage, one mip and actual sample support required; typed optimized clear may be supplied. | Same native/version owner as relevant texture wrapper. | **Excluded production MSAA**. Do not infer single-sample alias activation/initialization acceptance applies. | RhiTextureDx12Smoke.cpp / RhiFormatDx12Smoke.cpp |

Paths in this table are under Engine/Src/RHI/DX12 unless a longer path is given.
A single native object may have several D3DResource copies and many raw COM holders. This table counts native objects/versions, not wrappers or views.
ResourceStateId creation is in Engine/Inc/RHI/DX12/D3DResource.h:44–84.
GetAddressOf clears StateId; callers using it must explicitly assign/reset identity after successful creation.

## Existing pools: factory reuse, unchanged lease protocol

| Pool / source | Creation and actual native scope | Owner / use / release boundary | Expected allocator effect; regression |
|---|---|---|---|
| FrameResourceManager::AllocTexture, Engine/Src/Render/FrameResource.cpp:324–364 | Texture2D/Texture3D for ordinary descriptions; RenderTexture for attachments. No direct native create call here. | Hashable pool owns Ref<Texture>; graph lease returns via pending frees at 381–390. Submitted frame/slot fence rules remain pool responsibilities. | Ordinary non-RTDS texture native creation becomes eligible indirectly. RTDS stays committed. TEXTURE-POOL / RG-CONTRACT / RG-STATIC / FRAME-POOL. |
| FrameResourceManager::AllocBuffer, FrameResource.cpp:366–379 | GPUBuffer::Create from normalized legacy descriptor. No new public Buffer API. | Pool owns Ref<GPUBuffer>; pending release is distinct from physical COM destruction. | Ordinary kGpuOnly native allocations become eligible indirectly. BUFFER-POOL / RG-CONTRACT / RG-STATIC / FRAME-POOL. |
| Frame-slot resource and upload collections, FrameResource.cpp:83–190,247–313 | Per-frame CB, material/primitive/light buffers and linear UploadBuffer. | FrameResourceManager owns slots and records actual CPU submission fences; reusing slot may wait for GPU fence before resetting CB/upload contents. | D buffers benefit only when actual desc is kGpuOnly; CB and linear upload remain U. This is not RG cross-resource physical aliasing. FRAME-POOL / BUFFER-DYNAMIC. |
| Temporary RenderTexture pool, Engine/Src/Render/Texture.cpp:1207–1280 (acquire/pending release) | RenderTexture factory path only. | Existing physical-key pool and submission/completion lease discipline. | Production RTDS stays committed; no added allocator lease or pooled-offset sharing. TEXTURE-POOL. |
| THashableResourcePool, Engine/Inc/Render/ResourcePool.h:111 onward | Generic CPU collection, no native resource creation. | Active leases cannot be reused by age; native COM ownership remains in pooled Ref. | Keep protocol unchanged; physical allocator sees final native destruction, not logical pool release. |

## Upload/readback and dedicated/special resource exclusions

| Exact native seam | Native heap / flags / initial / map / clear | Actual owner and recording/completion relationship | Coverage decision; existing tests |
|---|---|---|---|
| GPUResourcePage, GPUResourceManager.cpp:27–42 | U, buffer uniform/copy-source, GENERIC_READ, persistent Map, no clear. Only UPLOAD type creates native resource; other type logs warning. | Existing GpuResourceManager owns pages; D3DConstantBuffer owns logical page/offset/size slices. Native parent COM is not a slice lease. | **M2 only** reuses FreeRangeAllocator for integer slices; never placed resource. Slice recording/completion gaps are in lifetime-audit.md. CB / lens-flare CB / FRAME-POOL fixtures. |
| UploadBuffer::Page, UploadBuffer.cpp:171–195 | U, copy-source buffer, GENERIC_READ, persistent Map, no clear. Calls common buffer factory. | UploadBuffer owns linear pages; command retains selected page. Existing frame/recording reset policy remains. | **Excluded migration**; don't replace linear allocator with free list. BUFFER-DYNAMIC / FRAME-POOL / state lifetime regression. |
| D3DGPUBuffer immutable upload recording version, D3DBuffer.cpp:148–164 | U, GENERIC_READ, temporary Map/copy/Unmap, no clear. | Each recording creates and owns immutable D3DResource through selected buffer-version map; base logical owner is not mutated by concurrent recording. | **Excluded U** even though it calls factory. BUFFER-DYNAMIC / VIEW-INTEGRATION. |
| Dynamic legacy vertex/index buffers, D3DBuffer.cpp:650–661,707–719 | U/GENERIC_READ, persistent Map, no clear. | Per-stream or _index_buf native version; retained directly for GPU use (579–580,748). | **Excluded U**. Static variants above are eligible. BUFFER-DYNAMIC. |
| Texture upload staging, D3DTexture.cpp:320,553,703 | U/NONE, buffer, GENERIC_READ, mapped for upload, no clear. | Local ComPtr transferred into D3DContext::TrackResource at 361/581/744; destination tracked via ordinary resource state. | **Excluded U**; preserve copy-footprint and completion protocol. TEXTURE-INTEGRATION / TEXTURE-CPU / SKY-CUBEMAP. |
| ReadbackBufferPool::Acquire, UploadBuffer.cpp:246–269 | R/NONE, buffer copy-destination, COPY_DEST, Map after completion, no clear. Common buffer factory. | Pool ComPtr and explicit shared lease prevent reuse while readback callbacks own contents. Tick uses expired leases for cleanup. | **Excluded R**. BUFFER-READBACK / BUFFER-DYNAMIC. |
| RenderTexture synchronous readback, D3DTexture.cpp:1163–1205 | R/NONE, COPY_DEST buffer sized from actual footprint, no clear. | Local/readback callback COM retained in command; source uses state tracking. Synchronous caller waits submission completion before map. | **Excluded R**. TEXTURE-CPU / VIEW-MIPMAP / texture readback fixtures. |
| ImageCapture readback, D3DContext.cpp:3516–3521,3562 onward | R/NONE, COPY_DEST buffer, mapped by dispatched job after supplied submission fence, no clear. | Callback/job owns readback COM; source is tracked by per-subresource RequireState. | **Excluded R**. Capture/RenderCaptureAcceptance fixtures and RG output validation. |
| D3DGPUTimer.cpp:197–210 | R/NONE COPY_DEST buffer, mapped timer storage, no clear. Separate TIMESTAMP query heap. | Context-owned timer holds native readback buffer; timer's existing ring/queue protocol remains. | **Excluded R/query**. GpuTimestampValidation.cpp / GpuWorkloadBenchmark.cpp / D3DValidationFrame. |
| D3DValidationFrame.h:24–45 | Tooling TIMESTAMP query heap plus 16-byte R/NONE COPY_DEST buffer, no clear. | Caller-owned probe; actual submitted fence before readback; must die before Context/descriptor allocator. | **Excluded tooling R/query**; retained for native timing/budget baseline. |
| DXR BLAS geometry, RayTracing/D3DRayTracingGeometry.cpp:11–38,99 onward | D/NONE buffer, UAV flag. Scratch COMMON; BLAS AS state. No map/clear. | D3DRayTracingGeometry owns distinct _scratch_resource and _blas_resource, each fresh StateId. Build command separately retains sources, scratch and result. | **Excluded DXR special strategy**, including scratch. Existing DXR state/build fixtures; RhiValidation BASE/DXR workload gates as applicable. |
| DXR TLAS/scratch/instances, RayTracing/D3DRayTracingScene.cpp:31–84 | TLAS/scratch D/NONE UAV buffer, AS/COMMON; instance U/NONE GENERIC_READ, mapped, no clear. | D3DRayTracingScene owns separate native resources and mapped instance data; rebuild/capacity creates new native versions and state identity. | **Excluded DXR/U**. Existing state/scene/DXR fixtures; allocator tests must not claim coverage. |
| DXR shader tables, Engine/Inc/RHI/DX12/dxrhelper.h:16–56; RayTracing/D3DRayTracingShader.cpp:738–794 | U/NONE buffer, GENERIC_READ, mapped by ShaderTable helper, no clear. | Pipeline result stores separate raygen/miss/hit table ComPtr values; recorded pipeline retention covers dispatch versions. | **Excluded U/DXR**. Existing pipeline/PSO/DXR regression only. |
| OIDN interop, OidnGpuInteropD3D12.cpp:180–223 | Dedicated D/SHARED buffers, UAV, COMMON, no map/clear. Each aligned allocation exported as dedicated Win32 external memory; shared ready/done fences are separate objects. | Interop Impl owns input/output COM, imported OIDN buffers, handles and ready/done/consumed fences. Shutdown drains CUDA then queue before imports/handles/resources. | **Excluded shared external memory**; cannot silently suballocate dedicated-import contract. OidnGpuInteropSpike.cpp / OidnGpuRenderGraphSmoke.cpp / LightTransportOidnGpuAcceptance.cpp. |
| Production OIDN adapter, Engine/Src/Render/Denoiser/OIDN/OidnGpuDenoiser.cpp:30–51,317–320 | Adopts above native buffers in SharedBuffer/D3DResource; no new allocation. | Session owns interop; adapter COM/StateId participates in graph tracking. Ready signal (474), completed external done wait (535), Common handoff (473/538). | **Excluded imported shared natives**. Preserve exact adapter native identity and external handoff. Same OIDN tests. |
| Swapchain buffers, D3DSwapchain.cpp:73–77,207–211 | DXGI-owned color targets from GetBuffer; PRESENT initial external state. No app Map or optimized clear. | One D3DResource/StateId per actual backbuffer/version; Context window owns swapchain. Resize clears views/releases backbuffers after existing GPU/recording drain. | **Excluded external DXGI memory**. CMD-RESIZE-STOP / DEVICE-INTEGRATION / WindowBackBufferRegistryRegression.py. |
| Conditional _DIRECT_WRITE legacy backbuffer/D3D11-on-12 bridge, D3DContext.cpp:1911–1937,2483–2517 | GetBuffer supplies DXGI resource; CreateWrappedResource creates a D3D11 interface, not physical memory. Wrapped input RT state, output PRESENT; no Map/clear. | Context owns _color_buffer and m_wrappedBackBuffers; Acquire/ReleaseWrappedResources preserve D3D11On12 interop. | **Excluded swapchain/interop**. Existing window/resize regression; do not add allocator ownership to wrapped view. |
| FSR internal resources, FsrRuntime.cpp:550–574,610–655 | SDK CreateContext/Dispatch owns internal resources; Engine does not supply a Heap allocator. Input color/depth/motion are read, output UAV. Internal heap/initialization is opaque. | D3DContext owns FsrRuntime; context lease travels in post-submit callback, actual successful fence retained, no live recording lease + completed fence before context destruction. | **Excluded SDK-owned memory**. Engine input/output textures retain their actual factory classification (often production RTDS, thus committed). FsrM3ViewSwitchAcceptance.mjs / existing FSR acceptance. |
| Streamline/DLSS internal resources, StreamlineRuntime.cpp and StreamlineDx12Bridge.cpp:324 onward | SDK internal allocation is opaque; tagged Engine resources borrow exact native interfaces with read/UAV state contract. Device/factory/swapchain proxy hooks are not allocator ownership. | Context owns runtime; existing vendor feature/context cleanup remains. SuperResolution graph pass declares all read/write uses at Engine/Src/Render/Features/StreamlineSrPass.cpp:127–159. | **Excluded SDK-owned memory**. Ordinary Engine-created inputs/outputs follow factory eligibility; do not claim vendor memory savings. StreamlineDx12BridgeSmoke.cpp / StreamlineM2 acceptance scripts. |

## Native test and tool controls

All direct committed fixture creation remains a true baseline/control; no mechanical replacement is intended.
Existing direct-creation groups outside production factories are:

- Native CPU/upload/readback controls: Test/BenchmarkGpuQueries.h:42; GpuTimestampValidation.cpp:62; GpuWorkloadBenchmark.cpp:130,191,230;
  RenderCaptureAcceptance.h:88,267; GraphicsAnalyzerFormatValidation.h:171; GraphicsAnalyzerIntegerBcValidation.h:155;
  GraphicsAnalyzerVolumeValidation.h:64; RhiFramePoolValidation.h:81; RhiSubmissionStress.h:117.
- Native resource/state/descriptor controls: RhiBaselineValidation.h:61; RhiStateOverlayValidation.h:21; NativeStateChurnControl.cpp:107;
  RhiBindlessLifetimeValidation.h:67; RhiDescriptorImguiValidation.h:29,37; RhiCommandSyncNativeSmoke.cpp:120,220.
- Buffer/texture/view/format and shader draw controls: RhiBufferDx12Smoke.cpp:528; RhiTextureDx12Smoke.cpp:131;
  RhiFormatDx12Smoke.cpp:530,666; RhiSamplerDx12Smoke.cpp:305,327; PsoDynamicDrawChecks.cpp:84,91,98;
  RhiBindingRasterValidation.h:26; RhiBindingGraphicsUavValidation.h:131; RhiCloudCompositeValidation.h:113;
  RhiHistoricalTextureValidation.h:61; RhiLegacyFormatGpuValidation.h:100,185; RhiTextureCpuValidation.h:44;
  RhiTextureIntegrationValidation.h:41; RhiViewMipmapValidation.h:82; RhiLensFlareCBufferValidation.h:146.
- Light transport/native numeric controls: LightTransportMaterialGpuSmoke.cpp:465,483; LightTransportMathGpuSmoke.cpp:91;
  LightTransportNumericGpu.h:141,234; LightTransportPathGpuSmoke.cpp:121; LightTransportOidnGpuAcceptance.cpp:111;
  OidnGpuInteropSpike.cpp:69,238,241; ObjectBoxBumpSmoke.cpp:44,107; StreamlineDx12BridgeSmoke.cpp:118.

These helpers intentionally vary native descriptions, states and heaps and retain their own queue/fence/readback oracles.
M3 should add a separate placed fixture and compare numerical contents; successful CreatePlacedResource alone is insufficient.
Production regressions are registered at Test/RhiValidation.cpp:399–475 and accepted by Test/RunRhiValidation.ps1:4–11.
A listed test may exercise only a subset of a resource class; a future PASS must quote the actual assertions/output and config, not this inventory.

## M4 eligibility and gaps

The auditable migration seam is the two common factories plus their backend call sites; public RHI descriptors and APIs need not expand.
The existing committed functions retain real value for native controls, U/R/AS and excluded production classes.

There are **no unclassified application-owned native allocation call sites found by the M0 searches**.
Vendor-internal resource layouts/heap ownership are intentionally opaque and excluded.
There is no current physical Heap allocation/activation/retirement implementation at this baseline.
Native allocation lifetime cannot be proven solely from wrapper destruction or ResourceStateId; M4 requires the separate lifetime-audit proof,
native destruction event + successful submission fence collection, and activation for every first placed-resource GPU use.
This document does not mark any runtime, performance or GPU acceptance criterion PASS.

## M5 current implementation coverage (supersedes baseline status above)

| Path | Physical policy | Ledger / remaining scope |
|---|---|---|
| Ordinary GPU-only RHI/legacy Buffer, V/I, counters | Placed when enabled/eligible, explicit committed control | Each exact native version recorded; wrapper association can be unknown |
| Ordinary single-sample Device/legacy2D/cube/3D and ordinary RG pool Texture | Same dispatcher / placed eligibility | Per-range metadata plus unique shared heap capacity; no pool lease change |
| RTDS / MSAA / AS-flagged resources | Production committed with explicit reasons | Managed native requirements, held/retirement records; actual DXR unsupported on current adapter |
| Dispatcher CPU upload/readback | Committed with explicit reason | Managed record; direct staging and legacy upload pages remain independent domains |
| Swapchain / direct staging / readback pool / external SDK | Existing native/external path | Inventory-observed domain; never guessed into managed physical ledger |
| RTDS native standalone fixture | Compatible placed class with legal initialization | M3 accepted; M5 native normal/GBV independently reconfirmed |
| DescriptorPage / RG alias planner / defrag / residency / Vulkan | Excluded | No implementation or acceptance claim |

M5 final production default is placed-enabled for eligible resources; explicit committed-only remains available. Default normal/GBV production plus hidden Editor
scene/inventory pass in epoch05. The full supported regression, numerical/shape oracles and physical accounting evidence are indexed in validation-report.md
and M5/acceptance.json. Supported DXR/vendor execution and visible-window acceptance remain unclaimed.
