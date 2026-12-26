# RHI and DirectX 12 Architecture

## Device, queue, window and tool service boundaries

`GraphicsContext` exposes borrowed `Device()`, `Queue()`, `Swapchains()` and `Services()` references while retaining its existing virtual facade.
`D3DContext` owns the non-virtual concrete `RHIDevice`, `RHIQueue`, `RHISwapchain` and `Render::GraphicsServices` members;
each stores only a context reference. The context remains the sole composition owner of the native device, production DIRECT queue,
submission fence, window contexts, worker, PSO compiler and timer. These services do not introduce a resource registry, scheduler or global owner.
Their public headers avoid DX12 SDK includes. Device/Queue inputs do not include Material, Scene/ECS or RenderGraph pass objects.

Device creation retains the existing `Render::Texture` / `GPUBuffer` wrappers and immutable owned `GraphicsPsoRequest` as migration seams.
`CreateTexture` uses the physical `TextureDesc` directly through `D3DDeviceTexture` and the backend texture factory, without adding legacy usage
permissions, a default SRV or bindless slots. Its binding requires an explicit typed view. `CreatePipeline` currently creates Graphics PSOs from
an owned DX12 request containing shader snapshots, bytecode and root signature; Compute/DXR creation stays on existing paths.
This does not provide independent shader ownership from a bare public pipeline description or complete Render/Asset separation.
Resources use `AdoptGpuResource`, the existing registry and `CreateResourceSync`. Adoption installs a staged owner; producers explicitly
`Publish(handle)` after wrapper initialization, or use `PublishGpuResource` for constructor-complete factories. `CreateResource/Sync` publish
their specified resource rather than all pending adds. Registry visibility, native creation and GPU copy completion are separate states.
Legacy Texture2D/CubeMap/Texture3D/RenderTexture wrappers prepare the same canonical physical description in their constructors,
before asynchronous upload. `Texture`'s base `TexturePoolKey::_resource` is their sole retained physical description; `D3DDeviceTexture`
does not keep a duplicate descriptor. Release clears native/view and CPU payload state while preserving that key, so physical queries remain
valid before upload and after native release. Texture2D `ReCreate` takes a canonical create request, releases and reconstructs through the
existing controlled boundary, and restores imported subresource payloads; partial imported mip chains remain explicit. This lets graph declaration
read correct mip/array/dimension metadata before upload; it does not make the native resource ready or change its fence retirement.

Texture2D/CubeMap/Texture3D staging UPLOAD resources are retained by the recording `D3DCommandBuffer`, matching the existing texture-region path.
Completed command lists release these exact natives through the existing fence-checked tracked-resource collection; staging lifetime does not wait for
the context's unrelated periodic cleanup interval. Recorded or submitted work still owns its upload resource until cancellation or real completion.

Command-local `UploadBuffer` large and prior-Reset retire pages are also reclaimed at that collection boundary, without waiting for the idle list
to be acquired and reset twice. `ReleaseTrackedResources` accepts only an explicitly abandoned recording or a submitted recording whose actual fence
is complete; an open or closed-but-still-submittable fence-zero recording retains all recorded owners. Started execution without a stamped successful
submission remains pinned even after an external queue drain. `CancelRecording` and owner `Clear` supply explicit abandonment for never-submitted work,
and abandoned recordings cannot be submitted. Small command upload pages keep their existing reusable high-water capacity; generic frame-upload `Reset`
retains its separate slot contract. `AILU_DX12_UPLOAD_DIAGNOSTICS=1` logs buffer owner/request and command pool bytes before large staging allocation,
and logs each upload-page native request before the driver call, so a Debug layer allocation break cannot hide its requested size and owner.

Device capabilities are initialized from native feature queries. Optional AS/DXR/inline-ray features default to unsupported, and descriptor
limits describe supported API/tier guarantees rather than allocator free space. Format/MSAA queries reuse the format/dimension/aspect cache.

`RHIQueue` delegates to the existing context submit/wait implementation in `D3DQueue.cpp`, preserving submit serialization, queue-state overlays,
descriptor/resource retention and successful submission fences. Only the production Graphics/DIRECT queue is exposed. External SDK queues do not
imply a public multi-queue implementation. Queue values are actual submission fences, distinct from frame counts, frame slots and per-window fences.
New `Queue::Wait` rejects an unsubmitted future value; legacy `GraphicsContext::WaitForFence` retains its direct wait implementation and semantics.
`WaitIdle` drains submitted native work; callers must separately quiesce pending frontend production/recording when the lifecycle operation requires it.

`RHISwapchain` forwards to the existing multi-window collection. Register/unregister require the owner thread and a quiescent frontend.
`Backbuffer(window)` returns a Ref to the existing wrapper under a borrowed-use contract: callers release their wrapper/view/native references before
resize or unregister. Recorded native references remain protected by the original submission fence and are reclaimed at the safe point.
Resize requests only record dimensions; application occurs with no active recording at the existing frame boundary, after per-window GPU completion
and release of completed command references. Old view/backbuffer references are cleared before ResizeBuffers, then new buffers/RTVs and Present state
are established. Unregister drains submitted work, releases completed tracked references and removes discovery before window-state retirement.
Each window has its own backbuffer fence, event and RTV allocation. RenderWindowCtx destruction explicitly returns its RTV allocation and closes
its event after the lifecycle path drains GPU/recording references; the allocation value itself does not reclaim allocator space automatically.

`GraphicsServices` routes Shader/Compute/DXR compile requests to the existing owned update queue, capture requests to the original native hooks,
and timer queries to the context-owned timer. `GraphicsContext::ProcessPendingShaderUpdates` processes reload/preprocessing and Material changes
on Main after an ordered CPU prefix drain at a joined frame/presentation boundary; backend EndFrame does not mutate authoring Materials.
The no-pending path adds no drain. Returned service references and timer pointers must not outlive their context.
Native Present records optional ImGui drawing from its explicit sealed terminal payload when a window exists; it does not query live Main DrawData.
Independent RHI presentation does not require a UI frame.
Packet decoding, readback and frame scheduling remain existing facade orchestration. RenderGraph and immediate recording continue to share
`D3DCommandBuffer`, state tracking and the same submission path. Native FSR/Streamline and other SDK integrations retain backend escape hatches
for native device/list and external state/fence handoff; native callbacks must preserve explicit resource access, state and lifetime contracts.
The worker calls `Application::CleanupSubmittedRenderFrame` at its submission boundary after recorded lists have been submitted.
Immediate recording on the main thread calls `Application::WaitForPendingRenderFrame` and drains the admitted command prefix before retirement/recording.
Application resolves the active pipeline at those boundaries. The wait joins CPU recording, while native resource retirement still follows the GPU fence.

PIX capture ends after all registered windows have presented, so choosing a later focused window does not truncate its presentation.
Capture uses the focused Engine window when present and otherwise the application's primary window, including requests from diagnostic tools that hold native focus.
The immutable public capability record is `RHI::DeviceCaps`; its name avoids Win32's `DeviceCapabilities` macro and remains the same with either include order.
Buffer/Counter and Texture View ownership checks obtain the resource's typed `ID3D12Device` before comparing canonical `IUnknown` identities.
This keeps real foreign-device rejection while supporting capture wrappers that do not accept `GetDevice(IUnknown)`.

## DEFAULT physical memory ownership

D3DContext owns `D3DGpuMemoryAllocator` between native device initialization and quiescent native-owner shutdown. Production creation reads
`AILU_GPU_MEMORY_MODE` once at startup: unset/empty and `placed-enabled` use shared DEFAULT heaps for eligible ordinary GPU-only
buffers and single-sample non-RTDS textures; `committed-only` preserves the reproducible committed control. RTDS/MSAA, CPU upload/readback and acceleration-structure buffers stay committed
with explicit dispatcher reasons. Direct committed control/staging/vendor allocations retain their existing paths and are outside dispatcher counters.
Public RHI descriptions, view/state IDs, graph leases and upload footprints do not become physical-allocation ownership.

The immutable native private tag identifies an exact native version with a process-monotonic allocation/heap identity and allocator cookie.
Placed records own ranges and heaps without retaining their native resource. A destruction notifier publishes a preallocated retirement event to an inbox;
raw COM references, command retains and descriptor recordings naturally delay that event. Notification is followed by actual submitted/completed fence
retirement. UINT64_MAX or failed unfenced execution enters fail-stop; an old completed value cannot authorize range recycling.

At submission, an atomic pending-activation count bypasses activation work when none is needed. Otherwise only touched natives in closed lists are gathered
from state maps, native/barrier retains and descriptor recordings, deduplicated before allocator lookup. Each exact native's first actual submitted list
receives a null-to-native aliasing prelude before its initial transitions. Activation bits commit only after successful queue Signal. Cancellation and
pre-execute failure preserve retry; post-execute failure freezes reuse until controlled owner drain/shutdown. Draw/Dispatch performs no allocator lookup.
Queue idle/fence waits reject the device-removal sentinel before and after the event and latch failure on incomplete waits.

RHI command-pool acquire checks the completion sentinel before taking its pool lock, and again before growth or capacity waiting.
UINT64_MAX stops acquisition; it never authorizes another native allocator/list creation. Device-removal reporting runs through
`GraphicsContext::ReportDeviceRemoval` (DX12 forwards to its existing once-only reason/DRED reporter) after releasing the pool lock.
The generic completed-fence query remains a side-effect-free query: descriptor, queue and pool callers may hold their own locks.
Native command creation failures log the operation HRESULT and immediate removal reason; pool Init/Get report and rethrow outside the pool lock.
`AILU_DX12_UPLOAD_DIAGNOSTICS=1` additionally logs growth-only pool census and pre-CreateCommandAllocator/CreateCommandList markers with
fences, removal reason and available DXGI budgets. Debug-layer breaks remain enabled and can precede API return. Initial size10, cap128,
normal reuse/growth/wait, command retirement and IsReady semantics remain unchanged; these diagnostics do not establish an OOM root cause.

FrameResourceManager creates a newly allocated ordinary 2D/3D pool texture's native version before publishing the pool lease, using existing synchronous
resource creation without an added GPU-idle wait. Pool reuse, graph import/export and COMMON lease boundaries remain independent of physical ranges.

Managed native inventory exposes allocation/range identity separately from heap capacity. The complete physical ledger counts shared heaps once, including
empty caches and native versions absent from logical inventory. Aggregate diagnostics and on-demand free-range layouts are available through existing
memory.stats/snapshot/inventory and pool overview rows. DXGI usage/budget remains independent. See [GPU memory allocation](gpu-memory-allocation.md).

## Mipmap shader asset lookup

