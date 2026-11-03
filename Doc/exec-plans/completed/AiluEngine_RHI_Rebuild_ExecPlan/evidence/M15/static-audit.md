# M15 / T15.2 static contract audit

2026-11-03. Scope: FINAL-03, FINAL-08 and the static portion of T15.2. This audit does not accept M15 or replace GPU, asset, clean-build or lifecycle evidence. Existing dirty production changes were inspected and preserved. `Test/CheckRhiPublicHeaders.py` already existed as an **untracked** M13/M14-era script at task entry; M15 extends its original 16-root include check rather than introducing this file from scratch.

Original readback text and the M15-only script diff are saved in `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/static-script-baseline-01/`. `CheckRhiPublicHeaders.before.py` reconstructs the complete text captured by the initial read, not an original BOM/newline fingerprint. Rollback must preserve that existing script and the pre-existing M11–M14 dirty work; reverting HEAD or deleting every untracked file would not be a valid M15 rollback.

## Boundary and repeatable checks

`python Test/CheckRhiPublicHeaders.py` passes: **16 public roots, 18 local transitive headers, 26 audited Render native include edges, zero errors**. Roots are all `.h` files below `Engine/Inc/RHI`, excluding `DX12` and generated reflection output; new public subdirectories are discovered automatically. The closure adds only `Framework/Platform/Api.h` and `Platform.h` beyond those roots.

The script rejects direct/transitive Windows graphics SDK includes, `wrl/client.h`, native API tokens and frontend includes in the RHI public closure. Resolved relative paths are checked, including missing relative backend targets. It scans Render headers and implementations for native include edges: **public Render headers have no exceptions**, implementation exceptions require the exact source-relative path AND exact included path, and a removed edge leaves a stale exception that fails until reviewed. Adding another native include inside an exempted file still fails. Conditional branches are scanned conservatively, including optional SDK code disabled in this build.

This is an include/token guard, not a C++ semantic parser or complete graph over system/third-party headers. It deliberately permits existing `DX12::D3DContext`, `D3DDescriptorMgr`, `D3DSamplerCache` forward declarations/friend declarations. The three service classes still contain a concrete context reference and return existing Render wrappers/owned requests. Therefore **SDK-free public inclusion is demonstrated; a fully backend-independent runtime object model is not claimed**. Native resource ownership remains behind existing wrappers and backend implementation.

Standalone command (MSVC environment, fresh artifact output):

```powershell
cmd /d /c "call E:\VS2026\VC\Auxiliary\Build\vcvars64.bat >nul && python Test\CheckRhiPublicHeaders.py --compile --output-directory F:\AiluEngine\TestArtifacts\RHI_Rebuild\M15\2026-11-03\public-headers-msvc-01"
```

Actual result: **16/16 PASS**, exit 0. Compiler: MSVC 14.51.36231 x64, C++20, `/EHsc /permissive- /Zs`, one translation unit per header, no PCH, no Engine/Ext include path, no Engine library/link. `compile-results.json` records each exact command and exit; `header-00..15.cpp/.log` retain each input/output. This validates Windows C++ standalone inclusion without loading DX12 headers; it does not claim an actual Linux toolchain run.

Negative guard fixtures at `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/static-negative-02/results.json`: **8/8 PASS** (SDK, WRL subdirectory, relative backend, native enum token, frontend include, new business/native edge, stale exception, comment-only control). The first `static-negative-01` attempt exposed a missing-relative-target false negative; the resolved path check was moved before the existence check, then the full fixture reran successfully in fresh `02`. The initial failed fixture is retained.

## Retained native seams: audited, not ordinary pass dependencies

These 13 implementation files account for the 26 edges in the script. They are **factory/compatibility/platform seams**, not all external SDK interop. No broader allowlist is authorized by this audit.

