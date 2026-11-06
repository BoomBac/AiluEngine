# FSR Minimal Integration — Progress

> 本文件是唯一进度记录。实施者每次编辑后保留事实、决策和测试证据，不在其他文件追踪运行时状态。

## Purpose

为 AiluEngine FSR SR 最小接入保存可恢复的执行状态。

## Scope

M1 SDK Bootstrap → M2 SR Render Path → M3 UX & Robustness。

## Non-goals

不在此文件重复 Milestone 详细设计；不拓展到 FG / FSR4 / 画质优化。

## Architecture Constraints

参照 `README.md`；特别是无侵入 DX12 主设备、与 DLSS 并存、RG 状态和逐里程碑验收。

## Baseline

`AiluEngine_Source(20261013-031318).zip`，Windows 工程与 SDK DLL 未随该包提供。

## Target Outcome

三个里程碑逐一通过，可恢复验证日志，代码无退化。

## Relevant Files

`README.md`、`m1-sdk-bootstrap.md`、`m2-render-path.md`、`m3-stability-and-editor.md`。

## Milestones

| 阶段 | 状态 | 验收结果 |
| --- | --- | --- |
| M1 SDK Bootstrap | COMPLETE | PASS |
| M2 SR Render Path | COMPLETE | PASS_WITH_BASELINE |
| M3 UX & Robustness | IN PROGRESS | PENDING |

## Current Milestone

`M3` UX & Robustness；M1/M2 已完成，保留 M2 PASS_WITH_BASELINE。

## Progress

- [x] 锁定 SDK 版本，取得匹配的签名 DLL / headers
- [x] M1 编译与运行时探测
- [x] M2 Camera 解析、共享 RenderGraph Pass 与 DX12 dispatch implementation
- [x] Scene View 相机面板 FSR 选择、Quality 行与 active/inactive 状态更新已实现
- [x] M2 FSR Quality 场景出图与 GPU 验收（固定 final pair；非 FSR 基线见下）
- [ ] M3 配置、切换、回归验收

### M3 Implementation and Acceptance (2026-11-05, IN PROGRESS)

- 用户已授权继续 M3。先完成 native Context fence 回收、运行时 camera identity、质量/UI 状态与失败反馈，再执行当前阶段压力/画质/时序/GPU 验收。
- 起始工作区含独立 benchmark dirty changes；原始 diff 保存于 `F:/AiluEngine/TestArtifacts/fsr_m3_20261105/initial-worktree.patch`，不重置或覆盖。
  本阶段需要重构建；M3 的源码清单和新 binary SHA 单独记录，不沿用 M2 二进制的验收结论。
- 已实现：真实 queue post-submit callback 持有 context lease，未提交引用 + last submitted fence 双门禁回收；120 idle frames 后回收不再使用的 camera context。
  SDK query/evaluation/retirement 由同一 runtime mutex 串行；device removed 的 UINT64_MAX 不视为完成。Debug lifetime 日志包含真实 fence、created/destroyed、active/retired 和本进程 adapter local memory。
- Camera 新增非序列化 RuntimeId：process-local atomic allocator，copy/assignment 替换状态时分配新 temporal generation，self-assignment 保留 ID；FSR key/failure 状态改用 RuntimeId，旧资产/schema 不变。
- UI 已有四档 SDK query；M3 增加 provider/实际尺寸、TAA/Spatial fallback 与具体不可用/失败原因，反向同步 AA/algorithm/quality；不复制质量行。
- build_01 的 Editor C3861（误用未定义 TryReadNumber）已改用已有 TryReadFloat；build_02/03 Debug PASS，三个相关 smoke exit 0，含 camera identity oracle（最终扩展 assignment generation/self-assignment）。
- 第一 candidate：Engine 4519E8... / Editor 01C5D7...；加 memory diagnostics 后第二 candidate Engine 53C45D... / Editor B9887B...，均封存保留。
  `core_gbv_threaded_01` FAIL：过早执行 native/write input，2 frames、0 errors、forced close，原异常被 finally resize 超时遮盖；后续 driver 增加 frame warm-up 和原异常单独记录，不推断 deadlock。
  `core_threaded_02` 完成 40 轮及四档输出后 FAIL 于 Main capture ordinal=1（实际 primary-only 应为0），12,810 frames / errors0，正常退出。
  `core_gbv_threaded_03` driver/runtime/image PASS，6,478 GBV frames / errors0，静止 RMS Q/B/P/UP `0.14407 / 0.13214 / 0.12343 / 0.14030`，roundtrip `0.14592`。
  但 allocator 暴露 1 Scene + 46 x256 material blocks，共新增13,120 bytes，故整体验收仍 FAIL，不能用 GPU/driver PASS 掩盖生命周期问题。
- 已定位 SceneMgr::ReleaseRetiredRuntimeScene 在 caller 已 WaitForRender 后仅置空 raw pointer；改用 AL_DELETE，保持现有 GPU native fence ownership。
  `build_scene_retirement_04.log` Debug PASS；第三 candidate Engine `987C4F7F4E828FEB306F1FFB4D7AD8F8524AF0B063632862155DE05AD71079FC` / Editor `B9887B21B87F4BFE0C959A26695A0D2A2FB9E8D7B3C1615D2CBC02EC1546940C`，封存 `sealed-runtime-03/`，当前矩阵只认此 pair。
- `ui_normal_01` FAIL：冷启动 native camera panel 未打开；保留截图。增加帧 warm-up 与真实截图 panel surface oracle 后，第二 pair `ui_normal_02` native 两主题/三档及回切 PASS（2,036 frames / errors0）；第三 pair 正在复验。
- 第三 pair：`core_gbv_threaded_04` **PASS**，8,013 GBV frames / errors0，全部40轮/四档/Main/idle恢复，allocator 恢复为22 Type /9,680 bytes。
  `timing_1080p_02` **PASS**，实际 Main output `1920x1080`，native/Q/B/P input `1920x1080 / 1280x720 /1129x635 /960x540`；窗口1966x1211、foreground=false匹配，350 warm-up frames +每档12个 rolling-average pass samples，7,796 frames/errors0。
  `ui_normal_03` **PASS** 两主题原生选择/三档/反向AA同步，2,024 frames/errors0。
  `views_gbv_threaded_01` 完成10次 Scene/Main Play/Stop，5,255 GBV frames/errors0；water/grass、mode/MV和missing loader也已完成driver，待原始分析。
- 最终收尾：SDK destroy 返回值现在显式检查；失败不计入 destroyed，保留 context 到 GPU-idle Shutdown、阻止新 context，并给出 cleanup reason，避免诊断计数冒充成功释放。
  Camera assignment 的完整状态替换同样换 temporal generation，避免相同 reset revision 的两台相机赋值后复用旧历史；self-assignment 不变。
  新 Debug build 与最终 binary pair 的复验进行中；上述第三 pair 的结果保留，不自动冒充后续 pair。
- `timing_1080p_01` FAIL：SceneView RT 64 对齐，且 native window 最大 2580x1460，不能构造精确 Scene output 1920x1080；未生成有效性能比较。
  改用现有 native Workspace promotion 的 GameView/Main Camera，匹配实际 output=1920x1080 后才采样。
- Source确认 RenderPipeline::Setup 仅 current primary + dirty preview，preview target 不支持 FSR；不为 M3 引入多 viewport renderer。
  Scene/Main 分别出图与10次 Play/Stop history identity/camera/context回收按真实 primary switching 验收，不声称两个 SR viewport 同时渲染。
- F 盘起始仅 4.59 GB；仅对已退出 M2 runtime 的字节相同内容寻址 shader cache 去重硬链接，保留全部原文件路径和内容。
  `shader-cache-deduplication.json` 记录 25,124 个文件、9,943,641,950 bytes；恢复到约 14 GB，不删除任何 capture/log/图像。

### M2 Final Acceptance (2026-11-05, COMPLETE / PASS_WITH_BASELINE)

