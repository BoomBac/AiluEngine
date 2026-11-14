# M3 — Editor Integration, Lifetime, Switching & Regression

## Purpose

把 M2 的能出图版本变为能日常使用的功能：画质档位、选项反馈、模式切换、大小变化、多相机/Context 回收和稳定性回归，仍然避免引入新的大型超分系统。

## Scope

- SceneView：Bilinear / Point / DLSS / FSR，Quality/Balanced/Performance 同一套质量设置或各自清晰映射。
- 稳健的 Quality / Balanced / Performance 分辨率、Context 创建和销毁时机。
- 运行时 GPU fence 安全、SDK 失败路径和 Debug/Release 双路径稳定。
- 对 DLSS、TAA、Spatial、窗口 Resize、重复 Camera Cut 的回归。
- 调试日志：requested / resolved mode、render/output size、SDK provider、实际是否发生 Dispatch。

## Non-goals

不做 FG、FSR4、Reactive Mask、高复杂度多 Camera 缓存机制、自动质量控制、性能基准大规模采集、序列化格式大迁移。

## Architecture Constraints

- 不改变 `StreamlineSR::Evaluate()` 已能工作的资源通路；仅共用入口/Pass。没有 SDK 时不显示虚假的“Active”。
- 能力/运行状态查询应低成本且不依赖每帧重新探测 DLL/GPU；Context 所有者必须明确。
- Context Destroy 前等待相关 GPU 工作完成，不能在 callback 或记录 CmdList 中途立即释放当前可能被 GPU 使用的资源。
- 不给 Renderer 增加散落的特定超分后端判断；模式解析留在统一入口，RG 仅调用当前 backend。

## Baseline

- `Editor/Src/Widgets/RenderView.cpp` 的 Upsampling 当前为 `Bilinear`, `Point`, `DLSS`，DLSS quality 行通过 `SetDlssControlsEnabled()` 控制。
- SceneView 状态文字使用 `camera->IsDlssSRActive()`、`RenderSize()`、`OutputSize()`；需要区分用户请求和 resolved 模式。
- `Camera::RenderScale()` 现有手工比例在空间放大时生效；FSR 应使用自身质量 ratio。没有完整 Camera 序列化 DLSS 状态的现有证据。
- M2 预期首次实现仅针对 Scene/Main Camera，Quality 模式已跑通。

## Target Outcome

编辑器可选择 FSR 三档；SDK 有效则显示 `FSR 3.1.5 Active: WxH -> WxH`，无效显示具体原因或 `FSR inactive; TAA/Spatial fallback`；切换设置/窗口/相机不崩溃、不泄漏，DLSS 可继续正常使用。

## Relevant Files

- `Editor/Src/Widgets/RenderView.cpp`, `Editor/Inc/Widgets/RenderView.h`
- `Engine/Inc/Render/Camera.h`, `Engine/Src/Render/Camera.cpp`, `Engine/Src/Render/RenderPipeline.cpp`
- `Engine/Src/RHI/DX12/FsrRuntime.cpp`, `FsrDx12Backend.cpp`
- `Engine/Src/RHI/DX12/D3DContext.cpp`, `D3DCommandBuffer.cpp`
- `Engine/Src/Render/Features/StreamlineSrPass.cpp` 或 M2 新 `SuperResolutionPass.cpp`
- `Engine/Src/Render/Features/TemporalAA.cpp`
- `Editor/Src/Inspector/ComponentEditors/CameraComponentEditor.cpp`（仅评估；目前没有 DLSS 开关）

## Milestones

M3（本项目最终强制阶段）。后续画质改进必须单独计划，不属于 M3 的验收前提。

## Current Milestone

**M3 COMPLETE / PASS_WITH_BASELINE**（2026-11-07，最终阶段）。

## Implementation Steps

### S1. Quality 三档

- `Quality=1.5x` / `Balanced≈1.7x` / `Performance=2.0x` 为用户可理解的默认比例。优先从当前 SDK query 获取质量 ratio/render resolution，再根据上/下限进行 clamp 和对齐。
- 确认切换 Quality 时是在**下一次相机 PrepareRenderFrame 之前**解析新 RenderSize，并使 history reset。
- 避免两套独立有效缩放比例：手动 `RenderScale` 在 FSR/DLSS 启用时不应叠乘；在 fallback 时按原 RenderScale 生效。
- 输出大小改变时，确保 Camera Matrix、RenderGraph 分辨率、Context maxRenderSize/最大输出尺寸同步更新。

### S2. 编辑器选项和状态