| Render implementation | Why the native dependency is currently required |
| --- | --- |
| `Buffer.cpp` (2) | Creates concrete native Buffer and UploadBuffer wrappers; native implementation selection at the resource factory |
| `CommandBuffer.cpp` (1) | Native command pool creates `D3DCommandBuffer`; existing two-level recording/pool ownership is retained |
| `FrameResource.cpp` (1) | Frame-slot upload allocator constructs, maps/allocates and resets `UploadBuffer` at the existing completed-slot boundary |
| `GraphicsContext.cpp` (2) | Backend composition and shutdown/live-resource diagnostics, not a pass callback |
| `GraphicsPipelineStateObject.cpp` (4) | Owned DX12 PSO request creation and immutable shader snapshots; native request verification avoids losing shader/root-signature ownership |
| `Shader.cpp` (1) | Concrete graphics/compute shader factory; preprocessing and asset data stay in their current owners |
| `Texture.cpp` (1) | Concrete 2D/3D/cube/render-texture wrapper factory; existing registry/fence ownership remains authoritative |
| `RayTracing/RayTracing{Geometry,Scene,Shader}.cpp` (3 total) | Three concrete DXR factories; no second acceleration-structure lifetime owner |
| `ImGuiRenderer.cpp` (5) | Native texture handles/descriptors, command recording, platform viewports and device/list entry points |
| `ImageCapture/DdsCaptureEncoder.cpp` (1) | DirectXTex DDS format metadata requires the explicit legacy→DXGI format bridge; this is a file encoder/platform seam |
| `Denoiser/OIDN/OidnGpuDenoiser.cpp` (5) | Explicit shared native buffers/fences/list handoff and d3dcompiler for pack/unpack; OFF configuration is not GPU acceptance |

`PsoRecipeCache.cpp` includes `windows.h` for its existing platform persistence implementation. It is not a DX12 graphics include and is outside the Render graphics-native edge list; RHI public headers still forbid `windows.h`. No Renderer, RenderFeature or RenderGraph pass receives a new native include exemption.

## Unique semantic owners and retained adapters

Source inspection used actual definitions and their call sites, not the old “future type directory” in `contracts/type-inventory.md`. That contract's M5-era proposed filenames are not the implemented M15 filenames.

| Semantic owner under `Engine/Inc/RHI/Types` | Validation / identity / creation boundary |
| --- | --- |
| `CoreTypes.h`, `Flags.h` | Creation usages/dimensions and opt-in flags; these are independent ordinal/bit identities, not DX12 enum casts |
| `Format.h` | `EPixelFormat`, fixed `FormatInfo`, `EFormatStatus`, device `FormatCapabilities`; metadata implementation is `Engine/Src/RHI/Types/FormatInfo.cpp`, native mapping/query only in DX12 |
| `Texture.h` | Physical `TextureDesc`, `Extent3D`, `TextureLimits`; `NormalizeTextureDesc`, `ValidateTextureDesc`, `CanonicalTextureEqual/Hash`; creation by `RHIDevice`/native texture factory |
| `Buffer.h` | Physical `BufferDesc`, `EMemoryUsage`, `BufferLimits`; `NormalizeBufferDesc`, `ValidateBufferDesc/Range`, `CanonicalBufferEqual/Hash`; native allocation at `D3DGPUBuffer` |
| `Sampler.h` | Physical `SamplerDesc`, comparison/reduction/filter/address enums and opaque `SamplerHandle`; Normalize/Validate/CanonicalHash/Equal feed device-owned immutable native cache |
| `ResourceView.h` | Common `ViewHandle` identity includes device, registry handle/generation, native version and view generation; borrowed identity, not an additional owner |
| `TextureView.h`, `BufferView.h` | Typed view descriptors/ranges and Normalize/Validate/CanonicalHash/Equal; native resource wrapper owns entries and validates live generations |
| `Binding.h` | Stage/binding types, layout/set/value descriptions and validation/canonical layout identity; native reflection/root signature adapters preserve register namespaces |
| `PipelineDesc.h` | Graphics raster/depth/stencil/blend/vertex/MSAA/topology descriptions, validation/normalization/canonical bytes; native mapping in `D3DPipelineDesc`, persistent PSO identity remains existing `PsoKey` schema |
| `CommandTypes.h` | Access/stage/queue/barrier/pass attachment descriptions and overloads of `ValidateAccess`; native state mapping/tracking in DX12, creation usage remains separate |
| `DeviceCaps.h` | Immutable capability record and conservative optional feature queries; native feature support fills this record |

Global declaration searches confirm the canonical types above have one RHI definition. `Render::TextureDesc` and `Render::BufferDesc` remain distinct compatibility DTOs, converted by `LegacyTexture`/`LegacyBuffer`; they are **not duplicate physical resource keys**. Legacy format ordinals and reflected asset/pipeline state remain serialization/authoring adapters. `Render::ECompareFunc` is an alias of the sole `RHI::ECompareFunc`, while `Render::ETextureUsage` is material semantics. Legacy `EResourceState` and `PsoKey` schema fields preserve existing compatibility/native persistence semantics; they must not become a new public Access contract.

