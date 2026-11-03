# M13 color-only attachment state repair — D099

2026-11-02. User authorized fixing the same class of problems together and retesting.
This repair's critical correctness checks passed. M13 remains BLOCKED by other outstanding evidence; M14 not started.

## Source audit and changes

| Production Shader / pass | Confirmed binding and repair |
| --- | --- |
| default_ui / ui_default; ui_shadow; ui_cache_opaque | Widget defaults to backbuffer/null depth; cached paint and standalone windows also submit without depth. Add Always and ZWrite Off. |
| default_text / default_font | Bitmap/MSDF UI paint uses the same color-only route. Keep Always, add ZWrite Off. |
| color_picker_sv | ColorPicker custom material reaches UIRenderer on the popup's color-only output. Replace LEqual with Always; retain ZWrite Off. |
| PostProcess/bloom / UpSample | BloomPass binds color only. Add Always, retain ZWrite Off. |
| defered_standard_lit / VoxelLit | VoxelizePass binds its temporary color target and writes voxel data via UAV. Add ZWrite Off; other material passes retain their states. |
| global_volumetric_cloud / CloudBlit | Both composition paths bind color only. Add Always and remove Stencil; keep the existing pixel depth mask and Blend One,Src. |
| plane_grid | The 2D branch binds color only; 3D uses a DSV. Append plane_grid_2d with Always/Off and select it by name in both RG and legacy 2D branches. Preserve original pass zero. |

UIRenderer.cpp's cache redraw/global/window submission and Widget.cpp's BindOutput establish the UI attachment contract;
the unused UIElement depth setter does not establish a hardware depth sorting requirement. Existing ui_cache_alpha/draw/text already disable depth.
UI geometry, scissor, colors, fonts and blending are unchanged.

CloudBlit already samples logical depth, returning (0,0,0,1) on foreground. With Blend One,Src this preserves foreground color.
VolumetricClouds.cpp now explicitly binds its depth SRV in both paths and declares the Compose read in RenderGraph.
The old CopyDepth global assignment only occurs in legacy EndPass, so it was not a reliable RG dependency.

Real DSV consumers remain intact: main sky, scene geometry, shadows, sprite/pick/select depth paths, gizmo_texture,
raytrace_debug_draw, DDGI/surfel depth debug and the postprocess SV_Depth copy. CloudCompute pass zero has no current C++ draw consumer;
the production cloud generator is a ComputeShader/UAV path, so that unused graphics pass was not changed by name alone.
No global DepthStencilState default, RHI validator, GPU lifetime or ownership contract was changed.

## Validation and version

Artifacts: `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M13/2026-11-02/color-only-fix/`.
Engine SHA256: `08596DAD6CF5CBE2B6AAF553A102D95D8603B4936209F6B7A9750A85A2C961DC`.

| Evidence | Result |
| --- | --- |
| Source/call-site review and scoped git diff check | PASS |
| build-debug-01.log | Complete cmake --build --preset build-debug PASS, including Engine and Editor |
| build-debug-tests-01/02.log | RhiValidation target compiles/links; 02 corrects only a fixture assumption |
| color-debug-02 | 119 checks: 109 pipeline checks plus 10 cloud checks; zero validation errors, complete InfoQueue polling |
| color-gbv-02 | Same checks under GBV; zero validation errors, complete InfoQueue polling |
| Independent raw cloud CSV analysis | Each mode: 16 pixels / 48 RGB values match independently recomputed foreground and sky expectations |
| editor-02 | Baseline3D, warmup120 + samples120, 240 contiguous frames, every validation_errors=0, exit0/no timeout |
| editor-02/editor-presented.png | Actual foreground screenshot at row68; foreground true before/after; image inspected: native UI, scene geometry and sky visible |
| Workspace/process checks | Native runner's protected files unchanged; Editor restored all nine; no test Editor/RhiValidation process remains |

RhiColorOnlyValidation creates actual production native PSOs for twelve color-only variants (including bitmap/MSDF and prior sky/deferred repairs),
checks native DSV unknown/depth disabled/stencil disabled, and creates three real depth-required PSOs with a DSV.
Those three also reject a missing DSV, including Always plus SV_Depth writes. This confirms that the global depth contract was not weakened.

RhiCloudCompositeValidation draws the actual CloudBlit without a DSV into FP32 RGBA, binds two independent SRVs and explicit camera/exposure data,
and copies the result through a native readback buffer after GPU completion. Eight foreground pixels preserve their prior RGB; eight sky pixels equal
cloud.rgb + destination.rgb * cloud.a. The source-defined reverse-Z macro determines the depth inputs. It does not substitute a synthetic shader.

Eleven relevant Shader source hashes match the checkout, both native fixtures and actual Editor project. Exact hashes, raw commands and outcomes are in
validation-summary.json, code-hashes.json and runner directories. Previous D095/D097/D098 results retain their original binary/source versions.

## Retained attempts and limits

- color-debug-01 passed all 109 pipeline checks, then the cloud fixture incorrectly required a VertexBuffer on the production SV_VertexID triangle.
  ResourceMgr intentionally creates that triangle with an IndexBuffer and no vertex attributes. Only the fixture assumption was corrected; failure retained.
- editor-01 exited normally with 30 clean frames but its short run missed screenshot capture. The runner failed that evidence requirement.
  The standard 120/120 rerun produced the screenshot; the first result is not relabeled as complete presentation evidence.
- The screenshot is a basic rendered-output inspection, not a strict historical M0 golden comparison or a complete B1 Light/Dark UI acceptance.
  Native tests verify the new 2D grid PSO; full 2D input/interaction and cloud temporal/reprojection acceptance were not performed here.
- No complete M13 core matrix was rerun on this DLL. Actual PIX/RenderDoc, remaining focus/background behavior and supported-DXR hardware evidence
  remain outstanding. Performance remains deferred under D036. This repair does not close M13 or start M14.