- 当前 candidate Engine SHA `559BAE6726B4501E23672E128037F198DBD2D90D6CC9E847BF398372DF4D48A5`，
  Editor SHA `9FEEE5C3789D77E90D24318C0DDD3C7AC593F22D9DC1DB0C64D4C1EB2EE81297`。
  `build_opaque_depth_fallback_final.log` 全量 Debug PASS；前一构建仅有 Shader::FindPass 的 const API 错误，已修正。
- 已修复最后一项已确认的自定义材质闪烁：优先 DepthOnly，缺失时重放实际写深度的 opaque GBuffer pass，绑定 0 个颜色目标，保留材质原 VS/clip。
  同时保留原 depth/stencil format，stable camera 使用输出尺寸 ScreenParams，并声明与 GBuffer 一致的 primitive/SH 读取。
  不添加默认深度材质或时间历史，不假定自定义顶点变形；没有任何可写深度 pass 时才保留复制。
- `material_no_depth_raster_01` **PASS**：GBV=true，808 frames / errors 0 / warnings 284，正常 exit 0，恢复全部通过。
  static/settled ROI RMS `0.173256 / 0.131220`，P99 `1 / 0`；512 帧完整覆盖控制与 tail；最差帧对已查看。
  对照 point-copy RMS `2.73671`、3x3 dilation `2.70613`、linear-copy `2.43216` 均为 visual FAIL，两个采样试验只改 clone，未合入引擎。
- 中断后的工作区已包含 FSR 提交 `49e71394`，另有独立 benchmark dirty changes。未覆盖这些修改、未用它们重构建 FSR。
  candidate 封存于 `sealed-runtime-final/`，`sealed-runtime-hashes.json` 记录完整 DLL SHA；最终验收均从封存包复制。
  下方 7C/4F 表保留为前一 binary pair 的证据，不与最终 pair 混用。
- `final_core_gbv_01` **PASS**：GBV=true，3,169 frames / errors 0 / warnings 284；Off/FSR 左右各 512 连续帧，均覆盖控制与 >32 帧 tail。
  FSR static / left-settled / right-settled ROI RMS `0.16420 / 0.14851 / 0.14492`，P99 均 1。
  Main camera ID 948，`479x241 -> 719x362`，vendor/Bloom/final 输出尺寸、finite HDR、原生 Play/Stop 恢复和正常 exit 0 均通过；review/worst 图已检查。
- `final_alpha_02` **PASS**：checker alpha-test/HDR/Bloom，512 连续旋转覆盖完整控制与 tail；static/settled RMS `0.23127 / 0.23476`，P99 1。
  vendor/Bloom max RGB `1.28003 / 1.5625`，平均 RGB 能量增加 `0.0361145`；972 frames / errors 0 / warnings 284，图像已检查，正常退出并恢复。
- `final_modes_01` **PASS**：三组各 64 帧 MV，camera-right/up/object-right 信号像素 `58,490 / 69,022 / 3,142`，期望符号全部 100%。
  Cut revision 4->5，对应 95 次 dispatch reset 恰一次；实际 DLSS 32 PNG、TAA 8 DDS、Spatial 零 jitter、相机/实体恢复通过；2,694 frames / errors 0 / warnings 280。
- final pair 的三个相关 smoke 均 exit 0，记录于 `final-smoke-results.json`；运行位置为 sealed runtime，Engine SHA 559BAE...，不重构建 benchmark dirty tree。
- `final_alpha_01` 在 SDK 文件 staging 阶段因 F 盘满而终止，未启动 Editor，不计为渲染失败或通过；保留目录。
  `runtime-deduplication.json` 记录 901 个任务内字节相同 DLL 的 SHA 验证/硬链接去重，保留所有原路径、截图和 capture。
  runner 后续只从 sealed package 硬链接不可变 DLL，配置与新生成缓存独立；不再复制历史 shader/PSO cache。不同 cache 条件不用于性能比较。
- `final_ui_01` **PASS**：真实 native click/wheel/resize，Dark/Light 均显示 FSR Quality、Active `469x384 -> 704x576`；
  Light 点击 Bilinear 回切，actual temporal TAA；7 项 SR state assertions 通过，1,115 frames / errors 0 / warnings 280，正常退出并恢复。
  本项仅验收 SR 控件；非 SR AA 下拉在外部 RPC 后未刷新、camera button 文本空白仍按 UI follow-up 保留。
- `final_missing_01` **driver FAIL**：第一次 native wheel 未滚至 SR 控件，后续坐标点中 Near 而非 Upsampling；截图证明 FSR 从未选中，故不能称 fallback PASS。
  Native 786 frames / errors 0 / warnings 278，Editor 正常退出并恢复。仅增强 UI driver：在面板 label 区连续三次原生滚轮到下端，保留每步 observation；不改产品或绕过 selector。
- `final_missing_02` **PASS**：两主题 native selector 实际选中 FSR 并清楚显示 inactive；真实 FSR 目录缺失、SDK dispatch 0，Spatial/TAA 按 AA 请求回退，render=output `704x576`。
  1,328 frames / errors 0 / warnings 278，7 项 SR assertions、正常 exit 0、恢复均通过；两主题图片已查看。
- `final_rdc_01` capture/replay **PASS**：45,055,447 bytes，SHA `6c29cb5ec6ee4b75caaa1dae34336dc20c3897163e769be40117d232a5a34e8b`；五项 native state gates 全通过，正常退出并恢复，capture 后 PNG 已查看。
- `final_fault_01` runtime/transport **PASS**：注入恰一次、仅一次非零 attempt、实际 SDK call skipped；后续 TAA=1 与 Spatial=0/zero jitter，462 frames / errors 0 / warnings 280，正常退出并恢复。
  补充 fallback static 数值检查后，TAA 的 ROI RMS `2.77630` / P99 `3` 为 **visual FAIL**；Spatial `0.09500` / P99 `0` PASS。
  最差帧变化集中在 gizmo 轮廓。随后启动 FSR 从未启用的同 binary / pose / resolution / AA 对照 `final_taa_baseline_01`；对照完成前未将其认定为既有基线，结果见下一条。
  `taa-baseline-comparison-contract.json` 在 control 启动前固定比对要求：相同 camera settings/native sizes、control dispatch 0，RMS 不高于 control 1.10 倍、P99 不高于 control+1；原 FSR 静止阈值保持不变。
- `final_taa_baseline_01` 对照完成：FSR 从未请求、dispatch 0，同 binary/pose/AA/native sizes；TAA static RMS `2.83906` / P99 `3`，Spatial `0.09500` / P99 `0`。
  对应 fault TAA `2.77630` / P99 `3`，符合提前固定的 control 1.10 倍 / P99+1 比对；两者的原始 static visual FAIL 均保留。
  control 456 frames / errors 0 / warnings 278，正常退出和恢复均通过。最差帧对定位到同样的 gizmo 轮廓；该 TAA 既有波动列独立 follow-up，不能说 TAA 全局无闪烁。
- 最终 `final-acceptance-matrix.json` 合并 **7 PASS + 1 PASS_WITH_BASELINE + 1 BASELINE**；总 contract PASS，M2 COMPLETE / PASS_WITH_BASELINE。
  fault 是 runtime/fallback PASS + TAA baseline equivalence，不是 static visual PASS。所有 9 个进程 driver/editor exit 0、无强制结束、workspace integrity 全 true，22 Type / 9,680 bytes 基线无新类型。
  `final-image-review.json` 记录 agent PNG 抽查；它与 native input/state assertions、finite HDR、capture transport、replay、InfoQueue/GBV 分开，不冒充用户现场视觉签收。
  `final-environment.json` 记录 RTX 5070 / driver `32.0.16.1742`；GBV 两用例共 `3,169 + 808` frames / errors 0，warnings 保留，非 warning-free。
  M3 未启动。
