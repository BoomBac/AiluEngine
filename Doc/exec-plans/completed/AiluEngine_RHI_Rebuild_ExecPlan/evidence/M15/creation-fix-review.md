# M15 texture creation validation placement — independent review

2026-11-03. Read-only source/evidence review; no build, executable, GPU command or production/test edit was performed by this reviewer. This document records the reviewed delta and test coverage gaps, not M15 acceptance.

## Conclusion

No newly introduced production correctness regression was found in the reviewed delta. The early format check is at the correct ownership boundary: **before the CPU/Render base constructor**, and for 2D recreation **before virtual Release destroys the existing native/view/CPU state**. The new CPU smoke correctly isolates the reproduced invalid-format accounting underflow. Its four cases do not demonstrate RT registration safety, Cube invalid-format behavior or the new invalid-ReCreate state-preservation contract; those need explicit assertions or must remain identified as unverified.

## Compared versions and actual change

Compared `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/session-01/core-a-D3DTexture.cpp` against the working `Engine/Src/RHI/DX12/D3DTexture.cpp`. Actual difference is limited to:

- Two `RequireLegacyTextureFormat` overloads, each checking the existing typed mapping with `RequirePixelFormat` and returning the original argument unchanged.
- 2D, 3D and RenderTexture base-constructor arguments pass through that check.
- CubeMap validates the same existing `ConvertTextureFormatToPixelFormat` conversion before its base constructor.
- `D3DTexture2D::ReCreate` adds the check before calling the unchanged base recreation implementation.

No upload, native factory, view/cache generation, fence, valid format conversion, base constructor implementation or successful recreation operation was changed by this delta. The helper returning `const Render::TextureDesc &` does not retain the argument or create a dangling stored reference: it is passed immediately to the base constructor, and no reference member is introduced.

## Verified ownership/data flow

| Entry point / source | Actual behavior and impact |
| --- | --- |
| `Texture2D::Create` / `Texture3D::Create`, `Render/Texture.cpp` | `new D3DTexture*` completes before `AdoptGpuResource`. An exception from construction never publishes a registry handle. The new check runs before the Render base constructor itself starts |
| `Texture2D::Construct`, `Texture.cpp:437` | Allocates zeroed CPU mip buffers and accumulates `_mem_size`. Unknown/unsupported formats have zero pixel size but still allocate the minimum **4 bytes** per mip. Old backend typed rejection occurred only after this completed base constructor |
| `Texture3D::Texture3D`, `Texture.cpp:736` | Same minimum allocation/accounting behavior, with volume byte calculation. New rejection occurs before those allocations and before the 3D backend can request mip-generation shaders from ResourceMgr |
| `GpuResource::~GpuResource`, `GpuResource.cpp:270`; `UploadImpl`, `:286` | Destructor subtracts `_mem_size` unconditionally, while the increment happens only on upload. Old constructor failure unwound completed bases and subtracted bytes that had never been uploaded/accounted. Moving the rejection before all base construction prevents that path, without altering this legacy accounting design |
| `Texture::~Texture` / `Release`, `Texture.cpp:329..355` | CPU allocations are freed on base unwinding; the reproduced failure is counter underflow, not evidence that those particular CPU pixel buffers leak |
| `RenderTexture::RenderTexture`, `Texture.cpp:1023..1067` | Validates dimension/extent/array count, computes `_mem_size`, increments its separate RT usage counter, then registers a raw wrapper pointer in `g_pRenderTexturePool`. Early invalid-format rejection now occurs before all those effects. Otherwise an old late backend rejection could also reach base destruction and generic unuploaded subtraction; RT registration is paired by `RenderTexture::~RenderTexture` / pool UnRegister on completed-base unwinding |
| `D3DTexture2D::ReCreate`, `D3DTexture.cpp:276`; base `Texture2D::ReCreate`, `Texture.cpp:426` | For an invalid format, the new check throws before base ReCreate calls virtual `Release`. `D3DTexture2D::Release`, `D3DTexture.cpp:394`, clears CPU pixels, resets native resource, clears legacy/typed views and releases bindless slots. This is why rejection must precede that call |

