# M15 / T15.1 Legacy interface audit

Date: 2026-11-03. Scope: current checkout only; README → progress → m15-closure → architecture index/RHI/reflection → source. Applied the Karpathy skill's actual-caller and surgical-change checks. Existing dirty work was preserved. This document is a source audit, not compilation, runtime or asset acceptance evidence.

## Search method

The candidate search was performed before deletion and repeated after deletion:

```powershell
rg --no-ignore -n '\b(ToRhiPixelFormat|IsShadowMapFormat|DepthTexture|TotalGPUMemeryUsage|GetMainGPUSRVHandle)\b' . -g '!Engine/Ext/**' -g '!Doc/**' -g '!.git/**' -g '!build*/**' -g '!Build*/**' -g '!**/*.pdb' -g '!**/*.dll' -g '!**/*.exe' -g '!**/*.lib' -g '!**/*.obj' -g '!**/*.a' -g '!**/*.zip'
```

The no-ignore search avoids treating ignore rules as proof of no callers. Third-party vendor trees, history/documentation, generated build trees and binaries are outside this source-caller check. Engine/Editor source-generated reflection files are included. The broader duplicate/type and selector searches below additionally inspected actual source bodies and consumers.

## Removed after parent authorization

Only the following five groups were changed. Line numbers in this table are the pre-removal audit positions, not current positions.

| Removed group | Complete pre-removal symbol matches | Reason / side effects |
| --- | --- | --- |
| `IsShadowMapFormat` | `Engine/Inc/Render/AlgFormat.h:120` only | Uncalled static format-classification helper; no reflection or serialization metadata. The legacy format enum and byte/channel helpers remain. |
| Both `ToRhiPixelFormat` overloads | `Engine/Inc/Render/Texture.h:508,513` only | Pure forwarding through existing `ConvertTextureFormatToPixelFormat` / `ResolveRenderTexturePixelFormat` and `RHI::ToPixelFormat`. Those underlying adapters retain real callers and remain. |
| `DepthTexture` | `Texture.h:931`, `D3DTexture.h:147`, `D3DTexture.cpp:1186` only | Uncalled duplicate of `ColorTexture`; removed base stub and backend declaration/body together. Its ImGui resource recording/reservation is performed only when called, never initialization/destruction, so absence of callers means no lifetime behavior is lost. `ColorTexture` still performs its own resource recording and `GetImguiHandle` reservation. |
| `TotalGPUMemeryUsage` | `GraphicsContext.h:95`, `D3DContext.h:201`, `D3DContext.cpp:1271` only | Uncalled backend query facade. Its body merely queries local adapter usage into the existing field and returns MiB. Adapter-init query/state and validation metrics remain; `_local_video_memory_info` / `_non_local_video_memory_info` still have initialization callers and were not removed. |
| `D3DTexture2D::GetMainGPUSRVHandle` | `D3DTexture.h:48` only | Uncalled raw GPU-handle accessor. It does not acquire descriptor lifetime reservations and has no registration side effects. Typed view APIs and existing compatibility views remain. |

Post-edit source search: **zero matches** for all five groups. `git diff --check` over the seven touched production files: **PASS**. No build was run by this audit agent; the parent performs the unified Debug build. No `.gen.h/.gen.cpp`, reflected enum or reflected property was edited. Removing public virtuals changes the C++ ABI and therefore requires the complete Engine/Editor/Player rebuild; it is not hot-compatible with old DLL clients.

## Retained asset / authoring / runtime adapters

| Type / bridge | Actual ownership / caller evidence | Decision |
| --- | --- | --- |
| `EALGFormat` and `RHI::ToPixelFormat/FromPixelFormat` | `Engine/Src/Assets/TextureArtifact.cpp:58,92,144,176` stores/reads legacy format values; `Engine/Inc/Render/AlgFormat.h` reflects the enum; current Texture/pipeline wrappers use it | Retain names/ordinals and explicit conversion. Replacing it with `EPixelFormat` would silently change persisted ABI. |
| `Render::ETextureFormat`, `ERenderTargetFormat`, `ETextureDimension` | Reflected registration in `Engine/Inc/Render/generated/Texture.gen.cpp`; Texture constructors/importers and `TextureArtifact.cpp:145` consume legacy dimension; parser and preset callers use format bridges | Retain authoring and asset identities. `RHI::ETextureDimension/EPixelFormat` remain sole physical RHI identities, not asset aliases. |
| `Render::SamplerDesc`, `EFilterMode`, `EWrapMode`, `TextureSamplingSettings` | `Texture.gen.cpp:189..410` registers SamplerDesc properties and serialization functions; settings' sampler field uses serialize/deserialize functions at 466..467. `Material.cpp:1458..1496` uses authoring sampler state; line 1481 crosses `ToRhiSamplerDesc` | Retain reflected authoring schema and `LegacySampler.h` converter. RHI sampler includes complete comparison/reduction semantics absent in the old authoring DTO; direct aliasing would be incorrect. |
| `Render::TextureDesc` / `LegacyTexture.h` | `Texture.cpp:1009` and `FrameResource.cpp:306` apply attachment state; `FrameResource.h:82` and `RenderGraph.h:275` instantiate the legacy pool with canonical physical hasher/equal | Retain DTO and adapters. It contains authoring/readability/attachment policy distinct from physical `RHI::TextureDesc`. Pools canonicalize the physical key rather than treating both DTOs as independent native contracts. |
| `Render::BufferDesc` / `LegacyBuffer.h` | `Engine/Src/Render/Buffer.cpp:17` normalizes the legacy description and derives `RHI::BufferDesc` through `RequireRhiBufferDesc` | Retain wrapper creation seam. Legacy flags imply views/counters, while physical RHI descriptor does not; deleting it requires actual producer migration. |
| Legacy pipeline states / public RHI pipeline desc | `Render/PipelineState.h` reflects legacy enums/states; `RHI/Types/PipelineDesc.h` owns physical pipeline descriptors; native conversion is in `RHI/DX12/D3DPipelineDesc` | Retain serialization/Shader authoring adapters. Matching names do not imply equal numeric values or equal responsibilities. |
| `Render::ETextureUsage` vs `RHI::ETextureUsage` | `Material.h:34` is material texture semantic; `RHI/Types/CoreTypes.h:17` is physical creation permission | Retain both; unrelated concepts sharing a short name. |
| `EResourceState` vs command access | Legacy state values feed `D3DCommandAccess`/state tracker translation and existing command paths | Retain the explicit compatibility boundary; do not rename/alias create usage, execution access and native state into one enum. |