- 收尾核对：`final-validation-summary.json` 记录 3,934 captured frames、11,004 native frames（8 个独立 InfoQueue 用例）及三项 smoke；
  `final-analysis-tools/` 与 SHA manifest 固定最终分析脚本，scoped diff/syntax 检查通过，sealed binary manifest 重验无漂移。
  RenderDoc capture 自动打开的 UI helper（parent 为本次 Editor PID 13132）未响应正常关闭，核对原 capture SHA 后只终止该 helper；
  `replay-ui-cleanup.json` 与 Editor 正常 exit / independent Python replay 分开记录，未将 helper cleanup 冒充 graceful exit。测试 Editor/replay 进程已清理，benchmark dirty work 保留。

### M2 Acceptance Matrix (2026-11-05, previous binary pair)

本表 binary pair：Engine `7C00E0B801AB8184BAB26EAFBFED9C75EBCA9B3EF29FEB40FFF3FA4EF081AE5C`，
Editor `4F37D6FA7027DB59EE15645EFA4BACA85C96FD17E22681B53EA3B23B3261AE67`。
所有下表证据位于 `F:/AiluEngine/TestArtifacts/fsr_m2_acceptance_20261104/`。M2 尚未完成，M3 未启动。

| Case | Result / exact scope |
| --- | --- |
| `rotation_full_01` | PASS；Off/FSR 左右各 512 帧、无 frame gaps，四组全部覆盖控制区间和 >32 帧 tail。FSR settled ROI RMS `0.14430 / 0.13807`，Off `0.11467 / 0.11470`，P99 均 1。Main `479x241 -> 719x362`，vendor/Bloom/final 尺寸一致；HDR finite、相机和工作区恢复、正常 exit 0。InfoQueue callback 3,595 frames、errors 0、warnings 284。图像 sheet 已检查，所测旋转未见整屏拖影。 |
| `ui_normal_03` | PASS；冻结 driver 的真实点击/滚轮/resize。Dark/Light FSR、Quality、Active `469x384 -> 704x576` 可读并与 camera 一致；原生 Bilinear 回切恢复 TAA。正常退出，1,117 frames / errors 0 / warnings 280。只验收 SR 控件，不宣称整个 B1 UI 无缺陷。 |
| `ui_missing_01` | PASS；clone runtime 不含 FSR 目录，实际加载报告 unavailable 一次；FSR dispatch 0。两主题显示 inactive，按 AA 请求 Spatial/TAA 回退，render=output `704x576`。1,144 frames / errors 0 / warnings 278，正常退出并恢复。 |
| `fault_dispatch_01` | PASS；Debug pre-dispatch 注入一次，SDK call skipped，一次失败 attempt、成功 SDK dispatch 0；后续 TAA=1、Spatial=0 且 jitter=0，输出完整/finite。455 frames / errors 0 / warnings 280，正常退出。未模拟 SDK 写到一半失败。 |
| `material_alpha_01` | PASS；cloned checker alpha-test + HDR emission + temporary Bloom volume；完整 512 帧旋转覆盖。FSR stationary/settled ROI RMS `0.22665 / 0.23546`，P99=1；HDR vendor max RGB `1.27991`、Bloom `1.5625`，平均 RGB 能量增加 `0.0361182`。已查看透空轮廓和运动图。970 frames / errors 0 / warnings 284。 |
| `material_no_depth_01` | Runtime/transport PASS，**visual FAIL**：仅改 shader pass metadata 使 `FindPass(DepthOnly)` 不可用，走深度复制 fallback；FSR static RMS `2.73671`、settled `2.55745`，Off `0.08592`。973 frames / errors 0 / warnings 280，正常退出。不能用安全出图掩盖此画质失败。 |
| `material_no_depth_conservative_01` | **visual FAIL**；仅在 clone shader 用 3x3 nearest-depth dilation 对照，static RMS `2.70613`、settled `2.51820`，未显著改善。967 frames / errors 0。该试验未改入引擎。最差帧变化集中在 gizmo/物体相交轮廓；native vendor HDR ROI RMS 仅 `0.000189`（原 point case `0.000262`），定位在 vendor 之后。 |
| `mode_mv_current_01` | PASS；camera-right/up/object-right 三组 64 帧，信号像素 `65,876 / 69,847 / 3,141`，符号全部 100% 符合 oracle；Cut revision 4->5、95 次 dispatch reset 恰一次。实际 DLSS 32 PNG、TAA 8 DDS、Spatial 零 jitter、实体/相机恢复均 PASS。2,793 frames / native errors 0 / warnings 280。 |
| `native_rdc_current_01` | PASS capture + independent hidden replay + 5 state gates；44,998,729 bytes，SHA `5afbb2bc1b8160f5f23f65f3ddc2da4e276a6908a9f0783546ff00729b8341ce`。SDK 三输入 AllShaderResource、output UAV，engine 下一读 output SRV，输入按 RG epilogue 转 COMMON。Replay debug messages 不替代 InfoQueue/GBV。 |
| `extended_gbv_07` | Scene/Main/Bloom 的 **GPU scope PASS**：2,449 frames、errors 0、warnings 284，Scene/Main SDK successes `1,059 / 278`；整体 driver FAIL 于第一次原生 Stop 未生效，finally 第二次 Stop 恢复 edit，正常 exit 0、相机/工作区恢复。保留 driver FAIL；`rotation_full_01` 已验证正常 Stop/cleanup。后续再做一次冻结 driver 的完整 GBV closure。 |

数值 gate 在 conservative 结果分析前固定：stationary 中央 ROI RMS <=1.0（8-bit）、P99 <=2；图像检查仍是独立 gate，
非有限数值、manifest 缺帧、控制未完整落入 capture、异常/强制退出、恢复失败均不能算 PASS。现有 analyzer 已区分 runtime/transport 与 visual gate。
后续 fixture driver 在启动前复制到 artifact `driver/` 并记录 SHA，避免工作区脚本继续修改造成 provenance 漂移。

Main fixture 修正：原 `BaselineCamera` 只有 CCamera、tag=Untagged；`Scene::FindMainCamera()` 要求 tag=MainCamera。
runner 仅改自己的 cloned scene，保存 `main-camera-fixture.json`，原 fixture 不变。早期 128 帧旋转只覆盖部分控制，保留事实；完整覆盖以 `rotation_full_01` 为准。

本表记录时的最后画质缺口为无 DepthOnly 的复制 fallback；后续 linear-copy clone 的 static RMS `2.43216`、settled `2.21070` 仍为 visual FAIL。
该缺口已由上方 final candidate 的材质 GBuffer depth 重放修复并复验，不能将本表旧 pair 的失败抹除或把其余 PASS 自动转移到新 pair。
无新 CPU leak 类型：完成的本轮运行仍为既有 22 个基础 Type 分配；不声称全局 leak-free。更广的动画/透明 reactive 和长期 context/resize 仍按原范围留待后续。

### M2 Acceptance Closure (2026-11-04, historical trials)

- 新证据根目录 `F:/AiluEngine/TestArtifacts/fsr_m2_acceptance_20261104/`；保留所有失败运行，不混用二进制。
- `ui_normal_01` 意外启用 GBV（空环境变量被当作 enabled），首帧发现 cubemap camera CB 中未初始化的
  `_pre_exposure_ev_texture_index=0xCDCDCDCD`，原生 #936 descriptor 越界并 exit 2170。已按值 `1` 判断开关，
  cubemap 六个 CB 初始化并使用 invalid exposure handle / scalar 1，保持 canonical radiance。
- `ui_normal_02` 原生点击 FSR 后 active `469x554 -> 704x832`，Quality 与尺寸行符合实际 camera；Light 下原生回切 Bilinear。
  正常 exit 0，InfoQueue callback 覆盖 18,100 frames：errors 0、warnings 280；这是 GBV=false 的旧二进制证据。
  warning IDs：1361=1、677=3、679=12、971=257、974=7。未声称 warning-free。
