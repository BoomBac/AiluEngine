# CPU Surfel → Deferred GPU Buffer

## Purpose

将已有 CPU Static Surfel 点集上传到独立的运行时 GPU buffer，绑定给延迟着色；用户自行实现 GI 算法。

## Scope

48B CPU/HLSL Surfel ABI、显式重建后的上传、逐 View RenderGraph 发布、Deferred SRV/count 绑定及空数据 fallback。
本任务为同一 rendering subsystem 内的单阶段接线，使用单文件 ExecPlan。

## Non-goals

不实现光照积分、空间查询、重建、传播、GPU placement 或新的 Editor 控件；不将 Debug Fixture 当作真实 GI 输入。

## Architecture Constraints

- 实际数据由 Surfel feature 持有；通过 feature-owned prepare pass 先于 DeferredLighting 发布 context handle/ref/count，不增加 Renderer 硬编码依赖。
- DebugData 仍为独立 64B 圆盘数据；实际 Surfel 为 ShaderFeatureInterop 中的 48B 结构，spacing 使用 float。
- 上传只发生于成功重建后；CPU rebuild/clear 仍要求 owner thread 加入 pending render recording，native lifetime 交给现有 fence 协议。
- 延迟 pass 声明 SRV read，显式绑定 _SurfelBuffer / _SurfelCount；无结果、禁用或不支持的 View 绑定单元素零 dummy 和 count=0。
- 提供返回 false 的算法入口，不改变现有 DDGI / Probe / IBL 结果；不加入伪 GI 采样。

## Baseline

- CPU placement 已完成，真实点集只进入 64B SurfelDebugSource。
- ShaderFeatureInterop 已有用户定义 Surfel，尚无消费者；_spacing 原为 uint，不能表达 h=.2。
- DeferredLighting 使用 DDGI → Static Probe → IBL，t22–24 已被 DDGI 使用；新 SRV 使用 t25。
- 保留现有 dirty changes，尤其 CommonPasses / ShaderFeatureInterop 的既有修改。

## Target Outcome

隐藏圆盘时真实 buffer 仍就绪；HLSL 可读取 position/spacing/normal/surface_id/irradiance/sample_count。
相同点集稳定，radius 与 GPU spacing 无关；清空、禁用和场景切换 count=0，无旧点集泄漏。

## Relevant Files

- Engine/{Inc,Src}/Render/Features/Surfel/SurfelGI.*
- Engine/Inc/Render/ShaderFeatureInterop.h、RenderingData.h
- Engine/{Inc,Src}/Render/Features/CommonPasses.*
- Engine/Res/Shaders/hlsl/deferred_lighting.hlsl
- Editor/Src/Automation/AutomationCaptureService.cpp（只扩展真实运行诊断）
- Doc/architecture/rendering.md

## Milestones

M1：完成 ABI/上传/发布/绑定/空 buffer，Debug 构建通过；在隔离副本临时注入诊断 shader，验证实际 Deferred GPU 读取和清空/禁用/场景切换。
诊断代码只进入测试副本，不进入产品 GI 算法。

## Current Milestone

M1 — Passed，接线与验证完成。

## Progress

- [x] 源码/架构和资源所有权核对。
- [x] 实现 48B ABI、独立 SRV/UAV 上传、feature-owned prepare、逐 View 发布与 Deferred 绑定，保留算法空入口。
- [x] Debug 构建、三个 CPU smoke tests、十个实际 GPU 数值场景及正常 shader 输出检查通过；最终 diff 审查完成。

## Decision Log

- 使用现有 48B Surfel 结构；保留 64B DebugSource，不混用 stride。
- 创建带 SRV/UAV 的运行时 buffer，为用户后续 GPU 写光照字段保留能力；当前不安排 UAV writer。
- count 和 handle/ref 放入每 View context；空路径由 DeferredLighting 自身持有的单元素零 buffer 兜底。

## Surprises & Discoveries

- 算法留空时 DXC 可移除未引用资源；验证必须通过测试副本中的实际字段读取，不能只凭资源声明或抓帧完成宣称绑定通过。
- Deferred 输出实际为 R11G11B10_FLOAT；诊断将 count 拆为两个精确整数通道，第三通道记录字段/分组检查错误位，避免 1021 等整数直接输出时精度损失。
- 一次隔离重启被既有 compute recipe 预热的同步 DXC 编译阻塞；线程栈定位后只关闭测试配置的 PrewarmRecipe/CaptureRecipe，未修改产品代码。

## Validation

- 源码与独立审查通过，未发现 ownership、stride 或逐 View 发布阻塞；本任务触及文件的 diff whitespace 检查通过。
- `cmake --build --preset build-debug`：PASS；本次仅执行一次构建。
- SurfelPlacementSmoke、SurfelRejectionSmoke、SurfelSceneGeometrySmoke：PASS。
- GTX 1050、D3D12 debug layer 开启、multithread render/graphics jobs 开启、SceneView render_scale=.1（96×51）。
  使用隔离副本临时诊断 shader 捕获 DeferredLightingPass 的原生 DDS；每帧所有像素均核对实际 SRV GetDimensions 与全部记录字段。
- h=.2、seed=2026：GPU count=1021、stride=48、surface 1=568 / surface 2=453；position/normal 有限、normal 单位长度、spacing=.2、irradiance/sample_count=0。
  独立运行的十个场景全部 PASS：空数据、重建且圆盘关闭、修改圆盘半径、失败重建保留、feature 禁用、重新启用、component 禁用、清空、切换场景、切回原场景。
- 恢复产品 shader 后重新启动：正常 Deferred 输出有限、非零且具有空间变化，排除了继续使用常量诊断 shader 的误判。
  产品 `SampleSurfelIrradiance` 仍返回 false；未验证或实现 GI 算法，也未进行原生视觉验收。
- 测试副本、临时诊断 shader 和验证脚本：`F:/AiluEngine/TestArtifacts/CpuSurfelDeferred_20261126/`。
  总结 `validation.json`、数值 `verification/results.json`、RPC `verification/rpc.json`，正常 shader 运行 `verification-production/rpc.json`。
  初次格式探测与预热超时保留为诊断证据；最终十项数值结果来自 runtime/captures-v2。场景/相机修改仅在副本内，不保存场景；正常 shader 已还原，测试 Editor 已关闭。

## Known Follow-ups

用户实现 SampleSurfelIrradiance 及计算 pass；UAV writer 必须显式声明 RenderGraph access 并更新版本后供 Deferred 读取。

## Outcomes

CPU 静态快照已接入真实独立 SRV/UAV buffer，并通过 per-view RenderGraph context 绑定到延迟着色；用户可在
`Engine/Res/Shaders/hlsl/deferred_lighting.hlsl:SampleSurfelIrradiance` 直接使用 `_SurfelBuffer` / `_SurfelCount` 实现算法。
Debug 可视化继续使用独立 64B 数据，未混用布局或恢复旧 GI 算法。

## Resume Protocol

本任务已完成，文件归档于 completed；后续算法属于新任务。恢复时读取相关源码与本文件验证记录，不将临时诊断 shader 放入产品。