The new helper validates **format mapping only**. It does not make all constructor exceptions or every invalid dimension/usage recreation transactional. For example, supported-format excessive extents still reach the existing base validation; valid creation followed by other service/allocation failures retains the pre-existing accounting/lifetime behavior. Do not broaden the claim to general exception-safe resource creation or all unuploaded-wrapper destruction.

## Cube and successful recreation compatibility

`CubeMap::CubeMap` (`Texture.cpp:638`) still rejects any converted legacy format with `GetPixelByteSize(...) == 0` before allocating. This includes compressed BC formats; its old CPU uncompressed-only restriction is preserved. The new helper may accept a typed BC mapping, but then the unchanged base rejects its zero byte size. It does **not** enable BC CPU cube creation. Unknown/out-of-range `ETextureFormat` values convert to the existing Unknown sentinel and now reject earlier. Existing concrete `ETextureFormat` mappings accepted by a completed old `D3DCubeMap` constructor still map through the same typed conversion; no format ordinal was changed. Cube `_is_srgb = linear` and its historical mip policy are untouched.

For valid 2D recreation, `RequirePixelFormat` only resolves a local enum and returns. The same input descriptor then reaches the same Release→Construct sequence and physical-description assignment. CPU mip policy, sampling authoring preservation, native-reset and view-invalidation behavior are unchanged. Existing positive coverage is present in `Test/RhiTextureIntegrationValidation.h` (valid ReCreate with sRGB/sampler assertions and upload) and `Test/RhiRenderGraphValidation.h` (valid ReCreate physical metadata before upload). `Test/RhiTextureCpuValidation.h` already checks Cube BC/oversize rejection and valid Cube pixel/mip readback. Source existence of those assertions is not a fresh runtime result; the main executor must bind reruns to the final binary.

## Evidence read and remaining focused checks

Core-A RED evidence was read from `session-01/creation-red-01/run/{result.json,constructor-accounting.csv}`. Result: **4 checks / 4 failures / runtime_failed=false / gpu_created=false**. Each 2D/3D Unknown or RGBA8 typeless constructor rejects and leaves no native resource, but total accounting falls by four bytes, wrapping from 0 to `18446744073709551612` on the first case and then decrementing by four. This matches the source-level allocation/unwind mechanism above.

The new `Test/RhiTextureCreationLifetimeSmoke.cpp` uses exported factories rather than non-exported DX12 constructors, checks rejection, lack of native resource and equal before/after counter, and never creates a valid unuploaded wrapper. That is an appropriate minimal oracle for the reproduced bug and avoids mixing a separate pre-existing unuploaded-success lifetime problem into this test.

The following are **observed coverage gaps, not proof of a production bug**:

1. **Invalid ReCreate preservation (key new behavior).** On one valid uploaded 2D texture with known CPU pixels and a typed view, attempt Unknown and RGBA8 typeless descriptors, require `std::invalid_argument`, and assert the original native identity, live view, physical metadata, CPU bytes and readiness/bindless state remain unchanged. Then exercise a valid ReCreate/upload and verify the established success/invalidation behavior. The four construction-only CPU cases never call ReCreate, and current positive tests cannot detect accidentally moving the check after Release.
2. **RenderTexture pre-registration rejection.** With the normal pool fixture initialized, attempt invalid-format RT construction and verify equal total accounting, equal RT accounting/persistent pool membership and no created native resource or published registry handle. Invalid RT format is already covered by `RhiLegacyFormatGpuValidation.h` for rejection/native absence, but that test does not assert constructor-time counters or the registration state. A new no-pool fixture can additionally prove the early invalid-format path does not dereference the pool, but must not substitute an intentional old-binary access violation for the existing clean RED oracle.
3. **Cube helper boundary (small optional extension).** Explicit Unknown and out-of-range `ETextureFormat` cases should reject without allocation/accounting change; preserve the existing BC rejection and a valid Cube case. The current four-case smoke covers neither this overload nor its conversion. A native-only `EALGFormat::kALGFormatR10G10B10A2_TYPELESS` 2D/3D negative can cover the legacy nonzero-byte-size exception, though the same pre-base typed mapping rejects it by inspection.