- Light 截图暴露 camera settings panel 采样场景背景导致暗字不可读；已改用现有主题 surface brush，两套主题待修复后二进制复验。
- `extended_gbv_01` 正常退出但验收 FAIL：1,231 frames / 3,690 errors，分别为 SSAO bilateral blur 未绑定 normals（2,462）
  和 Gizmo billboard 未绑定 fog accumulation（1,228），均为 #935。已补齐两个 kernel 的 binding/RG read 和 Gizmo 的 fog read/binding。
  Bloom capture timeout 的直接原因是 fixture 没有 global PostprocessVolume，源码明确在此时关闭 Bloom；driver 改为临时创建 Volume 并最终 undo。
- `build_gbv_bindings.log` 全量 `build-debug` PASS；最终 Engine SHA `D93AA21E91421BEE0B4FEA57ED4D25577A79ED586D126273B9B83CF069385C17`，
  Editor SHA `14E59E8CC35ECBABDAC4EC88A575EF60F5B27572B3740FBDDE85E889A3CE9B46`。
  三个直接 smoke（CameraTemporalHistory、D3DDepthStencil、StreamlineDx12Bridge）、JS/Python syntax 和 diff whitespace 检查 PASS。
- `extended_gbv_02` 因首次只读 RPC 的 server `editor_not_ready` 超时而提前结束，关闭超时后 forced=true；不是有效 GBV 完整运行。
  client 仅对初始只读 camera 查询增加有限 not-ready 重试，写操作不自动重复。
- `extended_gbv_03` 首帧 crash（exit `0xC0000005`）：CubeMapGen 的 graph callback 经 `Mesh::s_cube.lock().get()` 得到空 mesh，
  `Mesh::GetIndexBuffer` 解引用；保留 `crash.log`。CubeMapGen 现从 ResourceMgr 获取并验证当前 cube Ref，由 pass 持有，避免回调依赖未固定的全局 weak snapshot。
  这证明弱引用在使用时为空；其被清空/替换的准确源头尚未断言。需要在新二进制上继续完整复验，以上 D93 不再是最终 pair。
- `build_cubemap_mesh_owner.log` 全量 Debug PASS；当前 Engine SHA `7C00E0B801AB8184BAB26EAFBFED9C75EBCA9B3EF29FEB40FFF3FA4EF081AE5C`，
  Editor SHA `4F37D6FA7027DB59EE15645EFA4BACA85C96FD17E22681B53EA3B23B3261AE67`。
- `extended_gbv_04` 用该 pair 正常 exit 0，75 frames / errors 0 / warnings 283，包含 FSR dispatch；driver FAIL 于
  `scene.set_property(_settings._bloom._enabled)` 返回 property_not_editable。Volume 默认已经开启 Bloom，移除多余嵌套写入；
  不能把该短运行算作完整 Main/Bloom/rotation PASS。`extended_gbv_05` 正在继续。
- Main/Bloom/rotation、最终 native UI/fault/material gates 尚未宣布 PASS。M3 未启动。

### M2 Diagnosis — Overlay Depth / CPU Lifetime (2026-11-04)

- 当前仍为 M2，M3 未启动。新增诊断根目录 `F:/AiluEngine/TestArtifacts/fsr_m2_diagnose_20261104/`，保留所有 RED/GREEN 和不同二进制证据。
- `baseline_01` 分别抓取 SR native output、input color/MV、ToneMapping、FinalBlit；fog on/off 对照排除雾为主要来源。
  中央 ROI 的 FinalBlit 最差相邻帧 RMS 为 `3.330506 / 3.319311`（8-bit），ToneMapping 仅 `0.124209 / 0.137637`；静止 MV XY 全为零。
  变化主要进入 vendor 之后的 grid/gizmo 叠加层，而非 FSR raw color 或静止 MV 方向。
- overlay shader 原直接点采样 jittered 低分辨率深度，grid shader 则用 `TransformWorldToHClipNoJitter`；UV jitter 补偿试验 `jitter_fix_diag_01`
  仍有中位 RMS `2.496962 / 2.466548`，不足以解决低分辨率 silhouette coverage 量化。保留该试验，不将其列为修复 PASS。
- 最终方案复用已有 DepthOnly pass，为具备完整 opaque DepthOnly 的 SceneView SR 视图在输出分辨率绘制无 jitter overlay depth，使用 command-local camera CB 并恢复原绑定。
  不支持 DepthOnly 的自定义材质保留复制 fallback。增加一次深度绘制，性能尚未单独验收。
- `stable_depth_final_01` GREEN：FinalBlit ROI 最差 RMS `0.141173 / 0.133229`，中位 `0.102811 / 0.101578`，P99 均为 0；已查看最差原始帧对及 8 倍差值图。
  这支持该 fixture 的静止叠加层回归修复，不覆盖所有自定义材质、alpha-test、变形和运动路径。
- `fsr_off_control_01` 从未启用 FSR，同一旧二进制正常退出仍有 32 条 / 12,240 bytes：22×440-byte 基础 Type、10×256-byte Material block。
  `jitter_fix_diag_01/lifetime_analysis.json` 将 10 个地址精确关联到 CommonRenderPipeline 内嵌 PickFeature 的 Pick/Select/Sprite/Outline 材质；均未调用 Material 析构。
  Gizmo/Pick 的函数静态 `Get<Material>()` 是借用裸指针，已排除其为这些分配的 owner，不能根据 static 名称判断共享所有权。
- 根因：Editor 通过基类 `RenderPipeline*` 及 `AL_DELETE/std::destroy_at` 销毁 CommonRenderPipeline，但基类无虚析构，派生 PickFeature 未析构。
  已加虚析构；GREEN 正常退出仅余 22 条 / 9,680 bytes 基础 Type，全部 10 个材质属性块释放；DXGI teardown messages=0，workspace 保护/恢复全部 true。
- 剩余 22 条来自 `Type::InitBaseTypeInfo()` 的进程期 registry 分配，注册表只有原始指针且没有释放阶段。属于已确认的原有 bounded retained allocations；
  不能标为 leak-free，也不能安全地直接删除所有 registry 条目（generated Type 另由函数静态 unique_ptr 持有、StaticClass 缓存借用 Type*）。反射生命周期收尾单独跟踪。
- SDK dispatch 诊断：GREEN camera 169，revision 4/5 分别 `889/156` 次成功 dispatch，各自恰好 reset=1、失败=0；revision 5 对应 FOV 60→65 突变。
- `mode_mv_final_01`：三个 64 连续帧 MV 捕获均完整。以 `abs(UV)>1e-5 && abs(UV)<0.1` 选有效像素，排除开头 4 帧初始化后，
  相机向右 / 相机向上 / 物体向右的独立预期 UV 符号分别为 X− / Y+ / X+，有效样本 `58,784 / 61,482 / 3,143` 的符号匹配率均为 100%。
  这验证所测 fixture 的 MV 方向，不是完整速度幅值/全部动画和透明物体验收。动态变换通过 undo 完整恢复，world matrix 与原值一致。
- 显式 Camera Cut 通过 `editor.set_scene_camera(reset_history=true)` 调用现有 `MarkTemporalHistoryReset()`，revision 4→5 恰好一次；
  该 revision 的 95 次 SDK dispatch 中 reset=1、失败=0。各 sweep revision 6/7/8 分别 572/595/828 次 dispatch，各 reset=1。
- 同轮 FSR+AA=TAA 请求实际 mode=FSR；随后 DLSS Quality active=true（469x256→704x384）并完成 32 帧 FinalBlit；TAA 恢复后捕获 TemporalAA 8 帧，
  Spatial 恢复后 jitter 全零。原相机 mode/AA/pose/FOV、测试实体变换和 workspace 配置均恢复；Editor exit=0，残留仅 22 个基础 Type。
  实体 inspect 的 legacy 类型探测产生 `StaticMeshComponent/CHierarchy` Type::Find 非渲染错误，已将未来 driver 改为只读基本实体/world-matrix 信息；
  不将该次日志称为全局零错误。NGX startup 的 dlssd cache miss 也不代表 DLSS SR dispatch 失败，实际激活与出图证据另列。