- `Editor/Src/Widgets/RenderView.cpp`：Upsampling 下拉增加 `FSR`；选择 Bilinear/Point 时关闭 SR 请求；选择 DLSS/FSR 时只使相应 backend 请求有效。
- Quality 行可复用现有 DLSS UI 行并重命名为 `Super Resolution Quality`，最少地调整显隐；不要另建一个功能重复的 FSR 行。
- 显示 `requested method`, `actual resolved mode`, `render/output resolution`, `availability reason`，不能仅依据用户选择展示 Active。
- SceneView `UpdateSceneCameraSettings()` 以及 dropdown 事件必须反向同步当前 Camera，否则切换 Camera 后 UI 与实际状态分叉。
- Camera Inspector 是否同步 UI：至少保证切换 Inspector 不把 SceneView 的模式错误覆盖；大规模跨编辑器状态同步可以留 follow-up。
- 暂不强推序列化（上传版本未证明 DLSS 状态已持久化）；若工程已有必要的 Camera schema 可安全增量扩展，需兼容旧场景，**绝不为序列化顺手大改场景数据格式**。

### S3. Context 生命周期和线程安全

- Context key 建议为 `Camera stable id + generation / backend + maxRenderSize + outputSize + flags`；若默认只有 Main/Scene 两个视图，可采用简洁的 `unordered_map<camera_id, context_state>`，不必提前建通用 ContextCache 子系统。
- 同个 Context 不可在两个 in-flight frame 中进行破坏性更新；当大小/flags 改变，创建新 Context，旧 Context 在 GPU fence 安全后销毁；设备重建/引擎 Shutdown 清空。
- Camera 销毁后 stale entry 要可回收；避免仅用裸 Camera* 作为永久 key。Scene/Main 同时渲染时不能互串历史。
- 再查 `RecordNativeCallback` 的执行线程、队列和 keep-alive；不允许 UI 线程直接销毁 render thread 正在使用的 FSR Context。
- 对“一个相机刚执行 FSR，马上切回 DLSS”以及“当前 GPU 尚在执行，立刻 resize”做压力测试。

### S4. Fallback 与用户可见错误

- SDK 不支持：在 Camera 解析阶段 fallback；消息清楚地区分缺 DLL、无 provider、DX12 无法使用、输入格式不支持。
- `ffxDispatch` 失败：记录错误码，确保**下一帧**禁用错误路径并重置历史；不要在每帧无条件重新 init 失败 Context，日志去重。
- 测试将 DLL 从应用运行目录移除（进程启动前）和 Runtime 主动禁用 FSR；启动及普通渲染仍正常。
- SDK 查询成功但后续 CreateContext 失败，也必须返回 “inactive + fallback”，不能留下已解析 `kFsrSR` 却没有正常输出的连续状态。

### S5. 完整回归与最小清理

1. 在不启用 FSR 的情况下，空间放大/TAA/DLSS 行为与 M1 前一致，特别是 DLSS Quality/RenderSize/Jitter/Reset。
2. 开启 FSR 的静止/运动/透明/水体/植被边缘拍摄对比；不可把本阶段可选 Reactive Mask 当成阻塞条件，但必须记录已知鬼影。
3. 对比 native 1080p、FSR Quality、Balanced、Performance 的 GPU 时间（尽量排除 VSync/CPU 限制）；不承诺 FPS 提升比例。
4. 重复 30 次切换算法/质量和 Resize；观察 Context 创建/销毁次数、显存、GPU Debug Layer、SDK 错误和日志增长。
5. 清理不再用的重复分支、重复 UI 元素和旧命名；**不要**重构与 FSR 无关的 DX12 状态系统。
6. 测试结束更新 `progress.md`，写出已通过用例、仍存在限制及后续追踪事项。

## Acceptance Criteria

- [x] M2 已通过，FSR Quality/Balanced/Performance 各能正常输出指定 presentation 大小的图像，渲染尺寸正确；额外覆盖UltraPerformance。
- [x] UI 显示 requested / active/inactive 一致；DLL 缺失与 GPU 不支持有明确提示；选择 Spatial 后无 FSR 调用。GPU不支持使用NoProvider注入，非物理设备实测。
- [x] TAA / DLSS / FSR 之间交替切换与回归通过，FSR重启静止ROI满足阈值、DLSS实际出图；保留冻结M2 TAA gizmo轮廓波动，未认证所有动态历史无瑕。
- [x] 三种窗口尺寸、Camera Cut、RenderScale、正常设备初始化/退出无Crash；设备移除/重建未测。
- [x] Debug原生33,149帧/errors0（GBV16,979）；RenderDoc五项状态门槛通过，运行期Context释放逐项满足实际fence。已有warnings单独保留。
- [x] 40轮与10次Scene/Main切换无Context持续增长，SDK76创建/76实际成功销毁；idle回收、日志去重通过。22 Type/9,680 bytes为独立BASELINE，非全局leak-free。
- [x] `progress.md` 的Outcome、Known Follow-ups、双配置封存SHA、失败历史及证据完整，计划归档。

## Progress

`COMPLETE / PASS_WITH_BASELINE`。Debug13项、用户明确授权的Release5项独立验收通过。
全部从各自封存包运行并正常退出，配置/相机恢复通过。最终pair、统计、图像范围及失败重跑见 `progress.md` 顶部Final Acceptance。