RenderDefaults loads the existing mipmap ComputeShader asset on the asset owner and installs its typed `AssetHandle<ComputeShader>` in GraphicsContext.
Texture2D/CubeMap/RenderTexture mipmap recording obtains an exact Shader Ref through `GraphicsContext::MipmapShader`; Texture3D prepares its references from
`MipmapShaderHandle`. DX12 constructors/upload workers do not resolve a shader URI through Catalog or create asset slots. The retained handle is nonowning;
RenderDefaults clears it before AssetSystem/Registry and graphics teardown. Handle lookup/CPU resource creation/upload submission/GPU completion remain
separate events governed by the existing context/queue/fence protocol.

## Public header isolation and maintenance

Debug-only native acceptance can set `AILU_D3D12_VALIDATION_REPORT` to an absolute report file and `AILU_D3D12_GBV=1`
to enable GPU-based validation before device creation. The context owns a `D3DDebugMessageCapture` scope from device
initialization through quiescent teardown, preserving messages against the ordinary per-frame drain. It records all
messages and publishes counts only after GPU completion and capture Finish. PIX/RenderDoc are rejected in this scope;
missing/incomplete reports do not mean zero errors. GBV startup and shader instrumentation require longer tool timeouts.
When DRED breadcrumbs are enabled, native worker lists include their submission range and last group name;
the existing PIX pass markers and DRED breadcrumb contexts identify passes inside a batched list without loading a GPU capturer.
The worker exception path queries the real device-removal reason and reports DRED before requesting application exit.
An SDK Evaluate return value describes CPU recording only; it does not prove that the GPU reached or completed that feature.
`AILU_FSR_INJECT_DISPATCH_FAILURE=1` is a Debug-only pre-dispatch fault: it skips the SDK call and returns its runtime-error
result through the ordinary backend failure path. It validates next-frame fallback, not a vendor failure after partial output writes.

Run `python Test/CheckRhiPublicHeaders.py` after public RHI/header-boundary changes. It discovers all non-DX12/non-generated public RHI headers,
checks their local include closure for native SDK/frontend dependencies and native API tokens, and guards exact Render implementation/native include edges.
Render public headers have no native include exceptions. The implementation allowlist is restricted to existing resource/shader/command/backend factories,
frame-slot upload and owned PSO snapshot bridges, ImGui platform rendering, DirectXTex DDS encoding and OIDN native interop.
An additional native include in an allowed implementation still fails, and removal of an edge requires removal of its stale exception.
These explicit seams do not mean all Render code is independent of DX12. Additions require a caller/ownership/state/fence review; do not broaden to whole files.

BLAS command processing tracks reads of both static vertex buffers and every index buffer before building. GPU skinning
positions keep their command-selected buffer version and acceleration-build access. Static inputs must not rely on implicit
native promotion: otherwise a newly introduced mesh can be read by BuildAS while the tracker still records COPY_DEST,
causing a later raster transition to disagree with the actual native state. Upload-heap inputs retain their fixed read state.

For standalone C++20 inclusion, initialize the compiler environment and run
`python Test/CheckRhiPublicHeaders.py --compile --output-directory <fresh-F:/AiluEngine/TestArtifacts/task-directory>`.
This compiles each header alone without PCH or Engine/Ext includes; default compiler is `cl`, with `--compiler` for another initialized C++20 toolchain.
Public SDK-free inclusion still allows the current concrete `D3DContext` service references/friends and opaque sampler backend friends.
Device/Queue/Swapchain retain their Render wrapper/owned-request migration seams; this guard does not assert a fully backend-independent runtime object model.

## Public pixel formats and device capabilities

`RHI/Types/Format.h` defines 69 typed `Ailu::RHI::EPixelFormat` identities plus Unknown. Its values are independent of DXGI and asset serialization.
`FormatInfo.cpp` owns fixed layout metadata: block extent/bytes, channel count, aspects, component kind, format family and explicit linear/sRGB pairs.
Compressed layout and component interpretation are separate: BC4/5 retain Unorm/Snorm and BC6H retains unsigned/signed float semantics.
`CalculateFormatFootprint` computes tightly packed logical rows, slices and volume bytes, including compressed tail blocks; it rejects zero extents and 64-bit overflow.
It does not compute DX12 upload-row alignment or replace `GetCopyableFootprints`.

The public headers use standard C++ and the lightweight platform export header, without Windows graphics SDK includes.
`Flags.h` provides opt-in enum operations. `CoreTypes.h` declares texture dimensions and texture/buffer creation usages.
`RHI/Types/{Texture,Buffer}.h` define physical descriptors. `Render::TextureDesc` and `Render::BufferDesc` remain authoring inputs and are
converted once by `MakeTextureCreateDesc` / `MakeBufferCreateDesc` into canonical physical creation requests plus wrapper policies. The obsolete
`Render/LegacyTexture.h` and `Render/LegacyBuffer.h` physical descriptor bridges have been removed. `Render/LegacyFormat.h` and
`Render/LegacySampler.h` remain authoring/serialization adapters; legacy format names and ordinals are preserved. `Render::ETextureUsage` still
describes material semantics; callers distinguish it from `RHI::ETextureUsage` explicitly.

`RHI/DX12/D3DFormat` owns explicit typed, resource and view mappings. A structurally valid native mapping does not prove device support.
Depth resources use the appropriate typeless DXGI allocation while DSVs, optimized clear values and depth/stencil SRVs use their explicit typed formats/aspects.
Public pixel formats expose no typeless or plane-only identities. Format reinterpretation is limited to the seven explicit linear/sRGB pairs
and requires mutable-format permission at both resource/view mapping boundaries. Same-family integer/float reinterpretation is rejected.
Compressed RTV/UAV and sRGB UAV mappings are rejected rather than converted to a nearby format.

`QueryFormatCapabilities` queries the actual device for a format, dimension and aspect, separately from fixed metadata.
`_shader_load` follows SHADER_LOAD. `_sampled` and `_filterable` conservatively follow SHADER_SAMPLE filtering support;
point-only sampling is not inferred from that bit being absent. Typed UAV load/store, attachments, blend and typed-buffer support retain separate bits.
Copy capability follows successful texture-dimension support because DX12 exposes no independent per-format copy bit.
The MSAA mask ORs supported power-of-two sample counts directly (1 | 2 | 4 | 8 | 16 | 32).
The context owns a mutex-protected fixed cache of 840 entries (70 identities × 4 dimensions × 3 aspects), including query failures;
it borrows the context device, resets after device initialization and clears before device teardown. It introduces no per-draw query or unbounded map.

`Render/LegacyFormat` preserves explicit old/new typed format bridges. The 100 `EALGFormat`, 50 `ETextureFormat` and 12 `ERenderTargetFormat` names/ordinals remain unchanged.
The exported legacy `GetPixelByteSize` helper reads typed metadata, so ordinary CPU allocation/upload agrees with imported layout.
Channel counts are queried through `RHI::GetFormatInfo`; the unused legacy channel wrapper has been removed.
Compressed and unsupported pixel-byte queries retain zero. Native-only RGB10A2 typeless retains its historical four-byte exception.
`Texture.h` asset/preset bridges reuse existing format resolution, including sRGB and random-access choices. Legacy native-only formats remain readable
through the backend compatibility adapter without becoming public typed formats. Unknown may represent an absent PSO attachment; texture creation rejects it.
The 2D/cube/3D/render-texture creation boundaries validate typed mapping and required device capabilities before native allocation.
Existing GPU resource registry, descriptor generation, command references and Fence retirement retain ownership of the resulting resources.
The mutable `Texture::sRGB` authoring flag still feeds artifact settings and Editor display; it is not replaced by physical format metadata.
Ordinary 2D/3D and cube authoring conventions remain compatible. RenderTexture derives its sRGB metadata from the resolved typed format.

## Physical texture creation

`RHI::TextureDesc` contains absolute `Extent3D`, independent array layers, explicit mip/sample counts, typed format,
creation usage and cube/mutable-format permissions. It has no name, CPU readability, viewport scale or attachment policy.
Cube-compatible resources are square 2D arrays in complete six-layer groups; 3D resources have one array layer.
Physical mip counts are 1..full chain. `FullTextureMipCount` is an explicit authoring helper, not an implicit mip-zero sentinel.
Canonical equality/hash include every physical field and never hash structure padding.

`D3DTextureFactory` validates the description, actual format/dimension/MSAA capabilities and native constraints before
creating a DEFAULT-heap resource. BC top-level extents must be block aligned; small mip tails remain legal. MSAA requires
one mip, no storage/cube/compression, native attachment usage, and supported sample quality/load capabilities.
Depth allocation remains typeless with typed views. The optional optimized clear is a backend hint, outside the physical key.
The factory returns an explicit diagnostic/HRESULT and one COM reference. Existing wrappers retain resource-registry ownership,
state identity, descriptor retention and Fence retirement. Replacement allocation completes before the old resource/views are released.

`MakeTextureCreateDesc` adapts the retained Render authoring DTO. Its historical ordinary sampled mip count greater than one means full chain,
while mip-zero means one; imported pixel layouts preserve their explicit partial chain before upload. CubeArray authoring retains its historical
one-mip rule. Zero array size is ignored for ordinary 2D; explicit arrays require nonzero counts. The relative-size union and attachment fields
remain authoring/lease data and are excluded from physical allocation identity. `TexturePoolKey` combines the canonical physical RHI descriptor
with the single-group-array topology bit; `TextureCreateDesc` adds readability, sRGB and attachment lease policy. Physical key equality/hash
include all physical fields and topology, while lease metadata is refreshed for each pool use.

The retained `Texture3D` authoring factory/constructor selects the 3D wrapper dimension even when the caller leaves the DTO at its default 2D value;
its canonical overload still requires an explicit physical 3D request. The direct DX12 authoring constructor delegates to that same base adapter.

`BufferCreateDesc` combines the canonical physical RHI buffer descriptor with default SRV/UAV requests, counter-creation policy and upload
stride. These view and upload requirements participate in key equality/hash so distinct wrapper contracts cannot share a pooled allocation.
Legacy usage and view hints are translated once from `Render::BufferDesc` at the authoring boundary.

Frame-resource and temporary RT pools compare canonical texture keys (physical description plus array topology). Each lease refreshes
attachment/readability metadata separately.
The temporary pool uses stable node pointers for ID lookup across hash-table growth. Release records the graphics submission frame;
reuse and cleanup first require a later completed frame submission, capture its final CPU Fence, then require GPU completion.
Cancellation releases the CPU lease immediately but physical reuse may wait for that boundary. The context publishes its frame counter
atomically because pool callers can observe it while the render thread advances. This conservative policy does not introduce a second owner.