- `native_rdc_final_01`：RenderDoc 1.43 下实际 FSR active，前后 FinalBlit 各 2 帧，原生 capture 44,311,485 bytes，SHA-256
  `636e83285465356f0a89288ef2dbcb9def4180d13c413c64bef0d9bc1c5a75df`。隐藏独立 helper replay 成功，保留原有 qrenderdoc PID 3160。
  shader reflection 定位 Color/Depth/MV ResourceId 3179/3173/3176（均 469x256），output 3180（704x384 RGBA16F）；SDK event 703 的输入均 ALL_SHADER_RESOURCE、output UAV。
  engine event 728 读 output 为 ALL_SHADER_RESOURCE；三个输入已由 RG 末次使用 epilogue 转 COMMON（RenderGraph.cpp 的 transient final usages），不是 SDK 状态错误。
  `replay_report_v2.json` 的五项 state gates 全 PASS；这是一帧的原生状态证据，不替代独立 InfoQueue/GBV。Replay debug_messages=0 也不当作 native InfoQueue=0。
  早期 `replay_report.json` 仅枚举候选资源，默认 state_inspection_passed=false，不是 GPU failure；v2 才按 shader reflection 完成输入身份与状态 gate。
- 最终 mode/native 回归绑定同一二进制：Engine SHA `39D46ED7D482FD87604C996925C2636F7A4529D76D71177E4ED796A3C8F470A9`，
  Editor SHA `584EE5E092FF1107E63D0F06021197D5653A63C0FB425D8F32317A0C0F86BBA4`；native capture 的 Editor 正常退出、全部 workspace restoration true。
  `dlss_timings.json` 观察到 PostprocessOverlayDepth 0.004405ms、SuperResolutionEvaluate 0.266863ms；只属该低分辨率抓帧运行的单点观察，不是性能验收。
- GREEN 二进制：Engine SHA `1FDF1B6EEC38F15223FD7023803CD8027060486B533209796FDA07AD2D9E5BC5`，Editor SHA
  `C3CA2FD2E28C1825DD9166D7AD8DB2FA539CF10587F1119D1E1A19C1435F1EA6`；之后仅增加 primitive-buffer 空指针防护及 SR/reset 自动化观测，将单独绑定最终回归 SHA。
- `build_stable_depth.log`、`build_modes_final.log` 的 `cmake --build --preset build-debug` 均 PASS；材质/dispatch 诊断仅 Debug 且由环境变量启用。
- 六个本轮实验（baseline/off control/UV试验/stable depth/mode MV/native RDC）的 driver 与 Editor exit 均为 0、均未强制终止、workspace restoration 全 true。
  当前无测试 Editor 遗留；最终脚本语法、数值分析、git diff --check 通过。已有 Python cache 保持原状，新分析器禁止写入 repo bytecode cache。
  最终 Engine SHA 下直接运行 CameraTemporalHistorySmoke、D3DDepthStencilSmoke、StreamlineDx12BridgeSmoke 均 exit=0，日志为任务根目录各自的 `*_final.log`。

### M2 Resume / State and Projection Contract (2026-11-04)

- 工作区起始 clean；当前机器为 RTX 5070（驱动 `32.0.16.1742`），不能沿用 2026-10-13 GTX 1050 的运行结论。Debug cache 的 FSR/Streamline 均为 OFF；已通过
  `cmake --preset debug -D AILU_WITH_FSR=ON -D AILU_WITH_STREAMLINE=ON` 恢复，roots 指向现有 ignored package，保留 SDK-on 配置供继续验收。
- 源码已超出旧计划基线：Camera 使用共享 SR mode/quality，并已有额外质量档位和自动 mip bias；SR Pass 有预曝光域转换。
  这些不是本次新增内容，不据此宣布 M3 已开始或通过。
- 修复 FFX 输入状态声明：RG `kReadSRV` 对应 `kAllShaderResource`，原 `COMPUTE_READ` 只包含一个读状态位；改为
  `PIXEL_COMPUTE_READ`，不添加额外 barrier。实际 SDK 内部转换/出口状态仍需 native capture/replay 验收。
- 修复 Snapshot 垂直 FOV：当前 `FovH()` 已兼容映射到 vertical FOV，旧代码按水平 FOV 再除 aspect 会错误缩小视角。
  现直接使用 `Camera::VerticalFov()` 的弧度值；`StreamlineDx12BridgeSmoke` 新增横屏/竖屏实际投影矩阵 oracle（容差 `1e-5`）。
- 新增 `Test/RunFsrM2EditorAcceptance.ps1`：复制二进制、SDK、fixture assets 和当前 Engine 资源到 F 盘任务目录，独立 config/layout、PID 校验、隐藏进程、有限超时；
  复用 `FsrDepthEditorAcceptance.mjs`，不修改用户工程或 workspace 配置。`Test/AnalyzeFsrM2EditorAcceptance.py` 验证 manifest 数量、文件、尺寸、帧连续性和相机恢复并生成对比图。
- `cmake --build --preset build-debug` 最终 PASS；新增 smoke 属于非默认目标，因此另用同一 preset 的 `--target StreamlineDx12BridgeSmoke` 显式构建并运行 PASS。
  `CameraTemporalHistorySmoke`、`D3DDepthStencilSmoke` 直接运行 PASS；它们分别是 CPU 相机/深度转换证据，不是 SDK reset/GPU barrier 验收。
- 最终运行 `depth_final_01`：provider `3.1.5`，FSR active=true，render `469x256`、output `704x384`；Off/FSR 各 128 连续 FinalBlit PNG，均无 engine-frame gap。
  另有 Off/FSR 深度、FSR HDR output、TAA 最终图各 3 帧；8 个 capture manifests 全部完整。TAA 恢复 `aa_mode=2, fsr_active=false`，原相机 pose/FOV/AA/FSR 设置恢复。
- 已查看 `comparison.png` 的 Off/FSR/TAA 输出，未见旧的偏移深度轮廓遮挡；这只是所测视角的图像检查。FSR 运动序列最后控制帧后不足 32 帧停稳余量，
  analyzer 记录 `tail_frames=0`、RMS/P99=null，不能宣布静止闪烁或时域稳定性通过。日志未见 `[ERROR]`/FSR dispatch failed，未进行独立 InfoQueue capture，不能称 Debug errors=0。
- 产物根目录：`F:/AiluEngine/TestArtifacts/fsr_m2_20261104/`。最终证据 `depth_final_01/analysis.json`、`comparison.png`、原始 capture/session manifests、
  camera observations/restoration、`run-summary.json` 和 runtime configs。最终 Engine SHA-256 `C7C20753FA85CA07A25E984E5B849F797EB69A73151326A0577423F55B826114`；
  Editor SHA-256 `B2D359900CDCEED290F349A622EC7B83495B016FF5314705C457314DB3590499`。
- 保留失败：`depth_run_01` 漏带 shader 相对包含的 `Engine/Inc/Render/ShaderInterop.h`，shader 编译失败后析构崩溃；runner 已补齐复制，`depth_run_02` 与最终运行均可捕获。
  中间 `build_state_fix.log` 的 Engine `LNK1201`（PDB 写失败）发生在旧 Editor 仍运行时，退出后 `build_final.log` 全量构建通过；不混用前后二进制。
- 退出边界：上述两次 driver exit=0，但初版 runner 未完成正常退出，旧摘要仅以非零 exit 推断 `ForcedTermination=true`，不能据此确定具体关闭路径；
  新 runner 分开记录 CloseRequested/ForcedTermination/EditorExitCode，并增加按 PID 校验的既有 `WM_CLOSE` fallback。复验结果如下。
- 最终补充 `depth_final_02` 使用相同 Engine/Editor SHA，10 个 sessions 完整且无 frame gap；增加 Off/FSR 各 32 帧独立静止对照。
  ROI `[211,115,528,307]` 的最差相邻帧 RMS/P99（8-bit）分别为 Off `0.0872188 / 0`、FSR `3.4315965 / 1`；FSR 全图 RMS 为 `1.6300128`。
  已查看 `fsr_stationary_worst.png`（原始帧对 + 8 倍差值），变化集中在物体边缘，不能将静止稳定性列为 PASS；需要排除 overlay、fog、曝光/时间域等影响再归因。