No additional production change is recommended by this review. Resolve the focused negative coverage for the newly promised behavior, retain the RED result, and keep final GREEN/build/DebugLayer/GBV results bound to the final candidate. M15 acceptance remains the main executor's decision.

## Final source follow-up — expanded fixtures and readiness / rollback boundary

2026-11-03, appended after the initial review above. The original four-case assessment and its historical coverage-gap list are preserved. Current source now adds the specific coverage described below; this follow-up supersedes the earlier **current-source coverage** count, not the original RED or any missing runtime evidence. This pass performed only source reads, a reverse-patch dry check and this document append. The final build/run is owned by the main executor and was not treated as completed by this reviewer.

### Early format validation

The final `D3DTexture.cpp` still limits the correction to the two typed-format precheck overloads, four constructor entries and 2D ReCreate entry. The descriptor overload returns the same borrowed descriptor for immediate base-constructor consumption; the Cube overload returns the original `ETextureFormat` after its existing conversion is checked. There is no added member, registry, native allocation, lock or deferred callback. Invalid mapping now throws before any base-object allocation/RT registration and before 2D Release. Valid mapping follows the unchanged base/upload/view/fence paths.

No new production correctness regression was identified in these reviewed hunks. The claim remains **invalid format mapping only**: supported-format invalid dimensions/usage and failures later in resource/service creation are not made transactional. Generic `GpuResource` accounting, including legal never-uploaded wrapper destruction, was deliberately not redesigned.

### Current construction and ReCreate tests

| Current fixture | Actual source assertions | Limit of the evidence |
| --- | --- | --- |
| `RhiTextureCreationLifetimeSmoke.cpp` | Eight cases: Unknown/typeless for 2D, 3D and RT; Unknown/out-of-range authoring format for Cube. Requires `invalid_argument` and equal generic/RT counters before and after each rejected call; no native resource for the 2D/3D/RT cases | CPU-only: no App/ResourceMgr/device/upload. RT cases run without a pool and therefore also detect accidentally reaching pool registration; they do not enumerate an initialized pool's membership. Cube native absence follows rejection before the base/new-expression completes, rather than inspecting an object returned by a successful constructor |
| `RunLegacyNormalFormatUpload` in `RhiLegacyFormatGpuValidation.h` | All four RG8 Unorm/Uint/Snorm/Sint positive byte/readback oracles remain. After each ordinary PASS row, obtains a live typed ViewHandle and snapshots its desc, native pointer, physical desc, legacy format, dimensions, size, total memory and 70 CPU bytes. ReCreate with Unknown and changed 11x13 dimensions must reject; native identity, view validity/generation/desc, metadata, counters and original CPU payload must remain | Four new `recreate-negative` rows. This tests the new invalid-format early-return contract on uploaded resources. It does not perform a second post-rejection GPU sampling pass or independently claim every readiness/bindless index is frozen; the preserved native/view identity and unchanged source path are the direct assertions |
| FORMAT-LEGACY rejection accounting | Factory/Ref path is retained. Unknown/typeless are caught at constructor stage with expected delta 0. Valid typed sRGB/BC storage failures retain existing live upload bookkeeping; BC RTV retains the existing factory/+4 check | No direct construction of non-exported DX12 types, no manual registry retirement, no forced immediate destruction of adopted resources. Deferred upload/resource lifetime remains covered by the existing LIFE/Fence gates, not relabelled as five immediate-destruction checks |

The CSV change preserves prior columns and appends `rejection_stage`. Existing ordinary, artifact, depth and five create-negative cases are retained; four RG8 `recreate-negative` cases are additional. The default typed SRV desc for these one-mip, one-layer 2D resources is already normalized (`NormalizeTextureViewDesc` leaves it unchanged), so comparing the retained cache desc to that requested default does not introduce a normalization false failure.

The original A-DLL RED remains four 2D/3D failures, not retrospectively an eight-case result. CPU GREEN for eight cases and all final GPU results must be recorded against their actual final binaries elsewhere.

### BUSINESS-BRIDGE readiness addition