CPU color editing supports encoded 8-bit UNORM R/RG/RGBA/BGRA and 32-bit float R/RG/RGB/RGBA. Other formats reject explicitly;
color setters validate mip/face/coordinates and do not perform an implicit sRGB transfer. Raw/imported pixel paths remain separate.
The legacy CPU CubeMap wrapper stores complete BC face/mip blocks using CalculateFormatFootprint, including 1×1 tails. SetPixelData and TryGetCpuMipData
use that same layout; compressed per-pixel writes and random access are rejected. DX12 uploads use logical block row/slice pitches and prebuild every
face/mip SRV during upload ownership, so array-shaped face views require no frontend mutation while worker recording reads the view map.
3D CPU data uses the actual width/height/depth with mip tails clamped to one. Upload uses device-provided placed offsets, row pitches
and slice extents, including alignment between tail mips; a populated single mip is uploaded normally.

## Descriptor ownership and retirement

MainHeap retains its fixed font, bindless SRV/UAV and dynamic-ring regions. GPU-visible copies are immutable.
The allocator serializes lifetime and shader-visible writes with its main-heap mutex; staging pages use a separate mutex.
Staging page addresses remain stable, and publication/reallocation advance the same descriptor generation source.

Native command reset starts a recording owner. Each dynamic cache lookup acquires a claim on a shared reservation;
submission returns claims with the actual successful queue Fence, while cancellation returns only unexecuted claims.
Collection requires zero pending claims and completion of the maximum submitted Fence. It advances in allocation order;
an unsubmitted front allocation can conservatively block later space. Exhaustion is explicit CapacityExceeded, without
heap switching or waiting for work that the recording thread has yet to submit. Execute followed by failed Signal stays pinned.
Claim storage borrows records owned by the ring; retirement snapshots prevent reuse of an externally referenced owner token.
Completed immutable copies remain available until explicit frame-boundary collection or capacity pressure. Idle collection
does not reset the monotonic cursor; an empty ring can skip unused tail padding to satisfy a full-capacity request.
Unique retired cache records and completed unique owners reuse storage. Extracted recording-map nodes clear their mapped
Owner reference before caching, preventing a self-cycle; outside strong aliases prohibit record/token mutation.

Bindless SRV/UAV slots permit one immutable publication per allocation and retain native resource/counter references.
Re-upload allocates a fresh slot. Release snapshots the latest submitted Fence and all current recording owners, including
the Context producer owner that covers CPU index preparation before native recording. Present/EndFrame packets adopt
that producer into the final native list; canceled packets release unexecuted ownership. Retirement is conservative and
never scans the whole heap per draw. Application payloads must refresh explicitly released indices when changing versions.

Legacy ImGui texture getters require an open Main UI preparation and capture the exact native resource version. After ImGui::Render,
ImGuiRenderer seals copied vertex/index/command buffers in standard containers, scalar draw metadata, an owned viewport description, a moved descriptor
recording token and an opaque backend snapshot. ImVector headers only borrow those arrays and detach before destruction, so backend payload release
never calls ImGui's global allocation-debug hooks. Borrowed viewport user data is cleared before its descriptor is destroyed. Present owns this payload; a later Begin cancels only its own untransferred preparation.

The owned ImGuiBackendAdapter TU includes the unchanged vendor DX12 renderer exactly once. A scoped captured IO view supplies only its captured
backend data/context identity, without changing the global ImGui context. PSO/root signature/font/descriptor heap and native IB/VB owners are retained
to the actual submission fence. The vendor two-slot upload ring waits each slot's own previous fence before mapped overwrite. A recorded unsubmitted
snapshot remains outstanding; safe cancellation or its actual post-submit callback releases that count. Device/font mutation rejects open production
and outstanding snapshots, then drains CPU/GPU at the rare mutation boundary. Ready NewFrame does not drain.

Custom draw callbacks use the Main terminal compatibility path; their opaque user data follows the existing contract through Seal/consumption.
ResetRenderState stays asynchronous. Secondary windows retain the single-thread-only policy: their private queues wait their own Fence before return,
and submitted-and-waited state preparation publishes captured texture read states before those windows execute. No implicit command owner is used.

## Debug validation probes

`D3DContext` and `GPUVisibleDescriptorAllocator` expose opt-in Debug aggregate statistics, disabled by default.
Context snapshots use the existing submission mutex; descriptor snapshots use the existing main-heap mutex.
Command buffers count emitted native barriers only when statistics were enabled at recording reset. Explicit test
barrier capture is separate and disabled by default. Neither observer changes state resolution or descriptor retirement.
The Debug ring-capacity override requires an exclusive, idle test allocator; normal capacity remains unchanged.

`D3DContext::GetValidationQueue()` is a borrowed native tooling seam available in optimized builds for timestamp-frequency queries.
The production context still owns queue submission and Fence/resource retirement. `Test/BenchmarkGpuQueries.h` owns only its bounded
query/readback ring, requires an actual completed submission Fence before mapping, and preserves frame/slot/query identity.
The immediate `ExecuteCommandBufferSync` path does not add to the worker's `CommandRecordingTimeMs`; benchmark callbacks measure that
specific replay wall interval separately. Do not interpret the absent worker measurement as a measured zero-cost immediate recording.

`D3DValidationFrame` is a caller-owned tooling probe for serialized recording. It uses native timestamp queries and
completed fences, reports CPU frame time separately from submit/resolve time, and samples process memory and DXGI
local-memory usage/budget. GPU timestamps measure queue elapsed time, including idle gaps; they are not GPU busy time.
The probe adds timestamp submissions and a per-frame readback wait, so these are controlled Debug baselines rather
than ordinary asynchronous Editor FPS measurements. Golden captures run after measured frames. Statistics-off mode
leaves unavailable aggregate fields empty. The probe must be destroyed before the context and descriptor allocator.
Debug CommandPool lifecycle counters are always collected, including when the context/descriptor statistics are disabled. They count packet acquisitions,
construction/destruction, live/peak packets and payload capacity; they do not count every process heap allocation. Exact totals require quiescent producers and
consumers. Their per-frame snapshots are observations, not synchronization, and the probe takes them outside its measured CPU scope.

## PSO canonical description

`Render/PsoKey.h` provides an owned, CPU-only `GraphicsPsoKeyDesc`, fixed little-endian serialization and
FNV-1a 128-bit content keys. Schema 1 uses DX12/DXGI numeric enum values and explicitly fixes absent HS/DS and
StreamOutput fields. Shader stages, serialized root signature and binding ABI enter as content digests.
IA topology and stencil reference are command state; driver CachedPSO bytes are excluded from semantic identity.
GraphicsPipelineStateMgr indexes ready objects by PsoKey and verifies complete canonical bytes on every hit.
An immutable, owned graphics request fixes the key before upload; the DX12 request owns shader snapshots and
the native descriptor consumed by creation. Debug upload reconstructs canonical fields from that descriptor
and checks the request identity. Dirty recording state and published shader revisions trigger request rebuilding.
Duplicate insertion retains the first published object; old content versions remain owned until manager shutdown.
Native graphics, compute and DXR creation share a D3DContext-owned `Render::PsoCompiler`. The reflected
EngineConfig `_enable_async_pso_compilation` switch defaults to true; false executes new requests synchronously.
The main thread publishes mode changes through an atomic compiler snapshot at frame submission (and direct
main-thread requests); native producer threads never read the mutable reflected config directly. Pending requests
keep their chosen execution mode when the switch changes. `MaxConcurrentPrewarm` bounds the
compiler's dedicated worker count at context initialization (default 1, clamped to 16). Workers are separate from
JobSystem and the general resource-loading pool: frame waiters cannot steal driver compilation onto the main
thread, and resource loaders waiting for a required PSO cannot occupy all compiler workers.

Each task owns fixed native inputs and a shared future containing its result or exception. Graphics retain the
immutable graphics request/snapshots. Compute retain DXIL, root signature and the native cache key; Shader reflection,
binding maps and variant containers are prepared on the original caller, never mutated by native workers. Compute
`GetKernelVariantCompilationState` distinguishes prepared metadata from pending/ready/failed native state. DXR tasks
build subobject descriptors inside the worker and own state-object creation plus shader-table buffers as one result.
A required draw/dispatch promotes its queued native request ahead of optional prewarm and waits only for its own result; optional prewarm only submits and polls across frames and
does not skip rendering or substitute an invalid pipeline. Asynchronous native failures propagate on required use;
graphics publish one terminal failure for all consumers. Compute recipes are captured on successful first binding,
rather than treating a submitted native request as a successfully used combination.

Graphics manager entries remain Pending until native completion and publish Ready only after checking the future.
Recorded command buffers retain native PSOs and DXR root signatures/shader-table resources until their submission
fence has completed, so replacing a Shader's result does not release objects still referenced by GPU work.
Context teardown stops recording, cancels unstarted compilation, joins active driver calls, then destroys the
pipeline library/root-signature cache/device. Driver calls already in progress cannot be forcibly canceled.

The DX12 backend also owns an optional machine-local `ID3D12PipelineLibrary` through `D3DPipelineCache`. It is
initialized after device creation and shut down after GPU idle; Graphics and Compute native PSO creation try the
library first and always fall back to ordinary `Create*PipelineState` on a miss, unsupported capability, driver
version mismatch, corrupt metadata/payload, or I/O failure. Cache files are adapter/driver scoped, use a validated
header and checksum, and are written through a temporary file followed by an atomic replacement. Driver-library
statistics distinguish hits, misses, errors, stores, and serialization time; the cache is never part of Shader
Artifact or package data. When the D3D12 Debug Layer is enabled, `D3DPipelineCache` creates an in-process library
only and does not read or serialize the persistent cache file, because serialized libraries produced on that path
are not portable across process restarts on the validated NVIDIA runtime.