- `depth_final_02`：driver exit=0、Editor exit=0、CloseRequested=true、ForcedTermination=false；日志包含 `D3DContext Destroy` 和 teardown 后 DXGI report `hr=0, messages=0`。
  这是正常退出与 DXGI 存活对象报告，不能替代 InfoQueue/GBV；allocator 同时报告 **32 条 CPU memory leak warnings**（含 Type.cpp、Material.cpp），缺少 FSR-off 进程对照，未归因于 FSR。
- 正常退出发现 Editor 仍写回源码目录 `Editor/dock_layout.json`；已用 `depth_final_01/runtime/dock_layout.json` 的原始副本精确恢复，
  两个预运行 runtime 副本 SHA 一致且 Git blob 与初始 HEAD 一致。恢复 SHA-256 `7A3924D05ACAB42A266D283624C0959495791231162F609A0DEFB7A7526F9D3F`，
  `depth_final_02/workspace-restoration.json` 保存记录，Git diff 确认该文件无变更。runner 已补齐 workspace 配置/布局的前置备份、finally 恢复和哈希记录；
  新增保护逻辑完成语法检查，尚未再跑完整 Editor。当前没有遗留测试 Editor。M2 保持 PARTIAL；M3 未启动。

### M2 FSR Overlay Depth Regression (2026-10-13)

- 后台 Editor 的 `empty` 场景（3 entities，scene GUID `3df3d38a-e4cc-49e1-97a0-82d8e38d0e44`）已复现用户报告：开启 FSR 移动相机后，实际立方体旁的网格与坐标轴被偏移的旧轮廓遮挡。
- 根因是 `D3DConvertUtils::ConvertToD3D12DepthStencilDesc()` 在 `ZTest: Always` 时关闭 DepthEnable，忽略 `ZWrite: On`；`PostprocessOverlayDepth` 的 fullscreen `SV_Depth` 未写入，输出继续携带池化纹理的历史场景/坐标轴深度。修复为请求 depth writes 时保持 DepthEnable。另补齐 FSR context 的 `FFX_UPSCALE_ENABLE_DEPTH_INVERTED`，与当前 Reverse-Z 源数据一致，不启用 Infinite Depth。
- 临时 R32F 深度读回 pass 仅用于诊断，现已完整移除。before/after 各 64 连续帧：before 深度唯一帧数为 1，轮廓中心横向移动为 0；after 唯一帧数为 64，中心移动 189.107 px，最大深度由 0.997487（历史轴线残留）降至 0.001233807（当前立方体），确认深度按本帧相机更新。
- 最终正常渲染路径（无诊断 pass）：FSR Off 与 FSR Quality 各抓取 128 连续 FinalBlit PNG，均为 896×512，无 engine-frame gaps；FSR 输入 597×341、输出 896×512，FSR active=true。完整运动后的停稳尾段分别为 39/64 帧；抓帧负载下观察帧率约为 12/8 fps、控制更新约 3.4/3.3 Hz，不代表正常运行性能。逐帧抽样/对比图确认偏移网格遮挡消失；另有 TAA 恢复的 3 连续帧与 fsr_active=false/aa_mode=2 记录。
- 增加 `editor.set_scene_camera(fsr_enabled)` 与 getter 的 FSR active/render size，支持后台复验；`Test/FsrDepthEditorAcceptance.mjs` 使用既有隐藏进程 runner，保存相机/实体/运动观察记录并恢复相机，不保存场景。配置 restoration 全部通过。
- `D3DDepthStencilSmoke` PASS（PATH 包含 Editor runtime DLL 目录）；`cmake --build --preset build-debug` PASS；`node --check Test/FsrDepthEditorAcceptance.mjs` 和 `git diff --check` PASS。新增 smoke 初次 namespace/非导出构造函数链接失败已修正，通过编译现有 `PipelineState.cpp` 解决，不扩张引擎公共导出。
- 证据均位于实际 `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe` 旁：`fsr_depth_before_20261013_4`、`fsr_depth_after_20261013_1`、`fsr_depth_final_20261013_2`；最终目录含 `analysis.json`、`before_after.png`、原始 PNG/DDS、camera observations、capture manifests 和 restoration records。早期 `before_1/2/3` 的 DSV 直读不支持/超时不算完整 depth capture。
- 边界：本次确认该 SceneView FSR 遮挡回归已修复，未完成 RenderDoc/PIX barrier 检查、独立 MV 方向/动态物体、Camera Cut reset、DLSS 回归或长期 resize/context 回收验收；M2 整体验收仍 PARTIAL，M3 未启动。前后运动使用相同目标轨迹，但实时插值和抓帧负载不同，不将像素差当作画质等价指标。

### M2 Context Creation Fix (2026-10-13)

- 用户实际选择 FSR 后报告 `context creation failed ... (unknown descriptor type)`。源码将 `ffxCreateContextDescUpscaleVersion` 扩展作为 `ffxCreateContext` 的入口，错误链为 Version → Override → Backend → Upscale。
- 修正 `FsrRuntime::Evaluate()` 的调用入口与链顺序为 Upscale → Backend → Override → Version；保留 SDK 2.3.0 API version、HDR/Auto Exposure flags 和查询得到的 3.1.5 provider ID。
- 本机独立 DX12 SDK smoke 使用 Editor 输出目录的真实 DLL：旧链稳定返回 `2`（UNKNOWN_DESCTYPE），新链返回 `0`（OK）；随后查询实际 context provider 为 `3.1.5` / `17700776140660019205`，销毁返回 `0`。源码、可执行文件与日志位于 `artifacts/diagnostics/fsr-context/`；本次未运行 Editor/capture，不能据此认定 M2 图像/GPU acceptance 通过。
- `cmake --build --preset build-debug` PASS；`git diff --check` PASS（仅现有 LF/CRLF 提示）。构建后的 engine 和 Editor 输出目录 `Engine_d.dll` SHA-256 一致。重启更新后的 Editor，再选择 FSR 验证实际 dispatch 与画面。

### M2 Implementation

- `RenderPipeline::Render()` now resolves FSR/DLSS/fallback before `PrepareRenderFrame()`; FSR Quality render dimensions come from the SDK query and do not multiply `RenderScale()`.
- The existing SR feature/pass now serves DLSS and FSR, declares SRV/UAV usage, and snapshots FSR camera/frame parameters before the native callback. The existing spatial fallback and `_upscaled_color` handoff remain in place.
- Camera FSR request is mutually exclusive with DLSS; resolved FSR dimensions drive jitter and `RenderSize()`. TAA is skipped and its history invalidated for both SR modes.
- `FsrRuntime` creates a provider-overridden 3.1.5 Upscale context per camera key, dispatches HDR Color/Depth/Motion Vectors into the output UAV, marks reset on first dispatch or history revision changes, and falls back on a later frame after dispatch failure.
- Scene View camera settings now offer Bilinear / Point / DLSS / FSR. FSR and DLSS requests stay mutually exclusive; the shared quality row lists FSR's currently supported Quality mode or DLSS's three modes and reports active dimensions or the standard-rendering fallback.

### M1 SDK Lock