There is no new universal `Retire` or `ErrCode` abstraction: retirement remains `GpuResourceRegistry`, descriptor allocator recording claims and actual submitted fences; sampler entries live until their owner idles/shuts down. Public value validation returns `const char *`, format mapping uses `EFormatStatus`, and native creation uses the established exception/HRESULT paths. Forcing these into a new result hierarchy during closure would add migration risk without a current caller requirement. Descriptor/view invalidation and command retention reuse those owners rather than introducing parallel garbage collection.

## Abstraction, cache and allocation accounting

The three public services (`RHIDevice`, `RHIQueue`, `RHISwapchain`) and Render/tool `GraphicsServices` are final nonvirtual wrappers with one borrowed context reference each. **4 concrete classes, 0 virtual methods/vtables, 0 newly owned registries/queues/worker pools.** Their methods forward to the existing context and backend; service calls themselves do not allocate wrapper state. Existing `GraphicsContext`/resource/command/PSO virtual hierarchies remain, rather than adding a backend interface for every enum or resource dimension. `SamplerHandle` adds a small opaque owner/index value class, no virtual methods.

Measured with an independent public-only x64 MSVC C++20 probe, `/MDd /D_DEBUG /Od /EHsc /permissive-`, no Engine linkage: all four services are **8 bytes each**; `static_assert(!std::is_polymorphic_v<T> && sizeof(T) == sizeof(void *))` passes for all four. Probe compile/link/run exit 0. Files and exact sizes are retained at `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/public-layout-debug-01/{probe.cpp,compile.log,sizes.txt}`. Earlier `public-layout-01` omits `_DEBUG` and is not the Debug layout baseline; in particular STL container sizes differ.

| Debug x64 public type | `sizeof` bytes (inline object only) |
| --- | ---: |
| `TextureDesc` / `BufferDesc` | 32 / 16 |
| `SamplerDesc` / `SamplerHandle` | 44 / 16 |
| `TextureViewDesc` / `BufferViewDesc` / `ViewHandle` | 32 / 48 / 40 |
| `DeviceCaps` / `FormatCapabilities` | 36 / 20 |
| `BindingLayoutDesc` / `BindingSetDesc` | 64 / 32 |
| `GraphicsPipelineDesc` / `ResourceAccessDesc` | 312 / 48 |

| Storage / hot-path consideration | Bound and reason |
| --- | --- |
| Device format support | One context-owned fixed cache: 70 formats × 4 dimensions × 3 aspects = **840 entries**, plus mutex/borrowed device; creation/query only, including cached failures |
| Samplers | One descriptor-manager-owned cache: **2048 states maximum**, matching the immutable shader-visible sampler heap. Map of canonical descriptors to indices plus `vector<D3D12_SAMPLER_DESC>` retained for inspection; validation/native-desc building and mutex lookup still occur at GetOrCreate; explicit exhaustion, no hidden eviction |
| Texture views | Per-resource `unordered_multimap<hash, unique_ptr<entry>>` plus index lookup and mutex; same canonical view/owner/version reuses an entry. Unique requested views allocate entries and CPU/staging descriptor leases, hold native COM references; clear/replacement releases through existing descriptor/fence protocol |
| Buffer views | Per-resource `vector<unique_ptr<entry>>` plus hash→index-bucket map and mutex; full equality/version/generation protects collisions and stale reuse; counter views retain exact counter owner/version; resource release clears storage |
| PSO requests / canonical identity | Existing owned request/snapshot/cache path, not a second PSO cache. Canonical pipeline writers own strings/vectors at request creation/cache miss; existing dirty/request reuse avoids rebuilding on an unchanged draw. Binding normalization copies/sorts vectors when invoked; do not assume these helpers are free on a draw hot path |
| Public DTOs | Fixed scalar descriptors for physical resources, sampler, views/access; layout/set and vertex input/pipeline descriptions own `std::vector`/`std::string` where variable user inputs require them. `sizeof` excludes their heap allocations |

View cache memory is proportional to unique views of a live resource, not statically capped; source inspection alone cannot prove a workload never creates unbounded unique live views. Final stress/retirement evidence must cover bounded repeated-use and destruction, and no conclusion of “no leaks” is drawn solely from this table. Native fence-retained memory is intentional while work is in flight. M15 adds only an audit script/document here, with **zero production object/cache memory delta**; no M0→M15 total CPU/RSS improvement is inferred without comparable runtime data.

The script's static baseline and per-header syntax checks are passing. Full build and dynamic acceptance remain the main M15 executor's responsibility.