`Render/PsoRecipeArtifact.h` defines the CPU-only, cross-machine PSO recipe boundary. A recipe references logical
Shader/pass or kernel identity, variant keywords, Artifact content fingerprint/revision, an explicitly serialized
canonical state payload, and a diagnostic PsoKey; it never owns DXIL, Root Signature bytes, native pointers, or a
driver-library blob. Recipe files use a bounded little-endian header/payload with schema, backend, record count,
payload size, and checksum. Records are normalized by logical/state/artifact identity, so insertion order and duplicate
capture order do not affect bytes. `GraphicsPipelineStateMgr` owns the runtime `PsoRecipeCache`; successful Graphics
publish and Compute artifact/native PSO creation capture into memory, while manager shutdown flushes through a temporary
file and atomic replacement. During AssetSystem initialization, after initial Shader jobs complete and before the
fallback built-in PSO list, the same manager loads valid Recipe records, resolves AssetPath-backed Shader references,
rebuilds current Graphics requests from canonical state and current Shader snapshots, and compiles current Compute
variants through the existing Shader path. Missing/changed records are marked stale and skipped; the persisted source
PsoKey is diagnostic and is never forced into the current M2/M3 libraries. Startup snapshots and prioritizes Recipe
records without resolving the entire set synchronously. RenderPipeline advances the manager-owned cursor after joining
the preceding render frame and before recording the next frame. _max_prewarm_records_per_frame (default 4) bounds resolution
per frame; native creation is submitted to the common compiler without an immediate join. Shader resolution
stays on the calling thread. Compute first checks prepared artifact identity and compiles only absent variants,
avoiding duplicate/replacement requests while native creation is pending. Pending graphics/compute recipes are polled
on subsequent ticks and count as Ready only after native completion. Statistics publish under a short lock outside
resolution/native creation. The compiler owns queued/running work and cancels/drains it explicitly at shutdown. The built-in critical fallback list remains until Recipe coverage is established. PackageBuilder may
validate and stage an optional CPU-only Recipe under `Data/Project/PSO/recipes.bin`, recording its checksum and record
count in the versioned manifest. Strict-package filtering resolves the Shader asset's authored `_file` reference to
the existing ShaderCook source URI; asset URI and source URI are distinct identities and are not matched by renaming
extensions. Packaged cache initialization does not scan disk: AssetSystem loads accepted Recipe records explicitly
after manifest verification. Build/Verify reject invalid Recipe payloads; Player and AssetSystem may discard an invalid
optional Recipe while continuing to verify required assets and Shader artifacts. Packaged Recipe capture is memory-only
and never rewrites manifest-covered data. No Driver Library bytes are staged or distributed.
Transient PipelineStateHash registries return values under lock and reject entries beyond their u8 capacity;
their indices do not participate in content identity. Recording render-target formats do not register new indices.
IA topology is bound from recording state; per-draw stencil reference travels through MaterialDrawState and
CommandBuffer overrides to the native command-list cache, without changing shared shader state or the PSO key.
IA view-cache hits do not imply that the underlying buffers retain their vertex/index states. Graphics draw replay reasserts VB/IB resource state
on a cache hit as well as a miss, since intervening compute, ray-tracing or RG work may have used the same buffers as SRVs. The native IA view cache
still suppresses redundant `IASet*` calls; resource-state tracking and queue/Fence ownership remain independent of view identity.
Batch runs log native graphics PSO creation results/timings and completed frame draw/dispatch/lookup counters
under `[PsoValidation]`. Frame counters are read at the existing render-data reset boundary; a cache miss includes
successful synchronous creation and must not be interpreted as a skipped draw. Existing draw-skip logs report failures.

DX12 compute variants cache their artifact content fingerprint when compiling or hydrating bytecode and root-signature bytes.
The variant lock protects publication and identity queries; per-frame compatibility checks read the cached key. The hash payload
and failed-DXC-compile retention behavior are unchanged. Native PSO readiness remains a separate query from artifact identity.

DX12 graphics variants publish `Ref<const D3DGraphicsShaderSnapshot>` after successful compile or artifact hydration.
The snapshot owns COM references to stage bytecode/root signature, effective input elements and its binding map;
cbuffer member links point into that owned map. Stage/root/binding digests describe payload bytes and binding ABI,
excluding logical artifact keys and process-local property IDs. No `.ashader` format change is required.
The shared native root-signature pool also derives its key from serialized bytes and checks complete bytes on hits.
Artifact `_root_signature_hash` remains a legacy serialization field; it cannot select a native root object.
Graphics PSO wrappers retain the snapshots they consume. Compile/preprocess mutations serialize per Shader;
snapshot readers take a short separate shared lock, so they can retain the previous revision during compilation.
Failed compile/load restores mutable variant state and leaves the last published snapshot intact. Preprocess
reindexes matching pass names/keyword sets when indices change. Legacy Shader reference getters remain compatibility
APIs; concurrent consumers should use the snapshot API. Compute native publication uses the shared-future path described above; graphics Shader snapshot publication remains unchanged.

Graphics compile notifications use a mutex MPSC queue of at most 256 distinct handle/pass/variant entries, coalescing duplicates and logging/throwing
on overflow rather than spinning. Constructor-time compile cannot enqueue an unadopted Shader; the factory publishes the completed wrapper and
then emits its Ready variants. Main consumes handle/ObjectId payloads under a full registry ReadScope and validates the resolved Shader type/identity.
This notification path does not transfer live Material mutation to native compiler or recording workers.

## Purpose

### OIDN GPU interop

`Engine/Src/RHI/DX12/OidnGpuInteropD3D12` is a private owner used by the standalone spike and the production denoiser.
It uses dedicated DEFAULT/SHARED committed UAV buffers and separate exportable ready/done fences, with an
exclusive caller-owned DIRECT queue in the spike. Production external mode uses recorded wait/signal requests on
D3DCommandBuffer: completed external waits precede ExecuteCommandLists and ready signals follow it under the
submission lock. Ordinary D3DBuffer allocations remain unchanged; shared resources receive registry GPU handles.
The optional OIDN 2.5.1 C ABI is loaded dynamically from an explicit absolute runtime directory; only matching
single-node CUDA LUID devices with required external-memory/semaphore flags are accepted. There is no CPU fallback.
Normal requests poll completion without a CPU wait. Context-owned lifetime records retain sessions during native
submission and background OIDN work. Retired sessions synchronize/release on the task pool; context shutdown drains
them before descriptor/registry destruction. The lifetime list and native session state have separate mutexes.
No context pointer is captured by an OIDN worker. DLL/device/buffer/semaphore teardown remains ordered.
Optional first-hit guides use three independent RGBA32F planes (color, albedo, signed world normal) in the shared
input allocation, each `width * height * 16` bytes, followed by the existing 16-byte invalid-counter area.
The output allocation contains only color. All planes share the existing single in-flight request and ready/done
fences; no extra queue or slot is added. Filter feature changes retire the previous allocation/filter asynchronously.

本文档描述 AiluEngine rendering abstraction 与 DX12 backend 的基本边界。

主要入口：

- `Engine/Inc/Render/GraphicsContext.h`
- `Engine/Inc/Render/GpuResource.h`
- `Engine/Inc/Render/CommandBuffer.h`
- `Engine/Inc/RHI/DX12`
- `Engine/Src/RHI/DX12`

## Layers

当前大体分层：

```text
Renderer / RenderGraph
        ↓
GraphicsContext / GpuResource / RHICommandBuffer
        ↓
RHI::DX12 implementation
        ↓
D3D12 / DXGI
```

上层 feature/pass 不应无必要直接依赖 DX12 concrete type。

需要 backend-specific capability 时，优先通过明确 API/capability 暴露。

## GraphicsContext

`GraphicsContext` 是全局 graphics execution 抽象。

当前职责包括：

```text
context initialization/finalization
present
window registration
command buffer execution
sync execution
GPU resource creation
readback
shader compilation dispatch
capture
swapchain resize
GPU wait/fence
RHI command buffer submission
ray tracing capability query
GPU memory/resource maintenance
```

这仍是较宽的接口，但它是当前上层与 backend 的主要边界。

`GraphicsContext` 唯一持有 `Render::GpuCommandWorker`（`Engine/Inc/Render/GpuCommandWorker.h`、`Engine/Src/Render/GpuCommandWorker.cpp`），承担 MPSC ingress、统一唤醒、有界动态合批、连续就绪前缀按序提交，以及共用的 `PumpFrame` 调度核心。当前源码加入 generation-based Begin/Seal/CPU Complete：Main 在安全帧槽和 Setup 后 Begin，Worker 同帧消费；terminal 到达队首可等待 Seal，之后才执行 Present/EndFrame 并 Complete。Immediate pause 以 ingress sequence 为界，Worker 排空前缀、释放 `ReadScope` 后交出 Main 独占权。活动帧资源 retirement 延后到安全边界；资源 GPU owner 仍按真实提交 fence 退休。活动 group credits 为 256/128 high/low watermark，prelude 为 4096；native command-list outstanding 上限 128，节流在锁外基于实际 GPU fence。`D3DContext` 不拥有通用 scheduler，通过窄 backend hooks 与 `IBackendSubmissionPayload` 保留 DX12 descriptor/native list/Present 细节。以上 M3 源码边界当前均待运行验收。

## GpuResource ownership

GPU resource 必须同时考虑：

```text
CPU object lifetime
backend native resource lifetime
descriptor lifetime
command buffer references
GPU fence completion
```

CPU `delete`/Ref 归零不一定意味着 native resource 可以立即释放。

延迟释放/keep-alive 应基于实际 GPU completion。

`GpuResourceRegistry` has a fixed atomic directory of 4096 lazily allocated pages, each containing 256 stable slots (1,048,576 slots maximum).
Capacity exhaustion fails explicitly. `Add` installs a staged unique owner; `Publish(handle)` releases only that initialized slot's visibility.
`Resolve` acquires page/alive publication without a global mutex. A `ReadScope` covers the complete raw-resource borrow, including all record jobs
and their failure cleanup, not merely the Resolve call. Publishing may overlap these readers; generation/owner mutation may not.

`RetireAndCollect` and `Clear` require CPU reader quiescence and reject an active ReadScope. Main first joins/drains recording at the frame or immediate
boundary. Retirement advances generation and permits slot reuse while the detached old GPU owner remains separately retained until its actual
submission fence completes. Collection handles nonmonotonic fences; an unsubmitted/device-removal sentinel is not completion. Resource destruction
runs outside registry locks and the quiescent writer gate. `PublishPendingAdds/Sync` are compatibility-only quiescent operations with finished producers,
not concurrent publication APIs. Inventory borrows entries under ReadScope, releases the registry snapshot lock, then locks each resource's metadata.
Normal maintenance remains Main-owned and uses TryRetireAndCollect: busy readers skip the attempt without changing retirement lists. Admissions wait/retry
only while a normal collection gate is held; strict teardown mutation still rejects illegal readers. Gate release/notification precedes owner destructors.
Stats separate attempts/skips, pending releases/retirements, logical bytes and maintenance-attempt age. At 120 consecutive skips with a retirement backlog,
one logged CPU prefix drain retries; readers that still cannot quiesce fail explicitly. No per-frame GPU idle is added.

Recorded typed commands and asynchronous resource-create packets retain exact wrapper owners before enqueue. Handle generation therefore cannot retire
between caller Ref release and later recording. Explicit destroy packets are rejected without a drained owner transaction; normal last-Ref release still
retires through terminal actual-fence callbacks. Single-thread offscreen collection runs only after RunSync and its ReadScope exit. Ordinary offscreen
terminal admission does not force a prefix Flush; explicit immediate/rare update drains remain separate.

Creation readiness uses a single atomic fence: 0 is ready, the pending sentinel is not. `BeginCreation/CompleteCreation(revision, fence)` prevent an old
submission callback from replacing newer pending creation. Upload/name/native inventory access shares the resource metadata lock; public Texture
release/recreate drains the Main prefix before taking that lock. These locks do not retire GPU usage.