- SDK: AMD FidelityFX SDK `v2.3.0`，Upscaler provider 严格选择 `3.1.5`；DLL 自身文件版本不能代表选中的 provider 版本。
- Runtime files: `amd_fidelityfx_loader_dx12.dll` (`2.3.0.2740`, SHA-256 `E2D85AA05A9BD9ED8B38935FDF5199372CCA6F74C12015143BB6F945EE1608AA`)；`amd_fidelityfx_upscaler_dx12.dll` (`4.1.1.2740`, SHA-256 `D0DCCCC74A43C44BA435B7A369B456E0970D8A4464E4BD683119B374F2C9FB46`)。两者 Authenticode 均有效，签名者为 Advanced Micro Devices。
- Release package `FidelityFX-Samples-v2.3.0-prebuilt.zip` SHA-256: `F90890B9323BB2F4F2404AC4CDC9395E8495ECDAC6F7AA0BCDF1AD1848422273`。匹配源码 tag archive SHA-256: `E7F274930086405071C01B4E7E1DE8CD3BB9FBCB987D711EBF65169464C28455`。仅将所需 API/upscaler headers 和上述两个 DLL 暂存于本机 Temp SDK root；没有把 SDK/vendor 二进制或头文件复制进仓库。
- 暂存 SDK 子集（8 headers + 2 DLLs）SHA-256 tree manifest: `e4c177831a63687b65f218087775bccfe8803ee1502f6523d8a765c2b239a1de`。

### M1 Implementation

- 新增 `FsrRuntime` PIMPL；SDK 关闭时保留可编译 stub。SDK 启用时从 Engine 模块旁的 `FSR` 子目录按绝对路径加载 DLL，离线检查 Authenticode，只动态解析 SDK C API，并对 D3D12 device 查询 Upscale providers；按返回的名称选择 `3.1.5`，复制名称并记录 provider ID。
- `D3DContext` 在 DX12 pipeline 初始化后探测 FSR，GPU idle 后、原生设备释放前关闭 FSR runtime。FSR 不代理或替换 DX12 device/factory/swapchain，也不改 Streamline 路径。
- CMake 增加默认关闭的 `AILU_WITH_FSR` 和 SDK root 配置；默认从 `Engine/Ext/Packages/fidelityfx-sdk-2.3.0` 读取 SDK，启用时检查所需 headers/DLLs，并在 Engine 后构建步骤将两个 DLL 放到应用输出目录旁的 `FSR` 目录。
- 架构说明已同步至 `Doc/architecture/rhi-dx12.md`。

## Decision Log

- 2026-11-04：以当前 Camera projection 与 RG access mapping 为接口真相，修正旧 SR snapshot FOV 与 FFX read-state 声明；不重写 Camera/MV/RG。
- 2026-11-04：新验收产物统一放 F:/AiluEngine/TestArtifacts，隔离复制 Editor 与项目，覆盖旧技能中 executable-adjacent/Saved 的位置建议；构建/图像/状态/生命周期分别记录。
- 2026-10-13：完成 M1，选用官方 FidelityFX SDK v2.3.0 headers 与签名 runtime；使用 provider 查询名称选择 FSR 3.1.5，不硬编码 provider ID。
- 2026-10-13：FSR runtime 作为 `D3DContext` 拥有的可选 DX12 helper；只在 DX12 pipeline 建立后探测，在 GPU idle 后先于 native device teardown 关闭。
- 2026-10-13：M2 复用一个 SR RenderFeature；`Camera::FsrSR(bool)` 是当前 development switch，启用时互斥清除 DLSS 请求，Quality render size 由 SDK query 获取。
- 2026-10-13：尺寸变化时将旧 FSR context 保留到 runtime shutdown（其发生在 GPU idle 后）再销毁，避免 GPU 仍有工作时释放 SDK 资源；多次 resize 的回收策略留给 M3。
- 2026-10-13：本机 FidelityFX 2.3.0 与 NVIDIA Streamline 2.14.1（含 DLSS runtime）均使用 ignored `Engine/Ext/Packages/` 子集；版本、来源和树校验值由 `Scripts/packages.json` 锁定，`Scripts/setup_ext.ps1` 可验证/恢复；CMake SDK root 默认指向对应包目录。
- 2026-10-13：按用户要求将 FSR 接入 Scene View camera upsampling selector；M2 UI 只暴露当前 FSR Quality 能力，不让 Balanced/Performance 选项误写到 DLSS 或显示尚未支持的 FSR 档位。

## Surprises & Discoveries

- v2.3.0 upscaler DLL 文件版本为 `4.1.1.2740`，同时暴露 FSR 3.1.5 provider；因此 DLL file version 不能用于判断 FSR provider 版本。
- 官方预编译 release 包包含签名 DLL，但缺少本集成需要的公开 API headers；headers 从相同 `v2.3.0` tag 的源码包提取。
- M2 SDK-on 路径使用 SDK query 得到 Quality 输入尺寸；SDK-on Debug 全量构建现已通过，FFX descriptor 链、Streamline/DLSS 集成均完成编译与链接；该次 Editor 首帧运行时受独立 ECS 崩溃阻断；后续 empty 场景后台抓帧已不复现，见本文件的 Overlay Depth Regression 记录。
- `StreamlineDx12BridgeSmoke` 直接编译 bridge 源文件而不链接 Engine；FSR-off 构建需在 bridge 中编译掉 FSR runtime 调用，避免该 standalone target 引入新的链接依赖。

## Validation