The added `CreateResourceSync(legacy_volume)` → `WaitForGpu()` → `legacy_volume->IsReady()` sequence is consistent with existing production semantics:

1. For a non-RT/non-PSO resource, `D3DContext::CreateResourceSync` calls Upload, sets `_created_fence = _fence_value + 1`, submits the native command buffer and returns. It synchronizes CPU creation/recording/submission, not GPU completion.
2. `D3DContext::WaitForGpu` delegates to the existing queue wait-idle implementation in `D3DQueue.cpp`, which signals a later submission fence under the submission/fence locks and waits for its completion.
3. `GpuResource::IsReady` compares the actual completed submission fence with `_created_fence` and latches `_is_ready_for_rendering`. The new assertion therefore checks readiness after completion instead of assuming synchronous creation implied readiness.

`RhiValidation.cpp` switches off multithread rendering before dispatching this isolated case. Waiting here does not require a future unsubmitted fence and adds no production wait. The subsequent exact legacy volume UAV-write/SRV-read numeric oracle remains intact; the wait does not replace that oracle or populate fake output.

This wait does **not** flush pending frontend work or publish a pending registry handle: `GpuResourceRegistry::Sync` remains the owner of registry publication. It is a valid fix for this fixture's directly held resource upload/readiness precondition, not a general replacement for registry/frame synchronization or a change to Device/Queue contracts.

### Delivery and rollback audit

- `session-01/final-production-delta.patch` contains only the Core-A → final `Engine/Src/RHI/DX12/D3DTexture.cpp` format-placement correction. Its headers are `core-a/Engine/...` and `final/Engine/...`. Read-only `git apply --check --reverse -p1 <that patch>` returned **exit 0** against the reviewed source. No patch was applied. This is the precise production-fix rollback boundary; reverting it intentionally restores the demonstrated constructor-accounting defect and invalid-ReCreate destructive path, so the stronger tests must then fail.
- Core A already includes the M15 legacy dead-entry removals and fixture transport compatibility work. Rolling back the final placement fix is distinct from undoing all M15 changes. Keep the new regressions, original failures and runtime evidence when assessing such a rollback; rebuild candidate consumers together rather than mixing incompatible DLL/header versions.
- `rollback-baseline-files.json` explicitly reconstructs the pre-M15 tracked baseline from HEAD plus `starting-dirty.patch`, preserving M11–M14 dirty work. `m15-only-code-review.patch` is an absolute-path review diff of those selected baseline files, not a complete final portable rollback package: its current inventory predates the creation fixture/placement fix, latest legacy-format fixture and BUSINESS-BRIDGE readiness change. Use it as review evidence, not an unconditional `git apply -R` or HEAD reset recipe.
- `RhiBusinessBridgeValidation.h` and several earlier-stage files are untracked in this checkout. Untracked status is not proof of current-task ownership. Preserve them and the starting workspace snapshot; do not remove an entire untracked subtree as rollback cleanup. A final delivery manifest must enumerate the new CPU fixture and current test/analyzer changes as well as the production patch, while leaving historical binary/hash boundaries explicit.

No source or progress file was changed by this follow-up. Final build, eight-case GREEN, four ReCreate GPU assertions, production BUSINESS-BRIDGE pixels and final artifact/rollback manifest verification remain the executor's acceptance evidence.

## Executor runtime evidence after source review

Final Engine`9CB0FC66` completed the normal full Debug and explicit Player/test builds. `cpu-final-01` has26 passing steps, including all8 invalid-construction accounting GREEN observations. `production-final-01` has16 passing runtime/analyzer steps: FORMAT-LEGACY each Debug/GBV reports4 preserved invalidReCreate resources and59mip readbacks; BUSINESS-BRIDGE both modes has exact typed/legacy volume and inflight publication pixels with0validation errors. This supplies the runtime evidence that was pending at the read-only review checkpoint above.

The final24-file code snapshot and portable review diff are`final-code-snapshots/manifest.json` and`final-code-review.patch`; per-file baseline provenance preserves existing dirty work, and reverse dry-run/limited diff-check passed. This does not convert text-derived baselines into original byte snapshots or grant missing M15 DXR/clean-build/asset/Player acceptance.