## Decision Log

编辑器沿用现有 SceneView 控件；如 SDK 版本造成 Quality mode API 差异以已锁定版本为准，不引入无关功能。
Context使用已有post-submit callback持有shared lease，实际submitted fence与recording引用共同控制回收；Camera身份使用非序列化进程RuntimeId。
保持primary renderer边界，Scene/Main顺序切换验收，不引入双SR视口。Reactive mask及deformation MV继续为非目标，水草已知残影须如实保留。
用户已批准本次Release专项例外；独立配置/输出，不改变默认Debug构建规则。

## Surprises & Discoveries

- Play场景retired raw pointer仅置空曾泄漏Scene及46材质，改在render recording join后AL_DELETE，GPU资源仍由现有fence owner延迟回收。
- 水shader旧b0 CBV与现有scene primitive根签名不兼容；接入primitive路径后水面恢复，保留PER_OBJECT_CB预览分支，八入口编译通过。
- SDK销毁失败不计成功，保留到GPU-idle shutdown重试、阻止新context并显示原因；本轮正常路径未出现destroy error，真实销毁失败注入未测。
- 新Release输出缺FBX/DXC导致启动0xC0000135；任务暂存依赖后通过，通用部署问题单独跟进。
- Release帧率更高，同一24步运动超出512帧捕获；旧用例保留FAIL，2048帧重跑满足全控制区间和>32帧尾段。

## Validation

| 维度 | 必测组合 |
| --- | --- |
| SDK 有无 | DLL 完整 / 缺 loader / 缺 upscaler |
| 模式切换 | Bilinear ↔ TAA ↔ DLSS ↔ FSR（每项至少 10 次） |
| FSR 质量 | Quality / Balanced / Performance |
| 分辨率 | 1280×720、1920×1080、奇数窗口尺寸（如 1377×777） |
| 相机 | 旋转 / 镜头切换 / camera reset / Scene/Main 分别使用 |
| 资源 | DX12 Debug Layer / PIX 或 RenderDoc / 显存增减 / SDK 退出 |
| 渲染效果 | 前后处理链、移动物体 MV、透明场景、阴影/天空 |

**证据要求**：每种失败路径记录实际日志；每种质量至少一张相同场景截图；模式切换后的 reset 行为可用调试计数/录屏证明；不可用 `TODO`、`未测试但应该正常` 代替通过。

最终证据根：`F:/AiluEngine/TestArtifacts/fsr_m3_20261107`。

- `m3-final-acceptance.json`：两配置SHA及分层汇总；`final-pair/m3-acceptance-matrix.json`：Debug13项；`release/release-acceptance-matrix.json`：Release5项。
- Debug：core四档/40轮/idle、两主题UI、10次Scene/Main、1080p timing、MV/Cut/DLSS/TAA/Spatial、水草、六种fallback及独立RDC replay。SDK错误注入在实际create/dispatch调用前，未覆盖部分写入后失败。
- Release：独立/O2/NDEBUG构建与三个smoke，core40轮/四档/Main/idle、两主题UI、真实缺loader/upscaler、水草Off/Q/B/P各2048连续帧；不继承Debug InfoQueue/GBV或allocator诊断。
- 水草代表帧及全序列最差相邻ROI对已实际查看，各case/image-review.json保存图像SHA与范围；透明水面边缘局部残影、低档草叶软化保留。测试fixture不等于原始WaterTest authored scene；动画RMS不作静止阈值。
- Debug逐进程22 Type/9,680 bytes基线；Release明确关闭内存跟踪。精确1080p使用Main Camera，记录实际active pass rolling-average中位数，不求和、不推FPS。
- 测试Editor与replay helper正常exit0；自动打开的test-owned RenderDoc辅助GUI强制清理，归属和退出状态独立记录；workspace恢复通过。

## Known Follow-ups

- 透明/reactive mask 生成与 placement；Negative Mip Bias；FSR sharpening/RCAS 参数（如该版本提供）。
- 与 FSR 4/帧生成共享更高层 UI 的可能性，另起新计划。
- 相机设置持久化；超过两个 Viewport 的长期 Context 淘汰策略。
- 透明波浪边缘残影与低档草叶细节；原始 authored scene、全材质与原生preview交互视觉验收。
- 全新输出的FBX/DXC runtime自动部署；物理不支持GPU、设备移除/重建与SDK部分写入后失败验证。

## Outcomes

M3 COMPLETE / PASS_WITH_BASELINE，M1–M3全部完成。双配置构建/三个smoke、限定范围运行/图像/数值/交互通过；Debug另有原生InfoQueue/GBV和RDC状态证据。
保留已知Type分配、TAA gizmo、native warnings、水草边缘画质及上述未验范围。计划归档至completed，长期ownership/渲染事实已同步architecture文档。

## Resume Protocol

阅读 README + progress + 本文件，执行 S1–S5；填完测试矩阵并通过所有强制 Acceptance Criteria 后结项。