| 日期 | Milestone | 环境 / 命令 / 场景 | 结果 | 证据路径 |
| --- | --- | --- | --- | --- |
| 2026-11-04 | M2 diagnosis | baseline / UV补偿试验 / stable geometry depth | FinalBlit ROI 最差 RMS 3.33→0.141（fog on），静止 overlay regression GREEN；自定义无 DepthOnly 回退和完整运动画质仍未验收 | `F:/AiluEngine/TestArtifacts/fsr_m2_diagnose_20261104/stable_depth_final_01/diagnostic_analysis.json` |
| 2026-11-04 | M2 lifetime | FSR-off独立进程 / 材质地址归因 / virtual destructor GREEN | 原32条中10个材质块释放；22基础Type常驻分配保留为已定位BASELINE，非leak-free | `F:/AiluEngine/TestArtifacts/fsr_m2_diagnose_20261104/stable_depth_final_01/lifetime_analysis.json` |
| 2026-11-04 | M2 regression | 三组MV各64帧、Camera Cut、FSR/DLSS/TAA/Spatial | 有效MV样本符号100%匹配；Cut reset恰好一次；实际DLSS出图及模式/实体/相机恢复PASS | `F:/AiluEngine/TestArtifacts/fsr_m2_diagnose_20261104/mode_mv_final_01/mode_mv_analysis.json` |
| 2026-11-04 | M2 native state | RenderDoc FSR capture + replay，SDK703→engine728 | 五项资源状态gates PASS；独立 InfoQueue/GBV NOT RUN，保持验证级别边界 | `F:/AiluEngine/TestArtifacts/fsr_m2_diagnose_20261104/native_rdc_final_01/replay_report_v2.json` |
| 2026-11-04 | M2 | FSR/Streamline ON；`cmake --build --preset build-debug`，另显式构建/运行 SR bridge smoke | PASS；FOV projection oracle；CameraTemporalHistory/DepthStencil smoke PASS；中间 PDB 写失败见上文 | `F:/AiluEngine/TestArtifacts/fsr_m2_20261104/build_final.log`、`build_sr_smoke.log`、`sr_bridge_final.log` |
| 2026-11-04 | M2 | RTX 5070，Baseline3D 隔离 Editor；FSR Off/Quality/TAA | Capture/integrity/camera restoration PASS；8 sessions，Off/FSR 各 128 连续帧；图像抽查完成；完整 M2 PARTIAL，正常 shutdown NOT PASSED | `F:/AiluEngine/TestArtifacts/fsr_m2_20261104/depth_final_01/analysis.json`、`comparison.png`、`run-summary.json` |
| 2026-11-04 | M2 | 同一二进制；补 Off/FSR 各 32 静止帧与按 PID 正常关闭 | 10 sessions/integrity PASS；Editor exit 0，DXGI live messages 0；FSR 边缘变化高于 Off；32 条 CPU leak warnings 未归因，完整 M2 PARTIAL | `F:/AiluEngine/TestArtifacts/fsr_m2_20261104/depth_final_02/analysis.json`、`fsr_stationary_worst.png`、`run-summary.json`、`workspace-restoration.json` |
| 2026-10-13 | M1 | `cmake --build --preset build-debug`，`AILU_WITH_FSR=OFF` | PASS；完整 Debug preset 构建 | `F:/AiluEngine/build/debug` |
| 2026-10-13 | M1 | Debug `Engine`，`AILU_WITH_FSR=ON`；`cmake --build --preset build-debug --target Engine -- /m:1` | PASS；SDK API 编译、链接和 post-build DLL 部署 | `F:/AiluEngine/build/debug` |
| 2026-10-13 | M1 | `cmake --build --preset build-release`，`AILU_WITH_FSR=OFF` | PASS；完整 Release preset 构建 | `F:/AiluEngine/build/release` |
| 2026-10-13 | M1 | Release `Engine`，`AILU_WITH_FSR=ON`；`cmake --build --preset build-release --target Engine -- /m:1` | PASS；SDK API 编译、链接和 post-build DLL 部署 | `F:/AiluEngine/build/release` |
| 2026-10-13 | M1 | Hidden DX12 Editor startup + `RunDescriptorPageGrowthSmoke.ps1`，GTX 1050，FSR enabled | PASS；provider `3.1.5` ID `17700776140660019205`；smoke exit 0、`D3D12_ERROR_CORRUPTION=0`、正常 `D3DContext Destroy` | `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/fsr_m1_probe_3f88b1c919074c6c80837a92c9c218a3` |
| 2026-10-13 | M1 | 同一 hidden startup smoke，分别移除 loader / upscaler DLL | PASS；两种缺失情形均记录 FSR unavailable，Editor smoke exit 0 | `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/fsr_m1_missing_amd_fidelityfx_loader_dx12_23649bf8e90c4fd1a026ac03f9dfe288`；`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/fsr_m1_missing_amd_fidelityfx_upscaler_dx12_3b303d760f224b4bbd702ceabc2b5326` |
| 2026-10-13 | M1 | `git diff --check` | PASS；无 whitespace errors | workspace |
| 2026-10-13 | M2 | `cmake --build --preset build-debug` | PASS；FSR OFF 完整 Debug preset；Engine、Editor 与 smoke target 均完成构建。未运行 smoke executable | `F:/AiluEngine/build/debug` |
| 2026-10-13 | M2 | `git diff --check` | PASS；无 whitespace errors | workspace |
| 2026-10-13 | M2 | `cmake --preset debug -D AILU_WITH_FSR=ON -D AILU_FSR_SDK_ROOT="C:/Users/liusongchen_e/AppData/Local/Temp/fsr-sdk-2.3.0-build"`；`cmake --build --preset build-debug` | PASS；SDK-on 全量 Debug preset 构建成功，Engine、Editor 和默认 smoke target 链接完成；`F:/AiluEngine/build/debug/CMakeCache.txt` 确认 `AILU_WITH_FSR=ON` | `F:/AiluEngine/build/debug` |
| 2026-10-13 | SDK package layout | Configure Debug with `AILU_WITH_FSR=ON` and `AILU_WITH_STREAMLINE=ON`, both SDK roots set to `Engine/Ext/Packages`; `cmake --build --preset build-debug` | PASS；完整 Debug preset 编译和链接成功；CMakeCache 确认两个开关均为 ON、roots 均在 `Engine/Ext/Packages/`；Editor 输出同时包含 FSR DLL 及 Streamline/DLSS runtime | `F:/AiluEngine/build/debug`；`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/FSR`；`.../Streamline` |
| 2026-10-13 | M2 | SDK-on Editor 启动，Stage5 Acceptance project，GTX 1050 / DX12 | PARTIAL；日志确认 SDK 2.3.0 已加载，provider `3.1.5` ID `17700776140660019205` 可用；首帧在 `Register::View<PostprocessVolumeComponent>()` 越界访问崩溃，未触发 FSR dispatch 或输出图像 | `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/PathTracerStage5Acceptance_20260929_104243/project/FileAppender_log.txt`；`.../project/crash.log`；启动输出 `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/fsr_m2_sdk_on_startup_20261013_1409` |
| 2026-10-13 | M2 Scene View UI | `cmake --build --preset build-debug` | PASS；AiluHeadTool 重新生成 RenderView reflection code，Editor 和全部默认目标成功构建；FSR selector 与状态代码已编译。未进行 Editor 交互验收（已知首帧 ECS crash 仍在） | `F:/AiluEngine/build/debug` |
| 2026-10-13 | SDK package layout | Stage AMD FidelityFX 2.3.0 and NVIDIA Streamline 2.14.1 under ignored `Engine/Ext/Packages`; verify 10/45-file package trees against `Scripts/packages.json` | PASS；FSR tree SHA-256 `e4c177831a63687b65f218087775bccfe8803ee1502f6523d8a765c2b239a1de`; Streamline release archive SHA-256 `92c4d954631a1710da86ca3fa8d5034f2b9503838c95fc4ae977ae149319781b`, trimmed package tree SHA-256 `911e3af85541391d346b27f9d8063fb2153804b166be448b6b830cd0db5161bf`; both package paths ignored by Git | `Engine/Ext/Packages/fidelityfx-sdk-2.3.0`; `Engine/Ext/Packages/streamline-sdk-2.14.1` |
| 2026-10-13 | M2 | `git diff --check` | PASS；无 whitespace errors（仅提示若干现有工作文件的 LF/CRLF 转换） | workspace |

## Blockers

M2 的限定 FSR Quality 路径无剩余阻塞。Debug/GBV errors 为 0；warning 原始消息、既有 Type 分配、独立 TAA 轮廓波动仍保留，不能声明全局 warning/leak/temporal-free。
无 SDK、pre-dispatch failure、Scene/Main、native selector、完整旋转、MV/Cut、Bloom/alpha-test、无 DepthOnly 材质 fallback 已在 final pair 分层验收。
更广动画/透明材质、SDK 部分写入后失败、长期 resize/context 回收、多档 Quality/全 UI 与性能属于 M3 或独立后续，不扩展本次 M2 结论。

## Next Step

M2 已关闭；M3 READY / NOT STARTED。本次用户范围到 M2，未启动 M3 实施或验收。
后续明确继续 M3 时读取 README + 本文件 + m3 文件，保留本次 final pair 和所有 baseline/FAIL 证据；不要将独立 benchmark dirty work 当作已验收 FSR 二进制。

复核入口：`py -B Test/AnalyzeFsrM2AcceptanceMatrix.py F:/AiluEngine/TestArtifacts/fsr_m2_acceptance_20261104`。
运行时复验须用全新目录，从 `sealed-runtime-final/Editor.exe` 启动 `Test/RunFsrM2EditorAcceptance.ps1`；driver/SDK/scenario、cache 条件以每次 artifacts 为准。
最终摘要为 `final-acceptance-matrix.json`，图像抽查为 `final-image-review.json`，原生报告、运行/恢复、replay 与 smoke 仍保持独立文件。

## Known Follow-ups

见 README。

## Outcomes

M1 历史验收保留。M2 在 FSR 提交 `49e71394` 对应封存 Engine 559BAE... / Editor 9FEEE5... 上完成，结果 **COMPLETE / PASS_WITH_BASELINE**，M3 未启动。
修复 FFX/RG 输入状态、vertical FOV、SR SceneView stable depth（含缺失 DepthOnly 的实际 opaque pass）、pipeline 材质销毁，以及验收发现的 cubemap CB/mesh owner、SSAO/Gizmo 读取契约。
Main/Scene Quality、左右连续旋转、独立 MV/Cut、DLSS/TAA/Spatial、HDR Bloom/alpha-test、两主题原生 SR UI、missing/failure fallback、native replay 和独立 InfoQueue/GBV 均有 final-pair 证据。
保留 22 个基础 Type 分配、FSR-off TAA 局部轮廓波动、native warnings 及非 SR UI 已知问题；不声称全局 leak-free、零 warning、全材质/动画/性能或用户现场视觉验收。

## Resume Protocol

每次任务开始：读取 `README.md`、本文件、**当前 M 文件**；执行 -> 验收 -> 记录 -> 下一阶段。跳过任何未通过测试的阶段视为违反任务约束。