Useful reproductions:

```powershell
rg -n 'LegacyTexturePoolHasher|LegacyTexturePoolEqual|ToAttachmentDesc|RequireRhiBufferDesc|ToRhiSamplerDesc' Engine Test
rg -n '^\s*(enum class|struct|class).*\b(TextureDesc|BufferDesc|SamplerDesc|ETextureUsage|ETextureDimension|EPixelFormat|EALGFormat|ETextureFormat|ERenderTargetFormat|EResourceState|EResourceUsage)\b' Engine/Inc --glob '!**/generated/**'
rg -n 'EALGFormat|Serialize|Deserialize|_format|_dimension' Engine/Src/Assets/TextureArtifact.cpp
```

## Retained magic selector / native interop seams

The `10000 * view_type + subresource` / `9999` main-SRV selector is **not dead code**. `Texture::CalculateViewIndex` validates its representable range and forwards unsupported larger selections to the structured-handle requirement. Its actual callers include:

- `Engine/Src/Render/Renderer.cpp:246`: camera cubemap RTV selection.
- `Engine/Src/Render/Features/CommonPasses.cpp:358..361,824,849,881,917,931,948`: shadow array/cubemap and environment generation attachment selections.
- `Engine/Src/Render/Shader.cpp:1756,1869..1874` and `RayTracing/RayTracingShader.cpp:462..467`: compatibility binding selection.
- `Engine/Src/RHI/DX12/D3DContext.cpp:2578,2599,2638`: legacy attachment packet decoding through the u16 `TargetCPUHandle` overload.
- `Engine/Inc/Render/CoreType.h:603`: binding packet default selector `9999`.

Consequently `CalculateViewIndex`, selector constants, old Get/Create/ReleaseView overloads, the u16 `TargetCPUHandle` overload and packet selector fields cannot be removed as uncalled methods. A further migration must update these producers and consumers together and validate shadow/cubemap/mipmap and binding paths. That migration was not undertaken in this audit.

`ColorTexture` is not uncalled: `Test/RhiDescriptorImguiValidation.h:86` exercises its ImGui reservation semantics. Keep it unless that lifetime test is explicitly migrated to an equivalent API. `GetNativeTextureHandle` also remains used by ordinary previews; simply substituting a descriptor integer would omit ImGui resource/version reservations.

`ConvertToDXGIFormat` is backend compatibility, not a duplicate public format owner: its declaration/implementation are in `RHI/DX12/D3DFormat`; active uses include `D3DContext.cpp:1924..1947`, `Render/ImGuiRenderer.cpp:38` and legacy-format tests. Native escape hatches are separately subject to the M15 static boundary audit; source-call presence does not prove that every include boundary is already clean.

## GraphicsContext decision

The new `Device()/Queue()/Swapchains()/Services()` borrowed services coexist with the context facade, as the current architecture explicitly describes. Except for the uncalled memory query above, no broad facade deletion is justified by this audit:

- `CreateResourceSync` remains used by `GpuResource.cpp:284`, `Buffer.cpp:145,179`, `GraphicsPipelineStateObject.cpp:945`, UI and tests; it coordinates registry creation/publication rather than merely naming a device factory.
- Compile facade calls remain in `Framework/Common/FileWatcher.cpp:235,256,273`; capture calls remain in `EditorLayer.cpp:1690,2821,2824`, `AutomationCaptureService.cpp`, and `Scene/RenderSystem.cpp:331`.
- Window registration/resize/unregister and waits remain in `Editor/Src/Dock/DockManager.cpp`, the Application lifecycle and tests. `RHISwapchain::Count()` itself calls `D3DContext::GetSwapchainCount()`.
- `CurBackbufIndex` remains in `D3DGPUTimer.cpp:77,127`; hardware/inline RT support queries remain in RayTraceGI, SurfelGI, DDGI, D3DShader and automation.
- Sampler index/handle methods remain in Material and sampler/binding tests. The stale M10-only comment is documentation debt, not evidence that the call path vanished.
- Queue waits retain existing synchronization semantics. `Queue::Wait` rejects future unsubmitted fences, while old `WaitForFence` semantics differ; mechanical replacement is not behavior-neutral.

## Remaining verification and limitations

This change intentionally stops at demonstrated dead entries and preserves all working selectors/adapters. The seven-file removal needs the parent's normal code-generation/full `build-debug`, legacy asset tests and targeted RHI/ImGui regression. No external binary SDK compatibility claim, clean-clone result, runtime result or M15 PASS is made here. Current source still has active legacy adapter consumers; FINAL-08 must describe them as retained compatibility responsibilities rather than declaring that every old type or magic selector was removed.