DX12 teardown stops recording and waits for GPU completion before releasing window swapchains, the GPU timer and
the root-signature cache. The native swapchain reference is released before its Streamline proxy; the queue is
released before the device proxy, and Streamline shuts down while the native device is still alive.
`IGPUTimer` has a virtual destructor because `D3DContext` owns it through the base interface.
DXGI live-object diagnostics run after both the graphics context and GPU resource manager have been destroyed;
the report is copied to the engine log and is distinct from process-exit success.

`D3DContext` also owns an optional `FsrRuntime`, independent of Streamline. When enabled, it loads the signed FSR SDK
DLLs from the `FSR` directory beside the Engine module and queries providers using the native DX12 device; it does
not proxy the device, factory or swapchain. Shutdown follows the GPU idle wait and precedes native device teardown.
FSR context creation declares inverted depth when `SystemInfo::kReverseZ` is enabled; the camera uses a finite far plane.
The RG SR pass declares its color/depth/motion inputs as `kReadSRV` (`kAllShaderResource`). FSR registers these inputs
with `FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ`, matching both native shader-read bits at the SDK boundary. Output
remains UAV. This declaration does not replace capture/replay verification of the SDK's internal transitions.
The shared SR frame snapshot takes radians from the sole `Camera::VerticalFov()` accessor directly. The legacy scene archive key remains `_fov_h`; the stored value is vertical degrees, not horizontal.

DX12 depth-stencil conversion keeps `DepthEnable` enabled whenever depth writes are requested, including
`ZTest: Always` / `ZWrite: On`. Unconditional depth-copy passes must still enable the depth stage to write `SV_Depth`;
turning off the comparison alone must not suppress their writes or preserve stale pooled depth contents.

`GPUVisibleDescriptorAllocator` owns CPU staging pages in address-stable storage. Each allocation borrows a
`DescriptorPage*`; appending pages must preserve every existing page address until allocator teardown. Staging
page growth is separate from the fixed shader-visible MainHeap and its persistent bindless regions/descriptor ring.

## Command submission

区分：

```text
record
submit
CPU completion
GPU completion
```

提交函数返回或 command list record 完成不意味着 GPU 已完成。

`GraphicsContext::FlushPendingCommands` is owner-only (Application Main when present). In an active async frame, Worker drains through the requested
sequence and acknowledges only after dispatched jobs join and its `ReadScope` is released; Main then performs exclusive Immediate work while the
Worker is paused. A sealed frame must complete first, and a queued terminal is excluded from an earlier pause prefix. Flush/CPU completion does not
imply GPU idle. Native Graphics PSO/RenderTexture creation retains its allocation-only inline path without nested retirement. Reentrant/foreign-thread
drains are rejected. Stop changes the cancellation epoch; an incomplete/cancelled operation propagates failure. Failure cleanup joins dispatched
record jobs before cancelling lists/groups and discards aborted frame statistics rather than returning successful completion. This implementation
awaits M3 runtime validation.
Frontend terminal packets capture their release set; actual post-submit callbacks retire it, while cancellation returns unsubmitted releases.

`CommandBuffer` 的暂存 viewport 是一次性状态：绑定 render target 时消费；`Clear()` 必须重置未消费值，避免池化复用把旧尺寸带到下一个目标。
DX12 绑定 render target 时还需按当前 RTV/DSV 的最小有效尺寸裁剪 viewport 和 scissor，保证最终提交的绘制区域不越过任一附件；command buffer 缓存重置不能替代此校验。

需要复用 upload/default resource、descriptor、frame arena 或删除资源时，应基于 fence。

## Frame resources

资源按多个 frame slot 轮转时：

```text
slot reuse
```

必须晚于 GPU 对该 slot 上一次使用完成。

任何优化 upload ring、FrameBufferArena、descriptor arena、per-frame buffer 时都应保留这一约束。

The frontend upload phase opens only after `NewFrame` safely resets its slot and closes before frontend Present/EndFrame terminal admission.
Updates outside that phase (initialization/prelude or setters after terminal close) use owned persistent upload storage. They cannot borrow bytes
that the next NewFrame may reset. Phase-local updates retain the existing frame-slot path; the phase flag does not replace CPU joins or GPU slot fences.

`RenderingStates` separates Main-owned frontend counters, group/batch-owned recording data and the backend accumulator. Terminal admission transfers
remaining frontend counters with their frame identity. CPU frame completion publishes a mutex-protected copy; `DisplayData()` returns that value,
so a reader never borrows the mutable accumulator or a buffer being overwritten. Aborted frames discard their data. Batch-duration sums and maxima
remain distinct from frame wall time and submission timeline measurements.
RecordCommandGroup attaches sealed frontend counters, group count and submission index before ProcessGpuCommand: Present/EndFrame can submit the
native list from that call, so appending those statistics afterwards would miss that submission's merge.

## Resource state tracking

`RHI/Types/CommandTypes.h` defines execution Access, Stage and Queue independently of creation Usage and native states.
It reuses explicit texture mip/layer/aspect ranges and validates buffer byte ranges against requested bytes.
`CommandBuffer::RequireAccess` records the descriptor in the existing state packet; native recording resolves its stable resource handle,
validates permissions and ranges, and delegates to resource wrappers so immutable Upload versions and fixed heap states remain intact.
This context records on the graphics queue; other queue requests fail explicitly. The external OIDN Fence protocol remains an interop boundary,
not a production multi-queue scheduler. Waits precede all lists in a submission batch and signals follow all lists.

Legacy `EResourceState` now has engine-owned bits. Checked mappings in `DX12/D3DResource.h` reject unknown masks and invalid write/read unions;
native states are never obtained by casting a public enum. `D3DCommandAccess` converts typed shader stages to Pixel/NonPixel SRV states,
keeps AS state exclusive, and maps explicit UAV/alias ordering independently of transitions. Common and Present have distinct public identities;
both map to native zero, and transitions between them emit no empty native barrier. Presentation remains restricted to swapchain ownership.
View binding keeps its exact immutable resource and subresource range, with the existing full shader read mask for legacy bindings.
The retained-native access bridge also checks fixed Upload/Readback heap states and retains those resources without inserting transitions.
BLAS recording updates a command-local geometry descriptor copy when its selected vertex allocation differs from the cached creation address;
the original geometry metadata remains immutable and the command retains the selected allocation through submission completion.

Public attachment Load/Store/Clear values live in `RHI::RenderPassAttachmentDesc`. `D3DRenderPassAttachment` converts them to native beginning/ending
access and typed clear values. This converter does not change the existing frontend-generated legacy clears or consume legacy store metadata;
RenderGraph pass migration remains separate. Clear depth is explicit and renderer reverse-Z policy does not live in the physical TextureDesc.

Queue prelude transitions use exact equality against a command list's first requirement. A wider read mask being
access-compatible does not change the native state to that first requirement. Local compatible reads keep their
existing wider state, so subsequent local transitions and committed final states agree with emitted barriers.
`D3DContext` resolves lists in submission order under the submit mutex; planned states and committed states use
the same per-native `ResourceStateId` and per-subresource protocol. Queue state retirement follows native resource
destruction notifications, rather than the destruction of a high-level object or a temporary `D3DResource` copy.
Recorded lists keep their existing native references until cancellation or Fence completion; external SDK owners
keep their original completion protocol. Native callbacks enqueue exact IDs without retaining native resources or
calling the context. Submission/frame-boundary collection removes those IDs under the submit mutex only after its
conservative submission Fence completes. This preserves the command pool's completed-reference release required by
`ResizeBuffers`; cached pool resources remain live and retain their states.

Batch planning uses a read-through overlay of only touched state IDs under the same submit mutex; the M2 boundary
and subresource algorithm is shared with ordinary queue tracking. New map capacity is prepared before native
execution, and a successful queue Fence signal is followed by allocation-free node transfer/move of final states.
A preparation failure discards the overlay. A failure after command owners enter execution stops further queue
submissions and keeps those owners pinned; it does not pretend GPU work rolled back or implicitly wait for idle.
Explicit drain/shutdown remains available. Debug frame metrics distinguish per-list touches from unique per-submit
state touches, new entries, cumulative retired entries and pending native destruction events.

Barrier batching preserves UAV and aliasing boundaries. Global UAV barriers enter the same ordered cache as
resource-specific barriers; transition merging never scans across either kind or overlapping whole/partial
subresource ranges. Aliasing endpoints retain native references in the existing command-buffer Fence lifetime.

