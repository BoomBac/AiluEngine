# Progress / 实施状态记录

## Current Milestone

M1 — 大气数值与 HDR 契约，**Not Started**。

## Progress

| 阶段 | 状态 | 最近验收 | 备注 |
|---|---|---|---|
| 设计审查 | Complete（静态源码） | 不适用 | 已查 Sky/Environment/RenderGraph/Postprocess/Cloud/Fog 关键路径 |
| M1 | Not Started | 未执行 | 必须先过 HDR/天空回归 |
| M2 | Blocked by M1 | 未执行 | 太阳模型 |
| M3 | Blocked by M2 | 未执行 | 遮挡/光斑 |
| M4 | Blocked by M3 | 未执行 | Bloom/Starburst |
| M5 | Blocked by M4 | 未执行 | 云/径向光束 |

用户指定提前搭建 M3 框架：PostprocessStack 中已有 1×1 R32Float SunVisibility RenderGraph compute pass，以及默认关闭的 LensFlareSettings、structured-buffer 上传和 HDR additive pass。Lens Flare 算法现已实现 Ghost soft disc、Halo Gaussian annulus、按元素半径缩放 Quad 及 per-channel 色散。M3 的几何遮挡正确性、多相机历史、时域稳定性和完整验收仍未完成；整体 Current Milestone 仍为 M1。

## M3 Lens Flare Framework — 2026-11-10

- Added serialized, default-off LensFlareSettings with a data-driven Ghost/Halo element list and per-element chromatic-aberration parameters.
- Added LensFlarePass with an imported element structured buffer and SunVisibility input; it additively writes into the current HDR CameraColor before Bloom without an intermediate color target.
- `lens_flare.hlsl` uses a procedural instanced draw. Ghost elements evaluate as soft discs; Halo elements evaluate as Gaussian annuli. Element radius controls the aspect-corrected quad size, while profile radius, edge width, and per-channel chromatic offsets shape the pixel contribution.
- Debug build passed. Runtime GPU validation is recorded below; visibility/occlusion and full M3 acceptance remain open.

## M3 Lens Flare Visual Smoke — 2026-11-12

- Updated the `AiluTestProj` `empty.almap` settings to mix three Ghost and three Halo elements, tighten profile widths, and raise the global/per-element intensities moderately. The original scene file was backed up under the validation artifact directory.
- `cmake --build --preset build-debug`: passed. A hidden Debug Editor using DX12 on NVIDIA GeForce GTX 1050 opened an isolated project copy and rendered the production `LensFlare` pass.
- Capture after the SunVisibility depth fix: 8 PNG frames at 832×448; frames 1091–1098 are contiguous, all files are present, and the RenderGraph target is `_CameraColor`.
- Same-camera 34 px flare-center ROI: mean display luminance changed from 114.796 to 116.642 and P95 from 143.797 to 145.575. Visual review confirms variable-size Ghost discs and distinct colored Halo rings. This is a narrow scene/config smoke, not physical calibration or occlusion acceptance.
- SunVisibility depth lookup now uses point-addressed `Load` samples, and its disk radius converts with the explicit depth texture dimensions. Geometric occlusion correctness, time filtering, multi-camera lifetime, and the remaining M3 acceptance matrix are still open. Current Milestone remains M1.

## M3 Visibility Validation — 2026-11-09

- `cmake --build --preset build-debug`: first attempt exposed a missing `RenderingData` forward declaration; after adding it, the full preset completed successfully.
- Shader compile: `dxc -T cs_6_1 -E SunVisibility` completed successfully.
- Runtime/capture: not run. No Editor process/session was open, `.ailu/editor_session.json` was absent, and this checkout does not contain `Tools/render_capture_client.mjs` or an available capture MCP tool.
- Historical static findings from 2026-11-09: `_MainlightWorldPosition` was projected without negation, `sun_in_front` did not reject invalid clip coordinates, and bilinear depth sampling was compared to `kZFar` with exact equality. The first two were subsequently corrected; the depth path now uses point-addressed texel loads. The existing unobstructed-sun smoke does not validate partial geometry occlusion.

## Decision Log

- 2026-10-21：建立五个独立可验收 Milestone，先修天空 HDR 和方向，再添加 Camera 效果。
- 2026-10-21：暂不依赖云 Alpha；云透射率契约安排到 M5。

## Surprises & Discoveries

- `sky_atmosphere.hlsl` 包含复合太阳/经验光晕，散射 LUT 内含 HDR clamp。
- 现有 Bloom 的 ThresholdExtract 并未真正做亮度阈值判断。
- 天空渲染、IBL 烘焙、GPU Auto Exposure、Volumetric Cloud 均需注意 scene-linear 和预曝光边界。

## Validation

- [ ] 确认本地工作树是否与审查 `master` 一致。
- [ ] 在测试场景记录原版指标：曝光模式、TAA/DLSS、正午/夕阳截图、平均/最大 HDR 值、GPU 时间。
- [ ] 运行 `cmake --build --preset build-debug`（仅实现阶段）。
- [ ] 运行 `.agents/skills/ailu-render-frame-validation/SKILL.md` 所定义的实际截图/图像对比程序。
- [ ] 每阶段完成 Debug Layer/PIX 或 Frame Debugger 的 RG resource/barrier 校验。

### 阶段验收记录模板（复制填入当前阶段）

```text
Milestone: M1
Revision: <commit/worktree state>
Changed Files: <file list>
Static Review: Pass / Fail, details
Shader Compile: Pass / Fail, target + error
Debug Build: Pass / Fail, target + error
Automated Capture: Pass / Fail, scene, camera, resolution, file
Numeric Analysis: Pass / Fail, metric, expected, actual
GPU Timing: baseline -> current (resolution, hardware)
Visual Review: Pass / Fail, before/after summary
Decision: Accepted / Rework
Next Step: <specific>
```

## Blockers

暂无实现 blocker；**当前没有本地运行验证环境，也未声称执行这些测试**。若工作树已变更，先重新检查对应源码。

## Next Step

M1 的 0) 建立固定场景基线与 Debug View；1) 为 LUT 修改增加数据范围对比；2) 逐个排除计算错误，**不要直接删除所有 saturate 并沿用旧艺术参数**。

## Known Follow-ups

参见 `README.md`；新增问题按发现日期补入本文件，而非依赖聊天记录。

## Outcomes

未形成运行时代码成果；文档完成。通过 M1 时填写 HDR 数值和图像结果，再将 Current Milestone 更改为 M2。

## Resume Protocol

仅加载本文件 + `README.md` + 当前 M 文件；对照本地源码、保留 dirty changes；严格在本 M 的 Acceptance Criteria 全部通过后进入下一 M。