The explicit tracking policy retains D3D12's permitted buffer decay convention: after an ExecuteCommandLists
boundary, COMMON or a promotable prior state can be the next transition's BeforeState. It does not claim buffers
physically remain in their last non-COMMON state after execution. Non-simultaneous textures explicitly transitioned
on DIRECT keep their tracked state. Upload resources stay GENERIC_READ and Readback resources stay COPY_DEST;
production Buffer/Vertex/Index wrappers bypass ordinary transitions for Upload heaps. Swapchain imports register
DXGI's actual initial COMMON/PRESENT, and acceleration structures register their actual creation state.
Owned Vertex/Index wrappers cache heap classification alongside each physical allocation and refresh it on replacement;
external GPU streams still select their command-local versions. Unavailable metadata uses the original query fallback without writing shared recording-time cache.
Command-list RequireState validates the public mask before tracking; native state mapping is performed when emitting transitions, not for validation alone.
See [Microsoft's barrier and decay rules](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12).


RenderGraph 描述 logical usage，DX12 backend 执行具体 state transition。

Resource state tracker 应明确：

- state 的 storage owner；
- whole-resource/subresource；
- command-list local state；
- queue/global final state；
- transition merge；
- cross-queue synchronization。

不要让多个 tracker 各自把自己当作唯一真实状态而没有同步协议。

## Uploads

Physical buffers use `RHI::BufferDesc` (`u64` requested bytes, creation usage, memory visibility) from
`RHI/Types/Buffer.h`. The DX12 factory validates device limits and maps memory to DEFAULT/UPLOAD/READBACK and
their initial states. Only native Uniform allocations receive 256-byte padding; padding does not extend the
logical upload/readback range. `Render::BufferDesc` remains an input compatibility DTO. GPUBuffer converts it at construction into
`BufferCreateDesc`: the physical description, owner-held `DefaultBufferViews` (explicit raw/typed/structured/AS SRV/UAV descriptions and
private-counter creation policy), and upload stride. It does not retain the DTO or duplicated physical fields. The full create request participates
in pool equality/hash; upload stride also enforces CPU upload element-size compatibility.
Legacy read-only and Constant defaults are interpreted according to their previous effective native behavior,
including ignoring dormant create-UAV bits, rather than creating unsupported writable upload resources.

GPUBuffer, Vertex/Index wrappers, frame/command upload pages, constant suballocation pages and readback leases
share the buffer factory. Existing registry handles, native `D3DResource` state identities and retirement owners
remain in place. Upload allocator pages serve differently aligned suballocations; their private CopySource descriptor
does not replace the Uniform alignment checks at root-CBV allocation/binding. Dedicated DXR build and SDK interop
allocations retain their specialized paths. An AS buffer created through the common factory has AS-only usage and
fixed native state; ordinary byte upload/copy/readback APIs reject it.

GPUOnly versions copy from existing frame/persistent upload allocations and retain their native source until the
command's Fence completes. CpuUpload updates keep a CPU shadow of requested bytes to preserve an unchanged suffix
on prefix updates, and each recorded list owns immutable native versions selected by `(handle,generation)`.
GPUOnly SetData before native creation stores one persistent immutable upload version, without a second heap CPU shadow.
Version construction and its strong-owner publication share the resource metadata lock with native Upload. Native creation/recreation
uses a value snapshot plus owner pin and copies directly from that native upload page; it does not allocate/copy a command-local staging page.
That creation boundary invalidates the command's handle-generation dedup entry before copying/registering the initial version, because a new
destination native can share the old handle/generation. Captured older versions can then restore their correct bytes after recreation.
Only a persistent owner proves an initial recreation source; ephemeral frame-slot data remains governed by its captured binding/ticket lifetime.
The requested-byte CpuUpload shadow and prefix-update behavior are unchanged.
Returning to an older version selects its native allocation again; GPUOnly returning to an older version records
another copy. Cancellation or Fence-ready command cleanup releases both caches. Parallel lists do not replace
the shared GPUBuffer native pointer. Backend recording must resolve through `D3DCommandBuffer::ResolveBufferResource`
or `GetGPUVirtualAddress(command)`; the no-command native accessor exposes the base allocation for discovery.
The existing frontend mutation / record-job join boundary still applies. Draw packets capture owned VB/IB binding snapshots; GPU stream handles,
stride/count/format and `BufferDataVersion` are selected at frontend recording. Indirect arguments, copies, readbacks and bindings likewise carry
their selected version. `BufferDataVersion` and bulk binding entries remain POD; packet/CommandBuffer → SubmitParams/CommandGroup owner sidecars pin
persistent upload wrappers. Native lists retain the selected COM versions through their submission fences, rather than re-reading mutable current data.
Dynamic vertex streams accept null SetStream data to restore allocation. Recreating a VB/IB native clears its wrapper-owned binding snapshot cache;
already recorded packets retain independent older snapshots, while the next capture describes the new allocation.

Frontend CommandBuffer recordings cache repeated CPU geometry captures by stable buffer handle/generation and a dedicated binding-cache revision.
The token advances for CPU data/count, stream/layout and native allocation changes, including IB Resize; GPU-backed vertex streams publish zero
and continue full capture because a child GPUBuffer generation can change independently. This token preserves the existing authoring/recording
synchronization contract and does not make concurrent source mutation legal. Each draw still owns its snapshots. The fixed, bounded cache only
borrows a Ref inside a successfully committed packet; Clear, TakeCommands and destruction invalidate its recording epoch before owners can move
or die. It adds no physical-backing reader, changes no draw batching, and leaves native-list resource ownership and actual Fence retirement intact.

### Allocation-only buffer readiness

`GPUBuffer::CreateSync` distinguishes synchronous native allocation from GPU initialization. A new buffer factory call accepts no initial data;
for ordinary storage, CPU allocation/views suffice and the factory sets created fence 0, so an unrelated in-flight queue fence cannot suppress
its first valid command recording. The physical `RHI::BufferDesc` overload applies this allocation-only rule to GPUOnly, CPUUpload and CPUReadback.
The legacy overload checks the converted owner counter policy: Append and IndirectArguments may imply Counter, whose zero-initialization records a GPU copy.
Those buffers retain their actual creation fence and cannot report ready before that initialization completes.

FrameResource uses this factory for its primitive-index and Scene structured buffers, plus first allocation or growth of per-View area-light buffers.
The asynchronous `Create` path, later versioned `SetData` copies, registry publication and native retirement remain unchanged. No global GPU wait is added;
created fence 0 describes allocation readiness only and never certifies later uploads or GPU results. `BUFFER-READBACK` includes a gated DIRECT-queue
regression that distinguishes allocation-only readiness from normalized implicit-counter initialization; the existence of that check is not a runtime PASS.

Resource upload recording distinguishes actual GPU work from CPU-only updates. Dynamic CpuUpload VB/IB updates complete their creation revision
with fence 0 and do not submit/signal an empty native list; an unrelated in-flight queue fence cannot make these CPU bytes unready. Static copies
and other uploads that record GPU work retain their actual post-submit fence. The geometry gate oracle checks zero SetData fence increment and
immediate VB/IB readiness, keeps subsequent real draws in flight, then validates both draws' pixels after explicitly releasing the gate.

### ConstantBuffer slice storage

Legacy ConstantBuffer storage uses GpuResourceManager's committed UPLOAD pages, each containing a FreeRangeAllocator.
This pool accepts only 256-byte alignment, uses checked u64 sizes/IDs, and grows beyond its default 2 MiB page for a legal large request.
Native buffer Width and range capacity match. Stable shared pages own the persistent Map and native COM reference.
The old RHI Page free-list/frame-retirement implementation is removed; DescriptorPage and UploadBuffer::Page remain separate.

A move-only Allocation owns one exact slice token. The token holds its page without a raw manager/context pointer;
the manager keeps a weak-token record with the exact range. D3DConstantBuffer retains that token in the native command before recording the root CBV.
Unexecuted cancellation or actual Fence-ready command cleanup releases command leases; execute followed by failed Signal remains pinned.
ReleaseSpace returns a range only after its token expires. It uses no frame age or GPU wait, retains at most two empty default pages,
and drops empty oversized pages. Native initialization failure and discarded-page final Unmap/COM release occur outside the pool mutex.
Stats count pending expired-token records as allocations until collection; they are not free bytes.

~~~mermaid
flowchart LR
    CB[CB Allocation] --> T[Exact slice token]
    CMD[Command through Fence completion or cancellation] --> T
    T --> P[Shared mapped UPLOAD page]
    M[Manager record] -. weak token .-> T
    M --> P
    P --> R[FreeRangeAllocator]
    M --> C[Collect after token expires]
    C --> R
~~~

ConstBufferPool nodes become reusable only after FrameResourceManager returns to their slot and waits for its final submission Fence,
and the storage token is exclusive to that buffer. A delayed recording can therefore prevent overwrite after slot availability is published.
Requested bytes refresh independently of capacity. The token protects lifetime/reuse; it does not authorize concurrent SetData writes.
Dynamic Vertex/Index rebuilds retain old mapped storage through the initial-data copy and recorded native references through their Fence.

上传路径优化时区分：

```text
CPU staging copy
upload heap allocation
copy command
resource state
GPU use
frame lifetime
```

减少 `memcpy` 次数是局部优化，不能破坏：

- alignment；
- lifetime；
- overwrite safety；
- command ordering。

## Readback

Buffer readback checks CopySource and logical requested bounds, records `CopyBufferRegion`, waits for its own copy
Fence, then consumes the bytes while the READBACK resource remains mapped. Async callbacks run on the existing
JobSystem worker path and capture the source COM reference, Fence, callback and destination lease by value.
ReadbackBufferPool stores weak lease tokens; a resource cannot be reused or collected while GPU copy or CPU callback
holds a strong lease. Map/callback exceptions unmap and release ownership. CommandReadBack uses the same completion
protocol. A callback's mapped pointer is borrowed only for the callback duration; destination pointers passed to
GPUBuffer::ReadBackAsync must remain valid through completion. This does not extend the frontend object's general
threading contract or give texture capture a new buffer owner.

Readback 路径通常会引入明显 GPU→CPU synchronization。

不要把同步 ReadBack 放入普通 render hot path。

调试/capture 功能应和 runtime rendering path 隔离。

Texture capture copies the completed readback bytes and preserves subresource footprints before invoking its callback. Its mapped-readback log records
session/readback/frame identity and byte size; it does not scan every byte for diagnostic nonzero/max-byte counts. Content validity belongs to the capture
consumer's image or numeric checks, separately from transport completion.

## Swapchain resize

Resize 属于危险的资源生命周期边界。

修改时检查：

- backbuffer references；
- RTV/SRV references；
- outstanding GPU work；
- viewport/scissor；
- RenderGraph imported handles；
- window/editor target cache。

当前 `GraphicsContext::ApplyPendingSwapChainResizes` 表达了“在安全 frame boundary 应用 pending resize”的方向。

## Ray tracing

硬件/inline ray tracing capability 通过 GraphicsContext 查询。

上层 feature 应以 capability 为条件，不要通过 concrete adapter/device 强转判断。

DXR 使用 `D3DCommandBuffer::SetRayTracingPipelineState` 设置 native state object，同时使 graphics PSO 缓存失效。
Compute 与 DXR 都会替换 command list 的 native pipeline state；之后的 Draw 必须重新绑定 graphics PSO。

TLAS build packets own a `RayTracingSceneBuildSnapshot`: the DX12 build description, exact scratch/TLAS/instance storage and referenced BLAS natives.
Dispatch bindings own a separate scene binding snapshot with its TLAS native version and SRV allocation. Later Main scene edits or TLAS replacement
do not change an already recorded command's inputs. BLAS packets own captured vertex/index bindings and wrapper pins; replay validates stride,
index/count/ranges and topology against the captured geometry before issuing the native build. Scene authoring mutation remains owner-thread work.

## Compute texture array SRVs

DX12 2D RenderTextures publish a persistent bindless Texture2D SRV when uploaded, including R32_FLOAT exposure
history textures. Re-upload refreshes the descriptor without allocating another index. The texture owns the index
and releases it at destruction after the GPU resource registry's fence-based retirement. Array and cube render
textures retain their explicitly bound views and are not published into the Texture2D bindless table.
Graphics pipeline binding installs each reflected global bindless SRV/UAV table, matching Compute and DXR.
The native root-slot cache handles root-signature/descriptor-heap changes; an allocated descriptor index alone
does not make a bindless resource accessible to a draw.
Graphics root signatures declare these arrays at their allocator capacity with volatile descriptors/data, rather
than as individual static SRVs/UAVs. SRV/UAV heap regions contain heterogeneous resource dimensions; only the
indices actually accessed by the shader must match its resource type. Shader ABI version 3 invalidates cached
graphics root signatures that used the previous single-descriptor layout.

`ComputeShader::CaptureDispatchState` selects the main SRV for a default `Texture2DArray` binding
(`_sub_res == UINT32_MAX`), exposing all array layers to shader indexing such as directional CSM.
An explicit array subresource binding retains its single-layer/mip view; UAV selection is unchanged.

## Resource views

`RHI/Types/{ResourceView,TextureView,BufferView}.h` separate view interpretation from physical resource creation.
Texture views specify type, dimension, typed format, aspect, mip/layer range and an explicit 3D W-slice window.
W slices are not array subresources. Defaults are constructed by helpers with concrete counts; the new descriptors have no default-range sentinel.
Buffer views specify byte offset/size and Raw/Structured/Typed/CBV interpretation; UAV counters name a separate resource and byte offset.
Validation checks creation permissions, format compatibility, device capabilities, range/overflow and backend alignment before native descriptor creation.

`ViewHandle` is a borrowed identity into a resource-owned cache. Device identity, existing registry index/generation, exact native allocation version and
view index prevent a stale view from resolving to a recreated resource. It is not serialized and does not own a wrapper or introduce another registry.
Cache creation and hits are mutex-protected; hash buckets compare complete normalized descriptions. Resource replacement still requires the existing
owner synchronization boundary; concurrent creation does not authorize concurrent resource recreation.

DX12 texture and buffer cache entries retain their exact native resources, including an optional independent UAV counter.
Binding retains those resources in the command and copies staging SRV/UAV/CBV descriptors through the existing M1 recording/Fence protocol.
Clearing a cache invalidates borrowed handles without invalidating already-recorded native references and immutable descriptor copies.
RTV/DSV CPU descriptors are consumed during native recording; the command retains the resource through GPU completion.
A read-only depth/stencil view has a distinct `TextureViewDesc::_read_only_depth_stencil` cache identity; the native DSV uses
READ_ONLY_DEPTH and (when present) READ_ONLY_STENCIL. Read-only target commands require DepthRead, preserve the contents,
and reject depth/stencil writes through the typed access contract. A simultaneous SRV uses the graph-declared combined read state.
Legacy texture selectors and ImGui handles remain adapters to these caches; the ImGui bridge still requires an explicit ImGui recording owner.
Texture wrappers derive default views from the physical description through `DefaultLegacyTextureViewDesc`; the wrapper supplies a single-group-array
hint for one-layer 2D arrays and one-cube cube arrays, whose shader view types cannot be recovered from physical layer count alone.
Buffer inventory reads physical size/usage/kind and default-view element geometry (SRV first, otherwise UAV). Typed stride follows format bytes;
raw elements use four bytes; buffers with no default view report unknown/zero element geometry. Explicit cached views do not silently select a default.
Legacy binding and attachment lookup delegate state selection to the cached view's exact mip/layer/aspect range. The old 16-bit selector ABI rejects type-partition
overflow and the reserved full-SRV value instead of wrapping into another view; larger selector ranges require the structured API.

CPU Upload explicit buffer views refer to the native snapshot captured at creation. Legacy current-data binding selects command-local immutable versions
and builds temporary staging descriptors through the same converter; it does not accumulate every command version in the resource cache.
An explicit handle never silently changes native version. Native descriptor borrowing is tooling-only and requires quiescent recreation.
If a command has already selected a different Upload version, explicit binding rejects it; otherwise it binds the captured snapshot without selecting current data.
A fresh request after external-counter recreation replaces the matching cached view in place and advances its view generation, invalidating the old borrowed handle.
Already-recorded commands retain the previous counter snapshot and descriptor copy through their Fence; repeated counter recreation does not retain every historical
version in the main resource cache. Swapchain attachment views borrow the existing context-owned RTV descriptor; their cache is cleared before `ResizeBuffers` releases backbuffers.

## Change checklist

Frontend CommandBuffer owns each placement-constructed packet until TakeCommands moves the packet list into a worker group. It may record new packets after that
transfer; overlapping operations on the same frontend are unsupported. Debug guards reject overlapping mutations and protect the synchronous packet traversal.
Cancellation and frontend destruction dispatch each concrete
packet destructor before returning its raw payload. Packet objects have no byte-reset operation. Material binding frame data remains borrowed from the existing
frame slot, so record jobs must join before that slot is reused.
Immediate synchronous processing borrows the frontend packet list and holds the same Debug mutation guard throughout its traversal.

Native recording adopts temporary RT pool leases from the group; submission or cancellation releases those leases. Native resource, descriptor, pipeline and barrier
references remain protected by the native list's completion fence. Post-submit callbacks mean submission, not GPU completion. All lists receive their known fence
before callbacks run; a throwing callback does not suppress other callbacks and is rethrown after the batch callback drain. Worker Stop joins recording jobs before
canceling groups; graphics teardown also drains a single-thread worker queue before destroying the frontend and packet pools.
Failed metadata recording cancels its FrameDebugger session after all recorders join. CancelCapture requires this quiescent boundary and releases the session;
it does not publish an incomplete capture as Ready. Stop preserves an existing Ready capture when no session is armed or active.

修改 RHI/DX12 时检查：

- Debug layer（任务需要时）；
- native resource lifetime；
- descriptor lifetime；
- frame slot；
- fence；
- resource state；
- command list reset/reuse；
- swapchain；
- multithread record/submission；
- RenderGraph integration；
- capture/readback path。

## Shader binding layouts and snapshots

`RHI/Types/Binding.h` defines SDK-independent shader visibility, binding types, register namespaces, array counts,
push constant byte ranges and typed binding values. Layout normalization sorts complete fields; canonical equality/hash
exclude pointers and native root slots. Register spaces and shader property IDs are separate from backend root parameters.
`ShaderBindingLayout` stores the canonical resource layout and its explicitly compiled root-slot mapping alongside the existing property lookup.
Reflection merge rejects incompatible same-name declarations, overlapping registers and unsupported legacy array bindings.
For `ConstantBuffer<T>`, the single same-named struct proxy at offset zero represents the root buffer rather than an independently named member.
Reflection preserves that root CBV and its padded byte size; it does not insert the proxy over the root property.
VS/PS/GS/Compute preserve their reflected stages; DXR library visibility conservatively includes all ray stages.
DXR library merging excludes independent Compute/Graphics entry points carried by shared includes, retaining ray entries
and library helpers. An unregistered resource belonging to an unrelated Compute entry is not a DXR root binding;
invalid bindings of actual shader/ray/helper owners still fail validation.
Current native root signatures use ALL visibility, so stage-disjoint register aliases are explicitly unsupported.
Graphics PrimitiveDraw explicitly records a 16-byte push constant block; a same-named compute buffer remains a CBV.

Artifact format 3 / binding ABI 4 preserve descriptor counts, stages and push constant metadata and invalidate older cached artifacts.
Hydration validates the same layout and legacy root-slot constraints as compilation and compares the actual serialized root parameters,
signature flags and static samplers against reflection before publishing a new map. The existing root-signature blob cache
continues to own/reuse native signatures; no new per-draw root-signature cache or binding-set registry exists.

DX12 `BindBindingSet` consumes caller-owned immutable values during recording, resolves exact view/sampler/publication identities,
and binds through the shader's root mapping. It validates the complete set before changing root bindings. Views use the existing
M9 cache and command retain protocol; root CBVs preserve the selected immutable upload allocation. After recording, descriptor
copies and native resource references are retained by the existing command recording owner and successful queue Fence.
The set vector itself need not survive native recording. Concurrent mutation of the set or recreation of its resources is unsupported.
Legacy Material/Compute/Global setters remain adapters with their existing precedence and snapshot behavior; stale resources and
mistyped bindings fail explicitly rather than retaining a previous draw's root contents.
Graphics draw replay resolves frame-snapshot handles and buffer versions into recording-context-owned compact binding records.
These records borrow resource pointers only during recording and omit resource names and compute state. Their vector preserves
snapshot order, including repeated CBV slots; binding still uses the existing command retain, descriptor and submission Fence protocol.
An explicit `Material::SetBuffer(name, nullptr)` survives graphics capture as an invalid resource handle with its declared SRV/UAV buffer type.
A valid handle that no longer resolves still fails as stale; a never-supplied resource is not implicitly replaced with null. Local explicit null retains
material precedence over global bindings. DX12 derives structured/raw/typed null-view metadata once from the published shader bytecode; unsupported
or array null bindings fail explicitly. The descriptor manager lazily owns immutable null staging descriptors and copies them through the ordinary
recording-owner/Fence path. Null-to-real changes and native view-kind changes still update the actual graphics root table. This contract applies to
legacy graphics material buffer bindings; it does not add implicit null texture, CBV, compute or typed BindingSet support.
Compute/DXR authoring setters and global constant copies check the existing 1024-byte CPU shadow range. A larger reflected
CBV remains legal when explicitly supplied as an external buffer; attempting a default internal snapshot or an out-of-range
authoring write fails explicitly. Hot-reload shadow restoration copies only compatible, bounded member ranges.
Legacy graphics UAV declarations select a mip-zero typed Storage View and bind the Graphics Root. The old default
resource selector does not select an SRV for a declared UAV. Explicit non-default storage selectors require the typed view API.

Bindless publication handles add allocator owner, allocation generation and reflected view type to the existing stable shader index.
Owner IDs come from one Engine export even for allocator fixtures compiled in another module. Resolution rejects unpublished,
released, reused, foreign-owner and mistyped handles. This does not replace M1 publication/producer/recording/Fence retirement.
Texture/buffer tables remain at space8/space9 and the sampler palette at space11. One typed value identifies a publication inside
the shared table; a sampler handle identifies an immutable palette entry. Shader constants still carry the established indices.
Bindless resource access/state declarations remain the caller's responsibility. Ordinary multi-descriptor arrays require a future
contiguous-table adapter; the current legacy adapter rejects them rather than binding only their first element.

## Vertex input slot contract

Capacity-invariant SetData on an existing dynamic mapped CPU-upload VB/IB can run on its authoring job. The fast path uses the existing metadata lock,
cached flags/bounds and the shared native-backing owner's reference count; it does not query heap properties, scan command pools, wait for GPU work,
allocate a replacement vector or recreate the resource. It updates the mapped bytes and CPU shadow together. Bindless aliases retain the legacy
mutation boundary because their consumers are outside the tracked CPU-geometry backing. GPU-buffer-backed streams use their captured data versions
instead of this mapped-CPU mutation fast path.

Each physical geometry backing has one cached owner. Command snapshots retain it, and native recording retains that same owner through the actual
submission fence, including BLAS and legacy Index binding. An authoring-only snapshot cache can be dropped before the exclusivity check; changing a
binding snapshot's topology/count does not give it a different physical owner. Main may use the existing COW resource path on conflict; a job rejects it.
FrameResource NewFrame waits for the reused slot and releases completed native owners once before UI preparation, so SetData never performs that scan.
The command-list pool collector snapshots candidate references without reserving the whole free set. Before each cleanup it rechecks availability and
GPU readiness under the pool mutex, claims only that list, destroys retained owners outside the mutex, then returns the successful claim. Concurrent
NewFrame/queue collectors and recorders arbitrate each current claim; a failed cleanup leaves only its own list pinned. The fixed128-list capacity
still rejects genuine checked-out exhaustion without a safely waitable submitted fence; retirement does not enlarge the pool or add a frame wait.
This protection covers the snapshot/retain protocol. Raw NativeResource()/Resource() borrowing still requires the existing externally synchronized contract.
No frame-upload arena is borrowed by this path, so its lifetime proof uses backing ownership/fences rather than an upload-phase token.

Gizmo line and texture-quad streams use dynamic CPU-visible vertex buffers with bindless vertex SRVs disabled. Geometry groups are indexed by the
actual FrameResource slot and Submit order in that source frame, so an earlier View retains its own world/screen/texture backing. A producing call
must match the producing Frame ID; standalone callers provide an explicit context rather than inferring backend progress. NewFrame waits for that
slot's matching CPU ticket and actual final GPU fence, then releases completed native owners before reuse. Warm, uniquely owned backing uses the
existing mapped-copy fast path; retained external snapshots/capacity changes preserve legacy Flush/copy-on-write safety fallback. First group or
texture-buffer creation can still require an explicit synchronous operation. This is not a promise of zero special drains, an extra frame slot or a
larger CPU queue. Mesh, instanced-mesh and texture-SRV paths retain their existing ownership rules.

DX12 input slots use the shader reflection register / VertexBufferLayoutDesc::Stream. Reflection enumeration order is
not the binding slot: system-value inputs such as SV_INSTANCEID can make them differ. Compiled and hydrated layouts
must keep the same slots. GPU-backed vertex streams may rotate without recreating their VertexBuffer; stream changes
advance its view version, and native resources/addresses refresh before resource-state transitions and vertex binding.

Runtime PSO producer counts (`runtime_create_total`) include driver-library hits. The DX12 frame log separately
reports `native_library_hits` and `native_create_attempts` (library misses followed by ordinary native creation),
including Graphics and Compute. Neither counter is a draw-skip rate; actual missing-PSO draws use
`pso_draw_skipped`. Recipe queued counts are cumulative records visited by the per-frame resolver, including stale
records, rather than the total snapshot length (`recipe_seen`).

## Graphics PSO lookup identities

`RHI/Types/PipelineDesc.h` owns SDK-independent graphics/compute descriptions: shader content identities, resource binding layout,
rasterization, independent color/alpha blending for eight targets, front/back stencil, vertex attributes/bindings and multisampling.
Validation rejects malformed raw descriptions before normalization; canonical bytes use explicit fields and exclude publication revisions,
pointers, viewport/scissor, blend constants and stencil reference. Shader snapshots remain the bytecode/root-signature owners.

Graphics requests adapt legacy state once on a cache miss, normalize/validate the public description, and use `DX12/D3DPipelineDesc`
to build their owned native input layout and effective native state. The request retains semantic strings and shader snapshots for asynchronous
creation and command retirement. The existing native field serializer remains the backend persistent key adapter (key schema 2);
pipeline libraries reject older key schemas. Recipe file/state schema 2 also rejects old records rather than publishing a mismatched PSO.
Recipe replay restores all native input fields, including instance rate and sparse slots, and checks the complete effective state against the record.
Vertex buffer stride is dynamic: replay keeps a sufficient current stride or uses the minimum attribute extent, without making it part of the native PSO key.

IA list/strip topology is command-local. Requests sharing one native topology family can share a cached PSO; binding reads the recording context's
exact current topology, never the first cached request's list/strip choice. Explicit public-description callers configure this command state as well.
The current shader snapshot adapter supports VS/PS/GS; tessellation and mesh pipelines fail explicitly until their bytecode ownership is supported.
Unsupported independent constant-alpha color blend factors also fail explicitly. Legacy default reverse-Z/CW/blend behavior is retained;
explicit front-face, Never depth testing and stencil failure operations now map their requested meaning rather than the old omitted fields.
Legacy vertex layout authoring still uses bounded byte fields; artifact hydration explicitly selects absolute offsets to avoid adding offsets twice.
Color-only cubemap generation and irradiance/reflection filter shader passes explicitly declare Always/no-depth-write instead of inheriting Opaque depth defaults.
An enabled depth/stencil state without the required attachment remains invalid in the public and legacy pipeline validators.

Graphics command recording first looks up a process-local `RuntimePsoKey`: a globally unique published shader
snapshot ID, pass/variant, topology, blend/raster/depth fields and render-target formats/count. Hashes select buckets; field
comparison decides equality. The snapshot owns its input layout, so a separate caller vertex-layout ID is not
part of this key. Snapshot IDs are never persisted and do not depend on pointer reuse or per-shader revision.

`GraphicsPipelineStateMgr` owns runtime aliases to the existing canonical `PsoEntry` objects under `_pso_lock`.
Only a runtime miss builds the immutable native request, canonical bytes and persistent `PsoKey`. The captured
snapshot is passed into that build, avoiding a second capture and associating the runtime identity with exactly
the content used. Canonical collision validation, Pending/Failed state, explicit retry and single-flight creation
remain shared across aliases. Content-identical snapshots may share an entry; context revision tracking follows
the currently captured snapshot rather than the canonical entry's original request. Aliases live until manager
destruction, matching the canonical cache lifetime; shutdown rejects new runtime lookups and registrations.


## Submission diagnostics and native capture

Submission profiling is opt-in. `RenderingStates` publishes a bounded per-source CPU-complete history only after ticket CPU publication and before
returning frame credit. Main drains it without asking the Worker to complete each sampled frame. Separate preallocated event/GPU rings expose overflow;
overflow or missing identities invalidate diagnostic completeness. Latest display data and the legacy profiler are not an exhaustive submission history.

The DX12 submission timer uses six timestamp queries and three independent 16-byte readbacks indexed by actual ticket slot/epoch. Begin precedes the
first submitted queue prologue barriers; end/resolve is recorded at the terminal list's tail. Bound Main immediate submissions also carry
timing-only attribution, without changing their recording context or resource ownership. Unbound/pre-slot work is outside this interval. Only the actual terminal queue fence authorizes readback.
A pending prior generation cannot be overwritten; missing/failed/unfenced samples remain explicitly invalid or pinned. Tail collection may wait once
for the maximum pending fence after finite CPU drain. Disabled timing uses an atomic fast gate and allocates no per-frame timing state.

This DIRECT timestamp interval includes queue holes and external waits; it is not GPU busy time and is not aligned to the CPU steady clock. External
queue waits are reported. The legacy `GpuLatency` value measures a CPU window-fence wait; logic-to-terminal-return is a CPU latency proxy, neither is
physical input-to-display latency. Sparse pool capacities, shared backing and DXGI residency are separate memory domains.

Active PIX and RenderDoc capture state is touched only by the ordered native consumer or after recorder retirement. Main snapshots request parameters and publishes
a pending/ready handshake; capacity two cannot trigger capture before serialization admission. RenderDoc uses explicit Start/End rather than an
uncancellable queued trigger. Abort atomically claims active captures, ends/discards them when supported, resets local latches and never launches UI.
A failed SDK cleanup result is reported; resetting local admission state alone does not prove SDK cancellation.

## Scoped debug message capture

Debug validation tooling uses an exclusive `D3DDebugMessageCapture` at serialized frame boundaries. It prefers
`ID3D12InfoQueue1` callbacks and falls back to `ID3D12InfoQueue` polling. A context-owned shared preservation token
prevents all three normal frame drains from clearing the queue while capture is active. The capture retains the
queue and token through context teardown; explicit `Finish()` follows GPU/producer completion before results are published.
Polling reports queue truncation, unexpected clears and retrieval filters as incomplete evidence. Existing storage filters
remain unchanged. Messages stored before capture construction are outside its scope, matching callback registration semantics.
Retrieval-filter responses must contain a complete native filter structure. A capture tool's dummy InfoQueue that returns success with zero bytes
is unavailable validation evidence and is explicitly rejected. Running a tool capture without this probe does not establish zero Debug errors.

## Native window backbuffer discovery


UnregisterWindow removes its backbuffer from RenderTexture discovery before retiring the swapchain GPU resource.
Resource destruction remains deferred to the registry fence. Deferred swapchain destruction conditionally removes only
its own discovery entry: a new host may already have reused the old Window address. This keeps UI window snapshots
from recording clears for retired targets and prevents an old destructor from removing a replacement host's backbuffer.

## FSR context retirement

FsrRuntime loads the two signed FidelityFX SDK 2.3.0 DX12 DLLs from the Engine module's absolute FSR directory and selects
the queried provider named 3.1.5; DLL file versions do not identify the provider. It does not proxy the device or swapchain.
D3DContext owns FsrRuntime; vendor headers and dynamic calls stay within its DX12 implementation. Runtime access is serialized
by its mutex. Each recorded SDK dispatch retains a shared context lease in the command buffer's post-submit callback. Only an
actual successful queue submission publishes the context's last fence. Resized/replaced contexts retire, and contexts unused
for over 120 GPU frames also retire. Collection requires no recording lease and an actually completed last fence; a device-removed
UINT64_MAX value is not completion. Shutdown runs after recording workers stop and the GPU is idle, before device teardown.

A failed SDK destruction is not counted as a release: it retains the retired context for shutdown retry, disables new SDK
contexts and reports a cleanup reason. Debug lifetime statistics report successful destroys, actual fences, active/retired
counts and current-process adapter-local memory usage. Missing runtime/provider, disabled runtime and create/dispatch failure
reasons propagate through the resolved Camera status to native Editor controls; synthetic fault injections are Debug-only.

## Code hygiene and shader construction

DX12 headers keep native aliases inside their owning namespace and explicitly qualify borrowed Render types. The graphics, compute and DXR signature builders
share `ShaderReflectionUtils::AppendBindlessTables`, preserving sampler/SRV/UAV table order, capacities, flags and reflection-assigned slots.
Graphics root parameters are construction-local; published snapshots own the compiled root signature and bytecode. Compute binding requires an owned dispatch snapshot.
RHI physical-description hashes share SDK-free primitives in `RHI/Types/Hash.h`; 32-bit and 64-bit little-endian fields retain their original byte widths.
Historical view/cache word mixing remains distinct from byte-stream FNV so existing keys do not silently change.

`Render/StreamlineSR.cpp` owns the existing Streamline/SuperResolution camera and graph orchestration. It retains the explicit native SDK seam;
`RHI/DX12/StreamlineDx12Bridge.cpp` contains only native resource access and COM interface upgrades. This source split does not change context ownership or GPU lifetime.
